#include "src/parent/status/parent_status_serializer.h"

#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace moe::parent {
namespace {

std::string_view overlay_name(ParentOverlayKind const overlay) {
  switch (overlay) {
    case ParentOverlayKind::NONE:
      return "none";
    case ParentOverlayKind::WORKTREE_MANAGEMENT:
      return "worktreeManagement";
    case ParentOverlayKind::AGENT_PICKER:
      return "agentPicker";
    case ParentOverlayKind::CLIPBOARD_PICKER:
      return "clipboardPicker";
    case ParentOverlayKind::LEDGER_PICKER:
      return "ledgerPicker";
    case ParentOverlayKind::SEARCH_EDITOR:
      return "searchEditor";
    case ParentOverlayKind::SEARCH_HISTORY:
      return "searchHistory";
  }
  return "none";
}

std::string_view pane_mode_name(ParentPaneMode const mode) {
  switch (mode) {
    case ParentPaneMode::NONE:
      return "none";
    case ParentPaneMode::SELECTION:
      return "selection";
    case ParentPaneMode::MOVE_TARGET:
      return "moveTarget";
    case ParentPaneMode::MOVE_DROP:
      return "moveDrop";
    case ParentPaneMode::SWAP_TARGET:
      return "swapTarget";
    case ParentPaneMode::CLOSE_CONFIRM:
      return "closeConfirm";
  }
  return "none";
}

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

void append_node_id(std::string& output, PaneNodeId const node_id) {
  append_json_string(output, std::to_string(node_id.value()));
}

void append_pane_id(std::string& output, PaneId const pane_id) {
  append_json_string(output, std::to_string(pane_id.value()));
}

void append_node_ids(std::string& output, std::vector<PaneNodeId> const& node_ids) {
  output.push_back('[');
  for (std::size_t index = 0; index < node_ids.size(); ++index) {
    if (index > 0) {
      output.push_back(',');
    }
    append_node_id(output, node_ids[index]);
  }
  output.push_back(']');
}

void append_layout_node(std::string& output, PaneLayout const& layout, PaneNodeId const node_id) {
  PaneLayoutNode const& node = layout.node(node_id);
  output.append(R"({"id":)");
  append_node_id(output, node_id);
  if (node.is_leaf()) {
    output.append(R"(,"pane":)");
    append_pane_id(output, node.pane_id());
    output.push_back('}');
    return;
  }

  PaneSplit const& split = node.split();
  output.append(R"(,"axis":)");
  append_json_string(output,
                     split.axis == PaneSplitAxis::LEFT_TO_RIGHT ? "leftToRight" : "topToBottom");
  output.append(R"(,"percentages":[)");
  for (std::size_t index = 0; index < split.children.size(); ++index) {
    if (index > 0) {
      output.push_back(',');
    }
    output.append(std::to_string(split.children[index].percentage.value()));
  }
  output.append(R"(],"children":[)");
  for (std::size_t index = 0; index < split.children.size(); ++index) {
    if (index > 0) {
      output.push_back(',');
    }
    append_layout_node(output, layout, split.children[index].node_id);
  }
  output.append("]}");
}

void append_leaf_pane_ids(PaneLayout const& layout, PaneNodeId const node_id,
                          std::vector<PaneId>& output) {
  PaneLayoutNode const& node = layout.node(node_id);
  if (node.is_leaf()) {
    output.push_back(node.pane_id());
    return;
  }
  for (PaneSplitChild const& child : node.split().children) {
    append_leaf_pane_ids(layout, child.node_id, output);
  }
}

std::vector<PaneId> sorted_leaf_pane_ids(PaneLayout const& layout, PaneNodeId const node_id) {
  std::vector<PaneId> leaves;
  append_leaf_pane_ids(layout, node_id, leaves);
  std::ranges::sort(leaves);
  return leaves;
}

std::optional<PaneNodeId> find_node_with_leaves(PaneLayout const& layout, PaneNodeId const current,
                                                std::vector<PaneId> const& target_leaves) {
  if (sorted_leaf_pane_ids(layout, current) == target_leaves) {
    return current;
  }
  PaneLayoutNode const& node = layout.node(current);
  if (node.is_leaf()) {
    return std::nullopt;
  }
  for (PaneSplitChild const& child : node.split().children) {
    if (std::optional<PaneNodeId> const match =
            find_node_with_leaves(layout, child.node_id, target_leaves);
        match.has_value()) {
      return match;
    }
  }
  return std::nullopt;
}

void push_unique_node_id(std::vector<PaneNodeId>& output, PaneNodeId const node_id) {
  if (std::ranges::find(output, node_id) == output.end()) {
    output.push_back(node_id);
  }
}

struct PreviewLayouts {
  PaneLayout const& original;
  PaneLayout const& rendered;
};

std::vector<PaneNodeId> map_preview_source_nodes(PreviewLayouts const layouts,
                                                 std::vector<PaneNodeId> const& original_sources) {
  std::vector<PaneNodeId> mapped;
  for (PaneNodeId const source : original_sources) {
    std::vector<PaneId> leaves;
    append_leaf_pane_ids(layouts.original, source, leaves);
    std::vector<PaneId> sorted = leaves;
    std::ranges::sort(sorted);
    if (std::optional<PaneNodeId> const exact =
            find_node_with_leaves(layouts.rendered, layouts.rendered.root_id(), sorted);
        exact.has_value()) {
      push_unique_node_id(mapped, *exact);
      continue;
    }
    for (PaneId const leaf : leaves) {
      if (std::optional<PaneNodeId> const leaf_node = layouts.rendered.find_pane(leaf);
          leaf_node.has_value()) {
        push_unique_node_id(mapped, *leaf_node);
      }
    }
  }
  return mapped;
}

std::optional<PaneNodeId> map_preview_target_node(PreviewLayouts const layouts,
                                                  std::optional<PaneNodeId> const original_target) {
  if (!original_target.has_value()) {
    return std::nullopt;
  }
  std::vector<PaneId> leaves;
  append_leaf_pane_ids(layouts.original, *original_target, leaves);
  if (leaves.empty()) {
    return std::nullopt;
  }
  std::vector<PaneId> sorted = leaves;
  std::ranges::sort(sorted);
  if (std::optional<PaneNodeId> const exact =
          find_node_with_leaves(layouts.rendered, layouts.rendered.root_id(), sorted);
      exact.has_value()) {
    return exact;
  }
  return layouts.rendered.find_pane(leaves.front());
}

void append_pane_view(std::string& output, ParentPaneView const& pane_view) {
  std::optional<PaneLayout> preview;
  if (pane_view.move.has_value()) {
    preview = pane_view.move->preview(pane_view.layout);
  }
  PaneLayout const& rendered_layout = preview.has_value() ? *preview : pane_view.layout;

  output.append(R"({"focusedPane":)");
  append_pane_id(output, pane_view.focused_pane);
  if (pane_view.tray_key.has_value()) {
    output.append(R"(,"trayKey":)");
    append_json_string(output, *pane_view.tray_key);
  }
  output.append(R"(,"maximized":)");
  output.append(pane_view.maximized ? "true" : "false");
  output.append(R"(,"layout":)");
  append_layout_node(output, rendered_layout, rendered_layout.root_id());
  output.append(R"(,"selection":)");
  if (!pane_view.selection.has_value()) {
    output.append("null");
  } else {
    output.append(R"({"nodes":)");
    append_node_ids(output, pane_view.selection->nodes());
    output.append(R"(,"active":)");
    append_node_id(output, pane_view.selection->active());
    output.push_back('}');
  }
  output.append(R"(,"move":)");
  if (!pane_view.move.has_value()) {
    output.append("null");
  } else {
    PreviewLayouts const layouts{.original = pane_view.layout, .rendered = rendered_layout};
    std::vector<PaneNodeId> const source_nodes =
        preview.has_value() ? map_preview_source_nodes(layouts, pane_view.move->source().nodes())
                            : pane_view.move->source().nodes();
    std::optional<PaneNodeId> const target_node =
        preview.has_value() ? map_preview_target_node(layouts, pane_view.move->target())
                            : pane_view.move->target();
    output.append(R"({"sourceNodes":)");
    append_node_ids(output, source_nodes);
    output.append(R"(,"targetNode":)");
    if (target_node.has_value()) {
      append_node_id(output, *target_node);
    } else {
      output.append("null");
    }
    output.append(R"(,"preview":)");
    output.append(preview.has_value() ? "true" : "false");
    output.push_back('}');
  }
  output.push_back('}');
}

void append_pane_preview(std::string& output, ParentPanePreview const& preview) {
  std::optional<PaneSelection> const no_selection;
  std::optional<PaneMoveSession> const no_move;
  output.append(R"({"trayKey":)");
  append_json_string(output, preview.tray_key);
  output.append(R"(,"origin":{"row":)");
  output.append(std::to_string(preview.origin_row));
  output.append(R"(,"column":)");
  output.append(std::to_string(preview.origin_column));
  output.append(R"(},"size":{"rows":)");
  output.append(std::to_string(preview.size.rows));
  output.append(R"(,"cols":)");
  output.append(std::to_string(preview.size.cols));
  output.append(R"(},"paneView":)");
  append_pane_view(output, ParentPaneView{
                               .layout = preview.layout,
                               .focused_pane = preview.focused_pane,
                               .maximized = preview.maximized,
                               .selection = no_selection,
                               .move = no_move,
                           });
  output.push_back('}');
}

std::string_view agent_state_wire_name(AgentSessionState const state) {
  switch (state) {
    case AgentSessionState::NEEDS_ACTION:
      return "action";
    case AgentSessionState::UNREAD_FINISHED:
      return "unread";
    case AgentSessionState::WORKING:
      return "working";
    case AgentSessionState::SEEN_IDLE:
      return "idle";
    case AgentSessionState::CLOSED:
      return "closed";
    case AgentSessionState::ARCHIVED:
      return "archived";
  }
  return "idle";
}

void append_agent_queue(std::string& output, AgentQueueStatus const& queue) {
  output.append(R"({"sidePaneOpen":)");
  output.append(queue.side_pane_open ? "true" : "false");
  output.append(R"(,"counts":{"agents":)");
  output.append(std::to_string(queue.counts.agents));
  output.append(R"(,"working":)");
  output.append(std::to_string(queue.counts.working));
  output.append(R"(,"action":)");
  output.append(std::to_string(queue.counts.action));
  output.append(R"(,"unread":)");
  output.append(std::to_string(queue.counts.unread));
  output.append(R"(},"archivedCount":)");
  output.append(std::to_string(queue.archived_count));
  if (queue.notice.has_value()) {
    output.append(R"(,"notice":)");
    append_json_string(output, *queue.notice);
  }
  if (queue.pending_archive_session_id.has_value()) {
    output.append(R"(,"pendingArchiveSessionId":)");
    append_json_string(output, *queue.pending_archive_session_id);
  }
  if (queue.pending_archive_session_generation.has_value()) {
    output.append(R"(,"pendingArchiveSessionGeneration":)");
    output.append(std::to_string(*queue.pending_archive_session_generation));
  }
  if (queue.sessions_truncated) {
    output.append(R"(,"sessionsTruncated":true)");
  }
  if (queue.picker_view.has_value()) {
    output.append(R"(,"pickerView":)");
    append_json_string(output, *queue.picker_view);
  }
  if (queue.picker_mode.has_value()) {
    output.append(R"(,"pickerMode":)");
    append_json_string(output, *queue.picker_mode);
  }
  output.append(R"(,"sessions":[)");
  for (std::size_t index = 0U; index < queue.sessions.size(); ++index) {
    if (index > 0U) {
      output.push_back(',');
    }
    AgentQueueStatusItem const& item = queue.sessions[index];
    output.append(R"({"id":)");
    append_json_string(output, item.id);
    if (item.discussion.has_value()) {
      DiscussionQueueStatusSummary const& disc = *item.discussion;
      output.append(R"(,"kind":"discussion")");
      output.append(R"(,"state":)");
      append_json_string(output, agent_state_wire_name(item.state));
      output.append(R"(,"stateLabel":)");
      append_json_string(output, agent_state_label(item.state));
      if (disc.reason.has_value()) {
        output.append(R"(,"reason":)");
        append_json_string(output, *disc.reason);
      }
      if (item.priority_rank.has_value()) {
        output.append(R"(,"priorityRank":)");
        output.append(std::to_string(*item.priority_rank));
      }
      output.append(R"(,"trayKey":)");
      append_json_string(output, item.tray_key);
      output.append(R"(,"trayLabel":)");
      append_json_string(output, item.tray_label);
      output.append(R"(,"age":)");
      append_json_string(output, item.age_label);
      output.append(R"(,"topic":)");
      append_json_string(output, disc.topic);
      if (!disc.mode.empty()) {
        output.append(R"(,"mode":)");
        append_json_string(output, disc.mode);
      }
      if (disc.manager_provider.has_value()) {
        output.append(R"(,"managerProvider":)");
        append_json_string(output, *disc.manager_provider);
      }
      if (disc.manager_provider_label.has_value()) {
        output.append(R"(,"managerProviderLabel":)");
        append_json_string(output, *disc.manager_provider_label);
      }
      output.append(R"(,"resolutionStatus":)");
      append_json_string(output, disc.resolution_status);
      output.append(R"(,"resolutionLabel":)");
      append_json_string(output, disc.resolution_label);
      output.append(R"(,"turnCount":)");
      output.append(std::to_string(disc.turn_count));
      output.append(R"(,"burstNumber":)");
      output.append(std::to_string(disc.burst_number));
      output.append(R"(,"summaryRevision":)");
      output.append(std::to_string(disc.summary_revision));
      output.append(R"(,"workspacePath":)");
      append_json_string(output, disc.workspace_path);
      output.append(R"(,"isGitRepository":)");
      output.append(disc.is_git_repository ? "true" : "false");
      output.append(R"(,"paused":)");
      output.append(disc.paused ? "true" : "false");
      output.append(R"(,"openDecisionCount":)");
      output.append(std::to_string(disc.open_decision_count));
      output.append(R"(,"participants":[)");
      for (std::size_t p_idx = 0U; p_idx < disc.participants.size(); ++p_idx) {
        if (p_idx > 0U) {
          output.push_back(',');
        }
        append_json_string(output, disc.participants[p_idx]);
      }
      output.append(R"(],"participantLabels":[)");
      for (std::size_t p_idx = 0U; p_idx < disc.participant_labels.size(); ++p_idx) {
        if (p_idx > 0U) {
          output.push_back(',');
        }
        append_json_string(output, disc.participant_labels[p_idx]);
      }
      output.push_back(']');
      if (disc.bound_implementer_session_id.has_value()) {
        output.append(R"(,"boundImplementerSessionId":)");
        append_json_string(output, *disc.bound_implementer_session_id);
      }
      if (disc.bound_implementer_provider.has_value()) {
        output.append(R"(,"boundImplementerProvider":)");
        append_json_string(output, *disc.bound_implementer_provider);
      }
      if (item.ledger_item_id.has_value()) {
        output.append(R"(,"ledgerItemId":)");
        append_json_string(output, *item.ledger_item_id);
      }
      output.push_back('}');
      continue;
    }
    output.append(R"(,"kind":"agent")");
    output.append(R"(,"provider":)");
    append_json_string(output, agent_provider_wire_name(item.provider));
    output.append(R"(,"providerLabel":)");
    append_json_string(output, agent_provider_display_name(item.provider));
    output.append(R"(,"state":)");
    append_json_string(output, agent_state_wire_name(item.state));
    output.append(R"(,"stateLabel":)");
    append_json_string(output, agent_state_label(item.state));
    if (item.needs_action_reason.has_value()) {
      output.append(R"(,"reason":)");
      append_json_string(output, agent_needs_action_reason_label(*item.needs_action_reason));
    }
    if (item.priority_rank.has_value()) {
      output.append(R"(,"priorityRank":)");
      output.append(std::to_string(*item.priority_rank));
    }
    output.append(R"(,"trayKey":)");
    append_json_string(output, item.tray_key);
    output.append(R"(,"trayLabel":)");
    append_json_string(output, item.tray_label);
    if (item.pane_id.has_value()) {
      output.append(R"(,"paneId":)");
      append_pane_id(output, *item.pane_id);
    }
    output.append(R"(,"age":)");
    append_json_string(output, item.age_label);
    output.append(R"(,"resumable":)");
    output.append(item.resumable ? "true" : "false");
    if (item.prompt_snippet.has_value()) {
      output.append(R"(,"prompt":)");
      append_json_string(output, *item.prompt_snippet);
    }
    if (item.spawned_by.has_value()) {
      output.append(R"(,"spawnedBy":)");
      append_json_string(output, *item.spawned_by);
    }
    if (item.ledger_item_id.has_value()) {
      output.append(R"(,"ledgerItemId":)");
      append_json_string(output, *item.ledger_item_id);
    }
    output.push_back('}');
  }
  output.push_back(']');
  if (queue.pending_archive_discussion_id.has_value()) {
    output.append(R"(,"pendingArchiveDiscussionId":)");
    append_json_string(output, *queue.pending_archive_discussion_id);
  }
  if (queue.pending_archive_discussion_generation.has_value()) {
    output.append(R"(,"pendingArchiveDiscussionGeneration":)");
    output.append(std::to_string(*queue.pending_archive_discussion_generation));
  }
  if (queue.pending_archive_discussion_topic.has_value()) {
    output.append(R"(,"pendingArchiveDiscussionTopic":)");
    append_json_string(output, *queue.pending_archive_discussion_topic);
  }
  // R8-M1: Always emit openDiscussionId ("" when closed) whenever agentQueue is serialized so
  // clients can distinguish authoritative closure during session compaction from partial omission.
  output.append(R"(,"openDiscussionId":)");
  append_json_string(output, queue.open_discussion_id.has_value()
                                 ? std::string_view(*queue.open_discussion_id)
                                 : std::string_view{});
  if (queue.archived_discussions_count > 0U) {
    output.append(R"(,"archivedDiscussionsCount":)");
    output.append(std::to_string(queue.archived_discussions_count));
  }
  if (queue.active_workspace_path.has_value()) {
    output.append(R"(,"activeWorkspacePath":)");
    append_json_string(output, *queue.active_workspace_path);
  }
  if (queue.active_workspace_is_git.has_value()) {
    output.append(R"(,"activeWorkspaceIsGit":)");
    output.append(*queue.active_workspace_is_git ? "true" : "false");
  }
  output.push_back('}');
}

}  // namespace

std::string serialize_parent_status(ParentStatus const& status) {
  std::string output = R"({"type":"parent.status","commandMode":)";
  output.append(status.command_mode ? "true" : "false");
  output.append(R"(,"trayKey":)");
  append_json_string(output, status.active_tray.key());
  output.append(R"(,"trayLabel":)");
  append_json_string(output, status.active_tray_label.has_value() ? *status.active_tray_label
                                                                  : status.active_tray.label());
  output.append(R"(,"overlay":)");
  append_json_string(output, overlay_name(status.overlay));
  if (status.worktree_overlay_start_row.has_value()) {
    output.append(R"(,"worktreeOverlayStartRow":)");
    output.append(std::to_string(*status.worktree_overlay_start_row));
  }
  if (status.worktree_overlay_controls.has_value()) {
    WorktreeOverlayControls const& controls = *status.worktree_overlay_controls;
    output.append(R"(,"worktreeControls":{"canClear":)");
    output.append(controls.can_clear ? "true" : "false");
    output.append(R"(,"canRemove":)");
    output.append(controls.can_remove ? "true" : "false");
    output.append(R"(,"confirming":)");
    output.append(controls.confirming ? "true" : "false");
    output.append(R"(,"editing":)");
    output.append(controls.editing ? "true" : "false");
    output.append(R"(,"running":)");
    output.append(controls.running ? "true" : "false");
    output.push_back('}');
  }
  output.append(R"(,"paneMode":)");
  append_json_string(output, pane_mode_name(status.pane_mode));
  output.append(R"(,"paneSelectedNodes":)");
  output.append(std::to_string(status.pane_selected_nodes));
  if (status.agent_queue.has_value()) {
    output.append(R"(,"agentQueue":)");
    append_agent_queue(output, *status.agent_queue);
  }
  if (status.clipboard.has_value()) {
    ClipboardStatus const& clip = *status.clipboard;
    output.append(R"(,"clipboard":{"shortCount":)");
    output.append(std::to_string(clip.short_count));
    output.append(R"(,"longCount":)");
    output.append(std::to_string(clip.long_count));
    output.append(R"(,"longTotalBytes":)");
    output.append(std::to_string(clip.long_total_bytes));
    if (clip.picker_view.has_value()) {
      output.append(R"(,"pickerView":)");
      append_json_string(output, *clip.picker_view);
    }
    if (clip.notice.has_value()) {
      output.append(R"(,"notice":)");
      append_json_string(output, *clip.notice);
    }
    output.push_back('}');
  }
  if (status.worktree_launch_provider.has_value()) {
    output.append(R"(,"worktreeLaunchProvider":)");
    append_json_string(output, *status.worktree_launch_provider);
  }
  if (status.file_search.has_value()) {
    FileSearchSidePaneStatus const& fs = *status.file_search;
    output.append(R"(,"fileSearch":{"open":)");
    output.append(fs.open ? "true" : "false");
    output.append(R"(,"folder":)");
    append_json_string(output, fs.folder);
    output.append(R"(,"folderOverridden":)");
    output.append(fs.folder_overridden ? "true" : "false");
    output.append(R"(,"fileQuery":)");
    append_json_string(output, fs.file_query);
    output.append(R"(,"fileRegex":)");
    output.append(fs.file_regex ? "true" : "false");
    output.append(R"(,"contentQuery":)");
    append_json_string(output, fs.content_query);
    output.append(R"(,"contentRegex":)");
    output.append(fs.content_regex ? "true" : "false");
    output.append(R"(,"searching":)");
    output.append(fs.searching ? "true" : "false");
    if (fs.error.has_value()) {
      output.append(R"(,"error":)");
      append_json_string(output, *fs.error);
    }
    if (fs.notice.has_value()) {
      output.append(R"(,"notice":)");
      append_json_string(output, *fs.notice);
    }
    output.push_back('}');
  }
  if (status.ledger.has_value()) {
    LedgerSidePaneStatus const& ledger = *status.ledger;
    output.append(R"(,"ledger":{"open":)");
    output.append(ledger.open ? "true" : "false");
    output.append(R"(,"counts":{"open":)");
    output.append(std::to_string(ledger.open_count));
    output.append(R"(,"inProgress":)");
    output.append(std::to_string(ledger.in_progress_count));
    output.append(R"(,"done":)");
    output.append(std::to_string(ledger.done_count));
    output.append(R"(,"archived":)");
    output.append(std::to_string(ledger.archived_count));
    output.append(R"(},"revision":)");
    output.append(std::to_string(ledger.revision));
    if (ledger.picker_view.has_value()) {
      output.append(R"(,"pickerView":)");
      append_json_string(output, *ledger.picker_view);
    }
    if (ledger.notice.has_value()) {
      output.append(R"(,"notice":)");
      append_json_string(output, *ledger.notice);
    }
    output.push_back('}');
  }
  if (!status.trays.empty()) {
    output.append(R"(,"trays":[)");
    for (std::size_t index = 0U; index < status.trays.size(); ++index) {
      if (index > 0U) {
        output.push_back(',');
      }
      TrayChoiceStatus const& tray = status.trays[index];
      output.append(R"({"key":)");
      append_json_string(output, tray.key);
      output.append(R"(,"label":)");
      append_json_string(output, tray.label);
      output.append(R"(,"kind":)");
      append_json_string(output, tray.kind);
      output.append(R"(,"active":)");
      output.append(tray.active ? "true" : "false");
      output.append(R"(,"live":)");
      output.append(tray.live ? "true" : "false");
      if (!tray.available) {
        output.append(R"(,"available":false)");
      }
      if (tray.protected_tray) {
        output.append(R"(,"protected":true)");
      }
      output.push_back('}');
    }
    output.push_back(']');
  }
  if (!status.repositories.empty()) {
    output.append(R"(,"repositories":[)");
    for (std::size_t index = 0U; index < status.repositories.size(); ++index) {
      if (index > 0U) {
        output.push_back(',');
      }
      append_json_string(output, status.repositories[index]);
    }
    output.push_back(']');
  }
  if (!status.repository_nicknames.empty()) {
    output.append(R"(,"repositoryNicknames":{)");
    bool first = true;
    for (auto const& [repo_root, nickname] : status.repository_nicknames) {
      if (!first) {
        output.push_back(',');
      }
      first = false;
      append_json_string(output, repo_root);
      output.push_back(':');
      append_json_string(output, nickname);
    }
    output.push_back('}');
  }
  if (status.tray_operation.has_value()) {
    TrayOperationStatus const& op = *status.tray_operation;
    output.append(R"(,"trayOperation":{"state":)");
    append_json_string(output, op.state);
    output.append(R"(,"branch":)");
    append_json_string(output, op.branch);
    output.append(R"(,"repositoryRoot":)");
    append_json_string(output, op.repository_root);
    output.push_back('}');
  }
  if (!status.panes.empty()) {
    output.append(R"(,"panes":[)");
    for (std::size_t index = 0U; index < status.panes.size(); ++index) {
      if (index > 0U) {
        output.push_back(',');
      }
      LivePaneStatus const& pane = status.panes[index];
      output.append(R"({"trayKey":)");
      append_json_string(output, pane.tray_key);
      output.append(R"(,"trayLabel":)");
      append_json_string(output, pane.tray_label);
      output.append(R"(,"paneId":")");
      output.append(std::to_string(pane.pane_id.value()));
      output.append(R"(","activeTray":)");
      output.append(pane.active_tray ? "true" : "false");
      output.append(R"(,"focused":)");
      output.append(pane.focused ? "true" : "false");
      output.append(R"(,"busy":)");
      output.append(pane.busy ? "true" : "false");
      if (pane.agent_session_id.has_value()) {
        output.append(R"(,"agentSessionId":)");
        append_json_string(output, *pane.agent_session_id);
      }
      output.push_back('}');
    }
    output.push_back(']');
  }
  if (status.host_resources.has_value() && status.host_resources->has_any()) {
    HostResourcesStatus const& resources = *status.host_resources;
    output.append(R"(,"hostResources":{)");
    bool has_field = false;
    if (resources.cpu_percent.has_value()) {
      output.append(R"("cpuPercent":)");
      output.append(std::to_string(resources.cpu_percent->value()));
      has_field = true;
    }
    if (resources.memory_percent.has_value()) {
      if (has_field) {
        output.push_back(',');
      }
      output.append(R"("memoryPercent":)");
      output.append(std::to_string(resources.memory_percent->value()));
    }
    output.push_back('}');
  }
  output.push_back('}');
  return output;
}

std::string serialize_parent_status(ParentStatus const& status, ParentPaneView const& pane_view) {
  std::string output = serialize_parent_status(status);
  output.pop_back();
  output.append(R"(,"paneView":)");
  append_pane_view(output, pane_view);
  output.push_back('}');
  return output;
}

std::string serialize_parent_status(ParentStatus const& status, ParentPaneView const& pane_view,
                                    ParentPanePreview const& pane_preview) {
  std::string output = serialize_parent_status(status, pane_view);
  output.pop_back();
  output.append(R"(,"panePreview":)");
  append_pane_preview(output, pane_preview);
  output.push_back('}');
  return output;
}

namespace {

std::string truncate_utf8_status_field(std::string_view const text, std::size_t const max_bytes) {
  if (text.size() <= max_bytes) {
    return std::string(text);
  }
  if (max_bytes <= 3U) {
    std::string dots(max_bytes, '.');
    return dots;
  }
  std::size_t limit = max_bytes - 3U;
  while (limit > 0U && (static_cast<unsigned char>(text[limit]) & 0xC0U) == 0x80U) {
    --limit;
  }
  std::string out(text.substr(0U, limit));
  out.append("...");
  return out;
}

bool is_protected_queue_item(AgentQueueStatus const& queue, AgentQueueStatusItem const& item) {
  return (queue.open_discussion_id.has_value() && item.id == *queue.open_discussion_id) ||
         (queue.pending_archive_discussion_id.has_value() &&
          item.id == *queue.pending_archive_discussion_id) ||
         (queue.pending_archive_session_id.has_value() &&
          item.id == *queue.pending_archive_session_id);
}

bool is_attached_pane_session(ParentStatus const& status, AgentQueueStatusItem const& item) {
  if (item.discussion.has_value()) {
    return false;
  }
  return std::ranges::any_of(status.panes, [&](LivePaneStatus const& pane) {
    return pane.agent_session_id.has_value() && *pane.agent_session_id == item.id;
  });
}

}  // namespace

std::string serialize_parent_status_bounded(ParentStatus status, ParentPaneView const& pane_view,
                                            std::size_t const max_bytes) {
  std::string serialized = serialize_parent_status(status, pane_view);
  if (serialized.size() <= max_bytes) {
    return serialized;
  }

  // Pass 1: compact verbose optional display previews while keeping all rows and routing keys
  // (session.id, session.tray_key) intact.
  if (status.agent_queue.has_value()) {
    AgentQueueStatus& queue = *status.agent_queue;
    if (queue.notice.has_value()) {
      queue.notice = truncate_utf8_status_field(*queue.notice, 160U);
    }
    if (queue.pending_archive_discussion_topic.has_value()) {
      queue.pending_archive_discussion_topic =
          truncate_utf8_status_field(*queue.pending_archive_discussion_topic, 120U);
    }
    for (AgentQueueStatusItem& item : queue.sessions) {
      item.prompt_snippet.reset();
      item.spawned_by.reset();
      item.ledger_item_id.reset();
      item.tray_label = truncate_utf8_status_field(item.tray_label, 80U);
      if (item.discussion.has_value()) {
        item.discussion->topic = truncate_utf8_status_field(item.discussion->topic, 80U);
        item.discussion->workspace_path =
            truncate_utf8_status_field(item.discussion->workspace_path, 120U);
        if (item.discussion->reason.has_value()) {
          item.discussion->reason = truncate_utf8_status_field(*item.discussion->reason, 80U);
        }
      }
    }
    serialized = serialize_parent_status(status, pane_view);
    if (serialized.size() <= max_bytes) {
      return serialized;
    }

    // Pass 2: trim trailing non-essential rows while preserving counts, active/open targets, and
    // prioritizing retention of sessions attached to live panes before shedding them.
    auto trim_rows_matching = [&](auto const& can_drop) {
      while (serialized.size() > max_bytes) {
        std::size_t removable = 0U;
        for (AgentQueueStatusItem const& item : queue.sessions) {
          if (can_drop(item)) {
            ++removable;
          }
        }
        if (removable == 0U) {
          break;
        }
        queue.sessions_truncated = true;
        std::size_t to_drop = std::max<std::size_t>(1U, (removable + 3U) / 4U);
        for (std::size_t idx = queue.sessions.size(); idx > 0U && to_drop > 0U; --idx) {
          if (can_drop(queue.sessions[idx - 1U])) {
            queue.sessions.erase(queue.sessions.begin() + static_cast<std::ptrdiff_t>(idx - 1U));
            --to_drop;
          }
        }
        serialized = serialize_parent_status(status, pane_view);
      }
    };
    trim_rows_matching([&](AgentQueueStatusItem const& item) {
      return !is_protected_queue_item(queue, item) && !is_attached_pane_session(status, item);
    });
    if (serialized.size() <= max_bytes) {
      return serialized;
    }
    trim_rows_matching(
        [&](AgentQueueStatusItem const& item) { return !is_protected_queue_item(queue, item); });
    if (serialized.size() <= max_bytes) {
      return serialized;
    }
  }

  // Pass 3: trim secondary metadata arrays if status is still over budget.
  status.repositories.clear();
  std::erase_if(status.trays, [](TrayChoiceStatus const& tray) { return !tray.active; });
  std::erase_if(status.panes, [](LivePaneStatus const& pane) { return !pane.active_tray; });
  serialized = serialize_parent_status(status, pane_view);
  if (serialized.size() <= max_bytes) {
    return serialized;
  }

  // Pass 4: compact remaining display fields without corrupting surviving routing identifiers
  // (session.id and session.tray_key remain verbatim or the row is omitted with sessionsTruncated).
  status.trays.clear();
  status.panes.clear();
  status.clipboard.reset();
  status.file_search.reset();
  status.tray_operation.reset();
  status.worktree_overlay_controls.reset();
  if (status.ledger.has_value()) {
    status.ledger->notice.reset();
  }
  if (status.agent_queue.has_value()) {
    AgentQueueStatus& queue = *status.agent_queue;
    // R12-M2: NEVER corrupt routing/creation path active_workspace_path with "..." ellipsis
    // truncation! Either preserve active_workspace_path verbatim or omit it cleanly along with
    // active_workspace_is_git when tighter compaction is needed.
    if (queue.notice.has_value()) {
      queue.notice = truncate_utf8_status_field(*queue.notice, 96U);
    }
    if (queue.pending_archive_discussion_topic.has_value()) {
      queue.pending_archive_discussion_topic =
          truncate_utf8_status_field(*queue.pending_archive_discussion_topic, 64U);
    }
    for (AgentQueueStatusItem& item : queue.sessions) {
      item.tray_label = truncate_utf8_status_field(item.tray_label, 48U);
      item.age_label = truncate_utf8_status_field(item.age_label, 24U);
      if (item.discussion.has_value()) {
        item.discussion->topic = truncate_utf8_status_field(item.discussion->topic, 48U);
        item.discussion->workspace_path =
            truncate_utf8_status_field(item.discussion->workspace_path, 64U);
        item.discussion->reason.reset();
        item.discussion->participants.clear();
        item.discussion->participant_labels.clear();
        item.discussion->manager_provider.reset();
        item.discussion->manager_provider_label.reset();
      }
    }
    serialized = serialize_parent_status(status, pane_view);
    if (serialized.size() <= max_bytes) {
      return serialized;
    }
    // Omit active_workspace_path + notice before dropping surviving rows.
    queue.active_workspace_path.reset();
    queue.active_workspace_is_git = false;
    queue.notice.reset();
    queue.pending_archive_discussion_topic.reset();
    serialized = serialize_parent_status(status, pane_view);
    if (serialized.size() <= max_bytes) {
      return serialized;
    }
    if (!queue.sessions.empty()) {
      queue.sessions.clear();
      queue.sessions_truncated = true;
    }
  }
  status.ledger.reset();
  serialized = serialize_parent_status(status, pane_view);
  if (serialized.size() <= max_bytes) {
    return serialized;
  }

  // Pass 5: unconditional final budget invariant — drop paneView and oversized top-level fields
  // if they alone exceed max_bytes. R7-M1: NEVER strip open_discussion_id while leaving agent_queue
  // intact (which looks like an authoritative closed discussion to clients!); if agent_queue with
  // its open_discussion_id does not fit, drop agent_queue entirely.
  serialized = serialize_parent_status(status);
  if (serialized.size() <= max_bytes) {
    return serialized;
  }
  status.agent_queue.reset();
  status.worktree_launch_provider.reset();
  serialized = serialize_parent_status(status);
  if (serialized.size() <= max_bytes) {
    return serialized;
  }
  // Never fabricate a bogus active tray key (such as "anonymous:1"): emit a minimal valid status
  // frame with empty trayKey/trayLabel and explicit statusTruncated=true when active_tray itself
  // exceeds max_bytes.
  std::string minimal = R"({"type":"parent.status","commandMode":)";
  minimal.append(status.command_mode ? "true" : "false");
  minimal.append(R"(,"trayKey":"","trayLabel":"","statusTruncated":true,"overlay":)");
  append_json_string(minimal, overlay_name(status.overlay));
  minimal.append(R"(,"paneMode":)");
  append_json_string(minimal, pane_mode_name(status.pane_mode));
  minimal.append(R"(,"paneSelectedNodes":)");
  minimal.append(std::to_string(status.pane_selected_nodes));
  minimal.push_back('}');
  return minimal;
}

}  // namespace moe::parent
