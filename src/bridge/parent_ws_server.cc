#include "src/bridge/parent_ws_server.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

#include "src/base/owned_file_descriptor.h"
#include "src/base/terminal_size.h"
#include "src/bridge/browser/browser_assets.h"
#include "src/bridge/http_protocol.h"
#include "src/bridge/parent_pty_session.h"
#include "src/bridge/protocol/browser_application_message.h"
#include "src/bridge/protocol/browser_application_message_parser.h"
#include "src/bridge/server/pty_websocket_hub.h"
#include "src/bridge/server/user_activity_tracker.h"
#include "src/bridge/socket_io.h"
#include "src/bridge/websocket_protocol.h"
#include "src/parent/input/command/parent_input_command.h"
#include "src/parent/view/pane_view_protocol.h"
#include "src/process/command_runner.h"

namespace moe::bridge {
namespace {

using base::FileDescriptor;
using base::NetworkPort;
using base::OwnedFileDescriptor;

constexpr int DEFAULT_ROWS = 24;
constexpr int DEFAULT_COLS = 80;
constexpr std::chrono::milliseconds POLL_TIMEOUT{250};
constexpr char const* PARENT_STATE_DIRECTORY_ENVIRONMENT = "MOE_STATE_DIRECTORY";
constexpr char const* MOBILE_FONT_REGULAR_ENVIRONMENT = "MOE_MOBILE_FONT_REGULAR_PATH";
constexpr char const* MOBILE_FONT_BOLD_ENVIRONMENT = "MOE_MOBILE_FONT_BOLD_PATH";
constexpr std::uintmax_t MAX_MOBILE_FONT_BYTES = static_cast<std::uintmax_t>(16U) * 1024U * 1024U;

std::optional<std::string> read_font_file_bytes(std::filesystem::path const& path) {
  std::error_code error;
  if (!std::filesystem::is_regular_file(path, error)) {
    return std::nullopt;
  }
  std::uintmax_t const size = std::filesystem::file_size(path, error);
  if (error || size == 0U || size > MAX_MOBILE_FONT_BYTES) {
    return std::nullopt;
  }
  std::ifstream stream(path, std::ios::binary);
  if (!stream.is_open()) {
    return std::nullopt;
  }
  std::string bytes(static_cast<std::size_t>(size), '\0');
  if (!stream.read(bytes.data(), static_cast<std::streamsize>(bytes.size()))) {
    return std::nullopt;
  }
  return bytes;
}

std::optional<std::filesystem::path> resolve_host_nerd_font_path(bool const bold) {
  char const* const env_name =
      bold ? MOBILE_FONT_BOLD_ENVIRONMENT : MOBILE_FONT_REGULAR_ENVIRONMENT;
  if (char const* const configured = std::getenv(env_name);
      configured != nullptr && configured[0] != '\0') {
    return std::filesystem::path(configured);
  }
  std::string const pattern = bold ? "JetBrainsMono Nerd Font Mono:style=Bold"
                                   : "JetBrainsMono Nerd Font Mono:style=Regular";
  for (std::string const& executable :
       {std::string("fc-match"), std::string("/run/current-system/sw/bin/fc-match")}) {
    try {
      process::CommandResult const result = process::run_command(
          {executable, "-f", "%{file}", pattern}, process::StandardOutputMode::CAPTURE);
      if (!result.exit_status.succeeded()) {
        continue;
      }
      std::string output = result.standard_output;
      while (!output.empty() && (output.back() == '\n' || output.back() == '\r')) {
        output.pop_back();
      }
      if (output.empty()) {
        continue;
      }
      std::filesystem::path candidate(output);
      std::string const filename = candidate.filename().string();
      if (filename.find("Nerd") == std::string::npos &&
          filename.find("JetBrainsMono") == std::string::npos) {
        return std::nullopt;
      }
      return candidate;
    } catch (std::exception const&) {
      continue;
    }
  }
  return std::nullopt;
}

std::optional<std::string> const& cached_mobile_nerd_font(bool const bold) {
  static std::optional<std::string> const REGULAR_FONT = []() -> std::optional<std::string> {
    std::optional<std::filesystem::path> const path = resolve_host_nerd_font_path(false);
    return path.has_value() ? read_font_file_bytes(*path) : std::nullopt;
  }();
  static std::optional<std::string> const BOLD_FONT = []() -> std::optional<std::string> {
    std::optional<std::filesystem::path> const path = resolve_host_nerd_font_path(true);
    return path.has_value() ? read_font_file_bytes(*path) : std::nullopt;
  }();
  return bold ? BOLD_FONT : REGULAR_FONT;
}

std::sig_atomic_t volatile keep_running = 1;

bool should_keep_running() { return keep_running != 0; }

bool is_loopback_interface(std::string_view const interface) {
  return interface == "127.0.0.1" || interface.starts_with("127.");
}

void send_parent_input_command(ParentPtySession const& session,
                               parent::ParentInputCommand const& command) {
  session.write_view(parent::encode_pane_view_frame(parent::PaneViewCommand{.command = command}));
}

void handle_websocket_payload(ParentPtySession const& session,
                              server::UserActivityTracker& user_activity,
                              std::string_view const payload) {
  std::optional<protocol::BrowserApplicationMessage> const message =
      protocol::parse_browser_application_message(payload);
  if (!message.has_value()) {
    return;
  }

  if (std::holds_alternative<protocol::BrowserUserActivity>(*message)) {
    user_activity.record();
    return;
  }
  if (auto const* const input = std::get_if<protocol::BrowserTerminalInput>(&*message)) {
    session.write(input->bytes);
    return;
  }
  if (auto const* const resize = std::get_if<protocol::BrowserTerminalResize>(&*message)) {
    session.resize(resize->size);
    return;
  }
  if (auto const* const pane_input = std::get_if<parent::PaneViewInput>(&*message)) {
    session.write_view(parent::encode_pane_view_frame(*pane_input));
    return;
  }
  if (auto const* const pane_resize = std::get_if<parent::PaneViewResize>(&*message)) {
    session.write_view(parent::encode_pane_view_frame(*pane_resize));
    return;
  }
  if (auto const* const agent_action = std::get_if<parent::PaneViewAgentAction>(&*message)) {
    session.write_view(parent::encode_pane_view_frame(*agent_action));
    return;
  }
  if (auto const* const pane_focus = std::get_if<parent::PaneViewFocus>(&*message)) {
    session.write_view(parent::encode_pane_view_frame(*pane_focus));
    return;
  }
  if (auto const* const clipboard_action =
          std::get_if<parent::PaneViewClipboardAction>(&*message)) {
    session.write_view(parent::encode_pane_view_frame(*clipboard_action));
    return;
  }
  if (auto const* const file_search_action =
          std::get_if<parent::PaneViewFileSearchAction>(&*message)) {
    session.write_view(parent::encode_pane_view_frame(*file_search_action));
    return;
  }
  if (auto const* const ledger_action = std::get_if<parent::PaneViewLedgerAction>(&*message)) {
    session.write_view(parent::encode_pane_view_frame(*ledger_action));
    return;
  }
  if (auto const* const discussion_action =
          std::get_if<parent::PaneViewDiscussionAction>(&*message)) {
    session.write_view(parent::encode_pane_view_frame(*discussion_action));
    return;
  }
  send_parent_input_command(session, std::get<parent::ParentInputCommand>(*message));
}

void send_health(OwnedFileDescriptor const& client, ParentPtySession const& session) {
  std::string const body =
      R"({"ok":true,"parentPid":)" + std::to_string(session.child_pid().value()) + "}\n";
  send_http_response(client.get(), "200 OK", "application/json", body);
}

void handle_client(OwnedFileDescriptor client, ParentPtySession const& session,
                   server::PtyWebsocketHub& hub, server::UserActivityTracker const& user_activity) {
  HttpRequest const request = read_http_request(client.get(), should_keep_running);

  if (request.path == "/") {
    send_http_response(client.get(), "200 OK", "text/html; charset=utf-8", browser_html());
    return;
  }
  if (request.path == "/client.js") {
    send_http_response(client.get(), "200 OK", "application/javascript; charset=utf-8",
                       browser_client_js());
    return;
  }
  if (request.path == "/style.css") {
    send_http_response(client.get(), "200 OK", "text/css; charset=utf-8", browser_css());
    return;
  }
  if (request.path == "/m" || request.path == "/m/") {
    send_http_response(client.get(), "200 OK", "text/html; charset=utf-8", mobile_html(),
                       "Cache-Control: no-store\r\n");
    return;
  }
  if (request.path == "/m/app.css") {
    send_http_response(client.get(), "200 OK", "text/css; charset=utf-8", mobile_css(),
                       "Cache-Control: no-store\r\n");
    return;
  }
  if (request.path == "/m/app.js") {
    send_http_response(client.get(), "200 OK", "application/javascript; charset=utf-8", mobile_js(),
                       "Cache-Control: no-store\r\n");
    return;
  }
  if (request.path == "/m/manifest.webmanifest") {
    send_http_response(client.get(), "200 OK", "application/manifest+json; charset=utf-8",
                       mobile_manifest());
    return;
  }
  if (request.path == "/sw.js") {
    send_http_response(client.get(), "200 OK", "application/javascript; charset=utf-8",
                       mobile_service_worker_js(),
                       "Service-Worker-Allowed: /\r\nCache-Control: no-cache\r\n");
    return;
  }
  if (request.path == "/m/icon-192.png" || request.path == "/m/apple-touch-icon.png") {
    send_http_response(client.get(), "200 OK", "image/png", mobile_icon_png(192),
                       "Cache-Control: public, max-age=86400\r\n");
    return;
  }
  if (request.path == "/m/icon-512.png") {
    send_http_response(client.get(), "200 OK", "image/png", mobile_icon_png(512),
                       "Cache-Control: public, max-age=86400\r\n");
    return;
  }
  if (request.path == "/m/font-regular.ttf" || request.path == "/m/font-bold.ttf") {
    bool const bold = request.path == "/m/font-bold.ttf";
    std::optional<std::string> const& font = cached_mobile_nerd_font(bold);
    if (!font.has_value()) {
      send_http_response(client.get(), "404 Not Found", "text/plain", "font not found\n");
      return;
    }
    send_http_response(client.get(), "200 OK", "font/ttf", *font,
                       "Cache-Control: public, max-age=31536000, immutable\r\n");
    return;
  }
  if (request.path == "/api/status") {
    std::string body =
        server::append_user_activity_to_status_json(hub.latest_status(), user_activity.age());
    body.push_back('\n');
    send_http_response(client.get(), "200 OK", "application/json; charset=utf-8", body,
                       "Cache-Control: no-store\r\n");
    return;
  }
  if (request.path == "/health") {
    send_health(client, session);
    return;
  }
  if (request.path != "/ws") {
    send_http_response(client.get(), "404 Not Found", "text/plain", "not found\n");
    return;
  }

  if (send_websocket_handshake(client, request)) {
    hub.serve_client(std::move(client));
  }
}

OwnedFileDescriptor listen_on(std::string const& interface, NetworkPort const port) {
  OwnedFileDescriptor listener(FileDescriptor(::socket(AF_INET, SOCK_STREAM, 0)));
  if (!listener.valid()) {
    throw errno_error("socket failed");
  }

  int const enabled = 1;
  if (setsockopt(listener.get().value(), SOL_SOCKET, SO_REUSEADDR, &enabled, sizeof(enabled)) !=
      0) {
    throw errno_error("setsockopt SO_REUSEADDR failed");
  }

  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_port = htons(port.value());
  if (inet_pton(AF_INET, interface.c_str(), &address.sin_addr) != 1) {
    throw std::runtime_error("invalid IPv4 interface: " + interface);
  }

  if (bind(listener.get().value(), reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
    throw errno_error("bind failed");
  }
  if (listen(listener.get().value(), 8) != 0) {
    throw errno_error("listen failed");
  }
  return listener;
}

NetworkPort bound_port(OwnedFileDescriptor const& listener) {
  sockaddr_in address{};
  socklen_t length = sizeof(address);
  if (getsockname(listener.get().value(), reinterpret_cast<sockaddr*>(&address), &length) != 0) {
    throw errno_error("getsockname failed");
  }
  std::optional<NetworkPort> const port = NetworkPort::from_int(ntohs(address.sin_port));
  if (!port.has_value()) {
    throw std::runtime_error("listener has invalid bound port");
  }
  return *port;
}

OwnedFileDescriptor accept_client(OwnedFileDescriptor const& listener) {
  while (true) {
    int const client = accept(listener.get().value(), nullptr, nullptr);
    if (client >= 0) {
      return OwnedFileDescriptor(FileDescriptor(client));
    }
    if (errno != EINTR) {
      throw errno_error("accept failed");
    }
  }
}

class ActiveClientThreads {
 public:
  ActiveClientThreads() = default;
  ActiveClientThreads(ActiveClientThreads const&) = delete;
  ActiveClientThreads& operator=(ActiveClientThreads const&) = delete;

  ~ActiveClientThreads() { shutdown_and_join(); }

  void spawn(OwnedFileDescriptor client, ParentPtySession const& session,
             server::PtyWebsocketHub& hub, server::UserActivityTracker const& user_activity) {
    reap_finished();
    auto worker = std::make_unique<Worker>();
    worker->raw_fd = client.get().value();
    Worker* const worker_ptr = worker.get();
    worker->thread = std::thread(
        [worker_ptr, client = std::move(client), &session, &hub, &user_activity]() mutable {
          try {
            handle_client(std::move(client), session, hub, user_activity);
          } catch (std::exception const& error) {
            if (should_keep_running()) {
              std::cerr << "client error: " << error.what() << '\n';
            }
          }
          {
            std::scoped_lock const lock(worker_ptr->fd_mutex);
            worker_ptr->raw_fd = -1;
          }
          worker_ptr->done = true;
        });
    workers.push_back(std::move(worker));
  }

  void reap_finished() {
    for (auto iterator = workers.begin(); iterator != workers.end();) {
      if ((*iterator)->done) {
        if ((*iterator)->thread.joinable()) {
          (*iterator)->thread.join();
        }
        iterator = workers.erase(iterator);
      } else {
        ++iterator;
      }
    }
  }

 private:
  struct Worker {
    std::atomic<bool> done{false};
    std::mutex fd_mutex;
    int raw_fd{-1};
    std::thread thread;
  };

  void shutdown_and_join() {
    for (std::unique_ptr<Worker> const& worker : workers) {
      std::scoped_lock const lock(worker->fd_mutex);
      if (worker->raw_fd >= 0) {
        static_cast<void>(::shutdown(worker->raw_fd, SHUT_RDWR));
      }
    }
    for (std::unique_ptr<Worker> const& worker : workers) {
      if (worker->thread.joinable()) {
        worker->thread.join();
      }
    }
    workers.clear();
  }

  std::vector<std::unique_ptr<Worker>> workers;
};

}  // namespace

void request_server_stop() { keep_running = 0; }

void print_usage(std::ostream& output) {
  output << "usage: parent_ws_bridge --parent <path> [--cwd <path>] "
            "--state-directory <path> [--interface <addr>] [--port <port>]\n";
}

ServerConfig parse_args(int const argc, char** argv) {
  ServerConfig config;
  for (int index = 1; index < argc; ++index) {
    std::string_view const arg(argv[index]);
    auto require_value = [&](std::string_view const name) -> std::string {
      if (index + 1 >= argc) {
        throw std::runtime_error("missing value for " + std::string(name));
      }
      ++index;
      return argv[index];
    };

    if (arg == "--parent") {
      config.parent_binary = require_value(arg);
    } else if (arg == "--cwd") {
      config.working_directory = require_value(arg);
    } else if (arg == "--state-directory") {
      config.state_directory = require_value(arg);
    } else if (arg == "--interface") {
      config.interface = require_value(arg);
    } else if (arg == "--port") {
      std::string const value = require_value(arg);
      int parsed_port = 0;
      std::from_chars_result const result =
          std::from_chars(value.data(), value.data() + value.size(), parsed_port);
      std::optional<NetworkPort> const port = NetworkPort::from_int(parsed_port);
      if (result.ec != std::errc{} || result.ptr != value.data() + value.size() ||
          !port.has_value()) {
        throw std::runtime_error("invalid port: " + value);
      }
      config.port = *port;
    } else if (arg == "--help" || arg == "-h") {
      print_usage(std::cout);
      std::exit(0);
    } else {
      throw std::runtime_error("unknown argument: " + std::string(arg));
    }
  }
  return config;
}

void run_server(ServerConfig const& config) {
  if (config.parent_binary.empty()) {
    throw std::runtime_error("--parent is required");
  }
  if (config.state_directory.empty()) {
    throw std::runtime_error("--state-directory is required");
  }
  if (!config.state_directory.is_absolute()) {
    throw std::runtime_error("--state-directory must be absolute");
  }
  if (!is_loopback_interface(config.interface)) {
    throw std::runtime_error("--interface must be a loopback IPv4 address");
  }
  if (::setenv(PARENT_STATE_DIRECTORY_ENVIRONMENT, config.state_directory.c_str(), 1) != 0) {
    throw errno_error("set parent state directory failed");
  }

  std::vector<std::string> const command{config.parent_binary.string()};
  std::unique_ptr<ParentPtySession> session =
      ParentPtySession::start(command, config.working_directory,
                              base::TerminalSize{.rows = DEFAULT_ROWS, .cols = DEFAULT_COLS});

  OwnedFileDescriptor const listener = listen_on(config.interface, config.port);
  std::cout << "parent-ws-bridge listening interface=" << config.interface << " port="
            << bound_port(listener).value() << " parent_pid=" << session->child_pid().value()
            << '\n';
  std::cout.flush();

  server::UserActivityTracker user_activity;
  server::PtyWebsocketHub hub(
      *session, POLL_TIMEOUT, should_keep_running,
      [parent_session = session.get(), &user_activity](std::string_view const payload) {
        handle_websocket_payload(*parent_session, user_activity, payload);
      });
  ActiveClientThreads client_threads;
  while (should_keep_running()) {
    client_threads.reap_finished();
    pollfd descriptor{.fd = listener.get().value(), .events = POLLIN, .revents = 0};
    int const result = poll(&descriptor, 1, static_cast<int>(POLL_TIMEOUT.count()));
    if (result < 0) {
      if (errno == EINTR) {
        continue;
      }
      throw errno_error("poll listener failed");
    }
    if (result == 0) {
      continue;
    }

    OwnedFileDescriptor client = accept_client(listener);
    client_threads.spawn(std::move(client), *session, hub, user_activity);
  }
}

}  // namespace moe::bridge
