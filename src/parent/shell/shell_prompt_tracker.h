#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace moe::parent {

inline constexpr std::string_view SHELL_PROMPT_READY_SEQUENCE = "\x1b]7337;moe-prompt-ready\x07";

class ShellPromptTracker {
 public:
  [[nodiscard]] bool prompt_ready() const noexcept { return ready; }
  [[nodiscard]] std::uint64_t prompt_generation() const noexcept { return generation; }

  void note_input() noexcept { ready = false; }
  void note_input(std::string_view bytes) noexcept;
  [[nodiscard]] std::string filter_output(std::string_view bytes);

 private:
  bool ready = false;
  std::uint64_t generation = 0U;
  std::string pending_sequence_prefix;
};

}  // namespace moe::parent
