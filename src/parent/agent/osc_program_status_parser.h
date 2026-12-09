#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace moe::parent {

enum class OscProgramState : std::uint8_t {
  IDLE,
  WORKING,
  BLOCKED,
  DONE,
  ERROR,
  CLEAR,
};

enum class OscBlockedKind : std::uint8_t {
  PERMISSION,
  QUESTION,
  AUTH,
  OTHER,
};

struct OscProgramStatusEvent {
  OscProgramState state = OscProgramState::IDLE;
  std::optional<OscBlockedKind> blocked_kind = std::nullopt;
  std::optional<std::string> app = std::nullopt;

  bool operator==(OscProgramStatusEvent const&) const = default;
};

[[nodiscard]] std::optional<OscProgramStatusEvent> parse_osc_program_status_payload(
    std::string_view payload);

class OscProgramStatusParser {
 public:
  [[nodiscard]] std::vector<OscProgramStatusEvent> feed(std::string_view bytes);

 private:
  enum class ScanState : std::uint8_t {
    GROUND,
    ESCAPE,
    PREFIX,
    PAYLOAD,
    PAYLOAD_ESCAPE,
  };

  void reset() noexcept;

  ScanState scan_state = ScanState::GROUND;
  std::size_t prefix_matched = 0U;
  std::string payload_buffer;
};

}  // namespace moe::parent
