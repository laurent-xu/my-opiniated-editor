#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "src/base/file_descriptor.h"
#include "src/base/owned_file_descriptor.h"
#include "src/parent/agent/agent_session.h"

namespace moe::parent {

enum class CodexHookInjectionMode : std::uint8_t {
  INLINE_CONFIG,
  EXTERNAL_HOOKS,
};

[[nodiscard]] CodexHookInjectionMode configured_codex_hook_injection_mode();

struct AgentCommandInstrumentation {
  std::vector<std::string> command;
  AgentSessionId launch_id;
  AgentProvider provider;
  std::string tray_key;
  PaneId pane_id;
  std::uint32_t spawn_depth = 0U;
  std::optional<std::string> ledger_item_id = std::nullopt;
  std::optional<std::filesystem::path> workspace_path = std::nullopt;
  std::optional<std::filesystem::path> antigravity_projects_dir = std::nullopt;
};

struct CliAgentExecCommandRequest {
  AgentProvider provider;
  std::vector<std::string> configured_command;
  std::vector<std::string> user_args;
  std::filesystem::path event_forwarder_executable;
  CodexHookInjectionMode codex_hook_mode = CodexHookInjectionMode::INLINE_CONFIG;
  std::optional<std::filesystem::path> workspace_path = std::nullopt;
  std::optional<std::filesystem::path> antigravity_projects_dir = std::nullopt;
};

[[nodiscard]] std::vector<std::string> build_cli_agent_exec_command(
    CliAgentExecCommandRequest const& request);
[[nodiscard]] bool should_register_cli_agent_launch(AgentProvider provider,
                                                    std::vector<std::string> const& user_args);

class AgentProviderEventChannel {
 public:
  [[nodiscard]] static std::unique_ptr<AgentProviderEventChannel> start(
      std::filesystem::path event_forwarder_executable,
      std::optional<std::filesystem::path> const& socket_directory = std::nullopt,
      CodexHookInjectionMode codex_hook_mode = configured_codex_hook_injection_mode());

  AgentProviderEventChannel(AgentProviderEventChannel const&) = delete;
  AgentProviderEventChannel& operator=(AgentProviderEventChannel const&) = delete;
  ~AgentProviderEventChannel();

  [[nodiscard]] std::filesystem::path const& socket_path() const noexcept {
    return listener_socket_path;
  }
  [[nodiscard]] std::filesystem::path const& forwarder_executable() const noexcept {
    return event_forwarder_executable;
  }
  [[nodiscard]] CodexHookInjectionMode codex_hook_injection_mode() const noexcept {
    return codex_hook_mode;
  }
  [[nodiscard]] std::vector<base::FileDescriptor> poll_descriptors() const;
  [[nodiscard]] std::vector<std::string> read_messages();

  [[nodiscard]] std::vector<std::string> instrument_command(
      AgentCommandInstrumentation const& request) const;

  [[nodiscard]] std::string codex_hooks_json() const;
  [[nodiscard]] std::string antigravity_hooks_json() const;

 private:
  struct ClientConnection {
    base::OwnedFileDescriptor descriptor;
    std::string buffer;
  };

  AgentProviderEventChannel(base::OwnedFileDescriptor listener_descriptor_value,
                            std::filesystem::path owned_directory_value,
                            std::filesystem::path socket_path_value,
                            std::filesystem::path event_forwarder_executable_value,
                            CodexHookInjectionMode codex_hook_mode_value);

  void accept_pending_clients();

  base::OwnedFileDescriptor listener_descriptor;
  std::filesystem::path owned_directory;
  std::filesystem::path listener_socket_path;
  std::filesystem::path event_forwarder_executable;
  CodexHookInjectionMode codex_hook_mode = CodexHookInjectionMode::INLINE_CONFIG;
  std::vector<ClientConnection> clients;
};

}  // namespace moe::parent
