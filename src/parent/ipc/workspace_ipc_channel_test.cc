#include "src/parent/ipc/workspace_ipc_channel.h"

#include <gtest/gtest.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <array>
#include <cstring>
#include <string>
#include <thread>

#include "google/protobuf/json/json.h"
#include "src/parent/ipc/workspace_ipc_wire.pb.h"
#include "src/parent/test/support/test_paths.h"

namespace moe::parent {
namespace {

int connect_unix(std::filesystem::path const& path) {
  int const fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  EXPECT_GE(fd, 0);
  sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  std::strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1U);
  EXPECT_EQ(::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)), 0);
  return fd;
}

TEST(WorkspaceIpcChannelTest, HandlesClipboardCopyPasteAndEditorRpc) {
  std::filesystem::path const tmp =
      test_support::required_environment_path("TEST_TMPDIR") / "ipc_test";
  std::filesystem::remove_all(tmp);
  std::unique_ptr<WorkspaceIpcChannel> channel = WorkspaceIpcChannel::start(tmp);

  std::string stored_clip;
  std::optional<EditorPaneIdentity> last_copy_sender;
  std::optional<EditorPaneIdentity> last_registered;
  WorkspaceIpcCallbacks callbacks{
      .on_clipboard_copy =
          [&](std::string_view const text, std::string_view const,
              std::optional<EditorPaneIdentity> const& sender) {
            stored_clip = std::string(text);
            last_copy_sender = sender;
            return true;
          },
      .on_clipboard_paste = [&]() { return std::optional<std::string>(stored_clip); },
      .on_editor_registered = [&](EditorPaneIdentity const& editor) { last_registered = editor; },
  };

  // 1. Clipboard copy & paste RPC.
  {
    int const client = connect_unix(channel->socket_path());
    std::string const copy_msg = R"({"op":"clipboard_copy","reqId":1,"text":"hello nvim"})"
                                 "\n";
    ASSERT_EQ(::write(client, copy_msg.data(), copy_msg.size()),
              static_cast<ssize_t>(copy_msg.size()));
    for (int i = 0; i < 10 && stored_clip.empty(); ++i) {
      channel->process_readable(callbacks);
      ::usleep(10000);
    }
    EXPECT_EQ(stored_clip, "hello nvim");
    ::close(client);
  }

  // 2. Editor registration + visual selection + open_tab RPC + sibling tray lookup.
  std::optional<PaneId> const maybe_pane = PaneId::from_value(7U);
  if (!maybe_pane.has_value()) {
    FAIL() << "invalid pane id";
    return;
  }
  PaneId const pane = *maybe_pane;
  int const editor_fd = connect_unix(channel->socket_path());
  std::string const reg_msg =
      R"({"op":"register_editor","editor":"nvim","trayKey":"anonymous:1","paneId":7,"pid":42})"
      "\n";
  ASSERT_EQ(::write(editor_fd, reg_msg.data(), reg_msg.size()),
            static_cast<ssize_t>(reg_msg.size()));
  for (int i = 0; i < 10 && !channel->has_editor_in_pane("anonymous:1", pane); ++i) {
    channel->process_readable(callbacks);
    ::usleep(10000);
  }
  ASSERT_TRUE(channel->has_editor_in_pane("anonymous:1", pane));
  EXPECT_EQ(channel->find_editor_pane_in_tray("anonymous:1"), pane);
  EXPECT_EQ(channel->editor_panes_in_tray("anonymous:1"), std::vector<PaneId>{pane});
  EXPECT_FALSE(channel->find_editor_pane_in_tray("anonymous:2").has_value());
  EXPECT_TRUE(channel->editor_panes_in_tray("anonymous:2").empty());

  std::thread fake_editor([editor_fd]() {
    auto read_and_reply = [&](std::string const& reply_json) {
      std::array<char, 1024> buf{};
      ssize_t const n = ::read(editor_fd, buf.data(), buf.size());
      ASSERT_GT(n, 0);
      std::string line(buf.data(), static_cast<std::size_t>(n));
      if (auto const nl = line.find('\n'); nl != std::string::npos) {
        line.resize(nl);
      }
      ipc_wire::IpcEnvelope req;
      google::protobuf::json::ParseOptions opts;
      opts.ignore_unknown_fields = true;
      ASSERT_TRUE(google::protobuf::json::JsonStringToMessage(line, &req, opts).ok());
      std::string out = reply_json;
      // Inject matching reqId.
      std::size_t const pos = out.find("REQ_ID");
      if (pos != std::string::npos) {
        out.replace(pos, 6U, std::to_string(req.req_id()));
      }
      out.push_back('\n');
      ASSERT_EQ(::write(editor_fd, out.data(), out.size()), static_cast<ssize_t>(out.size()));
    };

    read_and_reply(
        R"({"op":"reply","reqId":REQ_ID,"active":true,"text":"int x = 1;","file":"/repo/a.cc","startLine":10,"endLine":12,"filetype":"cpp"})");
    read_and_reply(R"({"op":"reply","reqId":REQ_ID,"ok":true})");
  });

  std::optional<EditorVisualSelection> const sel =
      channel->request_visual_selection("anonymous:1", pane, 1000);
  if (!sel.has_value()) {
    fake_editor.join();
    ::close(editor_fd);
    FAIL() << "expected visual selection";
    return;
  }
  EXPECT_EQ(sel->text, "int x = 1;");
  EXPECT_EQ(sel->file, "/repo/a.cc");
  EXPECT_EQ(sel->start_line, 10);
  EXPECT_EQ(sel->end_line, 12);
  EXPECT_EQ(sel->filetype, "cpp");

  EditorOpenTabResult const open_res =
      channel->request_open_tab("anonymous:1", pane, "/repo/b.cc", 42, 1000);
  EXPECT_TRUE(open_res.ok);

  fake_editor.join();

  // 3. Persistent editor can push clipboard_copy without closing its connection, and
  // broadcast_clipboard_update delivers updates to other editors while skipping sender.
  if (!last_registered.has_value()) {
    ::close(editor_fd);
    FAIL() << "expected editor registration callback";
    return;
  }
  EXPECT_EQ(last_registered->tray_key, "anonymous:1");
  EXPECT_EQ(last_registered->pane_id, pane);

  std::optional<PaneId> const maybe_pane2 = PaneId::from_value(8U);
  if (!maybe_pane2.has_value()) {
    ::close(editor_fd);
    FAIL() << "invalid second pane id";
    return;
  }
  PaneId const pane2 = *maybe_pane2;
  int const editor2_fd = connect_unix(channel->socket_path());
  std::string const reg2_msg =
      R"({"op":"register_editor","editor":"nvim","trayKey":"anonymous:1","paneId":8,"pid":43})"
      "\n";
  ASSERT_EQ(::write(editor2_fd, reg2_msg.data(), reg2_msg.size()),
            static_cast<ssize_t>(reg2_msg.size()));
  for (int i = 0; i < 10 && !channel->has_editor_in_pane("anonymous:1", pane2); ++i) {
    channel->process_readable(callbacks);
    ::usleep(10000);
  }
  ASSERT_TRUE(channel->has_editor_in_pane("anonymous:1", pane2));

  std::string const yank_msg = R"({"op":"clipboard_copy","source":"editor","text":"yanked text"})"
                               "\n";
  ASSERT_EQ(::write(editor_fd, yank_msg.data(), yank_msg.size()),
            static_cast<ssize_t>(yank_msg.size()));
  for (int i = 0; i < 10 && stored_clip != "yanked text"; ++i) {
    channel->process_readable(callbacks);
    ::usleep(10000);
  }
  EXPECT_EQ(stored_clip, "yanked text");
  if (!last_copy_sender.has_value()) {
    ::close(editor2_fd);
    ::close(editor_fd);
    FAIL() << "expected copy sender identity";
    return;
  }
  EXPECT_EQ(last_copy_sender->pane_id, pane);
  // Connection must remain alive after persistent clipboard_copy.
  EXPECT_TRUE(channel->has_editor_in_pane("anonymous:1", pane));

  channel->broadcast_clipboard_update("yanked text", last_copy_sender);
  std::array<char, 512> push_buf{};
  ssize_t const pushed_bytes = ::read(editor2_fd, push_buf.data(), push_buf.size());
  ASSERT_GT(pushed_bytes, 0);
  std::string const pushed_line(push_buf.data(), static_cast<std::size_t>(pushed_bytes));
  EXPECT_NE(pushed_line.find("clipboard_updated"), std::string::npos);
  EXPECT_NE(pushed_line.find("yanked text"), std::string::npos);

  ::close(editor2_fd);
  ::close(editor_fd);
}

}  // namespace
}  // namespace moe::parent
