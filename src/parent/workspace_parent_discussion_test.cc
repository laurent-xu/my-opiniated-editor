#include <gtest/gtest.h>
#include <poll.h>
#include <sys/stat.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "src/parent/discussion/discussion.h"
#include "src/parent/discussion/discussion_reducer.h"
#include "src/parent/workspace_parent_internal.h"

namespace moe::parent {
namespace {

std::filesystem::path unique_temp_dir(std::string const& name) {
  char const* const tmp = std::getenv("TEST_TMPDIR");
  std::filesystem::path const base = (tmp != nullptr && tmp[0] != '\0')
                                         ? std::filesystem::path(tmp)
                                         : std::filesystem::temp_directory_path();
  std::filesystem::path const dir = base / ("moe_parent_disc_test_" + name);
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

struct ScopedGitExecutableEnv {
  std::optional<std::string> previous;

  explicit ScopedGitExecutableEnv(std::filesystem::path const& script_path) {
    if (char const* const existing = std::getenv("MOE_DISCUSSION_GIT_EXECUTABLE");
        existing != nullptr) {
      previous = existing;
    }
    ::setenv("MOE_DISCUSSION_GIT_EXECUTABLE", script_path.c_str(), 1);
  }

  ~ScopedGitExecutableEnv() {
    if (previous.has_value()) {
      ::setenv("MOE_DISCUSSION_GIT_EXECUTABLE", previous->c_str(), 1);
    } else {
      ::unsetenv("MOE_DISCUSSION_GIT_EXECUTABLE");
    }
  }
};

struct ParentTestHarness {
  std::filesystem::path root;
  std::unique_ptr<TrayManager> trays;
  std::unique_ptr<ParentCommandDispatcher> dispatcher;
  std::unique_ptr<AgentContext> agent;
  std::unique_ptr<WorkspaceServices> services;

  static ParentTestHarness create(std::string const& name) {
    std::filesystem::path const root = unique_temp_dir(name);
    std::filesystem::path const state_dir = root / "state";
    std::filesystem::create_directories(state_dir);

    std::filesystem::path const slow_provider = write_executable_script(root / "slow_provider.sh",
                                                                        "#!/bin/sh\n"
                                                                        "trap 'exit 0' TERM INT\n"
                                                                        "sleep 10 &\n"
                                                                        "wait $!\n");

    DiscussionProviderCommandConfig disc_cfg;
    disc_cfg.commands.antigravity = {slow_provider.string()};
    disc_cfg.commands.codex = {slow_provider.string()};
    disc_cfg.commands.claude_code = {slow_provider.string()};
    disc_cfg.scratch_directory = root / "scratch";
    disc_cfg.cancel_grace_period = std::chrono::seconds(2);

    std::unique_ptr<TrayManager> trays = TrayManager::start(TrayConfig{
        .command = {"/bin/sh"},
        .working_directory = root,
        .initial_size = DEFAULT_TERMINAL_SIZE,
        .estimate_layout_sizes = true,
        .shell_environment = {},
    });
    auto dispatcher = std::make_unique<ParentCommandDispatcher>(
        *trays, ParentCommandDispatcherConfig{
                    .parent_executable = "/bin/true",
                    .protected_worktree_path = {},
                    .worktree_registry_path = state_dir / "worktrees.pb",
                    .git_executable = "/bin/true",
                    .fzf_executable = "/bin/true",
                    .confirm_last_pane_close = false,
                });

    AgentSessionTimestamp const now = current_agent_timestamp();
    auto agent = std::make_unique<AgentContext>(AgentContext{
        .event_channel = nullptr,
        .runtime = AgentSessionRuntime::load_or_recover(state_dir / "agents.pb",
                                                        AgentProviderCommands{}, now),
        .overlay = nullptr,
        .fzf_executable = "/bin/true",
        .browser_document_visible = false,
        .visible_tray_key = {},
        .visible_panes = {},
        .mobile_document_visible = false,
        .mobile_visible_tray_key = {},
        .mobile_visible_pane = std::nullopt,
        .mobile_visibility_expires_at = {},
        .pane_status_parsers = {},
        .pending_kills = {},
        .pending_delayed_writes = {},
        .pending_pane_pastes = {},
        .pending_launches = {},
        .revoked_handoff_launch_ids = {},
        .confirmed_verified_launches = {},
        .confirmed_verified_launches_by_pane = {},
        .last_maintenance_at = now,
        .pending_tray_launch = std::nullopt,
        .pending_existing_session_quote = std::nullopt,
        .last_preview_redraw_at = {},
        .preview_redraw_dirty = false,
    });
    std::unique_ptr<WorkspaceServices> services(new WorkspaceServices{
        .clipboard =
            ClipboardContext{
                .manager = ClipboardManager::load_or_recover(state_dir / "clipboard"),
                .overlay = nullptr,
                .parent_executable = "/bin/true",
                .fzf_executable = "/bin/true",
            },
        .ledger =
            LedgerContext{
                .manager = LedgerManager::load_or_recover(state_dir / "ledger"),
                .overlay = nullptr,
                .fzf_executable = "/bin/true",
            },
        .discussion =
            DiscussionContext{
                .manager = DiscussionManager::load_or_recover(
                    state_dir / "discussions.pb", disc_cfg, current_discussion_timestamp()),
                .queue = UnifiedQueueCoordinator(),
                .pending_creates = {},
            },
        .file_search = {},
        .ipc = nullptr,
        .editor_scripts = std::nullopt,
        .search_editor_overlay = nullptr,
        .search_history = SelectionSearchHistory::load_or_recover(state_dir / "search_history.pb"),
        .search_history_overlay = nullptr,
        .search_history_overlay_queries = {},
        .parent_executable = "/bin/true",
        .protected_worktree_path = {},
        .worktree_registry_path = state_dir / "worktrees.pb",
        .git_executable = "/bin/true",
        .known_worktrees_mtime = std::nullopt,
        .known_repositories = {},
        .known_worktrees = {},
        .tracked_worktrees = {},
        .worktree_display = {},
        .known_live_worktree_branches = {},
        .pending_tray_provisions = {},
        .host_resources = HostResourceSampler(),
    });
    return ParentTestHarness{
        .root = root,
        .trays = std::move(trays),
        .dispatcher = std::move(dispatcher),
        .agent = std::move(agent),
        .services = std::move(services),
    };
  }

  ~ParentTestHarness() {
    if (services != nullptr) {
      cancel_pending_discussion_creates(*services);
      services->discussion.manager.shutdown();
    }
  }
};

void drain_pending_creates(ParentTestHarness& h) {
  auto const deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  ParentChannels const no_channels{};
  while (!h.services->discussion.pending_creates.empty() &&
         std::chrono::steady_clock::now() < deadline) {
    static_cast<void>(poll_pending_discussion_creates(*h.trays, *h.dispatcher, *h.agent,
                                                      *h.services, no_channels, false));
    if (!h.services->discussion.pending_creates.empty()) {
      ::poll(nullptr, 0, 10);
    }
  }
}

TEST(WorkspaceParentDiscussionTest, ValidatesUpfrontAndPropagatesModeAcrossImmediateAndAsyncGit) {
  ParentTestHarness h = ParentTestHarness::create("mode_prop");
  std::filesystem::path const fake_git = write_executable_script(h.root / "fake_git.sh",
                                                                 "#!/bin/sh\n"
                                                                 "printf 'true\\n'\n");
  ScopedGitExecutableEnv const git_env(fake_git);

  std::filesystem::path const non_git_ws = h.root / "non_git_ws";
  std::filesystem::path const git_ws = h.root / "git_ws";
  std::filesystem::create_directories(non_git_ws);
  std::filesystem::create_directories(git_ws / ".git" / "objects");
  std::filesystem::create_directories(git_ws / ".git" / "refs");
  {
    std::ofstream head_out(git_ws / ".git" / "HEAD");
    head_out << "ref: refs/heads/main\n";
  }

  ParentChannels const no_channels{};

  // 1. Upfront validation MUST reject invalid configs BEFORE queuing an AsyncGitWorktreeProbe!
  std::vector<std::string> const invalid_payloads = {
      R"({"action":"create","topic":"Bad mode","workspacePath":")" + git_ws.string() +
          R"(","mode":"bogus"})",
      R"({"action":"create","topic":"Bad manager","workspacePath":")" + git_ws.string() +
          R"(","mode":"synthesis","managerProvider":"bogus","participants":["antigravity","codex"]})",
      R"({"action":"create","topic":"Only manager","workspacePath":")" + git_ws.string() +
          R"(","mode":"synthesis","managerProvider":"claude","participants":["claude"]})",
      R"({"action":"create","topic":"Duplicate contributors","workspacePath":")" + git_ws.string() +
          R"(","mode":"synthesis","managerProvider":"antigravity","participants":["codex","codex"]})",
      R"({"action":"create","topic":"Iterative with manager","workspacePath":")" + git_ws.string() +
          R"(","mode":"iterative","managerProvider":"codex","participants":["antigravity","codex"]})",
      R"({"action":"create","topic":"Iterative three providers","workspacePath":")" +
          git_ws.string() +
          R"(","mode":"iterative","participants":["antigravity","codex","claude"]})",
  };
  for (std::string const& payload : invalid_payloads) {
    static_cast<void>(handle_discussion_browser_action(*h.trays, *h.dispatcher, *h.agent,
                                                       *h.services, payload, DEFAULT_TERMINAL_SIZE,
                                                       no_channels));
    EXPECT_TRUE(h.services->discussion.pending_creates.empty()) << payload;
    EXPECT_TRUE(h.services->discussion.manager.all_discussions().empty()) << payload;
    EXPECT_TRUE(h.services->discussion.manager.status_notice().has_value()) << payload;
  }

  // 2. Immediate non-git create with omitted mode defaults to SYNTHESIS (Agy manager, Agy + Codex).
  std::string const immediate_default =
      R"({"action":"create","topic":"Immediate default","workspacePath":")" + non_git_ws.string() +
      R"("})";
  ASSERT_TRUE(handle_discussion_browser_action(*h.trays, *h.dispatcher, *h.agent, *h.services,
                                               immediate_default, DEFAULT_TERMINAL_SIZE,
                                               no_channels));
  EXPECT_TRUE(h.services->discussion.pending_creates.empty());
  ASSERT_EQ(h.services->discussion.manager.all_discussions().size(), 1U);
  Discussion const* const d_default = h.services->discussion.manager.all_discussions()[0];
  EXPECT_EQ(d_default->mode, DiscussionMode::SYNTHESIS);
  EXPECT_EQ(d_default->manager_provider, std::optional<AgentProvider>(AgentProvider::ANTIGRAVITY));
  EXPECT_EQ(d_default->participants,
            (std::vector<AgentProvider>{AgentProvider::ANTIGRAVITY, AgentProvider::CODEX}));
  EXPECT_FALSE(d_default->location.is_git_repository);

  // 3. Immediate non-git create preserves explicit Codex manager + [Agy, Claude] contributors.
  std::string const immediate_codex =
      R"({"action":"create","topic":"Immediate codex manager","workspacePath":")" +
      non_git_ws.string() +
      R"(","mode":"synthesis","managerProvider":"codex","participants":["antigravity","claude"]})";
  ASSERT_TRUE(handle_discussion_browser_action(*h.trays, *h.dispatcher, *h.agent, *h.services,
                                               immediate_codex, DEFAULT_TERMINAL_SIZE,
                                               no_channels));
  ASSERT_EQ(h.services->discussion.manager.all_discussions().size(), 2U);
  Discussion const* d_codex = nullptr;
  for (Discussion const* const d : h.services->discussion.manager.all_discussions()) {
    if (d->topic == "Immediate codex manager") {
      d_codex = d;
    }
  }
  ASSERT_NE(d_codex, nullptr);
  EXPECT_EQ(d_codex->mode, DiscussionMode::SYNTHESIS);
  EXPECT_EQ(d_codex->manager_provider, std::optional<AgentProvider>(AgentProvider::CODEX));
  EXPECT_EQ(d_codex->participants,
            (std::vector<AgentProvider>{AgentProvider::ANTIGRAVITY, AgentProvider::CLAUDE_CODE}));

  // 4. Async Git-probe create MUST preserve non-default mode="iterative" AND non-default
  // synthesis managerProvider="codex", participants=["antigravity","claude"] across probe finish!
  std::string const async_iter =
      R"({"action":"create","topic":"Async iterative","workspacePath":")" + git_ws.string() +
      R"(","mode":"iterative","participants":["codex","claude"]})";
  static_cast<void>(handle_discussion_browser_action(*h.trays, *h.dispatcher, *h.agent, *h.services,
                                                     async_iter, DEFAULT_TERMINAL_SIZE,
                                                     no_channels));
  ASSERT_EQ(h.services->discussion.pending_creates.size(), 1U);
  EXPECT_EQ(h.services->discussion.pending_creates[0].mode, DiscussionMode::ITERATIVE);
  EXPECT_FALSE(h.services->discussion.pending_creates[0].manager_provider.has_value());

  std::string const async_synth =
      R"({"action":"create","topic":"Async codex synth","workspacePath":")" + git_ws.string() +
      R"(","mode":"synthesis","managerProvider":"codex","participants":["antigravity","claude"]})";
  static_cast<void>(handle_discussion_browser_action(*h.trays, *h.dispatcher, *h.agent, *h.services,
                                                     async_synth, DEFAULT_TERMINAL_SIZE,
                                                     no_channels));
  ASSERT_EQ(h.services->discussion.pending_creates.size(), 2U);
  EXPECT_EQ(h.services->discussion.pending_creates[1].mode, DiscussionMode::SYNTHESIS);
  EXPECT_EQ(h.services->discussion.pending_creates[1].manager_provider,
            std::optional<AgentProvider>(AgentProvider::CODEX));

  drain_pending_creates(h);
  ASSERT_TRUE(h.services->discussion.pending_creates.empty());

  Discussion const* d_async_iter = nullptr;
  Discussion const* d_async_synth = nullptr;
  for (Discussion const* const d : h.services->discussion.manager.all_discussions()) {
    if (d->topic == "Async iterative") {
      d_async_iter = d;
    } else if (d->topic == "Async codex synth") {
      d_async_synth = d;
    }
  }
  ASSERT_NE(d_async_iter, nullptr);
  EXPECT_EQ(d_async_iter->mode, DiscussionMode::ITERATIVE);
  EXPECT_FALSE(d_async_iter->manager_provider.has_value());
  EXPECT_EQ(d_async_iter->participants,
            (std::vector<AgentProvider>{AgentProvider::CODEX, AgentProvider::CLAUDE_CODE}));
  EXPECT_TRUE(d_async_iter->location.is_git_repository);

  ASSERT_NE(d_async_synth, nullptr);
  EXPECT_EQ(d_async_synth->mode, DiscussionMode::SYNTHESIS);
  EXPECT_EQ(d_async_synth->manager_provider, std::optional<AgentProvider>(AgentProvider::CODEX));
  EXPECT_EQ(d_async_synth->participants,
            (std::vector<AgentProvider>{AgentProvider::ANTIGRAVITY, AgentProvider::CLAUDE_CODE}));
  EXPECT_TRUE(d_async_synth->location.is_git_repository);

  // 5. Ledger-spawned discussion adopts default SYNTHESIS (Agy manager, Agy + Codex).
  TrayAgentSpawnRequest ledger_req;
  ledger_req.initial_prompt = "Ledger synthesis discussion";
  ledger_req.focus = false;
  TrayAgentSpawnResult const ledger_res =
      start_ledger_discussion(*h.trays, *h.dispatcher, *h.agent, *h.services, ledger_req,
                              h.trays->active_id().key(), non_git_ws, no_channels);
  ASSERT_TRUE(ledger_res.ok) << ledger_res.error;
  Discussion const* const d_ledger =
      h.services->discussion.manager.find(DiscussionId(ledger_res.discussion_id));
  ASSERT_NE(d_ledger, nullptr);
  EXPECT_EQ(d_ledger->mode, DiscussionMode::SYNTHESIS);
  EXPECT_EQ(d_ledger->manager_provider, std::optional<AgentProvider>(AgentProvider::ANTIGRAVITY));
  EXPECT_EQ(d_ledger->participants,
            (std::vector<AgentProvider>{AgentProvider::ANTIGRAVITY, AgentProvider::CODEX}));
}

}  // namespace
}  // namespace moe::parent
