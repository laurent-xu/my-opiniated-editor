#include "src/parent/worktree/worktree_display_name.h"

#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <string>

#include "gtest/gtest.h"
#include "src/parent/test/support/test_paths.h"
#include "src/parent/tray/tray_id.h"
#include "src/parent/tray/tray_number.h"
#include "src/parent/worktree/registry/worktree_registry_store.h"

namespace {

using moe::parent::TrayId;
using moe::parent::TrayNumber;
using moe::parent::WorktreeDisplayIndex;
using moe::parent::WorktreeRegistryStore;
using moe::parent::persistence::Repository;
using moe::parent::persistence::WorktreeRegistry;
using moe::parent::test_support::required_environment_path;

void write_text(std::filesystem::path const& path, std::string const& text) {
  std::filesystem::create_directories(path.parent_path());
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  ASSERT_TRUE(out.is_open());
  out << text;
}

TEST(WorktreeDisplayNameTest, FormatsNicknamedRepositoryWithLiveAndCachedBranch) {
  std::filesystem::path const root = required_environment_path("TEST_TMPDIR") / "display-nickname";
  std::filesystem::remove_all(root);
  std::filesystem::path const repo = root / "my-opiniated-editor";
  std::filesystem::path const live_wt = repo / "feat-tray-name";
  std::filesystem::path const cached_wt = repo / "master";
  std::filesystem::path const detached_wt = repo / "detached-exp";
  std::filesystem::path const admin_dir = repo / ".bare" / "worktrees" / "feat-tray-name";
  std::filesystem::path const detached_admin = repo / ".bare" / "worktrees" / "detached-exp";

  write_text(admin_dir / "HEAD", "ref: refs/heads/feat/tray-name\n");
  write_text(live_wt / ".git", "gitdir: ../.bare/worktrees/feat-tray-name\n");
  write_text(detached_admin / "HEAD", "0123456789abcdef0123456789abcdef01234567\n");
  write_text(detached_wt / ".git", "gitdir: ../.bare/worktrees/detached-exp\n");
  std::filesystem::create_directories(cached_wt);

  WorktreeRegistry registry = WorktreeRegistryStore::empty_registry();
  Repository* const entry = registry.add_repositories();
  entry->set_root_path(std::filesystem::weakly_canonical(repo).string());
  entry->set_nickname("moe");
  entry->add_worktrees()->set_path(std::filesystem::weakly_canonical(live_wt).string());
  entry->add_worktrees()->set_path(std::filesystem::weakly_canonical(cached_wt).string());
  entry->add_worktrees()->set_path(std::filesystem::weakly_canonical(detached_wt).string());

  std::map<std::filesystem::path, std::string> cached_branches{
      {std::filesystem::weakly_canonical(cached_wt), "master"},
      {std::filesystem::weakly_canonical(live_wt), "stale-branch"},
  };
  WorktreeDisplayIndex const index = WorktreeDisplayIndex::build(registry, cached_branches);

  // Live .git/HEAD takes precedence over cached git worktree list output.
  EXPECT_EQ(index.format_tray_label(TrayId::worktree(live_wt)), "moe:feat/tray-name");
  EXPECT_EQ(index.format_tray_label(TrayId::worktree(cached_wt)), "moe:master");
  // Detached HEAD falls back to worktree directory basename.
  EXPECT_EQ(index.format_tray_label(TrayId::worktree(detached_wt)), "moe:detached-exp");
  EXPECT_EQ(index.format_tray_label(TrayId::anonymous(TrayNumber::one())), "tray 1");
  EXPECT_EQ(index.format_tray_key_label("worktree:" +
                                        std::filesystem::weakly_canonical(live_wt).string()),
            "moe:feat/tray-name");
  EXPECT_EQ(index.format_tray_key_label("anonymous:1"), "tray 1");

  EXPECT_EQ(index.format_repository_name(repo), "moe");
  EXPECT_EQ(index.format_repository_picker_line(repo),
            "moe  " + std::filesystem::weakly_canonical(repo).string());
  EXPECT_EQ(index.find_repository_by_nickname("moe"),
            std::optional<std::filesystem::path>(std::filesystem::weakly_canonical(repo)));
}

TEST(WorktreeDisplayNameTest, DisambiguatesUnnamedRepositoryBasenameCollisions) {
  std::filesystem::path const root = required_environment_path("TEST_TMPDIR") / "display-collision";
  std::filesystem::remove_all(root);
  std::filesystem::path const work_app = root / "work" / "app";
  std::filesystem::path const personal_app = root / "personal" / "app";
  std::filesystem::path const unique_repo = root / "htfu";
  std::filesystem::create_directories(work_app / "main");
  std::filesystem::create_directories(personal_app / "main");
  std::filesystem::create_directories(unique_repo / "main");

  WorktreeRegistry registry = WorktreeRegistryStore::empty_registry();
  Repository* const first = registry.add_repositories();
  first->set_root_path(std::filesystem::weakly_canonical(work_app).string());
  first->add_worktrees()->set_path(std::filesystem::weakly_canonical(work_app / "main").string());

  Repository* const second = registry.add_repositories();
  second->set_root_path(std::filesystem::weakly_canonical(personal_app).string());
  second->add_worktrees()->set_path(
      std::filesystem::weakly_canonical(personal_app / "main").string());

  Repository* const third = registry.add_repositories();
  third->set_root_path(std::filesystem::weakly_canonical(unique_repo).string());
  third->add_worktrees()->set_path(
      std::filesystem::weakly_canonical(unique_repo / "main").string());

  WorktreeDisplayIndex const index = WorktreeDisplayIndex::build(
      registry, {
                    {std::filesystem::weakly_canonical(work_app / "main"), "main"},
                    {std::filesystem::weakly_canonical(personal_app / "main"), "main"},
                    {std::filesystem::weakly_canonical(unique_repo / "main"), "main"},
                });

  EXPECT_EQ(index.format_worktree_label(work_app / "main"), "work/app:main");
  EXPECT_EQ(index.format_worktree_label(personal_app / "main"), "personal/app:main");
  EXPECT_EQ(index.format_worktree_label(unique_repo / "main"), "htfu:main");
  EXPECT_EQ(index.format_repository_picker_line(unique_repo),
            std::filesystem::weakly_canonical(unique_repo).string());
}

TEST(WorktreeDisplayNameTest, ExplicitNicknameWinsOverUnnamedBasenameCollision) {
  std::filesystem::path const root = required_environment_path("TEST_TMPDIR") / "display-nick-wins";
  std::filesystem::remove_all(root);
  std::filesystem::path const nicknamed = root / "alpha" / "editor";
  std::filesystem::path const unnamed = root / "beta" / "app";
  std::filesystem::create_directories(nicknamed / "main");
  std::filesystem::create_directories(unnamed / "main");

  WorktreeRegistry registry = WorktreeRegistryStore::empty_registry();
  Repository* const first = registry.add_repositories();
  first->set_root_path(std::filesystem::weakly_canonical(nicknamed).string());
  first->set_nickname("app");
  first->add_worktrees()->set_path(std::filesystem::weakly_canonical(nicknamed / "main").string());

  Repository* const second = registry.add_repositories();
  second->set_root_path(std::filesystem::weakly_canonical(unnamed).string());
  second->add_worktrees()->set_path(std::filesystem::weakly_canonical(unnamed / "main").string());

  WorktreeDisplayIndex const index = WorktreeDisplayIndex::build(registry);

  EXPECT_EQ(index.format_repository_name(nicknamed), "app");
  EXPECT_EQ(index.format_repository_name(unnamed), "beta/app");
}

}  // namespace
