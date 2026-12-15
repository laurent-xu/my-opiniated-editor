#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "google/protobuf/json/json.h"
#include "src/base/ascii_whitespace.h"
#include "src/parent/agent/agent_session.h"
#include "src/parent/ipc/workspace_ipc_channel.h"
#include "src/parent/ipc/workspace_ipc_client.h"
#include "src/parent/ledger/ledger_manager.h"
#include "src/parent/ledger/ledger_store.h"
#include "src/parent/ledger/ledger_types.h"
#include "src/parent/ledger/ledger_wire.pb.h"
#include "src/parent/pane/pane_id.h"
#include "src/parent/workspace_parent_internal.h"
#include "src/parent/worktree/registry/worktree_registry_store.h"
#include "src/parent/worktree/worktree_display_name.h"

namespace moe::parent {
namespace {

bool env_non_empty(char const* const value) { return value != nullptr && value[0] != '\0'; }

std::string read_file_contents(std::filesystem::path const& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in.is_open()) {
    throw std::runtime_error("failed to open file: " + path.string());
  }
  return {(std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()};
}

std::string read_stdin_contents() {
  return {(std::istreambuf_iterator<char>(std::cin)), std::istreambuf_iterator<char>()};
}

bool is_path_within(std::filesystem::path const& candidate, std::filesystem::path const& root) {
  if (candidate.empty() || root.empty()) {
    return false;
  }
  std::string const cand_str = candidate.lexically_normal().string();
  std::string const root_str = root.lexically_normal().string();
  if (cand_str == root_str) {
    return true;
  }
  if (cand_str.size() <= root_str.size() || !cand_str.starts_with(root_str)) {
    return false;
  }
  return root_str.back() == '/' || cand_str[root_str.size()] == '/';
}

std::optional<std::string> detect_registered_repository_root(std::filesystem::path const& cwd) {
  try {
    persistence::WorktreeRegistry const registry =
        WorktreeRegistryStore(WorktreeRegistryStore::default_registry_path()).load();
    for (persistence::Repository const& repo : registry.repositories()) {
      std::filesystem::path const root(repo.root_path());
      std::error_code repo_error;
      std::filesystem::path const canon_root = std::filesystem::weakly_canonical(root, repo_error);
      std::filesystem::path const& root_ref = repo_error == std::error_code{} ? canon_root : root;
      if (is_path_within(cwd, root_ref)) {
        return root_ref.string();
      }
      for (persistence::Worktree const& wt : repo.worktrees()) {
        std::filesystem::path const wt_path(wt.path());
        std::error_code wt_error;
        std::filesystem::path const canon_wt = std::filesystem::weakly_canonical(wt_path, wt_error);
        std::filesystem::path const& wt_ref = wt_error == std::error_code{} ? canon_wt : wt_path;
        if (is_path_within(cwd, wt_ref)) {
          return root_ref.string();
        }
      }
    }
  } catch (std::exception const&) {
    return std::nullopt;
  }
  return std::nullopt;
}

std::optional<std::string> resolve_registered_repo_input(std::string_view const raw_input) {
  std::string const trimmed = base::trim_ascii_whitespace(std::string(raw_input));
  if (trimmed.empty()) {
    return std::nullopt;
  }
  try {
    persistence::WorktreeRegistry const registry =
        WorktreeRegistryStore(WorktreeRegistryStore::default_registry_path()).load();
    WorktreeDisplayIndex const display = WorktreeDisplayIndex::build(registry);
    if (std::optional<std::filesystem::path> const by_nick =
            display.find_repository_by_nickname(trimmed);
        by_nick.has_value()) {
      return by_nick->string();
    }
    std::filesystem::path candidate(trimmed);
    if (candidate.is_relative()) {
      std::error_code cwd_error;
      std::filesystem::path const cwd = std::filesystem::current_path(cwd_error);
      if (cwd_error == std::error_code{} && !cwd.empty()) {
        candidate = cwd / candidate;
      }
    }
    std::error_code canon_error;
    std::filesystem::path const canonical =
        std::filesystem::weakly_canonical(candidate, canon_error);
    std::filesystem::path const& resolved =
        canon_error == std::error_code{} ? canonical : candidate;
    for (persistence::Repository const& repo : registry.repositories()) {
      std::filesystem::path const root(repo.root_path());
      if (is_path_within(resolved, root)) {
        return root.string();
      }
      for (persistence::Worktree const& wt : repo.worktrees()) {
        if (is_path_within(resolved, std::filesystem::path(wt.path()))) {
          return root.string();
        }
      }
    }
  } catch (std::exception const&) {
    return std::nullopt;
  }
  return std::nullopt;
}

std::string resolve_cli_repo_argument(std::string_view const raw) {
  if (std::optional<std::string> resolved = resolve_registered_repo_input(raw);
      resolved.has_value()) {
    return *resolved;
  }
  return std::string(raw);
}

std::string format_repo_short_label(std::string_view const repository_root) {
  if (repository_root.empty()) {
    return {};
  }
  try {
    persistence::WorktreeRegistry const registry =
        WorktreeRegistryStore(WorktreeRegistryStore::default_registry_path()).load();
    WorktreeDisplayIndex const display = WorktreeDisplayIndex::build(registry);
    return display.format_repository_name(std::filesystem::path(repository_root));
  } catch (std::exception const&) {
    return std::filesystem::path(repository_root).filename().string();
  }
}

void append_cli_json_string(std::string& output, std::string_view const value) {
  constexpr std::array<char, 16> HEX_DIGITS = {'0', '1', '2', '3', '4', '5', '6', '7',
                                               '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'};
  output.push_back('"');
  for (unsigned char const byte : value) {
    switch (byte) {
      case '"':
        output.append("\\\"");
        break;
      case '\\':
        output.append("\\\\");
        break;
      case '\b':
        output.append("\\b");
        break;
      case '\f':
        output.append("\\f");
        break;
      case '\n':
        output.append("\\n");
        break;
      case '\r':
        output.append("\\r");
        break;
      case '\t':
        output.append("\\t");
        break;
      default:
        if (byte < 0x20U) {
          output.append("\\u00");
          output.push_back(HEX_DIGITS[byte >> 4U]);
          output.push_back(HEX_DIGITS[byte & 0x0FU]);
        } else {
          output.push_back(static_cast<char>(byte));
        }
        break;
    }
  }
  output.push_back('"');
}

std::string detect_repository_root_from_cwd() {
  std::error_code cwd_error;
  std::filesystem::path cwd = std::filesystem::current_path(cwd_error);
  if (cwd_error != std::error_code{} || cwd.empty()) {
    return {};
  }
  std::error_code canon_error;
  std::filesystem::path const canonical_cwd = std::filesystem::weakly_canonical(cwd, canon_error);
  if (canon_error == std::error_code{}) {
    cwd = canonical_cwd;
  }

  if (std::optional<std::string> registered = detect_registered_repository_root(cwd);
      registered.has_value()) {
    return *registered;
  }

  std::filesystem::path current = cwd;
  while (!current.empty()) {
    std::error_code exists_error;
    if (std::filesystem::exists(current / ".git", exists_error) &&
        exists_error == std::error_code{}) {
      return current.string();
    }
    if (current == current.root_path()) {
      break;
    }
    current = current.parent_path();
  }
  return {};
}

std::string detect_default_author() {
  if (char const* const provider_env = std::getenv("MOE_AGENT_PROVIDER");
      env_non_empty(provider_env)) {
    if (std::optional<AgentProvider> const parsed = parse_agent_provider_wire_name(provider_env);
        parsed.has_value()) {
      return std::string(agent_provider_display_name(*parsed));
    }
    return provider_env;
  }
  return "user";
}

std::string detect_default_scorer() {
  if (char const* const model_env = std::getenv("MOE_AGENT_MODEL"); env_non_empty(model_env)) {
    if (std::optional<std::string> const normalized = normalize_ledger_priority_scorer(model_env);
        normalized.has_value()) {
      return *normalized;
    }
  }
  if (char const* const provider_env = std::getenv("MOE_AGENT_PROVIDER");
      env_non_empty(provider_env)) {
    if (std::optional<std::string> const normalized =
            normalize_ledger_priority_scorer(provider_env);
        normalized.has_value()) {
      return *normalized;
    }
  }
  return std::string(LEDGER_HUMAN_SCORER);
}

std::optional<LedgerPriorityScore> parse_cli_score_int(std::string_view const raw) {
  std::string const trimmed = base::trim_ascii_whitespace(std::string(raw));
  if (trimmed.empty()) {
    return std::nullopt;
  }
  int value = 0;
  auto const [ptr, ec] = std::from_chars(trimmed.data(), trimmed.data() + trimmed.size(), value);
  if (ec != std::errc{} || ptr != trimmed.data() + trimmed.size()) {
    return std::nullopt;
  }
  return LedgerPriorityScore::from_int(value);
}

bool looks_like_integer_token(std::string_view token) {
  if (token.empty()) {
    return false;
  }
  if (token.front() == '-' || token.front() == '+') {
    token.remove_prefix(1U);
  }
  if (token.empty()) {
    return false;
  }
  return std::ranges::all_of(token, [](char const c) { return c >= '0' && c <= '9'; });
}

struct CliScoreSpecInput {
  std::string_view spec;
  std::string_view fallback_scorer;
};

struct ParsedCliScoreSpec {
  std::optional<LedgerPriorityScoreIpcEntry> entry = std::nullopt;
  std::string error;
};

ParsedCliScoreSpec parse_cli_score_spec(CliScoreSpecInput const input) {
  std::size_t const eq_pos = input.spec.find('=');
  std::string_view raw_scorer = input.fallback_scorer;
  std::string_view raw_score = input.spec;
  if (eq_pos != std::string_view::npos) {
    raw_scorer = input.spec.substr(0U, eq_pos);
    raw_score = input.spec.substr(eq_pos + 1U);
  }
  std::optional<std::string> const normalized_scorer = normalize_ledger_priority_scorer(raw_scorer);
  if (!normalized_scorer.has_value()) {
    return {.entry = std::nullopt, .error = "invalid priority scorer: " + std::string(raw_scorer)};
  }
  std::optional<LedgerPriorityScore> const parsed_score = parse_cli_score_int(raw_score);
  if (!parsed_score.has_value()) {
    return {
        .entry = std::nullopt,
        .error =
            "invalid priority score '" + std::string(raw_score) + "' (expected integer 0..100)",
    };
  }
  return {
      .entry =
          LedgerPriorityScoreIpcEntry{.scorer = *normalized_scorer, .score = parsed_score->value()},
      .error = {},
  };
}

int wire_status_sort_rank(std::string_view const status) noexcept {
  if (status == "in_progress") {
    return 0;
  }
  if (status == "open") {
    return 1;
  }
  if (status == "done") {
    return 2;
  }
  if (status == "archived") {
    return 3;
  }
  return 4;
}

LedgerPrioritySummary wire_priority_summary(ledger_wire::LedgerItemWire const& item) noexcept {
  LedgerPrioritySummary summary;
  for (ledger_wire::LedgerPriorityScoreWire const& entry : item.priority_scores()) {
    if (entry.score() >= LedgerPriorityScore::MIN_VALUE &&
        entry.score() <= LedgerPriorityScore::MAX_VALUE) {
      summary.sum += static_cast<std::uint64_t>(entry.score());
      ++summary.count;
    }
  }
  return summary;
}

std::optional<int> wire_scorer_score(ledger_wire::LedgerItemWire const& item,
                                     std::string_view const scorer) noexcept {
  for (ledger_wire::LedgerPriorityScoreWire const& entry : item.priority_scores()) {
    if (entry.scorer() == scorer) {
      return entry.score();
    }
  }
  return std::nullopt;
}

std::optional<std::string> sort_snapshot_wire_items(ledger_wire::LedgerSnapshotEvent& snap,
                                                    std::string_view const sort_mode) {
  if (sort_mode.empty() || sort_mode == "priority" || sort_mode == "avg" ||
      sort_mode == "average") {
    return std::nullopt;
  }
  std::vector<ledger_wire::LedgerItemWire> items;
  items.reserve(static_cast<std::size_t>(snap.items_size()));
  for (ledger_wire::LedgerItemWire const& item : snap.items()) {
    items.push_back(item);
  }
  if (sort_mode == "recent") {
    std::ranges::stable_sort(
        items, [](ledger_wire::LedgerItemWire const& lhs, ledger_wire::LedgerItemWire const& rhs) {
          int const lhs_rank = wire_status_sort_rank(lhs.status());
          int const rhs_rank = wire_status_sort_rank(rhs.status());
          if (lhs_rank != rhs_rank) {
            return lhs_rank < rhs_rank;
          }
          if (lhs.updated_at_ms() != rhs.updated_at_ms()) {
            return lhs.updated_at_ms() > rhs.updated_at_ms();
          }
          return lhs.id() > rhs.id();
        });
  } else {
    std::optional<std::string> const target_scorer = normalize_ledger_priority_scorer(sort_mode);
    if (!target_scorer.has_value()) {
      return "invalid sort mode: " + std::string(sort_mode);
    }
    std::ranges::stable_sort(
        items, [&](ledger_wire::LedgerItemWire const& lhs, ledger_wire::LedgerItemWire const& rhs) {
          int const lhs_rank = wire_status_sort_rank(lhs.status());
          int const rhs_rank = wire_status_sort_rank(rhs.status());
          if (lhs_rank != rhs_rank) {
            return lhs_rank < rhs_rank;
          }
          std::optional<int> const lhs_specific = wire_scorer_score(lhs, *target_scorer);
          std::optional<int> const rhs_specific = wire_scorer_score(rhs, *target_scorer);
          if (lhs_specific.has_value() != rhs_specific.has_value()) {
            return lhs_specific.has_value();
          }
          if (lhs_specific.has_value() && *lhs_specific != *rhs_specific) {
            return *lhs_specific > *rhs_specific;
          }
          LedgerPrioritySummary const lhs_avg = wire_priority_summary(lhs);
          LedgerPrioritySummary const rhs_avg = wire_priority_summary(rhs);
          if (lhs_avg.has_score() != rhs_avg.has_score()) {
            return lhs_avg.has_score();
          }
          if (lhs_avg.has_score()) {
            std::uint64_t const lhs_w = lhs_avg.sum * static_cast<std::uint64_t>(rhs_avg.count);
            std::uint64_t const rhs_w = rhs_avg.sum * static_cast<std::uint64_t>(lhs_avg.count);
            if (lhs_w != rhs_w) {
              return lhs_w > rhs_w;
            }
          }
          if (lhs.updated_at_ms() != rhs.updated_at_ms()) {
            return lhs.updated_at_ms() > rhs.updated_at_ms();
          }
          return lhs.id() > rhs.id();
        });
  }
  snap.clear_items();
  for (ledger_wire::LedgerItemWire& item : items) {
    *snap.add_items() = std::move(item);
  }
  return std::nullopt;
}

std::uint32_t read_env_spawn_depth() {
  char const* const raw = std::getenv("MOE_SPAWN_DEPTH");
  if (!env_non_empty(raw)) {
    return 0U;
  }
  std::string_view const view(raw);
  std::uint32_t value = 0U;
  auto const [ptr, ec] = std::from_chars(view.data(), view.data() + view.size(), value);
  if (ec != std::errc{} || ptr != view.data() + view.size()) {
    return 0U;
  }
  return value;
}

std::optional<PaneId> read_env_pane_id() {
  char const* const raw = std::getenv("MOE_PANE_ID");
  if (!env_non_empty(raw)) {
    return std::nullopt;
  }
  std::string_view const view(raw);
  std::uint64_t value = 0U;
  auto const [ptr, ec] = std::from_chars(view.data(), view.data() + view.size(), value);
  if (ec != std::errc{} || ptr != view.data() + view.size()) {
    return std::nullopt;
  }
  return PaneId::from_value(value);
}

void print_ledger_usage(std::ostream& out) {
  out << "usage:\n"
         "  moe ledger add --title <text> [--details <text> | --details-file <path>]\n"
         "                 [--repo <path> | --global] [--branch <name>] [--tag <tag>]...\n"
         "                 [--by <author>] [--score <0-100|scorer=0-100>]...\n"
         "                 [--model <name> | --scorer <name> | --human] [--json]\n"
         "  moe ledger list [--status open|in_progress|done|archived|all] [--repo <path>]\n"
         "                  [--sort priority|recent|human|<model>] [--json]\n"
         "  moe ledger show <id> [--json]\n"
         "  moe ledger score <id> (<0-100> | --clear) [--model <name> | --scorer <name> |\n"
         "                         --human] [--json]\n"
         "  moe ledger update <id> [--title <text>] [--details <text> | --details-file <path>]\n"
         "                         [--repo <path> | --global] [--branch <name>]\n"
         "                         [--tag <tag>]... [--status <status>]\n"
         "                         [--score <0-100|scorer=0-100>]... [--clear-score <scorer>]...\n"
         "                         [--model <name> | --scorer <name> | --human] [--json]\n"
         "  moe ledger done <id> [--json]\n"
         "  moe ledger archive <id> [--json]\n"
         "  moe ledger reopen <id> [--json]\n"
         "  moe ledger delete <id> [--json]\n";
}

void print_spawn_usage(std::ostream& out) {
  out << "usage:\n"
         "  moe spawn [--branch <name> [--repo <path>] | --tray <tray-key-or-path>]\n"
         "            [--provider codex|agy|claude|zsh] [--mode agent|discussion]\n"
         "            [--prompt <text> | --prompt-file <path> | --prompt-stdin]\n"
         "            [--ledger-id <ldg-id>] [--focus] [--json]\n";
}

void print_repo_usage(std::ostream& out) {
  out << "usage:\n"
         "  moe repo list [--json]\n"
         "  moe repo nickname [--repo <path-or-nickname> | --this-repo] <nickname> [--json]\n"
         "  moe repo nickname [<repo-path-or-nickname>] <nickname> [--json]\n"
         "  moe repo nickname [--repo <path-or-nickname> | --this-repo] --clear [--json]\n";
}

void print_moe_usage(std::ostream& out) {
  out << "usage: moe <ledger|spawn|trays|repo|help> [args...]\n\n";
  print_ledger_usage(out);
  out << '\n';
  print_spawn_usage(out);
  out << '\n';
  print_repo_usage(out);
  out << "\n  moe trays [--json]\n";
}

void print_ledger_item_human(ledger_wire::LedgerItemWire const& item, bool const verbose) {
  LedgerPrioritySummary const priority = wire_priority_summary(item);
  std::cout << item.id() << " [" << item.status_label() << "]";
  if (priority.has_score()) {
    std::cout << " [P:" << format_ledger_priority_score(priority) << "]";
  }
  std::cout << " " << item.title();
  if (!item.created_by().empty()) {
    std::cout << " (by " << item.created_by() << ")";
  }
  if (!item.repository_root().empty()) {
    std::cout << " [" << format_repo_short_label(item.repository_root()) << "]";
  }
  std::cout << '\n';
  if (!verbose) {
    return;
  }
  if (priority.has_score()) {
    std::cout << "  priority: " << format_ledger_priority_score(priority) << " (";
    for (int i = 0; i < item.priority_scores_size(); ++i) {
      if (i > 0) {
        std::cout << ", ";
      }
      std::cout << item.priority_scores(i).scorer() << ": " << item.priority_scores(i).score();
    }
    std::cout << ")\n";
  }
  if (!item.repository_root().empty()) {
    std::cout << "  repo: " << item.repository_root() << '\n';
  }
  if (!item.suggested_branch().empty()) {
    std::cout << "  branch: " << item.suggested_branch() << '\n';
  } else if (!item.auto_branch().empty()) {
    std::cout << "  auto-branch: " << item.auto_branch() << '\n';
  }
  if (item.tags_size() > 0) {
    std::cout << "  tags: ";
    for (int i = 0; i < item.tags_size(); ++i) {
      if (i > 0) {
        std::cout << ", ";
      }
      std::cout << item.tags(i);
    }
    std::cout << '\n';
  }
  if (!item.linked_tray_key().empty()) {
    std::cout << "  tray: " << item.linked_tray_key() << '\n';
  }
  if (!item.linked_session_id().empty()) {
    std::cout << "  session: " << item.linked_session_id() << '\n';
  }
  if (!item.details().empty()) {
    std::cout << "\n" << item.details() << "\n";
  }
}

bool parse_item_wire(std::string_view const json, ledger_wire::LedgerItemWire& out) {
  google::protobuf::json::ParseOptions options;
  options.ignore_unknown_fields = true;
  return google::protobuf::json::JsonStringToMessage(json, &out, options).ok();
}

bool parse_snapshot_wire(std::string_view const json, ledger_wire::LedgerSnapshotEvent& out) {
  google::protobuf::json::ParseOptions options;
  options.ignore_unknown_fields = true;
  return google::protobuf::json::JsonStringToMessage(json, &out, options).ok();
}

int execute_ledger_update_cli(std::string_view const subcmd, LedgerUpdateIpcRequest const& req,
                              bool const json_output) {
  if (std::optional<IpcJsonResult> const ipc = send_ledger_update_ipc(req); ipc.has_value()) {
    if (!ipc->ok) {
      std::cerr << "moe ledger " << subcmd << ": " << ipc->error << '\n';
      return 1;
    }
    if (json_output) {
      std::cout << ipc->json << '\n';
    } else {
      ledger_wire::LedgerItemWire wire;
      if (parse_item_wire(ipc->json, wire)) {
        print_ledger_item_human(wire, false);
      } else {
        std::cout << ipc->json << '\n';
      }
    }
    return 0;
  }

  LedgerManager manager = LedgerManager::load_or_recover(LedgerStore::default_directory());
  LedgerUpdateRequest update_req{
      .id = LedgerItemId(req.item_id),
      .title = req.title,
      .details = req.details,
      .repository_root = req.repository_root,
      .suggested_branch = req.suggested_branch,
      .tags = req.tags,
      .set_priority_scores = {},
      .clear_priority_scores = req.clear_priority_scores,
  };
  update_req.set_priority_scores.reserve(req.set_priority_scores.size());
  for (LedgerPriorityScoreIpcEntry const& entry : req.set_priority_scores) {
    std::optional<LedgerPriorityScore> const parsed_score =
        LedgerPriorityScore::from_int(entry.score);
    if (!parsed_score.has_value()) {
      std::cerr << "moe ledger " << subcmd << ": priority score must be an integer from 0 to 100\n";
      return 2;
    }
    update_req.set_priority_scores.push_back(
        LedgerPriorityScoreEntry{.scorer = entry.scorer, .score = *parsed_score});
  }
  if (req.status.has_value()) {
    std::optional<LedgerItemStatus> const parsed = parse_ledger_item_status(*req.status);
    if (!parsed.has_value()) {
      std::cerr << "moe ledger: invalid status: " << *req.status << '\n';
      return 2;
    }
    update_req.status = parsed;
  }
  LedgerMutationResult const updated = manager.update(update_req, current_ledger_timestamp_ms());
  if (!updated.ok || !updated.item.has_value()) {
    std::cerr << "moe ledger " << subcmd << ": " << updated.error.value_or("failed") << '\n';
    return 1;
  }
  std::string const json = serialize_ledger_item_json(*updated.item).value_or("{}");
  if (json_output) {
    std::cout << json << '\n';
  } else {
    ledger_wire::LedgerItemWire wire;
    if (parse_item_wire(json, wire)) {
      print_ledger_item_human(wire, false);
    }
  }
  return 0;
}

int run_ledger_subcommands(std::span<std::string_view const> const args) {
  if (args.empty() || args[0] == "--help" || args[0] == "-h" || args[0] == "help") {
    print_ledger_usage(std::cout);
    return 0;
  }
  std::string_view const subcmd = args[0];
  std::span<std::string_view const> const rest = args.subspan(1U);

  auto require_value = [&](std::size_t& idx,
                           std::string_view const flag) -> std::optional<std::string_view> {
    if (idx + 1U >= rest.size()) {
      std::cerr << "moe ledger: missing value for " << flag << '\n';
      return std::nullopt;
    }
    ++idx;
    return rest[idx];
  };

  if (subcmd == "add") {
    LedgerAddIpcRequest req;
    bool global_scope = false;
    bool json_output = false;
    bool repo_explicit = false;
    bool by_explicit = false;
    std::optional<std::string> explicit_scorer;
    std::vector<std::string> raw_scores;
    std::vector<std::string> positional;
    for (std::size_t i = 0U; i < rest.size(); ++i) {
      std::string_view const arg = rest[i];
      if (arg == "--title" || arg == "-t") {
        auto val = require_value(i, arg);
        if (!val.has_value()) {
          return 2;
        }
        req.title = std::string(*val);
      } else if (arg == "--details" || arg == "-d") {
        auto val = require_value(i, arg);
        if (!val.has_value()) {
          return 2;
        }
        req.details = std::string(*val);
      } else if (arg == "--details-file") {
        auto val = require_value(i, arg);
        if (!val.has_value()) {
          return 2;
        }
        try {
          req.details = read_file_contents(std::filesystem::path(*val));
        } catch (std::exception const& err) {
          std::cerr << "moe ledger: " << err.what() << '\n';
          return 1;
        }
      } else if (arg == "--details-stdin") {
        req.details = read_stdin_contents();
      } else if (arg == "--repo") {
        auto val = require_value(i, arg);
        if (!val.has_value()) {
          return 2;
        }
        req.repository_root = resolve_cli_repo_argument(*val);
        repo_explicit = true;
      } else if (arg == "--global") {
        global_scope = true;
        repo_explicit = true;
        req.repository_root.clear();
      } else if (arg == "--branch") {
        auto val = require_value(i, arg);
        if (!val.has_value()) {
          return 2;
        }
        req.suggested_branch = std::string(*val);
      } else if (arg == "--tag") {
        auto val = require_value(i, arg);
        if (!val.has_value()) {
          return 2;
        }
        req.tags.emplace_back(*val);
      } else if (arg == "--by") {
        auto val = require_value(i, arg);
        if (!val.has_value()) {
          return 2;
        }
        req.created_by = std::string(*val);
        by_explicit = true;
      } else if (arg == "--score") {
        auto val = require_value(i, arg);
        if (!val.has_value()) {
          return 2;
        }
        raw_scores.emplace_back(*val);
      } else if (arg == "--model" || arg == "--scorer") {
        auto val = require_value(i, arg);
        if (!val.has_value()) {
          return 2;
        }
        explicit_scorer = std::string(*val);
      } else if (arg == "--human") {
        explicit_scorer = std::string(LEDGER_HUMAN_SCORER);
      } else if (arg == "--json") {
        json_output = true;
      } else if (arg == "--help" || arg == "-h") {
        print_ledger_usage(std::cout);
        return 0;
      } else if (!arg.starts_with('-')) {
        positional.emplace_back(arg);
      } else {
        std::cerr << "moe ledger add: unknown flag: " << arg << '\n';
        return 2;
      }
    }
    if (req.title.empty() && !positional.empty()) {
      for (std::size_t idx = 0U; idx < positional.size(); ++idx) {
        if (idx > 0U) {
          req.title.push_back(' ');
        }
        req.title.append(positional[idx]);
      }
    }
    if (req.title.empty()) {
      std::cerr << "moe ledger add: --title is required\n";
      return 2;
    }
    if (!repo_explicit && !global_scope) {
      req.repository_root = detect_repository_root_from_cwd();
    }
    if (req.created_by.empty()) {
      req.created_by = detect_default_author();
    }
    if (!raw_scores.empty()) {
      std::string fallback_scorer;
      if (explicit_scorer.has_value()) {
        fallback_scorer = *explicit_scorer;
      } else if (char const* const model_env = std::getenv("MOE_AGENT_MODEL");
                 env_non_empty(model_env)) {
        fallback_scorer = model_env;
      } else if (by_explicit) {
        fallback_scorer = req.created_by;
      } else {
        fallback_scorer = detect_default_scorer();
      }
      for (std::string const& spec : raw_scores) {
        ParsedCliScoreSpec const parsed = parse_cli_score_spec(
            CliScoreSpecInput{.spec = spec, .fallback_scorer = fallback_scorer});
        if (!parsed.entry.has_value()) {
          std::cerr << "moe ledger add: " << parsed.error << '\n';
          return 2;
        }
        req.priority_scores.push_back(*parsed.entry);
      }
    }

    if (std::optional<IpcJsonResult> const ipc = send_ledger_add_ipc(req); ipc.has_value()) {
      if (!ipc->ok) {
        std::cerr << "moe ledger add: " << ipc->error << '\n';
        return 1;
      }
      if (json_output) {
        std::cout << ipc->json << '\n';
      } else {
        ledger_wire::LedgerItemWire wire;
        if (parse_item_wire(ipc->json, wire)) {
          print_ledger_item_human(wire, false);
        } else {
          std::cout << ipc->json << '\n';
        }
      }
      return 0;
    }

    LedgerManager manager = LedgerManager::load_or_recover(LedgerStore::default_directory());
    std::vector<LedgerPriorityScoreEntry> score_entries;
    score_entries.reserve(req.priority_scores.size());
    for (LedgerPriorityScoreIpcEntry const& entry : req.priority_scores) {
      std::optional<LedgerPriorityScore> const parsed_score =
          LedgerPriorityScore::from_int(entry.score);
      if (!parsed_score.has_value()) {
        std::cerr << "moe ledger add: priority score must be an integer from 0 to 100\n";
        return 2;
      }
      score_entries.push_back(
          LedgerPriorityScoreEntry{.scorer = entry.scorer, .score = *parsed_score});
    }
    LedgerMutationResult const added = manager.add(
        LedgerAddRequest{
            .title = req.title,
            .details = req.details,
            .repository_root = req.repository_root,
            .suggested_branch = req.suggested_branch,
            .tags = req.tags,
            .created_by = req.created_by,
            .priority_scores = std::move(score_entries),
        },
        current_ledger_timestamp_ms());
    if (!added.ok || !added.item.has_value()) {
      std::cerr << "moe ledger add: " << added.error.value_or("failed") << '\n';
      return 1;
    }
    std::string const json = serialize_ledger_item_json(*added.item).value_or("{}");
    if (json_output) {
      std::cout << json << '\n';
    } else {
      ledger_wire::LedgerItemWire wire;
      if (parse_item_wire(json, wire)) {
        print_ledger_item_human(wire, false);
      }
    }
    return 0;
  }

  if (subcmd == "list" || subcmd == "ls") {
    LedgerListIpcRequest req;
    std::string sort_mode = "priority";
    bool json_output = false;
    for (std::size_t i = 0U; i < rest.size(); ++i) {
      std::string_view const arg = rest[i];
      if (arg == "--status") {
        auto val = require_value(i, arg);
        if (!val.has_value()) {
          return 2;
        }
        req.status = std::string(*val);
      } else if (arg == "--repo") {
        auto val = require_value(i, arg);
        if (!val.has_value()) {
          return 2;
        }
        req.repository_root = resolve_cli_repo_argument(*val);
      } else if (arg == "--this-repo") {
        std::string const detected = detect_repository_root_from_cwd();
        if (!detected.empty()) {
          req.repository_root = detected;
        }
      } else if (arg == "--sort") {
        auto val = require_value(i, arg);
        if (!val.has_value()) {
          return 2;
        }
        sort_mode = std::string(*val);
      } else if (arg == "--json") {
        json_output = true;
      } else if (arg == "--help" || arg == "-h") {
        print_ledger_usage(std::cout);
        return 0;
      } else {
        std::cerr << "moe ledger list: unknown flag: " << arg << '\n';
        return 2;
      }
    }
    if (sort_mode != "priority" && sort_mode != "avg" && sort_mode != "average" &&
        sort_mode != "recent" && !normalize_ledger_priority_scorer(sort_mode).has_value()) {
      std::cerr << "moe ledger list: invalid sort mode: " << sort_mode << '\n';
      return 2;
    }

    std::string snapshot_json;
    if (std::optional<IpcJsonResult> const ipc = send_ledger_list_ipc(req); ipc.has_value()) {
      if (!ipc->ok) {
        std::cerr << "moe ledger list: " << ipc->error << '\n';
        return 1;
      }
      snapshot_json = ipc->json;
    } else {
      LedgerManager const manager =
          LedgerManager::load_or_recover(LedgerStore::default_directory());
      std::optional<LedgerItemStatus> status_filter;
      if (req.status.has_value() && !req.status->empty() && *req.status != "all") {
        status_filter = parse_ledger_item_status(*req.status);
        if (!status_filter.has_value()) {
          std::cerr << "moe ledger list: invalid status: " << *req.status << '\n';
          return 2;
        }
      }
      std::optional<std::string_view> repo_filter =
          req.repository_root.has_value() ? std::optional<std::string_view>(*req.repository_root)
                                          : std::nullopt;
      std::vector<LedgerItem> const items = manager.filter(status_filter, repo_filter);
      snapshot_json = serialize_ledger_snapshot_json(manager.revision(), manager.counts(), items)
                          .value_or("{}");
    }

    ledger_wire::LedgerSnapshotEvent snap;
    bool const parsed_snap = parse_snapshot_wire(snapshot_json, snap);
    if (parsed_snap) {
      if (std::optional<std::string> const sort_error = sort_snapshot_wire_items(snap, sort_mode);
          sort_error.has_value()) {
        std::cerr << "moe ledger list: " << *sort_error << '\n';
        return 2;
      }
    }
    if (json_output) {
      if (parsed_snap && sort_mode != "priority" && sort_mode != "avg" && sort_mode != "average") {
        std::string sorted_json;
        google::protobuf::json::PrintOptions opts;
        opts.always_print_fields_with_no_presence = true;
        if (google::protobuf::json::MessageToJsonString(snap, &sorted_json, opts).ok()) {
          std::cout << sorted_json << '\n';
          return 0;
        }
      }
      std::cout << snapshot_json << '\n';
      return 0;
    }
    if (!parsed_snap) {
      std::cout << snapshot_json << '\n';
      return 0;
    }
    if (snap.items_size() == 0) {
      std::cout << "(no ledger items)\n";
      return 0;
    }
    for (ledger_wire::LedgerItemWire const& item : snap.items()) {
      print_ledger_item_human(item, false);
    }
    return 0;
  }

  if (subcmd == "show") {
    std::string item_id;
    bool json_output = false;
    for (std::string_view const arg : rest) {
      if (arg == "--json") {
        json_output = true;
      } else if (arg == "--help" || arg == "-h") {
        print_ledger_usage(std::cout);
        return 0;
      } else if (!arg.starts_with('-') && item_id.empty()) {
        item_id = std::string(arg);
      } else {
        std::cerr << "moe ledger show: unexpected argument: " << arg << '\n';
        return 2;
      }
    }
    if (item_id.empty()) {
      std::cerr << "moe ledger show: item id is required\n";
      return 2;
    }
    std::string snapshot_json;
    if (std::optional<IpcJsonResult> const ipc = send_ledger_list_ipc({});
        ipc.has_value() && ipc->ok) {
      snapshot_json = ipc->json;
    } else {
      LedgerManager const manager =
          LedgerManager::load_or_recover(LedgerStore::default_directory());
      snapshot_json =
          serialize_ledger_snapshot_json(manager.revision(), manager.counts(), manager.items())
              .value_or("{}");
    }
    ledger_wire::LedgerSnapshotEvent snap;
    if (parse_snapshot_wire(snapshot_json, snap)) {
      for (ledger_wire::LedgerItemWire const& item : snap.items()) {
        if (item.id() == item_id) {
          if (json_output) {
            std::string json;
            google::protobuf::json::PrintOptions opts;
            opts.always_print_fields_with_no_presence = true;
            static_cast<void>(google::protobuf::json::MessageToJsonString(item, &json, opts));
            std::cout << json << '\n';
          } else {
            print_ledger_item_human(item, true);
          }
          return 0;
        }
      }
    }
    std::cerr << "moe ledger show: item not found: " << item_id << '\n';
    return 1;
  }

  if (subcmd == "score") {
    LedgerUpdateIpcRequest req;
    bool json_output = false;
    bool clear_score = false;
    std::optional<std::string> raw_score;
    std::optional<std::string> explicit_scorer;
    for (std::size_t i = 0U; i < rest.size(); ++i) {
      std::string_view const arg = rest[i];
      if (arg == "--model" || arg == "--scorer") {
        auto val = require_value(i, arg);
        if (!val.has_value()) {
          return 2;
        }
        explicit_scorer = std::string(*val);
      } else if (arg == "--human") {
        explicit_scorer = std::string(LEDGER_HUMAN_SCORER);
      } else if (arg == "--score") {
        auto val = require_value(i, arg);
        if (!val.has_value()) {
          return 2;
        }
        raw_score = std::string(*val);
      } else if (arg == "--clear") {
        clear_score = true;
      } else if (arg == "--json") {
        json_output = true;
      } else if (arg == "--help" || arg == "-h") {
        print_ledger_usage(std::cout);
        return 0;
      } else if (!arg.starts_with('-') && req.item_id.empty()) {
        req.item_id = std::string(arg);
      } else if ((!arg.starts_with('-') || looks_like_integer_token(arg)) &&
                 !raw_score.has_value()) {
        raw_score = std::string(arg);
      } else {
        std::cerr << "moe ledger score: unexpected argument: " << arg << '\n';
        return 2;
      }
    }
    if (req.item_id.empty()) {
      std::cerr << "moe ledger score: item id is required\n";
      return 2;
    }
    if (clear_score && raw_score.has_value()) {
      std::cerr << "moe ledger score: cannot combine --clear with a score value\n";
      return 2;
    }
    if (!clear_score && !raw_score.has_value()) {
      std::cerr << "moe ledger score: score (0-100) or --clear is required\n";
      return 2;
    }
    std::string const fallback_scorer =
        explicit_scorer.has_value() ? *explicit_scorer : detect_default_scorer();
    if (clear_score) {
      std::optional<std::string> const normalized =
          normalize_ledger_priority_scorer(fallback_scorer);
      if (!normalized.has_value()) {
        std::cerr << "moe ledger score: invalid priority scorer: " << fallback_scorer << '\n';
        return 2;
      }
      req.clear_priority_scores.push_back(*normalized);
    } else {
      ParsedCliScoreSpec const parsed = parse_cli_score_spec(
          CliScoreSpecInput{.spec = *raw_score, .fallback_scorer = fallback_scorer});
      if (!parsed.entry.has_value()) {
        std::cerr << "moe ledger score: " << parsed.error << '\n';
        return 2;
      }
      req.set_priority_scores.push_back(*parsed.entry);
    }
    return execute_ledger_update_cli(subcmd, req, json_output);
  }

  if (subcmd == "done" || subcmd == "archive" || subcmd == "reopen" || subcmd == "update") {
    LedgerUpdateIpcRequest req;
    bool json_output = false;
    std::vector<std::string> tags;
    bool tags_set = false;
    std::optional<std::string> explicit_scorer;
    std::vector<std::string> raw_scores;
    if (subcmd == "done") {
      req.status = "done";
    } else if (subcmd == "archive") {
      req.status = "archived";
    } else if (subcmd == "reopen") {
      req.status = "open";
    }
    for (std::size_t i = 0U; i < rest.size(); ++i) {
      std::string_view const arg = rest[i];
      if (arg == "--title" || arg == "-t") {
        auto val = require_value(i, arg);
        if (!val.has_value()) {
          return 2;
        }
        req.title = std::string(*val);
      } else if (arg == "--details" || arg == "-d") {
        auto val = require_value(i, arg);
        if (!val.has_value()) {
          return 2;
        }
        req.details = std::string(*val);
      } else if (arg == "--details-file") {
        auto val = require_value(i, arg);
        if (!val.has_value()) {
          return 2;
        }
        try {
          req.details = read_file_contents(std::filesystem::path(*val));
        } catch (std::exception const& err) {
          std::cerr << "moe ledger: " << err.what() << '\n';
          return 1;
        }
      } else if (arg == "--repo") {
        auto val = require_value(i, arg);
        if (!val.has_value()) {
          return 2;
        }
        req.repository_root = resolve_cli_repo_argument(*val);
      } else if (arg == "--global") {
        req.repository_root = std::string{};
      } else if (arg == "--branch") {
        auto val = require_value(i, arg);
        if (!val.has_value()) {
          return 2;
        }
        req.suggested_branch = std::string(*val);
      } else if (arg == "--tag") {
        auto val = require_value(i, arg);
        if (!val.has_value()) {
          return 2;
        }
        tags_set = true;
        tags.emplace_back(*val);
      } else if (arg == "--status") {
        auto val = require_value(i, arg);
        if (!val.has_value()) {
          return 2;
        }
        req.status = std::string(*val);
      } else if (arg == "--score") {
        auto val = require_value(i, arg);
        if (!val.has_value()) {
          return 2;
        }
        raw_scores.emplace_back(*val);
      } else if (arg == "--clear-score") {
        auto val = require_value(i, arg);
        if (!val.has_value()) {
          return 2;
        }
        std::optional<std::string> const normalized = normalize_ledger_priority_scorer(*val);
        if (!normalized.has_value()) {
          std::cerr << "moe ledger " << subcmd << ": invalid priority scorer: " << *val << '\n';
          return 2;
        }
        req.clear_priority_scores.push_back(*normalized);
      } else if (arg == "--model" || arg == "--scorer") {
        auto val = require_value(i, arg);
        if (!val.has_value()) {
          return 2;
        }
        explicit_scorer = std::string(*val);
      } else if (arg == "--human") {
        explicit_scorer = std::string(LEDGER_HUMAN_SCORER);
      } else if (arg == "--json") {
        json_output = true;
      } else if (arg == "--help" || arg == "-h") {
        print_ledger_usage(std::cout);
        return 0;
      } else if (!arg.starts_with('-') && req.item_id.empty()) {
        req.item_id = std::string(arg);
      } else {
        std::cerr << "moe ledger " << subcmd << ": unexpected argument: " << arg << '\n';
        return 2;
      }
    }
    if (tags_set) {
      req.tags = std::move(tags);
    }
    if (req.item_id.empty()) {
      std::cerr << "moe ledger " << subcmd << ": item id is required\n";
      return 2;
    }
    if (!raw_scores.empty()) {
      std::string const fallback_scorer =
          explicit_scorer.has_value() ? *explicit_scorer : detect_default_scorer();
      for (std::string const& spec : raw_scores) {
        ParsedCliScoreSpec const parsed = parse_cli_score_spec(
            CliScoreSpecInput{.spec = spec, .fallback_scorer = fallback_scorer});
        if (!parsed.entry.has_value()) {
          std::cerr << "moe ledger " << subcmd << ": " << parsed.error << '\n';
          return 2;
        }
        req.set_priority_scores.push_back(*parsed.entry);
      }
    }
    return execute_ledger_update_cli(subcmd, req, json_output);
  }

  if (subcmd == "delete" || subcmd == "rm") {
    std::string item_id;
    bool json_output = false;
    for (std::string_view const arg : rest) {
      if (arg == "--json") {
        json_output = true;
      } else if (!arg.starts_with('-') && item_id.empty()) {
        item_id = std::string(arg);
      } else {
        std::cerr << "moe ledger delete: unexpected argument: " << arg << '\n';
        return 2;
      }
    }
    if (item_id.empty()) {
      std::cerr << "moe ledger delete: item id is required\n";
      return 2;
    }
    if (std::optional<IpcJsonResult> const ipc = send_ledger_delete_ipc(item_id); ipc.has_value()) {
      if (!ipc->ok) {
        std::cerr << "moe ledger delete: " << ipc->error << '\n';
        return 1;
      }
      std::cout << (json_output ? ipc->json : ("Deleted " + item_id)) << '\n';
      return 0;
    }
    LedgerManager manager = LedgerManager::load_or_recover(LedgerStore::default_directory());
    if (!manager.remove(LedgerItemId(item_id))) {
      std::cerr << "moe ledger delete: item not found: " << item_id << '\n';
      return 1;
    }
    std::cout << (json_output ? R"({"deleted":true})" : ("Deleted " + item_id)) << '\n';
    return 0;
  }

  std::cerr << "moe ledger: unknown subcommand: " << subcmd << '\n';
  print_ledger_usage(std::cerr);
  return 2;
}

int run_spawn_subcommand(std::span<std::string_view const> const args) {
  SpawnAgentIpcRequest req;
  req.provider = "codex";
  req.dispatch_mode = "agent";
  bool json_output = false;

  auto require_value = [&](std::size_t& idx,
                           std::string_view const flag) -> std::optional<std::string_view> {
    if (idx + 1U >= args.size()) {
      std::cerr << "moe spawn: missing value for " << flag << '\n';
      return std::nullopt;
    }
    ++idx;
    return args[idx];
  };

  for (std::size_t i = 0U; i < args.size(); ++i) {
    std::string_view const arg = args[i];
    if (arg == "--help" || arg == "-h") {
      print_spawn_usage(std::cout);
      return 0;
    }
    if (arg == "--repo") {
      auto val = require_value(i, arg);
      if (!val.has_value()) {
        return 2;
      }
      req.repository_root = resolve_cli_repo_argument(*val);
    } else if (arg == "--branch" || arg == "-b") {
      auto val = require_value(i, arg);
      if (!val.has_value()) {
        return 2;
      }
      req.branch = std::string(*val);
    } else if (arg == "--tray") {
      auto val = require_value(i, arg);
      if (!val.has_value()) {
        return 2;
      }
      req.target_tray_key = std::string(*val);
    } else if (arg == "--provider" || arg == "-p") {
      auto val = require_value(i, arg);
      if (!val.has_value()) {
        return 2;
      }
      req.provider = std::string(*val);
    } else if (arg == "--mode") {
      auto val = require_value(i, arg);
      if (!val.has_value()) {
        return 2;
      }
      req.dispatch_mode = std::string(*val);
    } else if (arg == "--prompt") {
      auto val = require_value(i, arg);
      if (!val.has_value()) {
        return 2;
      }
      req.prompt = std::string(*val);
    } else if (arg == "--prompt-file") {
      auto val = require_value(i, arg);
      if (!val.has_value()) {
        return 2;
      }
      try {
        req.prompt = read_file_contents(std::filesystem::path(*val));
      } catch (std::exception const& err) {
        std::cerr << "moe spawn: " << err.what() << '\n';
        return 1;
      }
    } else if (arg == "--prompt-stdin") {
      req.prompt = read_stdin_contents();
    } else if (arg == "--ledger-id") {
      auto val = require_value(i, arg);
      if (!val.has_value()) {
        return 2;
      }
      req.ledger_item_id = std::string(*val);
    } else if (arg == "--focus") {
      req.focus = true;
    } else if (arg == "--json") {
      json_output = true;
    } else {
      std::cerr << "moe spawn: unknown argument: " << arg << '\n';
      return 2;
    }
  }

  if (char const* const provider_env = std::getenv("MOE_AGENT_PROVIDER");
      env_non_empty(provider_env)) {
    req.caller_provider = provider_env;
  }
  if (char const* const tray_env = std::getenv("MOE_TRAY_KEY"); env_non_empty(tray_env)) {
    req.caller_tray_key = tray_env;
  }
  req.caller_pane_id = read_env_pane_id();
  req.caller_spawn_depth = read_env_spawn_depth();

  if (req.branch.empty() && req.target_tray_key.empty() && req.caller_tray_key.empty()) {
    std::cerr << "moe spawn: pass --branch <name> (new worktree tray) or --tray <tray-key>\n";
    return 2;
  }
  if (!req.branch.empty() && req.repository_root.empty()) {
    req.repository_root = detect_repository_root_from_cwd();
  }

  std::optional<IpcJsonResult> const ipc = send_spawn_agent_ipc(req);
  if (!ipc.has_value()) {
    std::cerr << "moe spawn: unable to connect to MOE_WORKSPACE_SOCKET (run inside a live MOE "
                 "session)\n";
    return 1;
  }
  if (!ipc->ok) {
    if (json_output && !ipc->json.empty()) {
      std::cout << ipc->json << '\n';
    }
    std::cerr << "moe spawn: " << (ipc->error.empty() ? "request failed" : ipc->error) << '\n';
    return 1;
  }
  std::cout << ipc->json << '\n';
  return 0;
}

int run_repo_subcommands(std::span<std::string_view const> const args) {
  if (args.empty() || args[0] == "--help" || args[0] == "-h" || args[0] == "help") {
    print_repo_usage(std::cout);
    return 0;
  }
  std::string_view const subcmd = args[0];
  std::span<std::string_view const> const rest = args.subspan(1U);

  auto require_value = [&](std::size_t& idx,
                           std::string_view const flag) -> std::optional<std::string_view> {
    if (idx + 1U >= rest.size()) {
      std::cerr << "moe repo: missing value for " << flag << '\n';
      return std::nullopt;
    }
    ++idx;
    return rest[idx];
  };

  if (subcmd == "list" || subcmd == "ls") {
    bool json_output = false;
    for (std::string_view const arg : rest) {
      if (arg == "--json") {
        json_output = true;
      } else if (arg == "--help" || arg == "-h") {
        print_repo_usage(std::cout);
        return 0;
      } else {
        std::cerr << "moe repo list: unknown argument: " << arg << '\n';
        return 2;
      }
    }
    try {
      persistence::WorktreeRegistry const registry =
          WorktreeRegistryStore(WorktreeRegistryStore::default_registry_path()).load();
      if (json_output) {
        std::string out = R"({"repositories":[)";
        for (int idx = 0; idx < registry.repositories_size(); ++idx) {
          if (idx > 0) {
            out.push_back(',');
          }
          persistence::Repository const& repo = registry.repositories(idx);
          out.append(R"({"rootPath":)");
          append_cli_json_string(out, repo.root_path());
          out.append(R"(,"nickname":)");
          append_cli_json_string(out, repo.nickname());
          out.append(R"(,"worktreeCount":)");
          out.append(std::to_string(repo.worktrees_size()));
          out.push_back('}');
        }
        out.append("]}");
        std::cout << out << '\n';
        return 0;
      }
      if (registry.repositories().empty()) {
        std::cout << "(no registered repositories)\n";
        return 0;
      }
      for (persistence::Repository const& repo : registry.repositories()) {
        std::cout << (repo.nickname().empty() ? "-" : repo.nickname()) << "  " << repo.root_path()
                  << '\n';
      }
      return 0;
    } catch (std::exception const& err) {
      std::cerr << "moe repo list: " << err.what() << '\n';
      return 1;
    }
  }

  if (subcmd == "nickname" || subcmd == "nick" || subcmd == "rename") {
    std::string repo_arg;
    bool this_repo = false;
    bool clear_nickname = false;
    bool json_output = false;
    std::vector<std::string> positional;
    for (std::size_t i = 0U; i < rest.size(); ++i) {
      std::string_view const arg = rest[i];
      if (arg == "--repo") {
        auto val = require_value(i, arg);
        if (!val.has_value()) {
          return 2;
        }
        repo_arg = std::string(*val);
      } else if (arg == "--this-repo") {
        this_repo = true;
      } else if (arg == "--clear") {
        clear_nickname = true;
      } else if (arg == "--json") {
        json_output = true;
      } else if (arg == "--help" || arg == "-h") {
        print_repo_usage(std::cout);
        return 0;
      } else if (!arg.starts_with('-')) {
        positional.emplace_back(arg);
      } else {
        std::cerr << "moe repo nickname: unknown flag: " << arg << '\n';
        return 2;
      }
    }

    std::string nickname;
    if (clear_nickname) {
      if (repo_arg.empty() && !this_repo && positional.size() == 1U) {
        repo_arg = positional[0];
      } else if (!positional.empty()) {
        std::cerr << "moe repo nickname: unexpected argument with --clear\n";
        return 2;
      }
    } else if (!repo_arg.empty() || this_repo) {
      if (positional.size() != 1U) {
        std::cerr << "moe repo nickname: nickname is required (or pass --clear)\n";
        return 2;
      }
      nickname = positional[0];
    } else if (positional.size() == 1U) {
      nickname = positional[0];
    } else if (positional.size() == 2U) {
      repo_arg = positional[0];
      nickname = positional[1];
    } else {
      std::cerr << "moe repo nickname: expected [<repo>] <nickname> or --clear\n";
      print_repo_usage(std::cerr);
      return 2;
    }

    if (repo_arg.empty()) {
      repo_arg = detect_repository_root_from_cwd();
    } else {
      repo_arg = resolve_cli_repo_argument(repo_arg);
    }
    if (repo_arg.empty()) {
      std::cerr << "moe repo nickname: could not detect repository from cwd; pass --repo <path>\n";
      return 1;
    }

    RepositoryNicknameIpcRequest const req{
        .repository_root = repo_arg,
        .nickname = nickname,
    };
    if (std::optional<IpcJsonResult> const ipc = send_set_repository_nickname_ipc(req);
        ipc.has_value()) {
      if (!ipc->ok) {
        std::cerr << "moe repo nickname: " << ipc->error << '\n';
        return 1;
      }
      if (json_output) {
        std::cout << ipc->json << '\n';
      } else if (clear_nickname) {
        std::cout << "Cleared nickname for " << repo_arg << '\n';
      } else {
        std::cout << nickname << "  " << repo_arg << '\n';
      }
      return 0;
    }

    try {
      WorktreeRegistryStore const store(WorktreeRegistryStore::default_registry_path());
      std::string const normalized_nickname = WorktreeRegistryStore::normalize_nickname(nickname);
      store.set_repository_nickname(std::filesystem::path(repo_arg), normalized_nickname);
      if (json_output) {
        std::string json = R"({"rootPath":)";
        append_cli_json_string(json, repo_arg);
        json.append(R"(,"nickname":)");
        append_cli_json_string(json, normalized_nickname);
        json.push_back('}');
        std::cout << json << '\n';
      } else if (normalized_nickname.empty()) {
        std::cout << "Cleared nickname for " << repo_arg << '\n';
      } else {
        std::cout << normalized_nickname << "  " << repo_arg << '\n';
      }
      return 0;
    } catch (std::exception const& err) {
      std::cerr << "moe repo nickname: " << err.what() << '\n';
      return 1;
    }
  }

  std::cerr << "moe repo: unknown subcommand: " << subcmd << '\n';
  print_repo_usage(std::cerr);
  return 2;
}

int run_trays_subcommand(std::span<std::string_view const> const args) {
  for (std::string_view const arg : args) {
    if (arg == "--help" || arg == "-h") {
      std::cout << "usage: moe trays [--json]\n";
      return 0;
    }
    if (arg != "--json") {
      std::cerr << "moe trays: unknown argument: " << arg << '\n';
      return 2;
    }
  }
  std::optional<IpcJsonResult> const ipc = send_list_workspace_ipc();
  if (!ipc.has_value()) {
    std::cerr << "moe trays: unable to connect to MOE_WORKSPACE_SOCKET (run inside a live MOE "
                 "session)\n";
    return 1;
  }
  if (!ipc->ok) {
    std::cerr << "moe trays: " << ipc->error << '\n';
    return 1;
  }
  std::cout << ipc->json << '\n';
  return 0;
}

std::vector<std::string_view> tail_views(std::span<char*> const arguments,
                                         std::size_t const start_index) {
  std::vector<std::string_view> out;
  if (start_index >= arguments.size()) {
    return out;
  }
  out.reserve(arguments.size() - start_index);
  for (std::size_t i = start_index; i < arguments.size(); ++i) {
    out.emplace_back(arguments[i]);
  }
  return out;
}

}  // namespace

int run_ledger_cli_command(std::span<char*> const arguments) {
  std::vector<std::string_view> const args = tail_views(arguments, 2U);
  return run_ledger_subcommands(args);
}

int run_spawn_tray_cli_command(std::span<char*> const arguments) {
  std::vector<std::string_view> const args = tail_views(arguments, 2U);
  return run_spawn_subcommand(args);
}

int run_list_trays_cli_command(std::span<char*> const arguments) {
  std::vector<std::string_view> const args = tail_views(arguments, 2U);
  return run_trays_subcommand(args);
}

namespace {

bool parse_review_stance_flag(std::string_view const raw, ReviewFindingStanceIpcEntry& out,
                              std::string& error) {
  // Expected format: <finding_id>@<rev>:<support|dissent>[:<rationale>]
  std::size_t const at_pos = raw.find('@');
  if (at_pos == std::string_view::npos || at_pos == 0U) {
    error = "stance must use format <finding_id>@<rev>:<support|dissent>[:<rationale>]";
    return false;
  }
  std::size_t const first_colon = raw.find(':', at_pos + 1U);
  if (first_colon == std::string_view::npos || first_colon <= at_pos + 1U) {
    error = "stance missing :<support|dissent> after @<rev>";
    return false;
  }
  std::string_view const rev_view = raw.substr(at_pos + 1U, first_colon - at_pos - 1U);
  std::uint32_t rev = 0U;
  auto const [ptr, ec] = std::from_chars(rev_view.data(), rev_view.data() + rev_view.size(), rev);
  if (ec != std::errc{} || ptr != rev_view.data() + rev_view.size() || rev == 0U) {
    error = "stance resolution revision must be a positive integer";
    return false;
  }
  std::size_t const second_colon = raw.find(':', first_colon + 1U);
  std::string_view const stance_view =
      second_colon == std::string_view::npos
          ? raw.substr(first_colon + 1U)
          : raw.substr(first_colon + 1U, second_colon - first_colon - 1U);
  if (stance_view != "support" && stance_view != "dissent") {
    error = "stance must be 'support' or 'dissent'";
    return false;
  }
  out.finding_id = std::string(raw.substr(0U, at_pos));
  out.resolution_revision = rev;
  out.stance = std::string(stance_view);
  out.rationale = second_colon == std::string_view::npos
                      ? std::string{}
                      : std::string(raw.substr(second_colon + 1U));
  return true;
}

int run_review_reply_subcommand(std::span<std::string_view const> const args) {
  ReviewReplyIpcRequest req;
  if (char const* const launch_id = std::getenv("MOE_AGENT_LAUNCH_ID");
      launch_id != nullptr && launch_id[0] != '\0') {
    req.session_id = launch_id;
  }
  for (std::size_t idx = 0U; idx < args.size(); ++idx) {
    std::string_view const flag = args[idx];
    if (flag == "--help" || flag == "-h") {
      std::cout << "usage: $MOE_WORKSPACE_HELPER --review-reply"
                << " --checkpoint <id> --pass <N> --kind <fixed|rebuttal|need_user>"
                << " --summary <text> [--session-id <id>]"
                << " [--stance <finding_id>@<rev>:<support|dissent>:<rationale>]..."
                << " [--ref <path:line>]... [--test <cmd>]...\n";
      return 0;
    }
    auto next_val = [&](std::string_view& out_val) -> bool {
      if (idx + 1U >= args.size()) {
        std::cerr << "moe review-reply: missing value for " << flag << '\n';
        return false;
      }
      out_val = args[++idx];
      return true;
    };
    std::string_view val;
    if (flag == "--session-id") {
      if (!next_val(val)) {
        return 2;
      }
      req.session_id = std::string(val);
    } else if (flag == "--checkpoint") {
      if (!next_val(val)) {
        return 2;
      }
      req.checkpoint_id = std::string(val);
    } else if (flag == "--pass") {
      if (!next_val(val)) {
        return 2;
      }
      std::uint32_t parsed = 0U;
      auto const [ptr, ec] = std::from_chars(val.data(), val.data() + val.size(), parsed);
      if (ec != std::errc{} || ptr != val.data() + val.size() || parsed == 0U) {
        std::cerr << "moe review-reply: --pass must be a positive integer\n";
        return 2;
      }
      req.pass_number = parsed;
    } else if (flag == "--kind") {
      if (!next_val(val)) {
        return 2;
      }
      if (val != "fixed" && val != "rebuttal" && val != "need_user") {
        std::cerr << "moe review-reply: --kind must be fixed, rebuttal, or need_user\n";
        return 2;
      }
      req.kind = std::string(val);
    } else if (flag == "--summary") {
      if (!next_val(val)) {
        return 2;
      }
      req.summary = std::string(val);
    } else if (flag == "--stance") {
      if (!next_val(val)) {
        return 2;
      }
      ReviewFindingStanceIpcEntry entry;
      std::string parse_err;
      if (!parse_review_stance_flag(val, entry, parse_err)) {
        std::cerr << "moe review-reply: invalid --stance: " << parse_err << '\n';
        return 2;
      }
      req.finding_stances.push_back(std::move(entry));
    } else if (flag == "--ref") {
      if (!next_val(val)) {
        return 2;
      }
      req.refs.emplace_back(val);
    } else if (flag == "--test") {
      if (!next_val(val)) {
        return 2;
      }
      req.tests_run.emplace_back(val);
    } else {
      std::cerr << "moe review-reply: unknown option: " << flag << '\n';
      return 2;
    }
  }

  if (req.session_id.empty() || req.checkpoint_id.empty() || req.pass_number == 0U ||
      req.kind.empty() || req.summary.empty()) {
    std::cerr << "moe review-reply: --session-id (or MOE_AGENT_LAUNCH_ID), --checkpoint, --pass, "
                 "--kind, and --summary are required\n";
    return 2;
  }

  std::optional<IpcJsonResult> const ipc = send_review_reply_ipc(req);
  if (!ipc.has_value()) {
    std::cerr << "moe review-reply: unable to connect to MOE_WORKSPACE_SOCKET (run inside a live "
                 "MOE workspace pane)\n";
    return 1;
  }
  if (!ipc->ok) {
    std::cerr << "moe review-reply: " << (ipc->error.empty() ? "rejected by parent" : ipc->error)
              << '\n';
    return 1;
  }
  if (!ipc->json.empty()) {
    std::cout << ipc->json << '\n';
  }
  return 0;
}

}  // namespace

int run_review_reply_cli_command(std::span<char*> const arguments) {
  std::vector<std::string_view> const args = tail_views(arguments, 2U);
  return run_review_reply_subcommand(args);
}

int run_moe_cli_command(std::span<char*> const arguments) {
  std::vector<std::string_view> const args = tail_views(arguments, 2U);
  if (args.empty() || args[0] == "help" || args[0] == "--help" || args[0] == "-h") {
    print_moe_usage(std::cout);
    return 0;
  }
  std::span<std::string_view const> const rest =
      std::span<std::string_view const>(args).subspan(1U);
  if (args[0] == "ledger") {
    return run_ledger_subcommands(rest);
  }
  if (args[0] == "spawn") {
    return run_spawn_subcommand(rest);
  }
  if (args[0] == "trays") {
    return run_trays_subcommand(rest);
  }
  if (args[0] == "repo" || args[0] == "repos") {
    return run_repo_subcommands(rest);
  }
  if (args[0] == "review-reply") {
    return run_review_reply_subcommand(rest);
  }
  std::cerr << "moe: unknown subcommand: " << args[0] << '\n';
  print_moe_usage(std::cerr);
  return 2;
}

}  // namespace moe::parent
