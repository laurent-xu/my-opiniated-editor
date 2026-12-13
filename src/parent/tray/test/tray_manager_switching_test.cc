#include <filesystem>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "gtest/gtest.h"
#include "src/parent/tray/tray_id_kind.h"
#include "src/parent/tray/tray_manager.h"
#include "src/parent/tray/tray_manager_test_support.h"

namespace {

using moe::parent::test_support::create_fake_worktree;
using moe::parent::test_support::read_until;
using moe::parent::test_support::required_environment_path;
using moe::parent::test_support::required_tray_number;
using moe::parent::test_support::shell_marker_command;
using moe::parent::test_support::start_manager;

template <typename Value>
Value const& required(std::optional<Value> const& value) {
  if (!value.has_value()) {
    throw std::logic_error("expected a value");
  }
  return value.value();
}

TEST(TrayManagerTest, SwitchingCreatesLazyAnonymousTrayAndPreservesActiveTray) {
  std::unique_ptr<moe::parent::TrayManager> manager = start_manager();

  moe::parent::TraySnapshot const tray_one = manager->active_snapshot();
  moe::parent::TrayNumber const tray_two_number = required_tray_number(2);

  moe::parent::TraySnapshot const tray_two = manager->switch_to(tray_two_number);
  EXPECT_EQ(tray_two.id.key(), "anonymous:2");
  EXPECT_EQ(tray_two.id.label(), "tray 2");
  EXPECT_NE(tray_two.child_pid.value(), tray_one.child_pid.value());
  EXPECT_EQ(manager->active_snapshot().id.key(), "anonymous:2");

  std::vector<moe::parent::TraySnapshot> const snapshots = manager->tray_snapshots();
  ASSERT_EQ(snapshots.size(), 2);
  EXPECT_EQ(snapshots[0].id.key(), "anonymous:2");
  EXPECT_EQ(snapshots[1].id.key(), "anonymous:1");

  moe::parent::TraySnapshot const tray_one_again =
      manager->switch_to(moe::parent::TrayNumber::one());
  EXPECT_EQ(tray_one_again.child_pid.value(), tray_one.child_pid.value());
  EXPECT_EQ(manager->active_snapshot().id.key(), "anonymous:1");

  std::vector<moe::parent::TraySnapshot> const reordered = manager->tray_snapshots();
  ASSERT_EQ(reordered.size(), 2);
  EXPECT_EQ(reordered[0].id.key(), "anonymous:1");
  EXPECT_EQ(reordered[1].id.key(), "anonymous:2");
}

TEST(TrayManagerTest, TraySnapshotsOrderTraysFromMostToLeastRecentlyAccessed) {
  std::unique_ptr<moe::parent::TrayManager> manager = start_manager();
  moe::parent::TrayId const tray_one = manager->active_id();
  moe::parent::PaneId const tray_one_pane = manager->active_focused_pane_id();
  std::filesystem::path const first_worktree = create_fake_worktree("recent-first");
  std::filesystem::path const second_worktree = create_fake_worktree("recent-second");

  moe::parent::TrayId const worktree_one = manager->switch_to_worktree(first_worktree).id;
  moe::parent::TrayId const tray_two = manager->switch_to(required_tray_number(2)).id;
  moe::parent::TrayId const worktree_two = manager->switch_to_worktree(second_worktree).id;

  auto const snapshot_ids = [&manager] {
    std::vector<moe::parent::TrayId> ids;
    for (moe::parent::TraySnapshot const& snapshot : manager->tray_snapshots()) {
      ids.push_back(snapshot.id);
    }
    return ids;
  };

  EXPECT_EQ(snapshot_ids(),
            (std::vector<moe::parent::TrayId>{worktree_two, tray_two, worktree_one, tray_one}));

  ASSERT_TRUE(manager->switch_to_previous());
  EXPECT_EQ(snapshot_ids(),
            (std::vector<moe::parent::TrayId>{tray_two, worktree_two, worktree_one, tray_one}));

  ASSERT_TRUE(manager->focus_tray_pane(tray_one.key(), tray_one_pane));
  EXPECT_EQ(snapshot_ids(),
            (std::vector<moe::parent::TrayId>{tray_one, tray_two, worktree_two, worktree_one}));

  ASSERT_TRUE(manager->destroy_tray(worktree_two));
  EXPECT_EQ(snapshot_ids(), (std::vector<moe::parent::TrayId>{tray_one, tray_two, worktree_one}));

  static_cast<void>(manager->switch_to_worktree(first_worktree));
  EXPECT_EQ(snapshot_ids(), (std::vector<moe::parent::TrayId>{worktree_one, tray_one, tray_two}));

  ASSERT_TRUE(manager->destroy_tray(worktree_one));
  EXPECT_EQ(snapshot_ids(), (std::vector<moe::parent::TrayId>{tray_one, tray_two}));
}

TEST(TrayManagerTest, SwitchingBackPreservesShellState) {
  std::unique_ptr<moe::parent::TrayManager> manager = start_manager();
  moe::parent::TrayNumber const tray_two = required_tray_number(2);

  manager->write_input("export MOE_TRAY_MARKER=tray_one\n");
  manager->write_input(shell_marker_command("__moe_export_done__"));
  static_cast<void>(read_until(*manager, "__moe_export_done__"));

  static_cast<void>(manager->switch_to(tray_two));
  manager->write_input("printf '__moe_tray2_%s__\\n' \"${MOE_TRAY_MARKER:-empty}\"\n");
  std::string const tray_two_output = read_until(*manager, "__moe_tray2_empty__");
  EXPECT_NE(tray_two_output.find("__moe_tray2_empty__"), std::string::npos);

  static_cast<void>(manager->switch_to(moe::parent::TrayNumber::one()));
  EXPECT_NE(manager->active_redraw_output().find("__moe_export_done__"), std::string::npos);
  manager->write_input("printf '__moe_tray1_%s__\\n' \"$MOE_TRAY_MARKER\"\n");
  std::string const tray_one_output = read_until(*manager, "__moe_tray1_tray_one__");
  EXPECT_NE(tray_one_output.find("__moe_tray1_tray_one__"), std::string::npos);
}

TEST(TrayManagerTest, SwitchingBackPreservesFocusedPane) {
  std::unique_ptr<moe::parent::TrayManager> manager = start_manager();
  moe::parent::PaneId const second_pane = manager->split_active_focused_pane(
      moe::parent::PaneSplitAxis::LEFT_TO_RIGHT, moe::parent::PaneInsertion::AFTER);

  static_cast<void>(manager->switch_to(required_tray_number(2)));
  EXPECT_NE(manager->active_focused_pane_id(), second_pane);

  static_cast<void>(manager->switch_to(moe::parent::TrayNumber::one()));
  EXPECT_EQ(manager->active_focused_pane_id(), second_pane);
}

TEST(TrayManagerTest, PreviousTrayTogglesBetweenLiveWorktreeAndAnonymousTrays) {
  std::unique_ptr<moe::parent::TrayManager> manager = start_manager();
  EXPECT_FALSE(manager->switch_to_previous());
  moe::parent::TraySnapshot const anonymous = manager->switch_to(required_tray_number(2));
  moe::parent::TraySnapshot const worktree =
      manager->switch_to_worktree(create_fake_worktree("previous-worktree"));
  static_cast<void>(manager->switch_to_worktree(worktree.working_directory));

  ASSERT_TRUE(manager->switch_to_previous());
  EXPECT_EQ(manager->active_id(), anonymous.id);
  EXPECT_EQ(manager->active_snapshot().child_pid, anonymous.child_pid);
  ASSERT_TRUE(manager->switch_to_previous());
  EXPECT_EQ(manager->active_id(), worktree.id);
  ASSERT_TRUE(manager->destroy_tray(anonymous.id));
  EXPECT_FALSE(manager->switch_to_previous());
}

TEST(TrayManagerTest, MaximizeStateBelongsToItsTray) {
  std::unique_ptr<moe::parent::TrayManager> manager = start_manager();
  static_cast<void>(manager->split_active_focused_pane(moe::parent::PaneSplitAxis::LEFT_TO_RIGHT,
                                                       moe::parent::PaneInsertion::AFTER));
  ASSERT_TRUE(manager->toggle_active_focused_pane_maximized());

  static_cast<void>(manager->switch_to(required_tray_number(2)));
  EXPECT_FALSE(manager->active_focused_pane_is_maximized());

  static_cast<void>(manager->switch_to(moe::parent::TrayNumber::one()));
  EXPECT_TRUE(manager->active_focused_pane_is_maximized());
}

TEST(TrayManagerTest, SelectionAndMoveSessionsBelongToTheirTray) {
  std::unique_ptr<moe::parent::TrayManager> manager = start_manager();
  moe::parent::PaneId const tray_one_first = manager->active_focused_pane_id();
  static_cast<void>(manager->split_active_focused_pane(moe::parent::PaneSplitAxis::LEFT_TO_RIGHT,
                                                       moe::parent::PaneInsertion::AFTER));
  ASSERT_TRUE(manager->focus_active_pane(tray_one_first));
  ASSERT_TRUE(manager->toggle_active_pane_selection());
  ASSERT_TRUE(manager->toggle_active_pane_move());
  ASSERT_TRUE(manager->step_active_pane_move_target(moe::parent::PaneFocusDirection::RIGHT));

  static_cast<void>(manager->switch_to(required_tray_number(2)));
  EXPECT_FALSE(manager->active_pane_selection().has_value());
  EXPECT_FALSE(manager->active_pane_move_session().has_value());
  static_cast<void>(manager->split_active_focused_pane(moe::parent::PaneSplitAxis::TOP_TO_BOTTOM,
                                                       moe::parent::PaneInsertion::AFTER));
  ASSERT_TRUE(manager->toggle_active_pane_selection());

  static_cast<void>(manager->switch_to(moe::parent::TrayNumber::one()));
  std::optional<moe::parent::PaneMoveSession> const& tray_one_move =
      manager->active_pane_move_session();
  EXPECT_TRUE(required(tray_one_move).target().has_value());
  EXPECT_FALSE(manager->active_pane_selection().has_value());

  static_cast<void>(manager->switch_to(required_tray_number(2)));
  EXPECT_TRUE(manager->active_pane_selection().has_value());
  EXPECT_FALSE(manager->active_pane_move_session().has_value());
}

TEST(TrayManagerTest, WorktreeTrayStartsShellInWorktreeRoot) {
  std::unique_ptr<moe::parent::TrayManager> manager = start_manager();
  std::filesystem::path const root = create_fake_worktree("cwd-worktree");

  moe::parent::TraySnapshot const snapshot = manager->switch_to_worktree(root);
  EXPECT_EQ(snapshot.id.kind(), moe::parent::TrayIdKind::WORKTREE);
  EXPECT_EQ(snapshot.id.worktree_root(), root);
  EXPECT_EQ(snapshot.id.key(), "worktree:" + root.string());
  EXPECT_EQ(snapshot.label, "worktree " + root.string());
  EXPECT_EQ(snapshot.working_directory, root);

  manager->write_input("pwd\n");
  manager->write_input(shell_marker_command("__moe_worktree_pwd_done__"));

  std::string const output = read_until(*manager, "__moe_worktree_pwd_done__");
  EXPECT_NE(output.find(root.string()), std::string::npos);
}

TEST(TrayManagerTest, SwitchingToExistingWorktreeJumpsToStableTray) {
  std::unique_ptr<moe::parent::TrayManager> manager = start_manager();
  std::filesystem::path const root = create_fake_worktree("stable-worktree");
  std::filesystem::path const nested = root / "nested";
  std::filesystem::create_directories(nested);

  moe::parent::TraySnapshot const first = manager->switch_to_worktree(nested);
  static_cast<void>(manager->switch_to(required_tray_number(2)));
  moe::parent::TraySnapshot const second = manager->switch_to_worktree(root);

  EXPECT_EQ(second.id, first.id);
  EXPECT_EQ(second.child_pid.value(), first.child_pid.value());
  EXPECT_EQ(manager->active_snapshot().id, first.id);
}

TEST(TrayManagerTest, RejectsPathOutsideWorktree) {
  std::unique_ptr<moe::parent::TrayManager> manager = start_manager();
  std::filesystem::path const path = required_environment_path("TEST_TMPDIR") / "not-a-worktree";
  std::filesystem::create_directories(path);

  EXPECT_THROW(static_cast<void>(manager->switch_to_worktree(path)), std::invalid_argument);
}

TEST(TrayManagerTest, BackgroundWorktreeOpenAndSplitPreserveActiveFocus) {
  std::unique_ptr<moe::parent::TrayManager> manager = start_manager();
  moe::parent::TrayId const initial_active = manager->active_id();
  moe::parent::PaneId const initial_pane = manager->active_focused_pane_id();
  std::filesystem::path const root = create_fake_worktree("bg-worktree");

  moe::parent::TraySnapshot const background = manager->open_worktree_in_background(root);
  EXPECT_EQ(background.id.kind(), moe::parent::TrayIdKind::WORKTREE);
  EXPECT_EQ(manager->active_id(), initial_active);
  EXPECT_EQ(manager->active_focused_pane_id(), initial_pane);
  EXPECT_TRUE(manager->has_tray(background.id));

  std::optional<moe::parent::PaneId> const bg_pane =
      manager->tray_focused_pane_id(background.id.key());
  if (!bg_pane.has_value()) {
    FAIL() << "expected background tray focused pane";
    return;
  }
  std::optional<moe::parent::PaneId> const split_pane = manager->split_tray_focused_pane(
      background.id.key(), moe::parent::PaneSplitAxis::LEFT_TO_RIGHT,
      moe::parent::PaneInsertion::AFTER);
  if (!split_pane.has_value()) {
    FAIL() << "expected split pane in background tray";
    return;
  }
  EXPECT_NE(*split_pane, *bg_pane);
  EXPECT_EQ(manager->active_id(), initial_active);
  EXPECT_EQ(manager->active_focused_pane_id(), initial_pane);
}

}  // namespace
