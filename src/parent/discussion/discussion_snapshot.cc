#include "src/parent/discussion/discussion_snapshot.h"

#include <sys/stat.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "src/base/ascii_whitespace.h"
#include "src/base/sha256.h"
#include "src/process/command_result.h"
#include "src/process/command_runner.h"
#include "src/process/standard_output_mode.h"

namespace moe::parent {
namespace {

constexpr std::string_view GIT_EMPTY_TREE_HASH = "4b825dc642cb6eb9a060e54bf8d69288fbee4904";
constexpr std::string_view UNBORN_HEAD_LABEL = "(unborn)";

std::string resolve_git_executable(std::optional<std::string> const& override_exec) {
  if (override_exec.has_value() && !override_exec->empty()) {
    return *override_exec;
  }
  char const* const env_exec = std::getenv("MOE_GIT_EXECUTABLE");
  if (env_exec != nullptr && env_exec[0] != '\0') {
    return env_exec;
  }
  return "git";
}

struct GitRunOutcome {
  bool ok = false;
  std::string stdout_bytes;
};

GitRunOutcome run_git_capture(std::string const& git_exec,
                              std::filesystem::path const& workspace_path,
                              std::vector<std::string> const& args) {
  std::vector<std::string> command;
  command.reserve(args.size() + 5U);
  command.push_back(git_exec);
  command.emplace_back("--no-optional-locks");
  command.emplace_back("-c");
  command.emplace_back("core.quotepath=false");
  command.emplace_back("-C");
  command.push_back(workspace_path.string());
  for (std::string const& arg : args) {
    command.push_back(arg);
  }
  try {
    process::CommandResult result =
        process::run_command(command, process::StandardOutputMode::CAPTURE);
    return GitRunOutcome{
        .ok = result.exit_status.succeeded(),
        .stdout_bytes = std::move(result.standard_output),
    };
  } catch (...) {
    return GitRunOutcome{};
  }
}

std::optional<std::string> verify_git_commit(std::string const& git_exec,
                                             std::filesystem::path const& workspace_path,
                                             std::string_view const rev) {
  if (rev.empty()) {
    return std::nullopt;
  }
  GitRunOutcome const outcome =
      run_git_capture(git_exec, workspace_path,
                      {"rev-parse", "--verify", "--quiet", std::string(rev) + "^{commit}"});
  if (!outcome.ok) {
    return std::nullopt;
  }
  std::string trimmed = std::string(base::trim_ascii_whitespace(outcome.stdout_bytes));
  if (trimmed.empty()) {
    return std::nullopt;
  }
  return trimmed;
}

std::optional<std::string> resolve_merge_base(std::string const& git_exec,
                                              std::filesystem::path const& workspace_path,
                                              std::string_view const ref_name) {
  GitRunOutcome const outcome =
      run_git_capture(git_exec, workspace_path, {"merge-base", "HEAD", std::string(ref_name)});
  if (!outcome.ok) {
    return std::nullopt;
  }
  std::string trimmed = std::string(base::trim_ascii_whitespace(outcome.stdout_bytes));
  if (trimmed.empty()) {
    return std::nullopt;
  }
  return trimmed;
}

std::string lowercase_ascii(std::string_view const text) {
  std::string out;
  out.reserve(text.size());
  for (unsigned char const ch : text) {
    out.push_back(static_cast<char>(std::tolower(ch)));
  }
  return out;
}

bool looks_like_sensitive_untracked_file(std::string_view const relative_path) {
  std::filesystem::path const path(relative_path);
  std::string const filename = lowercase_ascii(path.filename().string());
  if (filename == ".env" || filename.starts_with(".env.")) {
    return true;
  }
  if (filename.ends_with(".pem") || filename.ends_with(".key") || filename.ends_with(".p12") ||
      filename.ends_with(".pfx") || filename.ends_with(".jks") || filename.ends_with(".keystore")) {
    return true;
  }
  if (filename.starts_with("id_rsa") || filename.starts_with("id_ed25519") ||
      filename.starts_with("id_ecdsa") || filename.starts_with("id_dsa")) {
    return true;
  }
  if (filename.find("credential") != std::string::npos ||
      filename.find("secret") != std::string::npos || filename == ".netrc" ||
      filename == ".npmrc" || filename == ".pypirc") {
    return true;
  }
  return false;
}

bool patch_mentions_binary_change(std::string_view const patch) {
  std::size_t pos = 0U;
  while (pos < patch.size()) {
    std::size_t const end = patch.find('\n', pos);
    std::string_view const line =
        end == std::string_view::npos ? patch.substr(pos) : patch.substr(pos, end - pos);
    if (line.starts_with("Binary files ") || line == "GIT binary patch") {
      return true;
    }
    if (end == std::string_view::npos) {
      break;
    }
    pos = end + 1U;
  }
  return false;
}

std::string bound_patch_and_flag(std::string_view const raw_patch, std::string_view const label,
                                 bool& incomplete, std::vector<std::string>& incomplete_reasons) {
  if (patch_mentions_binary_change(raw_patch)) {
    incomplete = true;
    incomplete_reasons.push_back("binary diff detected in " + std::string(label));
  }
  if (raw_patch.size() <= MAX_SNAPSHOT_PATCH_BYTES) {
    return std::string(raw_patch);
  }
  incomplete = true;
  incomplete_reasons.push_back(std::string(label) + " exceeded 256 KiB capture cap (" +
                               std::to_string(raw_patch.size()) + " bytes)");
  std::string truncated(raw_patch.substr(0U, MAX_SNAPSHOT_PATCH_BYTES));
  truncated.append("\n... [diff truncated]\n");
  return truncated;
}

std::vector<std::string> split_nul_delimited(std::string_view const bytes) {
  std::vector<std::string> items;
  std::size_t pos = 0U;
  while (pos < bytes.size()) {
    std::size_t const nul = bytes.find('\0', pos);
    std::size_t const len = (nul == std::string_view::npos) ? (bytes.size() - pos) : (nul - pos);
    if (len > 0U) {
      items.emplace_back(bytes.substr(pos, len));
    }
    if (nul == std::string_view::npos) {
      break;
    }
    pos = nul + 1U;
  }
  std::ranges::sort(items);
  return items;
}

void append_fingerprint_section(std::ostringstream& out, std::string_view const tag,
                                std::string_view const value) {
  out << tag << ':' << value.size() << '\n' << value << '\n';
}

}  // namespace

std::optional<std::string> capture_git_head_commit(
    std::filesystem::path const& workspace_path, std::optional<std::string> const& git_executable) {
  if (workspace_path.empty() || !workspace_path.is_absolute()) {
    return std::nullopt;
  }
  std::error_code ec;
  if (!std::filesystem::is_directory(workspace_path, ec) || ec != std::error_code{}) {
    return std::nullopt;
  }
  std::string const git_exec = resolve_git_executable(git_executable);
  return verify_git_commit(git_exec, workspace_path, "HEAD");
}

DiscussionSnapshotCaptureResult capture_discussion_snapshot(
    DiscussionSnapshotRequest const& request) {
  if (request.workspace_path.empty() || !request.workspace_path.is_absolute()) {
    return {.error = "snapshot workspace path must be an absolute directory"};
  }
  std::error_code ec;
  if (!std::filesystem::is_directory(request.workspace_path, ec) || ec != std::error_code{}) {
    return {.error =
                "snapshot workspace directory does not exist: " + request.workspace_path.string()};
  }

  std::string const git_exec = resolve_git_executable(request.git_executable);
  GitRunOutcome const worktree_check =
      run_git_capture(git_exec, request.workspace_path, {"rev-parse", "--is-inside-work-tree"});
  if (!worktree_check.ok || base::trim_ascii_whitespace(worktree_check.stdout_bytes) != "true") {
    return {.error = "workspace is not a git repository: " + request.workspace_path.string()};
  }

  std::optional<std::string> const resolved_head =
      verify_git_commit(git_exec, request.workspace_path, "HEAD");
  std::string const head_commit =
      resolved_head.has_value() ? *resolved_head : std::string(UNBORN_HEAD_LABEL);

  std::string base_commit;
  if (request.explicit_base_commit.has_value() && !request.explicit_base_commit->empty()) {
    std::optional<std::string> const verified =
        verify_git_commit(git_exec, request.workspace_path, *request.explicit_base_commit);
    if (!verified.has_value()) {
      return {.error = "explicit diff base commit could not be resolved: " +
                       *request.explicit_base_commit};
    }
    base_commit = *verified;
  } else if (request.implementer_start_commit.has_value() &&
             !request.implementer_start_commit->empty()) {
    if (std::optional<std::string> const verified =
            verify_git_commit(git_exec, request.workspace_path, *request.implementer_start_commit);
        verified.has_value()) {
      base_commit = *verified;
    }
  }

  if (base_commit.empty()) {
    if (resolved_head.has_value()) {
      static constexpr std::array<std::string_view, 4> DEFAULT_MAIN_REFS = {
          "main",
          "master",
          "origin/main",
          "origin/master",
      };
      for (std::string_view const ref_name : DEFAULT_MAIN_REFS) {
        if (std::optional<std::string> const merge_base =
                resolve_merge_base(git_exec, request.workspace_path, ref_name);
            merge_base.has_value() && *merge_base != *resolved_head) {
          base_commit = *merge_base;
          break;
        }
      }
      if (base_commit.empty()) {
        if (std::optional<std::string> const parent =
                verify_git_commit(git_exec, request.workspace_path, "HEAD~1");
            parent.has_value()) {
          base_commit = *parent;
        } else {
          base_commit = *resolved_head;
        }
      }
    } else {
      base_commit = std::string(GIT_EMPTY_TREE_HASH);
    }
  }

  GitRunOutcome const status_run =
      run_git_capture(git_exec, request.workspace_path, {"status", "--porcelain=v1", "-uall"});
  if (!status_run.ok) {
    return {.error = "failed to capture git status in workspace"};
  }
  std::string const status_summary = status_run.stdout_bytes;

  std::string raw_base_to_head;
  if (resolved_head.has_value() && base_commit != *resolved_head) {
    GitRunOutcome const base_diff =
        run_git_capture(git_exec, request.workspace_path,
                        {"diff", "--find-renames", "--no-ext-diff", "--full-index",
                         base_commit + ".." + *resolved_head});
    if (!base_diff.ok) {
      return {.error = "failed to capture base-to-HEAD git diff"};
    }
    raw_base_to_head = base_diff.stdout_bytes;
  }

  GitRunOutcome const staged_diff =
      run_git_capture(git_exec, request.workspace_path,
                      {"diff", "--cached", "--find-renames", "--no-ext-diff", "--full-index"});
  if (!staged_diff.ok) {
    return {.error = "failed to capture staged git diff"};
  }
  std::string const& raw_staged = staged_diff.stdout_bytes;

  GitRunOutcome const unstaged_diff =
      run_git_capture(git_exec, request.workspace_path,
                      {"diff", "--find-renames", "--no-ext-diff", "--full-index"});
  if (!unstaged_diff.ok) {
    return {.error = "failed to capture unstaged git diff"};
  }
  std::string const& raw_unstaged = unstaged_diff.stdout_bytes;

  GitRunOutcome const untracked_run = run_git_capture(
      git_exec, request.workspace_path, {"ls-files", "--others", "--exclude-standard", "-z"});
  if (!untracked_run.ok) {
    return {.error = "failed to enumerate untracked files"};
  }
  std::vector<std::string> const untracked_paths = split_nul_delimited(untracked_run.stdout_bytes);

  bool incomplete = false;
  std::vector<std::string> incomplete_reasons;
  std::string const bounded_base_to_head = bound_patch_and_flag(
      raw_base_to_head, "committed changes (base..HEAD)", incomplete, incomplete_reasons);
  std::string const bounded_staged =
      bound_patch_and_flag(raw_staged, "staged changes", incomplete, incomplete_reasons);
  std::string const bounded_unstaged =
      bound_patch_and_flag(raw_unstaged, "unstaged changes", incomplete, incomplete_reasons);

  std::vector<CapturedUntrackedFile> captured_untracked;
  std::size_t total_untracked_bytes = 0U;
  std::ostringstream skipped_untracked_meta;
  bool hit_untracked_limit = false;

  for (std::string const& rel : untracked_paths) {
    std::filesystem::path const full_path = request.workspace_path / rel;
    struct stat st{};
    if (::lstat(full_path.c_str(), &st) != 0) {
      incomplete = true;
      incomplete_reasons.push_back("unreadable untracked file: " + rel);
      skipped_untracked_meta << "stat_err:" << rel << ":" << errno << '\n';
      continue;
    }
    if (S_ISLNK(st.st_mode) || !S_ISREG(st.st_mode)) {
      incomplete = true;
      incomplete_reasons.push_back("skipped non-regular/symlink untracked file: " + rel);
      skipped_untracked_meta << "nonreg:" << rel << ":" << st.st_mode << ":" << st.st_size << ":"
                             << st.st_mtim.tv_sec << ":" << st.st_mtim.tv_nsec << '\n';
      continue;
    }
    if (looks_like_sensitive_untracked_file(rel)) {
      incomplete = true;
      incomplete_reasons.push_back("skipped sensitive untracked file: " + rel);
      skipped_untracked_meta << "sensitive:" << rel << ":" << st.st_size << ":" << st.st_mtim.tv_sec
                             << ":" << st.st_mtim.tv_nsec << '\n';
      continue;
    }
    auto const file_size = static_cast<std::size_t>(std::max<off_t>(0, st.st_size));
    if (file_size > MAX_SNAPSHOT_UNTRACKED_FILE_BYTES) {
      incomplete = true;
      incomplete_reasons.push_back("skipped oversized untracked file (>32 KiB): " + rel);
      skipped_untracked_meta << "oversized:" << rel << ":" << file_size << ":" << st.st_mtim.tv_sec
                             << ":" << st.st_mtim.tv_nsec << '\n';
      continue;
    }
    if (captured_untracked.size() >= MAX_SNAPSHOT_UNTRACKED_FILES ||
        total_untracked_bytes + file_size > MAX_SNAPSHOT_UNTRACKED_TOTAL_BYTES) {
      incomplete = true;
      if (!hit_untracked_limit) {
        incomplete_reasons.emplace_back("untracked file capture limit reached");
        hit_untracked_limit = true;
      }
      skipped_untracked_meta << "limit:" << rel << ":" << file_size << ":" << st.st_mtim.tv_sec
                             << ":" << st.st_mtim.tv_nsec << '\n';
      continue;
    }

    std::ifstream input(full_path, std::ios::binary);
    if (!input.is_open()) {
      incomplete = true;
      incomplete_reasons.push_back("unreadable untracked file: " + rel);
      skipped_untracked_meta << "open_err:" << rel << ":" << file_size << ":" << st.st_mtim.tv_sec
                             << ":" << st.st_mtim.tv_nsec << '\n';
      continue;
    }
    std::string contents;
    contents.reserve(file_size);
    std::array<char, 4096> chunk{};
    bool read_error = false;
    bool oversized_while_reading = false;
    while (input.good()) {
      input.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
      std::streamsize const count = input.gcount();
      if (count > 0) {
        auto const chunk_len = static_cast<std::size_t>(count);
        if (contents.size() + chunk_len > MAX_SNAPSHOT_UNTRACKED_FILE_BYTES) {
          oversized_while_reading = true;
          break;
        }
        contents.append(chunk.data(), chunk_len);
      }
    }
    if (input.bad()) {
      read_error = true;
    }
    if (read_error) {
      incomplete = true;
      incomplete_reasons.push_back("unreadable untracked file: " + rel);
      skipped_untracked_meta << "read_err:" << rel << ":" << file_size << '\n';
      continue;
    }
    if (oversized_while_reading) {
      incomplete = true;
      incomplete_reasons.push_back("skipped oversized untracked file (>32 KiB): " + rel);
      skipped_untracked_meta << "oversized_read:" << rel << ":" << st.st_mtim.tv_sec << ":"
                             << st.st_mtim.tv_nsec << '\n';
      continue;
    }
    if (contents.find('\0') != std::string::npos) {
      incomplete = true;
      incomplete_reasons.push_back("skipped binary untracked file: " + rel);
      skipped_untracked_meta << "binary:" << rel << ":" << base::sha256_hex(contents) << '\n';
      continue;
    }
    total_untracked_bytes += contents.size();
    captured_untracked.push_back(CapturedUntrackedFile{
        .relative_path = rel,
        .contents = std::move(contents),
    });
  }

  std::string bounded_test_output;
  if (request.test_output.has_value() && !request.test_output->empty()) {
    if (request.test_output->size() <= MAX_SNAPSHOT_TEST_OUTPUT_BYTES) {
      bounded_test_output = *request.test_output;
    } else {
      bounded_test_output = request.test_output->substr(0U, MAX_SNAPSHOT_TEST_OUTPUT_BYTES);
      bounded_test_output.append("\n... [test output truncated]\n");
    }
  }

  std::ostringstream fingerprint_material;
  append_fingerprint_section(fingerprint_material, "base", base_commit);
  append_fingerprint_section(fingerprint_material, "head", head_commit);
  append_fingerprint_section(fingerprint_material, "status", status_summary);
  append_fingerprint_section(fingerprint_material, "base_to_head", raw_base_to_head);
  append_fingerprint_section(fingerprint_material, "staged", raw_staged);
  append_fingerprint_section(fingerprint_material, "unstaged", raw_unstaged);
  for (CapturedUntrackedFile const& file : captured_untracked) {
    append_fingerprint_section(fingerprint_material, "untracked_path", file.relative_path);
    append_fingerprint_section(fingerprint_material, "untracked_body", file.contents);
  }
  append_fingerprint_section(fingerprint_material, "untracked_skipped",
                             skipped_untracked_meta.str());
  append_fingerprint_section(fingerprint_material, "incomplete", incomplete ? "1" : "0");
  for (std::string const& reason : incomplete_reasons) {
    append_fingerprint_section(fingerprint_material, "incomplete_reason", reason);
  }

  bool const has_changes = !raw_base_to_head.empty() || !raw_staged.empty() ||
                           !raw_unstaged.empty() || !status_summary.empty() ||
                           !untracked_paths.empty();

  return DiscussionSnapshotCaptureResult{
      .snapshot =
          DiscussionSnapshot{
              .fingerprint = SnapshotFingerprint(base::sha256_hex(fingerprint_material.str())),
              .base_commit = base_commit,
              .head_commit = head_commit,
              .status_summary = status_summary,
              .base_to_head_patch = bounded_base_to_head,
              .staged_patch = bounded_staged,
              .unstaged_patch = bounded_unstaged,
              .untracked_files = std::move(captured_untracked),
              .test_output = std::move(bounded_test_output),
              .has_changes = has_changes,
              .incomplete = incomplete,
              .incomplete_reasons = std::move(incomplete_reasons),
          },
      .error = std::nullopt,
  };
}

}  // namespace moe::parent
