#include "src/parent/worktree/removal/worktree_remover.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>

#include "gtest/gtest.h"
#include "src/parent/test/support/environment_guard.h"
#include "src/parent/test/support/test_paths.h"
#include "src/parent/worktree/registry/worktree_registry_store.h"

namespace {

using moe::parent::test_support::EnvironmentGuard;
using moe::parent::test_support::required_environment_path;
using moe::parent::test_support::runfile_path;

struct TestState {
  std::filesystem::path root;
  std::filesystem::path repository;
  std::filesystem::path worktree;
  std::filesystem::path registry_path;
};

TestState create_state(std::string const& name, bool const create_worktree = true) {
  std::filesystem::path const root = required_environment_path("TEST_TMPDIR") / name;
  std::filesystem::remove_all(root);
  std::filesystem::path const repository = root / "repository";
  std::filesystem::path const worktree = repository / "topic";
  std::filesystem::create_directories(repository / ".bare");
  if (create_worktree) {
    std::filesystem::create_directories(worktree);
    std::ofstream(worktree / ".git") << "gitdir: ../.bare/worktrees/topic\n";
  }

  std::filesystem::path const registry_path = root / "state" / "worktrees.pb";
  moe::parent::persistence::WorktreeRegistry registry =
      moe::parent::WorktreeRegistryStore::empty_registry();
  moe::parent::persistence::Repository* const entry = registry.add_repositories();
  entry->set_root_path(std::filesystem::weakly_canonical(repository).string());
  entry->add_worktrees()->set_path(std::filesystem::weakly_canonical(worktree).string());
  moe::parent::WorktreeRegistryStore(registry_path).save(registry);
  return {
      .root = root,
      .repository = std::filesystem::weakly_canonical(repository),
      .worktree = std::filesystem::weakly_canonical(worktree),
      .registry_path = registry_path,
  };
}

std::string porcelain(TestState const& state, bool const include_worktree) {
  std::string result = "worktree " + (state.repository / ".bare").string() + "\nHEAD 111\nbare\n\n";
  if (include_worktree) {
    result += "worktree " + state.worktree.string() + "\nHEAD 222\nbranch refs/heads/topic\n\n";
  }
  return result;
}

std::string read_file(std::filesystem::path const& path) {
  std::ifstream input(path);
  return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

void configure_list(std::string const& value) {
  ASSERT_EQ(::setenv("MOE_FAKE_GIT_WORKTREE_LIST", value.c_str(), 1), 0);
}

moe::parent::WorktreeRemover remover() {
  return moe::parent::WorktreeRemover(runfile_path("test/fixtures/fake_git").string());
}

moe::parent::WorktreeRemovalRequest removal_request(TestState const& state) {
  return {
      .registry_path = state.registry_path,
      .worktree_path = state.worktree,
      .protected_worktree_path = state.root / "protected-worktree",
  };
}

class WorktreeRemoverTest : public testing::Test {
 protected:
  WorktreeRemoverTest()
      : list_guard("MOE_FAKE_GIT_WORKTREE_LIST"),
        after_prune_guard("MOE_FAKE_GIT_WORKTREE_LIST_AFTER_PRUNE"),
        fail_guard("MOE_FAKE_GIT_FAIL_OPERATION"),
        prune_marker_guard("MOE_FAKE_GIT_PRUNE_MARKER"),
        log_guard("MOE_FAKE_GIT_LOG") {
    static_cast<void>(::unsetenv("MOE_FAKE_GIT_WORKTREE_LIST"));
    static_cast<void>(::unsetenv("MOE_FAKE_GIT_WORKTREE_LIST_AFTER_PRUNE"));
    static_cast<void>(::unsetenv("MOE_FAKE_GIT_FAIL_OPERATION"));
    static_cast<void>(::unsetenv("MOE_FAKE_GIT_PRUNE_MARKER"));
    static_cast<void>(::unsetenv("MOE_FAKE_GIT_LOG"));
  }

 private:
  EnvironmentGuard list_guard;
  EnvironmentGuard after_prune_guard;
  EnvironmentGuard fail_guard;
  EnvironmentGuard prune_marker_guard;
  EnvironmentGuard log_guard;
};

TEST_F(WorktreeRemoverTest, PurgesGitWorktreeDeletesBranchAndUnregistersIt) {
  TestState const state = create_state("remove-live");
  configure_list(porcelain(state, true));
  std::filesystem::path const git_log = state.root / "git.log";
  ASSERT_EQ(::setenv("MOE_FAKE_GIT_LOG", git_log.c_str(), 1), 0);

  remover().remove(removal_request(state));

  EXPECT_FALSE(std::filesystem::exists(state.worktree));
  moe::parent::persistence::WorktreeRegistry const registry =
      moe::parent::WorktreeRegistryStore(state.registry_path).load();
  ASSERT_EQ(registry.repositories_size(), 1);
  EXPECT_EQ(registry.repositories(0).worktrees_size(), 0);
  std::string const invocations = read_file(git_log);
  std::size_t const remove_position = invocations.find(R"("worktree", "remove")");
  std::size_t const branch_position =
      invocations.find(R"("branch", "--delete", "--force", "--", "topic")");
  ASSERT_NE(remove_position, std::string::npos);
  ASSERT_NE(branch_position, std::string::npos);
  EXPECT_LT(remove_position, branch_position);
}

TEST_F(WorktreeRemoverTest, SilentlyUnregistersWorktreeAlreadyAbsentFromGit) {
  TestState const state = create_state("remove-already-purged");
  configure_list(porcelain(state, false));

  remover().remove(removal_request(state));

  EXPECT_TRUE(std::filesystem::exists(state.worktree));
  EXPECT_EQ(moe::parent::WorktreeRegistryStore(state.registry_path)
                .load()
                .repositories(0)
                .worktrees_size(),
            0);
}

TEST_F(WorktreeRemoverTest, PrunesMissingWorktreeWhenRemoveCannotFindItsDirectory) {
  TestState const state = create_state("remove-missing", false);
  std::filesystem::path const marker = state.root / "pruned";
  configure_list(porcelain(state, true));
  std::string const after_prune = porcelain(state, false);
  ASSERT_EQ(::setenv("MOE_FAKE_GIT_WORKTREE_LIST_AFTER_PRUNE", after_prune.c_str(), 1), 0);
  ASSERT_EQ(::setenv("MOE_FAKE_GIT_FAIL_OPERATION", "worktree-remove", 1), 0);
  ASSERT_EQ(::setenv("MOE_FAKE_GIT_PRUNE_MARKER", marker.c_str(), 1), 0);

  remover().remove(removal_request(state));

  EXPECT_TRUE(std::filesystem::exists(marker));
  EXPECT_EQ(moe::parent::WorktreeRegistryStore(state.registry_path)
                .load()
                .repositories(0)
                .worktrees_size(),
            0);
}

TEST_F(WorktreeRemoverTest, PreservesRegistryWhenGitStillOwnsWorktreeAfterFailure) {
  TestState const state = create_state("remove-git-failure");
  configure_list(porcelain(state, true));
  ASSERT_EQ(::setenv("MOE_FAKE_GIT_FAIL_OPERATION", "worktree-remove", 1), 0);

  EXPECT_THROW(remover().remove(removal_request(state)), std::runtime_error);

  EXPECT_TRUE(std::filesystem::exists(state.worktree));
  EXPECT_EQ(moe::parent::WorktreeRegistryStore(state.registry_path)
                .load()
                .repositories(0)
                .worktrees_size(),
            1);
}

TEST_F(WorktreeRemoverTest, ReportsBranchDeletionFailureAfterPurgingWorktree) {
  TestState const state = create_state("remove-branch-failure");
  configure_list(porcelain(state, true));
  ASSERT_EQ(::setenv("MOE_FAKE_GIT_FAIL_OPERATION", "branch", 1), 0);

  try {
    remover().remove(removal_request(state));
    FAIL() << "branch deletion failure did not fail worktree removal";
  } catch (std::runtime_error const& error) {
    EXPECT_NE(std::string(error.what()).find("worktree was purged but git branch delete failed"),
              std::string::npos);
  }

  EXPECT_FALSE(std::filesystem::exists(state.worktree));
  EXPECT_EQ(moe::parent::WorktreeRegistryStore(state.registry_path)
                .load()
                .repositories(0)
                .worktrees_size(),
            0);
}

TEST_F(WorktreeRemoverTest, SkipsDeletingDefaultBranchWhenRemovingDefaultBranchWorktree) {
  TestState const state = create_state("remove-default-branch");
  EnvironmentGuard const default_branch_guard("MOE_FAKE_GIT_DEFAULT_BRANCH");
  ASSERT_EQ(::setenv("MOE_FAKE_GIT_DEFAULT_BRANCH", "refs/heads/topic", 1), 0);
  configure_list(porcelain(state, true));
  std::filesystem::path const git_log = state.root / "git.log";
  ASSERT_EQ(::setenv("MOE_FAKE_GIT_LOG", git_log.c_str(), 1), 0);
  ASSERT_EQ(::setenv("MOE_FAKE_GIT_FAIL_OPERATION", "branch", 1), 0);

  remover().remove(removal_request(state));

  EXPECT_FALSE(std::filesystem::exists(state.worktree));
  EXPECT_EQ(moe::parent::WorktreeRegistryStore(state.registry_path)
                .load()
                .repositories(0)
                .worktrees_size(),
            0);
  std::string const invocations = read_file(git_log);
  EXPECT_EQ(invocations.find(R"("branch", "--delete")"), std::string::npos);
}

TEST_F(WorktreeRemoverTest, FailedAtomicSaveLeavesPreviousRegistryReadable) {
  TestState const state = create_state("remove-save-failure");
  configure_list(porcelain(state, true));
  std::filesystem::permissions(
      state.registry_path.parent_path(),
      std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec);

  EXPECT_THROW(remover().remove(removal_request(state)), std::runtime_error);

  std::filesystem::permissions(state.registry_path.parent_path(),
                               std::filesystem::perms::owner_all);
  EXPECT_EQ(moe::parent::WorktreeRegistryStore(state.registry_path)
                .load()
                .repositories(0)
                .worktrees_size(),
            1);
}

TEST_F(WorktreeRemoverTest, RejectsProtectedWorktreeBeforeChangingGitOrRegistry) {
  TestState const state = create_state("remove-protected");
  configure_list(porcelain(state, true));

  try {
    remover().remove({
        .registry_path = state.registry_path,
        .worktree_path = state.worktree,
        .protected_worktree_path = state.worktree,
    });
    FAIL() << "protected worktree removal did not fail";
  } catch (std::runtime_error const& error) {
    EXPECT_NE(std::string(error.what()).find("protected worktree runs my-opiniated-editor"),
              std::string::npos);
  }

  EXPECT_TRUE(std::filesystem::exists(state.worktree));
  EXPECT_EQ(moe::parent::WorktreeRegistryStore(state.registry_path)
                .load()
                .repositories(0)
                .worktrees_size(),
            1);
}

}  // namespace
