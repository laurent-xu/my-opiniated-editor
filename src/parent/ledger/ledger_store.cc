#include "src/parent/ledger/ledger_store.h"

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
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "src/base/file_descriptor.h"
#include "src/base/owned_file_descriptor.h"
#include "src/parent/ledger/ledger_store.pb.h"

namespace moe::parent {
namespace {

constexpr char const* STATE_DIRECTORY_ENVIRONMENT = "MOE_STATE_DIRECTORY";
constexpr char const* LEDGER_DIRNAME = "ledger";
constexpr char const* INDEX_FILENAME = "ledger.pb";
constexpr char const* LOCK_FILENAME = "ledger.lock";
constexpr mode_t DIRECTORY_MODE = 0700;
constexpr mode_t FILE_MODE = 0600;

[[noreturn]] void throw_errno(std::string const& operation) {
  int const error = errno;
  throw std::system_error(error, std::generic_category(), operation);
}

bool has_non_empty_env(char const* const value) { return value != nullptr && value[0] != '\0'; }

void write_all_bytes(base::FileDescriptor const descriptor, std::string_view bytes) {
  while (!bytes.empty()) {
    ssize_t const written = ::write(descriptor.value(), bytes.data(), bytes.size());
    if (written < 0) {
      if (errno == EINTR) {
        continue;
      }
      throw_errno("write ledger file");
    }
    bytes.remove_prefix(static_cast<std::size_t>(written));
  }
}

void sync_directory(std::filesystem::path const& directory) {
  int const fd = ::open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (fd < 0) {
    throw_errno("open ledger directory for sync");
  }
  base::OwnedFileDescriptor const owned{base::FileDescriptor(fd)};
  if (::fsync(owned.get().value()) != 0) {
    throw_errno("fsync ledger directory");
  }
}

void write_atomic_file(std::filesystem::path const& target, std::string_view const bytes) {
  std::filesystem::path const directory =
      target.has_parent_path() ? target.parent_path() : std::filesystem::current_path();
  std::filesystem::create_directories(directory);
  static_cast<void>(::chmod(directory.c_str(), DIRECTORY_MODE));

  std::string temp_template = (directory / ".ledger.tmp.XXXXXX").string();
  int const fd = ::mkostemp(temp_template.data(), O_CLOEXEC);
  if (fd < 0) {
    throw_errno("create temporary ledger file");
  }
  std::filesystem::path const temp_path(temp_template);
  try {
    base::OwnedFileDescriptor const owned{base::FileDescriptor(fd)};
    if (::fchmod(owned.get().value(), FILE_MODE) != 0) {
      throw_errno("chmod temporary ledger file");
    }
    write_all_bytes(owned.get(), bytes);
    if (::fsync(owned.get().value()) != 0) {
      throw_errno("fsync temporary ledger file");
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
    throw std::system_error(saved_errno, std::generic_category(), "rename ledger file");
  }
  sync_directory(directory);
}

persistence::LedgerItemStatusProto to_proto(LedgerItemStatus const status) {
  switch (status) {
    case LedgerItemStatus::OPEN:
      return persistence::LEDGER_ITEM_STATUS_OPEN;
    case LedgerItemStatus::IN_PROGRESS:
      return persistence::LEDGER_ITEM_STATUS_IN_PROGRESS;
    case LedgerItemStatus::DONE:
      return persistence::LEDGER_ITEM_STATUS_DONE;
    case LedgerItemStatus::ARCHIVED:
      return persistence::LEDGER_ITEM_STATUS_ARCHIVED;
  }
  return persistence::LEDGER_ITEM_STATUS_OPEN;
}

LedgerItemStatus from_proto(persistence::LedgerItemStatusProto const status) {
  switch (status) {
    case persistence::LEDGER_ITEM_STATUS_OPEN:
      return LedgerItemStatus::OPEN;
    case persistence::LEDGER_ITEM_STATUS_IN_PROGRESS:
      return LedgerItemStatus::IN_PROGRESS;
    case persistence::LEDGER_ITEM_STATUS_DONE:
      return LedgerItemStatus::DONE;
    case persistence::LEDGER_ITEM_STATUS_ARCHIVED:
      return LedgerItemStatus::ARCHIVED;
    default:
      throw std::invalid_argument("invalid persisted ledger item status");
  }
}

persistence::LedgerDispatchModeProto to_proto(LedgerDispatchMode const mode) {
  switch (mode) {
    case LedgerDispatchMode::SINGLE_AGENT:
      return persistence::LEDGER_DISPATCH_MODE_SINGLE_AGENT;
    case LedgerDispatchMode::MULTI_AGENT_DISCUSSION:
      return persistence::LEDGER_DISPATCH_MODE_MULTI_AGENT_DISCUSSION;
  }
  return persistence::LEDGER_DISPATCH_MODE_UNSPECIFIED;
}

std::optional<LedgerDispatchMode> from_proto(persistence::LedgerDispatchModeProto const mode) {
  switch (mode) {
    case persistence::LEDGER_DISPATCH_MODE_UNSPECIFIED:
      return std::nullopt;
    case persistence::LEDGER_DISPATCH_MODE_SINGLE_AGENT:
      return LedgerDispatchMode::SINGLE_AGENT;
    case persistence::LEDGER_DISPATCH_MODE_MULTI_AGENT_DISCUSSION:
      return LedgerDispatchMode::MULTI_AGENT_DISCUSSION;
    default:
      return std::nullopt;
  }
}

void fill_item_proto(persistence::LedgerItemRecord* const out, LedgerItem const& item) {
  out->set_id(item.id.value());
  out->set_title(item.title);
  out->set_details(item.details);
  out->set_repository_root(item.repository_root);
  out->set_suggested_branch(item.suggested_branch);
  for (std::string const& tag : item.tags) {
    out->add_tags(tag);
  }
  out->set_created_by(item.created_by);
  out->set_status(to_proto(item.status));
  out->set_created_at_ms(item.created_at_ms);
  out->set_updated_at_ms(item.updated_at_ms);
  if (item.dispatched_at_ms.has_value()) {
    out->set_dispatched_at_ms(*item.dispatched_at_ms);
  }
  if (item.dispatch_mode.has_value()) {
    out->set_dispatch_mode(to_proto(*item.dispatch_mode));
  }
  if (item.dispatched_provider.has_value()) {
    out->set_dispatched_provider(*item.dispatched_provider);
  }
  if (item.linked_tray_key.has_value()) {
    out->set_linked_tray_key(*item.linked_tray_key);
  }
  if (item.linked_session_id.has_value()) {
    out->set_linked_session_id(*item.linked_session_id);
  }
  if (item.linked_discussion_id.has_value()) {
    out->set_linked_discussion_id(*item.linked_discussion_id);
  }
  for (LedgerPriorityScoreEntry const& entry :
       ordered_ledger_priority_scores(item.priority_scores)) {
    persistence::LedgerPriorityScoreRecord* const score_rec = out->add_priority_scores();
    score_rec->set_scorer(entry.scorer);
    score_rec->set_score(static_cast<std::uint32_t>(entry.score.value()));
  }
}

LedgerItem from_item_proto(persistence::LedgerItemRecord const& rec) {
  if (!is_valid_ledger_item_id(rec.id()) || rec.title().empty()) {
    throw std::invalid_argument("invalid persisted ledger item record");
  }
  std::vector<std::string> tags;
  tags.reserve(static_cast<std::size_t>(rec.tags_size()));
  for (std::string const& tag : rec.tags()) {
    tags.push_back(tag);
  }
  std::map<std::string, LedgerPriorityScore> priority_scores;
  for (persistence::LedgerPriorityScoreRecord const& entry : rec.priority_scores()) {
    std::optional<std::string> const scorer = normalize_ledger_priority_scorer(entry.scorer());
    if (!scorer.has_value() ||
        entry.score() > static_cast<std::uint32_t>(LedgerPriorityScore::MAX_VALUE)) {
      throw std::invalid_argument("invalid persisted ledger priority score");
    }
    std::optional<LedgerPriorityScore> const parsed_score =
        LedgerPriorityScore::from_int(static_cast<int>(entry.score()));
    if (!parsed_score.has_value()) {
      throw std::invalid_argument("invalid persisted ledger priority score");
    }
    priority_scores.insert_or_assign(*scorer, *parsed_score);
  }
  return LedgerItem{
      .id = LedgerItemId(rec.id()),
      .title = rec.title(),
      .details = rec.details(),
      .repository_root = rec.repository_root(),
      .suggested_branch = rec.suggested_branch(),
      .tags = std::move(tags),
      .created_by = rec.created_by(),
      .status = from_proto(rec.status()),
      .created_at_ms = rec.created_at_ms(),
      .updated_at_ms = rec.updated_at_ms(),
      .dispatched_at_ms = rec.dispatched_at_ms() > 0
                              ? std::optional<std::int64_t>(rec.dispatched_at_ms())
                              : std::nullopt,
      .dispatch_mode = from_proto(rec.dispatch_mode()),
      .dispatched_provider = rec.dispatched_provider().empty()
                                 ? std::nullopt
                                 : std::optional<std::string>(rec.dispatched_provider()),
      .linked_tray_key = rec.linked_tray_key().empty()
                             ? std::nullopt
                             : std::optional<std::string>(rec.linked_tray_key()),
      .linked_session_id = rec.linked_session_id().empty()
                               ? std::nullopt
                               : std::optional<std::string>(rec.linked_session_id()),
      .linked_discussion_id = rec.linked_discussion_id().empty()
                                  ? std::nullopt
                                  : std::optional<std::string>(rec.linked_discussion_id()),
      .priority_scores = std::move(priority_scores),
  };
}

}  // namespace

LedgerStore::ScopedLock::ScopedLock(base::OwnedFileDescriptor descriptor)
    : lock_descriptor(std::move(descriptor)) {}

LedgerStore::ScopedLock::~ScopedLock() {
  if (lock_descriptor.valid()) {
    while (::flock(lock_descriptor.get().value(), LOCK_UN) != 0 && errno == EINTR) {
    }
  }
}

LedgerStore::LedgerStore(std::filesystem::path directory_path)
    : base_dir(std::move(directory_path)) {
  if (base_dir.empty()) {
    throw std::invalid_argument("ledger store directory must not be empty");
  }
}

LedgerStore::ScopedLock LedgerStore::lock_exclusive() const {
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

LedgerStore::ScopedLock LedgerStore::lock_shared() const {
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

LedgerStoreSignature LedgerStore::signature() const {
  struct stat st{};
  if (::stat(index_path().c_str(), &st) != 0) {
    return {};
  }
  return LedgerStoreSignature{
      .dev = static_cast<std::uint64_t>(st.st_dev),
      .ino = static_cast<std::uint64_t>(st.st_ino),
      .mtime_ns = (static_cast<std::int64_t>(st.st_mtim.tv_sec) * std::int64_t{1'000'000'000}) +
                  static_cast<std::int64_t>(st.st_mtim.tv_nsec),
      .size = static_cast<std::uint64_t>(st.st_size),
      .exists = true,
  };
}

std::filesystem::path LedgerStore::default_directory() {
  if (char const* const state_dir = std::getenv(STATE_DIRECTORY_ENVIRONMENT);
      has_non_empty_env(state_dir)) {
    return std::filesystem::path(state_dir) / LEDGER_DIRNAME;
  }
  if (char const* const xdg_state = std::getenv("XDG_STATE_HOME"); has_non_empty_env(xdg_state)) {
    return std::filesystem::path(xdg_state) / "my-opiniated-editor" / LEDGER_DIRNAME;
  }
  if (char const* const home = std::getenv("HOME"); has_non_empty_env(home)) {
    return std::filesystem::path(home) / ".local" / "state" / "my-opiniated-editor" /
           LEDGER_DIRNAME;
  }
  throw std::runtime_error(
      "unable to resolve ledger directory: set MOE_STATE_DIRECTORY, XDG_STATE_HOME, or HOME");
}

std::filesystem::path LedgerStore::index_path() const { return base_dir / INDEX_FILENAME; }

std::filesystem::path LedgerStore::lock_path() const { return base_dir / LOCK_FILENAME; }

LedgerStoreSnapshot LedgerStore::load() const {
  std::filesystem::path const path = index_path();
  std::error_code error;
  if (!std::filesystem::exists(path, error)) {
    if (error != std::error_code{}) {
      throw std::filesystem::filesystem_error("check ledger store existence", path, error);
    }
    return LedgerStoreSnapshot{};
  }

  std::ifstream input(path, std::ios::binary);
  if (!input.is_open()) {
    throw std::runtime_error("failed to open ledger store: " + path.string());
  }
  std::string const bytes((std::istreambuf_iterator<char>(input)),
                          std::istreambuf_iterator<char>());
  if (input.bad()) {
    throw std::runtime_error("failed to read ledger store: " + path.string());
  }

  persistence::LedgerIndexRecord record;
  if (!record.ParseFromString(bytes)) {
    throw std::invalid_argument("failed to parse ledger store protobuf");
  }
  if (record.format_version() != FORMAT_VERSION) {
    throw std::invalid_argument("unsupported ledger store format version: " +
                                std::to_string(record.format_version()));
  }

  LedgerStoreSnapshot snapshot;
  snapshot.next_item_id = std::max<std::uint64_t>(1U, record.next_item_id());
  snapshot.revision = record.revision();
  snapshot.items.reserve(static_cast<std::size_t>(record.items_size()));
  for (persistence::LedgerItemRecord const& entry : record.items()) {
    snapshot.items.push_back(from_item_proto(entry));
  }
  return snapshot;
}

void LedgerStore::save(LedgerStoreSnapshot const& snapshot) const {
  persistence::LedgerIndexRecord record;
  record.set_format_version(FORMAT_VERSION);
  record.set_next_item_id(snapshot.next_item_id);
  record.set_revision(snapshot.revision);
  for (LedgerItem const& item : snapshot.items) {
    fill_item_proto(record.add_items(), item);
  }

  std::string serialized;
  if (!record.SerializeToString(&serialized)) {
    throw std::runtime_error("failed to serialize ledger store");
  }
  write_atomic_file(index_path(), serialized);
}

}  // namespace moe::parent
