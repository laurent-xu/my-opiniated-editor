#pragma once

#include <compare>
#include <optional>
#include <string>
#include <string_view>

namespace moe::parent {

class AgentSessionId {
 public:
  explicit AgentSessionId(std::string value);

  [[nodiscard]] std::string const& value() const noexcept { return raw_value; }

  [[nodiscard]] friend auto operator<=>(AgentSessionId const& lhs,
                                        AgentSessionId const& rhs) = default;

 private:
  std::string raw_value;
};

class ProviderSessionId {
 public:
  explicit ProviderSessionId(std::string value);

  [[nodiscard]] std::string const& value() const noexcept { return raw_value; }

  [[nodiscard]] friend auto operator<=>(ProviderSessionId const& lhs,
                                        ProviderSessionId const& rhs) = default;

 private:
  std::string raw_value;
};

[[nodiscard]] bool is_valid_agent_identifier(std::string_view value) noexcept;
[[nodiscard]] std::optional<std::string> sanitize_agent_prompt_snippet(std::string_view raw);

}  // namespace moe::parent
