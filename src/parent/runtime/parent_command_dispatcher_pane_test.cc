#include <memory>
#include <optional>
#include <stdexcept>
#include <vector>

#include "gtest/gtest.h"
#include "src/parent/input/command/pane_command.h"
#include "src/parent/input/command/toggle_command_mode_command.h"
#include "src/parent/input/command/toggle_worktree_overlay_command.h"
#include "src/parent/runtime/parent_command_dispatcher.h"
#include "src/parent/runtime/parent_command_dispatcher_test_support.h"
#include "src/parent/tray/tray_manager.h"
#include "src/parent/tray/tray_manager_test_support.h"

namespace {

using moe::parent::test_support::command_dispatcher_test_config;
using moe::parent::test_support::COMMAND_DISPATCHER_TEST_SIZE;

template <typename Value>
Value const& required(std::optional<Value> const& value) {
  if (!value.has_value()) {
    throw std::logic_error("expected a value");
  }
  return value.value();
}

moe::parent::ParentCommandDispatchEffects dispatch_pane(
    moe::parent::ParentCommandDispatcher& dispatcher, moe::parent::PaneCommandAction const action) {
  return dispatcher.dispatch(moe::parent::PaneCommand{.action = action},
                             COMMAND_DISPATCHER_TEST_SIZE);
}

TEST(ParentCommandDispatcherPaneTest, PaneEditsRequireNoOverlay) {
  std::unique_ptr<moe::parent::TrayManager> trays = moe::parent::test_support::start_manager();
  moe::parent::ParentCommandDispatcher dispatcher(*trays,
                                                  command_dispatcher_test_config("pane-guard"));

  EXPECT_TRUE(
      dispatch_pane(dispatcher, moe::parent::PaneCommandAction::SPLIT_LEFT_TO_RIGHT).redraw);
  EXPECT_EQ(trays->active_pane_layout().leaf_nodes().size(), 2U);

  static_cast<void>(dispatcher.dispatch(moe::parent::ToggleWorktreeOverlayCommand{},
                                        COMMAND_DISPATCHER_TEST_SIZE));
  static_cast<void>(
      dispatcher.dispatch(moe::parent::ToggleCommandModeCommand{}, COMMAND_DISPATCHER_TEST_SIZE));
  EXPECT_FALSE(dispatch_pane(dispatcher, moe::parent::PaneCommandAction::CLOSE).redraw);
  EXPECT_FALSE(dispatch_pane(dispatcher, moe::parent::PaneCommandAction::LEFT).redraw);
  EXPECT_EQ(trays->active_pane_layout().leaf_nodes().size(), 2U);
}

TEST(ParentCommandDispatcherPaneTest, DirectionKeysFollowFocusSelectionAndMoveContext) {
  std::unique_ptr<moe::parent::TrayManager> trays = moe::parent::test_support::start_manager();
  moe::parent::ParentCommandDispatcher dispatcher(*trays,
                                                  command_dispatcher_test_config("pane-context"));
  moe::parent::PaneId const pane_a = trays->active_focused_pane_id();
  static_cast<void>(dispatch_pane(dispatcher, moe::parent::PaneCommandAction::SPLIT_LEFT_TO_RIGHT));
  moe::parent::PaneId const pane_b = trays->active_focused_pane_id();
  static_cast<void>(dispatch_pane(dispatcher, moe::parent::PaneCommandAction::SPLIT_LEFT_TO_RIGHT));
  moe::parent::PaneId const pane_c = trays->active_focused_pane_id();
  ASSERT_TRUE(trays->focus_active_pane(pane_b));

  ASSERT_TRUE(dispatch_pane(dispatcher, moe::parent::PaneCommandAction::LEFT).redraw);
  EXPECT_EQ(trays->active_focused_pane_id(), pane_a);
  EXPECT_FALSE(dispatcher.command_mode());
  ASSERT_TRUE(dispatch_pane(dispatcher, moe::parent::PaneCommandAction::RIGHT).redraw);
  EXPECT_EQ(trays->active_focused_pane_id(), pane_b);
  EXPECT_FALSE(dispatcher.command_mode());

  ASSERT_TRUE(
      dispatch_pane(dispatcher, moe::parent::PaneCommandAction::TOGGLE_SELECTION_OR_SWAP).redraw);
  ASSERT_TRUE(dispatch_pane(dispatcher, moe::parent::PaneCommandAction::RIGHT).redraw);
  EXPECT_FALSE(dispatcher.command_mode());
  ASSERT_EQ(required(trays->active_pane_selection()).nodes().size(), 2U);
  EXPECT_EQ(trays->active_focused_pane_id(), pane_b);

  ASSERT_TRUE(dispatch_pane(dispatcher, moe::parent::PaneCommandAction::TOGGLE_MOVE).redraw);
  ASSERT_TRUE(dispatch_pane(dispatcher, moe::parent::PaneCommandAction::LEFT).redraw);
  ASSERT_TRUE(dispatch_pane(dispatcher, moe::parent::PaneCommandAction::CONFIRM_MOVE).redraw);
  EXPECT_EQ(required(trays->active_pane_move_session()).stage(), moe::parent::PaneMoveStage::DROP);
  ASSERT_TRUE(dispatch_pane(dispatcher, moe::parent::PaneCommandAction::UP).redraw);
  EXPECT_FALSE(dispatcher.command_mode());
  ASSERT_TRUE(dispatch_pane(dispatcher, moe::parent::PaneCommandAction::CONFIRM_MOVE).redraw);

  EXPECT_FALSE(trays->active_pane_move_session().has_value());
  EXPECT_EQ(trays->active_pane_layout().leaf_nodes().size(), 3U);
  EXPECT_EQ(trays->active_focused_pane_id(), pane_b);
  EXPECT_NE(trays->active_focused_pane_id(), pane_c);
}

TEST(ParentCommandDispatcherPaneTest, FocusDirectionAtAnEdgeDoesNotChangeMode) {
  std::unique_ptr<moe::parent::TrayManager> trays = moe::parent::test_support::start_manager();
  moe::parent::ParentCommandDispatcher dispatcher(
      *trays, command_dispatcher_test_config("pane-focus-edge"));
  static_cast<void>(
      dispatcher.dispatch(moe::parent::ToggleCommandModeCommand{}, COMMAND_DISPATCHER_TEST_SIZE));

  moe::parent::ParentCommandDispatchEffects const effects =
      dispatch_pane(dispatcher, moe::parent::PaneCommandAction::LEFT);

  EXPECT_TRUE(dispatcher.command_mode());
  EXPECT_FALSE(effects.publish_status);
  EXPECT_FALSE(effects.redraw);
}

TEST(ParentCommandDispatcherPaneTest, DirectActionsChangeTheActiveLayout) {
  std::unique_ptr<moe::parent::TrayManager> trays = moe::parent::test_support::start_manager();
  moe::parent::ParentCommandDispatcher dispatcher(*trays,
                                                  command_dispatcher_test_config("pane-actions"));
  static_cast<void>(
      dispatcher.dispatch(moe::parent::ToggleCommandModeCommand{}, COMMAND_DISPATCHER_TEST_SIZE));

  ASSERT_TRUE(dispatch_pane(dispatcher, moe::parent::PaneCommandAction::SPLIT_ABOVE_BELOW).redraw);
  ASSERT_TRUE(dispatch_pane(dispatcher, moe::parent::PaneCommandAction::GROW).redraw);
  EXPECT_EQ(trays->active_pane_layout()
                .node(trays->active_pane_layout().root_id())
                .split()
                .children[1]
                .percentage.value(),
            55);
  ASSERT_TRUE(dispatch_pane(dispatcher, moe::parent::PaneCommandAction::EQUALIZE).redraw);
  ASSERT_TRUE(dispatch_pane(dispatcher, moe::parent::PaneCommandAction::TOGGLE_MAXIMIZE).redraw);
  EXPECT_TRUE(trays->active_focused_pane_is_maximized());
  ASSERT_TRUE(dispatch_pane(dispatcher, moe::parent::PaneCommandAction::ROTATE).redraw);
  EXPECT_FALSE(trays->active_focused_pane_is_maximized());
  EXPECT_EQ(trays->active_pane_layout().node(trays->active_pane_layout().root_id()).split().axis,
            moe::parent::PaneSplitAxis::LEFT_TO_RIGHT);
  ASSERT_TRUE(dispatch_pane(dispatcher, moe::parent::PaneCommandAction::CLOSE).redraw);
  EXPECT_EQ(trays->active_pane_layout().leaf_nodes().size(), 1U);
}

TEST(ParentCommandDispatcherPaneTest, EscapeCancelsMoveAndSelectionWithoutChangingLayout) {
  std::unique_ptr<moe::parent::TrayManager> trays = moe::parent::test_support::start_manager();
  moe::parent::ParentCommandDispatcher dispatcher(*trays,
                                                  command_dispatcher_test_config("pane-escape"));
  using Action = moe::parent::PaneCommandAction;
  static_cast<void>(
      dispatcher.dispatch(moe::parent::ToggleCommandModeCommand{}, COMMAND_DISPATCHER_TEST_SIZE));
  ASSERT_TRUE(dispatch_pane(dispatcher, Action::SPLIT_LEFT_TO_RIGHT).redraw);
  moe::parent::PaneId const source = trays->active_focused_pane_id();
  ASSERT_TRUE(dispatch_pane(dispatcher, Action::TOGGLE_MOVE).redraw);
  ASSERT_TRUE(dispatch_pane(dispatcher, Action::LEFT).redraw);
  ASSERT_TRUE(dispatch_pane(dispatcher, Action::CONFIRM_MOVE).redraw);
  ASSERT_TRUE(dispatch_pane(dispatcher, Action::UP).redraw);

  EXPECT_TRUE(
      dispatcher.dispatch(moe::parent::EscapeCommand{}, COMMAND_DISPATCHER_TEST_SIZE).redraw);
  EXPECT_FALSE(trays->active_pane_move_session().has_value());
  EXPECT_EQ(trays->active_focused_pane_id(), source);
  EXPECT_EQ(trays->active_pane_layout().node(trays->active_pane_layout().root_id()).split().axis,
            moe::parent::PaneSplitAxis::LEFT_TO_RIGHT);

  ASSERT_TRUE(dispatch_pane(dispatcher, Action::TOGGLE_SELECTION_OR_SWAP).redraw);
  EXPECT_TRUE(
      dispatcher.dispatch(moe::parent::EscapeCommand{}, COMMAND_DISPATCHER_TEST_SIZE).redraw);
  EXPECT_FALSE(trays->active_pane_selection().has_value());
}

TEST(ParentCommandDispatcherPaneTest, ClosingOnlyPaneRequiresSeparateConfirmation) {
  std::unique_ptr<moe::parent::TrayManager> trays = moe::parent::test_support::start_manager();
  moe::parent::ParentCommandDispatcher dispatcher(
      *trays, command_dispatcher_test_config("pane-close-last"));
  moe::parent::TraySnapshot const original = trays->active_snapshot();
  using Action = moe::parent::PaneCommandAction;

  EXPECT_FALSE(dispatch_pane(dispatcher, Action::CONFIRM_CLOSE).trays_destroyed);
  EXPECT_TRUE(dispatch_pane(dispatcher, Action::CLOSE).publish_status);
  EXPECT_TRUE(dispatcher.pane_close_pending());
  EXPECT_FALSE(dispatch_pane(dispatcher, Action::CLOSE).trays_destroyed);
  EXPECT_EQ(trays->active_snapshot().child_pid, original.child_pid);
  EXPECT_TRUE(dispatcher.dispatch(moe::parent::EscapeCommand{}, COMMAND_DISPATCHER_TEST_SIZE)
                  .publish_status);
  EXPECT_FALSE(dispatcher.pane_close_pending());
  EXPECT_FALSE(dispatch_pane(dispatcher, Action::CONFIRM_CLOSE).trays_destroyed);
  EXPECT_EQ(trays->active_snapshot().child_pid, original.child_pid);

  EXPECT_TRUE(dispatch_pane(dispatcher, Action::CLOSE).publish_status);
  moe::parent::ParentCommandDispatchEffects const effects =
      dispatch_pane(dispatcher, Action::CONFIRM_CLOSE);
  EXPECT_TRUE(effects.publish_status);
  EXPECT_TRUE(effects.redraw);
  EXPECT_TRUE(effects.trays_destroyed);
  EXPECT_EQ(trays->active_id(), original.id);
  EXPECT_NE(trays->active_snapshot().child_pid.value(), original.child_pid.value());
}

TEST(ParentCommandDispatcherPaneTest, TraySwitchDiscardsLastPaneConfirmation) {
  std::unique_ptr<moe::parent::TrayManager> trays = moe::parent::test_support::start_manager();
  moe::parent::ParentCommandDispatcher dispatcher(
      *trays, command_dispatcher_test_config("pane-close-switch"));
  using Action = moe::parent::PaneCommandAction;
  auto const original = trays->active_snapshot();
  auto const tray_two = moe::parent::test_support::required_tray_number(2);
  ASSERT_TRUE(dispatch_pane(dispatcher, Action::CLOSE).publish_status);

  static_cast<void>(dispatcher.dispatch(moe::parent::SwitchAnonymousTrayCommand{tray_two},
                                        COMMAND_DISPATCHER_TEST_SIZE));
  EXPECT_FALSE(dispatch_pane(dispatcher, Action::CONFIRM_CLOSE).trays_destroyed);
  static_cast<void>(
      dispatcher.dispatch(moe::parent::SwitchAnonymousTrayCommand{moe::parent::TrayNumber::one()},
                          COMMAND_DISPATCHER_TEST_SIZE));
  EXPECT_FALSE(dispatcher.pane_close_pending());
  EXPECT_EQ(trays->active_snapshot().child_pid, original.child_pid);
}

TEST(ParentCommandDispatcherPaneTest, ClosingOneOfMultiplePanesInvalidatesOutputSources) {
  std::unique_ptr<moe::parent::TrayManager> trays = moe::parent::test_support::start_manager();
  moe::parent::ParentCommandDispatcher dispatcher(
      *trays, command_dispatcher_test_config("pane-close-multi"));
  using Action = moe::parent::PaneCommandAction;
  ASSERT_TRUE(dispatch_pane(dispatcher, Action::SPLIT_LEFT_TO_RIGHT).publish_status);
  moe::parent::PaneId const closed_pane = trays->active_focused_pane_id();

  moe::parent::ParentCommandDispatchEffects const effects =
      dispatch_pane(dispatcher, Action::CLOSE);
  EXPECT_TRUE(effects.publish_status);
  EXPECT_TRUE(effects.redraw);
  EXPECT_FALSE(effects.trays_destroyed);
  EXPECT_TRUE(effects.output_sources_invalidated);
  EXPECT_FALSE(trays->read_output(trays->active_id(), closed_pane).has_value());
}

}  // namespace
