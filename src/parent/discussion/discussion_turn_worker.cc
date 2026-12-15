#include "src/parent/discussion/discussion_turn_worker.h"

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <exception>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "src/parent/discussion/discussion_prompt_builder.h"
#include "src/parent/discussion/discussion_review_reducer.h"

namespace moe::parent {

DiscussionTurnWorker::DiscussionTurnWorker() {
  std::array<int, 2> pipe_fds{-1, -1};
  if (::pipe2(pipe_fds.data(), O_NONBLOCK | O_CLOEXEC) != 0) {
    throw std::runtime_error(std::string("create discussion worker notify pipe failed: ") +
                             std::strerror(errno));
  }
  notify_read = base::OwnedFileDescriptor(base::FileDescriptor(pipe_fds[0]));
  notify_write = base::OwnedFileDescriptor(base::FileDescriptor(pipe_fds[1]));
}

DiscussionTurnWorker::~DiscussionTurnWorker() { shutdown_and_join(); }

void DiscussionTurnWorker::notify_ready() {
  char const byte = '!';
  static_cast<void>(::write(notify_write.get().value(), &byte, 1U));
}

void DiscussionTurnWorker::drain_notifications() {
  std::array<char, 64> drain{};
  while (::read(notify_read.get().value(), drain.data(), drain.size()) > 0) {
  }
}

bool DiscussionTurnWorker::has_done_worker_unlocked() const {
  return std::ranges::any_of(workers, [](WorkerEntry const& entry) {
    return entry.done != nullptr && entry.done->load();
  });
}

bool DiscussionTurnWorker::has_pending_work_locked() const {
  return !completed.empty() || !completed_reviews.empty() || !progress_updates.empty() ||
         has_done_worker_unlocked();
}

void DiscussionTurnWorker::rearm_notifications_if_pending() {
  bool still_pending = false;
  {
    std::scoped_lock const lock(mutex);
    still_pending = has_pending_work_locked();
  }
  if (still_pending) {
    notify_ready();
  }
}

void DiscussionTurnWorker::reap_finished_workers() {
  for (auto it = workers.begin(); it != workers.end();) {
    if (it->done != nullptr && it->done->load()) {
      if (it->thread.joinable()) {
        it->thread.join();
      }
      it = workers.erase(it);
    } else {
      ++it;
    }
  }
}

void DiscussionTurnWorker::shutdown_and_join() {
  for (WorkerEntry& entry : workers) {
    if (entry.cancel_flag != nullptr) {
      entry.cancel_flag->store(true);
    }
  }
  for (WorkerEntry& entry : workers) {
    if (entry.thread.joinable()) {
      entry.thread.join();
    }
  }
  workers.clear();
  std::scoped_lock const lock(mutex);
  completed.clear();
  completed_reviews.clear();
  progress_updates.clear();
}

bool DiscussionTurnWorker::start_turn(DiscussionTurnWorkerRequest request) {
  std::vector<DiscussionTurnWorkerRequest> batch;
  batch.push_back(std::move(request));
  return start_turns(std::move(batch));
}

bool DiscussionTurnWorker::start_turns(std::vector<DiscussionTurnWorkerRequest> requests) {
  reap_finished_workers();
  if (requests.empty()) {
    return false;
  }
  std::vector<std::uint64_t> batch_attempt_ids;
  batch_attempt_ids.reserve(requests.size());
  for (DiscussionTurnWorkerRequest const& req : requests) {
    if (req.plan.attempt_id == 0U ||
        std::ranges::find(batch_attempt_ids, req.plan.attempt_id) != batch_attempt_ids.end()) {
      throw std::invalid_argument("discussion turn batch requires unique non-zero attempt_ids");
    }
    batch_attempt_ids.push_back(req.plan.attempt_id);
    if (has_in_flight(req.discussion_id)) {
      return false;
    }
  }

  std::size_t const initial_worker_count = workers.size();
  try {
    for (DiscussionTurnWorkerRequest& req : requests) {
      if (before_start_hook_for_test != nullptr) {
        before_start_hook_for_test();
      }

      auto cancel_flag = std::make_shared<std::atomic<bool>>(false);
      auto done_flag = std::make_shared<std::atomic<bool>>(false);

      DiscussionId const entry_id = req.discussion_id;
      std::uint64_t const entry_attempt_id = req.plan.attempt_id;
      // R12-L1: Pre-emplace the worker slot BEFORE constructing std::thread so vector growth
      // cannot throw after thread creation and trigger std::terminate() on a joinable std::thread.
      workers.push_back(WorkerEntry{
          .discussion_id = entry_id,
          .attempt_id = entry_attempt_id,
          .cancel_flag = cancel_flag,
          .done = done_flag,
          .thread = {},
      });
      try {
        workers.back().thread = std::thread([this, req = std::move(req), cancel_flag, done_flag]() {
          DiscussionTurnExecutionResult result;
          try {
            std::string const prompt = build_discussion_turn_prompt(
                req.discussion_snapshot, req.plan.provider, req.plan.role, req.plan.turn_number);
            DiscussionTurnExecutionContext context;
            context.role = req.plan.role;
            context.current_points = req.discussion_snapshot.current_points;
            context.semantic_validator = [&req](ParsedDiscussionTurnPayload const& candidate) {
              return validate_turn_payload_for_dispatch(req.discussion_snapshot, req.plan.role,
                                                        candidate);
            };
            context.on_progress = [this, discussion_id = req.discussion_id,
                                   attempt_id = req.plan.attempt_id,
                                   cancel_flag](DiscussionLiveProgressUpdate const& update) {
              if (cancel_flag->load()) {
                return;
              }
              {
                std::scoped_lock const lock(mutex);
                constexpr std::size_t MAX_QUEUED_PROGRESS = 256U;
                if (progress_updates.size() >= MAX_QUEUED_PROGRESS) {
                  progress_updates.erase(progress_updates.begin());
                }
                progress_updates.push_back(DiscussionTurnWorkerProgress{
                    .discussion_id = discussion_id,
                    .attempt_id = attempt_id,
                    .update = update,
                });
              }
              notify_ready();
            };
            result = execute_discussion_turn(req.plan.provider, req.discussion_snapshot.location,
                                             prompt, req.plan.turn_number, req.config,
                                             cancel_flag.get(), context);
          } catch (std::exception const& ex) {
            result.failure = DiscussionTurnFailureInput{
                .attempt_id = req.plan.attempt_id,
                .message = ex.what(),
                .stderr_diagnostics = ex.what(),
                .blocking_tool_denial = false,
            };
          } catch (...) {
            result.failure = DiscussionTurnFailureInput{
                .attempt_id = req.plan.attempt_id,
                .message = "unexpected error while running discussion turn",
                .stderr_diagnostics = "unexpected non-standard exception",
                .blocking_tool_denial = false,
            };
          }

          if (result.failure.has_value()) {
            result.failure->attempt_id = req.plan.attempt_id;
          } else if (!result.payload.has_value() && !result.canceled && !cancel_flag->load()) {
            result.failure = DiscussionTurnFailureInput{
                .attempt_id = req.plan.attempt_id,
                .message = req.plan.role == DiscussionTurnRole::CONTRIBUTOR
                               ? "discussion contributor exited without output"
                               : "discussion turn exited without structured output",
                .stderr_diagnostics = result.stderr_diagnostics,
                .blocking_tool_denial = false,
            };
          }

          {
            std::scoped_lock const lock(mutex);
            if (!cancel_flag->load() && !result.canceled) {
              completed.push_back(DiscussionTurnWorkerCompletion{
                  .discussion_id = req.discussion_id,
                  .plan = req.plan,
                  .result = std::move(result),
              });
            }
            // Mark done inside the same mutex lock as pushing the completion so take_completed()
            // can never observe a completion while has_in_flight() still reports the exiting
            // thread.
            done_flag->store(true);
          }
          notify_ready();
        });
      } catch (...) {
        workers.pop_back();
        throw;
      }
    }
  } catch (...) {
    // Partial mid-batch launch failure: cancel every sibling already started in this batch and
    // scrub any completions/progress they might have already enqueued, while keeping their
    // WorkerEntry slots owned so threads are joined cleanly once done.
    std::vector<DiscussionId> affected_ids;
    for (std::size_t idx = initial_worker_count; idx < workers.size(); ++idx) {
      if (workers[idx].cancel_flag != nullptr) {
        workers[idx].cancel_flag->store(true);
      }
      if (std::ranges::find(affected_ids, workers[idx].discussion_id) == affected_ids.end()) {
        affected_ids.push_back(workers[idx].discussion_id);
      }
    }
    if (!affected_ids.empty()) {
      std::scoped_lock const lock(mutex);
      for (DiscussionId const& affected : affected_ids) {
        std::erase_if(completed, [&affected](DiscussionTurnWorkerCompletion const& item) {
          return item.discussion_id == affected;
        });
        std::erase_if(progress_updates, [&affected](DiscussionTurnWorkerProgress const& item) {
          return item.discussion_id == affected;
        });
      }
    }
    reap_finished_workers();
    throw;
  }
  return true;
}

bool DiscussionTurnWorker::start_coding_review(CodingReviewWorkerRequest request) {
  reap_finished_workers();
  if (has_in_flight(request.discussion_id)) {
    return false;
  }
  if (before_start_hook_for_test != nullptr) {
    before_start_hook_for_test();
  }

  auto cancel_flag = std::make_shared<std::atomic<bool>>(false);
  auto done_flag = std::make_shared<std::atomic<bool>>(false);

  DiscussionId const entry_id = request.discussion_id;
  std::uint64_t const entry_attempt_id = request.attempt_id;
  workers.push_back(WorkerEntry{
      .discussion_id = entry_id,
      .attempt_id = entry_attempt_id,
      .cancel_flag = cancel_flag,
      .done = done_flag,
      .thread = {},
  });
  try {
    workers.back().thread = std::thread([this, req = std::move(request), cancel_flag, done_flag]() {
      CodingReviewWorkerCompletion completion{
          .discussion_id = req.discussion_id,
          .checkpoint_id = req.checkpoint_id,
          .pass_number = req.pass_number,
          .attempt_id = req.attempt_id,
          .snapshot = std::nullopt,
          .post_review_fingerprint = std::nullopt,
          .snapshot_error = std::nullopt,
          .result = {},
      };
      try {
        DiscussionSnapshotRequest const snap_req{
            .workspace_path = req.discussion_snapshot.location.workspace_path,
            .explicit_base_commit = req.discussion_snapshot.explicit_diff_base,
            .implementer_start_commit = req.discussion_snapshot.implementer_start_commit,
            .test_output = req.test_output,
        };
        DiscussionSnapshotCaptureResult snap_res = capture_discussion_snapshot(snap_req);
        if (!snap_res.snapshot.has_value()) {
          completion.snapshot_error =
              snap_res.error.value_or("failed to capture workspace git snapshot");
        } else if (!cancel_flag->load()) {
          completion.snapshot = std::move(snap_res.snapshot);
          std::string const prompt = build_coding_review_prompt(
              req.discussion_snapshot, req.checkpoint_snapshot, *completion.snapshot);
          DiscussionTurnExecutionContext context;
          context.role = DiscussionTurnRole::REVIEWER;
          context.semantic_validator = [](ParsedDiscussionTurnPayload const& candidate) {
            return validate_coding_review_turn_payload(candidate);
          };
          context.on_progress = [this, discussion_id = req.discussion_id,
                                 attempt_id = req.attempt_id,
                                 cancel_flag](DiscussionLiveProgressUpdate const& update) {
            if (cancel_flag->load()) {
              return;
            }
            {
              std::scoped_lock const lock(mutex);
              constexpr std::size_t MAX_QUEUED_PROGRESS = 256U;
              if (progress_updates.size() >= MAX_QUEUED_PROGRESS) {
                progress_updates.erase(progress_updates.begin());
              }
              progress_updates.push_back(DiscussionTurnWorkerProgress{
                  .discussion_id = discussion_id,
                  .attempt_id = attempt_id,
                  .update = update,
              });
            }
            notify_ready();
          };
          completion.result = execute_discussion_turn(
              req.checkpoint_snapshot.reviewer_provider, req.discussion_snapshot.location, prompt,
              req.pass_number, req.config, cancel_flag.get(), context);
          if (!cancel_flag->load() && !completion.result.canceled) {
            // Re-capture workspace fingerprint immediately after reviewer returns so mid-review
            // edits suppress Verified verdicts or actionable deliveries.
            DiscussionSnapshotCaptureResult const post_res =
                capture_discussion_snapshot(DiscussionSnapshotRequest{
                    .workspace_path = req.discussion_snapshot.location.workspace_path,
                    .explicit_base_commit = req.discussion_snapshot.explicit_diff_base,
                    .implementer_start_commit = req.discussion_snapshot.implementer_start_commit,
                });
            if (post_res.snapshot.has_value()) {
              completion.post_review_fingerprint = post_res.snapshot->fingerprint;
            }
          }
        }
      } catch (std::exception const& ex) {
        completion.result.failure = DiscussionTurnFailureInput{
            .attempt_id = req.attempt_id,
            .message = ex.what(),
            .stderr_diagnostics = ex.what(),
            .blocking_tool_denial = false,
        };
      } catch (...) {
        completion.result.failure = DiscussionTurnFailureInput{
            .attempt_id = req.attempt_id,
            .message = "unexpected error while running coding review pass",
            .stderr_diagnostics = "unexpected non-standard exception",
            .blocking_tool_denial = false,
        };
      }

      if (completion.result.failure.has_value()) {
        completion.result.failure->attempt_id = req.attempt_id;
      } else if (!completion.snapshot_error.has_value() && !completion.result.payload.has_value() &&
                 !completion.result.canceled && !cancel_flag->load()) {
        completion.result.failure = DiscussionTurnFailureInput{
            .attempt_id = req.attempt_id,
            .message = "coding review turn exited without structured output",
            .stderr_diagnostics = completion.result.stderr_diagnostics,
            .blocking_tool_denial = false,
        };
      }

      {
        std::scoped_lock const lock(mutex);
        if (!cancel_flag->load() && !completion.result.canceled) {
          completed_reviews.push_back(std::move(completion));
        }
        done_flag->store(true);
      }
      notify_ready();
    });
  } catch (...) {
    workers.pop_back();
    throw;
  }
  return true;
}

void DiscussionTurnWorker::cancel(DiscussionId const& discussion_id) {
  for (WorkerEntry& entry : workers) {
    if (entry.discussion_id == discussion_id && entry.cancel_flag != nullptr) {
      entry.cancel_flag->store(true);
    }
  }
  {
    std::scoped_lock const lock(mutex);
    std::erase_if(completed, [&discussion_id](DiscussionTurnWorkerCompletion const& item) {
      return item.discussion_id == discussion_id;
    });
    std::erase_if(completed_reviews, [&discussion_id](CodingReviewWorkerCompletion const& item) {
      return item.discussion_id == discussion_id;
    });
    std::erase_if(progress_updates, [&discussion_id](DiscussionTurnWorkerProgress const& item) {
      return item.discussion_id == discussion_id;
    });
  }
  reap_finished_workers();
}

void DiscussionTurnWorker::cancel_all() {
  for (WorkerEntry& entry : workers) {
    if (entry.cancel_flag != nullptr) {
      entry.cancel_flag->store(true);
    }
  }
  {
    std::scoped_lock const lock(mutex);
    completed.clear();
    completed_reviews.clear();
    progress_updates.clear();
  }
  reap_finished_workers();
}

std::vector<DiscussionTurnWorkerCompletion> DiscussionTurnWorker::take_completed() {
  drain_notifications();
  std::vector<DiscussionTurnWorkerCompletion> out;
  {
    std::scoped_lock const lock(mutex);
    out.swap(completed);
  }
  reap_finished_workers();
  rearm_notifications_if_pending();
  return out;
}

std::vector<CodingReviewWorkerCompletion> DiscussionTurnWorker::take_completed_reviews() {
  drain_notifications();
  std::vector<CodingReviewWorkerCompletion> out;
  {
    std::scoped_lock const lock(mutex);
    out.swap(completed_reviews);
  }
  reap_finished_workers();
  rearm_notifications_if_pending();
  return out;
}

std::vector<DiscussionTurnWorkerProgress> DiscussionTurnWorker::take_progress_updates() {
  drain_notifications();
  std::vector<DiscussionTurnWorkerProgress> out;
  {
    std::scoped_lock const lock(mutex);
    out.swap(progress_updates);
  }
  rearm_notifications_if_pending();
  return out;
}

bool DiscussionTurnWorker::has_in_flight(DiscussionId const& discussion_id) const {
  return std::ranges::any_of(workers, [&discussion_id](WorkerEntry const& entry) {
    return entry.discussion_id == discussion_id && entry.done != nullptr && !entry.done->load();
  });
}

}  // namespace moe::parent
