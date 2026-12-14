#include "src/parent/agent/agent_provider_event_channel.h"

#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "src/parent/agent/agent_repo_permissions.h"

namespace moe::parent {
namespace {

constexpr std::size_t MAX_BUFFERED_CLIENT_BYTES =
    std::size_t{2} * std::size_t{1024} * std::size_t{1024};
constexpr std::size_t MAX_CONCURRENT_CLIENTS = 64U;
constexpr mode_t SOCKET_DIR_MODE = 0700;
constexpr mode_t SOCKET_FILE_MODE = 0600;

constexpr std::array<std::string_view, 7> CODEX_HOOK_EVENTS = {
    "SessionStart", "UserPromptSubmit", "PermissionRequest", "PostToolUse",
    "Stop",         "Interrupt",        "SessionEnd",
};

constexpr std::array<std::string_view, 11> CLAUDE_HOOK_EVENTS = {
    "SessionStart", "UserPromptSubmit",   "PermissionRequest",
    "Elicitation",  "ElicitationResult",  "PermissionDenied",
    "PostToolUse",  "PostToolUseFailure", "Stop",
    "StopFailure",  "SessionEnd",
};

constexpr std::array<std::string_view, 4> ANTIGRAVITY_FLAT_HOOK_EVENTS = {
    "SessionStart",
    "PreInvocation",
    "PostInvocation",
    "Stop",
};

[[noreturn]] void throw_errno(std::string const& operation) {
  int const error = errno;
  throw std::system_error(error, std::generic_category(), operation);
}

constexpr std::string_view SOCKET_DIR_PREFIX = "moe-agent-XXXXXX";
constexpr std::string_view SOCKET_FILENAME = "e.sock";

bool fits_unix_socket_path(std::filesystem::path const& base_directory) {
  std::filesystem::path const probe = base_directory / SOCKET_DIR_PREFIX / SOCKET_FILENAME;
  return probe.string().size() < sizeof(sockaddr_un{}.sun_path);
}

std::filesystem::path choose_socket_base_directory(
    std::optional<std::filesystem::path> const& explicit_directory) {
  if (explicit_directory.has_value() && fits_unix_socket_path(*explicit_directory)) {
    return *explicit_directory;
  }
  if (char const* const runtime_dir = std::getenv("XDG_RUNTIME_DIR");
      runtime_dir != nullptr && runtime_dir[0] != '\0') {
    std::filesystem::path const candidate(runtime_dir);
    if (fits_unix_socket_path(candidate)) {
      return candidate;
    }
  }
  std::filesystem::path temp_dir = std::filesystem::temp_directory_path();
  if (fits_unix_socket_path(temp_dir)) {
    return temp_dir;
  }
  return {"/tmp"};
}

std::string shell_quote(std::string_view const word) {
  std::string quoted("'");
  for (char const value : word) {
    if (value == '\0' || value == '\n' || value == '\r') {
      throw std::invalid_argument("agent event forwarder path contains an invalid character");
    }
    if (value == '\'') {
      quoted.append("'\\''");
    } else {
      quoted.push_back(value);
    }
  }
  quoted.push_back('\'');
  return quoted;
}

std::string json_string(std::string_view const value) {
  constexpr std::string_view HEX_DIGITS = "0123456789abcdef";
  std::string encoded("\"");
  for (unsigned char const character : value) {
    switch (character) {
      case '\"':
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
        if (character < 0x20U) {
          encoded.append("\\u00");
          encoded.push_back(HEX_DIGITS[character >> 4U]);
          encoded.push_back(HEX_DIGITS[character & 0x0fU]);
        } else {
          encoded.push_back(static_cast<char>(character));
        }
        break;
    }
  }
  encoded.push_back('\"');
  return encoded;
}

std::string hook_command(std::filesystem::path const& event_forwarder_executable) {
  return shell_quote(event_forwarder_executable.string()) + " --forward-agent-hook-event";
}

std::string guarded_hook_command(std::filesystem::path const& event_forwarder_executable) {
  return "if [ -n \"${MOE_AGENT_EVENT_SOCKET:-}\" ]; then "
         "if [ -x \"${MOE_AGENT_HOOK_FORWARDER:-}\" ]; then "
         "exec \"$MOE_AGENT_HOOK_FORWARDER\" --forward-agent-hook-event; "
         "else exec " +
         hook_command(event_forwarder_executable) + "; fi; else printf '{}\\n'; fi";
}

std::string codex_hook_config(std::string_view const event, std::string_view const command) {
  return "hooks." + std::string(event) +
         "=[{hooks=[{type=\"command\",command=" + json_string(command) + ",timeout=3}]}]";
}

std::string grouped_hooks_map_json(std::span<std::string_view const> const events,
                                   std::string_view const command) {
  std::string hooks("{");
  for (std::size_t index = 0U; index < events.size(); ++index) {
    if (index > 0U) {
      hooks.push_back(',');
    }
    hooks.append(json_string(events[index]));
    hooks.append(R"(:[{"hooks":[{"type":"command","command":)");
    hooks.append(json_string(command));
    hooks.append(",\"timeout\":3}]}]");
  }
  hooks.push_back('}');
  return hooks;
}

std::string grouped_hook_config_json(std::span<std::string_view const> const events,
                                     std::string_view const command) {
  return "{\"hooks\":" + grouped_hooks_map_json(events, command) + "}";
}

bool is_codex_project_root_markers_kv(std::string_view value) {
  constexpr std::string_view KEY = "project_root_markers";
  while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) {
    value.remove_prefix(1U);
  }
  if (!value.starts_with(KEY)) {
    return false;
  }
  value.remove_prefix(KEY.size());
  while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) {
    value.remove_prefix(1U);
  }
  return !value.empty() && value.front() == '=';
}

bool has_codex_project_root_markers_override(std::vector<std::string> const& command) {
  for (std::size_t index = 1U; index < command.size(); ++index) {
    std::string_view const arg = command[index];
    if (arg == "--") {
      break;
    }
    if ((arg == "-c" || arg == "--config") && index + 1U < command.size()) {
      if (is_codex_project_root_markers_kv(command[++index])) {
        return true;
      }
      continue;
    }
    if (arg.starts_with("--config=")) {
      if (is_codex_project_root_markers_kv(arg.substr(9U))) {
        return true;
      }
      continue;
    }
    if (arg.size() > 2U && arg.starts_with("-c")) {
      if (is_codex_project_root_markers_kv(arg.substr(2U))) {
        return true;
      }
    }
  }
  return false;
}

bool has_claude_settings_arg(std::vector<std::string> const& command) {
  for (std::size_t index = 1U; index < command.size(); ++index) {
    std::string_view const arg = command[index];
    if (arg == "--") {
      break;
    }
    if (arg == "--settings" || arg.starts_with("--settings=")) {
      return true;
    }
  }
  return false;
}

bool should_skip_antigravity_project_flag(std::vector<std::string> const& command) {
  for (std::size_t index = 1U; index < command.size(); ++index) {
    std::string_view const arg = command[index];
    if (arg == "--") {
      break;
    }
    if (arg == "--project" || arg.starts_with("--project=") || arg == "--new-project" ||
        arg == "--remote-agent" || arg == "--resume" || arg.starts_with("--resume=") ||
        arg == "-r" || arg == "--conversation" || arg.starts_with("--conversation=") ||
        arg == "--continue" || arg == "-c") {
      return true;
    }
  }
  return false;
}

struct ClaudeSettingsInputs {
  std::optional<std::string> const& forward_command;
  std::optional<std::string> const& repo_permissions_json;
};

std::optional<std::string> build_claude_settings_json(ClaudeSettingsInputs const inputs) {
  if (!inputs.forward_command.has_value() && !inputs.repo_permissions_json.has_value()) {
    return std::nullopt;
  }
  if (inputs.forward_command.has_value() && !inputs.repo_permissions_json.has_value()) {
    return grouped_hook_config_json(CLAUDE_HOOK_EVENTS, *inputs.forward_command);
  }
  if (!inputs.forward_command.has_value()) {
    return "{\"permissions\":" + *inputs.repo_permissions_json + "}";
  }
  return "{\"hooks\":" + grouped_hooks_map_json(CLAUDE_HOOK_EVENTS, *inputs.forward_command) +
         ",\"permissions\":" + *inputs.repo_permissions_json + "}";
}

std::vector<std::string> instrument_provider_command(
    std::vector<std::string> const& command, AgentProvider const provider,
    std::filesystem::path const& event_forwarder_executable,
    CodexHookInjectionMode const codex_hook_mode,
    std::optional<AgentRepositoryScope> const& repo_scope,
    std::optional<std::filesystem::path> const& antigravity_projects_dir) {
  std::optional<std::string> const forward_command =
      event_forwarder_executable.empty()
          ? std::nullopt
          : std::optional<std::string>(hook_command(event_forwarder_executable));
  std::vector<std::string> result{command.front()};
  switch (provider) {
    case AgentProvider::CODEX:
      if (forward_command.has_value() && codex_hook_mode == CodexHookInjectionMode::INLINE_CONFIG) {
        result.emplace_back("--dangerously-bypass-hook-trust");
        for (std::string_view const event : CODEX_HOOK_EVENTS) {
          result.emplace_back("-c");
          result.push_back(codex_hook_config(event, *forward_command));
        }
      }
      if (repo_scope.has_value() && repo_scope->has_bare_ancestor_marker &&
          !has_codex_project_root_markers_override(command)) {
        result.emplace_back("-c");
        result.emplace_back(R"(project_root_markers=[".bare"])");
      }
      break;
    case AgentProvider::CLAUDE_CODE:
      if (!has_claude_settings_arg(command)) {
        std::optional<std::string> const repo_permissions_json =
            repo_scope.has_value() ? load_claude_repo_permissions_json(*repo_scope) : std::nullopt;
        if (std::optional<std::string> const settings_json =
                build_claude_settings_json({.forward_command = forward_command,
                                            .repo_permissions_json = repo_permissions_json});
            settings_json.has_value()) {
          result.emplace_back("--settings");
          result.push_back(*settings_json);
        }
      }
      break;
    case AgentProvider::ANTIGRAVITY:
      // Antigravity loads hooks from hooks.json (workspace .agents/hooks.json or
      // ~/.gemini/config/hooks.json); environment variables identify this socket and pane.
      // Scope project-level permissions per repository by binding all worktrees to one project ID.
      if (repo_scope.has_value() && !should_skip_antigravity_project_flag(command)) {
        if (std::optional<std::string> const project_id = ensure_antigravity_repo_project(
                repo_scope->repository_root, antigravity_projects_dir);
            project_id.has_value()) {
          result.emplace_back("--project");
          result.push_back(*project_id);
        }
      }
      break;
  }
  result.insert(result.end(), command.begin() + 1, command.end());
  return result;
}

constexpr std::array<std::string_view, 18> NON_SESSION_SUBCOMMANDS = {
    "help",       "version", "login",   "logout",  "auth",       "mcp",
    "mcp-server", "doctor",  "update",  "upgrade", "completion", "completions",
    "config",     "plugin",  "plugins", "install", "uninstall",  "migrate-installer",
};

constexpr std::array<std::string_view, 5> CODEX_EXTRA_NON_SESSION_SUBCOMMANDS = {
    "features", "cloud", "execpolicy", "sandbox", "app-server",
};

constexpr std::array<std::string_view, 2> CLAUDE_EXTRA_NON_SESSION_SUBCOMMANDS = {
    "setup-token",
    "debug",
};

constexpr std::array<std::string_view, 8> ANTIGRAVITY_EXTRA_NON_SESSION_SUBCOMMANDS = {
    "acp", "agent", "agents", "changelog", "conversations", "mic-serve", "models", "remote-control",
};

bool is_info_flag(std::string_view const arg) {
  return arg == "--help" || arg == "-h" || arg == "--version" || arg == "-V" || arg == "-v";
}

bool is_non_session_cli_invocation(AgentProvider const provider,
                                   std::vector<std::string> const& user_args) {
  if (std::ranges::any_of(user_args, is_info_flag)) {
    return true;
  }
  if (user_args.empty()) {
    return false;
  }
  std::string_view const first = user_args.front();
  if (std::ranges::find(NON_SESSION_SUBCOMMANDS, first) != NON_SESSION_SUBCOMMANDS.end()) {
    return true;
  }
  if (provider == AgentProvider::CODEX &&
      std::ranges::find(CODEX_EXTRA_NON_SESSION_SUBCOMMANDS, first) !=
          CODEX_EXTRA_NON_SESSION_SUBCOMMANDS.end()) {
    return true;
  }
  if (provider == AgentProvider::CLAUDE_CODE &&
      std::ranges::find(CLAUDE_EXTRA_NON_SESSION_SUBCOMMANDS, first) !=
          CLAUDE_EXTRA_NON_SESSION_SUBCOMMANDS.end()) {
    return true;
  }
  if (provider == AgentProvider::ANTIGRAVITY &&
      std::ranges::find(ANTIGRAVITY_EXTRA_NON_SESSION_SUBCOMMANDS, first) !=
          ANTIGRAVITY_EXTRA_NON_SESSION_SUBCOMMANDS.end()) {
    return true;
  }
  return false;
}

bool is_resume_cli_invocation(AgentProvider const provider,
                              std::vector<std::string> const& user_args) {
  if (user_args.empty()) {
    return false;
  }
  if (provider == AgentProvider::CODEX && user_args.front() == "resume") {
    return true;
  }
  return std::ranges::any_of(user_args, [](std::string_view const arg) {
    return arg == "--resume" || arg.starts_with("--resume=") || arg == "-r" ||
           arg == "--continue" || arg == "-c";
  });
}

}  // namespace

bool should_register_cli_agent_launch(AgentProvider const provider,
                                      std::vector<std::string> const& user_args) {
  return !is_non_session_cli_invocation(provider, user_args) &&
         !is_resume_cli_invocation(provider, user_args);
}

std::vector<std::string> build_cli_agent_exec_command(CliAgentExecCommandRequest const& request) {
  if (request.configured_command.empty() || request.configured_command.front().empty()) {
    throw std::invalid_argument("configured agent command must not be empty");
  }
  if (is_non_session_cli_invocation(request.provider, request.user_args)) {
    std::vector<std::string> passthrough{request.configured_command.front()};
    passthrough.insert(passthrough.end(), request.user_args.begin(), request.user_args.end());
    return passthrough;
  }

  std::vector<std::string> base_command = request.configured_command;
  base_command.insert(base_command.end(), request.user_args.begin(), request.user_args.end());

  std::optional<AgentRepositoryScope> const repo_scope =
      request.workspace_path.has_value() ? resolve_agent_repository_scope(*request.workspace_path)
                                         : std::nullopt;
  return instrument_provider_command(base_command, request.provider,
                                     request.event_forwarder_executable, request.codex_hook_mode,
                                     repo_scope, request.antigravity_projects_dir);
}

CodexHookInjectionMode configured_codex_hook_injection_mode() {
  char const* const raw = std::getenv("MOE_CODEX_USE_EXTERNAL_HOOKS");
  if (raw == nullptr || raw[0] == '\0') {
    return CodexHookInjectionMode::INLINE_CONFIG;
  }
  std::string_view const value(raw);
  if (value == "1" || value == "true" || value == "TRUE" || value == "yes" || value == "YES" ||
      value == "on" || value == "ON") {
    return CodexHookInjectionMode::EXTERNAL_HOOKS;
  }
  return CodexHookInjectionMode::INLINE_CONFIG;
}

std::unique_ptr<AgentProviderEventChannel> AgentProviderEventChannel::start(
    std::filesystem::path event_forwarder_executable,
    std::optional<std::filesystem::path> const& socket_directory,
    CodexHookInjectionMode const codex_hook_mode) {
  if (event_forwarder_executable.empty()) {
    throw std::invalid_argument("agent event forwarder executable must not be empty");
  }

  std::filesystem::path const base_directory = choose_socket_base_directory(socket_directory);
  std::filesystem::create_directories(base_directory);
  std::string dir_template = (base_directory / SOCKET_DIR_PREFIX).string();
  if (::mkdtemp(dir_template.data()) == nullptr) {
    throw_errno("create agent event socket directory");
  }
  std::filesystem::path const owned_dir(dir_template);
  if (::chmod(owned_dir.c_str(), SOCKET_DIR_MODE) != 0) {
    int const saved_errno = errno;
    std::error_code remove_error;
    std::filesystem::remove_all(owned_dir, remove_error);
    throw std::system_error(saved_errno, std::generic_category(),
                            "chmod agent event socket directory");
  }

  std::filesystem::path const sock_path = owned_dir / SOCKET_FILENAME;
  sockaddr_un address{};
  if (sock_path.string().size() >= sizeof(address.sun_path)) {
    std::error_code remove_error;
    std::filesystem::remove_all(owned_dir, remove_error);
    throw std::runtime_error("agent event socket path too long: " + sock_path.string());
  }

  int const fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
  if (fd < 0) {
    int const saved_errno = errno;
    std::error_code remove_error;
    std::filesystem::remove_all(owned_dir, remove_error);
    throw std::system_error(saved_errno, std::generic_category(), "create agent event unix socket");
  }
  base::OwnedFileDescriptor listener{base::FileDescriptor(fd)};

  address.sun_family = AF_UNIX;
  std::strncpy(address.sun_path, sock_path.c_str(), sizeof(address.sun_path) - 1U);
  if (::bind(listener.get().value(), reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
    int const saved_errno = errno;
    std::error_code remove_error;
    std::filesystem::remove_all(owned_dir, remove_error);
    throw std::system_error(saved_errno, std::generic_category(), "bind agent event unix socket");
  }
  if (::chmod(sock_path.c_str(), SOCKET_FILE_MODE) != 0) {
    int const saved_errno = errno;
    std::error_code remove_error;
    std::filesystem::remove_all(owned_dir, remove_error);
    throw std::system_error(saved_errno, std::generic_category(), "chmod agent event unix socket");
  }
  if (::listen(listener.get().value(), 32) != 0) {
    int const saved_errno = errno;
    std::error_code remove_error;
    std::filesystem::remove_all(owned_dir, remove_error);
    throw std::system_error(saved_errno, std::generic_category(),
                            "listen on agent event unix socket");
  }

  return std::unique_ptr<AgentProviderEventChannel>(
      new AgentProviderEventChannel(std::move(listener), owned_dir, sock_path,
                                    std::move(event_forwarder_executable), codex_hook_mode));
}

AgentProviderEventChannel::AgentProviderEventChannel(
    base::OwnedFileDescriptor listener_descriptor_value,
    std::filesystem::path owned_directory_value, std::filesystem::path socket_path_value,
    std::filesystem::path event_forwarder_executable_value,
    CodexHookInjectionMode const codex_hook_mode_value)
    : listener_descriptor(std::move(listener_descriptor_value)),
      owned_directory(std::move(owned_directory_value)),
      listener_socket_path(std::move(socket_path_value)),
      event_forwarder_executable(std::move(event_forwarder_executable_value)),
      codex_hook_mode(codex_hook_mode_value) {}

AgentProviderEventChannel::~AgentProviderEventChannel() {
  clients.clear();
  listener_descriptor = base::OwnedFileDescriptor{};
  std::error_code remove_error;
  std::filesystem::remove_all(owned_directory, remove_error);
}

std::vector<base::FileDescriptor> AgentProviderEventChannel::poll_descriptors() const {
  std::vector<base::FileDescriptor> descriptors;
  descriptors.reserve(1U + clients.size());
  if (clients.size() < MAX_CONCURRENT_CLIENTS) {
    descriptors.push_back(listener_descriptor.get());
  }
  for (ClientConnection const& client : clients) {
    descriptors.push_back(client.descriptor.get());
  }
  return descriptors;
}

void AgentProviderEventChannel::accept_pending_clients() {
  while (clients.size() < MAX_CONCURRENT_CLIENTS) {
    int const client_fd = ::accept4(listener_descriptor.get().value(), nullptr, nullptr,
                                    SOCK_NONBLOCK | SOCK_CLOEXEC);
    if (client_fd < 0) {
      if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
        break;
      }
      break;
    }
    clients.push_back(ClientConnection{
        .descriptor = base::OwnedFileDescriptor(base::FileDescriptor(client_fd)),
        .buffer = {},
    });
  }
}

std::vector<std::string> AgentProviderEventChannel::read_messages() {
  accept_pending_clients();

  std::vector<std::string> messages;
  std::array<char, 4096> chunk{};
  std::vector<ClientConnection> remaining;
  remaining.reserve(clients.size());

  for (ClientConnection& client : clients) {
    bool keep = true;
    while (true) {
      ssize_t const count = ::read(client.descriptor.get().value(), chunk.data(), chunk.size());
      if (count > 0) {
        client.buffer.append(chunk.data(), static_cast<std::size_t>(count));
        if (client.buffer.size() > MAX_BUFFERED_CLIENT_BYTES) {
          keep = false;
          client.buffer.clear();
          break;
        }
        continue;
      }
      if (count == 0) {
        keep = false;
        break;
      }
      if (errno == EAGAIN || errno == EWOULDBLOCK) {
        break;
      }
      if (errno == EINTR) {
        continue;
      }
      keep = false;
      break;
    }

    std::size_t newline = client.buffer.find('\n');
    while (newline != std::string::npos) {
      if (newline > 0U) {
        messages.push_back(client.buffer.substr(0U, newline));
      }
      client.buffer.erase(0U, newline + 1U);
      newline = client.buffer.find('\n');
    }
    if (!keep && !client.buffer.empty()) {
      messages.push_back(std::move(client.buffer));
      client.buffer.clear();
    }
    if (keep) {
      remaining.push_back(std::move(client));
    }
  }

  clients = std::move(remaining);
  return messages;
}

std::vector<std::string> AgentProviderEventChannel::instrument_command(
    AgentCommandInstrumentation const& request) const {
  if (request.command.empty()) {
    throw std::invalid_argument("agent provider command must not be empty");
  }
  std::vector<std::string> instrumented{
      "env",
      "MOE_AGENT_EVENT_SOCKET=" + listener_socket_path.string(),
      "MOE_AGENT_HOOK_FORWARDER=" + event_forwarder_executable.string(),
      "MOE_AGENT_LAUNCH_ID=" + request.launch_id.value(),
      "MOE_AGENT_PROVIDER=" + std::string(agent_provider_wire_name(request.provider)),
      "MOE_TRAY_KEY=" + request.tray_key,
      "MOE_PANE_ID=" + std::to_string(request.pane_id.value()),
      "MOE_SPAWN_DEPTH=" + std::to_string(request.spawn_depth),
  };
  if (request.ledger_item_id.has_value() && !request.ledger_item_id->empty()) {
    instrumented.push_back("MOE_LEDGER_ITEM_ID=" + *request.ledger_item_id);
  }
  std::optional<AgentRepositoryScope> const repo_scope =
      request.workspace_path.has_value() ? resolve_agent_repository_scope(*request.workspace_path)
                                         : std::nullopt;
  if (repo_scope.has_value()) {
    instrumented.push_back("MOE_REPOSITORY_ROOT=" + repo_scope->repository_root.string());
  }
  if (request.provider == AgentProvider::ANTIGRAVITY) {
    instrumented.emplace_back("AGY_CLI_OSC7501=on");
  }
  std::vector<std::string> const provider_command =
      instrument_provider_command(request.command, request.provider, event_forwarder_executable,
                                  codex_hook_mode, repo_scope, request.antigravity_projects_dir);
  instrumented.insert(instrumented.end(), provider_command.begin(), provider_command.end());
  return instrumented;
}

std::string AgentProviderEventChannel::codex_hooks_json() const {
  return grouped_hook_config_json(CODEX_HOOK_EVENTS,
                                  guarded_hook_command(event_forwarder_executable));
}

std::string AgentProviderEventChannel::antigravity_hooks_json() const {
  std::string const command = guarded_hook_command(event_forwarder_executable);
  std::string json(R"({"moe-agent-queue":{)");
  for (std::size_t index = 0U; index < ANTIGRAVITY_FLAT_HOOK_EVENTS.size(); ++index) {
    if (index > 0U) {
      json.push_back(',');
    }
    json.append(json_string(ANTIGRAVITY_FLAT_HOOK_EVENTS[index]));
    json.append(R"(:[{"type":"command","command":)");
    json.append(json_string(command));
    json.append(",\"timeout\":3}]");
  }
  json.append(R"(,"PostToolUse":[{"matcher":"*","hooks":[{"type":"command","command":)");
  json.append(json_string(command));
  json.append(",\"timeout\":3}]}]}}");
  return json;
}

}  // namespace moe::parent
