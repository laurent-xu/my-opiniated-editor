#pragma once

#include <filesystem>
#include <optional>
#include <string>

namespace moe::parent {

struct RepositoryRegistrationRequest {
  std::filesystem::path repository_root;
  std::optional<std::string> clone_url;
  std::filesystem::path registry_path;
  std::optional<std::string> nickname = std::nullopt;
};

}  // namespace moe::parent
