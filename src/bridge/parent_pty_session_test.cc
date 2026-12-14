#include "src/bridge/parent_pty_session.h"

#include <fcntl.h>
#include <poll.h>
#include <pwd.h>
#include <unistd.h>

#include <array>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "gtest/gtest.h"
#include "src/parent/view/pane_view_protocol.h"

namespace {

using namespace std::chrono_literals;

std::filesystem::path required_env_path(char const* name) {
  char const* value = std::getenv(name);
  if (value == nullptr) {
    throw std::runtime_error(std::string("missing environment variable: ") + name);
  }
  return {value};
}

std::filesystem::path runfile_path(std::filesystem::path const& path) {
  return required_env_path("TEST_SRCDIR") / required_env_path("TEST_WORKSPACE") / path;
}

std::unique_ptr<moe::bridge::ParentPtySession> start_parent(moe::base::TerminalSize const size = {
                                                                .rows = 24, .cols = 80}) {
  std::filesystem::path const test_directory = required_env_path("TEST_TMPDIR");
  std::string const state_directory = (test_directory / "state").string();
  if (::setenv("MOE_STATE_DIRECTORY", state_directory.c_str(), 1) != 0) {
    throw std::runtime_error("failed to configure test state directory");
  }
  std::vector<std::string> command{runfile_path("src/parent/workspace_parent").string()};
  return moe::bridge::ParentPtySession::start(command, test_directory, size);
}

std::string shell_marker_command(std::string const& marker) {
  std::ostringstream command;
  command << "printf '";
  for (unsigned char const character : marker) {
    command << '\\' << std::oct << std::setw(3) << std::setfill('0') << static_cast<int>(character);
  }
  command << "\\012'\n";
  return command.str();
}

std::string read_pane_output_until(moe::bridge::ParentPtySession const& session,
                                   std::string const& marker) {
  auto const deadline = std::chrono::steady_clock::now() + 5s;
  std::string framed;
  std::string output;

  while (std::chrono::steady_clock::now() < deadline) {
    auto const remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
        deadline - std::chrono::steady_clock::now());
    pollfd descriptor{.fd = session.view_file_descriptor().value(), .events = POLLIN, .revents = 0};
    int const result = ::poll(&descriptor, 1, static_cast<int>(remaining.count()));
    if (result <= 0) {
      continue;
    }

    std::array<char, 4096> buffer{};
    ssize_t const read_count =
        ::read(session.view_file_descriptor().value(), buffer.data(), buffer.size());
    if (read_count <= 0) {
      continue;
    }
    framed.append(buffer.data(), static_cast<std::size_t>(read_count));
    while (std::optional<moe::parent::PaneViewMessage> const message =
               moe::parent::decode_pane_view_frame(framed)) {
      if (auto const* const pane_output = std::get_if<moe::parent::PaneViewOutput>(&*message);
          pane_output != nullptr) {
        output.append(pane_output->bytes);
      }
    }
    if (output.find(marker) != std::string::npos) {
      return output;
    }
  }
  throw std::runtime_error("timed out waiting for '" + marker + "'; pane output was: " + output);
}

void wait_for_shell_command(moe::bridge::ParentPtySession const& session,
                            std::string const& marker) {
  session.write(shell_marker_command(marker));
  std::string const output = read_pane_output_until(session, marker);
  EXPECT_NE(output.find(marker), std::string::npos);
}

std::string read_parent_status(moe::bridge::ParentPtySession const& session) {
  auto const deadline = std::chrono::steady_clock::now() + 5s;
  std::string output;

  while (std::chrono::steady_clock::now() < deadline) {
    auto const remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
        deadline - std::chrono::steady_clock::now());
    pollfd descriptor{
        .fd = session.status_file_descriptor().value(), .events = POLLIN, .revents = 0};
    int const result = poll(&descriptor, 1, static_cast<int>(remaining.count()));
    if (result <= 0) {
      continue;
    }

    std::array<char, 4096> buffer{};
    ssize_t const read_count =
        ::read(session.status_file_descriptor().value(), buffer.data(), buffer.size());
    if (read_count > 0) {
      output.append(buffer.data(), static_cast<std::size_t>(read_count));
      if (output.find('\n') != std::string::npos) {
        return output.substr(0, output.find('\n'));
      }
    }
  }
  throw std::runtime_error("timed out waiting for parent status; output was: " + output);
}

TEST(ParentPtySessionTest, StartsParentAndExchangesBytes) {
  std::unique_ptr<moe::bridge::ParentPtySession> session = start_parent();
  EXPECT_GT(session->child_pid().value(), 0);
  EXPECT_TRUE(session->file_descriptor().is_valid());
  EXPECT_TRUE(session->status_file_descriptor().is_valid());
  EXPECT_TRUE(session->view_file_descriptor().is_valid());
  EXPECT_NE(::fcntl(session->file_descriptor().value(), F_GETFD) & FD_CLOEXEC, 0);
  EXPECT_NE(::fcntl(session->status_file_descriptor().value(), F_GETFD) & FD_CLOEXEC, 0);
  EXPECT_NE(::fcntl(session->view_file_descriptor().value(), F_GETFD) & FD_CLOEXEC, 0);

  wait_for_shell_command(*session, "__moe_parent_pty_ready__");
  std::string expected_folder = "/";
  if (passwd const* const user = ::getpwuid(::getuid());
      user != nullptr && user->pw_dir != nullptr && user->pw_dir[0] != '\0') {
    expected_folder = user->pw_dir;
  } else if (char const* const home = std::getenv("HOME"); home != nullptr && home[0] != '\0') {
    expected_folder = home;
  }
  std::string const status = read_parent_status(*session);
  std::string const prefix_before_ws =
      R"({"type":"parent.status","commandMode":false,"trayKey":"anonymous:1","trayLabel":"tray 1","overlay":"none","paneMode":"none","paneSelectedNodes":0,"agentQueue":{"sidePaneOpen":true,"counts":{"agents":0,"working":0,"action":0,"unread":0},"archivedCount":0,"sessions":[],"openDiscussionId":"","activeWorkspacePath":")";
  std::string const prefix_after_git =
      std::string(
          R"(},"clipboard":{"shortCount":0,"longCount":0,"longTotalBytes":0},"fileSearch":{"open":false,"folder":")") +
      expected_folder +
      R"(","folderOverridden":false,"fileQuery":"","fileRegex":false,"contentQuery":"","contentRegex":false,"searching":false},"ledger":{"open":false,"counts":{"open":0,"inProgress":0,"done":0,"archived":0},"revision":0},"trays":[{"key":"anonymous:1","label":"tray 1","kind":"anonymous","active":true,"live":true},{"key":"anonymous:2","label":"tray 2","kind":"anonymous","active":false,"live":false},{"key":"anonymous:3","label":"tray 3","kind":"anonymous","active":false,"live":false},{"key":"anonymous:4","label":"tray 4","kind":"anonymous","active":false,"live":false},{"key":"anonymous:5","label":"tray 5","kind":"anonymous","active":false,"live":false},{"key":"anonymous:6","label":"tray 6","kind":"anonymous","active":false,"live":false},{"key":"anonymous:7","label":"tray 7","kind":"anonymous","active":false,"live":false},{"key":"anonymous:8","label":"tray 8","kind":"anonymous","active":false,"live":false},{"key":"anonymous:9","label":"tray 9","kind":"anonymous","active":false,"live":false}],"panes":[{"trayKey":"anonymous:1","trayLabel":"tray 1","paneId":"1","activeTray":true,"focused":true,"busy":false}],"hostResources":{"memoryPercent":)";
  std::vector<std::string> candidate_prefixes;
  for (std::string const& ws : {expected_folder, required_env_path("TEST_TMPDIR").string()}) {
    for (std::string_view const git_flag : {std::string_view("true"), std::string_view("false")}) {
      std::string candidate = prefix_before_ws;
      candidate.append(ws);
      candidate.append(R"(","activeWorkspaceIsGit":)");
      candidate.append(git_flag);
      candidate.append(prefix_after_git);
      candidate_prefixes.push_back(std::move(candidate));
    }
  }
  std::string const expected_suffix =
      R"(},"paneView":{"focusedPane":"1","maximized":false,"layout":{"id":"1","pane":"1"},"selection":null,"move":null}})";
  std::string expected_prefix;
  for (std::string const& candidate : candidate_prefixes) {
    if (status.starts_with(candidate)) {
      expected_prefix = candidate;
      break;
    }
  }
  ASSERT_FALSE(expected_prefix.empty()) << status;
  ASSERT_TRUE(status.ends_with(expected_suffix)) << status;
  std::string_view const memory_percent_text = std::string_view(status).substr(
      expected_prefix.size(), status.size() - expected_prefix.size() - expected_suffix.size());
  int memory_percent = -1;
  std::from_chars_result const parsed =
      std::from_chars(memory_percent_text.data(),
                      memory_percent_text.data() + memory_percent_text.size(), memory_percent);
  EXPECT_EQ(parsed.ec, std::errc{});
  EXPECT_EQ(parsed.ptr, memory_percent_text.data() + memory_percent_text.size());
  EXPECT_GE(memory_percent, 0);
  EXPECT_LE(memory_percent, 100);
}

TEST(ParentPtySessionTest, InvalidSizeReportsBoundsAndActualValues) {
  std::vector<std::string> const command{runfile_path("src/parent/workspace_parent").string()};

  try {
    static_cast<void>(
        moe::bridge::ParentPtySession::start(command, required_env_path("TEST_TMPDIR"),
                                             moe::base::TerminalSize{.rows = 0, .cols = 70000}));
    FAIL() << "expected invalid pty size";
  } catch (std::invalid_argument const& error) {
    std::string const message = error.what();

    EXPECT_NE(message.find("[1, 65535]"), std::string::npos);
    EXPECT_NE(message.find("actual rows=0 cols=70000"), std::string::npos);
  }
}

TEST(ParentPtySessionTest, ParentPersistsForSessionLifetime) {
  std::unique_ptr<moe::bridge::ParentPtySession> session = start_parent();
  auto const child_pid = session->child_pid();

  wait_for_shell_command(*session, "__moe_parent_pty_first__");
  wait_for_shell_command(*session, "__moe_parent_pty_second__");

  EXPECT_EQ(session->child_pid().value(), child_pid.value());
}

TEST(ParentPtySessionTest, EscalatesToSigkillWhenChildIgnoresSighup) {
  std::unique_ptr<moe::bridge::ParentPtySession> session = moe::bridge::ParentPtySession::start(
      {"/bin/sh", "-c", "trap '' HUP; printf READY; exec sleep 60"}, "", {.rows = 24, .cols = 80});
  EXPECT_NE(session->read_until("READY", 5s).find("READY"), std::string::npos);

  auto const started = std::chrono::steady_clock::now();
  session = nullptr;
  auto const elapsed = std::chrono::steady_clock::now() - started;
  EXPECT_LT(elapsed, 2s);
}

}  // namespace
