#include <algorithm>
#include <array>
#include <charconv>
#include <exception>
#include <filesystem>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "src/base/ascii_whitespace.h"
#include "src/base/terminal_size.h"
#include "src/parent/agent/agent_session.h"
#include "src/parent/agent/agent_session_id.h"
#include "src/parent/agent/agent_session_runtime.h"
#include "src/parent/ipc/workspace_ipc_channel.h"
#include "src/parent/ledger/ledger_manager.h"
#include "src/parent/ledger/ledger_overlay.h"
#include "src/parent/ledger/ledger_types.h"
#include "src/parent/tray/tray_id_kind.h"
#include "src/parent/tray/tray_manager.h"
#include "src/parent/workspace_parent_internal.h"
#include "src/parent/workspace_parent_wire.h"
#include "src/parent/worktree/overlay/worktree_management_overlay.h"
#include "src/parent/worktree/overlay/worktree_overlay_process.h"
#include "src/parent/worktree/provision/worktree_provisioner.h"
#include "src/parent/worktree/registry/worktree_registry_store.h"

namespace moe::parent {
namespace {

void append_json_string(std::string& output, std::string_view const value) {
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

std::optional<TrayNumber> parse_anonymous_tray_key(std::string_view const tray_key) {
  constexpr std::string_view PREFIX = "anonymous:";
  if (!tray_key.starts_with(PREFIX)) {
    return std::nullopt;
  }
  std::string_view const suffix = tray_key.substr(PREFIX.size());
  int value = 0;
  auto const [ptr, ec] = std::from_chars(suffix.data(), suffix.data() + suffix.size(), value);
  if (ec != std::errc{} || ptr != suffix.data() + suffix.size()) {
    return std::nullopt;
  }
  return TrayNumber::from_int(value);
}

std::optional<std::filesystem::path> worktree_path_from_tray_key(std::string_view const tray_key) {
  constexpr std::string_view PREFIX = "worktree:";
  if (!tray_key.starts_with(PREFIX)) {
    return std::nullopt;
  }
  std::filesystem::path path(tray_key.substr(PREFIX.size()));
  if (path.empty() || !path.is_absolute()) {
    return std::nullopt;
  }
  return path;
}

bool is_path_within_directory(std::filesystem::path const& candidate,
                              std::filesystem::path const& root) {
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

std::optional<std::string> open_existing_tray_by_key(TrayManager& trays,
                                                     std::string_view const target_raw,
                                                     bool const focus) {
  std::string const trimmed = base::trim_ascii_whitespace(std::string(target_raw));
  if (trimmed.empty()) {
    return std::nullopt;
  }
  if (std::optional<TraySnapshot> const live = trays.tray_snapshot(trimmed); live.has_value()) {
    if (focus && live->id != trays.active_id()) {
      if (live->id.kind() == TrayIdKind::ANONYMOUS) {
        static_cast<void>(trays.switch_to(live->id.anonymous_number()));
      } else {
        static_cast<void>(trays.switch_to_worktree(live->id.worktree_root()));
      }
    }
    return live->id.key();
  }
  if (std::optional<TrayNumber> const number = parse_anonymous_tray_key(trimmed);
      number.has_value()) {
    TraySnapshot const snap = focus ? trays.switch_to(*number) : trays.open_in_background(*number);
    return snap.id.key();
  }
  std::optional<std::filesystem::path> worktree_path = worktree_path_from_tray_key(trimmed);
  if (!worktree_path.has_value()) {
    std::filesystem::path const direct(trimmed);
    if (direct.is_absolute()) {
      worktree_path = direct;
    }
  }
  if (worktree_path.has_value()) {
    std::error_code error;
    if (!std::filesystem::exists(*worktree_path, error)) {
      return std::nullopt;
    }
    try {
      TraySnapshot const snap = focus ? trays.switch_to_worktree(*worktree_path)
                                      : trays.open_worktree_in_background(*worktree_path);
      return snap.id.key();
    } catch (std::exception const&) {
      return std::nullopt;
    }
  }
  return std::nullopt;
}

std::string build_agent_provenance_label(TrayManager const& trays,
                                         WorkspaceServices const& services,
                                         TrayAgentSpawnRequest const& request) {
  if (request.from_agent) {
    std::string label;
    if (std::optional<AgentProvider> const caller =
            parse_agent_provider_wire_name(request.caller_provider);
        caller.has_value()) {
      label = std::string(agent_provider_display_name(*caller));
    } else if (!request.caller_provider.empty()) {
      label = request.caller_provider;
    } else {
      label = "Agent";
    }
    if (!request.caller_tray_key.empty()) {
      if (std::optional<TraySnapshot> const snap = trays.tray_snapshot(request.caller_tray_key);
          snap.has_value()) {
        std::string const tray_name = format_tray_display_name(snap->id, services);
        if (!tray_name.empty()) {
          label += " (" + tray_name + ")";
        }
      }
    }
    return label;
  }
  if (request.ledger_item_id.has_value() && !request.ledger_item_id->empty()) {
    return "Ledger " + *request.ledger_item_id;
  }
  return {};
}

TrayAgentSpawnResult spawn_error(std::string message) {
  TrayAgentSpawnResult result;
  result.ok = false;
  result.error = std::move(message);
  return result;
}

std::string serialize_spawn_result_json(TrayAgentSpawnResult const& result) {
  std::string out = R"({"ok":)";
  out.append(result.ok ? "true" : "false");
  if (!result.status.empty()) {
    out.append(R"(,"status":)");
    append_json_string(out, result.status);
  }
  if (!result.tray_key.empty()) {
    out.append(R"(,"trayKey":)");
    append_json_string(out, result.tray_key);
  }
  if (!result.branch.empty()) {
    out.append(R"(,"branch":)");
    append_json_string(out, result.branch);
  }
  if (!result.worktree_path.empty()) {
    out.append(R"(,"worktreePath":)");
    append_json_string(out, result.worktree_path);
  }
  if (!result.session_id.empty()) {
    out.append(R"(,"sessionId":)");
    append_json_string(out, result.session_id);
  }
  if (!result.discussion_id.empty()) {
    out.append(R"(,"discussionId":)");
    append_json_string(out, result.discussion_id);
  }
  if (!result.ledger_item_id.empty()) {
    out.append(R"(,"ledgerItemId":)");
    append_json_string(out, result.ledger_item_id);
  }
  if (!result.error.empty()) {
    out.append(R"(,"error":)");
    append_json_string(out, result.error);
  }
  out.push_back('}');
  return out;
}

struct ParsedPriorityScoreEntries {
  std::vector<LedgerPriorityScoreEntry> entries;
  std::optional<std::string> error = std::nullopt;
};

template <typename RawEntry>
ParsedPriorityScoreEntries parse_raw_priority_scores(
    std::vector<RawEntry> const& raw_entries, std::optional<int> const single_score = std::nullopt,
    std::string_view const single_scorer = {}) {
  ParsedPriorityScoreEntries parsed;
  parsed.entries.reserve(raw_entries.size() + (single_score.has_value() ? 1U : 0U));
  for (RawEntry const& entry : raw_entries) {
    std::optional<LedgerPriorityScore> const score = LedgerPriorityScore::from_int(entry.score);
    if (!score.has_value()) {
      parsed.error = "Priority score must be an integer from 0 to 100";
      return parsed;
    }
    std::string_view const scorer_name =
        entry.scorer.empty() ? LEDGER_HUMAN_SCORER : std::string_view(entry.scorer);
    std::optional<std::string> const normalized = normalize_ledger_priority_scorer(scorer_name);
    if (!normalized.has_value()) {
      parsed.error = "Priority scorer name must not be empty or contain invalid characters";
      return parsed;
    }
    parsed.entries.push_back(LedgerPriorityScoreEntry{.scorer = *normalized, .score = *score});
  }
  if (single_score.has_value()) {
    std::optional<LedgerPriorityScore> const score = LedgerPriorityScore::from_int(*single_score);
    if (!score.has_value()) {
      parsed.error = "Priority score must be an integer from 0 to 100";
      return parsed;
    }
    std::string_view const scorer_name =
        single_scorer.empty() ? LEDGER_HUMAN_SCORER : single_scorer;
    std::optional<std::string> const normalized = normalize_ledger_priority_scorer(scorer_name);
    if (!normalized.has_value()) {
      parsed.error = "Priority scorer name must not be empty or contain invalid characters";
      return parsed;
    }
    parsed.entries.push_back(LedgerPriorityScoreEntry{.scorer = *normalized, .score = *score});
  }
  return parsed;
}

}  // namespace

std::string ledger_preview_command(WorkspaceServices const& services) {
  return shell_quote_single(services.parent_executable.string()) + " --ledger-preview " +
         shell_quote_single(services.ledger.manager.store().directory().string()) + " {1}";
}

void reload_ledger_overlay_if_open(WorkspaceServices& services,
                                   std::optional<LedgerItemId> const& keep_id) {
  if (services.ledger.overlay == nullptr) {
    return;
  }
  LedgerPickerView const view = services.ledger.overlay->view();
  services.ledger.overlay->reload(
      view,
      build_ledger_picker_rows(services.ledger.manager, view,
                               services.worktree_display.repository_nicknames()),
      keep_id, ledger_preview_command(services));
}

std::optional<std::filesystem::path> resolve_registered_repository_root(
    WorkspaceServices const& services, std::filesystem::path const& candidate) {
  if (candidate.empty()) {
    return std::nullopt;
  }
  if (std::optional<std::filesystem::path> const by_nickname =
          services.worktree_display.find_repository_by_nickname(candidate.string());
      by_nickname.has_value()) {
    return by_nickname;
  }
  std::error_code error;
  std::filesystem::path const normalized = std::filesystem::weakly_canonical(candidate, error);
  std::filesystem::path const& resolved = error == std::error_code{} ? normalized : candidate;

  for (std::filesystem::path const& repo : services.known_repositories) {
    std::error_code repo_error;
    std::filesystem::path const canonical_repo =
        std::filesystem::weakly_canonical(repo, repo_error);
    std::filesystem::path const& repo_ref = repo_error == std::error_code{} ? canonical_repo : repo;
    if (is_path_within_directory(resolved, repo_ref)) {
      return repo_ref;
    }
  }
  return std::nullopt;
}

TrayAgentSpawnResult execute_tray_agent_spawn(TrayManager& trays,
                                              ParentCommandDispatcher& dispatcher,
                                              AgentContext& agent, WorkspaceServices& services,
                                              TrayAgentSpawnRequest const& request,
                                              base::TerminalSize const size,
                                              ParentChannels const channels) {
  bool const is_discussion_mode =
      request.dispatch_mode == LedgerDispatchMode::MULTI_AGENT_DISCUSSION;

  if (request.from_agent) {
    std::uint32_t const max_depth = configured_max_agent_spawn_depth();
    if (request.caller_spawn_depth >= max_depth) {
      return spawn_error("Agent spawn depth limit reached (" +
                         std::to_string(request.caller_spawn_depth) + "/" +
                         std::to_string(max_depth) + "); log follow-up work to the ledger instead");
    }
  }

  std::string effective_prompt = request.initial_prompt;
  std::string effective_repo = request.repository_root;
  if (base::trim_ascii_whitespace(effective_repo).empty()) {
    effective_repo.clear();
  }
  std::string effective_branch = base::trim_ascii_whitespace(request.branch);
  std::string effective_target_tray = request.target_tray_key;
  if (base::trim_ascii_whitespace(effective_target_tray).empty()) {
    effective_target_tray.clear();
  }
  std::optional<LedgerItemId> linked_ledger_id;

  if (request.ledger_item_id.has_value() && !request.ledger_item_id->empty()) {
    if (!is_valid_ledger_item_id(*request.ledger_item_id)) {
      return spawn_error("Invalid ledger item ID");
    }
    static_cast<void>(services.ledger.manager.reload_if_changed());
    LedgerItemId const id(*request.ledger_item_id);
    LedgerItem const* const item = services.ledger.manager.find(id);
    if (item == nullptr) {
      return spawn_error("Ledger item not found: " + id.value());
    }
    linked_ledger_id = id;
    if (effective_prompt.empty()) {
      effective_prompt = build_ledger_dispatch_prompt(*item);
    }
    if (effective_repo.empty() && effective_target_tray.empty() && !item->repository_root.empty()) {
      effective_repo = item->repository_root;
    }
  }

  std::string const raw_provider = base::trim_ascii_whitespace(request.provider);
  bool const launch_shell =
      !is_discussion_mode && (raw_provider == "zsh" || raw_provider == "shell");
  std::optional<AgentProvider> launch_provider;
  if (!is_discussion_mode && !raw_provider.empty() && !launch_shell) {
    launch_provider = parse_agent_provider_wire_name(raw_provider);
    if (!launch_provider.has_value()) {
      return spawn_error("Unknown agent provider: " + raw_provider);
    }
  }

  std::string const provenance_label = build_agent_provenance_label(trays, services, request);
  AgentLaunchProvenance const provenance{
      .spawned_by =
          provenance_label.empty() ? std::nullopt : std::optional<std::string>(provenance_label),
      .ledger_item_id = linked_ledger_id.has_value()
                            ? std::optional<std::string>(linked_ledger_id->value())
                            : std::nullopt,
      .spawn_depth = request.from_agent ? (request.caller_spawn_depth + 1U) : 0U,
  };

  // Path 1: Provision a new worktree tray when a branch name is supplied.
  if (!effective_branch.empty()) {
    refresh_known_worktrees_if_changed(services);
    if (effective_repo.empty()) {
      std::optional<std::filesystem::path> inferred;
      if (!request.caller_tray_key.empty()) {
        if (std::optional<std::filesystem::path> const caller_wt =
                worktree_path_from_tray_key(request.caller_tray_key);
            caller_wt.has_value()) {
          inferred = resolve_registered_repository_root(services, *caller_wt);
        }
      }
      if (!inferred.has_value() && trays.active_id().kind() == TrayIdKind::WORKTREE) {
        inferred = resolve_registered_repository_root(services, trays.active_id().worktree_root());
      }
      if (inferred.has_value()) {
        effective_repo = inferred->string();
      }
    } else if (std::optional<std::filesystem::path> const mapped =
                   resolve_registered_repository_root(services,
                                                      std::filesystem::path(effective_repo));
               mapped.has_value()) {
      effective_repo = mapped->string();
    }

    if (effective_repo.empty()) {
      return spawn_error(
          "Repository root is required (register a repository in MOE or pass --repo)");
    }
    if (services.pending_tray_provisions.size() >= MAX_CONCURRENT_TRAY_PROVISIONS) {
      return spawn_error("Too many tray creations already in progress (" +
                         std::to_string(services.pending_tray_provisions.size()) + ")");
    }

    std::filesystem::path worktree_path;
    try {
      worktree_path =
          derived_worktree_path(std::filesystem::path(effective_repo), effective_branch);
    } catch (std::exception const& error) {
      return spawn_error(error.what());
    }

    for (PendingTrayProvision const& pending : services.pending_tray_provisions) {
      if (pending.worktree_path == worktree_path) {
        return spawn_error("Worktree creation already in progress for " + effective_branch);
      }
    }

    try {
      std::vector<std::string> const command{
          services.parent_executable.string(),
          "--provision-worktree",
          services.worktree_registry_path.string(),
          effective_repo,
          effective_branch,
          worktree_path.string(),
      };
      auto process = std::make_unique<WorktreeOverlayProcess>();
      process->start(command, trays.active_snapshot().working_directory, size);
      services.pending_tray_provisions.push_back(PendingTrayProvision{
          .process = std::move(process),
          .repository_root = std::filesystem::path(effective_repo),
          .branch = effective_branch,
          .worktree_path = worktree_path,
          .launch_provider = launch_provider,
          .launch_shell = launch_shell,
          .initial_prompt = effective_prompt,
          .focus_on_complete = request.focus,
          .spawned_by = provenance.spawned_by,
          .ledger_item_id = provenance.ledger_item_id,
          .spawn_depth = provenance.spawn_depth,
          .dispatch_mode = request.dispatch_mode,
      });
    } catch (std::exception const& error) {
      return spawn_error("Create tray failed: " + std::string(error.what()));
    }

    std::string const predicted_tray_key = TrayId::worktree(worktree_path).key();
    std::optional<std::string> ledger_warning;
    if (linked_ledger_id.has_value()) {
      std::string dispatch_provider;
      if (is_discussion_mode) {
        dispatch_provider = "discussion";
      } else if (launch_provider.has_value()) {
        dispatch_provider = std::string(agent_provider_wire_name(*launch_provider));
      } else if (launch_shell) {
        dispatch_provider = "zsh";
      }
      LedgerMutationResult const dispatch_res = services.ledger.manager.record_dispatch(
          LedgerDispatchRecord{
              .id = *linked_ledger_id,
              .mode = request.dispatch_mode,
              .provider = std::move(dispatch_provider),
              .tray_key = predicted_tray_key,
          },
          current_ledger_timestamp_ms());
      if (!dispatch_res.ok) {
        ledger_warning = "Worktree provisioning started, but ledger link save failed: " +
                         dispatch_res.error.value_or("record_dispatch returned false");
      } else {
        send_ledger_snapshot_event(channels.view, services.ledger.manager);
      }
    }

    std::string notice = ledger_warning.value_or([&]() {
      std::string text = "Creating worktree " + effective_branch;
      if (provenance.spawned_by.has_value()) {
        text += " (via " + *provenance.spawned_by + ")";
      }
      text += "...";
      return text;
    }());
    agent.runtime.set_status_notice(std::move(notice));
    return TrayAgentSpawnResult{
        .ok = true,
        .status = "provisioning",
        .tray_key = predicted_tray_key,
        .branch = effective_branch,
        .worktree_path = worktree_path.string(),
        .session_id = {},
        .discussion_id = {},
        .ledger_item_id = linked_ledger_id.has_value() ? linked_ledger_id->value() : std::string{},
        .error = ledger_warning.value_or(std::string{}),
        .sources_invalidated = true,
    };
  }

  // Path 2: Launch into an existing tray (active or background).
  if (effective_target_tray.empty()) {
    effective_target_tray =
        !request.caller_tray_key.empty() ? request.caller_tray_key : trays.active_id().key();
  }
  bool const target_was_live = trays.tray_snapshot(effective_target_tray).has_value();
  std::optional<std::string> const resolved_tray_key =
      open_existing_tray_by_key(trays, effective_target_tray, request.focus);
  if (!resolved_tray_key.has_value()) {
    return spawn_error("Target tray is unavailable: " + effective_target_tray);
  }

  TrayAgentSpawnResult result{
      .ok = true,
      .status = "started",
      .tray_key = *resolved_tray_key,
      .branch = {},
      .worktree_path = {},
      .session_id = {},
      .discussion_id = {},
      .ledger_item_id = linked_ledger_id.has_value() ? linked_ledger_id->value() : std::string{},
      .error = {},
      .sources_invalidated = !target_was_live || request.focus,
      .redraw = request.focus,
  };

  if (is_discussion_mode) {
    std::optional<std::filesystem::path> const workspace_path =
        resolve_tray_workspace_directory(trays, std::string_view(*resolved_tray_key));
    if (!workspace_path.has_value() || workspace_path->empty()) {
      return spawn_error("Unable to determine live workspace directory for target tray");
    }
    TrayAgentSpawnRequest disc_req = request;
    disc_req.initial_prompt = effective_prompt;
    disc_req.ledger_item_id = linked_ledger_id.has_value()
                                  ? std::optional<std::string>(linked_ledger_id->value())
                                  : std::nullopt;
    return start_ledger_discussion(trays, dispatcher, agent, services, disc_req, *resolved_tray_key,
                                   *workspace_path, channels);
  }

  if (launch_provider.has_value()) {
    std::optional<std::string> prompt_opt =
        effective_prompt.empty() ? std::nullopt : std::optional<std::string>(effective_prompt);
    std::optional<LedgerDispatchMode> const dispatch_mode_opt =
        linked_ledger_id.has_value() ? std::optional<LedgerDispatchMode>(request.dispatch_mode)
                                     : std::nullopt;
    std::optional<std::string> from_agent_notice;
    if (request.from_agent) {
      std::string notice = "Spawned " + std::string(agent_provider_display_name(*launch_provider)) +
                           " in " + *resolved_tray_key;
      if (provenance.spawned_by.has_value()) {
        notice += " (via " + *provenance.spawned_by + ")";
      }
      from_agent_notice = std::move(notice);
    }
    AgentLaunchResult const launched = launch_agent_in_tray(
        trays, dispatcher, agent, services, *resolved_tray_key, *launch_provider,
        std::move(prompt_opt), channels, provenance, std::nullopt, std::nullopt, dispatch_mode_opt,
        from_agent_notice, request.focus);
    result.sources_invalidated = launched.sources_invalidated || result.sources_invalidated;
    result.redraw = launched.redraw || result.redraw;
    if (launched.pending) {
      result.status = "starting";
      return result;
    }
    if (!launched.launched) {
      result.ok = false;
      result.status.clear();
      result.error = launched.error.value_or("Failed to launch agent in target tray");
      return result;
    }
    if (launched.session_id.has_value()) {
      result.session_id = launched.session_id->value();
    }
  } else if (launch_shell) {
    std::optional<PaneId> target_pane = trays.tray_focused_pane_id(*resolved_tray_key);
    if (!target_pane.has_value()) {
      return spawn_error("Unable to locate target tray pane");
    }
    if (target_was_live) {
      PaneSplitAxis const axis = auto_split_axis_for_pane(trays, *resolved_tray_key, *target_pane);
      target_pane = trays.split_tray_focused_pane(*resolved_tray_key, axis, PaneInsertion::AFTER);
      result.sources_invalidated = true;
    }
    if (target_pane.has_value() && !effective_prompt.empty()) {
      if (trays.pane_is_prompt_ready(*resolved_tray_key, *target_pane)) {
        static_cast<void>(
            trays.write_pane_input(*resolved_tray_key, *target_pane, effective_prompt + "\r"));
      } else {
        enqueue_pending_shell_command(agent, *resolved_tray_key, *target_pane, effective_prompt);
      }
    }
  }

  std::optional<std::string> ledger_dispatch_warning;
  if (linked_ledger_id.has_value()) {
    std::string dispatch_provider;
    if (launch_provider.has_value()) {
      dispatch_provider = std::string(agent_provider_wire_name(*launch_provider));
    } else if (launch_shell) {
      dispatch_provider = "zsh";
    }
    LedgerMutationResult const dispatch_res = services.ledger.manager.record_dispatch(
        LedgerDispatchRecord{
            .id = *linked_ledger_id,
            .mode = request.dispatch_mode,
            .provider = std::move(dispatch_provider),
            .tray_key = resolved_tray_key,
            .session_id = result.session_id.empty() ? std::nullopt
                                                    : std::optional<std::string>(result.session_id),
        },
        current_ledger_timestamp_ms());
    if (!dispatch_res.ok) {
      ledger_dispatch_warning = "Launched, but ledger link save failed: " +
                                dispatch_res.error.value_or("record_dispatch returned false");
      agent.runtime.set_status_notice(*ledger_dispatch_warning);
      result.error = *ledger_dispatch_warning;
    } else {
      send_ledger_snapshot_event(channels.view, services.ledger.manager);
    }
  }

  if (!ledger_dispatch_warning.has_value() && request.from_agent && launch_provider.has_value()) {
    std::string notice =
        "Spawned " + std::string(agent_provider_display_name(*launch_provider)) + " in ";
    if (std::optional<TraySnapshot> const snap = trays.tray_snapshot(*resolved_tray_key);
        snap.has_value()) {
      notice += format_tray_display_name(snap->id, services);
    } else {
      notice += *resolved_tray_key;
    }
    if (provenance.spawned_by.has_value()) {
      notice += " (via " + *provenance.spawned_by + ")";
    }
    agent.runtime.set_status_notice(std::move(notice));
  }
  return result;
}

bool handle_ledger_browser_action(TrayManager& trays, ParentCommandDispatcher& dispatcher,
                                  AgentContext& agent, WorkspaceServices& services,
                                  std::string_view const payload, base::TerminalSize const size,
                                  ParentChannels const channels) {
  std::optional<BrowserLedgerActionPayload> const parsed = parse_browser_ledger_action(payload);
  if (!parsed.has_value()) {
    return false;
  }
  BrowserLedgerActionPayload const& action = *parsed;
  LedgerManager& ledger = services.ledger.manager;
  std::string_view const kind = action.action;
  std::int64_t const now_ms = current_ledger_timestamp_ms();
  bool publish = false;
  bool send_snapshot = false;
  bool redraw = false;
  bool sources_invalidated = false;

  auto resolve_target_item_id = [&]() -> std::optional<LedgerItemId> {
    if (!action.item_id.empty() && is_valid_ledger_item_id(action.item_id)) {
      return LedgerItemId(action.item_id);
    }
    if (services.ledger.overlay != nullptr) {
      return services.ledger.overlay->highlighted_item_id();
    }
    return std::nullopt;
  };

  if (kind == "toggle") {
    bool const open = ledger.toggle_side_pane();
    if (open) {
      static_cast<void>(ledger.reload_if_changed());
      send_snapshot = true;
    }
    publish = true;
  } else if (kind == "togglePicker") {
    agent.runtime.cancel_archive_confirmation();
    dispatcher.cancel_pending_pane_close();
    if (services.ledger.overlay != nullptr) {
      services.ledger.overlay.reset();
    } else {
      services.clipboard.overlay.reset();
      agent.overlay.reset();
      services.search_editor_overlay.reset();
      services.search_history_overlay.reset();
      services.search_history_overlay_queries.clear();
      trays.clear_active_worktree_management_overlay();
      static_cast<void>(ledger.reload_if_changed());
      ledger.clear_notice();
      services.ledger.overlay = LedgerOverlay::start(
          services.ledger.fzf_executable, LedgerPickerView::ACTIVE,
          build_ledger_picker_rows(ledger, LedgerPickerView::ACTIVE,
                                   services.worktree_display.repository_nicknames()),
          size, std::nullopt, ledger_preview_command(services));
      send_snapshot = true;
    }
    publish = true;
    redraw = true;
    sources_invalidated = true;
  } else if (kind == "pickerToggleDone") {
    if (std::optional<LedgerItemId> const target_id = resolve_target_item_id();
        target_id.has_value()) {
      static_cast<void>(ledger.reload_if_changed());
      if (LedgerItem const* const existing = ledger.find(*target_id); existing != nullptr) {
        LedgerItemStatus const next_status = existing->status == LedgerItemStatus::DONE
                                                 ? LedgerItemStatus::OPEN
                                                 : LedgerItemStatus::DONE;
        LedgerMutationResult const updated = ledger.set_status(*target_id, next_status, now_ms);
        if (updated.ok && updated.item.has_value()) {
          ledger.set_notice(updated.item->id.value() + " marked " +
                            std::string(ledger_status_display_label(next_status)));
          send_snapshot = true;
          if (services.ledger.overlay != nullptr) {
            reload_ledger_overlay_if_open(services, target_id);
            redraw = true;
            sources_invalidated = true;
          }
        } else if (updated.error.has_value()) {
          ledger.set_notice(*updated.error);
        }
        publish = true;
      }
    }
  } else if (kind == "pickerArchive") {
    if (std::optional<LedgerItemId> const target_id = resolve_target_item_id();
        target_id.has_value()) {
      static_cast<void>(ledger.reload_if_changed());
      LedgerMutationResult const updated =
          ledger.set_status(*target_id, LedgerItemStatus::ARCHIVED, now_ms);
      if (updated.ok && updated.item.has_value()) {
        ledger.set_notice(updated.item->id.value() + " archived");
        send_snapshot = true;
        if (services.ledger.overlay != nullptr) {
          reload_ledger_overlay_if_open(services);
          redraw = true;
          sources_invalidated = true;
        }
      } else if (updated.error.has_value()) {
        ledger.set_notice(*updated.error);
      }
      publish = true;
    }
  } else if (kind == "pickerJump") {
    if (std::optional<LedgerItemId> const target_id = resolve_target_item_id();
        target_id.has_value()) {
      static_cast<void>(ledger.reload_if_changed());
      if (LedgerItem const* const item = ledger.find(*target_id); item != nullptr) {
        bool jumped = false;
        auto try_discussion_jump = [&]() -> bool {
          if (!item->linked_discussion_id.has_value() ||
              !is_valid_discussion_identifier(*item->linked_discussion_id)) {
            return false;
          }
          services.ledger.overlay.reset();
          if (open_discussion_in_ui(trays, dispatcher, agent, services,
                                    DiscussionId(*item->linked_discussion_id), channels)) {
            sources_invalidated = true;
            redraw = true;
            return true;
          }
          return false;
        };
        auto try_session_jump = [&]() -> bool {
          if (!item->linked_session_id.has_value() ||
              !is_valid_agent_identifier(*item->linked_session_id)) {
            return false;
          }
          bool const had_open_disc = services.discussion.manager.open_discussion_id().has_value();
          services.discussion.manager.set_open_discussion(std::nullopt);
          services.ledger.overlay.reset();
          static_cast<void>(focus_or_resume_session(AgentSessionId(*item->linked_session_id), trays,
                                                    agent, services, channels.view, had_open_disc));
          sources_invalidated = true;
          redraw = true;
          return true;
        };
        auto try_tray_jump = [&]() -> bool {
          if (!item->linked_tray_key.has_value()) {
            return false;
          }
          if (open_existing_tray_by_key(trays, *item->linked_tray_key, /*focus=*/true)
                  .has_value()) {
            services.discussion.manager.set_open_discussion(std::nullopt);
            services.ledger.overlay.reset();
            static_cast<void>(agent.runtime.acknowledge_focused_pane(trays.active_id().key(),
                                                                     trays.active_focused_pane_id(),
                                                                     current_agent_timestamp()));
            sources_invalidated = true;
            redraw = true;
            return true;
          }
          ledger.set_notice("Linked tray is no longer available");
          return false;
        };
        if (item->dispatch_mode == LedgerDispatchMode::MULTI_AGENT_DISCUSSION) {
          jumped = try_discussion_jump() || try_session_jump() || try_tray_jump();
        } else {
          jumped = try_session_jump() || try_tray_jump() || try_discussion_jump();
        }
        if (!jumped && !ledger.notice().has_value()) {
          ledger.set_notice(item->id.value() + " has no linked session or tray yet");
        }
        publish = true;
      }
    }
  } else if (kind == "pickerQuickDispatch") {
    if (std::optional<LedgerItemId> const target_id = resolve_target_item_id();
        target_id.has_value()) {
      static_cast<void>(ledger.reload_if_changed());
      if (LedgerItem const* const item = ledger.find(*target_id); item != nullptr) {
        LedgerItem const item_copy = *item;
        if (services.ledger.overlay != nullptr) {
          services.ledger.overlay.reset();
          sources_invalidated = true;
          redraw = true;
        }
        refresh_known_worktrees_if_changed(services);
        std::string repo_root;
        std::string branch;
        std::string target_tray;
        if (!item_copy.repository_root.empty()) {
          if (std::optional<std::filesystem::path> const mapped =
                  resolve_registered_repository_root(
                      services, std::filesystem::path(item_copy.repository_root));
              mapped.has_value()) {
            repo_root = mapped->string();
            branch = item_copy.suggested_branch.empty() ? suggest_ledger_branch_name(item_copy)
                                                        : item_copy.suggested_branch;
          }
        }
        if (branch.empty()) {
          target_tray = trays.active_id().key();
        }
        TrayAgentSpawnRequest const spawn_req{
            .repository_root = std::move(repo_root),
            .branch = std::move(branch),
            .target_tray_key = std::move(target_tray),
            .provider = action.provider.empty() ? "codex" : action.provider,
            .dispatch_mode = LedgerDispatchMode::SINGLE_AGENT,
            .initial_prompt = {},
            .ledger_item_id = item_copy.id.value(),
            .focus = true,
            .from_agent = false,
            .caller_provider = {},
            .caller_tray_key = {},
        };
        TrayAgentSpawnResult const result =
            execute_tray_agent_spawn(trays, dispatcher, agent, services, spawn_req, size, channels);
        if (result.ok) {
          ledger.set_notice(
              result.status == "provisioning"
                  ? ("Provisioning " + result.branch + " for " + item_copy.id.value() + "...")
                  : ("Dispatched " + item_copy.id.value()));
          send_snapshot = true;
        } else {
          ledger.set_notice(result.error);
        }
        sources_invalidated = result.sources_invalidated || sources_invalidated;
        redraw = result.redraw || redraw;
        publish = true;
      }
    }
  } else if (kind == "open") {
    ledger.set_side_pane_open(true);
    static_cast<void>(ledger.reload_if_changed());
    send_snapshot = true;
    publish = true;
  } else if (kind == "close") {
    ledger.set_side_pane_open(false);
    publish = true;
  } else if (kind == "refresh") {
    static_cast<void>(ledger.reload_if_changed());
    send_snapshot = true;
    publish = true;
  } else if (kind == "add") {
    ParsedPriorityScoreEntries parsed_scores =
        parse_raw_priority_scores(action.priority_scores, action.score, action.scorer);
    if (parsed_scores.error.has_value()) {
      ledger.set_notice(*parsed_scores.error);
      publish = true;
    } else {
      LedgerMutationResult const added = ledger.add(
          LedgerAddRequest{
              .title = action.title,
              .details = action.details,
              .repository_root = action.repository_root,
              .suggested_branch = action.suggested_branch,
              .tags = action.tags,
              .created_by = action.created_by.empty() ? "user" : action.created_by,
              .priority_scores = std::move(parsed_scores.entries),
          },
          now_ms);
      if (added.ok && added.item.has_value()) {
        ledger.set_notice("Added " + added.item->id.value());
        send_snapshot = true;
        if (services.ledger.overlay != nullptr) {
          reload_ledger_overlay_if_open(services, added.item->id);
          redraw = true;
          sources_invalidated = true;
        }
      } else if (added.error.has_value()) {
        ledger.set_notice(*added.error);
      }
      publish = true;
    }
  } else if (kind == "update") {
    ParsedPriorityScoreEntries parsed_scores =
        parse_raw_priority_scores(action.priority_scores, action.score, action.scorer);
    if (parsed_scores.error.has_value()) {
      ledger.set_notice(*parsed_scores.error);
      publish = true;
    } else {
      LedgerUpdateRequest update_req{
          .id = LedgerItemId(action.item_id),
          .set_priority_scores = {},
          .clear_priority_scores = {},
      };
      if (!action.title.empty()) {
        update_req.title = action.title;
      }
      update_req.details = action.details;
      update_req.repository_root = action.repository_root;
      update_req.suggested_branch = action.suggested_branch;
      update_req.tags = action.tags;
      if (!action.status.empty()) {
        if (std::optional<LedgerItemStatus> const parsed_status =
                parse_ledger_item_status(action.status);
            parsed_status.has_value()) {
          update_req.status = parsed_status;
        }
      }
      update_req.set_priority_scores = std::move(parsed_scores.entries);
      update_req.clear_priority_scores = action.clear_priority_scores;
      LedgerMutationResult const updated = ledger.update(update_req, now_ms);
      if (updated.ok && updated.item.has_value()) {
        ledger.set_notice("Updated " + updated.item->id.value());
        send_snapshot = true;
        if (services.ledger.overlay != nullptr) {
          reload_ledger_overlay_if_open(services, updated.item->id);
          redraw = true;
          sources_invalidated = true;
        }
      } else if (updated.error.has_value()) {
        ledger.set_notice(*updated.error);
      }
      publish = true;
    }
  } else if (kind == "setScore") {
    if (!action.score.has_value()) {
      ledger.set_notice("Priority score must be an integer from 0 to 100");
      publish = true;
    } else {
      std::optional<LedgerPriorityScore> const parsed_score =
          LedgerPriorityScore::from_int(*action.score);
      std::string_view const raw_scorer =
          action.scorer.empty() ? LEDGER_HUMAN_SCORER : std::string_view(action.scorer);
      std::optional<std::string> const normalized_scorer =
          normalize_ledger_priority_scorer(raw_scorer);
      if (!parsed_score.has_value()) {
        ledger.set_notice("Priority score must be an integer from 0 to 100");
      } else if (!normalized_scorer.has_value()) {
        ledger.set_notice("Priority scorer name must not be empty or contain invalid characters");
      } else {
        LedgerMutationResult const updated = ledger.set_priority_score(
            LedgerItemId(action.item_id), *normalized_scorer, *parsed_score, now_ms);
        if (updated.ok && updated.item.has_value()) {
          ledger.set_notice("Scored " + updated.item->id.value() + " (" + *normalized_scorer +
                            ": " + std::to_string(parsed_score->value()) + ")");
          send_snapshot = true;
          if (services.ledger.overlay != nullptr) {
            reload_ledger_overlay_if_open(services, updated.item->id);
            redraw = true;
            sources_invalidated = true;
          }
        } else if (updated.error.has_value()) {
          ledger.set_notice(*updated.error);
        }
      }
      publish = true;
    }
  } else if (kind == "clearScore") {
    std::string_view const raw_scorer =
        action.scorer.empty() ? LEDGER_HUMAN_SCORER : std::string_view(action.scorer);
    std::optional<std::string> const normalized_scorer =
        normalize_ledger_priority_scorer(raw_scorer);
    if (!normalized_scorer.has_value()) {
      ledger.set_notice("Priority scorer name must not be empty or contain invalid characters");
    } else {
      LedgerMutationResult const updated =
          ledger.clear_priority_score(LedgerItemId(action.item_id), *normalized_scorer, now_ms);
      if (updated.ok && updated.item.has_value()) {
        ledger.set_notice("Cleared " + *normalized_scorer + " score on " +
                          updated.item->id.value());
        send_snapshot = true;
        if (services.ledger.overlay != nullptr) {
          reload_ledger_overlay_if_open(services, updated.item->id);
          redraw = true;
          sources_invalidated = true;
        }
      } else if (updated.error.has_value()) {
        ledger.set_notice(*updated.error);
      }
    }
    publish = true;
  } else if (kind == "setStatus") {
    if (std::optional<LedgerItemStatus> const parsed_status =
            parse_ledger_item_status(action.status);
        parsed_status.has_value()) {
      LedgerMutationResult const updated =
          ledger.set_status(LedgerItemId(action.item_id), *parsed_status, now_ms);
      if (updated.ok && updated.item.has_value()) {
        ledger.set_notice(updated.item->id.value() + " marked " +
                          std::string(ledger_status_display_label(*parsed_status)));
        send_snapshot = true;
        if (services.ledger.overlay != nullptr) {
          reload_ledger_overlay_if_open(services, updated.item->id);
          redraw = true;
          sources_invalidated = true;
        }
      } else if (updated.error.has_value()) {
        ledger.set_notice(*updated.error);
      }
      publish = true;
    }
  } else if (kind == "delete") {
    if (ledger.remove(LedgerItemId(action.item_id))) {
      ledger.set_notice("Deleted " + action.item_id);
      send_snapshot = true;
      if (services.ledger.overlay != nullptr) {
        reload_ledger_overlay_if_open(services);
        redraw = true;
        sources_invalidated = true;
      }
    } else {
      ledger.set_notice("Ledger item not found");
    }
    publish = true;
  } else if (kind == "jump") {
    static_cast<void>(ledger.reload_if_changed());
    LedgerItem const* const item = ledger.find(LedgerItemId(action.item_id));
    if (item != nullptr) {
      if (services.ledger.overlay != nullptr) {
        services.ledger.overlay.reset();
        sources_invalidated = true;
        redraw = true;
      }
      auto try_discussion_jump = [&]() -> bool {
        if (!item->linked_discussion_id.has_value() ||
            !is_valid_discussion_identifier(*item->linked_discussion_id)) {
          return false;
        }
        if (open_discussion_in_ui(trays, dispatcher, agent, services,
                                  DiscussionId(*item->linked_discussion_id), channels)) {
          sources_invalidated = true;
          redraw = true;
          publish = true;
          return true;
        }
        return false;
      };
      auto try_session_jump = [&]() -> bool {
        if (!item->linked_session_id.has_value() ||
            !is_valid_agent_identifier(*item->linked_session_id)) {
          return false;
        }
        bool const had_open_disc = services.discussion.manager.open_discussion_id().has_value();
        services.discussion.manager.set_open_discussion(std::nullopt);
        FocusOrResumeResult const focused =
            focus_or_resume_session(AgentSessionId(*item->linked_session_id), trays, agent,
                                    services, channels.view, had_open_disc);
        sources_invalidated = focused.sources_invalidated || sources_invalidated;
        redraw = true;
        publish = true;
        return true;
      };
      auto try_tray_jump = [&]() -> bool {
        if (!item->linked_tray_key.has_value()) {
          return false;
        }
        if (open_existing_tray_by_key(trays, *item->linked_tray_key, /*focus=*/true).has_value()) {
          services.discussion.manager.set_open_discussion(std::nullopt);
          static_cast<void>(agent.runtime.acknowledge_focused_pane(
              trays.active_id().key(), trays.active_focused_pane_id(), current_agent_timestamp()));
          sources_invalidated = true;
          redraw = true;
        } else {
          ledger.set_notice("Linked tray is no longer available");
        }
        publish = true;
        return true;
      };
      if (item->dispatch_mode == LedgerDispatchMode::MULTI_AGENT_DISCUSSION) {
        static_cast<void>(try_discussion_jump() || try_session_jump() || try_tray_jump());
      } else {
        static_cast<void>(try_session_jump() || try_tray_jump() || try_discussion_jump());
      }
    }
  } else if (kind == "dispatch") {
    std::optional<LedgerDispatchMode> const mode = parse_ledger_dispatch_mode(action.dispatch_mode);
    if (!mode.has_value()) {
      ledger.set_notice("Unknown dispatch mode");
      publish = true;
    } else {
      if (services.ledger.overlay != nullptr) {
        services.ledger.overlay.reset();
        sources_invalidated = true;
        redraw = true;
      }
      bool const use_new_tray = action.tray_mode == "new" || !action.branch.empty();
      TrayAgentSpawnRequest spawn_req{
          .repository_root = use_new_tray ? action.repository_root : std::string{},
          .branch = use_new_tray ? action.branch : std::string{},
          .target_tray_key = use_new_tray ? std::string{} : action.target_tray_key,
          .provider = action.provider.empty() ? "codex" : action.provider,
          .dispatch_mode = *mode,
          .initial_prompt = action.initial_prompt,
          .ledger_item_id =
              action.item_id.empty() ? std::nullopt : std::optional<std::string>(action.item_id),
          .focus = true,
          .from_agent = false,
          .caller_provider = {},
          .caller_tray_key = {},
      };
      TrayAgentSpawnResult const result =
          execute_tray_agent_spawn(trays, dispatcher, agent, services, spawn_req, size, channels);
      if (result.ok) {
        ledger.set_notice(result.status == "provisioning"
                              ? ("Provisioning " + result.branch + " for " + action.item_id + "...")
                              : ("Dispatched " + action.item_id));
        send_snapshot = true;
      } else {
        ledger.set_notice(result.error);
      }
      sources_invalidated = result.sources_invalidated || sources_invalidated;
      redraw = result.redraw || redraw;
      publish = true;
    }
  }

  if (send_snapshot) {
    send_ledger_snapshot_event(channels.view, ledger);
  }
  if (publish) {
    publish_parent_status(trays, dispatcher, agent, services, channels.status);
  }
  if (redraw) {
    redraw_active_surface(trays, agent, services, true);
  }
  return sources_invalidated;
}

IpcJsonResult handle_ledger_list_ipc(WorkspaceServices& services,
                                     LedgerListIpcRequest const& request) {
  static_cast<void>(services.ledger.manager.reload_if_changed());
  std::optional<LedgerItemStatus> status_filter;
  if (request.status.has_value() && !request.status->empty() && *request.status != "all") {
    status_filter = parse_ledger_item_status(*request.status);
    if (!status_filter.has_value()) {
      return {.ok = false, .json = {}, .error = "Invalid ledger status filter"};
    }
  }
  std::optional<std::string_view> repo_filter;
  std::string resolved_repo;
  if (request.repository_root.has_value() && !request.repository_root->empty()) {
    if (std::optional<std::filesystem::path> const mapped = resolve_registered_repository_root(
            services, std::filesystem::path(*request.repository_root));
        mapped.has_value()) {
      resolved_repo = mapped->string();
    } else {
      resolved_repo = *request.repository_root;
    }
    repo_filter = resolved_repo;
  }
  std::vector<LedgerItem> const items = services.ledger.manager.filter(status_filter, repo_filter);
  std::optional<std::string> const json = serialize_ledger_snapshot_json(
      services.ledger.manager.revision(), services.ledger.manager.counts(), items);
  if (!json.has_value()) {
    return {.ok = false, .json = {}, .error = "Failed to serialize ledger list"};
  }
  return {.ok = true, .json = *json, .error = {}};
}

IpcJsonResult handle_ledger_add_ipc(WorkspaceServices& services, LedgerAddIpcRequest const& request,
                                    ParentChannels const channels) {
  std::string repo = request.repository_root;
  if (!repo.empty()) {
    if (std::optional<std::filesystem::path> const mapped =
            resolve_registered_repository_root(services, std::filesystem::path(repo));
        mapped.has_value()) {
      repo = mapped->string();
    }
  }
  ParsedPriorityScoreEntries parsed_scores = parse_raw_priority_scores(request.priority_scores);
  if (parsed_scores.error.has_value()) {
    return {.ok = false, .json = {}, .error = *parsed_scores.error};
  }
  LedgerMutationResult const added = services.ledger.manager.add(
      LedgerAddRequest{
          .title = request.title,
          .details = request.details,
          .repository_root = std::move(repo),
          .suggested_branch = request.suggested_branch,
          .tags = request.tags,
          .created_by = request.created_by,
          .priority_scores = std::move(parsed_scores.entries),
      },
      current_ledger_timestamp_ms());
  if (!added.ok || !added.item.has_value()) {
    return {.ok = false, .json = {}, .error = added.error.value_or("Failed to add ledger item")};
  }
  services.ledger.manager.set_notice("Logged " + added.item->id.value() + " (" +
                                     added.item->created_by + ")");
  reload_ledger_overlay_if_open(services, added.item->id);
  send_ledger_snapshot_event(channels.view, services.ledger.manager);
  std::optional<std::string> const json = serialize_ledger_item_json(*added.item);
  return {.ok = json.has_value(), .json = json.value_or("{}"), .error = {}};
}

IpcJsonResult handle_ledger_update_ipc(WorkspaceServices& services,
                                       LedgerUpdateIpcRequest const& request,
                                       ParentChannels const channels) {
  LedgerUpdateRequest update_req{
      .id = LedgerItemId(request.item_id),
      .set_priority_scores = {},
      .clear_priority_scores = {},
  };
  update_req.title = request.title;
  update_req.details = request.details;
  if (request.repository_root.has_value()) {
    std::string repo = *request.repository_root;
    if (!repo.empty()) {
      if (std::optional<std::filesystem::path> const mapped =
              resolve_registered_repository_root(services, std::filesystem::path(repo));
          mapped.has_value()) {
        repo = mapped->string();
      }
    }
    update_req.repository_root = std::move(repo);
  }
  update_req.suggested_branch = request.suggested_branch;
  update_req.tags = request.tags;
  ParsedPriorityScoreEntries parsed_scores = parse_raw_priority_scores(request.set_priority_scores);
  if (parsed_scores.error.has_value()) {
    return {.ok = false, .json = {}, .error = *parsed_scores.error};
  }
  update_req.set_priority_scores = std::move(parsed_scores.entries);
  update_req.clear_priority_scores = request.clear_priority_scores;
  if (request.status.has_value()) {
    std::optional<LedgerItemStatus> const parsed = parse_ledger_item_status(*request.status);
    if (!parsed.has_value()) {
      return {.ok = false, .json = {}, .error = "Invalid ledger status: " + *request.status};
    }
    update_req.status = parsed;
  }
  LedgerMutationResult const updated =
      services.ledger.manager.update(update_req, current_ledger_timestamp_ms());
  if (!updated.ok || !updated.item.has_value()) {
    return {
        .ok = false, .json = {}, .error = updated.error.value_or("Failed to update ledger item")};
  }
  reload_ledger_overlay_if_open(services, updated.item->id);
  send_ledger_snapshot_event(channels.view, services.ledger.manager);
  std::optional<std::string> const json = serialize_ledger_item_json(*updated.item);
  return {.ok = json.has_value(), .json = json.value_or("{}"), .error = {}};
}

IpcJsonResult handle_ledger_delete_ipc(WorkspaceServices& services, std::string_view const item_id,
                                       ParentChannels const channels) {
  if (!services.ledger.manager.remove(LedgerItemId(std::string(item_id)))) {
    return {.ok = false, .json = {}, .error = "Ledger item not found"};
  }
  reload_ledger_overlay_if_open(services);
  send_ledger_snapshot_event(channels.view, services.ledger.manager);
  return {.ok = true, .json = R"({"deleted":true})", .error = {}};
}

IpcJsonResult handle_list_workspace_ipc(TrayManager const& trays,
                                        WorkspaceServices const& services) {
  std::string out = R"({"activeTrayKey":)";
  append_json_string(out, trays.active_id().key());
  out.append(R"(,"activeTrayLabel":)");
  append_json_string(out, format_tray_display_name(trays.active_id(), services));
  out.append(R"(,"repositories":[)");
  for (std::size_t idx = 0U; idx < services.known_repositories.size(); ++idx) {
    if (idx > 0U) {
      out.push_back(',');
    }
    append_json_string(out, services.known_repositories[idx].string());
  }
  out.push_back(']');
  std::map<std::string, std::string> const nicknames =
      services.worktree_display.repository_nicknames();
  if (!nicknames.empty()) {
    out.append(R"(,"repositoryNicknames":{)");
    bool first_nick = true;
    for (auto const& [repo_root, nickname] : nicknames) {
      if (!first_nick) {
        out.push_back(',');
      }
      first_nick = false;
      append_json_string(out, repo_root);
      out.push_back(':');
      append_json_string(out, nickname);
    }
    out.push_back('}');
  }
  out.append(R"(,"trays":[)");
  struct TrayListEntry {
    std::string key;
    std::string label;
    std::string_view kind;
    bool live = false;
    bool active = false;
  };
  std::set<std::string> seen;
  bool first = true;
  auto append_tray = [&](TrayListEntry const& entry) {
    if (!seen.insert(entry.key).second) {
      return;
    }
    if (!first) {
      out.push_back(',');
    }
    first = false;
    out.append(R"({"key":)");
    append_json_string(out, entry.key);
    out.append(R"(,"label":)");
    append_json_string(out, entry.label);
    out.append(R"(,"kind":)");
    append_json_string(out, entry.kind);
    out.append(R"(,"live":)");
    out.append(entry.live ? "true" : "false");
    out.append(R"(,"active":)");
    out.append(entry.active ? "true" : "false");
    out.push_back('}');
  };
  TrayId const active_id = trays.active_id();
  for (TraySnapshot const& snap : trays.tray_snapshots()) {
    append_tray(TrayListEntry{
        .key = snap.id.key(),
        .label = format_tray_display_name(snap.id, services),
        .kind = snap.id.kind() == TrayIdKind::WORKTREE ? "worktree" : "anonymous",
        .live = true,
        .active = snap.id == active_id,
    });
  }
  for (std::filesystem::path const& wt : services.known_worktrees) {
    TrayId const id = TrayId::worktree(wt);
    append_tray(TrayListEntry{
        .key = id.key(),
        .label = format_tray_display_name(id, services),
        .kind = "worktree",
        .live = false,
        .active = id == active_id,
    });
  }
  out.append("]}");
  return {.ok = true, .json = std::move(out), .error = {}};
}

IpcJsonResult handle_spawn_agent_ipc(TrayManager& trays, ParentCommandDispatcher& dispatcher,
                                     AgentContext& agent, WorkspaceServices& services,
                                     SpawnAgentIpcRequest const& request,
                                     base::TerminalSize const size, ParentChannels const channels,
                                     bool& status_dirty) {
  std::optional<LedgerDispatchMode> const mode = parse_ledger_dispatch_mode(request.dispatch_mode);
  if (!mode.has_value()) {
    return {.ok = false, .json = {}, .error = "Unknown dispatch mode: " + request.dispatch_mode};
  }
  TrayAgentSpawnRequest const spawn_req{
      .repository_root = request.repository_root,
      .branch = request.branch,
      .target_tray_key = request.target_tray_key,
      .provider = request.provider.empty() ? "codex" : request.provider,
      .dispatch_mode = *mode,
      .initial_prompt = request.prompt,
      .ledger_item_id = request.ledger_item_id.empty()
                            ? std::nullopt
                            : std::optional<std::string>(request.ledger_item_id),
      .focus = request.focus,
      .from_agent = true,
      .caller_provider = request.caller_provider,
      .caller_tray_key = request.caller_tray_key,
      .caller_spawn_depth = request.caller_spawn_depth,
  };
  TrayAgentSpawnResult const result =
      execute_tray_agent_spawn(trays, dispatcher, agent, services, spawn_req, size, channels);
  if (result.ok) {
    status_dirty = true;
  }
  return IpcJsonResult{
      .ok = result.ok,
      .json = serialize_spawn_result_json(result),
      .error = result.error,
  };
}

IpcJsonResult handle_set_repository_nickname_ipc(TrayManager& trays, AgentContext& agent,
                                                 WorkspaceServices& services,
                                                 RepositoryNicknameIpcRequest const& request,
                                                 bool& status_dirty) {
  if (services.worktree_registry_path.empty()) {
    return {.ok = false, .json = {}, .error = "Worktree registry is unavailable"};
  }
  refresh_known_worktrees_if_changed(services);
  std::string const raw_repo = base::trim_ascii_whitespace(request.repository_root);
  if (raw_repo.empty()) {
    return {.ok = false, .json = {}, .error = "Repository path or nickname is required"};
  }
  std::optional<std::filesystem::path> const resolved =
      resolve_registered_repository_root(services, std::filesystem::path(raw_repo));
  if (!resolved.has_value()) {
    return {.ok = false, .json = {}, .error = "Repository is not registered: " + raw_repo};
  }
  try {
    std::string const normalized_nickname =
        WorktreeRegistryStore::normalize_nickname(request.nickname);
    WorktreeRegistryStore(services.worktree_registry_path)
        .set_repository_nickname(*resolved, normalized_nickname);
    services.known_worktrees_mtime.reset();
    refresh_known_worktrees_if_changed(services);
    static_cast<void>(sync_agent_session_tray_labels(agent, services));
    reload_agent_overlay_if_open(agent, services);
    reload_ledger_overlay_if_open(services);
    if (WorktreeManagementOverlay* const overlay = trays.active_worktree_management_overlay();
        overlay != nullptr) {
      overlay->refresh_worktree_picker();
    }
    status_dirty = true;
    std::string json = R"({"rootPath":)";
    append_json_string(json, resolved->string());
    json.append(R"(,"nickname":)");
    append_json_string(json, normalized_nickname);
    json.push_back('}');
    return {.ok = true, .json = std::move(json), .error = {}};
  } catch (std::exception const& error) {
    return {.ok = false, .json = {}, .error = error.what()};
  }
}

}  // namespace moe::parent
