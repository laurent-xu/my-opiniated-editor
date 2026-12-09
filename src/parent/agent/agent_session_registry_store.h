#pragma once

#include <cstdint>
#include <filesystem>

#include "src/parent/agent/agent_session_registry.h"

namespace moe::parent {

class AgentSessionRegistryStore {
 public:
  static constexpr std::uint32_t FORMAT_VERSION = 1U;

  explicit AgentSessionRegistryStore(std::filesystem::path file_path);

  [[nodiscard]] static std::filesystem::path default_path();
  [[nodiscard]] std::filesystem::path const& path() const noexcept { return store_path; }

  [[nodiscard]] AgentSessionRegistry load() const;
  void save(AgentSessionRegistry const& registry) const;

 private:
  std::filesystem::path store_path;
};

}  // namespace moe::parent
