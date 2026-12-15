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
  WorkspaceIpcCallbacks callbacks;
  callbacks.on_clipboard_copy = [&](std::string_view const text, std::string_view const,
                                    std::optional<EditorPaneIdentity> const& sender) {
    stored_clip = std::string(text);
    last_copy_sender = sender;
    return true;
  };
  callbacks.on_clipboard_paste = [&]() { return std::optional<std::string>(stored_clip); };
  callbacks.on_editor_registered = [&](EditorPaneIdentity const& editor) {
    last_registered = editor;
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

TEST(WorkspaceIpcChannelTest, QueuesLargeOutboundClipboardPushWithoutCorruptingSubsequentRpc) {
  std::filesystem::path const tmp =
      test_support::required_environment_path("TEST_TMPDIR") / "ipc_queue_test";
  std::filesystem::remove_all(tmp);
  std::unique_ptr<WorkspaceIpcChannel> channel = WorkspaceIpcChannel::start(tmp);

  WorkspaceIpcCallbacks callbacks{};
  std::optional<PaneId> const maybe_pane = PaneId::from_value(11U);
  if (!maybe_pane.has_value()) {
    FAIL() << "invalid pane id";
    return;
  }
  PaneId const pane = *maybe_pane;
  int const editor_fd = connect_unix(channel->socket_path());
  std::string const reg_msg =
      R"({"op":"register_editor","editor":"nvim","trayKey":"anonymous:1","paneId":11,"pid":99})"
      "\n";
  ASSERT_EQ(::write(editor_fd, reg_msg.data(), reg_msg.size()),
            static_cast<ssize_t>(reg_msg.size()));
  for (int i = 0; i < 10 && !channel->has_editor_in_pane("anonymous:1", pane); ++i) {
    channel->process_readable(callbacks);
    ::usleep(10000);
  }
  ASSERT_TRUE(channel->has_editor_in_pane("anonymous:1", pane));

  // Push a 1 MiB payload (exceeds typical Unix socket buffer) while the editor is not reading yet.
  std::string const large_text(static_cast<std::size_t>(1024U) * 1024U, 'A');
  channel->broadcast_clipboard_update(large_text);

  std::string received_clip_text;
  std::thread reader([editor_fd, &received_clip_text]() {
    std::string buf;
    std::array<char, 8192> chunk{};
    auto read_next_line = [&]() -> std::string {
      while (true) {
        if (std::size_t const nl = buf.find('\n'); nl != std::string::npos) {
          std::string line = buf.substr(0U, nl);
          buf.erase(0U, nl + 1U);
          return line;
        }
        ssize_t const n = ::read(editor_fd, chunk.data(), chunk.size());
        if (n <= 0) {
          return {};
        }
        buf.append(chunk.data(), static_cast<std::size_t>(n));
      }
    };

    google::protobuf::json::ParseOptions opts;
    opts.ignore_unknown_fields = true;
    std::string const first_line = read_next_line();
    ipc_wire::IpcEnvelope first;
    ASSERT_TRUE(google::protobuf::json::JsonStringToMessage(first_line, &first, opts).ok());
    EXPECT_EQ(first.op(), "clipboard_updated");
    received_clip_text = first.text();

    std::string const second_line = read_next_line();
    ipc_wire::IpcEnvelope second;
    ASSERT_TRUE(google::protobuf::json::JsonStringToMessage(second_line, &second, opts).ok());
    EXPECT_EQ(second.op(), "open_tab");
    std::string const reply =
        R"({"op":"reply","reqId":)" + std::to_string(second.req_id()) + R"(,"ok":true})" + "\n";
    ASSERT_EQ(::write(editor_fd, reply.data(), reply.size()), static_cast<ssize_t>(reply.size()));
  });

  // Immediately issue an open_tab RPC while the 1 MiB clipboard_updated is still draining.
  EditorOpenTabResult const tab_res =
      channel->request_open_tab("anonymous:1", pane, "/repo/file.cc", 7, 3000);
  reader.join();

  EXPECT_TRUE(tab_res.ok) << tab_res.error;
  EXPECT_EQ(received_clip_text, large_text);
  ::close(editor_fd);
}

TEST(WorkspaceIpcChannelTest, RegistersCliAgentLaunchAndRepliesWithLaunchId) {
  std::filesystem::path const tmp =
      test_support::required_environment_path("TEST_TMPDIR") / "ipc_cli_agent_test";
  std::filesystem::remove_all(tmp);
  std::unique_ptr<WorkspaceIpcChannel> channel = WorkspaceIpcChannel::start(tmp);

  std::string registered_provider;
  std::string registered_tray;
  std::optional<PaneId> registered_pane;
  WorkspaceIpcCallbacks callbacks;
  callbacks.on_register_cli_agent =
      [&](CliAgentRegistrationRequest const& request) -> std::optional<std::string> {
    registered_provider = std::string(request.provider);
    registered_tray = std::string(request.tray_key);
    registered_pane = request.pane_id;
    return std::string("agent-42");
  };

  int const client = connect_unix(channel->socket_path());
  std::string const req =
      R"({"op":"register_cli_agent","reqId":1,"source":"antigravity","trayKey":"anonymous:2","paneId":5})"
      "\n";
  ASSERT_EQ(::write(client, req.data(), req.size()), static_cast<ssize_t>(req.size()));
  for (int i = 0; i < 10 && registered_provider.empty(); ++i) {
    channel->process_readable(callbacks);
    ::usleep(10000);
  }
  EXPECT_EQ(registered_provider, "antigravity");
  EXPECT_EQ(registered_tray, "anonymous:2");
  if (!registered_pane.has_value()) {
    FAIL() << "expected registered pane id";
    ::close(client);
    return;
  }
  EXPECT_EQ(registered_pane->value(), 5U);

  std::array<char, 512> buf{};
  ssize_t const n = ::read(client, buf.data(), buf.size());
  ASSERT_GT(n, 0);
  std::string reply_line(buf.data(), static_cast<std::size_t>(n));
  if (auto const nl = reply_line.find('\n'); nl != std::string::npos) {
    reply_line.resize(nl);
  }
  ipc_wire::IpcEnvelope reply;
  google::protobuf::json::ParseOptions opts;
  opts.ignore_unknown_fields = true;
  ASSERT_TRUE(google::protobuf::json::JsonStringToMessage(reply_line, &reply, opts).ok());
  EXPECT_TRUE(reply.ok());
  EXPECT_EQ(reply.text(), "agent-42");
  ::close(client);
}

TEST(WorkspaceIpcChannelTest, HandlesLedgerAndSpawnAgentRpcs) {
  std::filesystem::path const tmp =
      test_support::required_environment_path("TEST_TMPDIR") / "ipc_ledger_spawn_test";
  std::filesystem::remove_all(tmp);
  std::unique_ptr<WorkspaceIpcChannel> channel = WorkspaceIpcChannel::start(tmp);

  std::string added_title;
  SpawnAgentIpcRequest captured_spawn;
  bool spawned = false;
  WorkspaceIpcCallbacks callbacks;
  callbacks.on_ledger_add = [&](LedgerAddIpcRequest const& req) {
    added_title = req.title;
    return IpcJsonResult{.ok = true, .json = R"({"id":"ldg-1"})", .error = {}};
  };
  callbacks.on_spawn_agent = [&](SpawnAgentIpcRequest const& req) {
    captured_spawn = req;
    spawned = true;
    return IpcJsonResult{.ok = true, .json = R"({"status":"provisioning"})", .error = {}};
  };

  auto send_and_read = [&](std::string const& line, bool const& done_flag) {
    int const fd = connect_unix(channel->socket_path());
    EXPECT_EQ(::write(fd, line.data(), line.size()), static_cast<ssize_t>(line.size()));
    for (int i = 0; i < 20 && !done_flag; ++i) {
      channel->process_readable(callbacks);
      ::usleep(10000);
    }
    std::array<char, 1024> buf{};
    ssize_t const n = ::read(fd, buf.data(), buf.size());
    ::close(fd);
    EXPECT_GT(n, 0);
    std::string reply_line(buf.data(), static_cast<std::size_t>(std::max<ssize_t>(0, n)));
    if (auto const nl = reply_line.find('\n'); nl != std::string::npos) {
      reply_line.resize(nl);
    }
    ipc_wire::IpcEnvelope reply;
    google::protobuf::json::ParseOptions opts;
    opts.ignore_unknown_fields = true;
    EXPECT_TRUE(google::protobuf::json::JsonStringToMessage(reply_line, &reply, opts).ok());
    return reply;
  };

  bool add_done = false;
  std::vector<LedgerPriorityScoreIpcEntry> added_scores;
  callbacks.on_ledger_add = [&](LedgerAddIpcRequest const& req) {
    added_title = req.title;
    added_scores = req.priority_scores;
    add_done = true;
    return IpcJsonResult{.ok = true, .json = R"({"id":"ldg-1"})", .error = {}};
  };
  ipc_wire::IpcEnvelope const add_reply = send_and_read(
      R"({"op":"ledger_add","reqId":1,"title":"Idea A","details":"Body","source":"agy","priorityScores":[{"scorer":"human","score":0},{"scorer":"gpt-5.4","score":88}]})"
      "\n",
      add_done);
  EXPECT_TRUE(add_reply.ok());
  EXPECT_EQ(added_title, "Idea A");
  ASSERT_EQ(added_scores.size(), 2U);
  EXPECT_EQ(added_scores[0], (LedgerPriorityScoreIpcEntry{.scorer = "human", .score = 0}));
  EXPECT_EQ(added_scores[1], (LedgerPriorityScoreIpcEntry{.scorer = "gpt-5.4", .score = 88}));
  EXPECT_EQ(add_reply.text(), R"({"id":"ldg-1"})");

  bool update_done = false;
  LedgerUpdateIpcRequest captured_update;
  callbacks.on_ledger_update = [&](LedgerUpdateIpcRequest const& req) {
    captured_update = req;
    update_done = true;
    return IpcJsonResult{.ok = true, .json = R"({"id":"ldg-1"})", .error = {}};
  };
  ipc_wire::IpcEnvelope const update_reply = send_and_read(
      R"({"op":"ledger_update","reqId":3,"itemId":"ldg-1","priorityScores":[{"scorer":"claude-opus-4-6","score":92}],"clearScorers":["human"]})"
      "\n",
      update_done);
  EXPECT_TRUE(update_reply.ok());
  EXPECT_EQ(captured_update.item_id, "ldg-1");
  ASSERT_EQ(captured_update.set_priority_scores.size(), 1U);
  EXPECT_EQ(captured_update.set_priority_scores[0],
            (LedgerPriorityScoreIpcEntry{.scorer = "claude-opus-4-6", .score = 92}));
  EXPECT_EQ(captured_update.clear_priority_scores, (std::vector<std::string>{"human"}));

  ipc_wire::IpcEnvelope const spawn_reply = send_and_read(
      R"({"op":"spawn_agent","reqId":2,"repositoryRoot":"/repo","branch":"feat/x","provider":"codex","prompt":"Do X","itemId":"ldg-1","source":"antigravity","trayKey":"worktree:/repo/master","paneId":3,"spawnDepth":0})"
      "\n",
      spawned);
  EXPECT_TRUE(spawn_reply.ok());
  EXPECT_EQ(captured_spawn.repository_root, "/repo");
  EXPECT_EQ(captured_spawn.branch, "feat/x");
  EXPECT_EQ(captured_spawn.provider, "codex");
  EXPECT_EQ(captured_spawn.prompt, "Do X");
  EXPECT_EQ(captured_spawn.ledger_item_id, "ldg-1");
  EXPECT_EQ(captured_spawn.caller_provider, "antigravity");
  EXPECT_EQ(captured_spawn.caller_tray_key, "worktree:/repo/master");
  if (!captured_spawn.caller_pane_id.has_value()) {
    FAIL() << "expected caller_pane_id";
    return;
  }
  EXPECT_EQ(captured_spawn.caller_pane_id->value(), 3U);
  EXPECT_EQ(captured_spawn.caller_spawn_depth, 0U);

  RepositoryNicknameIpcRequest captured_nick;
  bool nick_done = false;
  callbacks.on_set_repository_nickname = [&](RepositoryNicknameIpcRequest const& req) {
    captured_nick = req;
    nick_done = true;
    return IpcJsonResult{
        .ok = true, .json = R"({"rootPath":"/repo","nickname":"moe"})", .error = {}};
  };
  ipc_wire::IpcEnvelope const nick_reply = send_and_read(
      R"({"op":"set_repository_nickname","reqId":3,"repositoryRoot":"/repo","nickname":"moe"})"
      "\n",
      nick_done);
  EXPECT_TRUE(nick_reply.ok());
  EXPECT_EQ(captured_nick.repository_root, "/repo");
  EXPECT_EQ(captured_nick.nickname, "moe");
  EXPECT_EQ(nick_reply.text(), R"({"rootPath":"/repo","nickname":"moe"})");

  ReviewReplyIpcRequest captured_review;
  bool review_done = false;
  callbacks.on_review_reply = [&](ReviewReplyIpcRequest const& req) {
    captured_review = req;
    review_done = true;
    return IpcJsonResult{.ok = true, .json = "accepted", .error = {}};
  };
  ipc_wire::IpcEnvelope const review_reply = send_and_read(
      R"({"op":"review_reply","reqId":4,"trayKey":"worktree:/repo/master","paneId":5,)"
      R"("reviewReply":{"sessionId":"agent-9","checkpointId":"chk-1","passNumber":2,)"
      R"("kind":"KIND_REBUTTAL","summary":"Invariant already checked",)"
      R"("findingStances":[{"findingId":"f1","resolutionRevision":1,"stance":"STANCE_DISSENT",)"
      R"("rationale":"Guarded by caller"}],"refs":["a.cc:12"],"testsRun":["pytest"]}})"
      "\n",
      review_done);
  EXPECT_TRUE(review_reply.ok());
  EXPECT_EQ(review_reply.text(), "accepted");
  EXPECT_EQ(captured_review.session_id, "agent-9");
  EXPECT_EQ(captured_review.checkpoint_id, "chk-1");
  EXPECT_EQ(captured_review.pass_number, 2U);
  EXPECT_EQ(captured_review.kind, "rebuttal");
  EXPECT_EQ(captured_review.summary, "Invariant already checked");
  ASSERT_EQ(captured_review.finding_stances.size(), 1U);
  EXPECT_EQ(captured_review.finding_stances[0].finding_id, "f1");
  EXPECT_EQ(captured_review.finding_stances[0].stance, "dissent");
  EXPECT_EQ(captured_review.caller_tray_key, "worktree:/repo/master");
  if (!captured_review.caller_pane_id.has_value()) {
    FAIL() << "expected caller_pane_id to be populated";
    return;
  }
  EXPECT_EQ(captured_review.caller_pane_id->value(), 5U);

  // Duplicate (finding_id, resolution_revision) must be rejected before invoking callback.
  bool dup_callback_called = false;
  callbacks.on_review_reply = [&](ReviewReplyIpcRequest const&) {
    dup_callback_called = true;
    return IpcJsonResult{.ok = true, .json = "accepted", .error = {}};
  };
  ipc_wire::IpcEnvelope const dup_reply = send_and_read(
      R"({"op":"review_reply","reqId":5,"reviewReply":{"sessionId":"agent-9",)"
      R"("checkpointId":"chk-1","passNumber":2,"kind":"KIND_FIXED","summary":"Done",)"
      R"("findingStances":[{"findingId":"f1","resolutionRevision":1,"stance":"STANCE_SUPPORT"},)"
      R"({"findingId":"f1","resolutionRevision":1,"stance":"STANCE_DISSENT"}]}})"
      "\n",
      dup_callback_called);
  EXPECT_FALSE(dup_reply.ok());
  EXPECT_FALSE(dup_callback_called);
  EXPECT_NE(dup_reply.error().find("duplicate"), std::string::npos);
}

}  // namespace
}  // namespace moe::parent
