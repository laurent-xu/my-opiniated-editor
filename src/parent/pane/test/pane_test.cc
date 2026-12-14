#include "src/parent/pane/pane.h"

#include <poll.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>

#include "gtest/gtest.h"
#include "src/parent/shell/shell_configuration.h"

namespace {

using namespace std::chrono_literals;

std::filesystem::path required_environment_path(char const* name) {
  char const* const value = std::getenv(name);
  if (value == nullptr) {
    throw std::runtime_error(std::string("missing environment variable: ") + name);
  }
  return {value};
}

std::string read_until(moe::parent::Pane& pane, std::string const& needle) {
  std::string output;
  auto const deadline = std::chrono::steady_clock::now() + 5s;
  while (std::chrono::steady_clock::now() < deadline) {
    pollfd descriptor{.fd = pane.file_descriptor().value(), .events = POLLIN, .revents = 0};
    int const result = poll(&descriptor, 1, 100);
    if (result <= 0 || (descriptor.revents & POLLIN) == 0) {
      continue;
    }

    std::optional<std::string> const chunk = pane.read_output();
    if (!chunk.has_value()) {
      continue;
    }
    output.append(*chunk);
    if (output.find(needle) != std::string::npos) {
      return output;
    }
  }

  throw std::runtime_error("timed out waiting for '" + needle + "'; output was: " + output);
}

TEST(PaneTest, OwnsContentProcessAndTerminalScreen) {
  std::unique_ptr<moe::parent::Pane> pane = moe::parent::Pane::start(moe::parent::PaneConfig{
      .command = moe::parent::interactive_shell_command(moe::parent::configured_login_shell()),
      .working_directory = required_environment_path("TEST_TMPDIR"),
      .initial_size = {.rows = 24, .cols = 80},
  });

  ASSERT_GT(pane->child_pid().value(), 0);
  ASSERT_TRUE(pane->file_descriptor().is_valid());

  pane->write_input("printf '__moe_pane_output__\\n'\n");
  std::string const output = read_until(*pane, "__moe_pane_output__");

  EXPECT_NE(output.find("__moe_pane_output__"), std::string::npos);
  EXPECT_NE(pane->redraw_output().find("__moe_pane_output__"), std::string::npos);
}

TEST(PaneTest, LaunchCommandRejectsControlCharactersWithoutThrowing) {
  std::unique_ptr<moe::parent::Pane> pane = moe::parent::Pane::start(moe::parent::PaneConfig{
      .command = moe::parent::interactive_shell_command(moe::parent::configured_login_shell()),
      .working_directory = required_environment_path("TEST_TMPDIR"),
      .initial_size = {.rows = 24, .cols = 80},
  });

  // Emit MOE's prompt-ready OSC marker via split printf args so shell echo does not match early.
  pane->write_input("printf '\\033]7337;moe-prompt-ready\\007%s%s\\n' '__PROMPT' '_READY__'\n");
  static_cast<void>(read_until(*pane, "__PROMPT_READY__"));
  auto const ready_deadline = std::chrono::steady_clock::now() + 2s;
  while (!pane->is_prompt_ready() && std::chrono::steady_clock::now() < ready_deadline) {
    static_cast<void>(pane->read_output());
    std::this_thread::sleep_for(10ms);
  }
  ASSERT_TRUE(pane->is_prompt_ready());

  EXPECT_FALSE(pane->launch_command({"echo", "line1\nline2"}));
  EXPECT_FALSE(pane->launch_command({"echo", std::string("a\0b", 3U)}));
  EXPECT_FALSE(pane->launch_command({"echo", "esc\x1b[A"}));
  EXPECT_FALSE(pane->launch_command({"echo", "ctrlc\x03"}));
  EXPECT_FALSE(pane->launch_command({"echo", "del\x7f"}));

  EXPECT_TRUE(pane->launch_command({"printf", "%s\\n", "__SAFE_LAUNCH_OK__"}));
  std::string const safe_output = read_until(*pane, "__SAFE_LAUNCH_OK__");
  EXPECT_NE(safe_output.find("__SAFE_LAUNCH_OK__"), std::string::npos);
}

}  // namespace
