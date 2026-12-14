#include "src/parent/discussion/discussion_queue_projection.h"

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
#include <variant>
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
  std::filesystem::path const dir = base / ("moe_discussion_queue_test_" + name);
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

void pump_until_settled(DiscussionManager& manager, DiscussionId const& id) {
  auto const deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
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

TEST(DiscussionQueueProjectionTest, ProjectsOrderingCountsPriorityQuickJumpAndPickers) {
  std::filesystem::path const dir = unique_temp_dir("unified");
  std::filesystem::path const workspace = dir / "ws";
  std::filesystem::create_directories(workspace);

  std::filesystem::path const fake_agy = write_executable_script(
      dir / "fake_agy.sh",
      "#!/bin/sh\n"
      "printf '%s\\n' '{\"event\":\"result\",\"result\":{\"conversation_id\":\"a1\","
      "\"status\":\"SUCCESS\",\"response\":\"ok\\n```json\\n"
      "{\\\"verdict\\\":\\\"PROPOSAL\\\",\\\"brief\\\":\\\"Unified brief\\\","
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
      "agree\n"
      "```json\n"
      "{\"verdict\":\"AGREED\",\"point_stances\":[{\"point_id\":\"p1\",\"revision\":1,"
      "\"stance\":\"support\",\"rationale\":\"agree\"}]}\n"
      "```\n"
      "EOF\n"
      "printf '%s\\n' '{\"type\":\"turn.completed\"}'\n");

  PaneId const pane_one = require_value(PaneId::from_value(1U));
  PaneId const pane_two = require_value(PaneId::from_value(2U));

  AgentSessionRuntime agents = AgentSessionRuntime::load_or_recover(
      dir / "agents.pb", AgentProviderCommands{}, AgentSessionTimestamp(1000));
  AgentSessionId const a_working = agents.register_cli_launch(AgentProvider::CODEX,
                                                              AgentSessionLocation{
                                                                  .tray_key = "anonymous:1",
                                                                  .tray_label = "ws",
                                                                  .workspace_path = workspace,
                                                                  .pane_id = pane_one,
                                                              },
                                                              AgentSessionTimestamp(1000));
  AgentSessionId const a_idle = agents.register_cli_launch(AgentProvider::ANTIGRAVITY,
                                                           AgentSessionLocation{
                                                               .tray_key = "anonymous:1",
                                                               .tray_label = "ws",
                                                               .workspace_path = workspace,
                                                               .pane_id = pane_two,
                                                           },
                                                           AgentSessionTimestamp(1050));
  ASSERT_TRUE(agents.handle_program_status("anonymous:1", pane_one,
                                           OscProgramStatusEvent{
                                               .state = OscProgramState::WORKING,
                                               .blocked_kind = std::nullopt,
                                               .app = "codex",
                                           },
                                           /*pane_visible=*/false, AgentSessionTimestamp(1100)));
  ASSERT_EQ(agents.find(a_working)->state, AgentSessionState::WORKING);
  ASSERT_EQ(agents.find(a_idle)->state, AgentSessionState::SEEN_IDLE);

  DiscussionProviderCommandConfig disc_cfg;
  disc_cfg.commands.antigravity = {fake_agy.string()};
  disc_cfg.commands.codex = {fake_codex.string()};
  disc_cfg.scratch_directory = dir / "scratch";
  DiscussionManager discussions = DiscussionManager::load_or_recover(
      dir / "discussions.pb", disc_cfg, DiscussionTimestamp(1000));
  std::string const workspace_str = workspace.string();
  DiscussionLocation const loc =
      require_value(resolve_discussion_location(DiscussionLocationInput{
                                                    .tray_key = "anonymous:1",
                                                    .tray_label = "ws",
                                                    .workspace_path = workspace_str,
                                                })
                        .location);
  DiscussionId const d_unread = require_value(
      discussions
          .create_and_start("Architecture", loc, {AgentProvider::ANTIGRAVITY, AgentProvider::CODEX},
                            DiscussionTimestamp(1200))
          .id);
  pump_until_settled(discussions, d_unread);
  ASSERT_EQ(discussions.find(d_unread)->state, AgentSessionState::UNREAD_FINISHED);

  // Bind a_working as implementer; counts must still treat discussion and implementer separately.
  ASSERT_TRUE(discussions.record_handoff(d_unread, AgentProvider::CODEX, "Handoff", a_working,
                                         DiscussionTimestamp(2500)));

  UnifiedQueueCoordinator queue;
  AgentAttentionCounts const counts =
      UnifiedQueueCoordinator::compute_attention_counts(agents, discussions);
  EXPECT_EQ(counts.agents, 3U);
  EXPECT_EQ(counts.action, 0U);
  EXPECT_EQ(counts.unread, 1U);
  EXPECT_EQ(counts.working, 1U);

  // Queue ordering: B (d_unread) < C (a_working) < D (a_idle).
  std::vector<ProjectedQueueRow> const rows = queue.project_active_queue(agents, discussions);
  ASSERT_EQ(rows.size(), 3U);
  EXPECT_EQ(rows[0].kind, QueueItemKind::DISCUSSION);
  EXPECT_EQ(rows[0].id, d_unread.value());
  EXPECT_EQ(rows[1].kind, QueueItemKind::AGENT_SESSION);
  EXPECT_EQ(rows[1].id, a_working.value());
  EXPECT_EQ(rows[2].kind, QueueItemKind::AGENT_SESSION);
  EXPECT_EQ(rows[2].id, a_idle.value());

  // Unified P1/P2 across agent and discussion, plus move up/down.
  QueueItemKey const key_agent{.kind = QueueItemKind::AGENT_SESSION, .id = a_idle.value()};
  QueueItemKey const key_disc{.kind = QueueItemKind::DISCUSSION, .id = d_unread.value()};
  EXPECT_TRUE(queue.toggle_priority(key_agent, agents, discussions));
  EXPECT_TRUE(queue.toggle_priority(key_disc, agents, discussions));
  EXPECT_EQ(queue.priority_rank(key_agent), 1U);
  EXPECT_EQ(queue.priority_rank(key_disc), 2U);
  EXPECT_TRUE(queue.move_priority(key_disc, AgentPriorityDirection::UP, agents, discussions));
  EXPECT_EQ(queue.priority_rank(key_disc), 1U);
  EXPECT_EQ(queue.priority_rank(key_agent), 2U);

  // Quick-jump visits B (d_unread), D (a_idle), then C (a_working last).
  QueueItemTarget const j1 =
      require_value(queue.quick_jump_next(agents, discussions, std::nullopt));
  ASSERT_TRUE(std::holds_alternative<QueueDiscussionTarget>(j1));
  EXPECT_EQ(std::get<QueueDiscussionTarget>(j1).discussion_id, d_unread);

  QueueItemTarget const j2 = require_value(queue.quick_jump_next(agents, discussions, key_disc));
  ASSERT_TRUE(std::holds_alternative<QueuePaneTarget>(j2));
  EXPECT_EQ(std::get<QueuePaneTarget>(j2).session_id, a_idle);

  QueueItemTarget const j3 = require_value(queue.quick_jump_next(agents, discussions, key_agent));
  ASSERT_TRUE(std::holds_alternative<QueuePaneTarget>(j3));
  EXPECT_EQ(std::get<QueuePaneTarget>(j3).session_id, a_working);

  // Recent picker includes both agents and discussion with priority label.
  std::vector<AgentSessionPickerRow> const recent =
      queue.build_unified_picker_rows(agents, discussions, AgentPickerView::RECENT, 3000);
  ASSERT_EQ(recent.size(), 3U);
  EXPECT_EQ(recent[0].discussion_id, d_unread.value());
  EXPECT_FALSE(recent[0].id.has_value());
  EXPECT_NE(recent[0].display_line.find("P1"), std::string::npos);

  // Archiving discussion clears its priority and moves it to Archive picker.
  EXPECT_EQ(discussions.request_archive(d_unread, DiscussionTimestamp(4000)),
            AgentArchiveOutcome::ARCHIVED);
  queue.sync_from_sources(agents, discussions);
  EXPECT_FALSE(queue.priority_rank(key_disc).has_value());
  EXPECT_EQ(queue.priority_rank(key_agent), 1U);

  std::vector<AgentSessionPickerRow> const archived =
      queue.build_unified_picker_rows(agents, discussions, AgentPickerView::ARCHIVE, 4500);
  ASSERT_EQ(archived.size(), 1U);
  EXPECT_EQ(archived[0].discussion_id, d_unread.value());
}

TEST(DiscussionQueueProjectionTest, QuickJumpPreservesCycleAcrossUnreadSeenAcknowledgements) {
  std::filesystem::path const dir = unique_temp_dir("quick_jump_ack");
  std::filesystem::path const workspace = dir / "ws";
  std::filesystem::create_directories(workspace);

  PaneId const pane_one = require_value(PaneId::from_value(1U));
  PaneId const pane_two = require_value(PaneId::from_value(2U));
  PaneId const pane_three = require_value(PaneId::from_value(3U));

  AgentSessionRuntime agents = AgentSessionRuntime::load_or_recover(
      dir / "agents.pb", AgentProviderCommands{}, AgentSessionTimestamp(1000));
  AgentSessionId const s_action = agents.register_cli_launch(AgentProvider::CLAUDE_CODE,
                                                             AgentSessionLocation{
                                                                 .tray_key = "anonymous:1",
                                                                 .tray_label = "ws",
                                                                 .workspace_path = workspace,
                                                                 .pane_id = pane_one,
                                                             },
                                                             AgentSessionTimestamp(1000));
  AgentSessionId const s_unread = agents.register_cli_launch(AgentProvider::CODEX,
                                                             AgentSessionLocation{
                                                                 .tray_key = "anonymous:1",
                                                                 .tray_label = "ws",
                                                                 .workspace_path = workspace,
                                                                 .pane_id = pane_two,
                                                             },
                                                             AgentSessionTimestamp(1010));
  AgentSessionId const s_working = agents.register_cli_launch(AgentProvider::ANTIGRAVITY,
                                                              AgentSessionLocation{
                                                                  .tray_key = "anonymous:1",
                                                                  .tray_label = "ws",
                                                                  .workspace_path = workspace,
                                                                  .pane_id = pane_three,
                                                              },
                                                              AgentSessionTimestamp(1020));

  ASSERT_TRUE(agents.handle_program_status("anonymous:1", pane_one,
                                           OscProgramStatusEvent{
                                               .state = OscProgramState::BLOCKED,
                                               .blocked_kind = OscBlockedKind::PERMISSION,
                                               .app = "claude",
                                           },
                                           /*pane_visible=*/false, AgentSessionTimestamp(1100)));
  ASSERT_TRUE(agents.handle_program_status("anonymous:1", pane_two,
                                           OscProgramStatusEvent{
                                               .state = OscProgramState::WORKING,
                                               .blocked_kind = std::nullopt,
                                               .app = "codex",
                                           },
                                           /*pane_visible=*/false, AgentSessionTimestamp(1110)));
  ASSERT_TRUE(agents.handle_program_status("anonymous:1", pane_two,
                                           OscProgramStatusEvent{
                                               .state = OscProgramState::IDLE,
                                               .blocked_kind = std::nullopt,
                                               .app = "codex",
                                           },
                                           /*pane_visible=*/false, AgentSessionTimestamp(1120)));
  ASSERT_TRUE(agents.handle_program_status("anonymous:1", pane_three,
                                           OscProgramStatusEvent{
                                               .state = OscProgramState::WORKING,
                                               .blocked_kind = std::nullopt,
                                               .app = "antigravity",
                                           },
                                           /*pane_visible=*/false, AgentSessionTimestamp(1130)));

  DiscussionManager discussions = DiscussionManager::load_or_recover(
      dir / "discussions.pb", DiscussionProviderCommandConfig{}, DiscussionTimestamp(1000));
  UnifiedQueueCoordinator queue;

  QueueItemTarget const j1 =
      require_value(queue.quick_jump_next(agents, discussions, std::nullopt));
  ASSERT_TRUE(std::holds_alternative<QueuePaneTarget>(j1));
  EXPECT_EQ(std::get<QueuePaneTarget>(j1).session_id, s_action);

  QueueItemKey const key_action{.kind = QueueItemKind::AGENT_SESSION, .id = s_action.value()};
  QueueItemTarget const j2 = require_value(queue.quick_jump_next(agents, discussions, key_action));
  ASSERT_TRUE(std::holds_alternative<QueuePaneTarget>(j2));
  EXPECT_EQ(std::get<QueuePaneTarget>(j2).session_id, s_unread);

  // Focusing s_unread acknowledges B -> D; quick-jump must continue to s_working rather than
  // restarting back at s_action.
  ASSERT_TRUE(
      agents.acknowledge_focused_pane("anonymous:1", pane_two, AgentSessionTimestamp(1200)));
  ASSERT_EQ(agents.find(s_unread)->state, AgentSessionState::SEEN_IDLE);

  QueueItemKey const key_unread{.kind = QueueItemKind::AGENT_SESSION, .id = s_unread.value()};
  QueueItemTarget const j3 = require_value(queue.quick_jump_next(agents, discussions, key_unread));
  ASSERT_TRUE(std::holds_alternative<QueuePaneTarget>(j3));
  EXPECT_EQ(std::get<QueuePaneTarget>(j3).session_id, s_working);

  // After completing a full cycle, a new WORKING -> UNREAD_FINISHED completion on s_unread
  // must rebuild the cycle and jump straight back to s_unread (ahead of s_working).
  ASSERT_TRUE(agents.handle_program_status("anonymous:1", pane_two,
                                           OscProgramStatusEvent{
                                               .state = OscProgramState::WORKING,
                                               .blocked_kind = std::nullopt,
                                               .app = "codex",
                                           },
                                           /*pane_visible=*/false, AgentSessionTimestamp(1300)));
  ASSERT_TRUE(agents.handle_program_status("anonymous:1", pane_two,
                                           OscProgramStatusEvent{
                                               .state = OscProgramState::IDLE,
                                               .blocked_kind = std::nullopt,
                                               .app = "codex",
                                           },
                                           /*pane_visible=*/false, AgentSessionTimestamp(1400)));
  ASSERT_EQ(agents.find(s_unread)->state, AgentSessionState::UNREAD_FINISHED);

  QueueItemKey const key_working{.kind = QueueItemKind::AGENT_SESSION, .id = s_working.value()};
  QueueItemTarget const j4 = require_value(queue.quick_jump_next(agents, discussions, key_working));
  ASSERT_TRUE(std::holds_alternative<QueuePaneTarget>(j4));
  EXPECT_EQ(std::get<QueuePaneTarget>(j4).session_id, s_action);
  QueueItemTarget const j5 = require_value(queue.quick_jump_next(agents, discussions, key_action));
  ASSERT_TRUE(std::holds_alternative<QueuePaneTarget>(j5));
  EXPECT_EQ(std::get<QueuePaneTarget>(j5).session_id, s_unread);

  // External acknowledgement on an UNVISITED unread item must NOT be conflated with a visit:
  // With [s_unread_1 (UNREAD), s_unread_2 (UNREAD), s_unread_3 (UNREAD)], step only to s_unread_1,
  // then externally acknowledge unvisited s_unread_2 -> cycle must rebuild so still-unread
  // s_unread_3 is visited BEFORE newly-idle s_unread_2!
  PaneId const pane_four = require_value(PaneId::from_value(4U));
  AgentSessionId const s_u1 = agents.register_cli_launch(AgentProvider::CODEX,
                                                         AgentSessionLocation{
                                                             .tray_key = "anonymous:1",
                                                             .tray_label = "ws",
                                                             .workspace_path = workspace,
                                                             .pane_id = pane_four,
                                                         },
                                                         AgentSessionTimestamp(1450));
  ASSERT_TRUE(agents.handle_program_status(
      "anonymous:1", pane_four,
      OscProgramStatusEvent{.state = OscProgramState::WORKING, .app = "codex"},
      /*pane_visible=*/false, AgentSessionTimestamp(1460)));
  ASSERT_TRUE(agents.handle_program_status(
      "anonymous:1", pane_four,
      OscProgramStatusEvent{.state = OscProgramState::IDLE, .app = "codex"},
      /*pane_visible=*/false, AgentSessionTimestamp(1470)));
  // Now active unread items include s_unread (pane_two, t=1400) and s_u1 (pane_four, t=1470),
  // plus s_action (pane_one, NEEDS_ACTION) and s_working (pane_three, WORKING).
  queue.invalidate_navigation();
  QueueItemTarget const r1 =
      require_value(queue.quick_jump_next(agents, discussions, std::nullopt));
  ASSERT_TRUE(std::holds_alternative<QueuePaneTarget>(r1));
  EXPECT_EQ(std::get<QueuePaneTarget>(r1).session_id, s_action);
  // Externally acknowledge unvisited s_unread (pane_two) -> drops from UNREAD to SEEN_IDLE.
  ASSERT_TRUE(
      agents.acknowledge_focused_pane("anonymous:1", pane_two, AgentSessionTimestamp(1500)));
  ASSERT_EQ(agents.find(s_unread)->state, AgentSessionState::SEEN_IDLE);
  // Cycle must rebuild and jump to still-UNREAD s_u1 ahead of externally-acknowledged s_unread!
  QueueItemTarget const r2 = require_value(queue.quick_jump_next(agents, discussions, key_action));
  ASSERT_TRUE(std::holds_alternative<QueuePaneTarget>(r2));
  EXPECT_EQ(std::get<QueuePaneTarget>(r2).session_id, s_u1);

  // R3-M4: Recent picker MUST follow main queue order (Category -> Priority -> Entry time),
  // NOT raw recency (so older NEEDS_ACTION s_action appears ahead of a brand-new WORKING agent
  // at t=9999!).
  PaneId const pane_five = require_value(PaneId::from_value(5U));
  AgentSessionId const s_fresh_working = agents.register_cli_launch(AgentProvider::CODEX,
                                                                    AgentSessionLocation{
                                                                        .tray_key = "anonymous:1",
                                                                        .tray_label = "ws",
                                                                        .workspace_path = workspace,
                                                                        .pane_id = pane_five,
                                                                    },
                                                                    AgentSessionTimestamp(9999));
  ASSERT_TRUE(agents.handle_program_status(
      "anonymous:1", pane_five,
      OscProgramStatusEvent{.state = OscProgramState::WORKING, .app = "codex"},
      /*pane_visible=*/false, AgentSessionTimestamp(9999)));
  std::vector<AgentSessionPickerRow> const picker_recent =
      queue.build_unified_picker_rows(agents, discussions, AgentPickerView::RECENT, 10000);
  ASSERT_EQ(picker_recent.size(), 5U);
  EXPECT_EQ(picker_recent[0].id, s_action);
  EXPECT_EQ(picker_recent[1].id, s_u1);
  EXPECT_EQ(picker_recent[2].id, s_working);
  EXPECT_EQ(picker_recent[3].id, s_fresh_working);
  EXPECT_EQ(picker_recent[4].id, s_unread);
}

TEST(DiscussionQueueProjectionTest, MixedDiscussionAndAgentPriorityOrderSurvivesRestart) {
  std::filesystem::path const dir = unique_temp_dir("mixed_priority_restart");
  std::filesystem::path const workspace = dir / "ws";
  std::filesystem::create_directories(workspace);

  std::filesystem::path const fake_agy = write_executable_script(
      dir / "fake_agy.sh",
      "#!/bin/sh\n"
      "printf '%s\\n' '{\"event\":\"result\",\"result\":{\"conversation_id\":\"a1\","
      "\"status\":\"SUCCESS\",\"response\":\"ok\\n```json\\n"
      "{\\\"verdict\\\":\\\"PROPOSAL\\\",\\\"brief\\\":\\\"Persisted priority brief\\\","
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
      "agree\n"
      "```json\n"
      "{\"verdict\":\"AGREED\",\"point_stances\":[{\"point_id\":\"p1\",\"revision\":1,"
      "\"stance\":\"support\",\"rationale\":\"agree\"}]}\n"
      "```\n"
      "EOF\n"
      "printf '%s\\n' '{\"type\":\"turn.completed\"}'\n");

  std::filesystem::path const agents_store = dir / "agents.pb";
  std::filesystem::path const discussions_store = dir / "discussions.pb";
  DiscussionProviderCommandConfig disc_cfg;
  disc_cfg.commands.antigravity = {fake_agy.string()};
  disc_cfg.commands.codex = {fake_codex.string()};
  disc_cfg.scratch_directory = dir / "scratch";

  PaneId const pane_one = require_value(PaneId::from_value(1U));
  AgentSessionId agent_id("unset");
  DiscussionId disc_id("unset");
  {
    AgentSessionRuntime agents = AgentSessionRuntime::load_or_recover(
        agents_store, AgentProviderCommands{}, AgentSessionTimestamp(1000));
    agent_id = agents.register_cli_launch(AgentProvider::ANTIGRAVITY,
                                          AgentSessionLocation{
                                              .tray_key = "anonymous:1",
                                              .tray_label = "ws",
                                              .workspace_path = workspace,
                                              .pane_id = pane_one,
                                          },
                                          AgentSessionTimestamp(1050));
    // Identify agent_id with a provider conversation ID so it survives restart reconciliation.
    std::string const identify_hook =
        R"({"launchId":")" + agent_id.value() +
        R"(","provider":"antigravity","payload":"{\"conversationId\":\"agy-prio-1\",\"hookEventName\":\"Stop\",\"terminationReason\":\"NO_TOOL_CALL\",\"fullyIdle\":true}"})";
    EXPECT_TRUE(
        agents
            .handle_provider_event(
                identify_hook, AgentProviderEventRouteContext{
                                   .received_at = AgentSessionTimestamp(1060),
                                   .is_pane_visible = [](std::string_view, PaneId) { return true; },
                                   .resolve_pane_location =
                                       [&](std::string_view, PaneId) {
                                         return AgentSessionLocation{
                                             .tray_key = "anonymous:1",
                                             .tray_label = "ws",
                                             .workspace_path = workspace,
                                             .pane_id = pane_one,
                                         };
                                       },
                                   .allocate_session_id = {},
                               })
            .state_changed);
    DiscussionManager discussions =
        DiscussionManager::load_or_recover(discussions_store, disc_cfg, DiscussionTimestamp(1000));
    std::string const workspace_str = workspace.string();
    DiscussionLocation const loc =
        require_value(resolve_discussion_location(DiscussionLocationInput{
                                                      .tray_key = "anonymous:1",
                                                      .tray_label = "ws",
                                                      .workspace_path = workspace_str,
                                                  })
                          .location);
    disc_id =
        require_value(discussions
                          .create_and_start("Priority Persistence", loc,
                                            {AgentProvider::ANTIGRAVITY, AgentProvider::CODEX},
                                            DiscussionTimestamp(1100))
                          .id);
    pump_until_settled(discussions, disc_id);

    UnifiedQueueCoordinator queue;
    QueueItemKey const key_agent{.kind = QueueItemKind::AGENT_SESSION, .id = agent_id.value()};
    QueueItemKey const key_disc{.kind = QueueItemKind::DISCUSSION, .id = disc_id.value()};
    EXPECT_TRUE(queue.toggle_priority(key_agent, agents, discussions));
    EXPECT_TRUE(queue.toggle_priority(key_disc, agents, discussions));
    EXPECT_TRUE(queue.move_priority(key_disc, AgentPriorityDirection::UP, agents, discussions));
    EXPECT_EQ(queue.priority_rank(key_disc), 1U);
    EXPECT_EQ(queue.priority_rank(key_agent), 2U);
  }

  // R11-M5: Restart from disk; Discussion P1, Agent P2 must survive intact!
  QueueItemKey const key_agent{.kind = QueueItemKind::AGENT_SESSION, .id = agent_id.value()};
  QueueItemKey const key_disc{.kind = QueueItemKind::DISCUSSION, .id = disc_id.value()};
  {
    AgentSessionRuntime reloaded_agents = AgentSessionRuntime::load_or_recover(
        agents_store, AgentProviderCommands{}, AgentSessionTimestamp(3000));
    DiscussionManager reloaded_discussions =
        DiscussionManager::load_or_recover(discussions_store, disc_cfg, DiscussionTimestamp(3000));
    UnifiedQueueCoordinator reloaded_queue;
    reloaded_queue.restore_persisted_priority_order(reloaded_discussions.persisted_priority_order(),
                                                    reloaded_agents, reloaded_discussions);
    EXPECT_EQ(reloaded_queue.priority_rank(key_disc), 1U);
    EXPECT_EQ(reloaded_queue.priority_rank(key_agent), 2U);
    std::vector<ProjectedQueueRow> const rows =
        reloaded_queue.project_active_queue(reloaded_agents, reloaded_discussions);
    ASSERT_EQ(rows.size(), 2U);
    EXPECT_EQ(rows[0].kind, QueueItemKind::DISCUSSION);
    EXPECT_EQ(rows[0].id, disc_id.value());
    EXPECT_EQ(rows[0].priority_rank, 1U);
    EXPECT_EQ(rows[1].kind, QueueItemKind::AGENT_SESSION);
    EXPECT_EQ(rows[1].id, agent_id.value());
    EXPECT_EQ(rows[1].priority_rank, 2U);

    // Archiving then reopening the discussion must NOT resurrect stale discussion priority across
    // another restart.
    EXPECT_EQ(reloaded_discussions.request_archive(disc_id, DiscussionTimestamp(3100)),
              AgentArchiveOutcome::ARCHIVED);
    EXPECT_TRUE(reloaded_discussions.reopen_archived(disc_id, DiscussionTimestamp(3200)));
  }

  AgentSessionRuntime final_agents = AgentSessionRuntime::load_or_recover(
      agents_store, AgentProviderCommands{}, AgentSessionTimestamp(4000));
  DiscussionManager final_discussions =
      DiscussionManager::load_or_recover(discussions_store, disc_cfg, DiscussionTimestamp(4000));
  UnifiedQueueCoordinator final_queue;
  final_queue.restore_persisted_priority_order(final_discussions.persisted_priority_order(),
                                               final_agents, final_discussions);
  EXPECT_FALSE(final_queue.priority_rank(key_disc).has_value());
  EXPECT_EQ(final_queue.priority_rank(key_agent), 1U);
}

TEST(DiscussionQueueProjectionTest, MalformedPersistedPriorityEntriesPreserveStartupAndValidItems) {
  std::filesystem::path const dir = unique_temp_dir("malformed_priority_startup");
  std::filesystem::path const workspace = dir / "workspace";
  std::filesystem::create_directories(workspace);
  std::filesystem::path const agents_store = dir / "agent_sessions.pb";
  std::filesystem::path const discussions_store = dir / "discussions.pb";

  std::filesystem::path const fake_agy = write_executable_script(
      dir / "fake_agy.sh",
      "#!/bin/sh\n"
      "printf '%s\\n' '{\"event\":\"result\",\"result\":{\"conversation_id\":\"agy-malf-1\","
      "\"status\":\"SUCCESS\",\"response\":\"Proposal.\\n```json\\n"
      "{\\\"verdict\\\":\\\"PROPOSAL\\\",\\\"brief\\\":\\\"Keep startup safe.\\\","
      "\\\"points\\\":[{\\\"point_id\\\":\\\"p1\\\",\\\"revision\\\":1,"
      "\\\"title\\\":\\\"Validation\\\",\\\"recommendation\\\":\\\"Reject control chars\\\"}],"
      "\\\"point_stances\\\":[{\\\"point_id\\\":\\\"p1\\\",\\\"revision\\\":1,"
      "\\\"stance\\\":\\\"support\\\",\\\"rationale\\\":\\\"Safe\\\"}]}\\n```\"}}'\n");
  std::filesystem::path const fake_codex = write_executable_script(
      dir / "fake_codex.sh",
      "#!/bin/sh\n"
      "out=''\n"
      "while [ $# -gt 0 ]; do\n"
      "  if [ \"$1\" = '-o' ] && [ $# -ge 2 ]; then out=\"$2\"; shift 2; continue; fi\n"
      "  shift\n"
      "done\n"
      "cat <<'EOF' > \"$out\"\n"
      "Agreed.\n"
      "```json\n"
      "{\"verdict\":\"AGREED\",\"point_stances\":[{\"point_id\":\"p1\",\"revision\":1,"
      "\"stance\":\"support\",\"rationale\":\"Safe\"}]}\n"
      "```\n"
      "EOF\n"
      "printf '%s\\n' '{\"type\":\"turn.completed\"}'\n");

  DiscussionProviderCommandConfig disc_cfg;
  disc_cfg.commands.antigravity = {fake_agy.string()};
  disc_cfg.commands.codex = {fake_codex.string()};
  disc_cfg.scratch_directory = dir / "scratch";

  PaneId const pane_one = require_value(PaneId::from_value(1U));
  AgentSessionId agent_id("agent-1");
  DiscussionId disc_id("disc-1");
  {
    AgentSessionRuntime agents = AgentSessionRuntime::load_or_recover(
        agents_store, AgentProviderCommands{}, AgentSessionTimestamp(1000));
    agent_id = agents.register_cli_launch(AgentProvider::ANTIGRAVITY,
                                          AgentSessionLocation{
                                              .tray_key = "anonymous:1",
                                              .tray_label = "ws",
                                              .workspace_path = workspace,
                                              .pane_id = pane_one,
                                          },
                                          AgentSessionTimestamp(1000));
    std::string const identify_hook =
        R"({"launchId":")" + agent_id.value() +
        R"(","provider":"antigravity","payload":"{\"conversationId\":\"agy-malf-1\",\"hookEventName\":\"Stop\",\"terminationReason\":\"NO_TOOL_CALL\",\"fullyIdle\":true}"})";
    EXPECT_TRUE(
        agents
            .handle_provider_event(
                identify_hook, AgentProviderEventRouteContext{
                                   .received_at = AgentSessionTimestamp(1050),
                                   .is_pane_visible = [](std::string_view, PaneId) { return true; },
                                   .resolve_pane_location =
                                       [&](std::string_view, PaneId) {
                                         return AgentSessionLocation{
                                             .tray_key = "anonymous:1",
                                             .tray_label = "ws",
                                             .workspace_path = workspace,
                                             .pane_id = pane_one,
                                         };
                                       },
                                   .allocate_session_id = {},
                               })
            .state_changed);
    EXPECT_TRUE(agents.toggle_priority(agent_id));

    DiscussionManager discussions =
        DiscussionManager::load_or_recover(discussions_store, disc_cfg, DiscussionTimestamp(1000));
    std::string const workspace_str = workspace.string();
    DiscussionLocation const loc =
        require_value(resolve_discussion_location(DiscussionLocationInput{
                                                      .tray_key = "anonymous:1",
                                                      .tray_label = "ws",
                                                      .workspace_path = workspace_str,
                                                  })
                          .location);
    disc_id =
        require_value(discussions
                          .create_and_start("Malformed priority metadata", loc,
                                            {AgentProvider::ANTIGRAVITY, AgentProvider::CODEX},
                                            DiscussionTimestamp(1100))
                          .id);
    pump_until_settled(discussions, disc_id);

    // Persist a version-2 store containing malformed control-character agent/disc priority entries
    // (newline, embedded NUL, DEL) alongside valid disc & agent entries.
    std::string nul_agent("agent:bad");
    nul_agent.push_back('\0');
    nul_agent.append("id");
    std::string nul_disc("disc:bad");
    nul_disc.push_back('\0');
    nul_disc.append("id");
    DiscussionStore const raw_store(discussions_store);
    std::vector<Discussion> const persisted = raw_store.load();
    raw_store.save(persisted, {
                                  "agent:bad\nid",
                                  nul_agent,
                                  "agent:bad\x7fid",
                                  "disc:bad\nid",
                                  nul_disc,
                                  "disc:bad\x7fid",
                                  "disc:" + disc_id.value(),
                                  "agent:" + agent_id.value(),
                              });
  }

  AgentSessionRuntime reloaded_agents = AgentSessionRuntime::load_or_recover(
      agents_store, AgentProviderCommands{}, AgentSessionTimestamp(3000));
  DiscussionManager reloaded_discussions =
      DiscussionManager::load_or_recover(discussions_store, disc_cfg, DiscussionTimestamp(3000));
  UnifiedQueueCoordinator reloaded_queue;
  EXPECT_NO_THROW(reloaded_queue.restore_persisted_priority_order(
      reloaded_discussions.persisted_priority_order(), reloaded_agents, reloaded_discussions));

  // Direct defensive check: even if a caller passes control-character keys directly to
  // restore_persisted_priority_order(), it must skip them cleanly without throwing.
  std::string direct_nul("agent:direct");
  direct_nul.push_back('\0');
  direct_nul.append("id");
  EXPECT_NO_THROW(reloaded_queue.restore_persisted_priority_order(
      {"agent:bad\nid", direct_nul, "agent:bad\x7fid", "disc:bad\nid", "disc:" + disc_id.value(),
       "agent:" + agent_id.value()},
      reloaded_agents, reloaded_discussions));

  QueueItemKey const key_disc{.kind = QueueItemKind::DISCUSSION, .id = disc_id.value()};
  QueueItemKey const key_agent{.kind = QueueItemKind::AGENT_SESSION, .id = agent_id.value()};
  EXPECT_EQ(reloaded_queue.priority_rank(key_disc), 1U);
  EXPECT_EQ(reloaded_queue.priority_rank(key_agent), 2U);
}

TEST(DiscussionQueueProjectionTest,
     AuthoritativeAgentRegistryPriorityWinsOverStaleUnifiedSnapshotOnRestart) {
  std::filesystem::path const dir = unique_temp_dir("stale_unified_priority");
  std::filesystem::path const workspace = dir / "workspace";
  std::filesystem::create_directories(workspace);
  std::filesystem::path const agents_store = dir / "agent_sessions.pb";
  std::filesystem::path const discussions_store = dir / "discussions.pb";

  std::filesystem::path const fake_agy = write_executable_script(
      dir / "fake_agy.sh",
      "#!/bin/sh\n"
      "printf '%s\\n' '{\"event\":\"result\",\"result\":{\"conversation_id\":\"agy-stale-1\","
      "\"status\":\"SUCCESS\",\"response\":\"Proposal.\\n```json\\n"
      "{\\\"verdict\\\":\\\"PROPOSAL\\\",\\\"brief\\\":\\\"Reconcile agent precedence.\\\","
      "\\\"points\\\":[{\\\"point_id\\\":\\\"p1\\\",\\\"revision\\\":1,"
      "\\\"title\\\":\\\"Precedence\\\",\\\"recommendation\\\":\\\"Honor saved agent order\\\"}],"
      "\\\"point_stances\\\":[{\\\"point_id\\\":\\\"p1\\\",\\\"revision\\\":1,"
      "\\\"stance\\\":\\\"support\\\",\\\"rationale\\\":\\\"Consistent\\\"}]}\\n```\"}}'\n");
  std::filesystem::path const fake_codex = write_executable_script(
      dir / "fake_codex.sh",
      "#!/bin/sh\n"
      "out=''\n"
      "while [ $# -gt 0 ]; do\n"
      "  if [ \"$1\" = '-o' ] && [ $# -ge 2 ]; then out=\"$2\"; shift 2; continue; fi\n"
      "  shift\n"
      "done\n"
      "cat <<'EOF' > \"$out\"\n"
      "Agreed.\n"
      "```json\n"
      "{\"verdict\":\"AGREED\",\"point_stances\":[{\"point_id\":\"p1\",\"revision\":1,"
      "\"stance\":\"support\",\"rationale\":\"Consistent\"}]}\n"
      "```\n"
      "EOF\n"
      "printf '%s\\n' '{\"type\":\"turn.completed\"}'\n");

  DiscussionProviderCommandConfig disc_cfg;
  disc_cfg.commands.antigravity = {fake_agy.string()};
  disc_cfg.commands.codex = {fake_codex.string()};
  disc_cfg.scratch_directory = dir / "scratch";

  PaneId const pane_one = require_value(PaneId::from_value(1U));
  PaneId const pane_two = require_value(PaneId::from_value(2U));
  AgentSessionId agent_a("agent-1");
  AgentSessionId agent_b("agent-2");
  DiscussionId disc_id("disc-1");
  {
    AgentSessionRuntime agents = AgentSessionRuntime::load_or_recover(
        agents_store, AgentProviderCommands{}, AgentSessionTimestamp(1000));
    agent_a = agents.register_cli_launch(AgentProvider::ANTIGRAVITY,
                                         AgentSessionLocation{
                                             .tray_key = "anonymous:1",
                                             .tray_label = "ws",
                                             .workspace_path = workspace,
                                             .pane_id = pane_one,
                                         },
                                         AgentSessionTimestamp(1000));
    agent_b = agents.register_cli_launch(AgentProvider::CODEX,
                                         AgentSessionLocation{
                                             .tray_key = "anonymous:1",
                                             .tray_label = "ws",
                                             .workspace_path = workspace,
                                             .pane_id = pane_two,
                                         },
                                         AgentSessionTimestamp(1010));
    std::string const identify_a =
        R"({"launchId":")" + agent_a.value() +
        R"(","provider":"antigravity","payload":"{\"conversationId\":\"agy-stale-a\",\"hookEventName\":\"Stop\",\"terminationReason\":\"NO_TOOL_CALL\",\"fullyIdle\":true}"})";
    EXPECT_TRUE(
        agents
            .handle_provider_event(
                identify_a, AgentProviderEventRouteContext{
                                .received_at = AgentSessionTimestamp(1020),
                                .is_pane_visible = [](std::string_view, PaneId) { return true; },
                                .resolve_pane_location =
                                    [&](std::string_view, PaneId) {
                                      return AgentSessionLocation{
                                          .tray_key = "anonymous:1",
                                          .tray_label = "ws",
                                          .workspace_path = workspace,
                                          .pane_id = pane_one,
                                      };
                                    },
                                .allocate_session_id = {},
                            })
            .state_changed);
    std::string const identify_b =
        R"({"launchId":")" + agent_b.value() +
        R"(","provider":"codex","payload":"{\"session_id\":\"codex-b\",\"hook_event_name\":\"Stop\"}"})";
    EXPECT_TRUE(
        agents
            .handle_provider_event(
                identify_b, AgentProviderEventRouteContext{
                                .received_at = AgentSessionTimestamp(1030),
                                .is_pane_visible = [](std::string_view, PaneId) { return true; },
                                .resolve_pane_location =
                                    [&](std::string_view, PaneId) {
                                      return AgentSessionLocation{
                                          .tray_key = "anonymous:1",
                                          .tray_label = "ws",
                                          .workspace_path = workspace,
                                          .pane_id = pane_two,
                                      };
                                    },
                                .allocate_session_id = {},
                            })
            .state_changed);

    DiscussionManager discussions =
        DiscussionManager::load_or_recover(discussions_store, disc_cfg, DiscussionTimestamp(1000));
    std::string const workspace_str = workspace.string();
    DiscussionLocation const loc =
        require_value(resolve_discussion_location(DiscussionLocationInput{
                                                      .tray_key = "anonymous:1",
                                                      .tray_label = "ws",
                                                      .workspace_path = workspace_str,
                                                  })
                          .location);
    disc_id =
        require_value(discussions
                          .create_and_start("Stale snapshot precedence", loc,
                                            {AgentProvider::ANTIGRAVITY, AgentProvider::CODEX},
                                            DiscussionTimestamp(1100))
                          .id);
    pump_until_settled(discussions, disc_id);

    UnifiedQueueCoordinator queue;
    QueueItemKey const key_disc{.kind = QueueItemKind::DISCUSSION, .id = disc_id.value()};
    QueueItemKey const key_a{.kind = QueueItemKind::AGENT_SESSION, .id = agent_a.value()};
    QueueItemKey const key_b{.kind = QueueItemKind::AGENT_SESSION, .id = agent_b.value()};
    // Persist initial order: [disc, A, B] to both stores.
    EXPECT_TRUE(queue.toggle_priority(key_disc, agents, discussions));
    EXPECT_TRUE(queue.toggle_priority(key_a, agents, discussions));
    EXPECT_TRUE(queue.toggle_priority(key_b, agents, discussions));
    EXPECT_EQ(queue.priority_rank(key_disc), 1U);
    EXPECT_EQ(queue.priority_rank(key_a), 2U);
    EXPECT_EQ(queue.priority_rank(key_b), 3U);

    // Now simulate moving B above A where agent_sessions.pb succeeds ([B, A]) while
    // discussions.pb save fails (disk retains stale [disc, A, B]).
    EXPECT_TRUE(agents.move_priority(agent_b, AgentPriorityDirection::UP));
    EXPECT_EQ(agents.priority_rank(agent_b), 1U);
    EXPECT_EQ(agents.priority_rank(agent_a), 2U);
  }

  // On restart, authoritative agent order (B before A) MUST win over stale unified [disc, A, B]
  // while keeping discussion interleaved at P1!
  AgentSessionRuntime reloaded_agents = AgentSessionRuntime::load_or_recover(
      agents_store, AgentProviderCommands{}, AgentSessionTimestamp(4000));
  DiscussionManager reloaded_discussions =
      DiscussionManager::load_or_recover(discussions_store, disc_cfg, DiscussionTimestamp(4000));
  UnifiedQueueCoordinator reloaded_queue;
  reloaded_queue.restore_persisted_priority_order(reloaded_discussions.persisted_priority_order(),
                                                  reloaded_agents, reloaded_discussions);

  QueueItemKey const key_disc{.kind = QueueItemKind::DISCUSSION, .id = disc_id.value()};
  QueueItemKey const key_a{.kind = QueueItemKind::AGENT_SESSION, .id = agent_a.value()};
  QueueItemKey const key_b{.kind = QueueItemKind::AGENT_SESSION, .id = agent_b.value()};
  EXPECT_EQ(reloaded_queue.priority_rank(key_disc), 1U);
  EXPECT_EQ(reloaded_queue.priority_rank(key_b), 2U);
  EXPECT_EQ(reloaded_queue.priority_rank(key_a), 3U);

  // R13-L1: When BOTH membership and relative ordering diverge simultaneously (persisted unified
  // snapshot only has [disc, A] while authoritative registry has [B, A]), the VERY FIRST
  // restoration pass MUST reconcile [disc, B, A] immediately with zero transient rank drift!
  UnifiedQueueCoordinator membership_diverged_queue;
  membership_diverged_queue.restore_persisted_priority_order(
      {"disc:" + disc_id.value(), "agent:" + agent_a.value()}, reloaded_agents,
      reloaded_discussions);
  EXPECT_EQ(membership_diverged_queue.priority_rank(key_disc), 1U);
  EXPECT_EQ(membership_diverged_queue.priority_rank(key_b), 2U);
  EXPECT_EQ(membership_diverged_queue.priority_rank(key_a), 3U);
  EXPECT_EQ(membership_diverged_queue.export_priority_order(),
            (std::vector<std::string>{"disc:" + disc_id.value(), "agent:" + agent_b.value(),
                                      "agent:" + agent_a.value()}));
}

}  // namespace
}  // namespace moe::parent
