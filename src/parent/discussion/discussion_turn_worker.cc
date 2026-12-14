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
}

bool DiscussionTurnWorker::start_turn(DiscussionTurnWorkerRequest request) {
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
  std::uint64_t const entry_attempt_id = request.plan.attempt_id;
  // R12-L1: Pre-emplace the worker slot BEFORE constructing std::thread so vector growth cannot
  // throw after thread creation and trigger std::terminate() on a joinable local std::thread.
  workers.push_back(WorkerEntry{
      .discussion_id = entry_id,
      .attempt_id = entry_attempt_id,
      .cancel_flag = cancel_flag,
      .done = done_flag,
      .thread = {},
  });
  try {
    workers.back().thread = std::thread([this, req = std::move(request), cancel_flag, done_flag]() {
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
        result =
            execute_discussion_turn(req.plan.provider, req.discussion_snapshot.location, prompt,
                                    req.plan.turn_number, req.config, cancel_flag.get(), context);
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
            .message = "discussion turn exited without structured output",
            .stderr_diagnostics = result.stderr_diagnostics,
            .blocking_tool_denial = false,
        };
      }

      if (!cancel_flag->load() && !result.canceled) {
        std::scoped_lock const lock(mutex);
        completed.push_back(DiscussionTurnWorkerCompletion{
            .discussion_id = req.discussion_id,
            .plan = req.plan,
            .result = std::move(result),
        });
      }
      // Always mark done and wake the parent event loop, even after cancellation, so
      // cancelled worker threads are reaped promptly and deferred restarts can proceed
      // without ever overlapping subprocesses.
      done_flag->store(true);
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
  }
  reap_finished_workers();
}

std::vector<DiscussionTurnWorkerCompletion> DiscussionTurnWorker::take_completed() {
  drain_notifications();
  reap_finished_workers();
  std::vector<DiscussionTurnWorkerCompletion> out;
  {
    std::scoped_lock const lock(mutex);
    out.swap(completed);
  }
  return out;
}

bool DiscussionTurnWorker::has_in_flight(DiscussionId const& discussion_id) const {
  return std::ranges::any_of(workers, [&discussion_id](WorkerEntry const& entry) {
    return entry.discussion_id == discussion_id && entry.done != nullptr && !entry.done->load();
  });
}

}  // namespace moe::parent
