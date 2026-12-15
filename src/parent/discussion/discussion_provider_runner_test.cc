#include "src/parent/discussion/discussion_provider_runner.h"

#include <gtest/gtest.h>
#include <sys/stat.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "src/parent/discussion/discussion_prompt_builder.h"
#include "src/parent/discussion/discussion_reducer.h"
#include "src/parent/discussion/discussion_store.h"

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
  std::filesystem::path const dir = base / ("moe_discussion_runner_test_" + name);
  std::error_code ignored;
  std::filesystem::remove_all(dir, ignored);
  std::filesystem::create_directories(dir);
  return dir;
}

std::filesystem::path write_executable_script(std::filesystem::path const& path,
                                              std::string const& body) {
  std::ofstream out(path);
  out << "#!/bin/sh\n" << body;
  out.close();
  ::chmod(path.c_str(), 0700);
  return path;
}

bool contains_arg(std::vector<std::string> const& argv, std::string const& needle) {
  return std::ranges::find(argv, needle) != argv.end();
}

TEST(DiscussionProviderCommandBuilderTest, BuildsCodexGitAndNonGitCommands) {
  std::filesystem::path const scratch = unique_temp_dir("cmd_codex") / "private";
  DiscussionProviderCommandConfig config;
  config.scratch_directory = scratch;

  DiscussionLocation git_loc{
      .tray_key = "worktree:/tmp/repo",
      .tray_label = "repo",
      .workspace_path = "/tmp/repo",
      .is_git_repository = true,
  };
  BuiltProviderTurnCommand const git_cmd =
      build_provider_turn_command(AgentProvider::CODEX, git_loc, "hello", config);
  EXPECT_TRUE(contains_arg(git_cmd.argv, "exec"));
  EXPECT_TRUE(contains_arg(git_cmd.argv, "--sandbox"));
  EXPECT_TRUE(contains_arg(git_cmd.argv, "read-only"));
  EXPECT_TRUE(contains_arg(git_cmd.argv, "--ephemeral"));
  EXPECT_TRUE(contains_arg(git_cmd.argv, "--json"));
  EXPECT_TRUE(contains_arg(git_cmd.argv, R"(approval_policy="never")"));
  EXPECT_FALSE(contains_arg(git_cmd.argv, "--skip-git-repo-check"));
  EXPECT_EQ(git_cmd.argv.back(), "-");
  EXPECT_EQ(git_cmd.stdin_payload, "hello");
  cleanup_built_turn_command_files(git_cmd);

  DiscussionLocation non_git_loc = git_loc;
  non_git_loc.is_git_repository = false;
  BuiltProviderTurnCommand const non_git_cmd =
      build_provider_turn_command(AgentProvider::CODEX, non_git_loc, "hello", config);
  EXPECT_TRUE(contains_arg(non_git_cmd.argv, "--skip-git-repo-check"));
  cleanup_built_turn_command_files(non_git_cmd);
}

TEST(DiscussionProviderCommandBuilderTest, BuildsAgyAndClaudeCommandsWithVerifiedReadOnlySettings) {
  std::filesystem::path const scratch = unique_temp_dir("cmd_agy_claude") / "private";
  DiscussionProviderCommandConfig config;
  config.scratch_directory = scratch;
  config.turn_timeout = std::chrono::seconds(45);

  DiscussionLocation loc{
      .tray_key = "worktree:/tmp/repo",
      .tray_label = "repo",
      .workspace_path = "/tmp/repo",
      .is_git_repository = true,
  };

  BuiltProviderTurnCommand const agy_cmd =
      build_provider_turn_command(AgentProvider::ANTIGRAVITY, loc, "design it", config);
  EXPECT_FALSE(contains_arg(agy_cmd.argv, "--mode"));
  EXPECT_TRUE(contains_arg(agy_cmd.argv, "--disable-slash-commands"));
  EXPECT_TRUE(contains_arg(agy_cmd.argv, "--sandbox"));
  EXPECT_TRUE(contains_arg(agy_cmd.argv, "--output-format"));
  EXPECT_TRUE(contains_arg(agy_cmd.argv, "stream-json"));
  EXPECT_TRUE(contains_arg(agy_cmd.argv, "--print-timeout"));
  EXPECT_TRUE(contains_arg(agy_cmd.argv, "45s"));
  auto const settings_it = std::ranges::find(agy_cmd.argv, "--settings");
  ASSERT_NE(settings_it, agy_cmd.argv.end());
  ASSERT_NE(std::next(settings_it), agy_cmd.argv.end());
  std::string const& settings_json = *std::next(settings_it);
  EXPECT_NE(settings_json.find("\"toolPermission\":\"proceed-in-sandbox\""), std::string::npos);
  EXPECT_NE(settings_json.find("\"write_file(*)\""), std::string::npos);
  EXPECT_NE(settings_json.find("\"write_file(/tmp/repo)\""), std::string::npos);
  EXPECT_EQ(settings_json.find("\"command(*)\""), std::string::npos);
  EXPECT_NE(settings_json.find("\"mcp(*)\""), std::string::npos);
  EXPECT_FALSE(contains_arg(agy_cmd.argv, "--json-schema"));
  EXPECT_EQ(agy_cmd.argv.back(), "design it");
  cleanup_built_turn_command_files(agy_cmd);

  // Unusual workspace paths containing glob/delimiter characters fall back conservatively to
  // request-review + command(*) deny because agy's literal sandbox deny parser rejects globs.
  DiscussionLocation glob_loc = loc;
  glob_loc.workspace_path = "/tmp/repo[1]";
  BuiltProviderTurnCommand const glob_agy_cmd =
      build_provider_turn_command(AgentProvider::ANTIGRAVITY, glob_loc, "design it", config);
  EXPECT_FALSE(contains_arg(glob_agy_cmd.argv, "--sandbox"));
  auto const glob_settings_it = std::ranges::find(glob_agy_cmd.argv, "--settings");
  ASSERT_NE(glob_settings_it, glob_agy_cmd.argv.end());
  ASSERT_NE(std::next(glob_settings_it), glob_agy_cmd.argv.end());
  std::string const& glob_settings_json = *std::next(glob_settings_it);
  EXPECT_NE(glob_settings_json.find("\"toolPermission\":\"request-review\""), std::string::npos);
  EXPECT_NE(glob_settings_json.find("\"command(*)\""), std::string::npos);
  cleanup_built_turn_command_files(glob_agy_cmd);

  // Oversized prompt spills to a private temp file and allows read_file on that exact file inside
  // the session-only --settings JSON while keeping all write/command deny rules intact.
  std::string const huge_prompt(MAX_EXECVE_AGENT_PROMPT_BYTES + 1024U, 'x');
  BuiltProviderTurnCommand const huge_agy_cmd =
      build_provider_turn_command(AgentProvider::ANTIGRAVITY, loc, huge_prompt, config);
  ASSERT_EQ(huge_agy_cmd.cleanup_files.size(), 1U);
  EXPECT_TRUE(std::filesystem::exists(huge_agy_cmd.cleanup_files[0]));
  auto const huge_settings_it = std::ranges::find(huge_agy_cmd.argv, "--settings");
  ASSERT_NE(huge_settings_it, huge_agy_cmd.argv.end());
  ASSERT_NE(std::next(huge_settings_it), huge_agy_cmd.argv.end());
  std::string const& huge_settings_json = *std::next(huge_settings_it);
  EXPECT_NE(huge_settings_json.find("read_file(" + huge_agy_cmd.cleanup_files[0].string() + ")"),
            std::string::npos);
  EXPECT_NE(huge_settings_json.find("\"write_file(*)\""), std::string::npos);
  cleanup_built_turn_command_files(huge_agy_cmd);
  EXPECT_FALSE(std::filesystem::exists(huge_agy_cmd.cleanup_files[0]));

  BuiltProviderTurnCommand const claude_cmd =
      build_provider_turn_command(AgentProvider::CLAUDE_CODE, loc, "plan it", config);
  EXPECT_TRUE(contains_arg(claude_cmd.argv, "-p"));
  EXPECT_TRUE(contains_arg(claude_cmd.argv, "--output-format"));
  EXPECT_TRUE(contains_arg(claude_cmd.argv, "json"));
  EXPECT_TRUE(contains_arg(claude_cmd.argv, "--permission-mode"));
  EXPECT_TRUE(contains_arg(claude_cmd.argv, "plan"));
  EXPECT_EQ(claude_cmd.stdin_payload, "plan it");
  cleanup_built_turn_command_files(claude_cmd);
}

TEST(DiscussionProviderRunnerTest, RunsFakeMultiRoundConvergenceInNonGitExternalWorkspace) {
  std::filesystem::path const root = unique_temp_dir("fake_converge");
  std::filesystem::path const workspace = root / "external_app";
  std::filesystem::path const state_dir = root / "state";
  std::filesystem::path const scratch_dir = root / "scratch";
  std::filesystem::create_directories(workspace);
  std::filesystem::create_directories(state_dir);

  // Seed one file in the non-git workspace and confirm the discussion never mutates it.
  {
    std::ofstream readme(workspace / "README.md");
    readme << "# External Project\n";
  }

  std::filesystem::path const codex_args_log = root / "codex_args.log";
  std::filesystem::path const codex_last_prompt = root / "codex_last_prompt.txt";
  std::filesystem::path const agy_count_file = root / "agy_count";
  std::filesystem::path const codex_count_file = root / "codex_count";

  // Fake Agy script: Turn 1 proposes p1 rev 1; Turn 3 revises p1 rev 2.
  std::filesystem::path const fake_agy = write_executable_script(
      root / "fake_agy.sh",
      "count=0\n"
      "if [ -f '" +
          agy_count_file.string() + "' ]; then count=$(cat '" + agy_count_file.string() +
          "'); fi\n"
          "count=$((count + 1))\n"
          "printf '%s' \"$count\" > '" +
          agy_count_file.string() +
          "'\n"
          "if [ \"$count\" -eq 1 ]; then\n"
          "  printf '%s\\n' '{\"event\":\"result\",\"result\":{\"conversation_id\":\"a1\","
          "\"status\":\"SUCCESS\",\"response\":\"Propose SQLite\\n```json\\n"
          "{\\\"verdict\\\":\\\"PROPOSAL\\\",\\\"brief\\\":\\\"Use SQLite\\\","
          "\\\"refs\\\":[\\\"README.md:1\\\"],"
          "\\\"points\\\":[{\\\"point_id\\\":\\\"p1\\\",\\\"revision\\\":1,"
          "\\\"title\\\":\\\"Storage\\\",\\\"recommendation\\\":\\\"Use SQLite\\\"}],"
          "\\\"point_stances\\\":[{\\\"point_id\\\":\\\"p1\\\",\\\"revision\\\":1,"
          "\\\"stance\\\":\\\"support\\\",\\\"rationale\\\":\\\"Zero daemon\\\"}]}\\n```\"}}'\n"
          "else\n"
          "  printf '%s\\n' '{\"event\":\"result\",\"result\":{\"conversation_id\":\"a2\","
          "\"status\":\"SUCCESS\",\"response\":\"Revise to protobuf file\\n```json\\n"
          "{\\\"verdict\\\":\\\"PROPOSAL\\\",\\\"brief\\\":\\\"Use atomic protobuf file\\\","
          "\\\"refs\\\":[\\\"README.md:1\\\"],"
          "\\\"points\\\":[{\\\"point_id\\\":\\\"p1\\\",\\\"revision\\\":2,"
          "\\\"title\\\":\\\"Storage\\\",\\\"recommendation\\\":\\\"Use atomic protobuf file\\\"}],"
          "\\\"point_stances\\\":[{\\\"point_id\\\":\\\"p1\\\",\\\"revision\\\":2,"
          "\\\"stance\\\":\\\"support\\\",\\\"rationale\\\":\\\"Even simpler\\\"}],"
          "\\\"trail\\\":[{\\\"title\\\":\\\"Storage\\\",\\\"attribution\\\":\\\"Agy -> Codex\\\","
          "\\\"summary\\\":\\\"Simplified from SQLite to protobuf file\\\","
          "\\\"source_turns\\\":[1,2,3]}]}\\n```\"}}'\n"
          "fi\n");

  // Fake Codex script: logs args (verifying --skip-git-repo-check), writes -o last-message file.
  // Call 1 pushes back; Call 2 agrees on rev 2.
  std::filesystem::path const fake_codex = write_executable_script(
      root / "fake_codex.sh",
      std::string(R"(printf '%s\n' "$*" >> ')") + codex_args_log.string() +
          "'\n"
          "out_file=''\n"
          "while [ \"$#\" -gt 0 ]; do\n"
          "  if [ \"$1\" = '-o' ]; then out_file=\"$2\"; shift 2; continue; fi\n"
          "  shift\n"
          "done\n"
          "cat > '" +
          codex_last_prompt.string() +
          "'\n"
          "count=0\n"
          "if [ -f '" +
          codex_count_file.string() + "' ]; then count=$(cat '" + codex_count_file.string() +
          "'); fi\n"
          "count=$((count + 1))\n"
          "printf '%s' \"$count\" > '" +
          codex_count_file.string() +
          "'\n"
          "if [ \"$count\" -eq 1 ]; then\n"
          "  cat <<'EOF' > \"$out_file\"\n"
          "SQLite is heavier than needed.\n"
          "```json\n"
          "{\"verdict\":\"PUSHBACK\",\"disputed_decision\":\"p1\","
          "\"evidence\":\"README.md:1\",\"resolution_condition\":\"Use flat atomic protobuf file\","
          "\"refs\":[\"README.md:1\"],"
          "\"point_stances\":[{\"point_id\":\"p1\",\"revision\":1,\"stance\":\"dissent\","
          "\"rationale\":\"Atomic file is simpler\",\"alternative\":\"Atomic protobuf file\"}]}\n"
          "```\n"
          "EOF\n"
          "else\n"
          "  cat <<'EOF' > \"$out_file\"\n"
          "Agreed on atomic protobuf file.\n"
          "```json\n"
          "{\"verdict\":\"AGREED\",\"refs\":[\"README.md:1\"],"
          "\"point_stances\":[{\"point_id\":\"p1\",\"revision\":2,\"stance\":\"support\","
          "\"rationale\":\"Simplest viable store\"}]}\n"
          "```\n"
          "EOF\n"
          "fi\n"
          "printf '%s\\n' '{\"type\":\"thread.started\",\"thread_id\":\"fake-thr\"}'\n");

  DiscussionProviderCommandConfig config;
  config.commands.antigravity = {fake_agy.string()};
  config.commands.codex = {fake_codex.string()};
  config.scratch_directory = scratch_dir;
  config.turn_timeout = std::chrono::seconds(10);

  Discussion discussion = create_discussion(
      DiscussionCreateRequest{
          .id = DiscussionId("disc-ext"),
          .topic = "Pick storage format",
          .location =
              DiscussionLocation{
                  .tray_key = "anonymous:1",
                  .tray_label = "external_app",
                  .workspace_path = workspace,
                  .is_git_repository = false,
              },
          .mode = DiscussionMode::ITERATIVE,
      },
      DiscussionTimestamp(1000));

  std::int64_t tick = 2000;
  run_discussion_until_idle(discussion, config, [&]() {
    tick += 100;
    return DiscussionTimestamp(tick);
  });

  EXPECT_EQ(discussion.turns.size(), 4U);
  EXPECT_EQ(discussion.state, AgentSessionState::UNREAD_FINISHED);
  EXPECT_EQ(discussion.resolution_status, DiscussionResolutionStatus::VERIFIED);
  EXPECT_EQ(discussion.current_brief, "Use atomic protobuf file");
  ASSERT_EQ(discussion.curated_trail.size(), 1U);

  // Confirm Turn 4 Codex prompt actually replayed the curated trail and current stances!
  std::ifstream prompt_in(codex_last_prompt);
  std::string const replayed_prompt((std::istreambuf_iterator<char>(prompt_in)),
                                    std::istreambuf_iterator<char>());
  EXPECT_NE(replayed_prompt.find("## Current Curated Trail"), std::string::npos);
  EXPECT_NE(replayed_prompt.find("Simplified from SQLite to protobuf file"), std::string::npos);
  EXPECT_NE(replayed_prompt.find("Even simpler"), std::string::npos);

  std::vector<DiscussionPointSummary> const summaries = compute_point_summaries(discussion);
  ASSERT_EQ(summaries.size(), 1U);
  EXPECT_EQ(summaries[0].consensus, DiscussionPointConsensus::AGREED);

  // Confirm fake codex received --skip-git-repo-check.
  std::ifstream log_in(codex_args_log);
  std::string const logged_args((std::istreambuf_iterator<char>(log_in)),
                                std::istreambuf_iterator<char>());
  EXPECT_NE(logged_args.find("--skip-git-repo-check"), std::string::npos);

  // Confirm external workspace directory remained completely untouched (only README.md).
  std::vector<std::string> workspace_entries;
  for (std::filesystem::directory_entry const& entry :
       std::filesystem::directory_iterator(workspace)) {
    workspace_entries.push_back(entry.path().filename().string());
  }
  ASSERT_EQ(workspace_entries.size(), 1U);
  EXPECT_EQ(workspace_entries[0], "README.md");

  // Save to external state dir and verify restart round-trip.
  DiscussionStore const store(state_dir / "discussions.pb");
  store.save({discussion});
  std::vector<Discussion> const loaded = store.load();
  ASSERT_EQ(loaded.size(), 1U);
  EXPECT_EQ(loaded[0], discussion);
}

TEST(DiscussionProviderRunnerTest, PerformsSingleRepairRetryAndHandlesSoftDenials) {
  std::filesystem::path const root = unique_temp_dir("repair_and_denial");
  std::filesystem::path const workspace = root / "ws";
  std::filesystem::create_directories(workspace);
  std::filesystem::path const count_file = root / "calls";

  // Call 1 emits malformed output (no JSON trailer) + incidental soft-denial warning on stderr.
  // Call 2 (repair retry) emits valid JSON trailer.
  std::filesystem::path const fake_agy = write_executable_script(
      root / "fake_agy_repair.sh",
      "count=0\n"
      "if [ -f '" +
          count_file.string() + "' ]; then count=$(cat '" + count_file.string() +
          "'); fi\n"
          "count=$((count + 1))\n"
          "printf '%s' \"$count\" > '" +
          count_file.string() +
          "'\n"
          "printf '%s\\n' 'notice: write_file soft-denied by read-only policy' >&2\n"
          "if [ \"$count\" -eq 1 ]; then\n"
          "  printf '%s\\n' '{\"event\":\"result\",\"result\":{\"status\":\"SUCCESS\","
          "\"response\":\"Plain prose with no json block\"}}'\n"
          "else\n"
          "  printf '%s\\n' '{\"event\":\"result\",\"result\":{\"status\":\"SUCCESS\","
          "\"response\":\"```json\\n{\\\"verdict\\\":\\\"PROPOSAL\\\",\\\"brief\\\":"
          "\\\"Repaired\\\"}\\n```\"}}'\n"
          "fi\n");

  DiscussionProviderCommandConfig config;
  config.commands.antigravity = {fake_agy.string()};
  config.scratch_directory = root / "scratch";
  config.turn_timeout = std::chrono::seconds(10);

  DiscussionLocation const loc{
      .tray_key = "worktree:" + workspace.string(),
      .tray_label = "ws",
      .workspace_path = workspace,
      .is_git_repository = true,
  };

  DiscussionTurnExecutionResult const repaired =
      execute_discussion_turn(AgentProvider::ANTIGRAVITY, loc, "initial prompt", 1U, config);
  EXPECT_TRUE(repaired.used_repair_retry);
  EXPECT_TRUE(repaired.tool_denial_detected);
  EXPECT_FALSE(repaired.failure.has_value());
  EXPECT_EQ(require_value(repaired.payload).brief, "Repaired");

  // Blocking denial with no response returns BLOCKING_TOOL_DENIAL failure.
  std::filesystem::path const fake_blocked = write_executable_script(
      root / "fake_agy_blocked.sh",
      "printf '%s\\n' 'Permission denied reading workspace' >&2\n"
      "printf '%s\\n' "
      "'{\"event\":\"result\",\"result\":{\"status\":\"ERROR\",\"error\":\"denied\"}}'\n");
  config.commands.antigravity = {fake_blocked.string()};
  DiscussionTurnExecutionResult const blocked =
      execute_discussion_turn(AgentProvider::ANTIGRAVITY, loc, "initial prompt", 1U, config);
  EXPECT_FALSE(blocked.payload.has_value());
  EXPECT_TRUE(require_value(blocked.failure).blocking_tool_denial);
}

TEST(DiscussionProviderRunnerTest, EnforcesTimeoutAndCancellationCleanly) {
  std::filesystem::path const root = unique_temp_dir("timeout_cancel");
  std::filesystem::path const workspace = root / "ws";
  std::filesystem::create_directories(workspace);

  std::filesystem::path const sleeper =
      write_executable_script(root / "sleep_cli.sh", "sleep 30\n");

  DiscussionProviderCommandConfig config;
  config.commands.antigravity = {sleeper.string()};
  config.scratch_directory = root / "scratch";
  config.turn_timeout = std::chrono::milliseconds(150);

  DiscussionLocation const loc{
      .tray_key = "worktree:" + workspace.string(),
      .tray_label = "ws",
      .workspace_path = workspace,
      .is_git_repository = true,
  };

  DiscussionTurnExecutionResult const timed_out =
      execute_discussion_turn(AgentProvider::ANTIGRAVITY, loc, "prompt", 1U, config);
  EXPECT_TRUE(timed_out.timed_out);
  EXPECT_FALSE(timed_out.canceled);
  ASSERT_TRUE(timed_out.failure.has_value());

  // Cancellation stops long-running subprocess quickly and marks canceled.
  config.turn_timeout = std::chrono::seconds(30);
  std::atomic<bool> cancel_flag{false};
  std::thread canceler([&]() {
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    cancel_flag.store(true, std::memory_order_relaxed);
  });
  DiscussionTurnExecutionResult const canceled =
      execute_discussion_turn(AgentProvider::ANTIGRAVITY, loc, "prompt", 1U, config, &cancel_flag);
  canceler.join();
  EXPECT_TRUE(canceled.canceled);
  EXPECT_FALSE(canceled.timed_out);
  EXPECT_FALSE(canceled.payload.has_value());
}

TEST(DiscussionProviderRunnerTest, MoveTransfersSubprocessOwnershipWithoutKillingChild) {
  std::filesystem::path const root = unique_temp_dir("move_owner");
  std::filesystem::path const script =
      write_executable_script(root / "echo_delayed.sh", "sleep 0.1\nprintf 'alive'\n");

  DiscussionSubprocess moved = [&]() {
    DiscussionSubprocess initial =
        DiscussionSubprocess::start({script.string()}, root, std::nullopt);
    DiscussionSubprocess second = std::move(initial);
    // `initial` is destroyed here; it must NOT kill the moved child process!
    return second;
  }();

  SubprocessRunOutcome const outcome = moved.wait_for_completion(std::chrono::seconds(5));
  EXPECT_FALSE(outcome.timed_out);
  EXPECT_FALSE(outcome.canceled);
  EXPECT_TRUE(require_value(outcome.exit_status).succeeded());
  EXPECT_EQ(outcome.stdout_bytes, "alive");
}

TEST(DiscussionProviderRunnerTest, HandlesEarlyStdinCloseWithoutSigpipe) {
  std::filesystem::path const root = unique_temp_dir("no_sigpipe");
  // Child exits immediately without reading stdin while parent feeds 256 KiB.
  std::filesystem::path const script =
      write_executable_script(root / "early_exit.sh", "printf 'done'\nexit 0\n");
  std::string const large_stdin(std::size_t{256U} * 1024U, 'a');

  DiscussionSubprocess process = DiscussionSubprocess::start({script.string()}, root, large_stdin);
  SubprocessRunOutcome const outcome = process.wait_for_completion(std::chrono::seconds(5));
  EXPECT_FALSE(outcome.timed_out);
  EXPECT_TRUE(require_value(outcome.exit_status).succeeded());
  EXPECT_EQ(outcome.stdout_bytes, "done");
}

TEST(DiscussionProviderRunnerTest, TimeoutKillsDescendantHoldingPipesAndFloodingStdout) {
  std::filesystem::path const root = unique_temp_dir("descendant_and_flood");

  // Leader spawns a descendant holding stdout open and exits immediately.
  std::filesystem::path const descendant =
      write_executable_script(root / "descendant.sh", "sleep 30 &\nexit 0\n");
  DiscussionSubprocess proc_desc =
      DiscussionSubprocess::start({descendant.string()}, root, std::nullopt);
  auto const desc_start = std::chrono::steady_clock::now();
  SubprocessRunOutcome const desc_outcome =
      proc_desc.wait_for_completion(std::chrono::milliseconds(150));
  auto const desc_elapsed = std::chrono::steady_clock::now() - desc_start;
  EXPECT_TRUE(desc_outcome.timed_out);
  EXPECT_LT(desc_elapsed, std::chrono::seconds(3));

  // Chatty child flooding stdout continuously must still honor timeout promptly.
  std::filesystem::path const flood = write_executable_script(
      root / "flood.sh",
      "while true; do printf '0123456789abcdef0123456789abcdef0123456789abcdef\\n'; done\n");
  DiscussionSubprocess proc_flood =
      DiscussionSubprocess::start({flood.string()}, root, std::nullopt);
  auto const flood_start = std::chrono::steady_clock::now();
  SubprocessRunOutcome const flood_outcome =
      proc_flood.wait_for_completion(std::chrono::milliseconds(150));
  auto const flood_elapsed = std::chrono::steady_clock::now() - flood_start;
  EXPECT_TRUE(flood_outcome.timed_out);
  EXPECT_LT(flood_elapsed, std::chrono::seconds(3));
}

TEST(DiscussionProviderRunnerTest, SetupFailureMapsToRetryableOperationalFailure) {
  std::filesystem::path const root = unique_temp_dir("setup_failure");
  std::filesystem::path const workspace = root / "ws";
  std::filesystem::create_directories(workspace);
  // Place a regular file where scratch_directory expects a directory so setup throws cleanly.
  std::filesystem::path const bad_scratch = root / "not_a_dir";
  {
    std::ofstream out(bad_scratch);
    out << "file";
  }

  DiscussionProviderCommandConfig config;
  config.commands.codex = {"/bin/true"};
  config.scratch_directory = bad_scratch;

  Discussion discussion = create_discussion(
      DiscussionCreateRequest{
          .id = DiscussionId("disc-setup-err"),
          .topic = "Trigger setup error",
          .location =
              DiscussionLocation{
                  .tray_key = "anonymous:1",
                  .tray_label = "demo",
                  .workspace_path = workspace,
                  .is_git_repository = false,
              },
          .participants = {AgentProvider::CODEX, AgentProvider::ANTIGRAVITY},
          .mode = DiscussionMode::ITERATIVE,
      },
      DiscussionTimestamp(1000));

  std::int64_t tick = 2000;
  run_discussion_until_idle(discussion, config, [&]() {
    tick += 100;
    return DiscussionTimestamp(tick);
  });

  EXPECT_EQ(discussion.state, AgentSessionState::NEEDS_ACTION);
  EXPECT_EQ(discussion.needs_action_reason, DiscussionNeedsActionReason::OPERATIONAL_FAILURE);
  EXPECT_TRUE(discussion.active_turns.empty());
  EXPECT_TRUE(retry_discussion_turn(discussion, DiscussionTimestamp(3000)));
}

TEST(DiscussionProviderRunnerTest, RoutesConflictingReviewerBriefRewriteThroughRepairRetry) {
  std::filesystem::path const root = unique_temp_dir("reviewer_rewrite_repair");
  std::filesystem::path const workspace = root / "ws";
  std::filesystem::create_directories(workspace);
  std::filesystem::path const codex_count_file = root / "codex_calls";

  std::filesystem::path const fake_agy = write_executable_script(
      root / "fake_agy.sh",
      "printf '%s\\n' '{\"event\":\"result\",\"result\":{\"status\":\"SUCCESS\","
      "\"response\":\"Propose A\\n```json\\n"
      "{\\\"verdict\\\":\\\"PROPOSAL\\\",\\\"brief\\\":\\\"Use A\\\","
      "\\\"points\\\":[{\\\"point_id\\\":\\\"p1\\\",\\\"revision\\\":1,"
      "\\\"title\\\":\\\"Choice\\\",\\\"recommendation\\\":\\\"Use A\\\"}],"
      "\\\"point_stances\\\":[{\\\"point_id\\\":\\\"p1\\\",\\\"revision\\\":1,"
      "\\\"stance\\\":\\\"support\\\",\\\"rationale\\\":\\\"Simpler\\\"}]}\\n```\"}}'\n");

  // Call 1 (reviewer) attempts to silently rewrite brief to "Use B" alongside AGREED -> must be
  // rejected through repair retry! Call 2 (repair) fixes it and signs off without rewriting brief.
  std::filesystem::path const fake_codex = write_executable_script(
      root / "fake_codex.sh",
      "out_file=''\n"
      "while [ \"$#\" -gt 0 ]; do\n"
      "  if [ \"$1\" = '-o' ]; then out_file=\"$2\"; shift 2; continue; fi\n"
      "  shift\n"
      "done\n"
      "cat >/dev/null\n"
      "count=0\n"
      "if [ -f '" +
          codex_count_file.string() + "' ]; then count=$(cat '" + codex_count_file.string() +
          "'); fi\n"
          "count=$((count + 1))\n"
          "printf '%s' \"$count\" > '" +
          codex_count_file.string() +
          "'\n"
          "if [ \"$count\" -eq 1 ]; then\n"
          "  cat <<'EOF' > \"$out_file\"\n"
          "```json\n"
          "{\"verdict\":\"AGREED\",\"brief\":\"Use B\","
          "\"point_stances\":[{\"point_id\":\"p1\",\"revision\":1,\"stance\":\"support\","
          "\"rationale\":\"Swapped\"}]}\n"
          "```\n"
          "EOF\n"
          "else\n"
          "  cat <<'EOF' > \"$out_file\"\n"
          "```json\n"
          "{\"verdict\":\"AGREED\","
          "\"point_stances\":[{\"point_id\":\"p1\",\"revision\":1,\"stance\":\"support\","
          "\"rationale\":\"Endorse A as written\"}]}\n"
          "```\n"
          "EOF\n"
          "fi\n"
          "printf '%s\\n' '{\"type\":\"thread.started\",\"thread_id\":\"t\"}'\n");

  DiscussionProviderCommandConfig config;
  config.commands.antigravity = {fake_agy.string()};
  config.commands.codex = {fake_codex.string()};
  config.scratch_directory = root / "scratch";
  config.turn_timeout = std::chrono::seconds(10);

  Discussion discussion = create_discussion(
      DiscussionCreateRequest{
          .id = DiscussionId("disc-repair-rewrite"),
          .topic = "Pick A or B",
          .location =
              DiscussionLocation{
                  .tray_key = "anonymous:1",
                  .tray_label = "demo",
                  .workspace_path = workspace,
                  .is_git_repository = false,
              },
          .mode = DiscussionMode::ITERATIVE,
      },
      DiscussionTimestamp(1000));

  std::int64_t tick = 2000;
  run_discussion_until_idle(discussion, config, [&]() {
    tick += 100;
    return DiscussionTimestamp(tick);
  });

  EXPECT_EQ(discussion.current_brief, "Use A");
  EXPECT_EQ(discussion.resolution_status, DiscussionResolutionStatus::VERIFIED);
  std::ifstream cnt_in(codex_count_file);
  std::string count_str;
  std::getline(cnt_in, count_str);
  EXPECT_EQ(count_str, "2");
}

TEST(DiscussionProviderRunnerTest, RepairIncludesSchemaPreservesProseAndSharesTurnDeadline) {
  std::filesystem::path const root = unique_temp_dir("repair_prose_and_deadline");
  std::filesystem::path const workspace = root / "ws";
  std::filesystem::create_directories(workspace);
  std::filesystem::path const count_file = root / "calls";
  std::filesystem::path const repair_prompt_file = root / "repair_prompt.txt";

  // P2: Call 1 returns plain prose with no trailer; Call 2 logs the repair prompt and returns a
  // JSON-only trailer -> original prose MUST be preserved AND repair prompt MUST include schema +
  // active point context!
  std::filesystem::path const fake_agy = write_executable_script(
      root / "fake_agy_prose.sh",
      "prompt_arg=''\n"
      "while [ \"$#\" -gt 0 ]; do\n"
      "  if [ \"$1\" = '-p' ]; then prompt_arg=\"$2\"; shift 2; continue; fi\n"
      "  shift\n"
      "done\n"
      "count=0\n"
      "if [ -f '" +
          count_file.string() + "' ]; then count=$(cat '" + count_file.string() +
          "'); fi\n"
          "count=$((count + 1))\n"
          "printf '%s' \"$count\" > '" +
          count_file.string() +
          "'\n"
          "if [ \"$count\" -eq 1 ]; then\n"
          "  printf '%s\\n' '{\"event\":\"result\",\"result\":{\"status\":\"SUCCESS\","
          "\"response\":\"Detailed architecture rationale worth keeping.\"}}'\n"
          "else\n"
          "  printf '%s' \"$prompt_arg\" > '" +
          repair_prompt_file.string() +
          "'\n"
          "  printf '%s\\n' '{\"event\":\"result\",\"result\":{\"status\":\"SUCCESS\","
          "\"response\":\"```json\\n{\\\"verdict\\\":\\\"PROPOSAL\\\",\\\"brief\\\":"
          "\\\"Keep prose\\\"}\\n```\"}}'\n"
          "fi\n");

  DiscussionProviderCommandConfig config;
  config.commands.antigravity = {fake_agy.string()};
  config.scratch_directory = root / "scratch";
  config.turn_timeout = std::chrono::seconds(10);

  DiscussionLocation const loc{
      .tray_key = "worktree:" + workspace.string(),
      .tray_label = "ws",
      .workspace_path = workspace,
      .is_git_repository = true,
  };
  DiscussionTurnExecutionContext context{
      .role = DiscussionTurnRole::PROPOSER,
      .current_points =
          {
              DiscussionDecisionPoint{
                  .id = DecisionPointId("p1"),
                  .revision = 2U,
                  .title = "Storage",
                  .recommendation = "Protobuf",
              },
          },
      .semantic_validator = {},
  };

  DiscussionTurnExecutionResult const repaired = execute_discussion_turn(
      AgentProvider::ANTIGRAVITY, loc, "initial prompt", 3U, config, nullptr, context);
  EXPECT_TRUE(repaired.used_repair_retry);
  EXPECT_EQ(require_value(repaired.payload).brief, "Keep prose");
  EXPECT_EQ(require_value(repaired.payload).prose,
            "Detailed architecture rationale worth keeping.");

  std::ifstream rp_in(repair_prompt_file);
  std::string const repair_prompt((std::istreambuf_iterator<char>(rp_in)),
                                  std::istreambuf_iterator<char>());
  EXPECT_NE(repair_prompt.find("Required Output Trailer Schema"), std::string::npos);
  EXPECT_NE(repair_prompt.find("(p1 rev 2)"), std::string::npos);

  // P3: Two 250ms attempts under a 400ms total budget MUST time out (single shared deadline)!
  std::filesystem::path const slow_count = root / "slow_calls";
  std::filesystem::path const slow_agy = write_executable_script(
      root / "slow_agy.sh",
      "sleep 0.25\n"
      "count=0\n"
      "if [ -f '" +
          slow_count.string() + "' ]; then count=$(cat '" + slow_count.string() +
          "'); fi\n"
          "count=$((count + 1))\n"
          "printf '%s' \"$count\" > '" +
          slow_count.string() +
          "'\n"
          "if [ \"$count\" -eq 1 ]; then\n"
          "  printf '%s\\n' '{\"event\":\"result\",\"result\":{\"status\":\"SUCCESS\","
          "\"response\":\"No trailer here\"}}'\n"
          "else\n"
          "  printf '%s\\n' '{\"event\":\"result\",\"result\":{\"status\":\"SUCCESS\","
          "\"response\":\"```json\\n{\\\"verdict\\\":\\\"PROPOSAL\\\",\\\"brief\\\":\\\"Late\\\"}"
          "\\n```\"}}'\n"
          "fi\n");
  config.commands.antigravity = {slow_agy.string()};
  config.turn_timeout = std::chrono::milliseconds(400);
  DiscussionTurnExecutionResult const budget_exceeded =
      execute_discussion_turn(AgentProvider::ANTIGRAVITY, loc, "initial", 1U, config);
  EXPECT_TRUE(budget_exceeded.timed_out);
  EXPECT_FALSE(budget_exceeded.payload.has_value());
}

TEST(DiscussionProviderRunnerTest,
     RecoversTerminalResultBeyondFourMiBAndKillsPipeClosingDescendant) {
  std::filesystem::path const root = unique_temp_dir("large_stream_and_detached_desc");
  std::filesystem::path const workspace = root / "ws";
  std::filesystem::create_directories(workspace);

  // P4: >4 MiB of Agy streaming stdout followed by terminal result event MUST still succeed!
  std::filesystem::path const pad_file = root / "pad_line.jsonl";
  {
    std::ofstream pad_out(pad_file, std::ios::binary);
    std::string const line =
        std::string(R"({"event":"step_update","pad":")") + std::string(8192U, 'a') + "\"}\n";
    for (int i = 0; i < 560; ++i) {
      pad_out.write(line.data(), static_cast<std::streamsize>(line.size()));
    }
  }
  std::filesystem::path const large_agy = write_executable_script(
      root / "large_agy.sh",
      "cat '" + pad_file.string() +
          "'\n"
          "printf '%s\\n' '{\"event\":\"result\",\"result\":{\"status\":\"SUCCESS\","
          "\"response\":\"```json\\n{\\\"verdict\\\":\\\"PROPOSAL\\\","
          "\\\"brief\\\":\\\"Survived 4MiB\\\"}\\n```\"}}'\n");

  DiscussionProviderCommandConfig config;
  config.commands.antigravity = {large_agy.string()};
  config.scratch_directory = root / "scratch";
  config.turn_timeout = std::chrono::seconds(15);

  DiscussionLocation const loc{
      .tray_key = "worktree:" + workspace.string(),
      .tray_label = "ws",
      .workspace_path = workspace,
      .is_git_repository = true,
  };
  DiscussionTurnExecutionResult const large_res =
      execute_discussion_turn(AgentProvider::ANTIGRAVITY, loc, "prompt", 1U, config);
  EXPECT_FALSE(large_res.failure.has_value());
  EXPECT_EQ(require_value(large_res.payload).brief, "Survived 4MiB");

  // P7: Pipe-closing descendant that ignores SIGTERM MUST still be killed by SIGKILL on cancel!
  std::filesystem::path const desc_pid_file = root / "desc.pid";
  std::filesystem::path const pipe_closing_desc = write_executable_script(
      root / "pipe_closing_desc.sh",
      "sh -c 'trap \"\" TERM; exec </dev/null >/dev/null 2>&1; sleep 30' &\n"
      "printf '%s' \"$!\" > '" +
          desc_pid_file.string() +
          "'\n"
          "sleep 30\n");

  DiscussionSubprocess proc =
      DiscussionSubprocess::start({pipe_closing_desc.string()}, root, std::nullopt);
  // Wait briefly until descendant PID file appears.
  pid_t desc_pid = -1;
  for (int i = 0; i < 40; ++i) {
    if (std::filesystem::exists(desc_pid_file)) {
      std::ifstream pid_in(desc_pid_file);
      pid_in >> desc_pid;
      if (desc_pid > 0) {
        break;
      }
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  ASSERT_GT(desc_pid, 0);
  proc.request_cancel(std::chrono::milliseconds(80));
  EXPECT_EQ(::kill(desc_pid, 0), -1);
  EXPECT_EQ(errno, ESRCH);
}

TEST(DiscussionProviderRunnerTest,
     RepairPreservesOriginalProseOverPreambleAndRetainsFirstAttemptFailureDiagnostics) {
  std::filesystem::path const root = unique_temp_dir("repair_prose_and_diag");
  std::filesystem::path const workspace = root / "ws";
  std::filesystem::create_directories(workspace);
  std::filesystem::path const count_file = root / "calls";

  // R7a: Call 1 returns original analysis without trailer; Call 2 prepends repair preamble prose
  // ("Here is your correction.") -> stored prose MUST retain Call 1's original analysis!
  std::filesystem::path const fake_agy_preamble = write_executable_script(
      root / "fake_agy_preamble.sh",
      "count=0\n"
      "if [ -f '" +
          count_file.string() + "' ]; then count=$(cat '" + count_file.string() +
          "'); fi\n"
          "count=$((count + 1))\n"
          "printf '%s' \"$count\" > '" +
          count_file.string() +
          "'\n"
          "if [ \"$count\" -eq 1 ]; then\n"
          "  printf '%s\\n' '{\"event\":\"result\",\"result\":{\"status\":\"SUCCESS\","
          "\"response\":\"Important original explanation.\"}}'\n"
          "else\n"
          "  printf '%s\\n' '{\"event\":\"result\",\"result\":{\"status\":\"SUCCESS\","
          "\"response\":\"Here is your correction.\\n```json\\n{\\\"verdict\\\":\\\"PROPOSAL\\\","
          "\\\"brief\\\":\\\"Use simple queue\\\"}\\n```\"}}'\n"
          "fi\n");

  DiscussionProviderCommandConfig config;
  config.commands.antigravity = {fake_agy_preamble.string()};
  config.scratch_directory = root / "scratch";
  config.turn_timeout = std::chrono::seconds(10);

  DiscussionLocation const loc{
      .tray_key = "worktree:" + workspace.string(),
      .tray_label = "ws",
      .workspace_path = workspace,
      .is_git_repository = true,
  };
  DiscussionTurnExecutionResult const res =
      execute_discussion_turn(AgentProvider::ANTIGRAVITY, loc, "prompt", 1U, config);
  EXPECT_TRUE(res.used_repair_retry);
  EXPECT_EQ(require_value(res.payload).prose, "Important original explanation.");

  // R7b: Call 1 hits a permission denial and returns malformed output; Call 2 fails with a
  // different stderr -> returned nested failure MUST preserve Call 1's diagnostics AND denial flag!
  std::filesystem::path const diag_count = root / "diag_calls";
  std::filesystem::path const fake_agy_fail = write_executable_script(
      root / "fake_agy_fail.sh",
      "count=0\n"
      "if [ -f '" +
          diag_count.string() + "' ]; then count=$(cat '" + diag_count.string() +
          "'); fi\n"
          "count=$((count + 1))\n"
          "printf '%s' \"$count\" > '" +
          diag_count.string() +
          "'\n"
          "if [ \"$count\" -eq 1 ]; then\n"
          "  printf '%s\\n' 'Permission denied first' >&2\n"
          "  printf '%s\\n' '{\"event\":\"result\",\"result\":{\"status\":\"SUCCESS\","
          "\"response\":\"No trailer\"}}'\n"
          "else\n"
          "  printf '%s\\n' 'repair error' >&2\n"
          "  exit 1\n"
          "fi\n");
  config.commands.antigravity = {fake_agy_fail.string()};
  DiscussionTurnExecutionResult const failed =
      execute_discussion_turn(AgentProvider::ANTIGRAVITY, loc, "prompt", 1U, config);
  ASSERT_TRUE(failed.failure.has_value());
  DiscussionTurnFailureInput const& nested_failure = require_value(failed.failure);
  EXPECT_NE(nested_failure.stderr_diagnostics.find("Permission denied first"), std::string::npos);
  EXPECT_NE(nested_failure.stderr_diagnostics.find("repair error"), std::string::npos);
  EXPECT_TRUE(nested_failure.blocking_tool_denial);
}

TEST(DiscussionProviderRunnerTest,
     OversizedTerminalCodexFailureFailsClosedAndScratchGuardsRejectRelativeOrInWorkspacePaths) {
  std::filesystem::path const root = unique_temp_dir("oversized_codex_and_guards");
  std::filesystem::path const workspace = root / "ws";
  std::filesystem::create_directories(workspace);

  DiscussionLocation const loc{
      .tray_key = "worktree:" + workspace.string(),
      .tray_label = "ws",
      .workspace_path = workspace,
      .is_git_repository = true,
  };

  // R10: Reject relative scratch_directory and scratch_directory equal to or inside workspace_path!
  DiscussionProviderCommandConfig rel_cfg;
  rel_cfg.scratch_directory = "relative/scratch";
  EXPECT_THROW(
      static_cast<void>(build_provider_turn_command(AgentProvider::CODEX, loc, "prompt", rel_cfg)),
      std::invalid_argument);

  DiscussionProviderCommandConfig same_ws_cfg;
  same_ws_cfg.scratch_directory = workspace;
  EXPECT_THROW(static_cast<void>(
                   build_provider_turn_command(AgentProvider::CODEX, loc, "prompt", same_ws_cfg)),
               std::invalid_argument);

  DiscussionProviderCommandConfig nested_ws_cfg;
  nested_ws_cfg.scratch_directory = workspace / "sub" / "scratch";
  EXPECT_THROW(static_cast<void>(
                   build_provider_turn_command(AgentProvider::CODEX, loc, "prompt", nested_ws_cfg)),
               std::invalid_argument);

  // F3: Symlink inside workspace pointing to an outside private directory is also rejected!
  std::filesystem::path const outside_priv = root / "outside_priv";
  std::filesystem::create_directories(outside_priv);
  ASSERT_EQ(::chmod(outside_priv.c_str(), 0700), 0);
  std::filesystem::path const ws_scratch_link = workspace / "scratch_link";
  std::filesystem::create_symlink(outside_priv, ws_scratch_link);
  DiscussionProviderCommandConfig symlink_ws_cfg;
  symlink_ws_cfg.scratch_directory = ws_scratch_link;
  EXPECT_THROW(static_cast<void>(build_provider_turn_command(AgentProvider::CODEX, loc, "prompt",
                                                             symlink_ws_cfg)),
               std::invalid_argument);

  // R8 end-to-end: Fake Codex emits an earlier agent_message ("stale"), >4 MiB of normal JSONL
  // events, and a >2 MiB terminal turn.failed event -> MUST fail closed (never return "stale")!
  std::filesystem::path const stream_file = root / "codex_stream.jsonl";
  {
    std::ofstream out(stream_file, std::ios::binary);
    std::string const early =
        "{\"type\":\"item.completed\",\"item\":{\"type\":\"agent_message\","
        "\"text\":\"```json\\n{\\\"verdict\\\":\\\"PROPOSAL\\\",\\\"brief\\\":\\\"stale\\\"}"
        "\\n```\"}}\n";
    out.write(early.data(), static_cast<std::streamsize>(early.size()));
    std::string const pad =
        std::string(R"({"type":"item.updated","pad":")") + std::string(8192U, 'p') + "\"}\n";
    for (int i = 0; i < 560; ++i) {
      out.write(pad.data(), static_cast<std::streamsize>(pad.size()));
    }
    std::string const big_fail = std::string(R"({"type":"turn.failed","message":")") +
                                 std::string((std::size_t{2U} * 1024U * 1024U) + 4096U, 'x') +
                                 "\"}\n";
    out.write(big_fail.data(), static_cast<std::streamsize>(big_fail.size()));
  }

  std::filesystem::path const fake_codex =
      write_executable_script(root / "fake_codex_big_fail.sh",
                              "cat >/dev/null\n"
                              "cat '" +
                                  stream_file.string() + "'\n");

  DiscussionProviderCommandConfig config;
  config.commands.codex = {fake_codex.string()};
  config.scratch_directory = root / "scratch";
  config.turn_timeout = std::chrono::seconds(15);

  DiscussionTurnExecutionResult const res =
      execute_discussion_turn(AgentProvider::CODEX, loc, "prompt", 1U, config);
  EXPECT_FALSE(res.payload.has_value());
  ASSERT_TRUE(res.failure.has_value());
  EXPECT_NE(require_value(res.failure).message.find("oversized JSONL"), std::string::npos);
}

TEST(DiscussionProviderRunnerTest, MissingProviderExecutableSurfacesClearPathDiagnostic) {
  std::filesystem::path const root = unique_temp_dir("missing_executable");
  std::filesystem::path const workspace = root / "ws";
  std::filesystem::create_directories(workspace);

  DiscussionLocation loc{
      .tray_key = "anonymous:1",
      .tray_label = "demo",
      .workspace_path = workspace,
      .is_git_repository = false,
  };
  DiscussionProviderCommandConfig config;
  config.commands.antigravity = {"definitely-nonexistent-agy-binary-xyz"};
  config.scratch_directory = root / "scratch";
  config.turn_timeout = std::chrono::seconds(10);

  DiscussionTurnExecutionResult const res =
      execute_discussion_turn(AgentProvider::ANTIGRAVITY, loc, "prompt", 1U, config);
  EXPECT_FALSE(res.payload.has_value());
  ASSERT_TRUE(res.failure.has_value());
  EXPECT_NE(require_value(res.failure).message.find("exit status 127"), std::string::npos);
  EXPECT_NE(require_value(res.failure).message.find("command not found in PATH"),
            std::string::npos);
  EXPECT_NE(res.stderr_diagnostics.find("definitely-nonexistent-agy-binary-xyz"),
            std::string::npos);
}

TEST(DiscussionProviderRunnerTest,
     SynthesisContributorSkipsTrailerAndSynthesizerUsesRepairAndDrafts) {
  std::filesystem::path const root = unique_temp_dir("synthesis_runner");
  std::filesystem::path const workspace = root / "ws";
  std::filesystem::create_directories(workspace);
  std::filesystem::path const agy_count_file = root / "agy.count";
  std::filesystem::path const synth_count_file = root / "synth.count";

  DiscussionLocation const loc{
      .tray_key = "anonymous:1",
      .tray_label = "demo",
      .workspace_path = workspace,
      .is_git_repository = false,
  };

  // 1. Plain-prose CONTRIBUTOR returns plain text with NO JSON trailer and runs ZERO repair retry.
  std::filesystem::path const plain_agy = write_executable_script(
      root / "plain_agy.sh",
      "count=0\n"
      "if [ -f '" +
          agy_count_file.string() + "' ]; then count=$(cat '" + agy_count_file.string() +
          "'); fi\n"
          "count=$((count + 1))\n"
          "printf '%s' \"$count\" > '" +
          agy_count_file.string() +
          "'\n"
          "printf '%s\\n' '{\"event\":\"result\",\"result\":{\"status\":\"SUCCESS\","
          "\"response\":\"Independent prose answer without any JSON block.\"}}'\n");

  DiscussionProviderCommandConfig config;
  config.commands.antigravity = {plain_agy.string()};
  config.scratch_directory = root / "scratch";
  config.turn_timeout = std::chrono::seconds(10);

  DiscussionTurnExecutionContext contrib_ctx;
  contrib_ctx.role = DiscussionTurnRole::CONTRIBUTOR;
  DiscussionTurnExecutionResult const contrib_ok = execute_discussion_turn(
      AgentProvider::ANTIGRAVITY, loc, "initial topic", 1U, config, nullptr, contrib_ctx);
  EXPECT_FALSE(contrib_ok.failure.has_value());
  EXPECT_FALSE(contrib_ok.used_repair_retry);
  ASSERT_TRUE(contrib_ok.payload.has_value());
  EXPECT_EQ(require_value(contrib_ok.payload).prose,
            "Independent prose answer without any JSON block.");
  {
    std::ifstream in(agy_count_file);
    std::string calls;
    std::getline(in, calls);
    EXPECT_EQ(calls, "1");
  }

  // 2. Empty/whitespace-only CONTRIBUTOR output still fails cleanly without repair retry.
  std::filesystem::path const empty_agy = write_executable_script(
      root / "empty_agy.sh",
      "printf '%s\\n' '{\"event\":\"result\",\"result\":{\"status\":\"SUCCESS\","
      "\"response\":\"   \\n\\t  \"}}'\n");
  config.commands.antigravity = {empty_agy.string()};
  DiscussionTurnExecutionResult const contrib_empty = execute_discussion_turn(
      AgentProvider::ANTIGRAVITY, loc, "initial topic", 1U, config, nullptr, contrib_ctx);
  EXPECT_FALSE(contrib_empty.payload.has_value());
  EXPECT_FALSE(contrib_empty.used_repair_retry);
  ASSERT_TRUE(contrib_empty.failure.has_value());

  // 3. SYNTHESIZER runs repair retry on missing trailer and accepts repaired Proposer-shaped JSON.
  std::filesystem::path const repair_synth = write_executable_script(
      root / "repair_synth.sh",
      "count=0\n"
      "if [ -f '" +
          synth_count_file.string() + "' ]; then count=$(cat '" + synth_count_file.string() +
          "'); fi\n"
          "count=$((count + 1))\n"
          "printf '%s' \"$count\" > '" +
          synth_count_file.string() +
          "'\n"
          "if [ \"$count\" -eq 1 ]; then\n"
          "  printf '%s\\n' '{\"event\":\"result\",\"result\":{\"status\":\"SUCCESS\","
          "\"response\":\"Synthesized narrative missing trailer\"}}'\n"
          "else\n"
          "  printf '%s\\n' '{\"event\":\"result\",\"result\":{\"status\":\"SUCCESS\","
          "\"response\":\"```json\\n{\\\"verdict\\\":\\\"PROPOSAL\\\",\\\"brief\\\":"
          "\\\"Synthesized repaired brief\\\",\\\"points\\\":[{\\\"point_id\\\":\\\"p1\\\","
          "\\\"revision\\\":1,\\\"title\\\":\\\"Design\\\",\\\"recommendation\\\":\\\"Ship\\\"}],"
          "\\\"point_stances\\\":[{\\\"point_id\\\":\\\"p1\\\",\\\"revision\\\":1,"
          "\\\"stance\\\":\\\"support\\\",\\\"rationale\\\":\\\"Solid\\\"}]}\\n```\"}}'\n"
          "fi\n");
  config.commands.antigravity = {repair_synth.string()};

  Discussion synth_disc = create_discussion(
      DiscussionCreateRequest{
          .id = DiscussionId("disc-synth-runner"),
          .topic = "Synthesize two drafts",
          .location = loc,
      },
      DiscussionTimestamp(1000));
  std::vector<DiscussionDispatchPlan> const fanout = next_discussion_dispatches(synth_disc);
  ASSERT_EQ(fanout.size(), 2U);
  mark_turns_dispatched(synth_disc, fanout, DiscussionTimestamp(1010));
  for (std::size_t idx = 0U; idx < fanout.size(); ++idx) {
    ParsedDiscussionTurnPayload draft;
    draft.verdict = DiscussionTurnVerdict::PROPOSAL;
    draft.prose = "Contributor draft #" + std::to_string(idx + 1U);
    ASSERT_TRUE(apply_discussion_turn(synth_disc,
                                      DiscussionTurnCommitInput{
                                          .attempt_id = fanout[idx].attempt_id,
                                          .provider = fanout[idx].provider,
                                          .role = fanout[idx].role,
                                          .payload = std::move(draft),
                                          .stderr_diagnostics = {},
                                          .tool_denial_detected = false,
                                          .dispatched_nudge_sequence = 0U,
                                      },
                                      DiscussionTimestamp(1020 + static_cast<std::int64_t>(idx))));
  }
  std::vector<DiscussionDispatchPlan> const synth_plans = next_discussion_dispatches(synth_disc);
  ASSERT_EQ(synth_plans.size(), 1U);
  mark_turns_dispatched(synth_disc, synth_plans, DiscussionTimestamp(1050));

  std::string const synth_prompt = build_discussion_turn_prompt(
      synth_disc, synth_plans[0].provider, synth_plans[0].role, synth_plans[0].turn_number);
  EXPECT_NE(synth_prompt.find("Contributor draft #1"), std::string::npos);
  EXPECT_NE(synth_prompt.find("Contributor draft #2"), std::string::npos);

  DiscussionTurnExecutionContext synth_ctx;
  synth_ctx.role = DiscussionTurnRole::SYNTHESIZER;
  synth_ctx.current_points = synth_disc.current_points;
  synth_ctx.semantic_validator = [&](ParsedDiscussionTurnPayload const& candidate) {
    return validate_turn_payload_for_dispatch(synth_disc, synth_plans[0].role, candidate);
  };
  DiscussionTurnExecutionResult const synth_res =
      execute_discussion_turn(synth_plans[0].provider, loc, synth_prompt,
                              synth_plans[0].turn_number, config, nullptr, synth_ctx);
  EXPECT_TRUE(synth_res.used_repair_retry);
  EXPECT_FALSE(synth_res.failure.has_value());
  ASSERT_TRUE(synth_res.payload.has_value());
  EXPECT_EQ(require_value(synth_res.payload).brief, "Synthesized repaired brief");
  EXPECT_EQ(require_value(synth_res.payload).prose, "Synthesized narrative missing trailer");
}

}  // namespace
}  // namespace moe::parent
