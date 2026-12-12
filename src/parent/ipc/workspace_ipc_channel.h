#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "src/base/file_descriptor.h"
#include "src/base/owned_file_descriptor.h"
#include "src/parent/pane/pane_id.h"

namespace moe::parent {

struct EditorVisualSelection {
  std::string text;
  std::string file;
  int start_line = 0;
  int end_line = 0;
  std::string filetype;
};

struct EditorOpenTabResult {
  bool ok = false;
  std::string error;
  bool timed_out = false;
};

struct EditorPaneIdentity {
  std::string tray_key;
  PaneId pane_id;

  [[nodiscard]] bool operator==(EditorPaneIdentity const&) const = default;
};

struct CliAgentRegistrationRequest {
  std::string_view provider;
  std::string_view tray_key;
  PaneId pane_id;
};

struct WorkspaceIpcCallbacks {
  std::function<bool(std::string_view text, std::string_view source,
                     std::optional<EditorPaneIdentity> const& sender)>
      on_clipboard_copy;
  std::function<std::optional<std::string>()> on_clipboard_paste;
  std::function<void(EditorPaneIdentity const& editor)> on_editor_registered;
  std::function<std::optional<std::string>(CliAgentRegistrationRequest const& request)>
      on_register_cli_agent;
};

struct WorkspaceIpcPollEntry {
  base::FileDescriptor descriptor;
  bool want_write = false;
};

inline constexpr std::size_t MAX_EDITOR_CLIPBOARD_PUSH_BYTES =
    static_cast<std::size_t>(4U) * 1024U * 1024U;

class WorkspaceIpcChannel {
 public:
  [[nodiscard]] static std::unique_ptr<WorkspaceIpcChannel> start(
      std::optional<std::filesystem::path> const& socket_directory = std::nullopt);

  WorkspaceIpcChannel(WorkspaceIpcChannel const&) = delete;
  WorkspaceIpcChannel& operator=(WorkspaceIpcChannel const&) = delete;
  ~WorkspaceIpcChannel();

  [[nodiscard]] std::filesystem::path const& socket_path() const noexcept {
    return listener_socket_path;
  }
  [[nodiscard]] std::vector<base::FileDescriptor> poll_descriptors() const;
  [[nodiscard]] std::vector<WorkspaceIpcPollEntry> poll_entries() const;

  void process_readable(WorkspaceIpcCallbacks const& callbacks);
  void flush_writable();

  [[nodiscard]] bool has_editor_in_pane(std::string_view tray_key, PaneId pane_id) const;
  [[nodiscard]] std::optional<PaneId> find_editor_pane_in_tray(std::string_view tray_key) const;
  [[nodiscard]] std::vector<PaneId> editor_panes_in_tray(std::string_view tray_key) const;

  [[nodiscard]] std::optional<EditorVisualSelection> request_visual_selection(
      std::string_view tray_key, PaneId pane_id, int timeout_ms = 200);

  [[nodiscard]] EditorOpenTabResult request_open_tab(std::string_view tray_key, PaneId pane_id,
                                                     std::string_view abs_path,
                                                     std::optional<int> line = std::nullopt,
                                                     int timeout_ms = 300);

  void broadcast_clipboard_update(
      std::string_view text,
      std::optional<EditorPaneIdentity> const& exclude_sender = std::nullopt);
  void send_clipboard_update(EditorPaneIdentity const& target, std::string_view text);

 private:
  struct ClientConnection {
    base::OwnedFileDescriptor descriptor;
    std::string read_buffer;
    std::string write_buffer;
    bool close_after_write = false;
    bool broken = false;
    bool is_editor = false;
    std::string editor_kind;
    std::string tray_key;
    std::optional<PaneId> pane_id;
    int pid = 0;
  };

  struct EditorRpcRequest {
    std::string_view request_line;
    std::uint64_t req_id = 0U;
    std::chrono::milliseconds timeout{200};
  };

  WorkspaceIpcChannel(base::OwnedFileDescriptor listener_descriptor,
                      std::filesystem::path owned_directory, std::filesystem::path socket_path);

  void accept_pending_clients();
  void prune_closed_clients();
  static void flush_client_write_buffer(ClientConnection& client);
  static bool queue_client_line(ClientConnection& client, std::string_view line,
                                std::size_t max_write_buffer_bytes);
  [[nodiscard]] ClientConnection* find_editor_connection(std::string_view tray_key, PaneId pane_id);
  [[nodiscard]] ClientConnection const* find_editor_connection(std::string_view tray_key,
                                                               PaneId pane_id) const;
  [[nodiscard]] static std::optional<std::string> send_editor_rpc(ClientConnection& client,
                                                                  EditorRpcRequest request);

  base::OwnedFileDescriptor listener_descriptor;
  std::filesystem::path owned_directory;
  std::filesystem::path listener_socket_path;
  std::vector<ClientConnection> clients;
  std::uint64_t next_request_id = 1U;
};

}  // namespace moe::parent
