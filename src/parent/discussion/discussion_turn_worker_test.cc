#include "src/parent/discussion/discussion_turn_worker.h"

#include <gtest/gtest.h>
#include <poll.h>
#include <sys/stat.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace moe::parent {
namespace {

template <typename T>
T const& require_value(std::optional<T> const& opt) {
  if (!opt.has_value()) {
    throw std::logic_error("expected optional to have value");
  }
  return opt.value();
}

std::filesystem::path unique_temp_dir(std::string const& name) {
  char const* const tmp = std::getenv("TEST_TMPDIR");
  std::filesystem::path const base = (tmp != nullptr && tmp[0] != '\0')
                                         ? std::filesystem::path(tmp)
                                         : std::filesystem::temp_directory_path();
  std::filesystem::path const dir = base / ("moe_discussion_worker_test_" + name);
  std::error_code ignored;
  std::filesystem::remove_all(dir, ignored);
  std::filesystem::create_directories(dir);
  return dir;
}

std::filesystem::path write_executable_script(std::filesystem::path const& path,
                                              std::string const& content) {
  std::ofstream out(path);
  out << content;
  out.close();
  ::chmod(path.c_str(), 0755);
  return path;
}

bool wait_for_pipe_ready(base::FileDescriptor const fd, std::chrono::milliseconds const timeout) {
  pollfd pfd{.fd = fd.value(), .events = POLLIN, .revents = 0};
  return ::poll(&pfd, 1, static_cast<int>(timeout.count())) > 0 && (pfd.revents & POLLIN) != 0;
}

Discussion make_started_discussion(std::string const& id, std::filesystem::path const& workspace) {
  return create_discussion(
      DiscussionCreateRequest{
          .id = DiscussionId(id),
          .topic = "Async worker topic " + id,
          .location =
              DiscussionLocation{
                  .tray_key = "anonymous:1",
                  .tray_label = "scratch",
                  .workspace_path = workspace,
                  .is_git_repository = false,
              },
      },
      DiscussionTimestamp(1000));
}

TEST(DiscussionTurnWorkerTest, ExecutesTurnAsynchronouslyAndNotifiesEventLoop) {
  std::filesystem::path const dir = unique_temp_dir("async_basic");
  std::filesystem::path const workspace = dir / "workspace";
  std::filesystem::create_directories(workspace);

  std::filesystem::path const fake_agy = write_executable_script(
      dir / "fake_agy.sh",
      "#!/bin/sh\n"
      "printf '%s\\n' '{\"event\":\"result\",\"result\":{\"conversation_id\":\"a1\","
      "\"status\":\"SUCCESS\",\"response\":\"Nonblocking worker proposal\\n```json\\n"
      "{\\\"verdict\\\":\\\"PROPOSAL\\\",\\\"brief\\\":\\\"Ship minimal worker\\\","
      "\\\"points\\\":[{\\\"point_id\\\":\\\"p1\\\",\\\"revision\\\":1,"
      "\\\"title\\\":\\\"Worker\\\",\\\"recommendation\\\":\\\"Self pipe\\\"}],"
      "\\\"point_stances\\\":[{\\\"point_id\\\":\\\"p1\\\",\\\"revision\\\":1,"
      "\\\"stance\\\":\\\"support\\\",\\\"rationale\\\":\\\"Keeps parent PTY responsive\\\"}]}"
      "\\n```\"}}'\n");

  DiscussionProviderCommandConfig config;
  config.commands.antigravity = {fake_agy.string()};
  config.commands.codex = {fake_agy.string()};
  config.scratch_directory = dir / "scratch";

  Discussion discussion = make_started_discussion("disc-async", workspace);
  DiscussionDispatchPlan const plan = require_value(next_discussion_dispatch(discussion));
  mark_turn_dispatched(discussion, plan, DiscussionTimestamp(1100));

  DiscussionTurnWorker worker;
  ASSERT_TRUE(worker.start_turn(DiscussionTurnWorkerRequest{
      .discussion_id = discussion.id,
      .plan = plan,
      .discussion_snapshot = discussion,
      .config = config,
  }));

  ASSERT_TRUE(wait_for_pipe_ready(worker.notification_descriptor(), std::chrono::seconds(5)));
  std::vector<DiscussionTurnWorkerCompletion> const done = worker.take_completed();
  ASSERT_EQ(done.size(), 1U);
  EXPECT_EQ(done[0].discussion_id, discussion.id);
  EXPECT_EQ(done[0].plan.attempt_id, plan.attempt_id);
  ASSERT_TRUE(done[0].result.payload.has_value());
  EXPECT_EQ(require_value(done[0].result.payload).brief, "Ship minimal worker");
}

TEST(DiscussionTurnWorkerTest, CancelsInFlightTurnWithoutEmittingStaleCompletion) {
  std::filesystem::path const dir = unique_temp_dir("cancel_in_flight");
  std::filesystem::path const workspace = dir / "workspace";
  std::filesystem::create_directories(workspace);
  std::filesystem::path const ready_file = dir / "provider.ready";
  std::filesystem::path const term_seen_file = dir / "provider.term";
  std::filesystem::path const release_file = dir / "provider.release";

  // Deterministic trap barrier: install TERM trap first, publish readiness atomically,
  // then hold exit on TERM until release_file appears so occupancy check never races scheduler.
  std::filesystem::path const slow_agy =
      write_executable_script(dir / "slow_agy.sh",
                              "#!/bin/sh\n"
                              "on_term() {\n"
                              "  : > '" +
                                  term_seen_file.string() +
                                  "'\n"
                                  "  while [ ! -f '" +
                                  release_file.string() +
                                  "' ]; do\n"
                                  "    sleep 0.02\n"
                                  "  done\n"
                                  "  exit 0\n"
                                  "}\n"
                                  "trap on_term TERM INT\n"
                                  ": > '" +
                                  ready_file.string() +
                                  ".tmp'\n"
                                  "mv '" +
                                  ready_file.string() + ".tmp' '" + ready_file.string() +
                                  "'\n"
                                  "while [ ! -f '" +
                                  release_file.string() +
                                  "' ]; do\n"
                                  "  sleep 0.05 &\n"
                                  "  wait $!\n"
                                  "done\n"
                                  "echo '{}'\n");

  DiscussionProviderCommandConfig config;
  config.commands.antigravity = {slow_agy.string()};
  config.commands.codex = {slow_agy.string()};
  config.cancel_grace_period = std::chrono::seconds(5);
  config.scratch_directory = dir / "scratch";

  Discussion discussion = make_started_discussion("disc-cancel", workspace);
  DiscussionDispatchPlan const plan = require_value(next_discussion_dispatch(discussion));
  mark_turn_dispatched(discussion, plan, DiscussionTimestamp(1100));

  DiscussionTurnWorker worker;
  ASSERT_TRUE(worker.start_turn(DiscussionTurnWorkerRequest{
      .discussion_id = discussion.id,
      .plan = plan,
      .discussion_snapshot = discussion,
      .config = config,
  }));
  EXPECT_TRUE(worker.has_in_flight(discussion.id));

  auto const ready_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (!std::filesystem::exists(ready_file) &&
         std::chrono::steady_clock::now() < ready_deadline) {
    ::poll(nullptr, 0, 10);
  }
  ASSERT_TRUE(std::filesystem::exists(ready_file));

  worker.cancel(discussion.id);
  auto const term_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (!std::filesystem::exists(term_seen_file) &&
         std::chrono::steady_clock::now() < term_deadline) {
    ::poll(nullptr, 0, 10);
  }
  ASSERT_TRUE(std::filesystem::exists(term_seen_file));

  // Slot is guaranteed still occupied while cancelled subprocess holds before exiting.
  EXPECT_FALSE(worker.start_turn(DiscussionTurnWorkerRequest{
      .discussion_id = discussion.id,
      .plan = plan,
      .discussion_snapshot = discussion,
      .config = config,
  }));

  {
    std::ofstream rel(release_file);
    rel << "go\n";
  }
  ASSERT_TRUE(wait_for_pipe_ready(worker.notification_descriptor(), std::chrono::seconds(5)));
  EXPECT_TRUE(worker.take_completed().empty());
  EXPECT_FALSE(worker.has_in_flight(discussion.id));
}

TEST(DiscussionTurnWorkerTest, RunsTwoDiscussionsConcurrentlyWithoutCrossTalk) {
  std::filesystem::path const dir = unique_temp_dir("concurrent_two");
  std::filesystem::path const ws1 = dir / "ws1";
  std::filesystem::path const ws2 = dir / "ws2";
  std::filesystem::create_directories(ws1);
  std::filesystem::create_directories(ws2);

  std::filesystem::path const fake_agy = write_executable_script(
      dir / "fake_agy.sh",
      "#!/bin/sh\n"
      "name=$(basename \"$PWD\")\n"
      "printf '{\"event\":\"result\",\"result\":{\"conversation_id\":\"a1\","
      "\"status\":\"SUCCESS\",\"response\":\"ok\\\\n```json\\\\n"
      "{\\\\\"verdict\\\\\":\\\\\"PROPOSAL\\\\\",\\\\\"brief\\\\\":\\\\\"Brief for %s\\\\\","
      "\\\\\"points\\\\\":[{\\\\\"point_id\\\\\":\\\\\"p1\\\\\",\\\\\"revision\\\\\":1,"
      "\\\\\"title\\\\\":\\\\\"T\\\\\",\\\\\"recommendation\\\\\":\\\\\"R\\\\\"}],"
      "\\\\\"point_stances\\\\\":[{\\\\\"point_id\\\\\":\\\\\"p1\\\\\",\\\\\"revision\\\\\":1,"
      "\\\\\"stance\\\\\":\\\\\"support\\\\\",\\\\\"rationale\\\\\":\\\\\"good\\\\\"}]}"
      "\\\\n```\"}}\\n' \"$name\"\n");

  DiscussionProviderCommandConfig config;
  config.commands.antigravity = {fake_agy.string()};
  config.commands.codex = {fake_agy.string()};
  config.scratch_directory = dir / "scratch";

  Discussion d1 = make_started_discussion("disc-1", ws1);
  Discussion d2 = make_started_discussion("disc-2", ws2);
  DiscussionDispatchPlan const p1 = require_value(next_discussion_dispatch(d1));
  DiscussionDispatchPlan const p2 = require_value(next_discussion_dispatch(d2));
  mark_turn_dispatched(d1, p1, DiscussionTimestamp(1100));
  mark_turn_dispatched(d2, p2, DiscussionTimestamp(1100));

  DiscussionTurnWorker worker;
  ASSERT_TRUE(worker.start_turn(DiscussionTurnWorkerRequest{
      .discussion_id = d1.id, .plan = p1, .discussion_snapshot = d1, .config = config}));
  ASSERT_TRUE(worker.start_turn(DiscussionTurnWorkerRequest{
      .discussion_id = d2.id, .plan = p2, .discussion_snapshot = d2, .config = config}));

  std::vector<DiscussionTurnWorkerCompletion> collected;
  auto const deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (collected.size() < 2U && std::chrono::steady_clock::now() < deadline) {
    if (wait_for_pipe_ready(worker.notification_descriptor(), std::chrono::milliseconds(100))) {
      std::vector<DiscussionTurnWorkerCompletion> batch = worker.take_completed();
      for (auto& item : batch) {
        collected.push_back(std::move(item));
      }
    }
  }
  ASSERT_EQ(collected.size(), 2U);

  bool saw_ws1 = false;
  bool saw_ws2 = false;
  for (DiscussionTurnWorkerCompletion const& item : collected) {
    ASSERT_TRUE(item.result.payload.has_value());
    ParsedDiscussionTurnPayload const& payload = require_value(item.result.payload);
    if (item.discussion_id == DiscussionId("disc-1")) {
      EXPECT_EQ(payload.brief, "Brief for ws1");
      saw_ws1 = true;
    } else if (item.discussion_id == DiscussionId("disc-2")) {
      EXPECT_EQ(payload.brief, "Brief for ws2");
      saw_ws2 = true;
    }
  }
  EXPECT_TRUE(saw_ws1);
  EXPECT_TRUE(saw_ws2);
}

TEST(DiscussionTurnWorkerTest, StreamsLiveProgressEventsBeforeTurnCompletion) {
  std::filesystem::path const dir = unique_temp_dir("live_progress");
  std::filesystem::path const workspace = dir / "workspace";
  std::filesystem::create_directories(workspace);
  std::filesystem::path const release_file = dir / "release.flag";

  std::filesystem::path const fake_agy = write_executable_script(
      dir / "streaming_agy.sh",
      "#!/bin/sh\n"
      "printf '%s\\n' '{\"event\":\"init\",\"conversation_id\":\"a1\"}'\n"
      "printf '%s\\n' "
      "'{\"event\":\"step_update\",\"step_update\":{\"step_index\":1,\"state\":\"ACTIVE\",\"step_"
      "type\":\"tool\",\"tool_name\":\"view_file\",\"tool_info\":{\"name\":\"view_file\","
      "\"parameters\":{\"AbsolutePath\":\"/repo/src/app.cc\"}}}}'\n"
      "while [ ! -f '" +
          release_file.string() +
          "' ]; do\n"
          "  sleep 0.02\n"
          "done\n"
          "printf '%s\\n' '{\"event\":\"result\",\"result\":{\"conversation_id\":\"a1\","
          "\"status\":\"SUCCESS\",\"response\":\"Done\\n```json\\n"
          "{\\\"verdict\\\":\\\"PROPOSAL\\\",\\\"brief\\\":\\\"Streamed ok\\\","
          "\\\"points\\\":[{\\\"point_id\\\":\\\"p1\\\",\\\"revision\\\":1,"
          "\\\"title\\\":\\\"Progress\\\",\\\"recommendation\\\":\\\"Stream live\\\"}],"
          "\\\"point_stances\\\":[{\\\"point_id\\\":\\\"p1\\\",\\\"revision\\\":1,"
          "\\\"stance\\\":\\\"support\\\",\\\"rationale\\\":\\\"Visible work\\\"}]}"
          "\\n```\"}}'\n");

  DiscussionProviderCommandConfig config;
  config.commands.antigravity = {fake_agy.string()};
  config.commands.codex = {fake_agy.string()};
  config.scratch_directory = dir / "scratch";

  Discussion discussion = make_started_discussion("disc-stream", workspace);
  DiscussionDispatchPlan const plan = require_value(next_discussion_dispatch(discussion));
  mark_turn_dispatched(discussion, plan, DiscussionTimestamp(1100));

  DiscussionTurnWorker worker;
  ASSERT_TRUE(worker.start_turn(DiscussionTurnWorkerRequest{
      .discussion_id = discussion.id,
      .plan = plan,
      .discussion_snapshot = discussion,
      .config = config,
  }));

  std::vector<std::string> seen;
  auto const deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (std::chrono::steady_clock::now() < deadline) {
    if (wait_for_pipe_ready(worker.notification_descriptor(), std::chrono::milliseconds(100))) {
      for (DiscussionTurnWorkerProgress const& item : worker.take_progress_updates()) {
        EXPECT_EQ(item.discussion_id, discussion.id);
        EXPECT_EQ(item.attempt_id, plan.attempt_id);
        seen.push_back(item.update.summary);
      }
      if (std::ranges::find(seen, "view_file: src/app.cc") != seen.end()) {
        break;
      }
    }
  }
  EXPECT_NE(std::ranges::find(seen, "view_file: src/app.cc"), seen.end());
  EXPECT_TRUE(worker.has_in_flight(discussion.id));

  {
    std::ofstream rel(release_file);
    rel << "go\n";
  }

  std::vector<DiscussionTurnWorkerCompletion> done;
  auto const finish_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (done.empty() && std::chrono::steady_clock::now() < finish_deadline) {
    if (wait_for_pipe_ready(worker.notification_descriptor(), std::chrono::milliseconds(100))) {
      done = worker.take_completed();
    }
  }
  ASSERT_EQ(done.size(), 1U);
  ASSERT_TRUE(done[0].result.payload.has_value());
  EXPECT_EQ(require_value(done[0].result.payload).brief, "Streamed ok");
}

}  // namespace
}  // namespace moe::parent
