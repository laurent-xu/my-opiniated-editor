#include "src/parent/agent/agent_repo_permissions.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

#include "google/protobuf/json/json.h"
#include "google/protobuf/struct.pb.h"
#include "src/base/ascii_whitespace.h"
#include "src/base/sha256.h"

namespace moe::parent {
namespace {

constexpr std::size_t MAX_GIT_POINTER_FILE_BYTES = 4096U;
constexpr std::size_t MAX_CLAUDE_SETTINGS_FILE_BYTES = std::size_t{1024} * std::size_t{1024};
constexpr std::size_t MAX_PROJECT_SLUG_BYTES = 32U;
constexpr std::size_t PROJECT_HASH_HEX_BYTES = 12U;
constexpr mode_t PROJECT_FILE_MODE = 0600;

bool is_directory_no_throw(std::filesystem::path const& path) {
  std::error_code error;
  return std::filesystem::is_directory(path, error) && error == std::error_code{};
}

bool is_regular_file_no_throw(std::filesystem::path const& path) {
  std::error_code error;
  return std::filesystem::is_regular_file(path, error) && error == std::error_code{};
}

bool is_git_repository_directory(std::filesystem::path const& git_dir) {
  return is_directory_no_throw(git_dir) && is_regular_file_no_throw(git_dir / "HEAD");
}

std::filesystem::path normalize_path(std::filesystem::path const& path) {
  std::error_code error;
  std::filesystem::path const canonical = std::filesystem::weakly_canonical(path, error);
  std::filesystem::path normalized =
      error == std::error_code{} ? canonical : path.lexically_normal();
  if (normalized != normalized.root_path() && normalized.filename().empty()) {
    normalized = normalized.parent_path();
  }
  return normalized;
}

struct PathContainmentQuery {
  std::filesystem::path const& candidate;
  std::filesystem::path const& root;
};

bool is_path_within(PathContainmentQuery const query) {
  if (query.candidate.empty() || query.root.empty()) {
    return false;
  }
  std::string const cand_str = query.candidate.lexically_normal().string();
  std::string const root_str = query.root.lexically_normal().string();
  if (cand_str == root_str) {
    return true;
  }
  if (cand_str.size() <= root_str.size() || !cand_str.starts_with(root_str)) {
    return false;
  }
  return root_str.back() == '/' || cand_str[root_str.size()] == '/';
}

std::optional<std::string> read_bounded_file(std::filesystem::path const& path,
                                             std::size_t const max_bytes) {
  std::error_code size_error;
  std::uintmax_t const size = std::filesystem::file_size(path, size_error);
  if (size_error != std::error_code{} || size > max_bytes) {
    return std::nullopt;
  }
  std::ifstream input(path, std::ios::binary);
  if (!input.is_open()) {
    return std::nullopt;
  }
  std::string content((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
  if (input.bad()) {
    return std::nullopt;
  }
  return content;
}

std::optional<std::string> parse_gitdir_pointer(std::string_view const content) {
  constexpr std::string_view PREFIX = "gitdir:";
  std::size_t line_start = 0U;
  while (line_start <= content.size()) {
    std::size_t const line_end = content.find('\n', line_start);
    std::string_view const raw_line = line_end == std::string_view::npos
                                          ? content.substr(line_start)
                                          : content.substr(line_start, line_end - line_start);
    std::string const trimmed = base::trim_ascii_whitespace(std::string(raw_line));
    if (trimmed.starts_with(PREFIX)) {
      std::string target = base::trim_ascii_whitespace(trimmed.substr(PREFIX.size()));
      if (!target.empty()) {
        return target;
      }
      return std::nullopt;
    }
    if (line_end == std::string_view::npos) {
      break;
    }
    line_start = line_end + 1U;
  }
  return std::nullopt;
}

std::filesystem::path resolve_commondir(std::filesystem::path const& gitdir_path) {
  std::filesystem::path const commondir_file = gitdir_path / "commondir";
  if (is_regular_file_no_throw(commondir_file)) {
    if (std::optional<std::string> const raw =
            read_bounded_file(commondir_file, MAX_GIT_POINTER_FILE_BYTES);
        raw.has_value()) {
      std::string const trimmed = base::trim_ascii_whitespace(*raw);
      if (!trimmed.empty()) {
        std::filesystem::path candidate(trimmed);
        if (candidate.is_relative()) {
          candidate = gitdir_path / candidate;
        }
        return normalize_path(candidate);
      }
    }
  }
  if (gitdir_path.parent_path().filename() == "worktrees") {
    return normalize_path(gitdir_path.parent_path().parent_path());
  }
  return gitdir_path;
}

std::optional<std::filesystem::path> find_bare_ancestor(std::filesystem::path const& start) {
  if (start == start.root_path()) {
    return std::nullopt;
  }
  std::filesystem::path ancestor = start.parent_path();
  while (!ancestor.empty()) {
    if (is_directory_no_throw(ancestor / ".bare")) {
      return ancestor;
    }
    if (is_git_repository_directory(ancestor / ".git")) {
      return std::nullopt;
    }
    if (ancestor == ancestor.root_path()) {
      break;
    }
    ancestor = ancestor.parent_path();
  }
  return std::nullopt;
}

std::string sanitize_project_slug(std::string_view const raw_name) {
  std::string slug;
  slug.reserve(std::min(raw_name.size(), MAX_PROJECT_SLUG_BYTES));
  bool pending_dash = false;
  for (unsigned char const byte : raw_name) {
    if (std::isalnum(byte) != 0) {
      if (pending_dash && !slug.empty()) {
        if (slug.size() + 1U >= MAX_PROJECT_SLUG_BYTES) {
          break;
        }
        slug.push_back('-');
      }
      pending_dash = false;
      if (slug.size() >= MAX_PROJECT_SLUG_BYTES) {
        break;
      }
      slug.push_back(static_cast<char>(std::tolower(byte)));
    } else if (!slug.empty()) {
      pending_dash = true;
    }
  }
  while (!slug.empty() && slug.back() == '-') {
    slug.pop_back();
  }
  return slug.empty() ? std::string("repo") : slug;
}

std::string json_escape_string(std::string_view const value) {
  constexpr std::string_view HEX_DIGITS = "0123456789abcdef";
  std::string encoded("\"");
  for (unsigned char const byte : value) {
    switch (byte) {
      case '"':
        encoded.append("\\\"");
        break;
      case '\\':
        encoded.append("\\\\");
        break;
      case '\b':
        encoded.append("\\b");
        break;
      case '\f':
        encoded.append("\\f");
        break;
      case '\n':
        encoded.append("\\n");
        break;
      case '\r':
        encoded.append("\\r");
        break;
      case '\t':
        encoded.append("\\t");
        break;
      default:
        if (byte < 0x20U) {
          encoded.append("\\u00");
          encoded.push_back(HEX_DIGITS[byte >> 4U]);
          encoded.push_back(HEX_DIGITS[byte & 0x0FU]);
        } else {
          encoded.push_back(static_cast<char>(byte));
        }
        break;
    }
  }
  encoded.push_back('"');
  return encoded;
}

std::optional<std::filesystem::path> resolve_antigravity_projects_dir(
    std::optional<std::filesystem::path> const& override_dir) {
  if (override_dir.has_value() && !override_dir->empty()) {
    return override_dir;
  }
  if (char const* const env_dir = std::getenv("MOE_AGY_PROJECTS_DIR");
      env_dir != nullptr && env_dir[0] != '\0') {
    return std::filesystem::path(env_dir);
  }
  if (char const* const home = std::getenv("HOME"); home != nullptr && home[0] != '\0') {
    return std::filesystem::path(home) / ".gemini" / "config" / "projects";
  }
  return std::nullopt;
}

bool write_all_fd(int const fd, std::string_view bytes) {
  while (!bytes.empty()) {
    ssize_t const written = ::write(fd, bytes.data(), bytes.size());
    if (written < 0) {
      if (errno == EINTR) {
        continue;
      }
      return false;
    }
    bytes.remove_prefix(static_cast<std::size_t>(written));
  }
  return true;
}

bool create_project_file_if_absent(std::filesystem::path const& target,
                                   std::string_view const content) {
  if (is_regular_file_no_throw(target)) {
    return true;
  }
  std::error_code dir_error;
  std::filesystem::create_directories(target.parent_path(), dir_error);
  if (dir_error != std::error_code{}) {
    return false;
  }

  std::string temp_template = (target.parent_path() / ".moe-agy-project.tmp.XXXXXX").string();
  int const temp_fd = ::mkostemp(temp_template.data(), O_CLOEXEC);
  if (temp_fd < 0) {
    return false;
  }
  bool const chmod_ok = ::fchmod(temp_fd, PROJECT_FILE_MODE) == 0;
  bool const write_ok = chmod_ok && write_all_fd(temp_fd, content);
  bool const close_ok = ::close(temp_fd) == 0;
  if (!write_ok || !close_ok) {
    static_cast<void>(::unlink(temp_template.c_str()));
    return false;
  }

  if (::link(temp_template.c_str(), target.c_str()) == 0) {
    static_cast<void>(::unlink(temp_template.c_str()));
    return true;
  }
  int const link_error = errno;
  static_cast<void>(::unlink(temp_template.c_str()));
  if (link_error == EEXIST) {
    return true;
  }
  if (link_error == EPERM || link_error == ENOSYS || link_error == EXDEV) {
    int const direct_fd =
        ::open(target.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, PROJECT_FILE_MODE);
    if (direct_fd < 0) {
      return errno == EEXIST;
    }
    bool const direct_ok = write_all_fd(direct_fd, content);
    bool const direct_close_ok = ::close(direct_fd) == 0;
    if (!direct_ok || !direct_close_ok) {
      static_cast<void>(::unlink(target.c_str()));
      return false;
    }
    return true;
  }
  return false;
}

bool list_contains_string(google::protobuf::ListValue const& list, std::string_view const needle) {
  return std::ranges::any_of(list.values(), [needle](google::protobuf::Value const& item) {
    return item.kind_case() == google::protobuf::Value::kStringValue &&
           item.string_value() == needle;
  });
}

void merge_permissions_struct(google::protobuf::Struct const& source,
                              google::protobuf::Struct& destination) {
  auto* const dest_fields = destination.mutable_fields();
  for (auto const& [key, value] : source.fields()) {
    auto existing = dest_fields->find(key);
    if (existing != dest_fields->end() &&
        existing->second.kind_case() == google::protobuf::Value::kListValue &&
        value.kind_case() == google::protobuf::Value::kListValue) {
      google::protobuf::ListValue* const dest_list = existing->second.mutable_list_value();
      for (google::protobuf::Value const& entry : value.list_value().values()) {
        if (entry.kind_case() == google::protobuf::Value::kStringValue &&
            list_contains_string(*dest_list, entry.string_value())) {
          continue;
        }
        *dest_list->add_values() = entry;
      }
    } else {
      (*dest_fields)[key] = value;
    }
  }
}

void merge_claude_settings_file_permissions(std::filesystem::path const& settings_path,
                                            google::protobuf::Struct& merged_permissions) {
  if (!is_regular_file_no_throw(settings_path)) {
    return;
  }
  std::optional<std::string> const content =
      read_bounded_file(settings_path, MAX_CLAUDE_SETTINGS_FILE_BYTES);
  if (!content.has_value() || content->empty()) {
    return;
  }
  google::protobuf::Struct parsed_root;
  google::protobuf::json::ParseOptions parse_options;
  parse_options.ignore_unknown_fields = true;
  if (!google::protobuf::json::JsonStringToMessage(*content, &parsed_root, parse_options).ok()) {
    return;
  }
  auto const permissions_it = parsed_root.fields().find("permissions");
  if (permissions_it == parsed_root.fields().end() ||
      permissions_it->second.kind_case() != google::protobuf::Value::kStructValue) {
    return;
  }
  merge_permissions_struct(permissions_it->second.struct_value(), merged_permissions);
}

}  // namespace

std::optional<AgentRepositoryScope> resolve_agent_repository_scope(
    std::filesystem::path const& workspace_path) {
  if (workspace_path.empty()) {
    return std::nullopt;
  }
  std::error_code exists_error;
  if (!std::filesystem::exists(workspace_path, exists_error) || exists_error != std::error_code{}) {
    return std::nullopt;
  }
  std::filesystem::path start = normalize_path(workspace_path);
  if (is_regular_file_no_throw(start)) {
    start = start.parent_path();
  }
  if (start.empty()) {
    return std::nullopt;
  }

  std::filesystem::path current = start;
  while (!current.empty()) {
    std::filesystem::path const git_entry = current / ".git";
    if (is_git_repository_directory(git_entry)) {
      return AgentRepositoryScope{
          .repository_root = current,
          .worktree_root = current,
          .has_bare_ancestor_marker = false,
      };
    }
    if (is_regular_file_no_throw(git_entry)) {
      std::optional<std::string> const content =
          read_bounded_file(git_entry, MAX_GIT_POINTER_FILE_BYTES);
      std::optional<std::string> const gitdir_raw =
          content.has_value() ? parse_gitdir_pointer(*content) : std::nullopt;
      if (gitdir_raw.has_value()) {
        std::filesystem::path gitdir_path(*gitdir_raw);
        if (gitdir_path.is_relative()) {
          gitdir_path = current / gitdir_path;
        }
        gitdir_path = normalize_path(gitdir_path);
        std::filesystem::path const common_dir = resolve_commondir(gitdir_path);
        if (common_dir.filename() == ".bare" && is_directory_no_throw(common_dir)) {
          std::filesystem::path const repo_root = normalize_path(common_dir.parent_path());
          return AgentRepositoryScope{
              .repository_root = repo_root,
              .worktree_root = current,
              .has_bare_ancestor_marker = is_path_within({.candidate = start, .root = repo_root}),
          };
        }
        if (common_dir.filename() == ".git" && is_directory_no_throw(common_dir)) {
          std::filesystem::path const repo_root = normalize_path(common_dir.parent_path());
          return AgentRepositoryScope{
              .repository_root = repo_root,
              .worktree_root = current,
              .has_bare_ancestor_marker = false,
          };
        }
        return AgentRepositoryScope{
            .repository_root = current,
            .worktree_root = current,
            .has_bare_ancestor_marker = false,
        };
      }
      if (std::optional<std::filesystem::path> const bare_ancestor = find_bare_ancestor(current);
          bare_ancestor.has_value()) {
        return AgentRepositoryScope{
            .repository_root = *bare_ancestor,
            .worktree_root = current,
            .has_bare_ancestor_marker = true,
        };
      }
      return AgentRepositoryScope{
          .repository_root = current,
          .worktree_root = current,
          .has_bare_ancestor_marker = false,
      };
    }
    if (is_directory_no_throw(current / ".bare")) {
      return AgentRepositoryScope{
          .repository_root = current,
          .worktree_root = current,
          .has_bare_ancestor_marker = true,
      };
    }
    if (current == current.root_path()) {
      break;
    }
    current = current.parent_path();
  }
  return std::nullopt;
}

std::string antigravity_repo_project_id(std::filesystem::path const& repository_root) {
  std::filesystem::path const normalized = normalize_path(repository_root);
  std::string const slug = sanitize_project_slug(normalized.filename().string());
  std::string const hash = base::sha256_hex(normalized.string()).substr(0U, PROJECT_HASH_HEX_BYTES);
  return "moe-" + slug + "-" + hash;
}

std::optional<std::string> ensure_antigravity_repo_project(
    std::filesystem::path const& repository_root,
    std::optional<std::filesystem::path> const& projects_dir_override) {
  if (repository_root.empty()) {
    return std::nullopt;
  }
  std::optional<std::filesystem::path> const projects_dir =
      resolve_antigravity_projects_dir(projects_dir_override);
  if (!projects_dir.has_value()) {
    return std::nullopt;
  }
  std::filesystem::path const normalized = normalize_path(repository_root);
  std::string project_id = antigravity_repo_project_id(normalized);
  std::string repo_name = normalized.filename().string();
  if (repo_name.empty()) {
    repo_name = "MOE Repository";
  }

  std::string content("{\n  \"id\": ");
  content.append(json_escape_string(project_id));
  content.append(",\n  \"name\": ");
  content.append(json_escape_string(repo_name));
  content.append(",\n  \"projectResources\": {}\n}\n");

  std::filesystem::path const target = *projects_dir / (project_id + ".json");
  if (!create_project_file_if_absent(target, content)) {
    return std::nullopt;
  }
  return project_id;
}

std::optional<std::string> load_claude_repo_permissions_json(AgentRepositoryScope const& scope) {
  if (scope.repository_root.empty() || scope.worktree_root == scope.repository_root) {
    return std::nullopt;
  }
  std::filesystem::path const claude_dir = scope.repository_root / ".claude";
  if (!is_directory_no_throw(claude_dir)) {
    return std::nullopt;
  }
  google::protobuf::Struct merged_permissions;
  merge_claude_settings_file_permissions(claude_dir / "settings.json", merged_permissions);
  merge_claude_settings_file_permissions(claude_dir / "settings.local.json", merged_permissions);
  if (merged_permissions.fields().empty()) {
    return std::nullopt;
  }
  std::string serialized;
  google::protobuf::json::PrintOptions print_options;
  print_options.always_print_fields_with_no_presence = false;
  if (!google::protobuf::json::MessageToJsonString(merged_permissions, &serialized, print_options)
           .ok()) {
    return std::nullopt;
  }
  return serialized;
}

}  // namespace moe::parent
