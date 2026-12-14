#include "src/parent/status/parent_status_serializer.h"

#include <array>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "gtest/gtest.h"
#include "src/parent/status/parent_status.h"
#include "src/parent/tray/tray_number.h"

namespace {

moe::parent::PaneId pane_id(std::uint64_t const value) {
  std::optional<moe::parent::PaneId> const result = moe::parent::PaneId::from_value(value);
  if (!result.has_value()) {
    throw std::logic_error("test pane id must be nonzero");
  }
  return *result;
}

TEST(ParentStatusTest, SerializesAnonymousTrayStatus) {
  moe::parent::ParentStatus const status{
      .command_mode = true,
      .active_tray = moe::parent::TrayId::anonymous(moe::parent::TrayNumber::one()),
      .overlay = moe::parent::ParentOverlayKind::WORKTREE_MANAGEMENT,
      .worktree_overlay_start_row = 12,
      .worktree_overlay_controls =
          moe::parent::WorktreeOverlayControls{
              .can_clear = true,
              .can_remove = false,
              .confirming = true,
              .editing = false,
              .running = false,
          },
      .pane_mode = moe::parent::ParentPaneMode::MOVE_DROP,
      .pane_selected_nodes = 2,
      .trays = {},
      .panes = {},
      .repositories = {},
      .repository_nicknames = {},
  };

  EXPECT_EQ(
      moe::parent::serialize_parent_status(status),
      R"({"type":"parent.status","commandMode":true,"trayKey":"anonymous:1","trayLabel":"tray 1","overlay":"worktreeManagement","worktreeOverlayStartRow":12,"worktreeControls":{"canClear":true,"canRemove":false,"confirming":true,"editing":false,"running":false},"paneMode":"moveDrop","paneSelectedNodes":2})");
}

TEST(ParentStatusTest, EscapesWorktreeStatusStrings) {
  moe::parent::ParentStatus const status{
      .command_mode = false,
      .active_tray = moe::parent::TrayId::worktree(std::filesystem::path("/tmp/quoted\"worktree")),
      .overlay = moe::parent::ParentOverlayKind::WORKTREE_MANAGEMENT,
      .worktree_overlay_start_row = 16,
      .pane_mode = moe::parent::ParentPaneMode::SELECTION,
      .pane_selected_nodes = 1,
      .trays = {},
      .panes = {},
      .repositories = {},
      .repository_nicknames = {},
  };

  EXPECT_EQ(
      moe::parent::serialize_parent_status(status),
      R"({"type":"parent.status","commandMode":false,"trayKey":"worktree:/tmp/quoted\"worktree","trayLabel":"worktree /tmp/quoted\"worktree","overlay":"worktreeManagement","worktreeOverlayStartRow":16,"paneMode":"selection","paneSelectedNodes":1})");
}

TEST(ParentStatusTest, SerializesEveryPaneModeName) {
  struct TestCase {
    moe::parent::ParentPaneMode mode;
    std::string_view name;
  };
  constexpr std::array<TestCase, 6> CASES{{
      {.mode = moe::parent::ParentPaneMode::NONE, .name = "none"},
      {.mode = moe::parent::ParentPaneMode::SELECTION, .name = "selection"},
      {.mode = moe::parent::ParentPaneMode::MOVE_TARGET, .name = "moveTarget"},
      {.mode = moe::parent::ParentPaneMode::MOVE_DROP, .name = "moveDrop"},
      {.mode = moe::parent::ParentPaneMode::SWAP_TARGET, .name = "swapTarget"},
      {.mode = moe::parent::ParentPaneMode::CLOSE_CONFIRM, .name = "closeConfirm"},
  }};

  for (TestCase const& test_case : CASES) {
    moe::parent::ParentStatus const status{
        .command_mode = true,
        .active_tray = moe::parent::TrayId::anonymous(moe::parent::TrayNumber::one()),
        .overlay = moe::parent::ParentOverlayKind::NONE,
        .pane_mode = test_case.mode,
        .pane_selected_nodes = 3,
        .trays = {},
        .panes = {},
        .repositories = {},
        .repository_nicknames = {},
    };
    std::string const serialized = moe::parent::serialize_parent_status(status);
    EXPECT_NE(serialized.find("\"paneMode\":\"" + std::string(test_case.name) + "\""),
              std::string::npos);
  }
}

TEST(ParentStatusTest, SerializesBrowserPaneViewAsAnNAryTree) {
  moe::parent::PaneId const pane_one = pane_id(1);
  moe::parent::PaneId const pane_two = pane_id(2);
  moe::parent::PaneLayout layout = moe::parent::PaneLayout::single(pane_one);
  static_cast<void>(layout.split_leaf(layout.root_id(), moe::parent::PaneSplitAxis::LEFT_TO_RIGHT,
                                      pane_two, moe::parent::PaneInsertion::AFTER));
  std::optional<moe::parent::PaneSelection> const no_selection;
  std::optional<moe::parent::PaneMoveSession> const no_move;
  moe::parent::ParentStatus const status{
      .command_mode = false,
      .active_tray = moe::parent::TrayId::anonymous(moe::parent::TrayNumber::one()),
      .overlay = moe::parent::ParentOverlayKind::NONE,
      .pane_mode = moe::parent::ParentPaneMode::NONE,
      .pane_selected_nodes = 0,
      .trays = {},
      .panes = {},
      .repositories = {},
      .repository_nicknames = {},
  };

  std::string const serialized =
      moe::parent::serialize_parent_status(status, {.layout = layout,
                                                    .focused_pane = pane_two,
                                                    .maximized = false,
                                                    .selection = no_selection,
                                                    .move = no_move});

  EXPECT_NE(serialized.find(R"("paneView":{"focusedPane":"2","maximized":false)"),
            std::string::npos);
  EXPECT_NE(serialized.find(R"("axis":"leftToRight","percentages":[50,50])"), std::string::npos);
  EXPECT_NE(serialized.find(R"("pane":"1")"), std::string::npos);
  EXPECT_NE(serialized.find(R"("pane":"2")"), std::string::npos);
  EXPECT_NE(serialized.find(R"("selection":null,"move":null)"), std::string::npos);
}

TEST(ParentStatusTest, SerializesLivePanePreviewGeometryAndLayout) {
  moe::parent::PaneId const pane_one = pane_id(1);
  moe::parent::PaneLayout layout = moe::parent::PaneLayout::single(pane_one);
  std::optional<moe::parent::PaneSelection> const no_selection;
  std::optional<moe::parent::PaneMoveSession> const no_move;
  moe::parent::ParentStatus const status{
      .command_mode = false,
      .active_tray = moe::parent::TrayId::anonymous(moe::parent::TrayNumber::one()),
      .overlay = moe::parent::ParentOverlayKind::WORKTREE_MANAGEMENT,
      .pane_mode = moe::parent::ParentPaneMode::NONE,
      .pane_selected_nodes = 0,
      .trays = {},
      .panes = {},
      .repositories = {},
      .repository_nicknames = {},
  };

  std::string const serialized =
      moe::parent::serialize_parent_status(status,
                                           {.layout = layout,
                                            .focused_pane = pane_one,
                                            .maximized = false,
                                            .selection = no_selection,
                                            .move = no_move},
                                           {.tray_key = "anonymous:2",
                                            .origin_row = 1,
                                            .origin_column = 0,
                                            .size = {.rows = 11, .cols = 100},
                                            .layout = layout,
                                            .focused_pane = pane_one,
                                            .maximized = false});

  EXPECT_NE(
      serialized.find(
          R"("panePreview":{"trayKey":"anonymous:2","origin":{"row":1,"column":0},"size":{"rows":11,"cols":100},"paneView":)"),
      std::string::npos);
  EXPECT_NE(serialized.find(R"("layout":{"id":"1","pane":"1"})"), std::string::npos);
}

TEST(ParentStatusTest, MapsMovePreviewSourceAndTargetNodesIntoRenderedLayout) {
  moe::parent::PaneId const pane_one = pane_id(1);
  moe::parent::PaneId const pane_two = pane_id(2);
  moe::parent::PaneId const pane_three = pane_id(3);
  moe::parent::PaneLayout layout = moe::parent::PaneLayout::single(pane_one);
  moe::parent::PaneNodeId const leaf_one = layout.root_id();
  moe::parent::PaneNodeId const leaf_two =
      layout.split_leaf(leaf_one, moe::parent::PaneSplitAxis::TOP_TO_BOTTOM, pane_two,
                        moe::parent::PaneInsertion::AFTER);
  static_cast<void>(layout.split_leaf(leaf_two, moe::parent::PaneSplitAxis::LEFT_TO_RIGHT,
                                      pane_three, moe::parent::PaneInsertion::AFTER));

  std::optional<moe::parent::PaneNodeId> const leaf_two_now = layout.find_pane(pane_two);
  if (!leaf_two_now.has_value()) {
    FAIL() << "missing pane two";
    return;
  }
  std::optional<moe::parent::PaneNodeId> const bottom_split = layout.node(*leaf_two_now).parent();
  if (!bottom_split.has_value()) {
    FAIL() << "missing bottom split";
    return;
  }

  moe::parent::PaneSelection const source =
      moe::parent::PaneSelection::single(layout, *bottom_split);
  moe::parent::PaneGeometry const geometry = moe::parent::calculate_pane_geometry(
      layout, {.origin = {.row = 0, .column = 0}, .size = {.rows = 24, .cols = 80}});
  std::optional<moe::parent::PaneMoveSession> move = moe::parent::PaneMoveSession::begin(source);
  ASSERT_TRUE(move->step_target(layout, geometry, moe::parent::PaneFocusDirection::UP));
  ASSERT_TRUE(move->lock_target());
  ASSERT_TRUE(move->set_drop_direction(moe::parent::PaneDropDirection::LEFT));

  std::optional<moe::parent::PaneSelection> const no_selection;
  moe::parent::ParentStatus const status{
      .command_mode = true,
      .active_tray = moe::parent::TrayId::anonymous(moe::parent::TrayNumber::one()),
      .overlay = moe::parent::ParentOverlayKind::NONE,
      .pane_mode = moe::parent::ParentPaneMode::MOVE_DROP,
      .pane_selected_nodes = 1,
      .trays = {},
      .panes = {},
      .repositories = {},
      .repository_nicknames = {},
  };

  std::string const serialized =
      moe::parent::serialize_parent_status(status, {.layout = layout,
                                                    .focused_pane = pane_two,
                                                    .maximized = false,
                                                    .selection = no_selection,
                                                    .move = move});

  std::optional<moe::parent::PaneLayout> const preview = move->preview(layout);
  if (!preview.has_value()) {
    FAIL() << "expected move preview layout";
    return;
  }
  std::optional<moe::parent::PaneNodeId> const preview_two = preview->find_pane(pane_two);
  std::optional<moe::parent::PaneNodeId> const preview_three = preview->find_pane(pane_three);
  std::optional<moe::parent::PaneNodeId> const preview_one = preview->find_pane(pane_one);
  if (!preview_two.has_value() || !preview_three.has_value() || !preview_one.has_value()) {
    FAIL() << "missing expected panes in preview";
    return;
  }
  EXPECT_EQ(serialized.find("\"sourceNodes\":[\"" + std::to_string(bottom_split->value()) + "\"]"),
            std::string::npos)
      << serialized;
  EXPECT_NE(serialized.find("\"sourceNodes\":[\"" + std::to_string(preview_two->value()) + "\",\"" +
                            std::to_string(preview_three->value()) + "\"]"),
            std::string::npos)
      << serialized;
  EXPECT_NE(serialized.find("\"targetNode\":\"" + std::to_string(preview_one->value()) + "\""),
            std::string::npos)
      << serialized;
}

TEST(ParentStatusTest, SerializesAgentQueueSidePaneAndSessions) {
  moe::parent::ParentStatus const status{
      .command_mode = false,
      .active_tray = moe::parent::TrayId::anonymous(moe::parent::TrayNumber::one()),
      .overlay = moe::parent::ParentOverlayKind::AGENT_PICKER,
      .pane_mode = moe::parent::ParentPaneMode::NONE,
      .pane_selected_nodes = 0,
      .agent_queue =
          moe::parent::AgentQueueStatus{
              .side_pane_open = true,
              .counts = {.agents = 2U, .working = 1U, .action = 1U, .unread = 0U},
              .archived_count = 3U,
              .notice = std::nullopt,
              .pending_archive_session_id = std::nullopt,
              .picker_view = "recent",
              .sessions =
                  {
                      moe::parent::AgentQueueStatusItem{
                          .id = "agent-1",
                          .provider = moe::parent::AgentProvider::ANTIGRAVITY,
                          .state = moe::parent::AgentSessionState::NEEDS_ACTION,
                          .needs_action_reason = moe::parent::AgentNeedsActionReason::PERMISSION,
                          .priority_rank = 1U,
                          .tray_key = "anonymous:1",
                          .tray_label = "tray 1",
                          .pane_id = pane_id(2),
                          .age_label = "4m",
                          .resumable = true,
                          .prompt_snippet = "Refactor \"auth\" flow",
                      },
                      moe::parent::AgentQueueStatusItem{
                          .id = "agent-2",
                          .provider = moe::parent::AgentProvider::CLAUDE_CODE,
                          .state = moe::parent::AgentSessionState::CLOSED,
                          .needs_action_reason = std::nullopt,
                          .priority_rank = std::nullopt,
                          .tray_key = "anonymous:1",
                          .tray_label = "tray 1",
                          .pane_id = pane_id(3),
                          .age_label = "8m",
                          .resumable = true,
                          .prompt_snippet = std::nullopt,
                      },
                  },
          },
      .trays = {},
      .panes = {},
      .repositories = {},
      .repository_nicknames = {},
  };

  std::string const serialized = moe::parent::serialize_parent_status(status);
  EXPECT_NE(serialized.find(R"("overlay":"agentPicker")"), std::string::npos);
  EXPECT_NE(serialized.find(R"("sidePaneOpen":true)"), std::string::npos);
  EXPECT_NE(serialized.find(R"("counts":{"agents":2,"working":1,"action":1,"unread":0})"),
            std::string::npos);
  EXPECT_NE(serialized.find(R"("archivedCount":3)"), std::string::npos);
  EXPECT_NE(serialized.find(R"("provider":"antigravity","providerLabel":"Agy")"),
            std::string::npos);
  EXPECT_NE(serialized.find(R"("priorityRank":1)"), std::string::npos);
  EXPECT_NE(serialized.find(R"("prompt":"Refactor \"auth\" flow")"), std::string::npos);
  EXPECT_NE(serialized.find(R"("state":"closed","stateLabel":"Closed")"), std::string::npos);
}

TEST(ParentStatusTest, SerializesCompactDiscussionQueueRows) {
  moe::parent::DiscussionQueueStatusSummary summary;
  summary.topic = "External storage layout";
  summary.resolution_status = "verified";
  summary.resolution_label = "Verified";
  summary.turn_count = 2U;
  summary.burst_number = 1U;
  summary.summary_revision = 4U;
  summary.workspace_path = "/tmp/notes";
  summary.is_git_repository = false;
  summary.participants = {"antigravity", "codex"};
  summary.participant_labels = {"Agy", "Codex"};
  summary.bound_implementer_session_id = "agent-3";
  summary.bound_implementer_provider = "codex";

  moe::parent::AgentQueueStatusItem disc;
  disc.id = "disc-1";
  disc.state = moe::parent::AgentSessionState::UNREAD_FINISHED;
  disc.priority_rank = 1U;
  disc.tray_key = "anonymous:1";
  disc.tray_label = "notes";
  disc.age_label = "2m";
  disc.discussion = std::move(summary);

  moe::parent::ParentStatus const status{
      .command_mode = false,
      .active_tray = moe::parent::TrayId::anonymous(moe::parent::TrayNumber::one()),
      .overlay = moe::parent::ParentOverlayKind::NONE,
      .pane_mode = moe::parent::ParentPaneMode::NONE,
      .pane_selected_nodes = 0,
      .agent_queue =
          moe::parent::AgentQueueStatus{
              .side_pane_open = true,
              .counts = {.agents = 1U, .working = 0U, .action = 0U, .unread = 1U},
              .archived_count = 0U,
              .sessions = {std::move(disc)},
              .open_discussion_id = "disc-1",
              .active_workspace_path = "/tmp/notes",
              .active_workspace_is_git = false,
          },
      .trays = {},
      .panes = {},
      .repositories = {},
      .repository_nicknames = {},
  };

  std::string const serialized = moe::parent::serialize_parent_status(status);
  EXPECT_NE(serialized.find(R"("openDiscussionId":"disc-1")"), std::string::npos);
  EXPECT_NE(serialized.find(R"("activeWorkspacePath":"/tmp/notes")"), std::string::npos);
  EXPECT_NE(serialized.find(R"("activeWorkspaceIsGit":false)"), std::string::npos);
  EXPECT_NE(serialized.find(R"("kind":"discussion")"), std::string::npos);
  EXPECT_NE(serialized.find(R"("resolutionStatus":"verified","resolutionLabel":"Verified")"),
            std::string::npos);
  EXPECT_NE(serialized.find(R"("isGitRepository":false)"), std::string::npos);
  EXPECT_NE(serialized.find(R"("boundImplementerSessionId":"agent-3")"), std::string::npos);
  EXPECT_EQ(serialized.find(R"("paneId")"), std::string::npos);
}

TEST(ParentStatusTest, SerializesPaneViewTrayKeyOverrideWhenPreviewingAnotherTray) {
  moe::parent::ParentStatus const status{
      .command_mode = false,
      .active_tray = moe::parent::TrayId::anonymous(moe::parent::TrayNumber::one()),
      .overlay = moe::parent::ParentOverlayKind::WORKTREE_MANAGEMENT,
      .worktree_overlay_start_row = 12,
      .pane_mode = moe::parent::ParentPaneMode::NONE,
      .pane_selected_nodes = 0,
      .trays = {},
      .panes = {},
      .repositories = {},
      .repository_nicknames = {},
  };
  moe::parent::PaneLayout const layout = moe::parent::PaneLayout::single(pane_id(5));
  std::optional<moe::parent::PaneSelection> const no_selection;
  std::optional<moe::parent::PaneMoveSession> const no_move;
  moe::parent::ParentPaneView const pane_view{
      .layout = layout,
      .focused_pane = pane_id(5),
      .maximized = false,
      .selection = no_selection,
      .move = no_move,
      .tray_key = std::string("anonymous:2"),
  };

  std::string const serialized = moe::parent::serialize_parent_status(status, pane_view);
  EXPECT_NE(serialized.find(R"("worktreeOverlayStartRow":12)"), std::string::npos);
  EXPECT_NE(serialized.find(R"("paneView":{"focusedPane":"5","trayKey":"anonymous:2")"),
            std::string::npos);
}

TEST(ParentStatusTest, SerializesAvailableTraysList) {
  moe::parent::ParentStatus const status{
      .command_mode = false,
      .active_tray = moe::parent::TrayId::anonymous(moe::parent::TrayNumber::one()),
      .overlay = moe::parent::ParentOverlayKind::NONE,
      .pane_mode = moe::parent::ParentPaneMode::NONE,
      .pane_selected_nodes = 0,
      .trays =
          {
              moe::parent::TrayChoiceStatus{
                  .key = "anonymous:1",
                  .label = "tray 1",
                  .kind = "anonymous",
                  .active = true,
                  .live = true,
              },
              moe::parent::TrayChoiceStatus{
                  .key = "worktree:/tmp/repo/main",
                  .label = "worktree /tmp/repo/main",
                  .kind = "worktree",
                  .active = false,
                  .live = false,
              },
          },
      .panes = {},
      .repositories = {},
      .repository_nicknames = {},
  };

  std::string const serialized = moe::parent::serialize_parent_status(status);
  EXPECT_NE(
      serialized.find(
          R"("trays":[{"key":"anonymous:1","label":"tray 1","kind":"anonymous","active":true,"live":true},{"key":"worktree:/tmp/repo/main","label":"worktree /tmp/repo/main","kind":"worktree","active":false,"live":false}])"),
      std::string::npos)
      << serialized;
}

TEST(ParentStatusTest, SerializesLivePanesList) {
  moe::parent::ParentStatus const status{
      .command_mode = false,
      .active_tray = moe::parent::TrayId::anonymous(moe::parent::TrayNumber::one()),
      .overlay = moe::parent::ParentOverlayKind::NONE,
      .pane_mode = moe::parent::ParentPaneMode::NONE,
      .pane_selected_nodes = 0,
      .trays = {},
      .panes =
          {
              moe::parent::LivePaneStatus{
                  .tray_key = "anonymous:1",
                  .tray_label = "tray 1",
                  .pane_id = pane_id(1),
                  .active_tray = true,
                  .focused = true,
                  .busy = true,
                  .agent_session_id = "agent-1",
              },
              moe::parent::LivePaneStatus{
                  .tray_key = "anonymous:2",
                  .tray_label = "tray 2",
                  .pane_id = pane_id(3),
                  .active_tray = false,
                  .focused = false,
                  .busy = false,
                  .agent_session_id = std::nullopt,
              },
          },
      .repositories = {},
      .repository_nicknames = {},
  };

  std::string const serialized = moe::parent::serialize_parent_status(status);
  EXPECT_NE(
      serialized.find(
          R"("panes":[{"trayKey":"anonymous:1","trayLabel":"tray 1","paneId":"1","activeTray":true,"focused":true,"busy":true,"agentSessionId":"agent-1"},{"trayKey":"anonymous:2","trayLabel":"tray 2","paneId":"3","activeTray":false,"focused":false,"busy":false}])"),
      std::string::npos)
      << serialized;
}

TEST(ParentStatusTest, SerializesHostResourcesWhenPresent) {
  moe::parent::ParentStatus const both{
      .command_mode = false,
      .active_tray = moe::parent::TrayId::anonymous(moe::parent::TrayNumber::one()),
      .overlay = moe::parent::ParentOverlayKind::NONE,
      .pane_mode = moe::parent::ParentPaneMode::NONE,
      .pane_selected_nodes = 0,
      .trays = {},
      .panes = {},
      .repositories = {},
      .repository_nicknames = {},
      .host_resources =
          moe::parent::HostResourcesStatus{
              .cpu_percent = moe::parent::UsagePercent::from_int(37),
              .memory_percent = moe::parent::UsagePercent::from_int(68),
          },
  };
  EXPECT_NE(moe::parent::serialize_parent_status(both).find(
                R"("hostResources":{"cpuPercent":37,"memoryPercent":68})"),
            std::string::npos);

  moe::parent::ParentStatus const memory_only{
      .command_mode = false,
      .active_tray = moe::parent::TrayId::anonymous(moe::parent::TrayNumber::one()),
      .overlay = moe::parent::ParentOverlayKind::NONE,
      .pane_mode = moe::parent::ParentPaneMode::NONE,
      .pane_selected_nodes = 0,
      .trays = {},
      .panes = {},
      .repositories = {},
      .repository_nicknames = {},
      .host_resources =
          moe::parent::HostResourcesStatus{
              .cpu_percent = std::nullopt,
              .memory_percent = moe::parent::UsagePercent::from_int(52),
          },
  };
  EXPECT_NE(moe::parent::serialize_parent_status(memory_only)
                .find(R"("hostResources":{"memoryPercent":52})"),
            std::string::npos);
}

TEST(ParentStatusTest, SerializesRepositoriesTrayFlagsAndTrayOperation) {
  moe::parent::ParentStatus const status{
      .command_mode = false,
      .active_tray = moe::parent::TrayId::anonymous(moe::parent::TrayNumber::one()),
      .overlay = moe::parent::ParentOverlayKind::NONE,
      .pane_mode = moe::parent::ParentPaneMode::NONE,
      .pane_selected_nodes = 0,
      .trays =
          {
              moe::parent::TrayChoiceStatus{
                  .key = "worktree:/tmp/repo/main",
                  .label = "worktree /tmp/repo/main",
                  .kind = "worktree",
                  .active = false,
                  .live = true,
                  .available = true,
                  .protected_tray = true,
              },
              moe::parent::TrayChoiceStatus{
                  .key = "worktree:/tmp/repo/stale",
                  .label = "worktree /tmp/repo/stale",
                  .kind = "worktree",
                  .active = false,
                  .live = false,
                  .available = false,
                  .protected_tray = false,
              },
          },
      .panes = {},
      .repositories = {"/tmp/repo", "/tmp/other"},
      .repository_nicknames = {},
      .tray_operation =
          moe::parent::TrayOperationStatus{
              .state = "running",
              .branch = "feat/mobile",
              .repository_root = "/tmp/repo",
          },
  };

  std::string const serialized = moe::parent::serialize_parent_status(status);
  EXPECT_NE(
      serialized.find(
          R"({"key":"worktree:/tmp/repo/main","label":"worktree /tmp/repo/main","kind":"worktree","active":false,"live":true,"protected":true})"),
      std::string::npos)
      << serialized;
  EXPECT_NE(
      serialized.find(
          R"({"key":"worktree:/tmp/repo/stale","label":"worktree /tmp/repo/stale","kind":"worktree","active":false,"live":false,"available":false})"),
      std::string::npos)
      << serialized;
  EXPECT_NE(serialized.find(R"("repositories":["/tmp/repo","/tmp/other"])"), std::string::npos)
      << serialized;
  EXPECT_NE(
      serialized.find(
          R"("trayOperation":{"state":"running","branch":"feat/mobile","repositoryRoot":"/tmp/repo"})"),
      std::string::npos)
      << serialized;
}

TEST(ParentStatusTest, SerializesLedgerPickerOverlayAndStatus) {
  moe::parent::ParentStatus const status{
      .command_mode = false,
      .active_tray = moe::parent::TrayId::anonymous(moe::parent::TrayNumber::one()),
      .overlay = moe::parent::ParentOverlayKind::LEDGER_PICKER,
      .worktree_overlay_start_row = 10,
      .pane_mode = moe::parent::ParentPaneMode::NONE,
      .pane_selected_nodes = 0,
      .ledger =
          moe::parent::LedgerSidePaneStatus{
              .open = false,
              .open_count = 3U,
              .in_progress_count = 1U,
              .done_count = 2U,
              .archived_count = 4U,
              .revision = 9U,
              .picker_view = std::string("active"),
              .notice = std::string("Marked ldg-1 Done"),
          },
      .trays = {},
      .panes = {},
      .repositories = {},
      .repository_nicknames = {},
  };

  std::string const serialized = moe::parent::serialize_parent_status(status);
  EXPECT_NE(serialized.find(R"("overlay":"ledgerPicker")"), std::string::npos) << serialized;
  EXPECT_NE(
      serialized.find(
          R"("ledger":{"open":false,"counts":{"open":3,"inProgress":1,"done":2,"archived":4},"revision":9,"pickerView":"active","notice":"Marked ldg-1 Done"})"),
      std::string::npos)
      << serialized;
}

TEST(ParentStatusTest, SerializesCustomActiveTrayLabelAndRepositoryNicknames) {
  moe::parent::ParentStatus const status{
      .command_mode = false,
      .active_tray = moe::parent::TrayId::worktree(std::filesystem::path("/repos/editor/feat-x")),
      .active_tray_label = std::string("moe:feat/x"),
      .overlay = moe::parent::ParentOverlayKind::NONE,
      .pane_mode = moe::parent::ParentPaneMode::NONE,
      .pane_selected_nodes = 0,
      .trays = {},
      .panes = {},
      .repositories = {"/repos/editor", "/repos/other"},
      .repository_nicknames = {{"/repos/editor", "moe"}},
  };

  std::string const serialized = moe::parent::serialize_parent_status(status);
  EXPECT_NE(serialized.find(R"("trayKey":"worktree:/repos/editor/feat-x")"), std::string::npos)
      << serialized;
  EXPECT_NE(serialized.find(R"("trayLabel":"moe:feat/x")"), std::string::npos) << serialized;
  EXPECT_NE(serialized.find(R"("repositoryNicknames":{"/repos/editor":"moe"})"), std::string::npos)
      << serialized;
}

TEST(ParentStatusTest, BoundedParentStatusEnforcesWireBudgetAndPreservesProtectedRows) {
  moe::parent::AgentQueueStatus queue;
  queue.side_pane_open = true;
  queue.counts = {.agents = 80U, .working = 1U, .action = 0U, .unread = 79U};
  queue.open_discussion_id = "disc-79";
  queue.pending_archive_discussion_id = "disc-78";
  queue.pending_archive_discussion_generation = 42U;
  for (int idx = 0; idx < 80; ++idx) {
    moe::parent::DiscussionQueueStatusSummary summary;
    summary.topic = "Long topic " + std::to_string(idx) + " " + std::string(1500U, 'x');
    summary.resolution_status = "verified";
    summary.resolution_label = "Verified";
    summary.workspace_path = "/tmp/external/project/" + std::to_string(idx);
    summary.participants = {"antigravity", "codex"};
    summary.participant_labels = {"Agy", "Codex"};

    moe::parent::AgentQueueStatusItem item;
    item.id = "disc-" + std::to_string(idx);
    item.state = moe::parent::AgentSessionState::UNREAD_FINISHED;
    item.tray_key = "anonymous:1";
    item.tray_label = "tray 1";
    item.age_label = "1m";
    item.discussion = std::move(summary);
    queue.sessions.push_back(std::move(item));
  }

  moe::parent::ParentStatus status{
      .command_mode = false,
      .active_tray = moe::parent::TrayId::anonymous(moe::parent::TrayNumber::one()),
      .overlay = moe::parent::ParentOverlayKind::NONE,
      .pane_mode = moe::parent::ParentPaneMode::NONE,
      .pane_selected_nodes = 0,
      .agent_queue = std::move(queue),
      .trays = {},
      .panes = {},
      .repositories = {},
      .repository_nicknames = {},
  };
  moe::parent::PaneLayout const layout = moe::parent::PaneLayout::single(pane_id(1));
  std::optional<moe::parent::PaneSelection> const no_selection;
  std::optional<moe::parent::PaneMoveSession> const no_move;
  moe::parent::ParentPaneView const pane_view{
      .layout = layout,
      .focused_pane = pane_id(1),
      .maximized = false,
      .selection = no_selection,
      .move = no_move,
  };

  constexpr std::size_t BUDGET_BYTES = static_cast<std::size_t>(12U) * 1024U;
  std::string const bounded =
      moe::parent::serialize_parent_status_bounded(std::move(status), pane_view, BUDGET_BYTES);
  EXPECT_LE(bounded.size(), BUDGET_BYTES);
  ASSERT_FALSE(bounded.empty());
  EXPECT_EQ(bounded.front(), '{');
  EXPECT_EQ(bounded.back(), '}');
  EXPECT_NE(bounded.find(R"("agents":80)"), std::string::npos);
  EXPECT_NE(bounded.find(R"("openDiscussionId":"disc-79")"), std::string::npos);
  EXPECT_NE(bounded.find(R"("id":"disc-79")"), std::string::npos);
  EXPECT_NE(bounded.find(R"("id":"disc-78")"), std::string::npos);
  EXPECT_NE(bounded.find(R"("pendingArchiveDiscussionGeneration":42)"), std::string::npos);

  // Pass 4 hard size invariant: even a PROTECTED row with a massive non-topic identifier
  // (100 KiB trayKey + 100 KiB workspacePath + 100 KiB topic) MUST NOT exceed max_bytes.
  moe::parent::AgentQueueStatus huge_queue;
  huge_queue.side_pane_open = true;
  huge_queue.counts = {.agents = 1U, .working = 1U, .action = 0U, .unread = 0U};
  huge_queue.open_discussion_id = "disc-huge";
  huge_queue.pending_archive_discussion_id = "disc-huge";
  huge_queue.pending_archive_discussion_generation = 9U;
  huge_queue.pending_archive_discussion_topic = std::string(10000U, 'T');
  huge_queue.active_workspace_path = "/" + std::string(20000U, 'w');
  moe::parent::DiscussionQueueStatusSummary huge_summary;
  huge_summary.topic = std::string(20000U, 't');
  huge_summary.resolution_status = "inProgress";
  huge_summary.resolution_label = "In Progress";
  huge_summary.workspace_path = "/" + std::string(20000U, 'p');
  moe::parent::AgentQueueStatusItem huge_item;
  huge_item.id = "disc-huge";
  huge_item.state = moe::parent::AgentSessionState::WORKING;
  huge_item.tray_key = "custom:" + std::string(40000U, 'k');
  huge_item.tray_label = std::string(20000U, 'l');
  huge_item.age_label = "1s";
  huge_item.discussion = std::move(huge_summary);
  huge_queue.sessions.push_back(std::move(huge_item));

  moe::parent::ParentStatus huge_status{
      .command_mode = false,
      .active_tray = moe::parent::TrayId::anonymous(moe::parent::TrayNumber::one()),
      .overlay = moe::parent::ParentOverlayKind::NONE,
      .pane_mode = moe::parent::ParentPaneMode::NONE,
      .pane_selected_nodes = 0,
      .agent_queue = std::move(huge_queue),
      .trays = {},
      .panes = {},
      .repositories = {},
      .repository_nicknames = {},
  };
  constexpr std::size_t TIGHT_BUDGET = static_cast<std::size_t>(4U) * 1024U;
  std::string const tight_bounded =
      moe::parent::serialize_parent_status_bounded(std::move(huge_status), pane_view, TIGHT_BUDGET);
  EXPECT_LE(tight_bounded.size(), TIGHT_BUDGET);
  EXPECT_NE(tight_bounded.find(R"("openDiscussionId":"disc-huge")"), std::string::npos);
  EXPECT_NE(tight_bounded.find(R"("pendingArchiveDiscussionGeneration":9)"), std::string::npos);
  EXPECT_NE(tight_bounded.find(R"("sessionsTruncated":true)"), std::string::npos);

  // R3-M3: Surviving rows NEVER have their routing trayKey corrupted/truncated in place!
  std::string const long_valid_tray_key =
      "worktree:/tmp/org/workspace/deeply/nested/project/directory/"
      "worktree-branch-alpha-0123456789/"
      "subpath/repo-root-with-very-long-name-exceeding-128-bytes-for-routing-fidelity";
  ASSERT_GT(long_valid_tray_key.size(), 128U);
  moe::parent::AgentQueueStatus routing_queue;
  routing_queue.side_pane_open = true;
  routing_queue.counts = {.agents = 1U, .working = 1U, .action = 0U, .unread = 0U};
  routing_queue.pending_archive_session_id = "agent-1";
  routing_queue.pending_archive_session_generation = 7U;
  moe::parent::AgentQueueStatusItem routing_item;
  routing_item.id = "agent-1";
  routing_item.provider = moe::parent::AgentProvider::CODEX;
  routing_item.state = moe::parent::AgentSessionState::WORKING;
  routing_item.tray_key = long_valid_tray_key;
  routing_item.tray_label = std::string(4000U, 'L');
  routing_item.pane_id = pane_id(1);
  routing_item.age_label = "2s";
  routing_item.prompt_snippet = std::string(4000U, 'P');
  routing_queue.sessions.push_back(std::move(routing_item));
  moe::parent::ParentStatus routing_status{
      .command_mode = false,
      .active_tray = moe::parent::TrayId::anonymous(moe::parent::TrayNumber::one()),
      .overlay = moe::parent::ParentOverlayKind::NONE,
      .pane_mode = moe::parent::ParentPaneMode::NONE,
      .pane_selected_nodes = 0,
      .agent_queue = std::move(routing_queue),
      .trays = {},
      .panes = {},
      .repositories = {},
      .repository_nicknames = {},
  };
  std::string const routing_bounded = moe::parent::serialize_parent_status_bounded(
      std::move(routing_status), pane_view, TIGHT_BUDGET);
  EXPECT_LE(routing_bounded.size(), TIGHT_BUDGET);
  EXPECT_NE(routing_bounded.find(long_valid_tray_key), std::string::npos);
  EXPECT_NE(routing_bounded.find(R"("pendingArchiveSessionGeneration":7)"), std::string::npos);

  // R3-M3: Even oversized top-level identifiers (active_tray + open_discussion_id + pending IDs)
  // MUST obey the final unconditional size bound!
  moe::parent::AgentQueueStatus top_huge_queue;
  top_huge_queue.open_discussion_id = std::string(10000U, 'O');
  top_huge_queue.pending_archive_discussion_id = std::string(10000U, 'P');
  top_huge_queue.pending_archive_session_id = std::string(10000U, 'S');
  moe::parent::ParentStatus top_huge_status{
      .command_mode = false,
      .active_tray =
          moe::parent::TrayId::worktree(std::filesystem::path("/" + std::string(10000U, 'w'))),
      .overlay = moe::parent::ParentOverlayKind::NONE,
      .pane_mode = moe::parent::ParentPaneMode::NONE,
      .pane_selected_nodes = 0,
      .agent_queue = std::move(top_huge_queue),
      .trays = {},
      .panes = {},
      .repositories = {},
      .repository_nicknames = {},
  };
  constexpr std::size_t VERY_TIGHT = 1024U;
  std::string const top_bounded = moe::parent::serialize_parent_status_bounded(
      std::move(top_huge_status), pane_view, VERY_TIGHT);
  EXPECT_LE(top_bounded.size(), VERY_TIGHT);
  ASSERT_FALSE(top_bounded.empty());
  EXPECT_EQ(top_bounded.front(), '{');
  EXPECT_EQ(top_bounded.back(), '}');
  // R4-M2: Pass 5 MUST NEVER fabricate "anonymous:1" for an oversized active worktree tray!
  EXPECT_EQ(top_bounded.find("anonymous:1"), std::string::npos);
  EXPECT_NE(top_bounded.find(R"("trayKey":"")"), std::string::npos);
  EXPECT_NE(top_bounded.find(R"("statusTruncated":true)"), std::string::npos);

  // R4-H1 defense-in-depth: shedding under budget MUST retain pane-attached agent sessions over
  // unattached sessions before dropping them!
  moe::parent::AgentQueueStatus attached_queue;
  attached_queue.side_pane_open = true;
  attached_queue.counts = {.agents = 40U, .working = 40U, .action = 0U, .unread = 0U};
  for (std::uint64_t i = 0U; i < 40U; ++i) {
    moe::parent::AgentQueueStatusItem row;
    row.id = "agent-" + std::to_string(i + 1U);
    row.provider = moe::parent::AgentProvider::CODEX;
    row.state = moe::parent::AgentSessionState::WORKING;
    row.tray_key = "anonymous:1";
    row.tray_label = "tray 1";
    row.pane_id = pane_id(i + 1U);
    row.age_label = "1m";
    row.prompt_snippet = std::string(300U, 'P');
    attached_queue.sessions.push_back(std::move(row));
  }
  moe::parent::ParentStatus attached_status{
      .command_mode = false,
      .active_tray = moe::parent::TrayId::anonymous(moe::parent::TrayNumber::one()),
      .overlay = moe::parent::ParentOverlayKind::NONE,
      .pane_mode = moe::parent::ParentPaneMode::NONE,
      .pane_selected_nodes = 0,
      .agent_queue = std::move(attached_queue),
      .trays = {},
      .panes =
          {
              moe::parent::LivePaneStatus{
                  .tray_key = "anonymous:1",
                  .tray_label = "tray 1",
                  .pane_id = pane_id(40),
                  .active_tray = true,
                  .focused = true,
                  .busy = true,
                  .agent_session_id = std::string("agent-40"),
              },
          },
      .repositories = {},
      .repository_nicknames = {},
  };
  constexpr std::size_t ATTACHED_BUDGET = static_cast<std::size_t>(6U) * 1024U;
  std::string const attached_bounded = moe::parent::serialize_parent_status_bounded(
      std::move(attached_status), pane_view, ATTACHED_BUDGET);
  EXPECT_LE(attached_bounded.size(), ATTACHED_BUDGET);
  EXPECT_NE(attached_bounded.find(R"("id":"agent-40")"), std::string::npos);
  EXPECT_NE(attached_bounded.find(R"("sessionsTruncated":true)"), std::string::npos);
  // R8-M1: Authoritatively closed discussion emits explicit "openDiscussionId":"" even when
  // sessionsTruncated is true so clients distinguish real closure from omitted partial fields.
  EXPECT_NE(attached_bounded.find(R"("openDiscussionId":"")"), std::string::npos);

  // R7-M1: Serializer MUST NEVER emit a half-stripped agentQueue with openDiscussionId removed!
  moe::parent::AgentQueueStatus partial_queue;
  partial_queue.side_pane_open = true;
  partial_queue.counts = {.agents = 1U, .working = 0U, .action = 0U, .unread = 1U};
  partial_queue.open_discussion_id = std::string(1400U, 'D');
  moe::parent::ParentStatus partial_status{
      .command_mode = false,
      .active_tray = moe::parent::TrayId::anonymous(moe::parent::TrayNumber::one()),
      .overlay = moe::parent::ParentOverlayKind::NONE,
      .pane_mode = moe::parent::ParentPaneMode::NONE,
      .pane_selected_nodes = 0,
      .agent_queue = std::move(partial_queue),
      .trays = {},
      .panes = {},
      .repositories = {},
      .repository_nicknames = {},
  };
  constexpr std::size_t PARTIAL_BUDGET = 1024U;
  std::string const partial_bounded = moe::parent::serialize_parent_status_bounded(
      std::move(partial_status), pane_view, PARTIAL_BUDGET);
  EXPECT_LE(partial_bounded.size(), PARTIAL_BUDGET);
  EXPECT_EQ(partial_bounded.find(R"("agentQueue")"), std::string::npos);

  // R12-M2: Pass 4 compaction MUST NEVER truncate active_workspace_path with "..." ellipsis!
  // Either preserve the full verbatim path when it fits, or omit activeWorkspacePath and clear
  // activeWorkspaceIsGit cleanly under tighter budgets.
  std::string const long_workspace_path =
      "/tmp/moe-r12-workspace/organization/division/service-cluster/"
      "deeply-nested-project-directory-exceeding-ninety-six-bytes-verbatim";
  ASSERT_GT(long_workspace_path.size(), 96U);
  auto make_workspace_status = [&](std::size_t const filler_len) {
    moe::parent::AgentQueueStatus ws_queue;
    ws_queue.side_pane_open = true;
    ws_queue.counts = {.agents = 1U, .working = 1U, .action = 0U, .unread = 0U};
    ws_queue.open_discussion_id = "disc-ws";
    ws_queue.active_workspace_path = long_workspace_path;
    ws_queue.active_workspace_is_git = true;
    moe::parent::AgentQueueStatusItem ws_item;
    ws_item.id = "disc-ws";
    ws_item.state = moe::parent::AgentSessionState::WORKING;
    ws_item.tray_key = "anonymous:1";
    ws_item.tray_label = std::string(filler_len, 'L');
    ws_item.age_label = "1s";
    ws_queue.sessions.push_back(std::move(ws_item));
    return moe::parent::ParentStatus{
        .command_mode = false,
        .active_tray = moe::parent::TrayId::anonymous(moe::parent::TrayNumber::one()),
        .overlay = moe::parent::ParentOverlayKind::NONE,
        .pane_mode = moe::parent::ParentPaneMode::NONE,
        .pane_selected_nodes = 0,
        .agent_queue = std::move(ws_queue),
        .trays = {},
        .panes = {},
        .repositories = {},
        .repository_nicknames = {},
    };
  };
  // Pass 4a: tray_label (2000 bytes) triggers Pass 4 compaction, but verbatim workspace path fits!
  std::string const ws_pass4a =
      moe::parent::serialize_parent_status_bounded(make_workspace_status(2000U), pane_view, 1200U);
  EXPECT_LE(ws_pass4a.size(), 1200U);
  EXPECT_NE(ws_pass4a.find(R"("activeWorkspacePath":")" + long_workspace_path + R"(")"),
            std::string::npos);
  EXPECT_NE(ws_pass4a.find(R"("activeWorkspaceIsGit":true)"), std::string::npos);

  // Pass 4b: tight budget forces dropping active_workspace_path cleanly (omitted, NOT "..."
  // truncated) AND clears activeWorkspaceIsGit!
  std::string const ws_pass4b =
      moe::parent::serialize_parent_status_bounded(make_workspace_status(2000U), pane_view, 700U);
  EXPECT_LE(ws_pass4b.size(), 700U);
  EXPECT_EQ(ws_pass4b.find(R"("activeWorkspacePath")"), std::string::npos);
  EXPECT_EQ(ws_pass4b.find(R"("activeWorkspaceIsGit":true)"), std::string::npos);
}

}  // namespace
