#include "src/parent/clipboard/clipboard_store.h"

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "src/base/file_descriptor.h"
#include "src/base/owned_file_descriptor.h"
#include "src/parent/clipboard/clipboard_store.pb.h"

namespace moe::parent {
namespace {

constexpr char const* STATE_DIRECTORY_ENVIRONMENT = "MOE_STATE_DIRECTORY";
constexpr char const* CLIPBOARD_DIRNAME = "clipboard";
constexpr char const* INDEX_FILENAME = "index.pb";
constexpr char const* BLOBS_DIRNAME = "blobs";
constexpr mode_t DIRECTORY_MODE = 0700;
constexpr mode_t FILE_MODE = 0600;

[[noreturn]] void throw_errno(std::string const& operation) {
  int const error = errno;
  throw std::system_error(error, std::generic_category(), operation);
}

bool has_non_empty_env(char const* const value) { return value != nullptr && value[0] != '\0'; }

bool is_valid_sha256_hex(std::string_view const hex) {
  if (hex.size() != 64U) {
    return false;
  }
  return std::ranges::all_of(
      hex, [](char const c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

void write_all_bytes(base::FileDescriptor const descriptor, std::string_view bytes) {
  while (!bytes.empty()) {
    ssize_t const written = ::write(descriptor.value(), bytes.data(), bytes.size());
    if (written < 0) {
      if (errno == EINTR) {
        continue;
      }
      throw_errno("write clipboard file");
    }
    bytes.remove_prefix(static_cast<std::size_t>(written));
  }
}

void sync_directory(std::filesystem::path const& directory) {
  int const fd = ::open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (fd < 0) {
    throw_errno("open clipboard directory for sync");
  }
  base::OwnedFileDescriptor const owned{base::FileDescriptor(fd)};
  if (::fsync(owned.get().value()) != 0) {
    throw_errno("fsync clipboard directory");
  }
}

void write_atomic_file(std::filesystem::path const& target, std::string_view const bytes) {
  std::filesystem::path const directory =
      target.has_parent_path() ? target.parent_path() : std::filesystem::current_path();
  std::filesystem::create_directories(directory);
  static_cast<void>(::chmod(directory.c_str(), DIRECTORY_MODE));

  std::string temp_template = (directory / ".clipboard.tmp.XXXXXX").string();
  int const fd = ::mkostemp(temp_template.data(), O_CLOEXEC);
  if (fd < 0) {
    throw_errno("create temporary clipboard file");
  }
  std::filesystem::path const temp_path(temp_template);
  try {
    base::OwnedFileDescriptor const owned{base::FileDescriptor(fd)};
    if (::fchmod(owned.get().value(), FILE_MODE) != 0) {
      throw_errno("chmod temporary clipboard file");
    }
    write_all_bytes(owned.get(), bytes);
    if (::fsync(owned.get().value()) != 0) {
      throw_errno("fsync temporary clipboard file");
    }
  } catch (...) {
    std::error_code remove_error;
    std::filesystem::remove(temp_path, remove_error);
    throw;
  }

  if (::rename(temp_path.c_str(), target.c_str()) != 0) {
    int const saved_errno = errno;
    std::error_code remove_error;
    std::filesystem::remove(temp_path, remove_error);
    throw std::system_error(saved_errno, std::generic_category(), "rename clipboard file");
  }
  sync_directory(directory);
}

persistence::ClipboardTierProto to_proto(ClipboardTier const tier) {
  return tier == ClipboardTier::SHORT ? persistence::CLIPBOARD_TIER_SHORT
                                      : persistence::CLIPBOARD_TIER_LONG;
}

ClipboardTier from_proto(persistence::ClipboardTierProto const tier) {
  switch (tier) {
    case persistence::CLIPBOARD_TIER_SHORT:
      return ClipboardTier::SHORT;
    case persistence::CLIPBOARD_TIER_LONG:
      return ClipboardTier::LONG;
    default:
      throw std::invalid_argument("invalid persisted clipboard tier");
  }
}

persistence::ClipboardSourceProto to_proto(ClipboardSource const source) {
  switch (source) {
    case ClipboardSource::PANE_SELECTION:
      return persistence::CLIPBOARD_SOURCE_PANE_SELECTION;
    case ClipboardSource::EDITOR:
      return persistence::CLIPBOARD_SOURCE_EDITOR;
    case ClipboardSource::CLIENT_EXTENSION:
      return persistence::CLIPBOARD_SOURCE_CLIENT_EXTENSION;
    case ClipboardSource::FILE_SEARCH:
      return persistence::CLIPBOARD_SOURCE_FILE_SEARCH;
    case ClipboardSource::PROMOTE:
      return persistence::CLIPBOARD_SOURCE_PROMOTE;
  }
  return persistence::CLIPBOARD_SOURCE_PANE_SELECTION;
}

ClipboardSource from_proto(persistence::ClipboardSourceProto const source) {
  switch (source) {
    case persistence::CLIPBOARD_SOURCE_PANE_SELECTION:
      return ClipboardSource::PANE_SELECTION;
    case persistence::CLIPBOARD_SOURCE_EDITOR:
      return ClipboardSource::EDITOR;
    case persistence::CLIPBOARD_SOURCE_CLIENT_EXTENSION:
      return ClipboardSource::CLIENT_EXTENSION;
    case persistence::CLIPBOARD_SOURCE_FILE_SEARCH:
      return ClipboardSource::FILE_SEARCH;
    case persistence::CLIPBOARD_SOURCE_PROMOTE:
      return ClipboardSource::PROMOTE;
    default:
      return ClipboardSource::PANE_SELECTION;
  }
}

void fill_entry_proto(persistence::ClipboardEntryRecord* const out,
                      ClipboardEntryMetadata const& meta) {
  out->set_id(meta.id.value());
  out->set_sequence(meta.sequence);
  out->set_tier(to_proto(meta.tier));
  out->set_source(to_proto(meta.source));
  out->set_updated_at_ms(meta.updated_at_ms);
  out->set_byte_size(static_cast<std::uint64_t>(meta.byte_size));
  out->set_sha256_hex(meta.sha256_hex);
  out->set_preview_line(meta.preview_line);
  if (meta.inline_text.has_value()) {
    out->set_inline_text(*meta.inline_text);
  }
}

ClipboardEntryMetadata from_entry_proto(persistence::ClipboardEntryRecord const& rec) {
  if (rec.id().empty() || !is_valid_sha256_hex(rec.sha256_hex())) {
    throw std::invalid_argument("invalid persisted clipboard entry metadata");
  }
  ClipboardTier const tier = from_proto(rec.tier());
  std::optional<std::string> inline_text;
  if (tier == ClipboardTier::SHORT) {
    inline_text = rec.inline_text();
  }
  return ClipboardEntryMetadata{
      .id = ClipboardEntryId(rec.id()),
      .sequence = rec.sequence(),
      .tier = tier,
      .source = from_proto(rec.source()),
      .updated_at_ms = rec.updated_at_ms(),
      .byte_size = static_cast<std::size_t>(rec.byte_size()),
      .sha256_hex = rec.sha256_hex(),
      .preview_line = rec.preview_line(),
      .inline_text = std::move(inline_text),
  };
}

}  // namespace

ClipboardStore::ScopedLock::ScopedLock(base::OwnedFileDescriptor descriptor)
    : lock_descriptor(std::move(descriptor)) {}

ClipboardStore::ScopedLock::~ScopedLock() {
  if (lock_descriptor.valid()) {
    while (::flock(lock_descriptor.get().value(), LOCK_UN) != 0 && errno == EINTR) {
    }
  }
}

ClipboardStore::ClipboardStore(std::filesystem::path directory_path)
    : base_dir(std::move(directory_path)) {
  if (base_dir.empty()) {
    throw std::invalid_argument("clipboard store directory must not be empty");
  }
}

ClipboardStore::ScopedLock ClipboardStore::lock_exclusive() const {
  std::error_code dir_error;
  std::filesystem::create_directories(base_dir, dir_error);
  static_cast<void>(::chmod(base_dir.c_str(), DIRECTORY_MODE));
  std::filesystem::path const path = lock_path();
  int const fd = ::open(path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, FILE_MODE);
  if (fd < 0) {
    return ScopedLock(base::OwnedFileDescriptor{});
  }
  while (::flock(fd, LOCK_EX) != 0 && errno == EINTR) {
  }
  return ScopedLock(base::OwnedFileDescriptor(base::FileDescriptor(fd)));
}

ClipboardStore::ScopedLock ClipboardStore::lock_shared() const {
  std::error_code dir_error;
  std::filesystem::create_directories(base_dir, dir_error);
  static_cast<void>(::chmod(base_dir.c_str(), DIRECTORY_MODE));
  std::filesystem::path const path = lock_path();
  int const fd = ::open(path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, FILE_MODE);
  if (fd < 0) {
    return ScopedLock(base::OwnedFileDescriptor{});
  }
  while (::flock(fd, LOCK_SH) != 0 && errno == EINTR) {
  }
  return ScopedLock(base::OwnedFileDescriptor(base::FileDescriptor(fd)));
}

ClipboardIndexSignature ClipboardStore::index_signature() const {
  struct stat st{};
  if (::stat(index_path().c_str(), &st) != 0) {
    return {};
  }
  return ClipboardIndexSignature{
      .dev = static_cast<std::uint64_t>(st.st_dev),
      .ino = static_cast<std::uint64_t>(st.st_ino),
      .mtime_ns = (static_cast<std::int64_t>(st.st_mtim.tv_sec) * std::int64_t{1'000'000'000}) +
                  static_cast<std::int64_t>(st.st_mtim.tv_nsec),
      .size = static_cast<std::uint64_t>(st.st_size),
      .exists = true,
  };
}

std::filesystem::path ClipboardStore::lock_path() const { return base_dir / "clipboard.lock"; }

std::filesystem::path ClipboardStore::default_directory() {
  if (char const* const state_dir = std::getenv(STATE_DIRECTORY_ENVIRONMENT);
      has_non_empty_env(state_dir)) {
    return std::filesystem::path(state_dir) / CLIPBOARD_DIRNAME;
  }
  if (char const* const xdg_state = std::getenv("XDG_STATE_HOME"); has_non_empty_env(xdg_state)) {
    return std::filesystem::path(xdg_state) / "my-opiniated-editor" / CLIPBOARD_DIRNAME;
  }
  if (char const* const home = std::getenv("HOME"); has_non_empty_env(home)) {
    return std::filesystem::path(home) / ".local" / "state" / "my-opiniated-editor" /
           CLIPBOARD_DIRNAME;
  }
  throw std::runtime_error(
      "unable to resolve clipboard directory: set MOE_STATE_DIRECTORY, XDG_STATE_HOME, or HOME");
}

std::filesystem::path ClipboardStore::index_path() const { return base_dir / INDEX_FILENAME; }

std::filesystem::path ClipboardStore::blobs_directory() const { return base_dir / BLOBS_DIRNAME; }

std::filesystem::path ClipboardStore::blob_path(std::string_view const sha256_hex) const {
  if (!is_valid_sha256_hex(sha256_hex)) {
    throw std::invalid_argument("invalid clipboard blob hash");
  }
  return blobs_directory() / (std::string(sha256_hex) + ".bin");
}

ClipboardIndexSnapshot ClipboardStore::load() const {
  std::filesystem::path const path = index_path();
  std::error_code error;
  if (!std::filesystem::exists(path, error)) {
    if (error != std::error_code{}) {
      throw std::filesystem::filesystem_error("check clipboard index existence", path, error);
    }
    return ClipboardIndexSnapshot{};
  }

  std::ifstream input(path, std::ios::binary);
  if (!input.is_open()) {
    throw std::runtime_error("failed to open clipboard index: " + path.string());
  }
  std::string const bytes((std::istreambuf_iterator<char>(input)),
                          std::istreambuf_iterator<char>());
  if (input.bad()) {
    throw std::runtime_error("failed to read clipboard index: " + path.string());
  }

  persistence::ClipboardIndexRecord record;
  if (!record.ParseFromString(bytes)) {
    throw std::invalid_argument("failed to parse clipboard index protobuf");
  }
  if (record.format_version() != FORMAT_VERSION) {
    throw std::invalid_argument("unsupported clipboard index format version: " +
                                std::to_string(record.format_version()));
  }

  ClipboardIndexSnapshot snapshot;
  snapshot.next_sequence = std::max<std::uint64_t>(1U, record.next_sequence());
  snapshot.next_entry_id = std::max<std::uint64_t>(1U, record.next_entry_id());
  snapshot.short_entries.reserve(static_cast<std::size_t>(record.short_entries_size()));
  for (persistence::ClipboardEntryRecord const& entry : record.short_entries()) {
    snapshot.short_entries.push_back(from_entry_proto(entry));
  }
  snapshot.long_entries.reserve(static_cast<std::size_t>(record.long_entries_size()));
  for (persistence::ClipboardEntryRecord const& entry : record.long_entries()) {
    snapshot.long_entries.push_back(from_entry_proto(entry));
  }
  return snapshot;
}

void ClipboardStore::save(ClipboardIndexSnapshot const& snapshot) const {
  persistence::ClipboardIndexRecord record;
  record.set_format_version(FORMAT_VERSION);
  record.set_next_sequence(snapshot.next_sequence);
  record.set_next_entry_id(snapshot.next_entry_id);
  for (ClipboardEntryMetadata const& meta : snapshot.short_entries) {
    fill_entry_proto(record.add_short_entries(), meta);
  }
  for (ClipboardEntryMetadata const& meta : snapshot.long_entries) {
    fill_entry_proto(record.add_long_entries(), meta);
  }

  std::string serialized;
  if (!record.SerializeToString(&serialized)) {
    throw std::runtime_error("failed to serialize clipboard index");
  }
  write_atomic_file(index_path(), serialized);
}

void ClipboardStore::write_blob(ClipboardBlobWrite const blob) const {
  std::filesystem::path const path = blob_path(blob.sha256_hex);
  std::error_code error;
  if (std::filesystem::exists(path, error)) {
    return;
  }
  write_atomic_file(path, blob.content);
}

bool ClipboardStore::has_blob(std::string_view const sha256_hex) const {
  if (!is_valid_sha256_hex(sha256_hex)) {
    return false;
  }
  std::filesystem::path const path = blob_path(sha256_hex);
  std::error_code error;
  return std::filesystem::is_regular_file(path, error) && error == std::error_code{};
}

std::optional<std::string> ClipboardStore::read_blob(std::string_view const sha256_hex) const {
  if (!is_valid_sha256_hex(sha256_hex)) {
    return std::nullopt;
  }
  std::filesystem::path const path = blob_path(sha256_hex);
  std::error_code error;
  if (!std::filesystem::exists(path, error)) {
    return std::nullopt;
  }
  std::ifstream input(path, std::ios::binary);
  if (!input.is_open()) {
    return std::nullopt;
  }
  std::string bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
  if (input.bad()) {
    return std::nullopt;
  }
  return bytes;
}

void ClipboardStore::gc_blobs(std::vector<std::string> const& referenced_hashes) const {
  std::filesystem::path const dir = blobs_directory();
  std::error_code error;
  if (!std::filesystem::exists(dir, error)) {
    return;
  }
  std::set<std::string> live;
  for (std::string const& hash : referenced_hashes) {
    live.insert(hash + ".bin");
  }
  for (std::filesystem::directory_entry const& entry :
       std::filesystem::directory_iterator(dir, error)) {
    if (error != std::error_code{}) {
      break;
    }
    if (!entry.is_regular_file()) {
      continue;
    }
    std::string const filename = entry.path().filename().string();
    if (!filename.ends_with(".bin")) {
      continue;
    }
    if (!live.contains(filename)) {
      std::error_code remove_error;
      std::filesystem::remove(entry.path(), remove_error);
    }
  }
}

}  // namespace moe::parent
