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
#include "src/parent/discussion/discussion_store.pb.h"

namespace moe::parent {

struct AsyncGitWorktreeProbeTestPeer {
  static void set_suppress_move_kill(AsyncGitWorktreeProbe& probe, bool const suppress) noexcept {
    probe.suppress_move_kill_for_test = suppress;
  }
  static std::size_t retained_unreaped_count(AsyncGitWorktreeProbe const& probe) noexcept {
    return probe.unreaped_pids.size();
  }
  static pid_t active_child_pid(AsyncGitWorktreeProbe const& probe) noexcept {
    return probe.child_pid.value();
  }
};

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
  std::filesystem::create_directories(git_root / ".git" / "objects");
  std::filesystem::create_directories(git_root / ".git" / "refs");
  {
    std::ofstream head(git_root / ".git" / "HEAD");
    head << "ref: refs/heads/main\n";
  }
  std::filesystem::create_directories(git_sub);
  std::filesystem::path const broken_git_dir = dir / "broken_dir";
  std::filesystem::create_directories(broken_git_dir / ".git");
  // Dummy .git/HEAD without objects/refs must NOT be classified as a Git repository!
  std::filesystem::path const head_only_git = dir / "head_only_git";
  std::filesystem::create_directories(head_only_git / ".git");
  {
    std::ofstream head(head_only_git / ".git" / "HEAD");
    head << "ref: refs/heads/main\n";
  }
  std::filesystem::path const broken_git_file = dir / "broken_file";
  std::filesystem::create_directories(broken_git_file);
  {
    std::ofstream bad_git(broken_git_file / ".git");
    bad_git << "not a gitdir pointer\n";
  }
  std::filesystem::path const worktree_admin = git_root / ".git" / "worktrees" / "wt";
  std::filesystem::create_directories(worktree_admin);
  std::filesystem::path const worktree_dir = dir / "wt";
  std::filesystem::create_directories(worktree_dir);
  {
    std::ofstream wt_git(worktree_dir / ".git");
    wt_git << "gitdir: " << worktree_admin.string() << "\n";
    std::ofstream wt_head(worktree_admin / "HEAD");
    wt_head << "ref: refs/heads/wt\n";
    std::ofstream wt_common(worktree_admin / "commondir");
    wt_common << "../..\n";
    std::ofstream wt_back(worktree_admin / "gitdir");
    wt_back << (worktree_dir / ".git").string() << "\n";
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
  EXPECT_FALSE(detect_git_repository(head_only_git));
  std::string const head_only_str = head_only_git.string();
  EXPECT_FALSE(require_value(resolve_discussion_location({.tray_key = "anonymous:1",
                                                          .tray_label = "h",
                                                          .workspace_path = head_only_str})
                                 .location)
                   .is_git_repository);
  EXPECT_FALSE(detect_git_repository(broken_git_file));
  EXPECT_TRUE(detect_git_repository(worktree_dir));
  std::string const worktree_str = worktree_dir.string();
  EXPECT_TRUE(require_value(resolve_discussion_location({.tray_key = "worktree:wt",
                                                         .tray_label = "wt",
                                                         .workspace_path = worktree_str})
                                .location)
                  .is_git_repository);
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
      DiscussionTimestamp(1100), "ledger-7", DiscussionMode::ITERATIVE);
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
                            DiscussionTimestamp(1100), std::nullopt, DiscussionMode::ITERATIVE)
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
  std::filesystem::path const ready_file = dir / "turn1.ready";
  std::filesystem::path const overlap_marker = dir / "overlap.detected";
  std::filesystem::path const count_file = dir / "run.count";

  // Install signal trap and increment counter BEFORE atomically publishing ready_file so
  // cancellation cannot race script initialization.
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
          "cleanup() { rm -f '" +
          lock_file.string() +
          "'; exit 0; }\n"
          "trap cleanup TERM INT\n"
          "echo $$ > '" +
          lock_file.string() +
          "'\n"
          "n=0\n"
          "if [ -f '" +
          count_file.string() + "' ]; then n=$(cat '" + count_file.string() +
          "'); fi\n"
          "n=$((n + 1))\n"
          "printf '%s' \"$n\" > '" +
          count_file.string() +
          "'\n"
          "if [ \"$n\" -eq 1 ]; then\n"
          "  : > '" +
          ready_file.string() +
          ".tmp'\n"
          "  mv '" +
          ready_file.string() + ".tmp' '" + ready_file.string() +
          "'\n"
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
  DiscussionId const id = require_value(
      manager
          .create_and_start("Cancel/resume test", loc,
                            {AgentProvider::ANTIGRAVITY, AgentProvider::CODEX},
                            DiscussionTimestamp(1100), std::nullopt, DiscussionMode::ITERATIVE)
          .id);

  // Wait until first provider installed trap, incremented counter, and published ready_file.
  auto const ready_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
  while (!std::filesystem::exists(ready_file) &&
         std::chrono::steady_clock::now() < ready_deadline) {
    ::poll(nullptr, 0, 10);
  }
  ASSERT_TRUE(std::filesystem::exists(ready_file));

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
                            DiscussionTimestamp(1100), std::nullopt, DiscussionMode::ITERATIVE)
          .id);
  DiscussionId const id_unread = require_value(
      manager
          .create_and_start("Unread one", loc, {AgentProvider::ANTIGRAVITY, AgentProvider::CODEX},
                            DiscussionTimestamp(1150), std::nullopt, DiscussionMode::ITERATIVE)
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

TEST(DiscussionManagerTest, WorkerStartAndDispatchPersistenceFailuresLeaveRetryableState) {
  std::filesystem::path const dir = unique_temp_dir("dispatch_failures");
  std::filesystem::path const workspace = dir / "ws";
  std::filesystem::create_directories(workspace);
  std::filesystem::path const store_file = dir / "state" / "discussions.pb";

  std::filesystem::path const fake_agy = write_executable_script(
      dir / "fake_agy.sh",
      "#!/bin/sh\n"
      "printf '%s\\n' '{\"event\":\"result\",\"result\":{\"conversation_id\":\"a1\","
      "\"status\":\"SUCCESS\",\"response\":\"ok\\n```json\\n"
      "{\\\"verdict\\\":\\\"PROPOSAL\\\",\\\"brief\\\":\\\"Recovered brief\\\","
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
  bool should_throw = true;
  manager.set_worker_start_hook_for_test([&should_throw]() {
    if (should_throw) {
      throw std::runtime_error("simulated thread spawn exhaustion");
    }
  });

  std::string const ws_str = workspace.string();
  DiscussionLocation const loc =
      require_value(resolve_discussion_location(
                        {.tray_key = "anonymous:1", .tray_label = "ws", .workspace_path = ws_str})
                        .location);
  DiscussionId const id = require_value(
      manager
          .create_and_start("Worker fail test", loc,
                            {AgentProvider::ANTIGRAVITY, AgentProvider::CODEX},
                            DiscussionTimestamp(1100), std::nullopt, DiscussionMode::ITERATIVE)
          .id);
  Discussion const* const failed = manager.find(id);
  ASSERT_NE(failed, nullptr);
  EXPECT_EQ(failed->state, AgentSessionState::NEEDS_ACTION);
  EXPECT_EQ(failed->resolution_status, DiscussionResolutionStatus::OPERATIONAL_FAILURE);
  EXPECT_TRUE(failed->active_turns.empty());
  EXPECT_FALSE(failed->burst_in_progress);
  EXPECT_FALSE(manager.has_in_flight_worker(id));

  // Clearing the fault and clicking Retry must converge cleanly.
  should_throw = false;
  ASSERT_TRUE(manager.retry(id, DiscussionTimestamp(1200)));
  pump_until_settled(manager, id);
  ASSERT_NE(manager.find(id), nullptr);
  EXPECT_EQ(manager.find(id)->state, AgentSessionState::UNREAD_FINISHED);
  EXPECT_EQ(manager.find(id)->resolution_status, DiscussionResolutionStatus::VERIFIED);

  // Simulate deterministic persistence failure by replacing store_file with a symlink
  // (DiscussionStore::save always rejects symlinks regardless of UID).
  std::filesystem::remove(store_file);
  std::filesystem::create_symlink(dir / "blocked_target.pb", store_file);

  // Failed nudge save MUST roll back in-memory nudge and return false.
  std::size_t const nudges_before = manager.find(id)->nudges.size();
  EXPECT_FALSE(manager.nudge(id, "Must roll back on save failure", {}, DiscussionTimestamp(1300)));
  EXPECT_EQ(manager.find(id)->nudges.size(), nudges_before);

  // Failed record_handoff save MUST return false (durability warning) while keeping in-memory
  // implementer binding so the parent can reconcile the already-launched implementer.
  EXPECT_FALSE(manager.record_handoff(id, AgentProvider::CODEX, "Prompt", AgentSessionId("agent-7"),
                                      DiscussionTimestamp(1350)));
  EXPECT_EQ(manager.find(id)->bound_implementer_session_id,
            std::optional<AgentSessionId>(AgentSessionId("agent-7")));

  // Restore writable store, create a failed discussion, break store again, and retry ->
  // dispatch persistence failure MUST transition cleanly to retryable OPERATIONAL_FAILURE
  // with active_attempt_id == 0 and no phantom WORKING state.
  std::filesystem::remove(store_file);
  should_throw = true;
  DiscussionId const id2 = require_value(
      manager
          .create_and_start("Dispatch persist fail test", loc,
                            {AgentProvider::ANTIGRAVITY, AgentProvider::CODEX},
                            DiscussionTimestamp(1400), std::nullopt, DiscussionMode::ITERATIVE)
          .id);
  ASSERT_EQ(manager.find(id2)->state, AgentSessionState::NEEDS_ACTION);
  should_throw = false;
  std::filesystem::remove(store_file);
  std::filesystem::create_symlink(dir / "blocked_target.pb", store_file);
  EXPECT_TRUE(manager.retry(id2, DiscussionTimestamp(1500)));
  ASSERT_NE(manager.find(id2), nullptr);
  EXPECT_EQ(manager.find(id2)->state, AgentSessionState::NEEDS_ACTION);
  EXPECT_EQ(manager.find(id2)->resolution_status, DiscussionResolutionStatus::OPERATIONAL_FAILURE);
  EXPECT_TRUE(manager.find(id2)->active_turns.empty());
  EXPECT_FALSE(manager.find(id2)->burst_in_progress);
  EXPECT_FALSE(manager.has_in_flight_worker(id2));
  std::filesystem::remove(store_file);
}

TEST(DiscussionManagerTest, StoreRecoveryPreservesUnsupportedAndUnreadableStores) {
  std::filesystem::path const dir = unique_temp_dir("store_recovery_classification");

  // 1. Unsupported format version MUST NOT be renamed to .corrupt and MUST block overwrite.
  std::filesystem::path const future_store = dir / "future" / "discussions.pb";
  std::filesystem::create_directories(future_store.parent_path());
  {
    discussion_persistence::DiscussionStoreRecord rec;
    rec.set_format_version(999U);
    std::string bytes;
    ASSERT_TRUE(rec.SerializeToString(&bytes));
    std::ofstream out(future_store, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
  }
  DiscussionManager future_mgr = DiscussionManager::load_or_recover(
      future_store, DiscussionProviderCommandConfig{}, DiscussionTimestamp(1000));
  EXPECT_TRUE(future_mgr.is_persistence_blocked());
  EXPECT_TRUE(std::filesystem::exists(future_store));
  EXPECT_FALSE(std::filesystem::exists(future_store.string() + ".corrupt"));
  std::filesystem::path const ws = dir / "ws";
  std::filesystem::create_directories(ws);
  std::string const ws_str = ws.string();
  DiscussionLocation const loc =
      require_value(resolve_discussion_location(
                        {.tray_key = "anonymous:1", .tray_label = "ws", .workspace_path = ws_str})
                        .location);
  // Creating a discussion must fail without clobbering the preserved store!
  DiscussionCreateOutcome const blocked_create = future_mgr.create_and_start(
      "Must not clobber", loc, {AgentProvider::ANTIGRAVITY, AgentProvider::CODEX},
      DiscussionTimestamp(1100));
  EXPECT_FALSE(blocked_create.id.has_value());
  EXPECT_TRUE(std::filesystem::exists(future_store));

  // 2. Operational read failure (store path is a directory) preserves original entry untouched.
  std::filesystem::path const dir_store = dir / "is_dir" / "discussions.pb";
  std::filesystem::create_directories(dir_store);
  DiscussionManager io_mgr = DiscussionManager::load_or_recover(
      dir_store, DiscussionProviderCommandConfig{}, DiscussionTimestamp(1000));
  EXPECT_TRUE(io_mgr.is_persistence_blocked());
  EXPECT_TRUE(std::filesystem::is_directory(dir_store));
  EXPECT_FALSE(std::filesystem::exists(dir_store.string() + ".corrupt"));

  // 3. Confirmed corrupt protobuf bytes DO get backed up to .corrupt and recover cleanly.
  std::filesystem::path const corrupt_store = dir / "corrupt" / "discussions.pb";
  std::filesystem::create_directories(corrupt_store.parent_path());
  {
    std::ofstream out(corrupt_store, std::ios::binary | std::ios::trunc);
    out << "corrupt-protobuf-payload";
  }
  DiscussionManager corrupt_mgr = DiscussionManager::load_or_recover(
      corrupt_store, DiscussionProviderCommandConfig{}, DiscussionTimestamp(1000));
  EXPECT_FALSE(corrupt_mgr.is_persistence_blocked());
  EXPECT_TRUE(std::filesystem::exists(corrupt_store.string() + ".corrupt"));
}

TEST(DiscussionManagerTest, EnforcesEmptyNudgePausedDissentReopenAndPendingArchiveGuards) {
  std::filesystem::path const dir = unique_temp_dir("guards_and_settlement");
  std::filesystem::path const workspace = dir / "ws";
  std::filesystem::create_directories(workspace);
  std::filesystem::path const store_file = dir / "state" / "discussions.pb";

  std::filesystem::path const slow_script = write_executable_script(dir / "slow.sh",
                                                                    "#!/bin/sh\n"
                                                                    "sleep 10\n");
  DiscussionProviderCommandConfig config;
  config.commands.antigravity = {slow_script.string()};
  config.commands.codex = {slow_script.string()};
  config.scratch_directory = dir / "scratch";

  DiscussionManager manager =
      DiscussionManager::load_or_recover(store_file, config, DiscussionTimestamp(1000));
  std::string const ws_str = workspace.string();
  DiscussionLocation const loc =
      require_value(resolve_discussion_location(
                        {.tray_key = "anonymous:1", .tray_label = "ws", .workspace_path = ws_str})
                        .location);
  DiscussionId const id1 = require_value(
      manager
          .create_and_start("First working", loc,
                            {AgentProvider::ANTIGRAVITY, AgentProvider::CODEX},
                            DiscussionTimestamp(1100), std::nullopt, DiscussionMode::ITERATIVE)
          .id);
  DiscussionId const id2 = require_value(
      manager
          .create_and_start("Second working", loc,
                            {AgentProvider::ANTIGRAVITY, AgentProvider::CODEX},
                            DiscussionTimestamp(1110), std::nullopt, DiscussionMode::ITERATIVE)
          .id);

  // Empty nudge with answered_decision_ids MUST be rejected (cannot silently close decisions).
  EXPECT_FALSE(manager.nudge(id1, "   ", {"u1"}, DiscussionTimestamp(1120)));

  // Pending archive on id1 MUST NOT be silently overwritten by request_archive(id2).
  EXPECT_EQ(manager.request_archive(id1, DiscussionTimestamp(1130)),
            AgentArchiveOutcome::NEEDS_CONFIRMATION);
  DiscussionPendingArchive const pending1 = require_value(manager.pending_archive_details());
  std::uint64_t const gen1 = pending1.generation;
  EXPECT_EQ(pending1.id, id1);

  EXPECT_EQ(manager.request_archive(id2, DiscussionTimestamp(1140)),
            AgentArchiveOutcome::NEEDS_CONFIRMATION);
  DiscussionPendingArchive const pending2 = require_value(manager.pending_archive_details());
  EXPECT_EQ(pending2.id, id1);
  EXPECT_EQ(pending2.generation, gen1);

  // Cancelling id1 clears its pending archive confirmation cleanly (R3-H8).
  ASSERT_TRUE(manager.cancel_active_turn(id1, DiscussionTimestamp(1145)));
  EXPECT_FALSE(manager.pending_archive_details().has_value());

  // Clean up running workers before verifying paused dissent & reopen eligibility.
  manager.shutdown();

  // Paused RECOMMENDATION_WITH_DISSENT invalidated by new user nudge -> blocks handoff while
  // preserving historical approved_handoff_prompt provenance for its original revision (R3-M5)!
  Discussion dissent = create_discussion(
      DiscussionCreateRequest{
          .id = DiscussionId("disc-dissent"),
          .topic = "Dissent test",
          .location = loc,
          .mode = DiscussionMode::ITERATIVE,
      },
      DiscussionTimestamp(2000));
  dissent.state = AgentSessionState::SEEN_IDLE;
  dissent.burst_in_progress = false;
  dissent.paused = true;
  dissent.resolution_status = DiscussionResolutionStatus::RECOMMENDATION_WITH_DISSENT;
  dissent.current_brief = "Recommendation with dissent";
  dissent.approved_handoff_prompt = "Old approved prompt";
  dissent.handoff_summary_revision = dissent.summary_revision;
  EXPECT_FALSE(discussion_handoff_ineligible_reason(dissent).has_value());

  append_discussion_nudge(dissent, "Actually reconsider point p1", DiscussionTimestamp(2100));
  EXPECT_EQ(dissent.resolution_status, DiscussionResolutionStatus::UNVERIFIED_PENDING);
  EXPECT_EQ(dissent.approved_handoff_prompt, std::optional<std::string>("Old approved prompt"));
  EXPECT_NE(dissent.handoff_summary_revision, dissent.summary_revision);
  EXPECT_TRUE(discussion_handoff_ineligible_reason(dissent).has_value());

  // R3-H6: Complete 2-turn disagreement (Agy PROPOSE + Codex PUSHBACK, burst still in progress)
  // archived mid-burst MUST NOT fabricate settled RECOMMENDATION_WITH_DISSENT on reopen!
  Discussion two_turn_unfinished = create_discussion(
      DiscussionCreateRequest{
          .id = DiscussionId("disc-two-turn-unfinished"),
          .topic = "Two-turn unfinished disagreement",
          .location = loc,
          .mode = DiscussionMode::ITERATIVE,
      },
      DiscussionTimestamp(3000));
  DiscussionDispatchPlan const p1_plan =
      require_value(next_discussion_dispatch(two_turn_unfinished));
  mark_turn_dispatched(two_turn_unfinished, p1_plan, DiscussionTimestamp(3010));
  ParsedDiscussionTurnPayload prop_payload;
  prop_payload.verdict = DiscussionTurnVerdict::PROPOSAL;
  prop_payload.brief = "Use approach A";
  prop_payload.points = {
      DiscussionDecisionPoint{
          .id = DecisionPointId("p1"),
          .revision = 1U,
          .title = "Approach",
          .recommendation = "Approach A",
          .raised_by = AgentProvider::ANTIGRAVITY,
      },
  };
  prop_payload.point_stances = {
      DiscussionPointStance{
          .point_id = DecisionPointId("p1"),
          .revision = 1U,
          .provider = AgentProvider::ANTIGRAVITY,
          .stance = DiscussionPointStanceKind::SUPPORT,
          .rationale = "Simple",
      },
  };
  ASSERT_TRUE(apply_discussion_turn(two_turn_unfinished,
                                    DiscussionTurnCommitInput{
                                        .attempt_id = p1_plan.attempt_id,
                                        .provider = p1_plan.provider,
                                        .role = p1_plan.role,
                                        .payload = std::move(prop_payload),
                                        .stderr_diagnostics = {},
                                        .tool_denial_detected = false,
                                        .dispatched_nudge_sequence = p1_plan.max_nudge_sequence,
                                    },
                                    DiscussionTimestamp(3020)));

  DiscussionDispatchPlan const p2_plan =
      require_value(next_discussion_dispatch(two_turn_unfinished));
  mark_turn_dispatched(two_turn_unfinished, p2_plan, DiscussionTimestamp(3030));
  ParsedDiscussionTurnPayload push_payload;
  push_payload.verdict = DiscussionTurnVerdict::PUSHBACK;
  push_payload.disputed_decision = "p1";
  push_payload.point_stances = {
      DiscussionPointStance{
          .point_id = DecisionPointId("p1"),
          .revision = 1U,
          .provider = AgentProvider::CODEX,
          .stance = DiscussionPointStanceKind::DISSENT,
          .rationale = "Needs benchmarking",
          .alternative = "Approach B",
      },
  };
  ASSERT_TRUE(apply_discussion_turn(two_turn_unfinished,
                                    DiscussionTurnCommitInput{
                                        .attempt_id = p2_plan.attempt_id,
                                        .provider = p2_plan.provider,
                                        .role = p2_plan.role,
                                        .payload = std::move(push_payload),
                                        .stderr_diagnostics = {},
                                        .tool_denial_detected = false,
                                        .dispatched_nudge_sequence = p2_plan.max_nudge_sequence,
                                    },
                                    DiscussionTimestamp(3040)));
  // After Turn 2, both providers have stances on p1 with dissent, and burst_in_progress is true!
  ASSERT_EQ(two_turn_unfinished.turns.size(), 2U);
  ASSERT_TRUE(two_turn_unfinished.burst_in_progress);
  archive_discussion(two_turn_unfinished, DiscussionTimestamp(3100));
  EXPECT_FALSE(two_turn_unfinished.settled_before_archive);
  ASSERT_TRUE(reopen_archived_discussion(two_turn_unfinished, DiscussionTimestamp(3200)));
  EXPECT_EQ(two_turn_unfinished.resolution_status, DiscussionResolutionStatus::UNVERIFIED_PENDING);
  EXPECT_TRUE(discussion_handoff_ineligible_reason(two_turn_unfinished).has_value());

  // R4-H4: Genuine 6-turn capped dissent containing a pending point survives archive, store
  // reload, and reopen as handoff-eligible RECOMMENDATION_WITH_DISSENT (and post-steering
  // re-settlement preserves historical handoff provenance!).
  Discussion capped_dissent = create_discussion(
      DiscussionCreateRequest{
          .id = DiscussionId("disc-capped-dissent"),
          .topic = "Capped mixed-stance dissent",
          .location = loc,
          .participants = {AgentProvider::ANTIGRAVITY, AgentProvider::CODEX},
          .mode = DiscussionMode::ITERATIVE,
      },
      DiscussionTimestamp(3300));
  for (std::uint32_t turn = 1U; turn <= 6U; ++turn) {
    DiscussionDispatchPlan const plan = require_value(next_discussion_dispatch(capped_dissent));
    mark_turn_dispatched(capped_dissent, plan, DiscussionTimestamp(3300 + (turn * 20)));
    ParsedDiscussionTurnPayload payload;
    if (plan.role == DiscussionTurnRole::PROPOSER) {
      payload.verdict = DiscussionTurnVerdict::PROPOSAL;
      payload.brief = "Capped brief v" + std::to_string(turn);
      payload.refs = {"src/file.cc:" + std::to_string(turn)};
      payload.points = {
          DiscussionDecisionPoint{
              .id = DecisionPointId("p_agreed"),
              .revision = 1U,
              .title = "Agreed",
              .recommendation = "Option A",
          },
          DiscussionDecisionPoint{
              .id = DecisionPointId("p_pending"),
              .revision = 1U,
              .title = "Pending point",
              .recommendation = "TBD",
          },
          DiscussionDecisionPoint{
              .id = DecisionPointId("p_split"),
              .revision = 1U,
              .title = "Controversial",
              .recommendation = "Socket",
          },
      };
      payload.point_stances = {
          DiscussionPointStance{
              .point_id = DecisionPointId("p_agreed"),
              .revision = 1U,
              .provider = plan.provider,
              .stance = DiscussionPointStanceKind::SUPPORT,
              .rationale = "Clean",
          },
          DiscussionPointStance{
              .point_id = DecisionPointId("p_split"),
              .revision = 1U,
              .provider = plan.provider,
              .stance = DiscussionPointStanceKind::SUPPORT,
              .rationale = "Local",
          },
      };
    } else {
      payload.verdict = DiscussionTurnVerdict::PUSHBACK;
      payload.disputed_decision = "p_split";
      payload.evidence = "src/other.cc:" + std::to_string(turn);
      payload.resolution_condition = "Compare latency";
      payload.point_stances = {
          DiscussionPointStance{
              .point_id = DecisionPointId("p_agreed"),
              .revision = 1U,
              .provider = plan.provider,
              .stance = DiscussionPointStanceKind::SUPPORT,
              .rationale = "Agreed",
          },
          DiscussionPointStance{
              .point_id = DecisionPointId("p_split"),
              .revision = 1U,
              .provider = plan.provider,
              .stance = DiscussionPointStanceKind::DISSENT,
              .rationale = "Prefer pipe",
              .alternative = "Use stdin pipe",
          },
      };
    }
    ASSERT_TRUE(apply_discussion_turn(capped_dissent,
                                      DiscussionTurnCommitInput{
                                          .attempt_id = plan.attempt_id,
                                          .provider = plan.provider,
                                          .role = plan.role,
                                          .payload = std::move(payload),
                                          .stderr_diagnostics = {},
                                          .tool_denial_detected = false,
                                          .dispatched_nudge_sequence = plan.max_nudge_sequence,
                                      },
                                      DiscussionTimestamp(3310 + (turn * 20))));
  }
  ASSERT_EQ(capped_dissent.resolution_status,
            DiscussionResolutionStatus::RECOMMENDATION_WITH_DISSENT);
  ASSERT_FALSE(discussion_handoff_ineligible_reason(capped_dissent).has_value());

  // Record a historical handoff, then archive, persist, reload, and reopen!
  capped_dissent.approved_handoff_prompt =
      "Historical approved prompt rev " + std::to_string(capped_dissent.summary_revision);
  std::uint64_t const orig_handoff_rev = capped_dissent.summary_revision;
  capped_dissent.handoff_summary_revision = orig_handoff_rev;

  std::filesystem::path const persist_dir = unique_temp_dir("capped_dissent_reopen");
  DiscussionStore const persist_store(persist_dir / "discussions.pb");
  archive_discussion(capped_dissent, DiscussionTimestamp(3600));
  EXPECT_TRUE(capped_dissent.settled_before_archive);
  persist_store.save(std::vector<Discussion>{capped_dissent});

  std::vector<Discussion> const reloaded_list = persist_store.load();
  ASSERT_EQ(reloaded_list.size(), 1U);
  Discussion reloaded_dissent = reloaded_list.front();
  EXPECT_TRUE(reloaded_dissent.settled_before_archive);
  ASSERT_TRUE(reopen_archived_discussion(reloaded_dissent, DiscussionTimestamp(3700)));
  EXPECT_EQ(reloaded_dissent.resolution_status,
            DiscussionResolutionStatus::RECOMMENDATION_WITH_DISSENT);
  EXPECT_FALSE(discussion_handoff_ineligible_reason(reloaded_dissent).has_value());
  EXPECT_EQ(reloaded_dissent.handoff_summary_revision, orig_handoff_rev);
  EXPECT_EQ(reloaded_dissent.approved_handoff_prompt,
            "Historical approved prompt rev " + std::to_string(orig_handoff_rev));
  EXPECT_NE(reloaded_dissent.summary_revision, orig_handoff_rev);

  // Steering via nudge preserves historical handoff provenance while requiring re-settlement.
  append_discussion_nudge(reloaded_dissent, "Settle p_pending too", DiscussionTimestamp(3750));
  EXPECT_EQ(reloaded_dissent.approved_handoff_prompt,
            "Historical approved prompt rev " + std::to_string(orig_handoff_rev));
  EXPECT_EQ(reloaded_dissent.handoff_summary_revision, orig_handoff_rev);
  EXPECT_TRUE(discussion_handoff_ineligible_reason(reloaded_dissent).has_value());

  // Transcript pagination enforces byte budget on Turn 1 even with huge evidence/refs/diagnostics
  // and 20,000 protobuf-HTML-escaped '<' characters (R3-M1).
  Discussion huge_aux = create_discussion(
      DiscussionCreateRequest{
          .id = DiscussionId("disc-aux"),
          .topic = "Huge aux",
          .location = loc,
      },
      DiscussionTimestamp(4000));
  DiscussionTurn t1;
  t1.turn_number = 1U;
  t1.burst_number = 1U;
  t1.provider = AgentProvider::ANTIGRAVITY;
  t1.role = DiscussionTurnRole::PROPOSER;
  t1.verdict = DiscussionTurnVerdict::PROPOSAL;
  t1.prose = std::string(20000U, '<');
  t1.brief = std::string(30000U, '<');
  t1.evidence = std::string(30000U, '>');
  t1.stderr_diagnostics = std::string(30000U, '&');
  for (int i = 0; i < 200; ++i) {
    t1.refs.push_back("path/to/file_" + std::to_string(i) + "_" + std::string(120U, '<'));
  }
  huge_aux.turns.push_back(std::move(t1));

  DiscussionTranscriptPage const p = slice_discussion_transcript(
      huge_aux,
      DiscussionTranscriptPageRequest{.from_index = 0U, .max_turns = 5U, .max_bytes = 8192U});
  ASSERT_EQ(p.turns.size(), 1U);
  EXPECT_TRUE(p.has_more);
  EXPECT_EQ(p.next_index, 0U);
  EXPECT_GT(p.next_prose_byte_offset, 0U);
  // Each '<' expands to 6 bytes (\u003c) in protobuf JSON, so prose must be well below 1400 chars!
  EXPECT_LE(p.turns[0].turn.prose.size(), 1400U);
  EXPECT_LE(p.turns[0].turn.evidence.value_or("").size(), 1024U);
  EXPECT_LE(p.turns[0].turn.brief.value_or("").size(), 1024U);
  EXPECT_LE(p.turns[0].turn.stderr_diagnostics.size(), 1024U);
}

TEST(DiscussionManagerTest, HangingGitProbeTimesOutBoundedlyAndReapsChild) {
  std::filesystem::path const dir = unique_temp_dir("git_probe_timeout");
  std::filesystem::path const fake_repo = dir / "repo";
  std::filesystem::create_directories(fake_repo / ".git" / "objects");
  std::filesystem::create_directories(fake_repo / ".git" / "refs");
  {
    std::ofstream head(fake_repo / ".git" / "HEAD");
    head << "ref: refs/heads/main\n";
  }
  std::filesystem::path const pid_file = dir / "git.pid";
  std::filesystem::path const hung_git = write_executable_script(dir / "hung_git.sh",
                                                                 "#!/bin/sh\n"
                                                                 "printf '%s\\n' \"$$\" > '" +
                                                                     pid_file.string() +
                                                                     "'\n"
                                                                     "exec sleep 60\n");

  char const* const prev_env = std::getenv("MOE_DISCUSSION_GIT_EXECUTABLE");
  std::optional<std::string> saved_env =
      prev_env != nullptr ? std::optional<std::string>(prev_env) : std::nullopt;
  ASSERT_EQ(::setenv("MOE_DISCUSSION_GIT_EXECUTABLE", hung_git.c_str(), 1), 0);

  auto const t0 = std::chrono::steady_clock::now();
  std::string const repo_str = fake_repo.string();
  DiscussionLocationResolution const res = resolve_discussion_location(DiscussionLocationInput{
      .tray_key = "anonymous:1",
      .tray_label = "repo",
      .workspace_path = repo_str,
      .git_probe_timeout = std::chrono::milliseconds(150),
  });
  auto const elapsed =
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0);

  if (saved_env.has_value()) {
    ASSERT_EQ(::setenv("MOE_DISCUSSION_GIT_EXECUTABLE", saved_env->c_str(), 1), 0);
  } else {
    ASSERT_EQ(::unsetenv("MOE_DISCUSSION_GIT_EXECUTABLE"), 0);
  }

  DiscussionLocation const resolved_loc = require_value(res.location);
  EXPECT_FALSE(resolved_loc.is_git_repository);
  EXPECT_LT(elapsed.count(), 1500);
  if (std::filesystem::exists(pid_file)) {
    std::ifstream in(pid_file);
    int child_pid = 0;
    in >> child_pid;
    if (child_pid > 1) {
      EXPECT_EQ(::kill(child_pid, 0), -1);
    }
  }
}

TEST(DiscussionManagerTest, NoisyGitProbeAndGrandchildAreBoundedAndReaped) {
  std::filesystem::path const dir = unique_temp_dir("git_probe_noisy_grandchild");
  std::filesystem::path const fake_repo = dir / "repo";
  std::filesystem::create_directories(fake_repo / ".git" / "objects");
  std::filesystem::create_directories(fake_repo / ".git" / "refs");
  {
    std::ofstream head(fake_repo / ".git" / "HEAD");
    head << "ref: refs/heads/main\n";
  }
  std::filesystem::path const grandchild_pid_file = dir / "grandchild.pid";
  // Spawns a background sleep 60 grandchild (holding stdout open) while flooding > 100 KiB!
  std::filesystem::path const noisy_git = write_executable_script(
      dir / "noisy_git.sh",
      "#!/bin/sh\n"
      "sleep 60 &\n"
      "printf '%s\\n' \"$!\" > '" +
          grandchild_pid_file.string() +
          "'\n"
          "line='0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef'\n"
          "i=0\n"
          "while [ \"$i\" -lt 4000 ]; do\n"
          "  printf '%s\\n' \"$line\"\n"
          "  i=$((i + 1))\n"
          "done\n"
          "wait\n");

  char const* const prev_env = std::getenv("MOE_DISCUSSION_GIT_EXECUTABLE");
  std::optional<std::string> saved_env =
      prev_env != nullptr ? std::optional<std::string>(prev_env) : std::nullopt;
  ASSERT_EQ(::setenv("MOE_DISCUSSION_GIT_EXECUTABLE", noisy_git.c_str(), 1), 0);

  auto const t0 = std::chrono::steady_clock::now();
  std::string const repo_str = fake_repo.string();
  DiscussionLocationResolution const res = resolve_discussion_location(DiscussionLocationInput{
      .tray_key = "anonymous:1",
      .tray_label = "repo",
      .workspace_path = repo_str,
      .git_probe_timeout = std::chrono::milliseconds(3000),
  });
  auto const elapsed =
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0);

  if (saved_env.has_value()) {
    ASSERT_EQ(::setenv("MOE_DISCUSSION_GIT_EXECUTABLE", saved_env->c_str(), 1), 0);
  } else {
    ASSERT_EQ(::unsetenv("MOE_DISCUSSION_GIT_EXECUTABLE"), 0);
  }

  DiscussionLocation const resolved_loc = require_value(res.location);
  EXPECT_FALSE(resolved_loc.is_git_repository);
  // Bounded stdout cap (64 KiB) MUST terminate well before the 3000ms timeout!
  EXPECT_LT(elapsed.count(), 1500);
  if (std::filesystem::exists(grandchild_pid_file)) {
    std::ifstream in(grandchild_pid_file);
    int grandchild_pid = 0;
    in >> grandchild_pid;
    if (grandchild_pid > 1) {
      bool exited = false;
      for (int attempt = 0; attempt < 20; ++attempt) {
        if (::kill(grandchild_pid, 0) == -1 && errno == ESRCH) {
          exited = true;
          break;
        }
        ::poll(nullptr, 0, 20);
      }
      EXPECT_TRUE(exited) << "grandchild pid " << grandchild_pid << " must be reaped by SIGKILL";
    }
  }

  // R5-M2: Verify AsyncGitWorktreeProbe::poll_step() terminates and reaps non-blockingly (each
  // poll_step call returns immediately without synchronous 200ms sleep loops!).
  ASSERT_EQ(::setenv("MOE_DISCUSSION_GIT_EXECUTABLE", noisy_git.c_str(), 1), 0);
  AsyncGitWorktreeProbe nonblock_probe =
      AsyncGitWorktreeProbe::start(fake_repo, true, std::chrono::milliseconds(80));
  std::optional<bool> final_result;
  auto max_step_duration = std::chrono::milliseconds(0);
  auto const loop_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
  while (!final_result.has_value() && std::chrono::steady_clock::now() < loop_deadline) {
    auto const step_start = std::chrono::steady_clock::now();
    final_result = nonblock_probe.poll_step(step_start, /*shutdown_requested=*/false);
    auto const step_elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - step_start);
    max_step_duration = std::max(max_step_duration, step_elapsed);
    if (!final_result.has_value()) {
      ::poll(nullptr, 0, 5);
    }
  }
  if (saved_env.has_value()) {
    ASSERT_EQ(::setenv("MOE_DISCUSSION_GIT_EXECUTABLE", saved_env->c_str(), 1), 0);
  } else {
    ASSERT_EQ(::unsetenv("MOE_DISCUSSION_GIT_EXECUTABLE"), 0);
  }
  EXPECT_FALSE(require_value(final_result));
  EXPECT_LT(max_step_duration.count(), 100);

  // R6-M1: Explicit cancel() + subsequent nonblocking poll_step() reap MUST NOT block!
  ASSERT_EQ(::setenv("MOE_DISCUSSION_GIT_EXECUTABLE", noisy_git.c_str(), 1), 0);
  AsyncGitWorktreeProbe cancel_probe =
      AsyncGitWorktreeProbe::start(fake_repo, true, std::chrono::milliseconds(3000));
  auto const cancel_start = std::chrono::steady_clock::now();
  cancel_probe.cancel();
  auto const cancel_elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now() - cancel_start);
  std::optional<bool> cancel_reap;
  auto const cancel_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
  while (!cancel_reap.has_value() && std::chrono::steady_clock::now() < cancel_deadline) {
    cancel_reap = cancel_probe.poll_step(std::chrono::steady_clock::now(), false);
    if (!cancel_reap.has_value()) {
      ::poll(nullptr, 0, 5);
    }
  }
  if (saved_env.has_value()) {
    ASSERT_EQ(::setenv("MOE_DISCUSSION_GIT_EXECUTABLE", saved_env->c_str(), 1), 0);
  } else {
    ASSERT_EQ(::unsetenv("MOE_DISCUSSION_GIT_EXECUTABLE"), 0);
  }
  EXPECT_LT(cancel_elapsed.count(), 100);
  EXPECT_FALSE(require_value(cancel_reap));

  // R8-M3 + R10-M6 + R11-L1: Repeated move-assignments (> 8 replacements) with genuinely
  // surviving live unreaped child processes (using a silent sleeper immune to SIGPIPE on pipe
  // close) MUST retain every single PID simultaneously without abandonment, and shutdown MUST kill
  // and definitively reap all of them (ECHILD)!
  std::filesystem::path const sleep_git =
      write_executable_script(dir / "sleep_git.sh", "#!/bin/sh\nexec sleep 30\n");
  ASSERT_EQ(::setenv("MOE_DISCUSSION_GIT_EXECUTABLE", sleep_git.c_str(), 1), 0);
  {
    AsyncGitWorktreeProbe replaced =
        AsyncGitWorktreeProbe::start(fake_repo, true, std::chrono::milliseconds(3000));
    for (int i = 0; i < 12; ++i) {
      AsyncGitWorktreeProbeTestPeer::set_suppress_move_kill(replaced, true);
      AsyncGitWorktreeProbe replacement =
          AsyncGitWorktreeProbe::start(fake_repo, true, std::chrono::milliseconds(3000));
      replaced = std::move(replacement);
    }
    EXPECT_EQ(AsyncGitWorktreeProbeTestPeer::retained_unreaped_count(replaced), 12U);
    EXPECT_GT(AsyncGitWorktreeProbeTestPeer::active_child_pid(replaced), 0);
    AsyncGitWorktreeProbeTestPeer::set_suppress_move_kill(replaced, false);
    replaced.force_kill_and_reap_on_shutdown();
    EXPECT_EQ(AsyncGitWorktreeProbeTestPeer::retained_unreaped_count(replaced), 0U);
    EXPECT_LE(AsyncGitWorktreeProbeTestPeer::active_child_pid(replaced), 0);
  }
  int zombie_status = 0;
  errno = 0;
  EXPECT_EQ(::waitpid(-1, &zombie_status, WNOHANG), -1);
  EXPECT_EQ(errno, ECHILD);

  ASSERT_EQ(::setenv("MOE_DISCUSSION_GIT_EXECUTABLE", noisy_git.c_str(), 1), 0);

  std::vector<AsyncGitWorktreeProbe> batch;
  batch.reserve(6U);
  for (int i = 0; i < 6; ++i) {
    batch.push_back(AsyncGitWorktreeProbe::start(fake_repo, true, std::chrono::milliseconds(3000)));
  }
  std::vector<AsyncGitWorktreeProbe*> batch_ptrs;
  batch_ptrs.reserve(batch.size());
  for (AsyncGitWorktreeProbe& p : batch) {
    batch_ptrs.push_back(&p);
  }
  auto const batch_start = std::chrono::steady_clock::now();
  AsyncGitWorktreeProbe::force_kill_and_reap_all_on_shutdown(batch_ptrs);
  batch.clear();
  auto const batch_elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now() - batch_start);
  if (saved_env.has_value()) {
    ASSERT_EQ(::setenv("MOE_DISCUSSION_GIT_EXECUTABLE", saved_env->c_str(), 1), 0);
  } else {
    ASSERT_EQ(::unsetenv("MOE_DISCUSSION_GIT_EXECUTABLE"), 0);
  }
  EXPECT_LT(batch_elapsed.count(), 250);
  errno = 0;
  EXPECT_EQ(::waitpid(-1, &zombie_status, WNOHANG), -1);
  EXPECT_EQ(errno, ECHILD);
}

TEST(DiscussionManagerTest, ValidateDiscussionWorkspacePreservesTrailingWhitespaceVerbatim) {
  std::filesystem::path const dir = unique_temp_dir("trailing_ws");
  std::filesystem::path const plain_dir = dir / "project";
  std::filesystem::path const trailing_space_dir = dir / "project ";
  std::filesystem::create_directories(plain_dir);
  std::filesystem::create_directories(trailing_space_dir);

  std::string const trailing_str = trailing_space_dir.string();
  DiscussionWorkspaceValidation const validated =
      validate_discussion_workspace_path(DiscussionLocationInput{
          .tray_key = "anonymous:1",
          .tray_label = "ws",
          .workspace_path = trailing_str,
      });
  ASSERT_TRUE(validated.location.has_value()) << validated.error.value_or("");
  DiscussionLocation const& location = require_value(validated.location);
  EXPECT_EQ(location.workspace_path, std::filesystem::weakly_canonical(trailing_space_dir));
  EXPECT_NE(location.workspace_path, std::filesystem::weakly_canonical(plain_dir));
  EXPECT_TRUE(location.workspace_path.string().ends_with("project "));

  // R14-M2: Path-derived worktree tray keys ending in trailing whitespace MUST be preserved
  // verbatim as opaque identifiers (never trimmed onto a sibling tray key).
  std::string const plain_worktree_key =
      "worktree:" + std::filesystem::weakly_canonical(plain_dir).string();
  std::string const trailing_worktree_key =
      "worktree:" + std::filesystem::weakly_canonical(trailing_space_dir).string();
  DiscussionWorkspaceValidation const validated_wt =
      validate_discussion_workspace_path(DiscussionLocationInput{
          .tray_key = trailing_worktree_key,
          .tray_label = "project ",
          .workspace_path = trailing_str,
      });
  ASSERT_TRUE(validated_wt.location.has_value()) << validated_wt.error.value_or("");
  DiscussionLocation const& wt_location = require_value(validated_wt.location);
  EXPECT_EQ(wt_location.tray_key, trailing_worktree_key);
  EXPECT_NE(wt_location.tray_key, plain_worktree_key);
  EXPECT_EQ(wt_location.workspace_path, std::filesystem::weakly_canonical(trailing_space_dir));

  DiscussionWorkspaceValidation const whitespace_only =
      validate_discussion_workspace_path(DiscussionLocationInput{
          .tray_key = "anonymous:1",
          .tray_label = "ws",
          .workspace_path = "   \t  ",
      });
  EXPECT_FALSE(whitespace_only.location.has_value());
}

TEST(DiscussionManagerTest, SynthesisEndToEndBothCompletionOrdersAndFollowUpBurst) {
  // Helper builds fake Agy and fake Codex scripts that distinguish CONTRIBUTOR (plain prose) from
  // SYNTHESIZER (structured JSON trailer) by inspecting the prompt text, record call counts, and
  // wait on optional release files so completion order is 100% deterministic.
  auto run_order_scenario = [](std::string const& name, bool const agy_first,
                               AgentProvider const manager_provider) {
    std::filesystem::path const dir = unique_temp_dir(name);
    std::filesystem::path const workspace = dir / "ws";
    std::filesystem::create_directories(workspace);
    std::filesystem::path const store_file = dir / "discussions.pb";
    std::filesystem::path const agy_ready = dir / "agy.ready";
    std::filesystem::path const codex_ready = dir / "codex.ready";
    std::filesystem::path const agy_release = dir / "agy.release";
    std::filesystem::path const codex_release = dir / "codex.release";
    std::filesystem::path const agy_contrib_count = dir / "agy_contrib.count";
    std::filesystem::path const codex_contrib_count = dir / "codex_contrib.count";
    std::filesystem::path const synth_count = dir / "synth.count";
    std::filesystem::path const synth_last_prompt = dir / "synth_last_prompt.txt";

    std::filesystem::path const fake_agy = write_executable_script(
        dir / "fake_agy.sh",
        "#!/bin/sh\n"
        "prompt=''\n"
        "while [ $# -gt 0 ]; do\n"
        "  if [ \"$1\" = '-p' ] && [ $# -ge 2 ]; then prompt=\"$2\"; shift 2; continue; fi\n"
        "  shift\n"
        "done\n"
        "if printf '%s' \"$prompt\" | grep -q 'acting as Synthesis Manager'; then\n"
        "  printf '%s' \"$prompt\" > '" +
            synth_last_prompt.string() +
            "'\n"
            "  n=0\n"
            "  if [ -f '" +
            synth_count.string() + "' ]; then n=$(cat '" + synth_count.string() +
            "'); fi\n"
            "  n=$((n + 1))\n"
            "  printf '%s' \"$n\" > '" +
            synth_count.string() +
            "'\n"
            "  printf '{\"event\":\"result\",\"result\":{\"conversation_id\":\"a-s-%s\","
            "\"status\":\"SUCCESS\",\"response\":\"Synthesis pass %s\\\\n```json\\\\n"
            "{\\\\\"verdict\\\\\":\\\\\"PROPOSAL\\\\\",\\\\\"brief\\\\\":\\\\\"Agy synthesized "
            "brief v%s\\\\\","
            "\\\\\"points\\\\\":[{\\\\\"point_id\\\\\":\\\\\"p1\\\\\",\\\\\"revision\\\\\":%s,"
            "\\\\\"title\\\\\":\\\\\"Architecture\\\\\",\\\\\"recommendation\\\\\":\\\\\"Unified "
            "v%s\\\\\"}],"
            "\\\\\"point_stances\\\\\":[{\\\\\"point_id\\\\\":\\\\\"p1\\\\\",\\\\\"revision\\\\\":"
            "%s,"
            "\\\\\"stance\\\\\":\\\\\"support\\\\\",\\\\\"rationale\\\\\":\\\\\"Merged both "
            "drafts\\\\\"}]}"
            "\\\\n```\"}}\\n' \"$n\" \"$n\" \"$n\" \"$n\" \"$n\" \"$n\"\n"
            "  exit 0\n"
            "fi\n"
            ": > '" +
            agy_ready.string() +
            ".tmp'\n"
            "mv '" +
            agy_ready.string() + ".tmp' '" + agy_ready.string() +
            "'\n"
            "while [ ! -f '" +
            agy_release.string() +
            "' ]; do sleep 0.01; done\n"
            "c=0\n"
            "if [ -f '" +
            agy_contrib_count.string() + "' ]; then c=$(cat '" + agy_contrib_count.string() +
            "'); fi\n"
            "c=$((c + 1))\n"
            "printf '%s' \"$c\" > '" +
            agy_contrib_count.string() +
            "'\n"
            "printf '%s\\n' '{\"event\":\"result\",\"result\":{\"conversation_id\":\"a-c\","
            "\"status\":\"SUCCESS\",\"response\":\"Agy plain prose draft without json.\"}}'\n");

    std::filesystem::path const fake_codex = write_executable_script(
        dir / "fake_codex.sh",
        "#!/bin/sh\n"
        "out=''\n"
        "while [ $# -gt 0 ]; do\n"
        "  if [ \"$1\" = '-o' ] && [ $# -ge 2 ]; then out=\"$2\"; shift 2; continue; fi\n"
        "  shift\n"
        "done\n"
        "prompt=$(cat)\n"
        "if printf '%s' \"$prompt\" | grep -q 'acting as Synthesis Manager'; then\n"
        "  printf '%s' \"$prompt\" > '" +
            synth_last_prompt.string() +
            "'\n"
            "  n=0\n"
            "  if [ -f '" +
            synth_count.string() + "' ]; then n=$(cat '" + synth_count.string() +
            "'); fi\n"
            "  n=$((n + 1))\n"
            "  printf '%s' \"$n\" > '" +
            synth_count.string() +
            "'\n"
            "  cat <<EOF > \"$out\"\n"
            "Codex synthesis pass $n\n"
            "\\`\\`\\`json\n"
            "{\"verdict\":\"PROPOSAL\",\"brief\":\"Codex synthesized brief v$n\","
            "\"points\":[{\"point_id\":\"p1\",\"revision\":$n,\"title\":\"Architecture\","
            "\"recommendation\":\"Unified v$n\"}],"
            "\"point_stances\":[{\"point_id\":\"p1\",\"revision\":$n,\"stance\":\"support\","
            "\"rationale\":\"Merged both drafts\"}]}\n"
            "\\`\\`\\`\n"
            "EOF\n"
            "  printf '%s\\n' '{\"type\":\"turn.completed\"}'\n"
            "  exit 0\n"
            "fi\n"
            ": > '" +
            codex_ready.string() +
            ".tmp'\n"
            "mv '" +
            codex_ready.string() + ".tmp' '" + codex_ready.string() +
            "'\n"
            "while [ ! -f '" +
            codex_release.string() +
            "' ]; do sleep 0.01; done\n"
            "c=0\n"
            "if [ -f '" +
            codex_contrib_count.string() + "' ]; then c=$(cat '" + codex_contrib_count.string() +
            "'); fi\n"
            "c=$((c + 1))\n"
            "printf '%s' \"$c\" > '" +
            codex_contrib_count.string() +
            "'\n"
            "printf '%s\\n' 'Codex plain prose draft without json.' > \"$out\"\n"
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

    DiscussionCreateOutcome const created = manager.create_and_start(
        "Parallel synthesis design", loc, {AgentProvider::ANTIGRAVITY, AgentProvider::CODEX},
        DiscussionTimestamp(1100), std::nullopt, DiscussionMode::SYNTHESIS, manager_provider);
    DiscussionId const id = require_value(created.id);

    // Both parallel contributors must start concurrently!
    auto const ready_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while ((!std::filesystem::exists(agy_ready) || !std::filesystem::exists(codex_ready)) &&
           std::chrono::steady_clock::now() < ready_deadline) {
      ::poll(nullptr, 0, 10);
    }
    ASSERT_TRUE(std::filesystem::exists(agy_ready));
    ASSERT_TRUE(std::filesystem::exists(codex_ready));
    ASSERT_EQ(manager.find(id)->active_turns.size(), 2U);

    // Release first contributor and poll until 1 turn commits; synthesizer MUST NOT dispatch yet.
    auto touch = [](std::filesystem::path const& path) {
      std::ofstream out(path);
      out << "go\n";
    };
    touch(agy_first ? agy_release : codex_release);
    auto const step1_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    std::int64_t ts = 1200;
    while (manager.find(id)->turns.empty() && std::chrono::steady_clock::now() < step1_deadline) {
      pollfd pfd{.fd = manager.notification_descriptor().value(), .events = POLLIN, .revents = 0};
      if (::poll(&pfd, 1, 50) > 0 && (pfd.revents & POLLIN) != 0) {
        static_cast<void>(manager.poll_completed_turns(DiscussionTimestamp(ts)));
        ts += 50;
      }
    }
    ASSERT_EQ(manager.find(id)->turns.size(), 1U);
    EXPECT_EQ(manager.find(id)->turns[0].provider,
              agy_first ? AgentProvider::ANTIGRAVITY : AgentProvider::CODEX);
    EXPECT_EQ(manager.find(id)->active_turns.size(), 1U);
    EXPECT_FALSE(std::filesystem::exists(synth_count));

    // Release second contributor -> Burst-1 synthesizer dispatches exactly once -> SYNTHESIZED.
    touch(agy_first ? codex_release : agy_release);
    pump_until_settled(manager, id, std::chrono::seconds(5));

    Discussion const* const settled = manager.find(id);
    ASSERT_NE(settled, nullptr);
    EXPECT_EQ(settled->state, AgentSessionState::UNREAD_FINISHED);
    EXPECT_EQ(settled->resolution_status, DiscussionResolutionStatus::SYNTHESIZED);
    EXPECT_FALSE(discussion_handoff_ineligible_reason(*settled).has_value());
    ASSERT_EQ(settled->turns.size(), 3U);
    EXPECT_EQ(settled->turns[2].role, DiscussionTurnRole::SYNTHESIZER);
    EXPECT_EQ(settled->turns[2].provider, manager_provider);

    auto read_count = [](std::filesystem::path const& p) {
      std::ifstream in(p);
      std::string s;
      std::getline(in, s);
      return s;
    };
    EXPECT_EQ(read_count(agy_contrib_count), "1");
    EXPECT_EQ(read_count(codex_contrib_count), "1");
    EXPECT_EQ(read_count(synth_count), "1");
    {
      std::ifstream prompt_in(synth_last_prompt);
      std::string const prompt_text((std::istreambuf_iterator<char>(prompt_in)),
                                    std::istreambuf_iterator<char>());
      EXPECT_NE(prompt_text.find("Agy plain prose draft without json."), std::string::npos);
      EXPECT_NE(prompt_text.find("Codex plain prose draft without json."), std::string::npos);
    }

    // Burst 2 follow-up nudge runs ONLY the manager synthesizer (contributors MUST NOT rerun!).
    ASSERT_TRUE(manager.nudge(id, "Add timeout budget details.", {}, DiscussionTimestamp(4000)));
    pump_until_settled(manager, id, std::chrono::seconds(5));
    Discussion const* const after_b2 = manager.find(id);
    ASSERT_NE(after_b2, nullptr);
    EXPECT_EQ(after_b2->burst_number, 2U);
    EXPECT_EQ(after_b2->resolution_status, DiscussionResolutionStatus::SYNTHESIZED);
    ASSERT_EQ(after_b2->turns.size(), 4U);
    EXPECT_EQ(after_b2->turns[3].role, DiscussionTurnRole::SYNTHESIZER);
    EXPECT_EQ(after_b2->turns[3].provider, manager_provider);
    EXPECT_EQ(read_count(agy_contrib_count), "1");
    EXPECT_EQ(read_count(codex_contrib_count), "1");
    EXPECT_EQ(read_count(synth_count), "2");
  };

  run_order_scenario("synth_agy_first_agy_mgr", /*agy_first=*/true, AgentProvider::ANTIGRAVITY);
  run_order_scenario("synth_codex_first_codex_mgr", /*agy_first=*/false, AgentProvider::CODEX);
}

TEST(DiscussionManagerTest,
     SynthesisMixedBatchFailurePartialLaunchRestartAndArchiveReopenNudgeRecovery) {
  std::filesystem::path const dir = unique_temp_dir("synth_recovery_suite");
  std::filesystem::path const workspace = dir / "ws";
  std::filesystem::create_directories(workspace);
  std::filesystem::path const store_file = dir / "state" / "discussions.pb";

  std::filesystem::path const agy_contrib_count = dir / "agy_c.count";
  std::filesystem::path const agy_done = dir / "agy.done";
  std::filesystem::path const codex_contrib_count = dir / "codex_c.count";
  std::filesystem::path const synth_prompt_log = dir / "synth_prompt.txt";
  std::filesystem::path const codex_mode_file = dir / "codex.mode";
  std::filesystem::path const codex_ready = dir / "codex.ready";

  // Agy always succeeds (plain prose for contributor, structured JSON for synthesizer).
  std::filesystem::path const fake_agy = write_executable_script(
      dir / "fake_agy.sh",
      "#!/bin/sh\n"
      "prompt=''\n"
      "while [ $# -gt 0 ]; do\n"
      "  if [ \"$1\" = '-p' ] && [ $# -ge 2 ]; then prompt=\"$2\"; shift 2; continue; fi\n"
      "  shift\n"
      "done\n"
      "if printf '%s' \"$prompt\" | grep -q 'acting as Synthesis Manager'; then\n"
      "  printf '%s' \"$prompt\" > '" +
          synth_prompt_log.string() +
          "'\n"
          "  printf '%s\\n' '{\"event\":\"result\",\"result\":{\"conversation_id\":\"a-s\","
          "\"status\":\"SUCCESS\",\"response\":\"Merged drafts\\n```json\\n"
          "{\\\"verdict\\\":\\\"PROPOSAL\\\",\\\"brief\\\":\\\"Recovered synthesis brief\\\","
          "\\\"points\\\":[{\\\"point_id\\\":\\\"p1\\\",\\\"revision\\\":1,"
          "\\\"title\\\":\\\"Recovery\\\",\\\"recommendation\\\":\\\"Preserve drafts\\\"}],"
          "\\\"point_stances\\\":[{\\\"point_id\\\":\\\"p1\\\",\\\"revision\\\":1,"
          "\\\"stance\\\":\\\"support\\\",\\\"rationale\\\":\\\"Clean\\\"}]}\\n```\"}}'\n"
          "  exit 0\n"
          "fi\n"
          "c=0\n"
          "if [ -f '" +
          agy_contrib_count.string() + "' ]; then c=$(cat '" + agy_contrib_count.string() +
          "'); fi\n"
          "c=$((c + 1))\n"
          "printf '%s' \"$c\" > '" +
          agy_contrib_count.string() +
          "'\n"
          "printf '%s\\n' '{\"event\":\"result\",\"result\":{\"conversation_id\":\"a-c\","
          "\"status\":\"SUCCESS\",\"response\":\"Agy committed draft preserved.\"}}'\n"
          ": > '" +
          agy_done.string() +
          ".tmp'\n"
          "mv '" +
          agy_done.string() + ".tmp' '" + agy_done.string() + "'\n");

  // Codex behavior is controlled by codex.mode: "fail", "hang", or "ok".
  std::filesystem::path const fake_codex = write_executable_script(
      dir / "fake_codex.sh",
      "#!/bin/sh\n"
      "out=''\n"
      "while [ $# -gt 0 ]; do\n"
      "  if [ \"$1\" = '-o' ] && [ $# -ge 2 ]; then out=\"$2\"; shift 2; continue; fi\n"
      "  shift\n"
      "done\n"
      "cat >/dev/null\n"
      "mode=$(cat '" +
          codex_mode_file.string() +
          "' 2>/dev/null || echo ok)\n"
          "if [ \"$mode\" = 'fail' ]; then\n"
          "  while [ ! -f '" +
          agy_done.string() +
          "' ]; do sleep 0.01; done\n"
          "  sleep 0.05\n"
          "  echo 'simulated codex outage' >&2\n"
          "  exit 1\n"
          "fi\n"
          "if [ \"$mode\" = 'hang' ]; then\n"
          "  trap 'exit 0' TERM INT\n"
          "  : > '" +
          codex_ready.string() +
          ".tmp'\n"
          "  mv '" +
          codex_ready.string() + ".tmp' '" + codex_ready.string() +
          "'\n"
          "  sleep 10 &\n"
          "  wait $!\n"
          "  exit 0\n"
          "fi\n"
          "c=0\n"
          "if [ -f '" +
          codex_contrib_count.string() + "' ]; then c=$(cat '" + codex_contrib_count.string() +
          "'); fi\n"
          "c=$((c + 1))\n"
          "printf '%s' \"$c\" > '" +
          codex_contrib_count.string() +
          "'\n"
          "printf '%s\\n' 'Codex recovered draft.' > \"$out\"\n"
          "printf '%s\\n' '{\"type\":\"turn.completed\"}'\n");

  auto set_codex_mode = [&](std::string const& m) {
    std::ofstream out(codex_mode_file, std::ios::trunc);
    out << m;
  };
  auto read_count = [](std::filesystem::path const& p) {
    std::ifstream in(p);
    std::string s;
    std::getline(in, s);
    return s;
  };

  DiscussionProviderCommandConfig config;
  config.commands.antigravity = {fake_agy.string()};
  config.commands.codex = {fake_codex.string()};
  config.scratch_directory = dir / "scratch";
  config.cancel_grace_period = std::chrono::seconds(5);

  std::string const ws_str = workspace.string();
  DiscussionLocation const loc =
      require_value(resolve_discussion_location(
                        {.tray_key = "anonymous:1", .tray_label = "ws", .workspace_path = ws_str})
                        .location);

  // 1. Partial mid-batch worker launch failure rolls back cleanly, then mixed success+failure
  // preserves Agy's committed draft, and retry runs ONLY missing Codex before synthesis!
  {
    set_codex_mode("fail");
    DiscussionManager manager =
        DiscussionManager::load_or_recover(store_file, config, DiscussionTimestamp(1000));
    int hook_calls = 0;
    manager.set_worker_start_hook_for_test([&hook_calls]() {
      ++hook_calls;
      if (hook_calls == 2) {
        throw std::runtime_error("mid-batch thread spawn failure");
      }
    });
    DiscussionId const id =
        require_value(manager
                          .create_and_start("Mixed batch & partial launch", loc,
                                            {AgentProvider::ANTIGRAVITY, AgentProvider::CODEX},
                                            DiscussionTimestamp(1100))
                          .id);
    EXPECT_EQ(manager.find(id)->state, AgentSessionState::NEEDS_ACTION);
    EXPECT_EQ(manager.find(id)->resolution_status, DiscussionResolutionStatus::OPERATIONAL_FAILURE);
    EXPECT_TRUE(manager.find(id)->active_turns.empty());

    // Wait briefly if rolled-back worker #1 is exiting, then clear hook and retry.
    auto const drain_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (manager.has_in_flight_worker(id) && std::chrono::steady_clock::now() < drain_deadline) {
      ::poll(nullptr, 0, 10);
    }
    manager.set_worker_start_hook_for_test(nullptr);
    std::error_code ignored;
    std::filesystem::remove(agy_contrib_count, ignored);
    std::filesystem::remove(agy_done, ignored);
    std::filesystem::remove(codex_contrib_count, ignored);

    // Retry with Agy succeeding and Codex failing -> Agy's draft commits & is preserved!
    ASSERT_TRUE(manager.retry(id, DiscussionTimestamp(1200)));
    pump_until_settled(manager, id, std::chrono::seconds(5));
    Discussion const* const after_fail = manager.find(id);
    ASSERT_NE(after_fail, nullptr);
    EXPECT_EQ(after_fail->state, AgentSessionState::NEEDS_ACTION);
    EXPECT_EQ(after_fail->resolution_status, DiscussionResolutionStatus::OPERATIONAL_FAILURE);
    ASSERT_EQ(after_fail->turns.size(), 1U);
    EXPECT_EQ(after_fail->turns[0].provider, AgentProvider::ANTIGRAVITY);
    EXPECT_EQ(after_fail->turns[0].role, DiscussionTurnRole::CONTRIBUTOR);
    EXPECT_EQ(read_count(agy_contrib_count), "1");

    // Fix Codex and retry -> runs ONLY missing Codex (Agy contributor count stays 1!), then
    // dispatches manager Agy synthesizer -> SYNTHESIZED.
    set_codex_mode("ok");
    ASSERT_TRUE(manager.retry(id, DiscussionTimestamp(1300)));
    pump_until_settled(manager, id, std::chrono::seconds(5));
    Discussion const* const settled = manager.find(id);
    ASSERT_NE(settled, nullptr);
    EXPECT_EQ(settled->state, AgentSessionState::UNREAD_FINISHED);
    EXPECT_EQ(settled->resolution_status, DiscussionResolutionStatus::SYNTHESIZED);
    EXPECT_EQ(settled->turns.size(), 3U);
    EXPECT_EQ(read_count(agy_contrib_count), "1");
    EXPECT_EQ(read_count(codex_contrib_count), "1");
  }

  // 2. End-to-end p5 regression: archive after 1 contributor commits -> reopen -> user nudge ->
  // runs ONLY missing contributor (never rerunning committed Agy!) -> Burst-1 synthesizer sees
  // both drafts + user nudge -> settles cleanly to SYNTHESIZED!
  {
    std::filesystem::path const p5_store = dir / "state" / "p5_discussions.pb";
    std::error_code ignored;
    std::filesystem::remove(agy_contrib_count, ignored);
    std::filesystem::remove(agy_done, ignored);
    std::filesystem::remove(codex_contrib_count, ignored);
    std::filesystem::remove(codex_ready, ignored);
    std::filesystem::remove(synth_prompt_log, ignored);
    set_codex_mode("hang");

    DiscussionManager manager =
        DiscussionManager::load_or_recover(p5_store, config, DiscussionTimestamp(2000));
    DiscussionId const id =
        require_value(manager
                          .create_and_start("Archive mid-Burst-1 recovery", loc,
                                            {AgentProvider::ANTIGRAVITY, AgentProvider::CODEX},
                                            DiscussionTimestamp(2100))
                          .id);

    // Wait for Agy draft to commit while Codex is still hanging.
    auto const wait_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    std::int64_t ts = 2200;
    while ((manager.find(id)->turns.empty() || !std::filesystem::exists(codex_ready)) &&
           std::chrono::steady_clock::now() < wait_deadline) {
      pollfd pfd{.fd = manager.notification_descriptor().value(), .events = POLLIN, .revents = 0};
      if (::poll(&pfd, 1, 50) > 0 && (pfd.revents & POLLIN) != 0) {
        static_cast<void>(manager.poll_completed_turns(DiscussionTimestamp(ts)));
        ts += 50;
      }
    }
    ASSERT_EQ(manager.find(id)->turns.size(), 1U);
    EXPECT_EQ(manager.find(id)->turns[0].provider, AgentProvider::ANTIGRAVITY);
    EXPECT_EQ(read_count(agy_contrib_count), "1");

    // Archive mid-Burst-1 (requires confirmation while Codex is running).
    EXPECT_EQ(manager.request_archive(id, DiscussionTimestamp(2300)),
              AgentArchiveOutcome::NEEDS_CONFIRMATION);
    ASSERT_TRUE(manager.resolve_archive_confirmation(true, DiscussionTimestamp(2350)));
    EXPECT_EQ(manager.find(id)->state, AgentSessionState::ARCHIVED);

    // Wait for cancelled Codex worker to exit cleanly before reopening and nudging.
    auto const exit_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (manager.has_in_flight_worker(id) && std::chrono::steady_clock::now() < exit_deadline) {
      static_cast<void>(manager.poll_completed_turns(DiscussionTimestamp(2380)));
      ::poll(nullptr, 0, 10);
    }

    // Reopen, let Codex succeed now, and send user nudge!
    ASSERT_TRUE(manager.reopen_archived(id, DiscussionTimestamp(2400)));
    set_codex_mode("ok");
    ASSERT_TRUE(
        manager.nudge(id, "Ensure zero data loss on restart.", {}, DiscussionTimestamp(2500)));
    pump_until_settled(manager, id, std::chrono::seconds(5));

    Discussion const* const settled = manager.find(id);
    ASSERT_NE(settled, nullptr);
    EXPECT_EQ(settled->state, AgentSessionState::UNREAD_FINISHED);
    EXPECT_EQ(settled->resolution_status, DiscussionResolutionStatus::SYNTHESIZED);
    EXPECT_EQ(settled->burst_number, 1U);
    EXPECT_EQ(settled->turns.size(), 3U);
    // Agy contributor was NEVER rerun!
    EXPECT_EQ(read_count(agy_contrib_count), "1");
    EXPECT_EQ(read_count(codex_contrib_count), "1");
    {
      std::ifstream prompt_in(synth_prompt_log);
      std::string const prompt_text((std::istreambuf_iterator<char>(prompt_in)),
                                    std::istreambuf_iterator<char>());
      EXPECT_NE(prompt_text.find("Agy committed draft preserved."), std::string::npos);
      EXPECT_NE(prompt_text.find("Codex recovered draft."), std::string::npos);
      EXPECT_NE(prompt_text.find("Ensure zero data loss on restart."), std::string::npos);
    }
  }

  // 3. Restart recovery mid-Burst-1 after 1 contributor committed preserves committed draft on
  // reload and runs ONLY the missing contributor upon retry.
  {
    std::filesystem::path const r_store = dir / "state" / "restart_discussions.pb";
    std::error_code ignored;
    std::filesystem::remove(agy_contrib_count, ignored);
    std::filesystem::remove(agy_done, ignored);
    std::filesystem::remove(codex_contrib_count, ignored);
    std::filesystem::remove(codex_ready, ignored);
    set_codex_mode("hang");

    DiscussionId id("unset");
    {
      DiscussionManager manager =
          DiscussionManager::load_or_recover(r_store, config, DiscussionTimestamp(3000));
      id = require_value(manager
                             .create_and_start("Restart mid-Burst-1", loc,
                                               {AgentProvider::ANTIGRAVITY, AgentProvider::CODEX},
                                               DiscussionTimestamp(3100))
                             .id);
      auto const wait_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
      std::int64_t ts = 3200;
      while ((manager.find(id)->turns.empty() || !std::filesystem::exists(codex_ready)) &&
             std::chrono::steady_clock::now() < wait_deadline) {
        pollfd pfd{.fd = manager.notification_descriptor().value(), .events = POLLIN, .revents = 0};
        if (::poll(&pfd, 1, 50) > 0 && (pfd.revents & POLLIN) != 0) {
          static_cast<void>(manager.poll_completed_turns(DiscussionTimestamp(ts)));
          ts += 50;
        }
      }
      ASSERT_EQ(manager.find(id)->turns.size(), 1U);
      // Drop manager without cancelling/settling to simulate abrupt process restart.
    }

    set_codex_mode("ok");
    DiscussionManager reloaded =
        DiscussionManager::load_or_recover(r_store, config, DiscussionTimestamp(4000));
    Discussion const* const interrupted = reloaded.find(id);
    ASSERT_NE(interrupted, nullptr);
    EXPECT_EQ(interrupted->state, AgentSessionState::NEEDS_ACTION);
    EXPECT_EQ(interrupted->resolution_status, DiscussionResolutionStatus::INTERRUPTED);
    EXPECT_EQ(interrupted->turns.size(), 1U);
    EXPECT_TRUE(interrupted->active_turns.empty());

    ASSERT_TRUE(reloaded.retry(id, DiscussionTimestamp(4100)));
    pump_until_settled(reloaded, id, std::chrono::seconds(5));
    Discussion const* const settled = reloaded.find(id);
    ASSERT_NE(settled, nullptr);
    EXPECT_EQ(settled->resolution_status, DiscussionResolutionStatus::SYNTHESIZED);
    EXPECT_EQ(settled->turns.size(), 3U);
    EXPECT_EQ(read_count(agy_contrib_count), "1");
    EXPECT_EQ(read_count(codex_contrib_count), "1");
  }
}

}  // namespace
}  // namespace moe::parent
