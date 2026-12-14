#include "src/parent/agent/agent_repo_permissions.h"

#include <gtest/gtest.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string>

#include "google/protobuf/json/json.h"
#include "google/protobuf/struct.pb.h"
#include "src/parent/test/support/environment_guard.h"
#include "src/parent/test/support/test_paths.h"

namespace moe::parent {
namespace {

template <typename T>
T require_value(std::optional<T> const& value) {
  if (!value.has_value()) {
    throw std::logic_error("expected optional to have a value");
  }
  return *value;
}

void write_text_file(std::filesystem::path const& path, std::string_view const content) {
  std::filesystem::create_directories(path.parent_path());
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  ASSERT_TRUE(out.is_open());
  out.write(content.data(), static_cast<std::streamsize>(content.size()));
  ASSERT_TRUE(out.good());
}

std::string read_text_file(std::filesystem::path const& path) {
  std::ifstream in(path, std::ios::binary);
  EXPECT_TRUE(in.is_open());
  return {(std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()};
}

TEST(AgentRepoPermissionsTest, ResolvesBareRootWorktreesNestedSubdirsAndFakeGitFixtures) {
  std::filesystem::path const base =
      test_support::required_environment_path("TEST_TMPDIR") / "repo-perms-bare";
  std::filesystem::remove_all(base);

  // Real bare-root worktree layout with gitdir + commondir pointers.
  std::filesystem::path const repo = base / "my-repo";
  std::filesystem::path const wt_a = repo / "feat-a";
  std::filesystem::path const nested = wt_a / "src" / "deep";
  std::filesystem::create_directories(repo / ".bare" / "worktrees" / "feat-a");
  std::filesystem::create_directories(nested);
  write_text_file(repo / ".git", "gitdir: ./.bare\n");
  write_text_file(repo / ".bare" / "worktrees" / "feat-a" / "commondir", "../..\n");
  write_text_file(wt_a / ".git", "gitdir: ../.bare/worktrees/feat-a\n");

  std::filesystem::path const canonical_repo = std::filesystem::weakly_canonical(repo);
  std::filesystem::path const canonical_wt_a = std::filesystem::weakly_canonical(wt_a);

  AgentRepositoryScope const wt_scope = require_value(resolve_agent_repository_scope(wt_a));
  EXPECT_EQ(wt_scope.repository_root, canonical_repo);
  EXPECT_EQ(wt_scope.worktree_root, canonical_wt_a);
  EXPECT_TRUE(wt_scope.has_bare_ancestor_marker);

  AgentRepositoryScope const nested_scope = require_value(resolve_agent_repository_scope(nested));
  EXPECT_EQ(nested_scope, wt_scope);

  AgentRepositoryScope const root_scope = require_value(resolve_agent_repository_scope(repo));
  EXPECT_EQ(root_scope.repository_root, canonical_repo);
  EXPECT_EQ(root_scope.worktree_root, canonical_repo);
  EXPECT_TRUE(root_scope.has_bare_ancestor_marker);

  // Fake-git test fixture layout: empty .git file inside sibling of .bare.
  std::filesystem::path const fake_repo = base / "fake-repo";
  std::filesystem::path const fake_wt = fake_repo / "main";
  std::filesystem::create_directories(fake_repo / ".bare");
  std::filesystem::create_directories(fake_wt);
  write_text_file(fake_repo / ".git", "gitdir: ./.bare\n");
  write_text_file(fake_wt / ".git", "");

  AgentRepositoryScope const fake_scope = require_value(resolve_agent_repository_scope(fake_wt));
  EXPECT_EQ(fake_scope.repository_root, std::filesystem::weakly_canonical(fake_repo));
  EXPECT_EQ(fake_scope.worktree_root, std::filesystem::weakly_canonical(fake_wt));
  EXPECT_TRUE(fake_scope.has_bare_ancestor_marker);
}

TEST(AgentRepoPermissionsTest, HandlesExternalStandardLinkedAndNonGitPaths) {
  std::filesystem::path const base =
      test_support::required_environment_path("TEST_TMPDIR") / "repo-perms-variants";
  std::filesystem::remove_all(base);

  // External worktree pointing into a .bare repo located outside its ancestor chain.
  std::filesystem::path const bare_repo = base / "bare-repo";
  std::filesystem::path const external_wt = base / "external-wt";
  std::filesystem::create_directories(bare_repo / ".bare" / "worktrees" / "ext");
  std::filesystem::create_directories(external_wt);
  write_text_file(bare_repo / ".bare" / "worktrees" / "ext" / "commondir", "../..\n");
  write_text_file(external_wt / ".git",
                  "gitdir: " + (bare_repo / ".bare" / "worktrees" / "ext").string() + "\n");

  AgentRepositoryScope const ext_scope = require_value(resolve_agent_repository_scope(external_wt));
  EXPECT_EQ(ext_scope.repository_root, std::filesystem::weakly_canonical(bare_repo));
  EXPECT_EQ(ext_scope.worktree_root, std::filesystem::weakly_canonical(external_wt));
  EXPECT_FALSE(ext_scope.has_bare_ancestor_marker);

  // Standard non-bare repo and a linked worktree outside it.
  std::filesystem::path const std_repo = base / "std-repo";
  std::filesystem::path const linked_wt = base / "linked-wt";
  std::filesystem::create_directories(std_repo / ".git" / "worktrees" / "linked");
  std::filesystem::create_directories(linked_wt);
  write_text_file(std_repo / ".git" / "HEAD", "ref: refs/heads/main\n");
  write_text_file(std_repo / ".git" / "worktrees" / "linked" / "commondir", "../..\n");
  write_text_file(linked_wt / ".git",
                  "gitdir: " + (std_repo / ".git" / "worktrees" / "linked").string() + "\n");

  AgentRepositoryScope const std_scope = require_value(resolve_agent_repository_scope(std_repo));
  EXPECT_EQ(std_scope.repository_root, std::filesystem::weakly_canonical(std_repo));
  EXPECT_EQ(std_scope.worktree_root, std::filesystem::weakly_canonical(std_repo));
  EXPECT_FALSE(std_scope.has_bare_ancestor_marker);

  AgentRepositoryScope const linked_scope =
      require_value(resolve_agent_repository_scope(linked_wt));
  EXPECT_EQ(linked_scope.repository_root, std::filesystem::weakly_canonical(std_repo));
  EXPECT_EQ(linked_scope.worktree_root, std::filesystem::weakly_canonical(linked_wt));
  EXPECT_FALSE(linked_scope.has_bare_ancestor_marker);

  // Stray empty .git directory (missing HEAD) must not be treated as a git repository.
  std::filesystem::path const stray_dir = base / "stray-home";
  std::filesystem::create_directories(stray_dir / ".git");
  std::filesystem::create_directories(stray_dir / "nested");
  EXPECT_FALSE(resolve_agent_repository_scope(stray_dir).has_value());
  EXPECT_FALSE(resolve_agent_repository_scope(stray_dir / "nested").has_value());

  // Non-git directory, empty path, and missing path return nullopt.
  std::filesystem::path const plain_dir = base / "plain-dir";
  std::filesystem::create_directories(plain_dir);
  EXPECT_FALSE(resolve_agent_repository_scope(plain_dir).has_value());
  EXPECT_FALSE(resolve_agent_repository_scope({}).has_value());
  EXPECT_FALSE(resolve_agent_repository_scope(base / "does-not-exist").has_value());
}

TEST(AgentRepoPermissionsTest, CreatesDeterministicAntigravityProjectWithoutOverwritingExisting) {
  std::filesystem::path const base =
      test_support::required_environment_path("TEST_TMPDIR") / "repo-perms-agy";
  std::filesystem::remove_all(base);

  std::filesystem::path const projects_dir = base / "agy-projects";
  std::filesystem::path const repo_one = base / "dir-a" / "My_App!";
  std::filesystem::path const repo_two = base / "dir-b" / "My_App!";
  std::filesystem::create_directories(repo_one);
  std::filesystem::create_directories(repo_two);

  std::string const id_one = require_value(ensure_antigravity_repo_project(repo_one, projects_dir));
  EXPECT_TRUE(id_one.starts_with("moe-my-app-"));
  EXPECT_EQ(id_one, antigravity_repo_project_id(repo_one));

  std::filesystem::path const json_path = projects_dir / (id_one + ".json");
  ASSERT_TRUE(std::filesystem::is_regular_file(json_path));
  google::protobuf::Struct parsed;
  ASSERT_TRUE(google::protobuf::json::JsonStringToMessage(read_text_file(json_path), &parsed).ok());
  EXPECT_EQ(parsed.fields().at("id").string_value(), id_one);
  EXPECT_EQ(parsed.fields().at("name").string_value(), "My_App!");
  ASSERT_TRUE(parsed.fields().contains("projectResources"));
  EXPECT_EQ(parsed.fields().at("projectResources").kind_case(),
            google::protobuf::Value::kStructValue);

  // User-saved permission grants in the project JSON must never be overwritten.
  std::string const customized =
      R"json({"id":")json" + id_one +
      R"json(","name":"My_App!","projectResources":{},"permissionGrants":{"allow":["command(git push origin *)"]}})json" +
      "\n";
  write_text_file(json_path, customized);

  std::string const id_one_repeat =
      require_value(ensure_antigravity_repo_project(repo_one, projects_dir));
  EXPECT_EQ(id_one_repeat, id_one);
  EXPECT_EQ(read_text_file(json_path), customized);

  // Distinct paths sharing a basename receive collision-free IDs.
  std::string const id_two = require_value(ensure_antigravity_repo_project(repo_two, projects_dir));
  EXPECT_NE(id_two, id_one);

  // MOE_AGY_PROJECTS_DIR environment override works when no explicit override argument is passed.
  test_support::EnvironmentGuard const env_guard("MOE_AGY_PROJECTS_DIR");
  std::filesystem::path const env_projects_dir = base / "env-agy-projects";
  static_cast<void>(::setenv("MOE_AGY_PROJECTS_DIR", env_projects_dir.c_str(), 1));
  std::string const id_via_env = require_value(ensure_antigravity_repo_project(repo_one));
  EXPECT_EQ(id_via_env, id_one);
  EXPECT_TRUE(std::filesystem::is_regular_file(env_projects_dir / (id_one + ".json")));
}

TEST(AgentRepoPermissionsTest, LoadsAndMergesClaudeRepoPermissionsGracefully) {
  std::filesystem::path const base =
      test_support::required_environment_path("TEST_TMPDIR") / "repo-perms-claude";
  std::filesystem::remove_all(base);

  std::filesystem::path const repo = base / "repo";
  std::filesystem::path const wt = repo / "feat-x";
  std::filesystem::create_directories(wt);

  AgentRepositoryScope const worktree_scope{
      .repository_root = repo,
      .worktree_root = wt,
      .has_bare_ancestor_marker = true,
  };

  // No .claude directory -> nullopt.
  EXPECT_FALSE(load_claude_repo_permissions_json(worktree_scope).has_value());

  // Shared settings.json + local settings.local.json merge allow lists (deduped) and override
  // scalars.
  write_text_file(
      repo / ".claude" / "settings.json",
      R"json({"permissions":{"allow":["Bash(bazel *)","Read(*)"],"defaultMode":"default"}})json");
  write_text_file(
      repo / ".claude" / "settings.local.json",
      R"json({"permissions":{"allow":["Bash(bazel *)","Bash(git push origin *)"],"deny":["Read(.env)"],"defaultMode":"acceptEdits"}})json");

  std::string const merged = require_value(load_claude_repo_permissions_json(worktree_scope));
  google::protobuf::Struct parsed;
  ASSERT_TRUE(google::protobuf::json::JsonStringToMessage(merged, &parsed).ok());
  EXPECT_EQ(parsed.fields().at("defaultMode").string_value(), "acceptEdits");
  auto const& allow = parsed.fields().at("allow").list_value();
  ASSERT_EQ(allow.values_size(), 3);
  EXPECT_EQ(allow.values(0).string_value(), "Bash(bazel *)");
  EXPECT_EQ(allow.values(1).string_value(), "Read(*)");
  EXPECT_EQ(allow.values(2).string_value(), "Bash(git push origin *)");
  auto const& deny = parsed.fields().at("deny").list_value();
  ASSERT_EQ(deny.values_size(), 1);
  EXPECT_EQ(deny.values(0).string_value(), "Read(.env)");

  // Standard non-bare repo main tree skips redundant injection.
  AgentRepositoryScope const main_scope{
      .repository_root = repo,
      .worktree_root = repo,
      .has_bare_ancestor_marker = false,
  };
  EXPECT_FALSE(load_claude_repo_permissions_json(main_scope).has_value());

  // Malformed settings.json does not block loading valid settings.local.json.
  write_text_file(repo / ".claude" / "settings.json", "{not valid json");
  std::string const fallback = require_value(load_claude_repo_permissions_json(worktree_scope));
  EXPECT_NE(fallback.find("Bash(git push origin *)"), std::string::npos);

  // Malformed settings.local.json too -> gracefully returns nullopt.
  write_text_file(repo / ".claude" / "settings.local.json", "{also broken");
  EXPECT_FALSE(load_claude_repo_permissions_json(worktree_scope).has_value());
}

}  // namespace
}  // namespace moe::parent
