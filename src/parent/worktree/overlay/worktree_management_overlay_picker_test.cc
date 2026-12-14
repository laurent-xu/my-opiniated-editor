#include <poll.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "gtest/gtest.h"
#include "src/base/file_descriptor.h"
#include "src/base/process_id.h"
#include "src/base/terminal_size.h"
#include "src/parent/overlay/overlay_footer.h"
#include "src/parent/test/support/environment_guard.h"
#include "src/parent/test/support/test_paths.h"
#include "src/parent/tray/tray_id.h"
#include "src/parent/tray/tray_id_kind.h"
#include "src/parent/tray/tray_number.h"
#include "src/parent/tray/tray_preview_request.h"
#include "src/parent/tray/tray_snapshot.h"
#include "src/parent/worktree/overlay/worktree_management_overlay.h"
#include "src/parent/worktree/overlay/worktree_management_overlay_test_support.h"
#include "src/parent/worktree/registry/worktree_registry_store.h"

namespace {

using moe::parent::test_support::required_environment_path;
using moe::parent::test_support::runfile_path;
using moe::parent::test_support::save_empty_worktree_registry;
using moe::parent::test_support::used_anonymous_tray;
using moe::parent::test_support::worktree_overlay_mode_labels;

TEST(WorktreeManagementOverlayTest, AddWorktreeModeShowsAllRepositoriesInPathPicker) {
  std::filesystem::path const root = required_environment_path("TEST_TMPDIR") / "repository-picker";
  std::filesystem::path const first_repository = root / "first-repository";
  std::filesystem::path const second_repository = root / "second-repository";
  std::filesystem::create_directories(first_repository);
  std::filesystem::create_directories(second_repository);
  std::filesystem::path const registry_path = root / "state" / "worktrees.pb";
  moe::base::TerminalSize const size{.rows = 24, .cols = 100};

  moe::parent::persistence::WorktreeRegistry registry =
      moe::parent::WorktreeRegistryStore::empty_registry();
  registry.add_repositories()->set_root_path(first_repository.string());
  registry.add_repositories()->set_root_path(second_repository.string());
  moe::parent::WorktreeRegistryStore(registry_path).save(registry);

  std::unique_ptr<moe::parent::WorktreeManagementOverlay> overlay =
      moe::parent::WorktreeManagementOverlay::start(
          "/unused/workspace_parent", registry_path, root, "/unused/git",
          runfile_path("test/fixtures/fake_fzf").string(),
          moe::parent::TrayId::anonymous(moe::parent::TrayNumber::one()), {}, size);
  overlay->write_input("\t");
  EXPECT_TRUE(overlay->take_full_redraw_request());
  EXPECT_EQ(overlay->opaque_region_start_row(), 12);

  std::optional<moe::base::FileDescriptor> const descriptor = overlay->process_file_descriptor();
  if (!descriptor.has_value()) {
    ADD_FAILURE() << "repository picker did not expose its PTY descriptor";
    return;
  }
  pollfd readable{.fd = descriptor->value(), .events = POLLIN, .revents = 0};
  ASSERT_EQ(::poll(&readable, 1, 1000), 1);
  EXPECT_TRUE(overlay->read_process_output());

  std::string const redraw = overlay->redraw_output();
  std::size_t const first_repository_position = redraw.find(first_repository.filename().string());
  std::size_t const second_repository_position = redraw.find(second_repository.filename().string());
  ASSERT_NE(first_repository_position, std::string::npos);
  ASSERT_NE(second_repository_position, std::string::npos);
  EXPECT_EQ(redraw.find("[Add worktree]"), std::string::npos);
  EXPECT_TRUE(redraw.starts_with(
      moe::parent::render_overlay_footer(worktree_overlay_mode_labels(), 1, size)));

  overlay->write_input("\t");
  EXPECT_TRUE(overlay->redraw_output().starts_with(
      moe::parent::render_overlay_footer(worktree_overlay_mode_labels(), 2, size)));
}

TEST(WorktreeManagementOverlayTest, WorktreePickerIncludesAndPreviewsUsedAnonymousTray) {
  std::filesystem::path const root = required_environment_path("TEST_TMPDIR") / "anonymous-picker";
  std::filesystem::path const registry_path = root / "state" / "worktrees.pb";
  moe::base::TerminalSize const size{.rows = 24, .cols = 100};
  save_empty_worktree_registry(registry_path);
  std::vector<moe::parent::TraySnapshot> const session_trays = used_anonymous_tray(root);

  std::unique_ptr<moe::parent::WorktreeManagementOverlay> overlay =
      moe::parent::WorktreeManagementOverlay::start(
          "/unused/workspace_parent", registry_path, root, "/unused/git",
          runfile_path("test/fixtures/fake_fzf").string(),
          moe::parent::TrayId::anonymous(moe::parent::TrayNumber::one()), session_trays, size);
  std::optional<moe::parent::TrayPreviewRequest> const preview = overlay->preview_request();
  if (!preview.has_value()) {
    ADD_FAILURE() << "worktree picker did not expose a tray preview";
    return;
  }
  moe::parent::TrayPreviewRequest const& preview_request = *preview;
  EXPECT_EQ(preview_request.tray_id,
            moe::parent::TrayId::anonymous(moe::parent::TrayNumber::one()));
  EXPECT_EQ(preview_request.origin.row, 0);
  EXPECT_EQ(preview_request.origin.column, 0);
  EXPECT_EQ(preview_request.size.rows, 12);
  EXPECT_EQ(preview_request.size.cols, 100);
  EXPECT_EQ(overlay->opaque_region_start_row(), 12);

  std::optional<moe::base::FileDescriptor> const descriptor = overlay->process_file_descriptor();
  if (!descriptor.has_value()) {
    ADD_FAILURE() << "worktree picker did not expose its PTY descriptor";
    return;
  }
  pollfd readable{.fd = descriptor->value(), .events = POLLIN, .revents = 0};
  ASSERT_EQ(::poll(&readable, 1, 1000), 1);
  EXPECT_TRUE(overlay->read_process_output());
  EXPECT_NE(overlay->redraw_output().find("Esc+1  /anonymous/1"), std::string::npos);
}

TEST(WorktreeManagementOverlayTest, WorktreePickerIgnoresTerminalFocusReports) {
  std::filesystem::path const root =
      required_environment_path("TEST_TMPDIR") / "picker-focus-reports";
  std::filesystem::path const registry_path = root / "state" / "worktrees.pb";
  std::filesystem::path const input_log = root / "fzf-input.log";
  save_empty_worktree_registry(registry_path);
  std::filesystem::remove(input_log);
  ASSERT_EQ(::setenv("MOE_FAKE_FZF_INPUT_LOG", input_log.c_str(), 1), 0);

  std::unique_ptr<moe::parent::WorktreeManagementOverlay> overlay =
      moe::parent::WorktreeManagementOverlay::start(
          "/unused/workspace_parent", registry_path, root, "/unused/git",
          runfile_path("test/fixtures/fake_fzf").string(),
          moe::parent::TrayId::anonymous(moe::parent::TrayNumber::one()), used_anonymous_tray(root),
          {.rows = 24, .cols = 100});

  bool picker_rendered = false;
  for (int attempt = 0; attempt < 100 && !picker_rendered; ++attempt) {
    std::optional<moe::base::FileDescriptor> const descriptor = overlay->process_file_descriptor();
    if (!descriptor.has_value()) {
      ADD_FAILURE() << "worktree picker did not expose its PTY descriptor";
      return;
    }
    pollfd readable{.fd = descriptor.value().value(), .events = POLLIN, .revents = 0};
    if (::poll(&readable, 1, 50) == 1 && (readable.revents & POLLIN) != 0) {
      static_cast<void>(overlay->read_process_output());
      picker_rendered = overlay->redraw_output().find("Worktree> ") != std::string::npos;
    }
  }
  ASSERT_TRUE(picker_rendered);

  overlay->write_input("\x1b");
  overlay->write_input("[O");
  overlay->write_input("\x1b[I");
  overlay->write_input("\x1bOB");
  overlay->write_input("\x1b[Btyped\r");

  bool input_logged = false;
  std::string received_hex;
  for (int attempt = 0; attempt < 100 && !input_logged; ++attempt) {
    std::optional<moe::base::FileDescriptor> const descriptor = overlay->process_file_descriptor();
    if (descriptor.has_value()) {
      pollfd readable{.fd = descriptor->value(), .events = POLLIN, .revents = 0};
      if (::poll(&readable, 1, 50) == 1 && (readable.revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
        static_cast<void>(overlay->read_process_output());
      }
    }
    static_cast<void>(overlay->refresh_process_state());
    if (std::filesystem::exists(input_log)) {
      std::ifstream input(input_log);
      std::string content((std::istreambuf_iterator<char>(input)),
                          std::istreambuf_iterator<char>());
      if (std::size_t const newline = content.find('\n'); newline != std::string::npos) {
        received_hex = content.substr(0U, newline);
        input_logged = true;
      }
    }
  }

  ASSERT_TRUE(input_logged);
  EXPECT_EQ(received_hex, R"("1b4f421b5b4274797065640d")");
  EXPECT_EQ(::unsetenv("MOE_FAKE_FZF_INPUT_LOG"), 0);
}

TEST(WorktreeManagementOverlayTest, WorktreePickerDefaultsToActiveAnonymousTray) {
  moe::parent::test_support::EnvironmentGuard const list_guard("MOE_FAKE_GIT_WORKTREE_LIST");
  std::filesystem::path const root =
      required_environment_path("TEST_TMPDIR") / "active-anonymous-default";
  std::filesystem::path const repository = root / "repository";
  std::filesystem::path const first_worktree = repository / "first";
  std::filesystem::path const second_worktree = repository / "second";
  std::filesystem::create_directories(repository / ".bare");
  std::filesystem::create_directories(first_worktree / ".git");
  std::filesystem::create_directories(second_worktree / ".git");
  std::filesystem::path const canonical_repo = std::filesystem::weakly_canonical(repository);
  std::filesystem::path const canonical_first = std::filesystem::weakly_canonical(first_worktree);
  std::filesystem::path const canonical_second = std::filesystem::weakly_canonical(second_worktree);
  std::filesystem::path const registry_path = root / "state" / "worktrees.pb";
  moe::parent::persistence::WorktreeRegistry registry =
      moe::parent::WorktreeRegistryStore::empty_registry();
  moe::parent::persistence::Repository* const entry = registry.add_repositories();
  entry->set_root_path(canonical_repo.string());
  entry->add_worktrees()->set_path(canonical_first.string());
  entry->add_worktrees()->set_path(canonical_second.string());
  moe::parent::WorktreeRegistryStore(registry_path).save(registry);

  std::string const porcelain =
      "worktree " + (canonical_repo / ".bare").string() + "\nHEAD 111\nbare\n\nworktree " +
      canonical_first.string() + "\nHEAD 222\nbranch refs/heads/first\n\nworktree " +
      canonical_second.string() + "\nHEAD 333\nbranch refs/heads/second\n\n";
  ASSERT_EQ(::setenv("MOE_FAKE_GIT_WORKTREE_LIST", porcelain.c_str(), 1), 0);

  moe::parent::TrayId const active_tray =
      moe::parent::TrayId::anonymous(moe::parent::TrayNumber::one());
  std::unique_ptr<moe::parent::WorktreeManagementOverlay> overlay =
      moe::parent::WorktreeManagementOverlay::start("/unused/workspace_parent", registry_path, root,
                                                    runfile_path("test/fixtures/fake_git").string(),
                                                    runfile_path("test/fixtures/fake_fzf").string(),
                                                    active_tray, used_anonymous_tray(root),
                                                    {.rows = 24, .cols = 100});

  EXPECT_EQ(overlay->highlighted_tray_id(), std::optional<moe::parent::TrayId>(active_tray));
  std::optional<moe::parent::TrayPreviewRequest> const initial_preview = overlay->preview_request();
  if (!initial_preview.has_value()) {
    ADD_FAILURE() << "worktree picker did not expose an initial tray preview";
    return;
  }
  EXPECT_EQ(initial_preview->tray_id, active_tray);

  std::optional<moe::base::FileDescriptor> const descriptor = overlay->process_file_descriptor();
  if (!descriptor.has_value()) {
    ADD_FAILURE() << "worktree picker did not expose its PTY descriptor";
    return;
  }
  pollfd readable{.fd = descriptor->value(), .events = POLLIN, .revents = 0};
  ASSERT_EQ(::poll(&readable, 1, 1000), 1);
  EXPECT_TRUE(overlay->read_process_output());
  EXPECT_EQ(overlay->highlighted_tray_id(), std::optional<moe::parent::TrayId>(active_tray));
  std::optional<moe::parent::TrayPreviewRequest> const rendered_preview =
      overlay->preview_request();
  if (!rendered_preview.has_value()) {
    ADD_FAILURE() << "worktree picker did not expose a rendered tray preview";
    return;
  }
  EXPECT_EQ(rendered_preview->tray_id, active_tray);

  overlay->write_input("\r");
  bool selected = false;
  for (int attempt = 0; attempt < 100 && !selected; ++attempt) {
    static_cast<void>(overlay->refresh_process_state());
    std::optional<moe::parent::TrayId> const opened = overlay->take_tray_to_open();
    if (opened.has_value()) {
      EXPECT_EQ(*opened, active_tray);
      selected = true;
      break;
    }
    pollfd pause{.fd = -1, .events = 0, .revents = 0};
    static_cast<void>(::poll(&pause, 0, 10));
  }
  EXPECT_TRUE(selected);
}

TEST(WorktreeManagementOverlayTest, WorktreePickerDefaultsToActiveWorktreeTray) {
  moe::parent::test_support::EnvironmentGuard const list_guard("MOE_FAKE_GIT_WORKTREE_LIST");
  std::filesystem::path const root =
      required_environment_path("TEST_TMPDIR") / "active-worktree-default";
  std::filesystem::path const repository = root / "repository";
  std::filesystem::path const first_worktree = repository / "first";
  std::filesystem::path const second_worktree = repository / "second";
  std::filesystem::create_directories(repository / ".bare");
  std::filesystem::create_directories(first_worktree / ".git");
  std::filesystem::create_directories(second_worktree / ".git");
  std::filesystem::path const canonical_repo = std::filesystem::weakly_canonical(repository);
  std::filesystem::path const canonical_first = std::filesystem::weakly_canonical(first_worktree);
  std::filesystem::path const canonical_second = std::filesystem::weakly_canonical(second_worktree);
  std::filesystem::path const registry_path = root / "state" / "worktrees.pb";
  moe::parent::persistence::WorktreeRegistry registry =
      moe::parent::WorktreeRegistryStore::empty_registry();
  moe::parent::persistence::Repository* const entry = registry.add_repositories();
  entry->set_root_path(canonical_repo.string());
  entry->add_worktrees()->set_path(canonical_first.string());
  entry->add_worktrees()->set_path(canonical_second.string());
  moe::parent::WorktreeRegistryStore(registry_path).save(registry);

  std::string const porcelain =
      "worktree " + (canonical_repo / ".bare").string() + "\nHEAD 111\nbare\n\nworktree " +
      canonical_first.string() + "\nHEAD 222\nbranch refs/heads/first\n\nworktree " +
      canonical_second.string() + "\nHEAD 333\nbranch refs/heads/second\n\n";
  ASSERT_EQ(::setenv("MOE_FAKE_GIT_WORKTREE_LIST", porcelain.c_str(), 1), 0);

  moe::parent::TrayId const active_tray = moe::parent::TrayId::worktree(canonical_second);
  std::unique_ptr<moe::parent::WorktreeManagementOverlay> overlay =
      moe::parent::WorktreeManagementOverlay::start(
          "/unused/workspace_parent", registry_path, canonical_second,
          runfile_path("test/fixtures/fake_git").string(),
          runfile_path("test/fixtures/fake_fzf").string(), active_tray, used_anonymous_tray(root),
          {.rows = 24, .cols = 100});

  EXPECT_EQ(overlay->highlighted_tray_id(), std::optional<moe::parent::TrayId>(active_tray));
  std::optional<moe::parent::TrayPreviewRequest> const initial_preview = overlay->preview_request();
  if (!initial_preview.has_value()) {
    ADD_FAILURE() << "worktree picker did not expose an initial tray preview";
    return;
  }
  EXPECT_EQ(initial_preview->tray_id, active_tray);

  overlay->write_input("\t\x1b[Z");
  EXPECT_EQ(overlay->highlighted_tray_id(), std::optional<moe::parent::TrayId>(active_tray));
  std::optional<moe::parent::TrayPreviewRequest> const cycled_preview = overlay->preview_request();
  if (!cycled_preview.has_value()) {
    ADD_FAILURE() << "worktree picker did not expose a tray preview after mode cycle";
    return;
  }
  EXPECT_EQ(cycled_preview->tray_id, active_tray);

  std::optional<moe::base::FileDescriptor> const descriptor = overlay->process_file_descriptor();
  if (!descriptor.has_value()) {
    ADD_FAILURE() << "worktree picker did not expose its PTY descriptor";
    return;
  }
  pollfd readable{.fd = descriptor->value(), .events = POLLIN, .revents = 0};
  ASSERT_EQ(::poll(&readable, 1, 1000), 1);
  EXPECT_TRUE(overlay->read_process_output());
  EXPECT_EQ(overlay->highlighted_tray_id(), std::optional<moe::parent::TrayId>(active_tray));
  std::optional<moe::parent::TrayPreviewRequest> const rendered_preview =
      overlay->preview_request();
  if (!rendered_preview.has_value()) {
    ADD_FAILURE() << "worktree picker did not expose a rendered tray preview";
    return;
  }
  EXPECT_EQ(rendered_preview->tray_id, active_tray);

  overlay->write_input("\r");
  bool selected = false;
  for (int attempt = 0; attempt < 100 && !selected; ++attempt) {
    static_cast<void>(overlay->refresh_process_state());
    std::optional<moe::parent::TrayId> const opened = overlay->take_tray_to_open();
    if (opened.has_value()) {
      EXPECT_EQ(*opened, active_tray);
      selected = true;
      break;
    }
    pollfd pause{.fd = -1, .events = 0, .revents = 0};
    static_cast<void>(::poll(&pause, 0, 10));
  }
  EXPECT_TRUE(selected);
}

TEST(WorktreeManagementOverlayTest, WorktreePickerOrdersTraysFromMostToLeastRecentlyAccessed) {
  moe::parent::test_support::EnvironmentGuard const list_guard("MOE_FAKE_GIT_WORKTREE_LIST");
  moe::parent::test_support::EnvironmentGuard const candidates_guard("MOE_FAKE_FZF_CANDIDATES_LOG");
  std::filesystem::path const root =
      required_environment_path("TEST_TMPDIR") / "worktree-mru-order";
  std::filesystem::path const repository = root / "repository";
  std::filesystem::path const first_worktree = repository / "first";
  std::filesystem::path const second_worktree = repository / "second";
  std::filesystem::path const third_worktree = repository / "third";
  std::filesystem::path const candidates_log = root / "fzf-candidates.log";
  std::filesystem::create_directories(repository / ".bare");
  std::filesystem::create_directories(first_worktree / ".git");
  std::filesystem::create_directories(second_worktree / ".git");
  std::filesystem::create_directories(third_worktree / ".git");
  std::filesystem::remove(candidates_log);
  std::filesystem::path const canonical_repo = std::filesystem::weakly_canonical(repository);
  std::filesystem::path const canonical_first = std::filesystem::weakly_canonical(first_worktree);
  std::filesystem::path const canonical_second = std::filesystem::weakly_canonical(second_worktree);
  std::filesystem::path const canonical_third = std::filesystem::weakly_canonical(third_worktree);
  std::filesystem::path const registry_path = root / "state" / "worktrees.pb";

  moe::parent::persistence::WorktreeRegistry registry =
      moe::parent::WorktreeRegistryStore::empty_registry();
  moe::parent::persistence::Repository* const entry = registry.add_repositories();
  entry->set_root_path(canonical_repo.string());
  entry->add_worktrees()->set_path(canonical_first.string());
  entry->add_worktrees()->set_path(canonical_second.string());
  entry->add_worktrees()->set_path(canonical_third.string());
  moe::parent::WorktreeRegistryStore(registry_path).save(registry);

  std::string const porcelain =
      "worktree " + (canonical_repo / ".bare").string() + "\nHEAD 111\nbare\n\nworktree " +
      canonical_first.string() + "\nHEAD 222\nbranch refs/heads/first\n\nworktree " +
      canonical_second.string() + "\nHEAD 333\nbranch refs/heads/second\n\nworktree " +
      canonical_third.string() + "\nHEAD 444\nbranch refs/heads/third\n\n";
  ASSERT_EQ(::setenv("MOE_FAKE_GIT_WORKTREE_LIST", porcelain.c_str(), 1), 0);
  ASSERT_EQ(::setenv("MOE_FAKE_FZF_CANDIDATES_LOG", candidates_log.c_str(), 1), 0);

  std::optional<moe::parent::TrayNumber> const tray_two_number =
      moe::parent::TrayNumber::from_int(2);
  if (!tray_two_number.has_value()) {
    ADD_FAILURE() << "tray number 2 must be valid";
    return;
  }
  moe::parent::TrayId const tray_one =
      moe::parent::TrayId::anonymous(moe::parent::TrayNumber::one());
  moe::parent::TrayId const tray_two = moe::parent::TrayId::anonymous(tray_two_number.value());
  moe::parent::TrayId const worktree_two = moe::parent::TrayId::worktree(canonical_second);

  auto const make_snapshot = [&root](moe::parent::TrayId const& id) {
    return moe::parent::TraySnapshot{
        .id = id,
        .label = id.label(),
        .working_directory =
            id.kind() == moe::parent::TrayIdKind::WORKTREE ? id.worktree_root() : root,
        .child_pid = moe::base::ProcessId{},
    };
  };

  std::vector<moe::parent::TraySnapshot> const initial_trays{
      make_snapshot(worktree_two),
      make_snapshot(tray_two),
      make_snapshot(tray_one),
  };
  std::unique_ptr<moe::parent::WorktreeManagementOverlay> overlay =
      moe::parent::WorktreeManagementOverlay::start(
          "/unused/workspace_parent", registry_path, canonical_second,
          runfile_path("test/fixtures/fake_git").string(),
          runfile_path("test/fixtures/fake_fzf").string(), worktree_two, initial_trays,
          {.rows = 24, .cols = 100});

  auto const wait_for_logged_lines = [&candidates_log, &overlay](std::size_t const expected_count) {
    std::vector<std::string> lines;
    for (int attempt = 0; attempt < 100; ++attempt) {
      std::optional<moe::base::FileDescriptor> const descriptor =
          overlay->process_file_descriptor();
      if (descriptor.has_value()) {
        pollfd readable{.fd = descriptor->value(), .events = POLLIN, .revents = 0};
        if (::poll(&readable, 1, 50) == 1 && (readable.revents & POLLIN) != 0) {
          static_cast<void>(overlay->read_process_output());
        }
      }
      lines.clear();
      std::ifstream input(candidates_log);
      std::string line;
      while (std::getline(input, line)) {
        lines.push_back(line);
      }
      if (lines.size() >= expected_count) {
        break;
      }
    }
    return lines;
  };

  std::vector<std::string> const first_log = wait_for_logged_lines(1U);
  ASSERT_EQ(first_log.size(), 1U);
  std::string const expected_first =
      R"(["repository:second", "Esc+2  /anonymous/2", "Esc+1  /anonymous/1", "repository:first", "repository:third"])";
  EXPECT_EQ(first_log[0], expected_first);

  std::vector<moe::parent::TraySnapshot> const updated_trays{
      make_snapshot(tray_one),
      make_snapshot(moe::parent::TrayId::worktree(canonical_third)),
      make_snapshot(worktree_two),
      make_snapshot(tray_two),
  };
  overlay->update_session_trays(updated_trays);

  std::vector<std::string> const second_log = wait_for_logged_lines(2U);
  ASSERT_EQ(second_log.size(), 2U);
  std::string const expected_second =
      R"(["Esc+1  /anonymous/1", "repository:third", "repository:second", "Esc+2  /anonymous/2", "repository:first"])";
  EXPECT_EQ(second_log[1], expected_second);
}

TEST(WorktreeManagementOverlayTest,
     ShowsRepositoryNicknameWithBranchAndEditsNicknameInRepositoriesMode) {
  moe::parent::test_support::EnvironmentGuard const list_guard("MOE_FAKE_GIT_WORKTREE_LIST");
  moe::parent::test_support::EnvironmentGuard const log_guard("MOE_FAKE_FZF_CANDIDATES_LOG");
  std::filesystem::path const root = required_environment_path("TEST_TMPDIR") / "nickname-picker";
  std::filesystem::remove_all(root);
  std::filesystem::path const repository = root / "my-opiniated-editor";
  std::filesystem::path const worktree = repository / "feat-tray-name";
  std::filesystem::path const candidates_log = root / "fzf-candidates.log";
  std::filesystem::create_directories(repository / ".bare");
  std::filesystem::create_directories(worktree / ".git");
  std::filesystem::path const canonical_repo = std::filesystem::weakly_canonical(repository);
  std::filesystem::path const canonical_wt = std::filesystem::weakly_canonical(worktree);
  std::filesystem::path const registry_path = root / "state" / "worktrees.pb";

  moe::parent::persistence::WorktreeRegistry registry =
      moe::parent::WorktreeRegistryStore::empty_registry();
  moe::parent::persistence::Repository* const entry = registry.add_repositories();
  entry->set_root_path(canonical_repo.string());
  entry->add_worktrees()->set_path(canonical_wt.string());
  moe::parent::WorktreeRegistryStore(registry_path).save(registry);

  std::string const porcelain = "worktree " + (canonical_repo / ".bare").string() +
                                "\nHEAD 111\nbare\n\nworktree " + canonical_wt.string() +
                                "\nHEAD 222\nbranch refs/heads/feat/tray-name\n\n";
  ASSERT_EQ(::setenv("MOE_FAKE_GIT_WORKTREE_LIST", porcelain.c_str(), 1), 0);
  ASSERT_EQ(::setenv("MOE_FAKE_FZF_CANDIDATES_LOG", candidates_log.c_str(), 1), 0);

  std::unique_ptr<moe::parent::WorktreeManagementOverlay> overlay =
      moe::parent::WorktreeManagementOverlay::start(
          "/unused/workspace_parent", registry_path, root,
          runfile_path("test/fixtures/fake_git").string(),
          runfile_path("test/fixtures/fake_fzf").string(),
          moe::parent::TrayId::anonymous(moe::parent::TrayNumber::one()), {},
          {.rows = 24, .cols = 100});

  auto const wait_for_picker_output = [&overlay](std::string_view const needle) {
    for (int attempt = 0; attempt < 100; ++attempt) {
      std::optional<moe::base::FileDescriptor> const descriptor =
          overlay->process_file_descriptor();
      if (descriptor.has_value()) {
        pollfd readable{.fd = descriptor->value(), .events = POLLIN, .revents = 0};
        if (::poll(&readable, 1, 50) == 1 && (readable.revents & POLLIN) != 0) {
          static_cast<void>(overlay->read_process_output());
        }
      }
      if (overlay->redraw_output().find(needle) != std::string::npos) {
        return true;
      }
    }
    return false;
  };

  ASSERT_TRUE(wait_for_picker_output("my-opiniated-editor:feat/tray-name"));

  // Switch to Repositories mode via Shift+Tab, wait for Repository picker, select it, and set
  // "moe".
  overlay->write_input("\x1b[Z");
  EXPECT_TRUE(overlay->redraw_output().starts_with(moe::parent::render_overlay_footer(
      worktree_overlay_mode_labels(), 3, {.rows = 24, .cols = 100})));
  ASSERT_TRUE(wait_for_picker_output("Repository> "));

  overlay->write_input("\r");
  for (int attempt = 0; attempt < 100; ++attempt) {
    std::optional<moe::base::FileDescriptor> const descriptor = overlay->process_file_descriptor();
    if (!descriptor.has_value()) {
      break;
    }
    pollfd readable{.fd = descriptor->value(), .events = POLLIN, .revents = 0};
    if (::poll(&readable, 1, 50) == 1 && (readable.revents & POLLIN) != 0) {
      static_cast<void>(overlay->read_process_output());
    }
    static_cast<void>(overlay->refresh_process_state());
    if (overlay->redraw_output().find("Nickname (empty to clear):") != std::string::npos) {
      break;
    }
  }
  EXPECT_NE(overlay->redraw_output().find("Nickname (empty to clear):"), std::string::npos);

  overlay->write_input("moe\r");
  EXPECT_TRUE(overlay->take_registry_mutated());
  EXPECT_EQ(moe::parent::WorktreeRegistryStore(registry_path).load().repositories(0).nickname(),
            "moe");

  // Cycle back to Worktrees mode via Tab and verify the candidate uses nickname + branch.
  overlay->write_input("\t");
  EXPECT_TRUE(wait_for_picker_output("moe:feat/tray-name"));
  std::optional<moe::parent::TrayPreviewRequest> const preview = overlay->preview_request();
  if (!preview.has_value()) {
    FAIL() << "expected worktree preview request";
    return;
  }
  EXPECT_EQ(preview->display_label, "moe:feat/tray-name");
}

}  // namespace
