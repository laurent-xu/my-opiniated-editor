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
  {
    std::ofstream head(git_root / ".git" / "HEAD");
    head << "ref: refs/heads/main\n";
  }
  std::filesystem::create_directories(git_sub);
  std::filesystem::path const broken_git_dir = dir / "broken_dir";
  std::filesystem::create_directories(broken_git_dir / ".git");
  std::filesystem::path const broken_git_file = dir / "broken_file";
  std::filesystem::create_directories(broken_git_file);
  {
    std::ofstream bad_git(broken_git_file / ".git");
    bad_git << "not a gitdir pointer\n";
  }
  std::filesystem::path const worktree_dir = dir / "wt";
  std::filesystem::create_directories(worktree_dir);
  {
    std::ofstream wt_git(worktree_dir / ".git");
    wt_git << "gitdir: " << (git_root / ".git").string() << "\n";
  }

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

  EXPECT_FALSE(detect_git_repository(broken_git_dir));
  EXPECT_FALSE(detect_git_repository(broken_git_file));
  EXPECT_TRUE(detect_git_repository(worktree_dir));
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
    turn.prose =
        std::string(9000U, static_cast<char>('a' + static_cast<int>(i))) + " \"quoted\"\n\xC3\xA9";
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

  // Tight byte cap (4096 bytes) chunks oversized turn losslessly via prose byte cursor.
  std::string reassembled_turn0;
  std::size_t cursor_index = 0U;
  std::size_t cursor_offset = 0U;
  std::size_t chunks = 0U;
  while (cursor_index == 0U && chunks < 20U) {
    DiscussionTranscriptPage const page =
        slice_discussion_transcript(discussion, {.from_index = cursor_index,
                                                 .from_prose_byte_offset = cursor_offset,
                                                 .max_turns = 10U,
                                                 .max_bytes = 4096U});
    ASSERT_EQ(page.turns.size(), 1U);
    reassembled_turn0.append(page.turns[0].turn.prose);
    EXPECT_TRUE(page.has_more);
    cursor_index = page.next_index;
    cursor_offset = page.next_prose_byte_offset;
    ++chunks;
  }
  EXPECT_GT(chunks, 1U);
  EXPECT_EQ(cursor_index, 1U);
  EXPECT_EQ(cursor_offset, 0U);
  EXPECT_EQ(reassembled_turn0, discussion.turns[0].prose);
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

  // Confirm with wrong generation or wrong ID is rejected; exact match archives cleanly.
  EXPECT_EQ(manager.request_archive(id, DiscussionTimestamp(1300)),
            AgentArchiveOutcome::NEEDS_CONFIRMATION);
  ASSERT_TRUE(manager.pending_archive_details().has_value());
  std::uint64_t const gen = require_value(manager.pending_archive_details()).generation;
  EXPECT_FALSE(manager.resolve_archive_confirmation(
      DiscussionArchiveConfirmationInput{
          .confirmed = true,
          .expected_id = DiscussionId("disc-999"),
          .expected_generation = gen,
      },
      DiscussionTimestamp(1320)));
  EXPECT_FALSE(manager.resolve_archive_confirmation(
      DiscussionArchiveConfirmationInput{
          .confirmed = true,
          .expected_id = id,
          .expected_generation = gen + 1U,
      },
      DiscussionTimestamp(1330)));
  EXPECT_EQ(manager.find(id)->state, AgentSessionState::WORKING);

  EXPECT_TRUE(manager.resolve_archive_confirmation(
      DiscussionArchiveConfirmationInput{
          .confirmed = true,
          .expected_id = id,
          .expected_generation = gen,
      },
      DiscussionTimestamp(1350)));
  EXPECT_EQ(manager.find(id)->state, AgentSessionState::ARCHIVED);
}

TEST(DiscussionManagerTest, RejectsWorkspaceContainingStoreDirectoryWithoutThrowing) {
  std::filesystem::path const fake_home = unique_temp_dir("home_overlap");
  std::filesystem::path const state_dir = fake_home / ".local" / "state" / "moe";
  std::filesystem::create_directories(state_dir);
  std::filesystem::path const store_file = state_dir / "discussions.pb";

  DiscussionManager manager = DiscussionManager::load_or_recover(
      store_file, DiscussionProviderCommandConfig{}, DiscussionTimestamp(1000));
  std::string const home_str = fake_home.string();
  DiscussionLocation const home_loc = require_value(
      resolve_discussion_location(
          {.tray_key = "anonymous:1", .tray_label = "tray 1", .workspace_path = home_str})
          .location);
  DiscussionCreateOutcome const outcome = manager.create_and_start(
      "Should fail safely", home_loc, {AgentProvider::ANTIGRAVITY, AgentProvider::CODEX},
      DiscussionTimestamp(1100));
  EXPECT_FALSE(outcome.id.has_value());
  ASSERT_TRUE(outcome.error.has_value());
  EXPECT_NE(require_value(outcome.error).find("state directory"), std::string::npos);
  EXPECT_TRUE(manager.all_discussions().empty());
}

TEST(DiscussionManagerTest, CancelThenImmediateResumeWaitsForSubprocessExitWithoutOverlap) {
  std::filesystem::path const dir = unique_temp_dir("cancel_resume_no_overlap");
  std::filesystem::path const workspace = dir / "ws";
  std::filesystem::create_directories(workspace);
  std::filesystem::path const store_file = dir / "discussions.pb";
  std::filesystem::path const lock_file = dir / "active.lock";
  std::filesystem::path const overlap_marker = dir / "overlap.detected";
  std::filesystem::path const count_file = dir / "run.count";

  std::filesystem::path const fake_agy = write_executable_script(
      dir / "fake_agy.sh",
      "#!/bin/sh\n"
      "if [ -f '" +
          lock_file.string() +
          "' ]; then\n"
          "  echo overlap > '" +
          overlap_marker.string() +
          "'\n"
          "fi\n"
          "echo $$ > '" +
          lock_file.string() +
          "'\n"
          "cleanup() { rm -f '" +
          lock_file.string() +
          "'; exit 0; }\n"
          "trap cleanup TERM INT\n"
          "n=0\n"
          "if [ -f '" +
          count_file.string() + "' ]; then n=$(cat '" + count_file.string() +
          "'); fi\n"
          "n=$((n + 1))\n"
          "printf '%s' \"$n\" > '" +
          count_file.string() +
          "'\n"
          "if [ \"$n\" -eq 1 ]; then\n"
          "  sleep 10 &\n"
          "  wait $!\n"
          "  rm -f '" +
          lock_file.string() +
          "'\n"
          "  exit 0\n"
          "fi\n"
          "rm -f '" +
          lock_file.string() +
          "'\n"
          "printf '%s\\n' '{\"event\":\"result\",\"result\":{\"conversation_id\":\"a2\","
          "\"status\":\"SUCCESS\",\"response\":\"Resumed\\n```json\\n"
          "{\\\"verdict\\\":\\\"PROPOSAL\\\",\\\"brief\\\":\\\"Resumed brief\\\","
          "\\\"points\\\":[{\\\"point_id\\\":\\\"p1\\\",\\\"revision\\\":1,"
          "\\\"title\\\":\\\"T\\\",\\\"recommendation\\\":\\\"R\\\"}],"
          "\\\"point_stances\\\":[{\\\"point_id\\\":\\\"p1\\\",\\\"revision\\\":1,"
          "\\\"stance\\\":\\\"support\\\",\\\"rationale\\\":\\\"ok\\\"}]}\\n```\"}}'\n");
  std::filesystem::path const fake_codex = write_executable_script(
      dir / "fake_codex.sh",
      "#!/bin/sh\n"
      "out=''\n"
      "while [ $# -gt 0 ]; do\n"
      "  if [ \"$1\" = '-o' ] && [ $# -ge 2 ]; then out=\"$2\"; shift 2; continue; fi\n"
      "  shift\n"
      "done\n"
      "cat <<'EOF' > \"$out\"\n"
      "Agree\n"
      "```json\n"
      "{\"verdict\":\"AGREED\",\"point_stances\":[{\"point_id\":\"p1\",\"revision\":1,"
      "\"stance\":\"support\",\"rationale\":\"ok\"}]}\n"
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
  DiscussionLocation const loc =
      require_value(resolve_discussion_location(
                        {.tray_key = "anonymous:1", .tray_label = "ws", .workspace_path = ws_str})
                        .location);
  DiscussionId const id =
      require_value(manager
                        .create_and_start("Cancel/resume test", loc,
                                          {AgentProvider::ANTIGRAVITY, AgentProvider::CODEX},
                                          DiscussionTimestamp(1100))
                        .id);

  // Wait until first provider actually created the lock file.
  auto const lock_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
  while (!std::filesystem::exists(lock_file) && std::chrono::steady_clock::now() < lock_deadline) {
    ::poll(nullptr, 0, 10);
  }
  ASSERT_TRUE(std::filesystem::exists(lock_file));

  // Cancel and immediately resume: second subprocess must wait until first is reaped.
  ASSERT_TRUE(manager.cancel_active_turn(id, DiscussionTimestamp(1200)));
  ASSERT_TRUE(manager.resume(id, DiscussionTimestamp(1210)));

  pump_until_settled(manager, id, std::chrono::seconds(5));
  EXPECT_FALSE(std::filesystem::exists(overlap_marker));
  ASSERT_NE(manager.find(id), nullptr);
  EXPECT_EQ(manager.find(id)->state, AgentSessionState::UNREAD_FINISHED);
  EXPECT_EQ(manager.find(id)->resolution_status, DiscussionResolutionStatus::VERIFIED);
}

TEST(DiscussionManagerTest, IdleExpiryArchivesStaleIdleDiscussionsOnly) {
  std::filesystem::path const dir = unique_temp_dir("idle_expiry");
  std::filesystem::path const workspace = dir / "ws";
  std::filesystem::create_directories(workspace);
  std::filesystem::path const store_file = dir / "discussions.pb";

  std::filesystem::path const fake_agy = write_executable_script(
      dir / "fake_agy.sh",
      "#!/bin/sh\n"
      "printf '%s\\n' '{\"event\":\"result\",\"result\":{\"conversation_id\":\"a1\","
      "\"status\":\"SUCCESS\",\"response\":\"ok\\n```json\\n"
      "{\\\"verdict\\\":\\\"PROPOSAL\\\",\\\"brief\\\":\\\"B\\\","
      "\\\"points\\\":[{\\\"point_id\\\":\\\"p1\\\",\\\"revision\\\":1,"
      "\\\"title\\\":\\\"T\\\",\\\"recommendation\\\":\\\"R\\\"}],"
      "\\\"point_stances\\\":[{\\\"point_id\\\":\\\"p1\\\",\\\"revision\\\":1,"
      "\\\"stance\\\":\\\"support\\\",\\\"rationale\\\":\\\"ok\\\"}]}\\n```\"}}'\n");
  std::filesystem::path const fake_codex = write_executable_script(
      dir / "fake_codex.sh",
      "#!/bin/sh\n"
      "out=''\n"
      "while [ $# -gt 0 ]; do\n"
      "  if [ \"$1\" = '-o' ] && [ $# -ge 2 ]; then out=\"$2\"; shift 2; continue; fi\n"
      "  shift\n"
      "done\n"
      "cat <<'EOF' > \"$out\"\n"
      "ok\n"
      "```json\n"
      "{\"verdict\":\"AGREED\",\"point_stances\":[{\"point_id\":\"p1\",\"revision\":1,"
      "\"stance\":\"support\",\"rationale\":\"ok\"}]}\n"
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
  DiscussionLocation const loc =
      require_value(resolve_discussion_location(
                        {.tray_key = "anonymous:1", .tray_label = "ws", .workspace_path = ws_str})
                        .location);
  DiscussionId const id_idle = require_value(
      manager
          .create_and_start("Idle one", loc, {AgentProvider::ANTIGRAVITY, AgentProvider::CODEX},
                            DiscussionTimestamp(1100))
          .id);
  DiscussionId const id_unread = require_value(
      manager
          .create_and_start("Unread one", loc, {AgentProvider::ANTIGRAVITY, AgentProvider::CODEX},
                            DiscussionTimestamp(1150))
          .id);
  pump_until_settled(manager, id_idle);
  pump_until_settled(manager, id_unread);

  ASSERT_TRUE(manager.mark_seen(id_idle, manager.find(id_idle)->summary_revision,
                                DiscussionTimestamp(3000)));
  EXPECT_EQ(manager.archive_idle_discussions(DiscussionIdleExpiry{
                .cutoff = DiscussionTimestamp(4000),
                .archived_at = DiscussionTimestamp(5000),
            }),
            1U);
  EXPECT_EQ(manager.find(id_idle)->state, AgentSessionState::ARCHIVED);
  EXPECT_EQ(manager.find(id_unread)->state, AgentSessionState::UNREAD_FINISHED);
}

}  // namespace
}  // namespace moe::parent
