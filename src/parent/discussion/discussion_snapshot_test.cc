#include "src/parent/discussion/discussion_snapshot.h"

#include <gtest/gtest.h>
#include <sys/stat.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "src/process/command_runner.h"
#include "src/process/standard_output_mode.h"

namespace moe::parent {
namespace {

std::filesystem::path unique_temp_repo(std::string const& name) {
  char const* const tmp = std::getenv("TEST_TMPDIR");
  std::filesystem::path const base = (tmp != nullptr && tmp[0] != '\0')
                                         ? std::filesystem::path(tmp)
                                         : std::filesystem::temp_directory_path();
  std::filesystem::path const dir = base / ("moe_snapshot_test_" + name);
  std::error_code ignored;
  std::filesystem::remove_all(dir, ignored);
  std::filesystem::create_directories(dir);
  return dir;
}

void run_git_ok(std::filesystem::path const& repo, std::vector<std::string> const& args) {
  std::vector<std::string> cmd = {"git", "-C", repo.string()};
  cmd.insert(cmd.end(), args.begin(), args.end());
  process::CommandResult const result =
      process::run_command(cmd, process::StandardOutputMode::CAPTURE);
  ASSERT_TRUE(result.exit_status.succeeded())
      << "git command failed: " << (args.empty() ? "" : args.front());
}

void write_text_file(std::filesystem::path const& path, std::string const& contents) {
  std::filesystem::create_directories(path.parent_path());
  std::ofstream out(path, std::ios::binary);
  ASSERT_TRUE(out.is_open());
  out.write(contents.data(), static_cast<std::streamsize>(contents.size()));
  ASSERT_TRUE(out.good());
}

void init_repo_with_initial_commit(std::filesystem::path const& repo) {
  run_git_ok(repo, {"init", "-b", "main"});
  run_git_ok(repo, {"config", "user.email", "test@example.com"});
  run_git_ok(repo, {"config", "user.name", "Test User"});
  write_text_file(repo / "keep.txt", "line1\nline2\n");
  write_text_file(repo / "remove_me.txt", "goodbye\n");
  write_text_file(repo / "rename_src.txt", "rename payload\n");
  write_text_file(repo / "script.sh", "#!/bin/sh\necho hi\n");
  run_git_ok(repo, {"add", "."});
  run_git_ok(repo, {"commit", "-m", "Initial commit"});
}

TEST(DiscussionSnapshotTest, CapturesCommittedStagedUnstagedDeletesRenamesModesAndUntracked) {
  std::filesystem::path const repo = unique_temp_repo("full_changes");
  init_repo_with_initial_commit(repo);

  std::optional<std::string> const start_commit = capture_git_head_commit(repo);
  if (!start_commit.has_value()) {
    FAIL() << "expected initial HEAD commit";
    return;
  }

  // 1. Committed change (rename + delete + mode change).
  run_git_ok(repo, {"mv", "rename_src.txt", "rename_dst.txt"});
  run_git_ok(repo, {"rm", "remove_me.txt"});
  ASSERT_EQ(::chmod((repo / "script.sh").c_str(), 0755), 0);
  run_git_ok(repo, {"add", "script.sh"});
  run_git_ok(repo, {"commit", "-m", "Implementer commit"});

  // 2. Staged change.
  write_text_file(repo / "staged.txt", "staged content\n");
  run_git_ok(repo, {"add", "staged.txt"});

  // 3. Unstaged change.
  write_text_file(repo / "keep.txt", "line1\nline2 edited\n");

  // 4. Safe untracked text file.
  write_text_file(repo / "notes.txt", "hello untracked\n");

  DiscussionSnapshotCaptureResult const first =
      capture_discussion_snapshot(DiscussionSnapshotRequest{
          .workspace_path = repo,
          .implementer_start_commit = start_commit,
      });
  ASSERT_FALSE(first.error.has_value()) << first.error.value_or("");
  if (!first.snapshot.has_value()) {
    FAIL() << "expected snapshot";
    return;
  }
  DiscussionSnapshot const& snap = *first.snapshot;

  EXPECT_EQ(snap.base_commit, *start_commit);
  EXPECT_NE(snap.head_commit, *start_commit);
  EXPECT_TRUE(snap.has_changes);
  EXPECT_FALSE(snap.incomplete);
  EXPECT_NE(snap.base_to_head_patch.find("rename from rename_src.txt"), std::string::npos);
  EXPECT_NE(snap.base_to_head_patch.find("rename to rename_dst.txt"), std::string::npos);
  EXPECT_NE(snap.base_to_head_patch.find("remove_me.txt"), std::string::npos);
  EXPECT_NE(snap.base_to_head_patch.find("new mode 100755"), std::string::npos);
  EXPECT_NE(snap.staged_patch.find("staged content"), std::string::npos);
  EXPECT_NE(snap.unstaged_patch.find("line2 edited"), std::string::npos);
  ASSERT_EQ(snap.untracked_files.size(), 1U);
  EXPECT_EQ(snap.untracked_files[0].relative_path, "notes.txt");
  EXPECT_EQ(snap.untracked_files[0].contents, "hello untracked\n");

  // Deterministic fingerprint when nothing changes.
  DiscussionSnapshotCaptureResult const second =
      capture_discussion_snapshot(DiscussionSnapshotRequest{
          .workspace_path = repo,
          .implementer_start_commit = start_commit,
      });
  if (!second.snapshot.has_value()) {
    FAIL() << "expected second snapshot";
    return;
  }
  EXPECT_EQ(second.snapshot->fingerprint, snap.fingerprint);

  // Single-byte edit immediately invalidates fingerprint.
  write_text_file(repo / "notes.txt", "hello untracked!\n");
  DiscussionSnapshotCaptureResult const third =
      capture_discussion_snapshot(DiscussionSnapshotRequest{
          .workspace_path = repo,
          .implementer_start_commit = start_commit,
      });
  if (!third.snapshot.has_value()) {
    FAIL() << "expected third snapshot";
    return;
  }
  EXPECT_NE(third.snapshot->fingerprint, snap.fingerprint);
}

TEST(DiscussionSnapshotTest, FlagsIncompleteAndExcludesSensitiveBinaryOversizedAndSymlinks) {
  std::filesystem::path const repo = unique_temp_repo("incomplete_guards");
  init_repo_with_initial_commit(repo);

  // Sensitive file (.env) must NEVER be read into untracked_files.
  write_text_file(repo / ".env", "API_SECRET=super-secret-value\n");
  // Binary untracked file.
  write_text_file(repo / "blob.bin", std::string("abc\0def", 7U));
  // Oversized untracked file (>32 KiB).
  write_text_file(repo / "huge.txt", std::string(MAX_SNAPSHOT_UNTRACKED_FILE_BYTES + 128U, 'x'));
  // Symlink untracked file.
  std::filesystem::create_symlink(repo / "keep.txt", repo / "link.txt");
  // Safe untracked file alongside hazards.
  write_text_file(repo / "safe.txt", "ok\n");

  DiscussionSnapshotCaptureResult const res =
      capture_discussion_snapshot(DiscussionSnapshotRequest{.workspace_path = repo});
  ASSERT_FALSE(res.error.has_value()) << res.error.value_or("");
  if (!res.snapshot.has_value()) {
    FAIL() << "expected snapshot with incomplete guards";
    return;
  }
  DiscussionSnapshot const& snap = *res.snapshot;

  EXPECT_TRUE(snap.incomplete);
  ASSERT_EQ(snap.untracked_files.size(), 1U);
  EXPECT_EQ(snap.untracked_files[0].relative_path, "safe.txt");
  for (CapturedUntrackedFile const& file : snap.untracked_files) {
    EXPECT_EQ(file.contents.find("super-secret-value"), std::string::npos);
  }
  EXPECT_GE(snap.incomplete_reasons.size(), 4U);
}

TEST(DiscussionSnapshotTest, ResolvesMergeBaseAndExplicitBaseAndFlagsBinaryDiffs) {
  std::filesystem::path const repo = unique_temp_repo("merge_base_binary");
  init_repo_with_initial_commit(repo);
  std::optional<std::string> const main_commit = capture_git_head_commit(repo);
  if (!main_commit.has_value()) {
    FAIL() << "expected main commit";
    return;
  }

  run_git_ok(repo, {"checkout", "-b", "feat/review"});
  write_text_file(repo / "feature.txt", "v1\n");
  run_git_ok(repo, {"add", "feature.txt"});
  run_git_ok(repo, {"commit", "-m", "Add feature"});
  std::optional<std::string> const first_feat_commit = capture_git_head_commit(repo);
  if (!first_feat_commit.has_value()) {
    FAIL() << "expected first feature commit";
    return;
  }

  write_text_file(repo / "feature.txt", "v2\n");
  run_git_ok(repo, {"add", "feature.txt"});
  run_git_ok(repo, {"commit", "-m", "Refine feature"});

  // Without explicit/start base, defaults to merge-base with main.
  DiscussionSnapshotCaptureResult const merged =
      capture_discussion_snapshot(DiscussionSnapshotRequest{.workspace_path = repo});
  if (!merged.snapshot.has_value()) {
    FAIL() << "expected merged snapshot";
    return;
  }
  EXPECT_EQ(merged.snapshot->base_commit, *main_commit);
  EXPECT_NE(merged.snapshot->base_to_head_patch.find("+v2"), std::string::npos);

  // Explicit base overrides merge-base.
  DiscussionSnapshotCaptureResult const explicit_res =
      capture_discussion_snapshot(DiscussionSnapshotRequest{
          .workspace_path = repo,
          .explicit_base_commit = first_feat_commit,
      });
  if (!explicit_res.snapshot.has_value()) {
    FAIL() << "expected explicit-base snapshot";
    return;
  }
  EXPECT_EQ(explicit_res.snapshot->base_commit, *first_feat_commit);
  EXPECT_NE(explicit_res.snapshot->base_to_head_patch.find("-v1"), std::string::npos);
  EXPECT_NE(explicit_res.snapshot->base_to_head_patch.find("+v2"), std::string::npos);

  // Committed binary change marks snapshot incomplete.
  write_text_file(repo / "img.bin", std::string("\x89PNG\r\n\x1a\n\0\0\0", 11U));
  run_git_ok(repo, {"add", "img.bin"});
  run_git_ok(repo, {"commit", "-m", "Add binary"});
  DiscussionSnapshotCaptureResult const bin_res =
      capture_discussion_snapshot(DiscussionSnapshotRequest{.workspace_path = repo});
  if (!bin_res.snapshot.has_value()) {
    FAIL() << "expected binary snapshot";
    return;
  }
  EXPECT_TRUE(bin_res.snapshot->incomplete);
}

TEST(DiscussionSnapshotTest, RejectsNonGitDirectory) {
  std::filesystem::path const dir = unique_temp_repo("non_git");
  write_text_file(dir / "plain.txt", "hello\n");
  DiscussionSnapshotCaptureResult const res =
      capture_discussion_snapshot(DiscussionSnapshotRequest{.workspace_path = dir});
  EXPECT_FALSE(res.snapshot.has_value());
  EXPECT_TRUE(res.error.has_value());
}

}  // namespace
}  // namespace moe::parent
