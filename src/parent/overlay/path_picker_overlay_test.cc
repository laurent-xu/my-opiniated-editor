#include "src/parent/overlay/path_picker_overlay.h"

#include <poll.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "gtest/gtest.h"
#include "src/base/terminal_size.h"

namespace {

static_assert(std::is_same_v<decltype(std::declval<moe::parent::PathPickerOverlay const&>()
                                          .available_region_above()),
                             moe::base::TerminalSize>);

std::filesystem::path required_environment_path(char const* const name) {
  char const* const value = std::getenv(name);
  if (value == nullptr) {
    throw std::runtime_error(std::string(name) + " is required");
  }
  return {value};
}

std::filesystem::path runfile_path(std::filesystem::path const& path) {
  return required_environment_path("TEST_SRCDIR") / required_environment_path("TEST_WORKSPACE") /
         path;
}

TEST(PathPickerOverlayTest, ReportsAvailableRegionDimensionsAbovePicker) {
  std::unique_ptr<moe::parent::PathPickerOverlay> picker =
      moe::parent::PathPickerOverlay::start(runfile_path("test/fixtures/fake_fzf").string(),
                                            {"candidate"}, "Pick> ", {.rows = 24, .cols = 80});

  moe::base::TerminalSize const initial_region = picker->available_region_above();
  EXPECT_EQ(initial_region.rows, 12);
  EXPECT_EQ(initial_region.cols, 80);

  picker->resize({.rows = 10, .cols = 41});
  moe::base::TerminalSize const resized_region = picker->available_region_above();
  EXPECT_EQ(resized_region.rows, 4);
  EXPECT_EQ(resized_region.cols, 41);
}

TEST(PathPickerOverlayTest, ReportsEmptyRegionWhenPickerUsesFullHeight) {
  std::unique_ptr<moe::parent::PathPickerOverlay> picker =
      moe::parent::PathPickerOverlay::start(runfile_path("test/fixtures/fake_fzf").string(),
                                            {"candidate"}, "Pick> ", {.rows = 5, .cols = 37});

  moe::base::TerminalSize const region = picker->available_region_above();
  EXPECT_EQ(region.rows, 0);
  EXPECT_EQ(region.cols, 37);
}

TEST(PathPickerOverlayTest, StreamsLargeCandidateListWhileDrainingPtyOutput) {
  std::filesystem::path const script_path =
      required_environment_path("TEST_TMPDIR") / "chatty_picker.sh";
  {
    std::ofstream script(script_path);
    ASSERT_TRUE(script.is_open());
    script << R"(#!/bin/sh
i=0
while [ "$i" -lt 256 ]; do
  printf '0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\n' > /dev/tty
  i=$((i + 1))
done
cat > /dev/null
printf '1\000'
)";
  }
  std::filesystem::permissions(script_path,
                               std::filesystem::perms::owner_read |
                                   std::filesystem::perms::owner_write |
                                   std::filesystem::perms::owner_exec,
                               std::filesystem::perm_options::replace);

  std::vector<std::filesystem::path> candidates;
  candidates.reserve(2000);
  for (int index = 0; index < 2000; ++index) {
    candidates.emplace_back("/workspace/repository/long/candidate/path/number/" +
                            std::to_string(index) + "/entry");
  }

  std::unique_ptr<moe::parent::PathPickerOverlay> picker = moe::parent::PathPickerOverlay::start(
      script_path.string(), candidates, "Pick> ", {.rows = 24, .cols = 80});

  auto const deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (!picker->finished() && std::chrono::steady_clock::now() < deadline) {
    static_cast<void>(picker->refresh_process_state());
    std::optional<moe::base::FileDescriptor> const descriptor = picker->process_file_descriptor();
    if (descriptor.has_value()) {
      pollfd readable{.fd = descriptor->value(), .events = POLLIN, .revents = 0};
      if (::poll(&readable, 1, 20) == 1 && (readable.revents & POLLIN) != 0) {
        static_cast<void>(picker->read_process_output());
      }
    }
  }

  ASSERT_TRUE(picker->finished());
  EXPECT_EQ(picker->selected_index(), std::optional<std::size_t>(1U));
  EXPECT_EQ(picker->selected_path(), std::optional<std::filesystem::path>(candidates[1]));
}

TEST(PathPickerOverlayTest, RepliesToTerminalQueriesFromPickerProcess) {
  std::filesystem::path const script_path =
      required_environment_path("TEST_TMPDIR") / "querying_picker.sh";
  {
    std::ofstream script(script_path);
    ASSERT_TRUE(script.is_open());
    script << R"(#!/bin/sh
cat > /dev/null
stty -echo raw < /dev/tty 2>/dev/null || true
printf '\033[6n\033[?2004$p\033[6n' > /dev/tty
reply=""
count=0
while [ "$count" -lt 2 ]; do
  ch=$(dd bs=1 count=1 < /dev/tty 2>/dev/null)
  [ -z "$ch" ] && break
  reply="${reply}${ch}"
  if [ "$ch" = "R" ]; then
    count=$((count + 1))
  fi
done
case "$reply" in
  *"[1;1R"*"[1;1R"*)
    printf '0\000'
    ;;
  *)
    printf '1\000'
    ;;
esac
)";
  }
  std::filesystem::permissions(script_path,
                               std::filesystem::perms::owner_read |
                                   std::filesystem::perms::owner_write |
                                   std::filesystem::perms::owner_exec,
                               std::filesystem::perm_options::replace);

  std::vector<std::filesystem::path> const candidates{"replied", "missing-reply"};
  std::unique_ptr<moe::parent::PathPickerOverlay> picker = moe::parent::PathPickerOverlay::start(
      script_path.string(), candidates, "Pick> ", {.rows = 24, .cols = 80});

  auto const deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (!picker->finished() && std::chrono::steady_clock::now() < deadline) {
    static_cast<void>(picker->refresh_process_state());
    std::optional<moe::base::FileDescriptor> const descriptor = picker->process_file_descriptor();
    if (descriptor.has_value()) {
      pollfd readable{.fd = descriptor->value(), .events = POLLIN, .revents = 0};
      if (::poll(&readable, 1, 20) == 1 && (readable.revents & POLLIN) != 0) {
        static_cast<void>(picker->read_process_output());
      }
    }
  }

  ASSERT_TRUE(picker->finished());
  EXPECT_EQ(picker->selected_index(), std::optional<std::size_t>(0U));
  EXPECT_EQ(picker->selected_path(), std::optional<std::filesystem::path>("replied"));
}

TEST(PathPickerOverlayTest, StartsHighlightedAndSelectsRequestedInitialIndex) {
  std::vector<std::filesystem::path> const candidates{"first", "second", "third"};
  std::unique_ptr<moe::parent::PathPickerOverlay> picker =
      moe::parent::PathPickerOverlay::start(runfile_path("test/fixtures/fake_fzf").string(),
                                            candidates, "Pick> ", {.rows = 24, .cols = 80}, 2U);

  EXPECT_EQ(picker->highlighted_index(), std::optional<std::size_t>(2U));

  std::optional<moe::base::FileDescriptor> const descriptor = picker->process_file_descriptor();
  if (!descriptor.has_value()) {
    ADD_FAILURE() << "path picker did not expose its PTY descriptor";
    return;
  }
  pollfd readable{.fd = descriptor->value(), .events = POLLIN, .revents = 0};
  ASSERT_EQ(::poll(&readable, 1, 1000), 1);
  EXPECT_TRUE(picker->read_process_output());
  EXPECT_EQ(picker->highlighted_index(), std::optional<std::size_t>(2U));

  picker->write_input("\r");
  auto const deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (!picker->finished() && std::chrono::steady_clock::now() < deadline) {
    static_cast<void>(picker->refresh_process_state());
    if (!picker->finished()) {
      pollfd pause{.fd = -1, .events = 0, .revents = 0};
      static_cast<void>(::poll(&pause, 0, 10));
    }
  }

  ASSERT_TRUE(picker->finished());
  EXPECT_EQ(picker->selected_index(), std::optional<std::size_t>(2U));
  EXPECT_EQ(picker->selected_path(), std::optional<std::filesystem::path>("third"));
}

TEST(PathPickerOverlayTest, RejectsOutOfRangeInitialIndex) {
  EXPECT_THROW(
      {
        [[maybe_unused]] auto picker =
            moe::parent::PathPickerOverlay::start(runfile_path("test/fixtures/fake_fzf").string(),
                                                  {"only"}, "Pick> ", {.rows = 24, .cols = 80}, 1U);
      },
      std::invalid_argument);
  EXPECT_THROW(
      {
        [[maybe_unused]] auto picker =
            moe::parent::PathPickerOverlay::start(runfile_path("test/fixtures/fake_fzf").string(),
                                                  {}, "Pick> ", {.rows = 24, .cols = 80}, 1U);
      },
      std::invalid_argument);
}

}  // namespace
