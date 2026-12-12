#include "src/parent/search/selection_search_history.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "src/parent/search/selection_search_history.pb.h"

namespace moe::parent {
namespace {

constexpr std::uint32_t FORMAT_VERSION = 1U;

bool has_env_value(char const* const value) { return value != nullptr && value[0] != '\0'; }

std::string normalize_query(std::string_view const query) {
  std::string normalized;
  normalized.reserve(query.size());
  for (std::size_t index = 0U; index < query.size(); ++index) {
    if (query[index] == '\r') {
      if (index + 1U < query.size() && query[index + 1U] == '\n') {
        ++index;
      }
      normalized.push_back('\n');
    } else {
      normalized.push_back(query[index]);
    }
  }
  while (!normalized.empty() && normalized.back() == '\n') {
    normalized.pop_back();
  }
  if (normalized.size() > SelectionSearchHistory::MAX_ENTRY_BYTES) {
    std::size_t limit = SelectionSearchHistory::MAX_ENTRY_BYTES;
    while (limit > 0U && (static_cast<unsigned char>(normalized[limit]) & 0xC0U) == 0x80U) {
      --limit;
    }
    normalized.resize(limit);
  }
  return normalized;
}

bool write_all_fd(int const fd, std::string_view bytes) {
  while (!bytes.empty()) {
    ssize_t const written = ::write(fd, bytes.data(), bytes.size());
    if (written < 0) {
      if (errno == EINTR) {
        continue;
      }
      return false;
    }
    bytes.remove_prefix(static_cast<std::size_t>(written));
  }
  return true;
}

}  // namespace

std::filesystem::path SelectionSearchHistory::default_store_path() {
  if (char const* const env = std::getenv("MOE_STATE_DIRECTORY"); has_env_value(env)) {
    return std::filesystem::path(env) / "selection_search_history.pb";
  }
  if (char const* const xdg = std::getenv("XDG_STATE_HOME"); has_env_value(xdg)) {
    return std::filesystem::path(xdg) / "my-opiniated-editor" / "selection_search_history.pb";
  }
  if (char const* const home = std::getenv("HOME"); has_env_value(home)) {
    return std::filesystem::path(home) / ".local" / "state" / "my-opiniated-editor" /
           "selection_search_history.pb";
  }
  return {"/tmp/my-opiniated-editor-selection-search-history.pb"};
}

SelectionSearchHistory SelectionSearchHistory::load_or_recover(std::filesystem::path store_path,
                                                               std::size_t const max_entries) {
  SelectionSearchHistory history(std::move(store_path), std::max<std::size_t>(1U, max_entries));
  history.load_from_disk();
  return history;
}

SelectionSearchHistory::SelectionSearchHistory(std::filesystem::path store_path,
                                               std::size_t const max_entries)
    : path(std::move(store_path)), max_entry_count(max_entries) {}

bool SelectionSearchHistory::record(std::string_view const query) {
  std::string normalized = normalize_query(query);
  if (normalized.empty()) {
    return false;
  }
  static_cast<void>(reload_if_changed());
  auto const existing = std::ranges::find(history_entries, normalized);
  if (existing != history_entries.end()) {
    if (existing == history_entries.begin()) {
      return false;
    }
    history_entries.erase(existing);
  }
  history_entries.insert(history_entries.begin(), std::move(normalized));
  if (history_entries.size() > max_entry_count) {
    history_entries.resize(max_entry_count);
  }
  save_to_disk();
  return true;
}

bool SelectionSearchHistory::reload_if_changed() {
  std::optional<FileStamp> const current = current_file_stamp();
  if (current == last_stamp) {
    return false;
  }
  load_from_disk();
  return true;
}

std::optional<std::string> SelectionSearchHistory::entry_at(std::size_t const index) const {
  if (index >= history_entries.size()) {
    return std::nullopt;
  }
  return history_entries[index];
}

std::optional<SelectionSearchHistory::FileStamp> SelectionSearchHistory::current_file_stamp()
    const {
  struct stat st{};
  if (::stat(path.c_str(), &st) != 0) {
    return std::nullopt;
  }
  return FileStamp{
      .mtime_sec = static_cast<std::int64_t>(st.st_mtim.tv_sec),
      .mtime_nsec = static_cast<std::int64_t>(st.st_mtim.tv_nsec),
      .size = static_cast<std::uint64_t>(st.st_size),
      .inode = static_cast<std::uint64_t>(st.st_ino),
  };
}

void SelectionSearchHistory::load_from_disk() {
  history_entries.clear();
  last_stamp = current_file_stamp();
  if (!last_stamp.has_value()) {
    return;
  }
  std::ifstream input(path, std::ios::binary);
  if (!input.is_open()) {
    return;
  }
  std::ostringstream buffer;
  buffer << input.rdbuf();
  search_store::SelectionSearchHistoryStore proto;
  if (!proto.ParseFromString(buffer.str())) {
    std::error_code ec;
    std::filesystem::path backup = path;
    backup += ".corrupt";
    std::filesystem::rename(path, backup, ec);
    last_stamp = std::nullopt;
    return;
  }
  history_entries.reserve(
      std::min<std::size_t>(static_cast<std::size_t>(proto.entries_size()), max_entry_count));
  for (std::string const& raw : proto.entries()) {
    std::string normalized = normalize_query(raw);
    if (normalized.empty() ||
        std::ranges::find(history_entries, normalized) != history_entries.end()) {
      continue;
    }
    history_entries.push_back(std::move(normalized));
    if (history_entries.size() >= max_entry_count) {
      break;
    }
  }
}

void SelectionSearchHistory::save_to_disk() {
  std::error_code ec;
  if (path.has_parent_path()) {
    std::filesystem::create_directories(path.parent_path(), ec);
    if (ec) {
      return;
    }
  }
  search_store::SelectionSearchHistoryStore proto;
  proto.set_format_version(FORMAT_VERSION);
  for (std::string const& entry : history_entries) {
    proto.add_entries(entry);
  }
  std::string serialized;
  if (!proto.SerializeToString(&serialized)) {
    return;
  }
  std::string tmpl = path.string() + ".tmp.XXXXXX";
  std::vector<char> mutable_path(tmpl.begin(), tmpl.end());
  mutable_path.push_back('\0');
  int const fd = ::mkstemp(mutable_path.data());
  if (fd < 0) {
    return;
  }
  std::filesystem::path const temp_file(mutable_path.data());
  ::fchmod(fd, 0600);
  bool const ok = write_all_fd(fd, serialized) && ::fsync(fd) == 0;
  ::close(fd);
  if (!ok) {
    std::filesystem::remove(temp_file, ec);
    return;
  }
  if (::rename(temp_file.c_str(), path.c_str()) != 0) {
    std::filesystem::remove(temp_file, ec);
    return;
  }
  last_stamp = current_file_stamp();
}

}  // namespace moe::parent
