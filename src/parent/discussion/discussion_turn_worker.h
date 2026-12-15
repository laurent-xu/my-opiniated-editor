#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "src/base/file_descriptor.h"
#include "src/base/owned_file_descriptor.h"
#include "src/parent/discussion/discussion.h"
#include "src/parent/discussion/discussion_provider_runner.h"
#include "src/parent/discussion/discussion_reducer.h"
#include "src/parent/discussion/discussion_snapshot.h"

namespace moe::parent {

struct DiscussionTurnWorkerRequest {
  DiscussionId discussion_id;
  DiscussionDispatchPlan plan;
  Discussion discussion_snapshot;
  DiscussionProviderCommandConfig config;
};

struct DiscussionTurnWorkerCompletion {
  DiscussionId discussion_id;
  DiscussionDispatchPlan plan;
  DiscussionTurnExecutionResult result;
};

struct CodingReviewWorkerRequest {
  DiscussionId discussion_id;
  CheckpointId checkpoint_id;
  std::uint32_t pass_number = 1U;
  std::uint64_t attempt_id = 0U;
  Discussion discussion_snapshot;
  CodingReviewCheckpoint checkpoint_snapshot;
  std::optional<std::string> test_output = std::nullopt;
  DiscussionProviderCommandConfig config;
};

struct DiscussionTurnWorkerProgress {
  DiscussionId discussion_id;
  std::uint64_t attempt_id = 0U;
  DiscussionLiveProgressUpdate update;
};

struct CodingReviewWorkerCompletion {
  DiscussionId discussion_id;
  CheckpointId checkpoint_id;
  std::uint32_t pass_number = 1U;
  std::uint64_t attempt_id = 0U;
  std::optional<DiscussionSnapshot> snapshot = std::nullopt;
  std::optional<SnapshotFingerprint> post_review_fingerprint = std::nullopt;
  std::optional<std::string> snapshot_error = std::nullopt;
  DiscussionTurnExecutionResult result;
};

class DiscussionTurnWorker {
 public:
  DiscussionTurnWorker();
  DiscussionTurnWorker(DiscussionTurnWorker const&) = delete;
  DiscussionTurnWorker& operator=(DiscussionTurnWorker const&) = delete;
  ~DiscussionTurnWorker();

  [[nodiscard]] bool start_turn(DiscussionTurnWorkerRequest request);
  [[nodiscard]] bool start_turns(std::vector<DiscussionTurnWorkerRequest> requests);
  [[nodiscard]] bool start_coding_review(CodingReviewWorkerRequest request);
  void cancel(DiscussionId const& discussion_id);
  void cancel_all();
  void shutdown_and_join();

  [[nodiscard]] base::FileDescriptor notification_descriptor() const noexcept {
    return notify_read.get();
  }
  [[nodiscard]] std::vector<DiscussionTurnWorkerCompletion> take_completed();
  [[nodiscard]] std::vector<CodingReviewWorkerCompletion> take_completed_reviews();
  [[nodiscard]] std::vector<DiscussionTurnWorkerProgress> take_progress_updates();
  [[nodiscard]] bool has_in_flight(DiscussionId const& discussion_id) const;
  void set_before_start_hook_for_test(std::function<void()> hook) {
    before_start_hook_for_test = std::move(hook);
  }

 private:
  struct WorkerEntry {
    DiscussionId discussion_id;
    std::uint64_t attempt_id = 0U;
    std::shared_ptr<std::atomic<bool>> cancel_flag;
    std::shared_ptr<std::atomic<bool>> done;
    std::thread thread;
  };

  void notify_ready();
  void drain_notifications();
  [[nodiscard]] bool has_done_worker_unlocked() const;
  [[nodiscard]] bool has_pending_work_locked() const;
  void rearm_notifications_if_pending();
  void reap_finished_workers();

  base::OwnedFileDescriptor notify_read;
  base::OwnedFileDescriptor notify_write;
  mutable std::mutex mutex;
  std::vector<DiscussionTurnWorkerCompletion> completed;
  std::vector<CodingReviewWorkerCompletion> completed_reviews;
  std::vector<DiscussionTurnWorkerProgress> progress_updates;
  std::vector<WorkerEntry> workers;
  std::function<void()> before_start_hook_for_test;
};

}  // namespace moe::parent
