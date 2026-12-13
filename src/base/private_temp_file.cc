#include "src/base/private_temp_file.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>

#include "src/base/file_descriptor.h"
#include "src/base/owned_file_descriptor.h"

namespace moe::base {
namespace {

constexpr mode_t PRIVATE_DIR_MODE = 0700;
constexpr mode_t PRIVATE_FILE_MODE = 0600;

bool has_non_empty_env(char const* const value) { return value != nullptr && value[0] != '\0'; }

}  // namespace

bool is_user_owned_directory(std::filesystem::path const& path) {
  struct stat info{};
  return ::lstat(path.c_str(), &info) == 0 && S_ISDIR(info.st_mode) && info.st_uid == ::getuid();
}

std::filesystem::path default_user_private_directory(std::string_view const prefix) {
  std::filesystem::path base_dir;
  if (char const* const runtime_dir = std::getenv("XDG_RUNTIME_DIR");
      has_non_empty_env(runtime_dir)) {
    std::filesystem::path const candidate(runtime_dir);
    if (candidate.is_absolute() && is_user_owned_directory(candidate)) {
      base_dir = candidate;
    }
  }
  if (base_dir.empty()) {
    std::error_code error;
    base_dir = std::filesystem::temp_directory_path(error);
    if (error != std::error_code{} || base_dir.empty() || !base_dir.is_absolute()) {
      base_dir = "/tmp";
    }
  }
  return base_dir / (std::string(prefix) + "-" + std::to_string(::getuid()));
}

std::filesystem::path create_private_temp_file(std::filesystem::path const& directory,
                                               std::string_view const prefix,
                                               std::string_view bytes) {
  std::filesystem::create_directories(directory);
  if (!is_user_owned_directory(directory)) {
    throw std::runtime_error("private temp directory is not owned by current user: " +
                             directory.string());
  }
  static_cast<void>(::chmod(directory.c_str(), PRIVATE_DIR_MODE));

  std::string temp_template = (directory / (std::string(prefix) + "XXXXXX")).string();
  int const fd = ::mkostemp(temp_template.data(), O_CLOEXEC);
  if (fd < 0) {
    throw std::runtime_error(std::string("failed to create private temp file: ") +
                             std::strerror(errno));
  }
  OwnedFileDescriptor const owned{FileDescriptor(fd)};
  if (::fchmod(owned.get().value(), PRIVATE_FILE_MODE) != 0) {
    int const saved = errno;
    std::error_code remove_error;
    std::filesystem::remove(temp_template, remove_error);
    throw std::runtime_error(std::string("failed to chmod private temp file: ") +
                             std::strerror(saved));
  }
  while (!bytes.empty()) {
    ssize_t const written = ::write(owned.get().value(), bytes.data(), bytes.size());
    if (written < 0) {
      if (errno == EINTR) {
        continue;
      }
      int const saved = errno;
      std::error_code remove_error;
      std::filesystem::remove(temp_template, remove_error);
      throw std::runtime_error(std::string("failed to write private temp file: ") +
                               std::strerror(saved));
    }
    bytes.remove_prefix(static_cast<std::size_t>(written));
  }
  return {temp_template};
}

}  // namespace moe::base
