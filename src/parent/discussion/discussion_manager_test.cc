#include "src/parent/discussion/discussion_manager.h"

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

#include "src/parent/discussion/discussion_reducer.h"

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
  std::filesystem::path const dir = base / ("moe_discussion_manager_test_" + name);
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

void pump_until_settled(DiscussionManager& manager, DiscussionId const& id,
                        std::chrono::seconds const timeout = std::chrono::seconds(5)) {
  auto const deadline = std::chrono::steady_clock::now() + timeout;
  std::int64_t ts = 2000;
  while (std::chrono::steady_clock::now() < deadline) {
    Discussion const* const current = manager.find(id);
    if (current != nullptr && current->state != AgentSessionState::WORKING) {
      return;
    }
    pollfd pfd{.fd = manager.notification_descriptor().value(), .events = POLLIN, .revents = 0};
    if (::poll(&pfd, 1, 50) > 0 && (pfd.revents & POLLIN) != 0) {
      static_cast<void>(manager.poll_completed_turns(DiscussionTimestamp(ts)));
      ts += 100;
    }
  }
}

TEST(DiscussionManagerTest, ResolvesGitAndNonGitLocationsAndRejectsInvalidPaths) {
  std::filesystem::path const dir = unique_temp_dir("locations");
  std::filesystem::path const non_git = dir / "notes";
  std::filesystem::path const git_root = dir / "repo";
  std::filesystem::path const git_sub = git_root / "nested" / "pkg";
  std::filesystem::create_directories(non_git);
  std::filesystem::create_directories(git_root / ".git");
  std::filesystem::create_directories(git_sub);

  DiscussionLocationResolution const bad_rel = resolve_discussion_location(
      {.tray_key = "anonymous:1", .tray_label = "scratch", .workspace_path = "relative/path"});
  EXPECT_FALSE(bad_rel.location.has_value());
  EXPECT_TRUE(bad_rel.error.has_value());

  std::string const missing_str = (dir / "missing").string();
  DiscussionLocationResolution const bad_missing = resolve_discussion_location(
      {.tray_key = "anonymous:1", .tray_label = "scratch", .workspace_path = missing_str});
  EXPECT_FALSE(bad_missing.location.has_value());

  std::string const non_git_str = non_git.string();
  DiscussionLocationResolution const non_git_res = resolve_discussion_location(
      {.tray_key = "anonymous:1", .tray_label = "", .workspace_path = non_git_str});
  DiscussionLocation const& non_git_loc = require_value(non_git_res.location);
  EXPECT_FALSE(non_git_loc.is_git_repository);
  EXPECT_EQ(non_git_loc.tray_label, "notes");

  std::string const git_sub_str = git_sub.string();
  DiscussionLocationResolution const git_res = resolve_discussion_location(
      {.tray_key = "worktree:repo", .tray_label = "repo", .workspace_path = git_sub_str});
  DiscussionLocation const& git_loc = require_value(git_res.location);
  EXPECT_TRUE(git_loc.is_git_repository);
  EXPECT_EQ(git_loc.tray_label, "repo");
}

TEST(DiscussionManagerTest, RunsMultiRoundAsyncConvergenceAndPersistsHandoffAndReopen) {
  std::filesystem::path const dir = unique_temp_dir("async_flow");
  std::filesystem::path const workspace = dir / "external_notes";
  std::filesystem::create_directories(workspace);
  std::filesystem::path const store_file = dir / "state" / "discussions.pb";

  std::filesystem::path const fake_agy = write_executable_script(
      dir / "fake_agy.sh",
      "#!/bin/sh\n"
      "printf '%s\\n' '{\"event\":\"result\",\"result\":{\"conversation_id\":\"a1\","
      "\"status\":\"SUCCESS\",\"response\":\"Agy proposes simple append-only log.\\n```json\\n"
      "{\\\"verdict\\\":\\\"PROPOSAL\\\",\\\"brief\\\":\\\"External note sync brief\\\","
      "\\\"refs\\\":[\\\"README.md:1\\\"],"
      "\\\"working_assumptions\\\":[\\\"No git needed\\\"],"
      "\\\"points\\\":[{\\\"point_id\\\":\\\"p1\\\",\\\"revision\\\":1,"
      "\\\"title\\\":\\\"Storage\\\",\\\"recommendation\\\":\\\"Single proto file\\\"}],"
      "\\\"point_stances\\\":[{\\\"point_id\\\":\\\"p1\\\",\\\"revision\\\":1,"
      "\\\"stance\\\":\\\"support\\\",\\\"rationale\\\":\\\"Simple and inspectable\\\"}],"
      "\\\"trail\\\":[{\\\"title\\\":\\\"Storage\\\",\\\"attribution\\\":\\\"Agy\\\","
      "\\\"summary\\\":\\\"Proposed single proto file\\\",\\\"source_turns\\\":[1]}]}"
      "\\n```\"}}'\n");

  std::filesystem::path const fake_codex = write_executable_script(
      dir / "fake_codex.sh",
      "#!/bin/sh\n"
      "out=''\n"
      "while [ $# -gt 0 ]; do\n"
      "  if [ \"$1\" = '-o' ] && [ $# -ge 2 ]; then out=\"$2\"; shift 2; continue; fi\n"
      "  shift\n"
      "done\n"
      "cat <<'EOF' > \"$out\"\n"
      "Codex agrees after reviewing workspace.\n"
      "```json\n"
      "{\"verdict\":\"AGREED\","
      "\"point_stances\":[{\"point_id\":\"p1\",\"revision\":1,\"stance\":\"support\","
      "\"rationale\":\"Clean minimal design\"}]}\n"
      "```\n"
      "EOF\n"
      "printf '%s\\n' '{\"type\":\"turn.completed\"}'\n");

  DiscussionProviderCommandConfig config;
  config.commands.antigravity = {fake_agy.string()};
  config.commands.codex = {fake_codex.string()};
  config.scratch_directory = dir / "scratch";

  DiscussionManager manager =
      DiscussionManager::load_or_recover(store_file, config, DiscussionTimestamp(1000));
  std::string const ws_str = workspace.string();
  DiscussionLocation const loc = require_value(
      resolve_discussion_location(
          {.tray_key = "anonymous:1", .tray_label = "notes", .workspace_path = ws_str})
          .location);

  DiscussionCreateOutcome const created = manager.create_and_start(
      "Design external note sync", loc, {AgentProvider::ANTIGRAVITY, AgentProvider::CODEX},
      DiscussionTimestamp(1100), "ledger-7");
  DiscussionId const id = require_value(created.id);
  ASSERT_EQ(id.value(), "disc-1");

  pump_until_settled(manager, id);

  Discussion const* const settled = manager.find(id);
  ASSERT_NE(settled, nullptr);
  EXPECT_EQ(settled->state, AgentSessionState::UNREAD_FINISHED);
  EXPECT_EQ(settled->resolution_status, DiscussionResolutionStatus::VERIFIED);
  EXPECT_EQ(settled->turns.size(), 2U);
  EXPECT_EQ(settled->ledger_item_id, "ledger-7");
  EXPECT_FALSE(settled->location.is_git_repository);

  // Stale revision markSeen rejected; current revision transitions B -> D.
  EXPECT_FALSE(manager.mark_seen(id, settled->summary_revision - 1U, DiscussionTimestamp(5000)));
  EXPECT_TRUE(manager.mark_seen(id, settled->summary_revision, DiscussionTimestamp(5100)));
  EXPECT_EQ(manager.find(id)->state, AgentSessionState::SEEN_IDLE);

  // Handoff builds prompt without mutating current_brief and persists bound implementer.
  std::string const handoff_prompt = build_discussion_handoff_prompt(*manager.find(id));
  EXPECT_NE(handoff_prompt.find("External note sync brief"), std::string::npos);
  EXPECT_NE(handoff_prompt.find("[Agreed] Storage"), std::string::npos);

  EXPECT_TRUE(manager.record_handoff(id, AgentProvider::CODEX, handoff_prompt + "\nCustom note",
                                     AgentSessionId("agent-5"), DiscussionTimestamp(5200)));
  EXPECT_EQ(manager.find(id)->current_brief, "External note sync brief");
  EXPECT_EQ(manager.find(id)->bound_implementer_session_id, AgentSessionId("agent-5"));
  EXPECT_EQ(manager.find(id)->bound_implementer_provider, AgentProvider::CODEX);
  EXPECT_EQ(manager.find(id)->state, AgentSessionState::SEEN_IDLE);

  // Archive and reopen from archive cleanly without native provider history.
  EXPECT_EQ(manager.request_archive(id, DiscussionTimestamp(5300)), AgentArchiveOutcome::ARCHIVED);
  EXPECT_EQ(manager.find(id)->state, AgentSessionState::ARCHIVED);
  EXPECT_TRUE(manager.reopen_archived(id, DiscussionTimestamp(5400)));
  EXPECT_EQ(manager.find(id)->state, AgentSessionState::SEEN_IDLE);

  // Reload from disk verifies persistence at every boundary.
  DiscussionManager reloaded =
      DiscussionManager::load_or_recover(store_file, config, DiscussionTimestamp(6000));
  Discussion const* const after_reload = reloaded.find(id);
  ASSERT_NE(after_reload, nullptr);
  EXPECT_EQ(after_reload->bound_implementer_session_id, AgentSessionId("agent-5"));
  EXPECT_EQ(after_reload->ledger_item_id, "ledger-7");
  EXPECT_EQ(after_reload->turns.size(), 2U);
}

TEST(DiscussionManagerTest, SlicesTranscriptWithTurnAndByteCaps) {
  Discussion discussion = create_discussion(
      DiscussionCreateRequest{
          .id = DiscussionId("disc-page"),
          .topic = "Large transcript",
          .location =
              DiscussionLocation{
                  .tray_key = "anonymous:1",
                  .tray_label = "notes",
                  .workspace_path = "/tmp",
                  .is_git_repository = false,
              },
      },
      DiscussionTimestamp(1000));

  for (std::uint32_t i = 1U; i <= 5U; ++i) {
    DiscussionTurn turn;
    turn.turn_number = i;
    turn.burst_number = 1U;
    turn.provider = (i % 2U == 1U) ? AgentProvider::ANTIGRAVITY : AgentProvider::CODEX;
    turn.role = (i % 2U == 1U) ? DiscussionTurnRole::PROPOSER : DiscussionTurnRole::REVIEWER;
    turn.verdict = DiscussionTurnVerdict::PROPOSAL;
    turn.prose = std::string(3000U, static_cast<char>('a' + static_cast<int>(i)));
    turn.created_at = DiscussionTimestamp(1000 + (static_cast<std::int64_t>(i) * 100));
    discussion.turns.push_back(std::move(turn));
  }

  // Max 2 turns per page.
  DiscussionTranscriptPage const p1 = slice_discussion_transcript(
      discussion, {.from_index = 0U, .max_turns = 2U, .max_bytes = 65536U});
  EXPECT_EQ(p1.total_turns, 5U);
  EXPECT_EQ(p1.from_index, 0U);
  EXPECT_EQ(p1.next_index, 2U);
  EXPECT_TRUE(p1.has_more);
  EXPECT_EQ(p1.turns.size(), 2U);

  // Tight byte cap (4096 bytes) should still return 1 turn and set has_more=true.
  DiscussionTranscriptPage const tight = slice_discussion_transcript(
      discussion, {.from_index = 0U, .max_turns = 10U, .max_bytes = 4096U});
  EXPECT_EQ(tight.turns.size(), 1U);
  EXPECT_TRUE(tight.turns[0].prose_truncated);
  EXPECT_TRUE(tight.has_more);
  EXPECT_EQ(tight.next_index, 1U);
}

TEST(DiscussionManagerTest, WorkingDiscussionRequiresArchiveConfirmation) {
  std::filesystem::path const dir = unique_temp_dir("archive_confirm");
  std::filesystem::path const workspace = dir / "ws";
  std::filesystem::create_directories(workspace);
  std::filesystem::path const store_file = dir / "discussions.pb";

  std::filesystem::path const slow = write_executable_script(dir / "slow.sh",
                                                             "#!/bin/sh\n"
                                                             "sleep 10\n"
                                                             "echo '{}'\n");
  DiscussionProviderCommandConfig config;
  config.commands.antigravity = {slow.string()};
  config.commands.codex = {slow.string()};
  config.scratch_directory = dir / "scratch";

  DiscussionManager manager =
      DiscussionManager::load_or_recover(store_file, config, DiscussionTimestamp(1000));
  std::string const ws_str = workspace.string();
  DiscussionLocation const loc =
      require_value(resolve_discussion_location(
                        {.tray_key = "anonymous:1", .tray_label = "ws", .workspace_path = ws_str})
                        .location);
  DiscussionId const id = require_value(
      manager
          .create_and_start("Slow topic", loc, {AgentProvider::ANTIGRAVITY, AgentProvider::CODEX},
                            DiscussionTimestamp(1100))
          .id);

  EXPECT_EQ(manager.request_archive(id, DiscussionTimestamp(1200)),
            AgentArchiveOutcome::NEEDS_CONFIRMATION);
  EXPECT_EQ(manager.pending_archive_confirmation(), id);

  // Decline leaves discussion working.
  EXPECT_TRUE(manager.resolve_archive_confirmation(false, DiscussionTimestamp(1250)));
  EXPECT_FALSE(manager.pending_archive_confirmation().has_value());
  EXPECT_EQ(manager.find(id)->state, AgentSessionState::WORKING);

  // Confirm archives and cancels worker cleanly.
  EXPECT_EQ(manager.request_archive(id, DiscussionTimestamp(1300)),
            AgentArchiveOutcome::NEEDS_CONFIRMATION);
  EXPECT_TRUE(manager.resolve_archive_confirmation(true, DiscussionTimestamp(1350)));
  EXPECT_EQ(manager.find(id)->state, AgentSessionState::ARCHIVED);
}

}  // namespace
}  // namespace moe::parent
