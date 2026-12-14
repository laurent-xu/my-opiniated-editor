#include "src/parent/worktree/worktree_display_name.h"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "src/base/ascii_whitespace.h"
#include "src/parent/tray/tray_id_kind.h"
#include "src/parent/tray/tray_number.h"

namespace moe::parent {
namespace {

std::optional<std::string> read_small_file(std::filesystem::path const& path) {
  std::ifstream input(path, std::ios::binary);
  if (!input.is_open()) {
    return std::nullopt;
  }
  std::string content{std::istreambuf_iterator<char>(input), {}};
  if (input.bad()) {
    return std::nullopt;
  }
  return content;
}

std::filesystem::path normalize_lookup_path(std::filesystem::path const& path) {
  if (path.empty()) {
    return path;
  }
  std::error_code error;
  std::filesystem::path normalized = std::filesystem::weakly_canonical(path, error);
  if (error != std::error_code{}) {
    normalized = path.lexically_normal();
  }
  while (normalized != normalized.root_path() && normalized.filename().empty()) {
    normalized = normalized.parent_path();
  }
  return normalized;
}

bool is_path_equal_or_descendant(std::filesystem::path const& candidate,
                                 std::filesystem::path const& ancestor) {
  if (candidate.empty() || ancestor.empty()) {
    return false;
  }
  std::string const cand_str = candidate.string();
  std::string const anc_str = ancestor.string();
  if (cand_str == anc_str) {
    return true;
  }
  if (cand_str.size() <= anc_str.size() || !cand_str.starts_with(anc_str)) {
    return false;
  }
  return anc_str.back() == '/' || cand_str[anc_str.size()] == '/';
}

std::vector<std::string> path_components(std::filesystem::path const& path) {
  std::vector<std::string> components;
  for (std::filesystem::path const& part : path) {
    std::string const text = part.string();
    if (!text.empty() && text != "/" && text != ".") {
      components.push_back(text);
    }
  }
  return components;
}

std::string trailing_path_components(std::vector<std::string> const& components,
                                     std::size_t const count) {
  if (components.empty()) {
    return {};
  }
  std::size_t const take = std::min(count, components.size());
  std::size_t const start = components.size() - take;
  std::string result;
  for (std::size_t index = start; index < components.size(); ++index) {
    if (index > start) {
      result.push_back('/');
    }
    result.append(components[index]);
  }
  return result;
}

}  // namespace

std::optional<std::string> read_worktree_branch_from_git_dir(
    std::filesystem::path const& worktree_root) {
  if (worktree_root.empty()) {
    return std::nullopt;
  }
  std::filesystem::path const dot_git = worktree_root / ".git";
  std::error_code error;
  std::filesystem::path git_dir;
  if (std::filesystem::is_regular_file(dot_git, error) && error == std::error_code{}) {
    std::optional<std::string> const raw_pointer = read_small_file(dot_git);
    if (!raw_pointer.has_value()) {
      return std::nullopt;
    }
    std::string const pointer = base::trim_ascii_whitespace(*raw_pointer);
    constexpr std::string_view GITDIR_PREFIX = "gitdir: ";
    if (!pointer.starts_with(GITDIR_PREFIX)) {
      return std::nullopt;
    }
    git_dir = std::filesystem::path(pointer.substr(GITDIR_PREFIX.size()));
    if (git_dir.is_relative()) {
      git_dir = worktree_root / git_dir;
    }
  } else if (std::filesystem::is_directory(dot_git, error) && error == std::error_code{}) {
    git_dir = dot_git;
  } else {
    return std::nullopt;
  }

  std::optional<std::string> const raw_head = read_small_file(git_dir / "HEAD");
  if (!raw_head.has_value()) {
    return std::nullopt;
  }
  std::string const head = base::trim_ascii_whitespace(*raw_head);
  constexpr std::string_view REF_PREFIX = "ref: refs/heads/";
  if (!head.starts_with(REF_PREFIX) || head.size() == REF_PREFIX.size()) {
    return std::nullopt;
  }
  return head.substr(REF_PREFIX.size());
}

WorktreeDisplayIndex WorktreeDisplayIndex::build(
    persistence::WorktreeRegistry const& registry,
    std::map<std::filesystem::path, std::string> known_worktree_branches) {
  WorktreeDisplayIndex index;

  for (auto& [path, branch] : known_worktree_branches) {
    if (!branch.empty()) {
      index.cached_worktree_branches.emplace(normalize_lookup_path(path), std::move(branch));
    }
  }

  std::set<std::string> claimed_names;
  struct PendingUnnamed {
    std::filesystem::path root_path;
    std::vector<std::string> components;
  };
  std::vector<PendingUnnamed> unnamed_repositories;

  for (persistence::Repository const& repository : registry.repositories()) {
    std::filesystem::path const root = normalize_lookup_path(repository.root_path());
    std::string const nickname = base::trim_ascii_whitespace(repository.nickname());

    RepositoryEntry entry{
        .root_path = root,
        .nickname = nickname,
        .display_name = nickname,
    };
    if (!nickname.empty()) {
      claimed_names.insert(nickname);
      index.nickname_to_root.emplace(nickname, root);
    } else {
      unnamed_repositories.push_back(PendingUnnamed{
          .root_path = root,
          .components = path_components(root),
      });
    }
    index.repositories.emplace(root, std::move(entry));

    for (persistence::Worktree const& worktree : repository.worktrees()) {
      index.tracked_worktree_to_repo.emplace(normalize_lookup_path(worktree.path()), root);
    }
  }

  // Pick the shortest trailing path suffix for each un-nicknamed repository that does not collide
  // with any explicit nickname or another un-nicknamed repository.
  std::map<std::filesystem::path, std::size_t> suffix_lengths;
  for (PendingUnnamed const& unnamed : unnamed_repositories) {
    suffix_lengths.emplace(unnamed.root_path, 1U);
  }
  bool changed = true;
  while (changed) {
    changed = false;
    std::map<std::string, std::vector<std::filesystem::path>> candidates_by_label;
    for (PendingUnnamed const& unnamed : unnamed_repositories) {
      std::size_t const depth = suffix_lengths[unnamed.root_path];
      std::string const candidate = unnamed.components.empty()
                                        ? unnamed.root_path.string()
                                        : trailing_path_components(unnamed.components, depth);
      candidates_by_label[candidate].push_back(unnamed.root_path);
    }
    for (PendingUnnamed const& unnamed : unnamed_repositories) {
      std::size_t& depth = suffix_lengths[unnamed.root_path];
      std::string const candidate = unnamed.components.empty()
                                        ? unnamed.root_path.string()
                                        : trailing_path_components(unnamed.components, depth);
      bool const collides =
          claimed_names.contains(candidate) || candidates_by_label[candidate].size() > 1U;
      if (collides && depth < unnamed.components.size()) {
        ++depth;
        changed = true;
      }
    }
  }

  for (PendingUnnamed const& unnamed : unnamed_repositories) {
    std::size_t const depth = suffix_lengths[unnamed.root_path];
    std::string label = unnamed.components.empty()
                            ? unnamed.root_path.string()
                            : trailing_path_components(unnamed.components, depth);
    if (claimed_names.contains(label)) {
      label = unnamed.root_path.string();
    }
    index.repositories[unnamed.root_path].display_name = std::move(label);
  }

  return index;
}

std::optional<std::string> WorktreeDisplayIndex::repository_nickname(
    std::filesystem::path const& repository_root) const {
  auto const iterator = repositories.find(normalize_lookup_path(repository_root));
  if (iterator == repositories.end() || iterator->second.nickname.empty()) {
    return std::nullopt;
  }
  return iterator->second.nickname;
}

std::optional<std::filesystem::path> WorktreeDisplayIndex::find_repository_by_nickname(
    std::string_view const nickname) const {
  std::string const trimmed = base::trim_ascii_whitespace(std::string(nickname));
  if (trimmed.empty()) {
    return std::nullopt;
  }
  auto const iterator = nickname_to_root.find(trimmed);
  if (iterator == nickname_to_root.end()) {
    return std::nullopt;
  }
  return iterator->second;
}

std::optional<std::filesystem::path> WorktreeDisplayIndex::owning_repository_root(
    std::filesystem::path const& worktree_root) const {
  std::filesystem::path const normalized = normalize_lookup_path(worktree_root);
  if (auto const tracked = tracked_worktree_to_repo.find(normalized);
      tracked != tracked_worktree_to_repo.end()) {
    return tracked->second;
  }

  std::optional<std::filesystem::path> best;
  std::size_t best_length = 0U;
  for (auto const& [repo_root, entry] : repositories) {
    if (is_path_equal_or_descendant(normalized, repo_root)) {
      std::size_t const length = repo_root.string().size();
      if (!best.has_value() || length > best_length) {
        best = repo_root;
        best_length = length;
      }
    }
  }
  return best;
}

std::optional<std::string> WorktreeDisplayIndex::worktree_branch(
    std::filesystem::path const& worktree_root) const {
  std::filesystem::path const normalized = normalize_lookup_path(worktree_root);
  if (std::optional<std::string> live = read_worktree_branch_from_git_dir(normalized);
      live.has_value() && !live->empty()) {
    return live;
  }
  if (auto const cached = cached_worktree_branches.find(normalized);
      cached != cached_worktree_branches.end() && !cached->second.empty()) {
    return cached->second;
  }
  return std::nullopt;
}

std::string WorktreeDisplayIndex::format_repository_name(
    std::filesystem::path const& repository_root) const {
  std::filesystem::path const normalized = normalize_lookup_path(repository_root);
  if (auto const iterator = repositories.find(normalized);
      iterator != repositories.end() && !iterator->second.display_name.empty()) {
    return iterator->second.display_name;
  }
  std::string const base_name = normalized.filename().string();
  return base_name.empty() ? normalized.string() : base_name;
}

std::string WorktreeDisplayIndex::format_repository_picker_line(
    std::filesystem::path const& repository_root) const {
  std::filesystem::path const normalized = normalize_lookup_path(repository_root);
  if (std::optional<std::string> const nickname = repository_nickname(normalized);
      nickname.has_value()) {
    return *nickname + "  " + normalized.string();
  }
  return normalized.string();
}

std::string WorktreeDisplayIndex::format_worktree_label(
    std::filesystem::path const& worktree_root) const {
  std::filesystem::path const normalized = normalize_lookup_path(worktree_root);
  std::optional<std::string> const branch = worktree_branch(normalized);
  std::string const leaf = normalized.filename().string();

  if (std::optional<std::filesystem::path> const repo_root = owning_repository_root(normalized);
      repo_root.has_value()) {
    std::string repo_label = format_repository_name(*repo_root);
    std::string const& suffix = (branch.has_value() && !branch->empty()) ? *branch : leaf;
    if (!suffix.empty()) {
      return repo_label + ":" + suffix;
    }
    return repo_label;
  }

  std::filesystem::path const parent = normalized.parent_path();
  std::string const parent_name = parent.filename().string();
  if (!parent_name.empty() && parent != normalized.root_path()) {
    if (branch.has_value() && !branch->empty()) {
      return parent_name + ":" + *branch;
    }
    if (!leaf.empty()) {
      return parent_name + "/" + leaf;
    }
  }
  if (branch.has_value() && !branch->empty()) {
    return *branch;
  }
  return leaf.empty() ? normalized.string() : leaf;
}

std::string WorktreeDisplayIndex::format_tray_label(TrayId const& tray_id) const {
  if (tray_id.kind() == TrayIdKind::ANONYMOUS) {
    return tray_id.label();
  }
  return format_worktree_label(tray_id.worktree_root());
}

std::string WorktreeDisplayIndex::format_tray_key_label(std::string_view const tray_key) const {
  constexpr std::string_view ANONYMOUS_PREFIX = "anonymous:";
  constexpr std::string_view WORKTREE_PREFIX = "worktree:";
  if (tray_key.starts_with(ANONYMOUS_PREFIX)) {
    std::string_view const suffix = tray_key.substr(ANONYMOUS_PREFIX.size());
    int number = 0;
    auto const [ptr, ec] = std::from_chars(suffix.data(), suffix.data() + suffix.size(), number);
    if (ec == std::errc{} && ptr == suffix.data() + suffix.size()) {
      if (std::optional<TrayNumber> const parsed = TrayNumber::from_int(number);
          parsed.has_value()) {
        return TrayId::anonymous(*parsed).label();
      }
    }
  }
  if (tray_key.starts_with(WORKTREE_PREFIX)) {
    std::string_view const path_text = tray_key.substr(WORKTREE_PREFIX.size());
    if (!path_text.empty()) {
      return format_worktree_label(std::filesystem::path(path_text));
    }
  }
  return std::string(tray_key);
}

std::map<std::string, std::string> WorktreeDisplayIndex::repository_nicknames() const {
  std::map<std::string, std::string> result;
  for (auto const& [root_path, entry] : repositories) {
    if (!entry.nickname.empty()) {
      result.emplace(root_path.string(), entry.nickname);
    }
  }
  return result;
}

}  // namespace moe::parent
