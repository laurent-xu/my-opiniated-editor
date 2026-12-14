#include "src/bridge/server/pty_websocket_hub.h"

#include <poll.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <cstring>
#include <iostream>
#include <optional>
#include <utility>
#include <variant>

#include "src/base/owned_file_descriptor.h"
#include "src/bridge/parent_pty_session.h"
#include "src/bridge/protocol/application_message_codec.h"
#include "src/bridge/protocol/bridge_to_browser_message.h"
#include "src/bridge/server/websocket_client_connection.h"
#include "src/bridge/socket_io.h"
#include "src/bridge/websocket_protocol.h"
#include "src/parent/view/pane_view_protocol.h"

namespace moe::bridge::server {

PtyWebsocketHub::PtyWebsocketHub(ParentPtySession const& parent_session,
                                 std::chrono::milliseconds const poll_timeout,
                                 ContinuePredicate continue_predicate,
                                 ClientPayloadHandler client_payload_handler)
    : session(parent_session),
      poll_timeout(poll_timeout),
      continue_predicate(std::move(continue_predicate)),
      client_payload_handler(std::move(client_payload_handler)),
      pty_reader([this] { read_pty_loop(); }) {}

PtyWebsocketHub::~PtyWebsocketHub() {
  stopping = true;
  if (pty_reader.joinable()) {
    pty_reader.join();
  }
}

bool PtyWebsocketHub::reader_finished() const noexcept { return pty_reader_finished.load(); }

std::string PtyWebsocketHub::latest_status() const {
  std::scoped_lock const lock(state_mutex);
  return latest_parent_status;
}

void PtyWebsocketHub::serve_client(base::OwnedFileDescriptor client_descriptor) {
  auto client = std::make_shared<WebsocketClientConnection>(std::move(client_descriptor));
  add_client(client);

  while (continue_predicate()) {
    pollfd descriptor{.fd = client->file_descriptor().value(), .events = POLLIN, .revents = 0};
    int const result = poll(&descriptor, 1, static_cast<int>(poll_timeout.count()));
    if (result < 0) {
      if (errno == EINTR) {
        continue;
      }
      throw errno_error("poll websocket client failed");
    }
    if (result == 0) {
      continue;
    }
    if ((descriptor.revents & (POLLIN | POLLHUP | POLLERR)) == 0) {
      continue;
    }

    std::optional<WebsocketFrame> frame = read_websocket_frame(client->file_descriptor());
    if (!frame.has_value() || frame->opcode == WebsocketFrame::Opcode::CLOSE) {
      break;
    }
    if (frame->opcode == WebsocketFrame::Opcode::PING) {
      if (!client->send_pong(frame->payload)) {
        break;
      }
      continue;
    }
    if (frame->opcode == WebsocketFrame::Opcode::BINARY ||
        frame->opcode == WebsocketFrame::Opcode::TEXT) {
      std::scoped_lock const lock(parent_input_mutex);
      client_payload_handler(frame->payload);
    }
  }

  remove_client(client);
}

void PtyWebsocketHub::add_client(std::shared_ptr<WebsocketClientConnection> const& client) {
  std::string initial_status;
  {
    std::scoped_lock const lock(state_mutex);
    clients.push_back(client);
    if (!latest_parent_status.empty()) {
      initial_status = protocol::encode_bridge_to_browser_message(
          {.type = protocol::BridgeToBrowserMessage::Type::PARENT_STATUS,
           .payload = latest_parent_status});
    }
  }
  if (!initial_status.empty() && !client->send_binary(initial_status)) {
    remove_client(client);
    return;
  }
  request_parent_sync();
}

void PtyWebsocketHub::request_parent_sync() {
  std::scoped_lock const lock(parent_input_mutex);
  try {
    session.write_view(parent::encode_pane_view_frame(parent::PaneViewSyncRequest{}));
  } catch (std::exception const&) {
    return;
  }
}

void PtyWebsocketHub::notify_no_clients_visible() {
  std::scoped_lock const input_lock(parent_input_mutex);
  {
    std::scoped_lock const state_lock(state_mutex);
    if (!clients.empty()) {
      return;
    }
  }
  try {
    session.write_view(parent::encode_pane_view_frame(parent::PaneViewAgentAction{
        .payload = R"({"action":"visibility","visible":false,"trayKey":"","panes":[]})",
    }));
  } catch (std::exception const&) {
    return;
  }
}

void PtyWebsocketHub::remove_client(std::shared_ptr<WebsocketClientConnection> const& client) {
  bool became_empty = false;
  {
    std::scoped_lock const lock(state_mutex);
    std::size_t const before = clients.size();
    std::erase(clients, client);
    became_empty = before > 0U && clients.empty();
  }
  if (became_empty) {
    notify_no_clients_visible();
  }
}

void PtyWebsocketHub::broadcast_terminal_output(std::string const& terminal_output) {
  std::string const payload = protocol::encode_bridge_to_browser_message(
      {.type = protocol::BridgeToBrowserMessage::Type::TERMINAL_OUTPUT,
       .payload = terminal_output});
  send_to_clients(payload);
}

void PtyWebsocketHub::broadcast_parent_status(std::string status) {
  std::string payload;
  {
    std::scoped_lock const lock(state_mutex);
    latest_parent_status = std::move(status);
    payload = protocol::encode_bridge_to_browser_message(
        {.type = protocol::BridgeToBrowserMessage::Type::PARENT_STATUS,
         .payload = latest_parent_status});
  }
  send_to_clients(payload);
}

void PtyWebsocketHub::broadcast_pane_output(std::string const& pane_output) {
  std::string const payload = protocol::encode_bridge_to_browser_message(
      {.type = protocol::BridgeToBrowserMessage::Type::PANE_OUTPUT, .payload = pane_output});
  send_to_clients(payload);
}

void PtyWebsocketHub::broadcast_clipboard_sync(std::string const& clipboard_sync) {
  std::string const payload = protocol::encode_bridge_to_browser_message(
      {.type = protocol::BridgeToBrowserMessage::Type::CLIPBOARD_SYNC, .payload = clipboard_sync});
  send_to_clients(payload);
}

void PtyWebsocketHub::broadcast_ui_event(std::string const& ui_event) {
  std::string const payload = protocol::encode_bridge_to_browser_message(
      {.type = protocol::BridgeToBrowserMessage::Type::UI_EVENT, .payload = ui_event});
  send_to_clients(payload);
}

void PtyWebsocketHub::send_to_clients(std::string_view const payload) {
  std::vector<std::shared_ptr<WebsocketClientConnection>> snapshot;
  {
    std::scoped_lock const lock(state_mutex);
    snapshot = clients;
  }
  std::vector<std::shared_ptr<WebsocketClientConnection>> failed;
  for (std::shared_ptr<WebsocketClientConnection> const& client : snapshot) {
    if (!client->send_binary(payload)) {
      failed.push_back(client);
    }
  }
  bool became_empty = false;
  if (!failed.empty()) {
    std::scoped_lock const lock(state_mutex);
    std::size_t const before = clients.size();
    for (std::shared_ptr<WebsocketClientConnection> const& dead : failed) {
      std::erase(clients, dead);
    }
    became_empty = before > 0U && clients.empty();
  }
  if (became_empty) {
    notify_no_clients_visible();
  }
}

bool PtyWebsocketHub::read_terminal_output() {
  std::array<char, 4096> buffer{};
  ssize_t const read_count =
      ::read(session.file_descriptor().value(), buffer.data(), buffer.size());
  if (read_count > 0) {
    broadcast_terminal_output(std::string(buffer.data(), static_cast<std::size_t>(read_count)));
    return true;
  }
  return read_count < 0 && errno == EINTR;
}

bool PtyWebsocketHub::read_parent_status() {
  std::array<char, 4096> buffer{};
  ssize_t const read_count =
      ::read(session.status_file_descriptor().value(), buffer.data(), buffer.size());
  if (read_count <= 0) {
    return read_count < 0 && errno == EINTR;
  }

  std::string_view remaining(buffer.data(), static_cast<std::size_t>(read_count));
  while (!remaining.empty()) {
    if (discarding_oversized_status) {
      std::size_t const newline = remaining.find('\n');
      if (newline == std::string_view::npos) {
        return true;
      }
      remaining.remove_prefix(newline + 1U);
      discarding_oversized_status = false;
      continue;
    }
    std::size_t const newline = remaining.find('\n');
    if (newline != std::string_view::npos) {
      if (parent_status_buffer.size() + newline > MAX_PARENT_STATUS_BUFFER) {
        std::cerr << "parent status message exceeded buffer limit\n";
        parent_status_buffer.clear();
      } else {
        parent_status_buffer.append(remaining.substr(0U, newline));
        if (!parent_status_buffer.empty()) {
          broadcast_parent_status(std::move(parent_status_buffer));
          parent_status_buffer.clear();
        }
      }
      remaining.remove_prefix(newline + 1U);
      continue;
    }
    if (parent_status_buffer.size() + remaining.size() > MAX_PARENT_STATUS_BUFFER) {
      std::cerr << "parent status message exceeded buffer limit\n";
      parent_status_buffer.clear();
      discarding_oversized_status = true;
      return true;
    }
    parent_status_buffer.append(remaining);
    remaining = {};
  }
  return true;
}

bool PtyWebsocketHub::read_pane_view() {
  std::array<char, 4096> buffer{};
  ssize_t const read_count =
      ::read(session.view_file_descriptor().value(), buffer.data(), buffer.size());
  if (read_count <= 0) {
    return read_count < 0 && errno == EINTR;
  }
  pane_view_buffer.append(buffer.data(), static_cast<std::size_t>(read_count));
  try {
    while (true) {
      std::optional<parent::PaneViewMessage> const message =
          parent::decode_pane_view_frame(pane_view_buffer);
      if (!message.has_value()) {
        return true;
      }
      if (auto const* const output = std::get_if<parent::PaneViewOutput>(&*message);
          output != nullptr) {
        broadcast_pane_output(parent::encode_pane_output_payload(*output));
      } else if (auto const* const clipboard_sync =
                     std::get_if<parent::PaneViewClipboardSync>(&*message);
                 clipboard_sync != nullptr) {
        broadcast_clipboard_sync(clipboard_sync->payload);
      } else if (auto const* const ui_event = std::get_if<parent::PaneViewUiEvent>(&*message);
                 ui_event != nullptr) {
        broadcast_ui_event(ui_event->payload);
      }
    }
  } catch (std::exception const& error) {
    std::cerr << "pane view decode error: " << error.what() << '\n';
    pane_view_buffer.clear();
    return true;
  }
}

void PtyWebsocketHub::read_pty_loop() {
  bool terminal_open = true;
  bool status_open = true;
  bool view_open = true;
  while (continue_predicate() && !stopping && (terminal_open || status_open || view_open)) {
    std::array<pollfd, 3> descriptors{
        pollfd{.fd = terminal_open ? session.file_descriptor().value() : -1,
               .events = POLLIN,
               .revents = 0},
        pollfd{.fd = status_open ? session.status_file_descriptor().value() : -1,
               .events = POLLIN,
               .revents = 0},
        pollfd{.fd = view_open ? session.view_file_descriptor().value() : -1,
               .events = POLLIN,
               .revents = 0},
    };
    int const result = poll(descriptors.data(), static_cast<nfds_t>(descriptors.size()),
                            static_cast<int>(poll_timeout.count()));
    if (result < 0) {
      if (errno == EINTR) {
        continue;
      }
      std::cerr << "pty reader error: " << std::strerror(errno) << '\n';
      break;
    }
    if (result == 0) {
      continue;
    }
    if ((descriptors[0].revents & POLLIN) != 0) {
      terminal_open = read_terminal_output();
    } else if ((descriptors[0].revents & (POLLHUP | POLLERR | POLLNVAL)) != 0) {
      terminal_open = false;
    }
    if ((descriptors[1].revents & POLLIN) != 0) {
      status_open = read_parent_status();
    } else if ((descriptors[1].revents & (POLLHUP | POLLERR | POLLNVAL)) != 0) {
      status_open = false;
    }
    if ((descriptors[2].revents & POLLIN) != 0) {
      view_open = read_pane_view();
    } else if ((descriptors[2].revents & (POLLHUP | POLLERR | POLLNVAL)) != 0) {
      view_open = false;
    }
  }
  pty_reader_finished = true;
}

}  // namespace moe::bridge::server
