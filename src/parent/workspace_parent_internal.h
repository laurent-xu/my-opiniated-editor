#pragma once

#include <poll.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "src/base/file_descriptor.h"
#include "src/base/process_id.h"
#include "src/base/terminal_size.h"
#include "src/parent/agent/agent_provider_event_channel.h"
#include "src/parent/agent/agent_session.h"
#include "src/parent/agent/agent_session_id.h"
#include "src/parent/agent/agent_session_overlay.h"
#include "src/parent/agent/agent_session_runtime.h"
#include "src/parent/agent/osc_program_status_parser.h"
#include "src/parent/clipboard/clipboard_manager.h"
#include "src/parent/clipboard/clipboard_overlay.h"
#include "src/parent/clipboard/clipboard_types.h"
#include "src/parent/discussion/discussion_manager.h"
#include "src/parent/discussion/discussion_queue_projection.h"
#include "src/parent/input/command/parent_input_command.h"
#include "src/parent/input/parent_input_decoder.h"
#include "src/parent/ipc/workspace_ipc_channel.h"
#include "src/parent/ledger/ledger_manager.h"
#include "src/parent/ledger/ledger_overlay.h"
#include "src/parent/ledger/ledger_types.h"
#include "src/parent/overlay/path_picker_overlay.h"
#include "src/parent/overlay/text_editor_overlay.h"
#include "src/parent/runtime/parent_command_dispatcher.h"
#include "src/parent/search/file_search_runner.h"
#include "src/parent/search/selection_search_history.h"
#include "src/parent/shell/shell_configuration.h"
#include "src/parent/status/host_resource_sampler.h"
#include "src/parent/tray/tray_manager.h"
#include "src/parent/workspace_parent_wire.h"
#include "src/parent/worktree/overlay/worktree_overlay_process.h"
#include "src/parent/worktree/worktree_display_name.h"

namespace moe::parent {

inline constexpr base::TerminalSize DEFAULT_TERMINAL_SIZE{.rows = 24, .cols = 80};
inline constexpr std::chrono::milliseconds PASTE_STALL_TIMEOUT{5000};
inline constexpr std::size_t MAX_QUEUED_PASTE_BYTES_PER_PANE =
    static_cast<std::size_t>(20U) * 1024U * 1024U;
inline constexpr std::chrono::milliseconds ARCHIVE_STOP_GRACE_PERIOD{2500};
inline constexpr base::FileDescriptor PARENT_INPUT_DESCRIPTOR{STDIN_FILENO};
inline constexpr base::FileDescriptor PARENT_OUTPUT_DESCRIPTOR{STDOUT_FILENO};
inline constexpr std::string_view CLEAR_TERMINAL_SURFACE =
    "\x1b[?1049l\x1b[?1l\x1b[?5l\x1b[?6l\x1b[?7h\x1b[?25h"
    "\x1b[?1000l\x1b[?1002l\x1b[?1003l\x1b[?1004l\x1b[?1006l\x1b[?2004l\x1b[?2026l"
    "\x1b[r\x1b[0m\x1b[H\x1b[2J\x1b[3J";

struct ProcStatIdentity {
  char state = '\0';
  base::ProcessId ppid{0};
  base::ProcessId pgrp{0};
  std::uint64_t starttime = 0U;
};

struct CommittedLaunchIdentity {
  base::ProcessId process_group{0};
  std::optional<base::ProcessId> supervisor_pid = std::nullopt;
  std::optional<std::uint64_t> supervisor_starttime = std::nullopt;
};

struct PendingProcessKill {
  std::string tray_key;
  PaneId pane_id;
  base::ProcessId process_group;
  std::chrono::steady_clock::time_point escalate_at;
  std::optional<base::ProcessId> supervisor_pid = std::nullopt;
  std::optional<std::uint64_t> supervisor_starttime = std::nullopt;
};

struct FileSearchContext {
  AsyncFileSearchRunner runner;
  bool open = false;
  std::optional<std::filesystem::path> folder_override;
  std::string file_query;
  bool file_regex = false;
  std::string content_query;
  bool content_regex = false;
  bool searching = false;
  std::uint64_t next_search_id = 1U;
  std::uint64_t latest_search_id = 0U;
  std::string last_tray_key;
  std::optional<FileSearchResponse> last_response;
  std::optional<std::string> error;
  std::optional<std::string> notice;
};

struct ClipboardContext {
  ClipboardManager manager;
  std::unique_ptr<ClipboardOverlay> overlay;
  std::filesystem::path parent_executable;
  std::string fzf_executable;
};

inline constexpr std::size_t MAX_CONCURRENT_TRAY_PROVISIONS = 4U;

struct LedgerContext {
  LedgerManager manager;
  std::unique_ptr<LedgerOverlay> overlay;
  std::string fzf_executable;
};

struct PendingDiscussionCreate {
  DiscussionLocation base_location;
  std::string topic;
  DiscussionMode mode = DiscussionMode::SYNTHESIS;
  std::optional<AgentProvider> manager_provider = std::nullopt;
  std::vector<AgentProvider> participants;
  std::optional<std::string> ledger_item_id = std::nullopt;
  bool autopilot_enabled = false;
  std::optional<AgentProvider> autopilot_implementer_provider = std::nullopt;
  bool open_in_ui = true;
  bool cancelled = false;
  std::optional<DiscussionId> open_discussion_at_request = std::nullopt;
  std::string active_tray_at_request;
  PaneId active_pane_at_request;
  AsyncGitWorktreeProbe probe;
};

struct DiscussionContext {
  DiscussionManager manager;
  UnifiedQueueCoordinator queue;
  std::vector<PendingDiscussionCreate> pending_creates;
};

struct PendingTrayProvision {
  std::unique_ptr<WorktreeOverlayProcess> process;
  std::filesystem::path repository_root;
  std::string branch;
  std::filesystem::path worktree_path;
  std::optional<AgentProvider> launch_provider = std::nullopt;
  bool launch_shell = false;
  std::string initial_prompt;
  bool focus_on_complete = true;
  std::optional<std::string> spawned_by = std::nullopt;
  std::optional<std::string> ledger_item_id = std::nullopt;
  std::uint32_t spawn_depth = 0U;
  LedgerDispatchMode dispatch_mode = LedgerDispatchMode::SINGLE_AGENT;
};

struct WorkspaceServices {
  ClipboardContext clipboard;
  LedgerContext ledger;
  DiscussionContext discussion;
  FileSearchContext file_search;
  std::unique_ptr<WorkspaceIpcChannel> ipc;
  std::optional<EditorIntegrationPaths> editor_scripts;
  std::unique_ptr<TextEditorOverlay> search_editor_overlay;
  SelectionSearchHistory search_history;
  std::unique_ptr<PathPickerOverlay> search_history_overlay;
  std::vector<std::string> search_history_overlay_queries;
  std::filesystem::path parent_executable;
  std::filesystem::path protected_worktree_path;
  std::filesystem::path worktree_registry_path;
  std::string git_executable;
  std::optional<std::filesystem::file_time_type> known_worktrees_mtime;
  std::vector<std::filesystem::path> known_repositories;
  std::vector<std::filesystem::path> known_worktrees;
  std::vector<std::filesystem::path> tracked_worktrees;
  WorktreeDisplayIndex worktree_display;
  std::map<std::filesystem::path, std::string> known_live_worktree_branches;
  std::vector<PendingTrayProvision> pending_tray_provisions;
  HostResourceSampler host_resources;
  std::uint64_t user_navigation_epoch = 0U;
};

struct PendingTrayAgentLaunch {
  AgentProvider provider;
  std::optional<QuotedPromptContext> quoted;
};

struct PendingReviewDeliveryGuard {
  DiscussionId discussion_id;
  CheckpointId checkpoint_id;
  std::uint32_t pass_number = 0U;
  SnapshotFingerprint expected_fingerprint;
};

struct PendingDelayedWrite {
  std::string tray_key;
  PaneId pane_id;
  std::string bytes;
  std::chrono::steady_clock::time_point send_at;
  std::optional<AgentSessionId> expected_agent_session_id = std::nullopt;
  std::optional<PendingReviewDeliveryGuard> review_delivery_guard = std::nullopt;
};

struct PendingPanePaste {
  std::string tray_key;
  PaneId pane_id;
  std::string payload;
  std::size_t offset = 0U;
  bool submit_enter_after = false;
  std::chrono::steady_clock::time_point last_progress_at;
  std::optional<AgentSessionId> expected_agent_session_id = std::nullopt;
  std::optional<PendingReviewDeliveryGuard> review_delivery_guard = std::nullopt;
};

struct VerifiedLaunchPaths {
  std::filesystem::path ticket_file;
  std::filesystem::path claimed_file;
  std::filesystem::path committed_file;
  std::filesystem::path status_file;
  std::filesystem::path directory;
};

enum class PendingAgentLaunchKind : std::uint8_t {
  NEW_AGENT,
  DISCUSSION_HANDOFF,
  RESUME_AGENT,
  SHELL_COMMAND,
  EDITOR_COMMAND,
};

enum class PendingAgentLaunchPhase : std::uint8_t {
  WAITING_FOR_PROMPT,
  WAITING_FOR_VERIFIED_LAUNCH,
  WAITING_FOR_COMMITTED_STATUS,
};

struct PendingDiscussionHandoffInfo {
  DiscussionId discussion_id;
  std::string request_id;
  AgentProvider provider = AgentProvider::CODEX;
  std::string approved_prompt;
  std::uint64_t approved_summary_revision = 0U;
  bool allow_replace_live_implementer = false;
  bool autopilot_initiated = false;
  std::optional<std::string> ledger_item_id = std::nullopt;
  std::optional<std::string> invalidated_reason = std::nullopt;
  std::uint64_t initiating_navigation_epoch = 0U;
};

struct PendingAgentLaunch {
  PendingAgentLaunchKind kind = PendingAgentLaunchKind::NEW_AGENT;
  PendingAgentLaunchPhase phase = PendingAgentLaunchPhase::WAITING_FOR_PROMPT;
  std::string tray_key;
  PaneId pane_id;
  std::chrono::steady_clock::time_point deadline;

  AgentProvider provider = AgentProvider::CODEX;
  std::optional<std::string> initial_prompt = std::nullopt;
  AgentLaunchProvenance provenance;
  std::optional<std::filesystem::path> working_directory_override = std::nullopt;
  std::optional<LedgerDispatchMode> ledger_dispatch_mode = std::nullopt;
  std::optional<std::string> success_notice = std::nullopt;
  bool focus_on_complete = true;

  std::optional<AgentSessionId> resume_session_id = std::nullopt;
  std::filesystem::path resume_workspace_path;

  std::string shell_input;
  std::vector<std::string> editor_command;
  std::optional<std::string> editor_notice_on_success = std::nullopt;

  std::optional<PendingDiscussionHandoffInfo> handoff = std::nullopt;

  std::optional<AgentSessionId> launched_session_id = std::nullopt;
  std::optional<std::filesystem::path> owned_prompt_file = std::nullopt;
  std::optional<VerifiedLaunchPaths> verified_paths = std::nullopt;
  std::optional<std::string> collision_error = std::nullopt;
};

struct TrackedVerifiedLaunch {
  std::string session_id;
  CommittedLaunchIdentity identity;
};

struct AgentContext {
  std::unique_ptr<AgentProviderEventChannel> event_channel;
  AgentSessionRuntime runtime;
  std::unique_ptr<AgentSessionOverlay> overlay;
  std::string fzf_executable;
  bool browser_document_visible = false;
  std::string visible_tray_key;
  std::vector<PaneId> visible_panes;
  bool mobile_document_visible = false;
  std::string mobile_visible_tray_key;
  std::optional<PaneId> mobile_visible_pane;
  std::chrono::steady_clock::time_point mobile_visibility_expires_at;
  std::map<std::pair<std::string, PaneId>, OscProgramStatusParser> pane_status_parsers;
  std::vector<PendingProcessKill> pending_kills;
  std::vector<PendingDelayedWrite> pending_delayed_writes;
  std::vector<PendingPanePaste> pending_pane_pastes;
  std::vector<PendingAgentLaunch> pending_launches;
  // R14-H3: Rolled-back/rejected discussion handoff launch IDs whose late/shutdown hooks MUST
  // NEVER fall back to native-ID lookup or relocate/mutate existing sessions.
  std::unordered_set<std::string> revoked_handoff_launch_ids;
  // R14-H4 + R15-H2: Active confirmed verified-launch supervisor identities tracked by session ID
  // and pane (with originating session ownership) so multi-pane archive and pane teardown cleanly
  // trigger descendant cleanup without leaking stale identities onto reused panes.
  std::unordered_map<std::string, CommittedLaunchIdentity> confirmed_verified_launches;
  std::map<std::pair<std::string, PaneId>, TrackedVerifiedLaunch>
      confirmed_verified_launches_by_pane;
  AgentSessionTimestamp last_maintenance_at;
  std::optional<PendingTrayAgentLaunch> pending_tray_launch;
  std::optional<QuotedPromptContext> pending_existing_session_quote;
  std::chrono::steady_clock::time_point last_preview_redraw_at;
  bool preview_redraw_dirty = false;
};

struct ParentChannels {
  std::optional<base::FileDescriptor> status;
  std::optional<base::FileDescriptor> view;
};

struct ClipboardBroadcastOptions {
  std::string_view source_label;
  bool sync_browser = true;
  std::optional<EditorPaneIdentity> exclude_editor = std::nullopt;
};

struct FocusOrResumeResult {
  bool changed = false;
  bool sources_invalidated = false;
};

struct ArchivePaneTeardownResult {
  bool closed_pane = false;
};

struct PanePasteRequest {
  std::string_view tray_key;
  PaneId pane_id;
  std::string_view text;
  bool submit_enter_after = false;
  std::optional<AgentSessionId> expected_agent_session_id = std::nullopt;
  std::optional<PendingReviewDeliveryGuard> review_delivery_guard = std::nullopt;
};

struct AgentLaunchResult {
  bool launched = false;
  bool pending = false;
  bool sources_invalidated = false;
  bool redraw = false;
  std::optional<AgentSessionId> session_id = std::nullopt;
  std::string tray_key;
  std::optional<PaneId> pane_id = std::nullopt;
  std::optional<std::string> error = std::nullopt;
};

struct TrayAgentSpawnRequest {
  std::string repository_root;
  std::string branch;
  std::string target_tray_key;
  std::string provider;
  LedgerDispatchMode dispatch_mode = LedgerDispatchMode::SINGLE_AGENT;
  std::string initial_prompt;
  std::optional<std::string> ledger_item_id = std::nullopt;
  bool focus = true;
  bool from_agent = false;
  std::string caller_provider;
  std::string caller_tray_key;
  std::uint32_t caller_spawn_depth = 0U;
};

struct TrayAgentSpawnResult {
  bool ok = false;
  std::string status;
  std::string tray_key;
  std::string branch;
  std::string worktree_path;
  std::string session_id;
  std::string discussion_id;
  std::string ledger_item_id;
  std::string error;
  bool sources_invalidated = false;
  bool redraw = false;
};

struct TrayOutputDrawResult {
  std::optional<AgentSessionId> completed_turn_session_id;
  bool returned_to_prompt = false;
  bool agent_state_changed = false;
};

// Surface, status, and shared I/O helpers (workspace_parent_surface.cc).
inline bool has_value(char const* const value) noexcept {
  return value != nullptr && value[0] != '\0';
}
std::string shell_quote_single(std::string_view value);
base::TerminalSize terminal_size_from(base::FileDescriptor terminal);
bool same_size(base::TerminalSize left, base::TerminalSize right);
pollfd readable_descriptor(base::FileDescriptor descriptor);
void write_all(base::FileDescriptor output, std::string_view bytes);
std::filesystem::path current_parent_executable();
std::string configured_editor_executable();

void send_open_prompt_composer_event(std::optional<base::FileDescriptor> view_descriptor,
                                     AgentProvider provider, TrayId const& tray_id,
                                     WorkspaceServices const& services,
                                     QuotedPromptContext const& quoted);
void send_open_existing_session_composer_event(std::optional<base::FileDescriptor> view_descriptor,
                                               AgentSession const& session,
                                               QuotedPromptContext const& quoted,
                                               bool resuming = false);
void send_file_search_results_event(std::optional<base::FileDescriptor> view_descriptor,
                                    FileSearchResponse const& resp);
void send_file_search_preview_event(std::optional<base::FileDescriptor> view_descriptor,
                                    std::uint64_t preview_id, FilePreviewResponse const& preview);
void send_selection_search_paste_event(std::optional<base::FileDescriptor> view_descriptor,
                                       std::string_view text);
void send_selection_search_edit_result_event(std::optional<base::FileDescriptor> view_descriptor,
                                             std::optional<std::string> const& edited_text);
void send_selection_search_history_event(std::optional<base::FileDescriptor> view_descriptor,
                                         std::vector<std::string> const& entries);
void send_selection_search_history_picked_event(std::optional<base::FileDescriptor> view_descriptor,
                                                std::string_view text);
void send_host_resources_event(std::optional<base::FileDescriptor> view_descriptor,
                               HostResourcesStatus const& usage);
void send_pane_resized_event(std::optional<base::FileDescriptor> view_descriptor,
                             std::string_view tray_key, PaneId pane_id, base::TerminalSize size);
void send_ledger_snapshot_event(std::optional<base::FileDescriptor> view_descriptor,
                                LedgerManager const& ledger);
void send_open_ledger_dispatch_event(std::optional<base::FileDescriptor> view_descriptor,
                                     std::string_view item_id);
void send_open_discussion_event(std::optional<base::FileDescriptor> view_descriptor,
                                DiscussionId const& discussion_id,
                                std::optional<QuotedPromptContext> const& quoted = std::nullopt);
void send_discussion_detail_event(
    std::optional<base::FileDescriptor> view_descriptor, Discussion const& discussion,
    UnifiedQueueCoordinator const& queue, AgentSessionRuntime const& agent_runtime,
    std::optional<DiscussionLiveProgress> const& live_progress = std::nullopt);
void send_discussion_progress_event(std::optional<base::FileDescriptor> view_descriptor,
                                    Discussion const& discussion,
                                    DiscussionLiveProgress const& progress);
void send_discussion_decisions_page_event(std::optional<base::FileDescriptor> view_descriptor,
                                          Discussion const& discussion,
                                          DiscussionDecisionsPageRequest const& request);
void send_discussion_handoff_prompt_page_event(std::optional<base::FileDescriptor> view_descriptor,
                                               Discussion const& discussion,
                                               DiscussionHandoffPromptPageRequest const& request);
void send_discussion_transcript_page_event(std::optional<base::FileDescriptor> view_descriptor,
                                           DiscussionTranscriptPage const& page,
                                           std::string_view request_id = {});
void broadcast_clipboard_change(WorkspaceServices& services,
                                std::optional<base::FileDescriptor> view_descriptor,
                                ClipboardEntry const& entry,
                                ClipboardBroadcastOptions const& options);

std::string format_tray_display_name(TrayId const& tray_id, WorkspaceServices const& services);
bool sync_agent_session_tray_labels(AgentContext& agent, WorkspaceServices const& services);
bool refresh_known_worktrees_if_changed(WorkspaceServices& services);
bool refresh_live_worktree_branches_if_changed(TrayManager const& trays,
                                               WorkspaceServices& services);
void publish_parent_status(TrayManager const& trays, ParentCommandDispatcher const& dispatcher,
                           AgentContext const& agent, WorkspaceServices const& services,
                           std::optional<base::FileDescriptor> status_descriptor);
void write_active_surface_input(TrayManager& trays, AgentContext& agent,
                                WorkspaceServices& services, std::string_view bytes);
void maybe_redraw_agent_picker_preview(TrayManager const& trays, AgentContext& agent, bool force);
void redraw_active_surface(TrayManager const& trays, AgentContext const& agent,
                           WorkspaceServices const& services, bool browser_pane_view);
void redraw_overlay_if_active(TrayManager& trays, ParentCommandDispatcher const& command_dispatcher,
                              AgentContext& agent, WorkspaceServices& services,
                              std::optional<base::FileDescriptor> status_descriptor,
                              bool browser_pane_view, bool status_published);
TrayOutputDrawResult draw_tray_output(TrayManager& trays, AgentContext& agent,
                                      WorkspaceServices const& services,
                                      TrayPaneOutputSource const& source,
                                      std::optional<base::FileDescriptor> view_descriptor);
void send_pane_snapshot(TrayManager const& trays, base::FileDescriptor view_descriptor,
                        std::string_view tray_key, PaneId pane_id);
void synchronize_active_tray_size_if_changed(TrayManager& trays,
                                             ParentCommandDispatcher const& command_dispatcher,
                                             AgentContext& agent, WorkspaceServices& services,
                                             base::TerminalSize& last_size,
                                             std::optional<base::FileDescriptor> status_descriptor,
                                             bool browser_pane_view);

// Clipboard and file search handlers (workspace_parent_clipboard_search.cc).
std::string clipboard_preview_command(ClipboardContext const& clipboard);
std::filesystem::path effective_file_search_root(TrayManager const& trays,
                                                 FileSearchContext const& fs);
void trigger_file_search(TrayManager const& trays, FileSearchContext& fs);
ClipboardSource parse_clipboard_source(std::string_view source);
bool handle_clipboard_browser_action(TrayManager& trays, ParentCommandDispatcher& dispatcher,
                                     AgentContext& agent, WorkspaceServices& services,
                                     std::string_view payload, base::TerminalSize size,
                                     ParentChannels channels);
bool handle_file_search_browser_action(TrayManager& trays, ParentCommandDispatcher& dispatcher,
                                       AgentContext& agent, WorkspaceServices& services,
                                       std::string_view payload, ParentChannels channels);

// Agent lifecycle, paste queues, and agent browser actions (workspace_parent_agent.cc).
bool reconcile_closed_or_missing_panes(
    TrayManager& trays, AgentContext& agent, WorkspaceServices& services,
    std::optional<std::string_view> extra_removed_tray_key = std::nullopt);
std::optional<AgentSessionLocation> resolve_pane_location(TrayManager const& trays,
                                                          WorkspaceServices const& services,
                                                          std::string_view tray_key,
                                                          PaneId pane_id);
void reload_agent_overlay_if_open(
    AgentContext& agent, WorkspaceServices const& services,
    std::optional<AgentSessionId> const& keep_id = std::nullopt,
    std::optional<std::string> const& keep_discussion_id = std::nullopt);
[[nodiscard]] bool has_pending_verified_launch_for_pane(AgentContext const& agent,
                                                        std::string_view tray_key, PaneId pane_id);
[[nodiscard]] bool has_pending_handoff_for_discussion(AgentContext const& agent,
                                                      DiscussionId const& discussion_id);
void invalidate_pending_handoffs_for_discussion(TrayManager const& trays,
                                                ParentCommandDispatcher const& dispatcher,
                                                AgentContext& agent, WorkspaceServices& services,
                                                DiscussionId const& discussion_id,
                                                std::string const& reason, ParentChannels channels);
void invalidate_pending_handoffs_for_inactive_discussions(TrayManager const& trays,
                                                          ParentCommandDispatcher const& dispatcher,
                                                          AgentContext& agent,
                                                          WorkspaceServices& services,
                                                          ParentChannels channels);
void enqueue_pending_shell_command(AgentContext& agent, std::string tray_key, PaneId pane_id,
                                   std::string shell_input);
void enqueue_pending_editor_command(AgentContext& agent, std::string tray_key, PaneId pane_id,
                                    std::vector<std::string> command,
                                    std::optional<std::string> notice_on_success = std::nullopt);
bool poll_pending_agent_launches(TrayManager& trays, ParentCommandDispatcher& dispatcher,
                                 AgentContext& agent, WorkspaceServices& services,
                                 ParentChannels channels, bool browser_pane_view);
void cancel_pending_agent_launches(AgentContext& agent);
[[nodiscard]] bool pane_owned_by_live_agent_session(AgentContext const& agent,
                                                    TrayManager const& trays,
                                                    std::string_view tray_key, PaneId pane_id,
                                                    AgentSessionId const& expected_id);
bool drain_agent_provider_events(TrayManager const& trays, AgentContext& agent,
                                 WorkspaceServices& services,
                                 std::optional<base::FileDescriptor> view_descriptor = std::nullopt,
                                 std::vector<DiscussionId>* autopilot_candidates = nullptr);
PaneSplitAxis auto_split_axis_for_pane(TrayManager const& trays, std::string_view tray_key,
                                       PaneId pane_id);
FocusOrResumeResult focus_or_resume_session(AgentSessionId const& session_id, TrayManager& trays,
                                            AgentContext& agent, WorkspaceServices const& services,
                                            std::optional<base::FileDescriptor> view_descriptor,
                                            bool force_acknowledge_if_focused = false);
void process_pending_kills(TrayManager const& trays, AgentContext& agent);
bool process_pending_delayed_writes(
    TrayManager& trays, AgentContext& agent, DiscussionContext* discussion = nullptr,
    std::optional<base::FileDescriptor> view_descriptor = std::nullopt);
bool process_pending_pane_pastes(
    TrayManager& trays, AgentContext& agent, ClipboardContext& clipboard,
    DiscussionContext* discussion = nullptr,
    std::optional<base::FileDescriptor> view_descriptor = std::nullopt);
bool enqueue_pane_paste(TrayManager& trays, AgentContext& agent, ClipboardContext& clipboard,
                        PanePasteRequest const& request, DiscussionContext* discussion = nullptr,
                        std::optional<base::FileDescriptor> view_descriptor = std::nullopt);
void open_agent_picker_for_quote(TrayManager& trays, ParentCommandDispatcher& dispatcher,
                                 AgentContext& agent, WorkspaceServices& services,
                                 QuotedPromptContext quoted, base::TerminalSize size);
AgentLaunchResult launch_agent_in_active_tray(
    TrayManager& trays, ParentCommandDispatcher const& dispatcher, AgentContext& agent,
    WorkspaceServices const& services, AgentProvider provider,
    std::optional<std::string> initial_prompt, ParentChannels channels,
    AgentLaunchProvenance provenance = {},
    std::optional<LedgerDispatchMode> ledger_dispatch_mode = std::nullopt);
AgentLaunchResult launch_agent_in_tray(
    TrayManager& trays, ParentCommandDispatcher const& dispatcher, AgentContext& agent,
    WorkspaceServices const& services, std::string_view target_tray_key, AgentProvider provider,
    std::optional<std::string> initial_prompt, ParentChannels channels,
    AgentLaunchProvenance provenance = {},
    std::optional<std::filesystem::path> working_directory_override = std::nullopt,
    std::optional<PendingDiscussionHandoffInfo> handoff = std::nullopt,
    std::optional<LedgerDispatchMode> ledger_dispatch_mode = std::nullopt,
    std::optional<std::string> success_notice = std::nullopt, bool focus_on_complete = true);
bool open_tray_selector_for_agent(TrayManager& trays, ParentCommandDispatcher& dispatcher,
                                  AgentContext& agent, WorkspaceServices& services,
                                  AgentProvider provider, std::optional<QuotedPromptContext> quoted,
                                  base::TerminalSize size);
bool handle_agent_browser_action(TrayManager& trays, ParentCommandDispatcher& dispatcher,
                                 AgentContext& agent, WorkspaceServices& services,
                                 std::string_view payload, base::TerminalSize size,
                                 ParentChannels channels);
bool poll_pending_tray_provisions(TrayManager& trays, ParentCommandDispatcher& dispatcher,
                                  AgentContext& agent, WorkspaceServices& services,
                                  std::span<pollfd const> descriptors,
                                  std::span<base::FileDescriptor const> polled_fds,
                                  ParentChannels channels, bool browser_pane_view);

// Multi-provider discussion handlers (workspace_parent_discussion.cc).
std::optional<std::filesystem::path> resolve_tray_workspace_directory(
    TrayManager const& trays, std::optional<std::string_view> tray_key = std::nullopt);
bool open_discussion_in_ui(TrayManager& trays, ParentCommandDispatcher& dispatcher,
                           AgentContext& agent, WorkspaceServices& services, DiscussionId const& id,
                           ParentChannels channels,
                           std::optional<QuotedPromptContext> const& quoted = std::nullopt);
bool poll_completed_discussion_turns(TrayManager& trays, ParentCommandDispatcher const& dispatcher,
                                     AgentContext& agent, WorkspaceServices& services,
                                     ParentChannels channels, bool browser_pane_view);
bool maybe_run_autopilot_step(TrayManager& trays, ParentCommandDispatcher const& dispatcher,
                              AgentContext& agent, WorkspaceServices& services,
                              DiscussionId const& id, ParentChannels channels,
                              bool browser_pane_view);
bool poll_pending_discussion_creates(TrayManager& trays, ParentCommandDispatcher& dispatcher,
                                     AgentContext& agent, WorkspaceServices& services,
                                     ParentChannels channels, bool browser_pane_view);
void cancel_pending_discussion_creates(WorkspaceServices& services);
void cancel_pending_discussion_creates_for_tray(WorkspaceServices& services,
                                                std::string_view tray_key);
void finalize_discussion_handoff_launch(
    TrayManager& trays, ParentCommandDispatcher const& dispatcher, AgentContext& agent,
    WorkspaceServices& services, PendingDiscussionHandoffInfo const& handoff,
    std::string_view launched_tray_key, std::optional<PaneId> launched_pane_id,
    AgentSessionId const& session_id, ParentChannels channels, bool browser_pane_view,
    std::optional<std::string> const& extra_warning = std::nullopt,
    std::optional<CommittedLaunchIdentity> committed_launch = std::nullopt);

// Process identity and verified-launch tree termination helpers (workspace_parent.cc /
// workspace_parent_agent.cc).
[[nodiscard]] std::optional<ProcStatIdentity> read_proc_stat_identity(base::ProcessId pid) noexcept;
[[nodiscard]] bool terminate_committed_verified_launch(TrayManager const& trays,
                                                       AgentContext& agent,
                                                       std::string_view tray_key, PaneId pane_id,
                                                       CommittedLaunchIdentity const& identity,
                                                       std::chrono::milliseconds grace_period);
void retire_confirmed_verified_launch_for_pane(TrayManager const& trays, AgentContext& agent,
                                               std::string_view tray_key, PaneId pane_id);
void fail_discussion_handoff_launch(TrayManager const& trays,
                                    ParentCommandDispatcher const& dispatcher,
                                    AgentContext const& agent, WorkspaceServices& services,
                                    PendingDiscussionHandoffInfo const& handoff,
                                    std::string const& error_message, ParentChannels channels);
bool handle_discussion_browser_action(TrayManager& trays, ParentCommandDispatcher& dispatcher,
                                      AgentContext& agent, WorkspaceServices& services,
                                      std::string_view payload, base::TerminalSize size,
                                      ParentChannels channels);
TrayAgentSpawnResult start_ledger_discussion(
    TrayManager& trays, ParentCommandDispatcher& dispatcher, AgentContext& agent,
    WorkspaceServices& services, TrayAgentSpawnRequest const& request, std::string_view tray_key,
    std::filesystem::path const& workspace_path, ParentChannels channels);
IpcJsonResult handle_workspace_review_reply_ipc(TrayManager const& trays, AgentContext const& agent,
                                                WorkspaceServices& services,
                                                ReviewReplyIpcRequest const& request,
                                                ParentChannels channels, bool& review_updated);

// Ledger actions, IPC handlers, and unified tray/agent spawning (workspace_parent_ledger.cc).
std::string ledger_preview_command(WorkspaceServices const& services);
void reload_ledger_overlay_if_open(WorkspaceServices& services,
                                   std::optional<LedgerItemId> const& keep_id = std::nullopt);
std::optional<std::filesystem::path> resolve_registered_repository_root(
    WorkspaceServices const& services, std::filesystem::path const& candidate);
TrayAgentSpawnResult execute_tray_agent_spawn(TrayManager& trays,
                                              ParentCommandDispatcher& dispatcher,
                                              AgentContext& agent, WorkspaceServices& services,
                                              TrayAgentSpawnRequest const& request,
                                              base::TerminalSize size, ParentChannels channels);
bool handle_ledger_browser_action(TrayManager& trays, ParentCommandDispatcher& dispatcher,
                                  AgentContext& agent, WorkspaceServices& services,
                                  std::string_view payload, base::TerminalSize size,
                                  ParentChannels channels);
IpcJsonResult handle_ledger_list_ipc(WorkspaceServices& services,
                                     LedgerListIpcRequest const& request);
IpcJsonResult handle_ledger_add_ipc(WorkspaceServices& services, LedgerAddIpcRequest const& request,
                                    ParentChannels channels);
IpcJsonResult handle_ledger_update_ipc(WorkspaceServices& services,
                                       LedgerUpdateIpcRequest const& request,
                                       ParentChannels channels);
IpcJsonResult handle_ledger_delete_ipc(WorkspaceServices& services, std::string_view item_id,
                                       ParentChannels channels);
IpcJsonResult handle_list_workspace_ipc(TrayManager const& trays,
                                        WorkspaceServices const& services);
IpcJsonResult handle_spawn_agent_ipc(TrayManager& trays, ParentCommandDispatcher& dispatcher,
                                     AgentContext& agent, WorkspaceServices& services,
                                     SpawnAgentIpcRequest const& request, base::TerminalSize size,
                                     ParentChannels channels, bool& status_dirty);
IpcJsonResult handle_set_repository_nickname_ipc(TrayManager& trays, AgentContext& agent,
                                                 WorkspaceServices& services,
                                                 RepositoryNicknameIpcRequest const& request,
                                                 bool& status_dirty);

// Standalone CLI commands (workspace_parent_cli.cc).
int run_ledger_cli_command(std::span<char*> arguments);
int run_spawn_tray_cli_command(std::span<char*> arguments);
int run_list_trays_cli_command(std::span<char*> arguments);
int run_review_reply_cli_command(std::span<char*> arguments);
int run_moe_cli_command(std::span<char*> arguments);

// Process lifecycle signal check (workspace_parent.cc).
[[nodiscard]] bool is_parent_shutdown_requested() noexcept;

// Input routing and parent command dispatch (workspace_parent_commands.cc).
bool dispatch_parent_command(TrayManager& trays, ParentCommandDispatcher& command_dispatcher,
                             AgentContext& agent, WorkspaceServices& services,
                             ParentInputCommand const& command, base::TerminalSize size,
                             std::optional<base::FileDescriptor> status_descriptor,
                             bool browser_pane_view, bool& status_published);
bool forward_parent_input_to_active_tray(TrayManager& trays, ParentInputDecoder& input_decoder,
                                         ParentCommandDispatcher& command_dispatcher,
                                         AgentContext& agent, WorkspaceServices& services,
                                         base::TerminalSize size,
                                         std::optional<base::FileDescriptor> status_descriptor,
                                         bool browser_pane_view);
bool read_pane_view_input(TrayManager& trays, ParentCommandDispatcher& command_dispatcher,
                          AgentContext& agent, WorkspaceServices& services,
                          base::FileDescriptor view_descriptor, std::string& view_buffer,
                          base::TerminalSize size,
                          std::optional<base::FileDescriptor> status_descriptor);

}  // namespace moe::parent
