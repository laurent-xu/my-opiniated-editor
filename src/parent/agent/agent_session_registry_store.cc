#include "src/parent/agent/agent_session_registry_store.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "src/base/file_descriptor.h"
#include "src/base/owned_file_descriptor.h"
#include "src/parent/agent/agent_session_registry.pb.h"

namespace moe::parent {
namespace {

constexpr char const* STATE_DIRECTORY_ENVIRONMENT = "MOE_STATE_DIRECTORY";
constexpr char const* REGISTRY_FILENAME = "agent_sessions.pb";
constexpr mode_t REGISTRY_FILE_MODE = 0600;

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
      throw_errno("write agent session registry");
    }
    bytes.remove_prefix(static_cast<std::size_t>(written));
  }
}

void best_effort_sync_directory(std::filesystem::path const& directory) noexcept {
  int const fd = ::open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (fd < 0) {
    return;
  }
  base::OwnedFileDescriptor const owned{base::FileDescriptor(fd)};
  if (::fsync(owned.get().value()) != 0) {
    std::cerr << "agent_session_registry_store: post-rename directory fsync warning for "
              << directory.string() << '\n';
  }
}

persistence::AgentProviderProto to_proto(AgentProvider const provider) {
  switch (provider) {
    case AgentProvider::CODEX:
      return persistence::AGENT_PROVIDER_CODEX;
    case AgentProvider::CLAUDE_CODE:
      return persistence::AGENT_PROVIDER_CLAUDE_CODE;
    case AgentProvider::ANTIGRAVITY:
      return persistence::AGENT_PROVIDER_ANTIGRAVITY;
  }
  throw std::logic_error("unknown agent provider");
}

AgentProvider from_proto(persistence::AgentProviderProto const provider) {
  switch (provider) {
    case persistence::AGENT_PROVIDER_CODEX:
      return AgentProvider::CODEX;
    case persistence::AGENT_PROVIDER_CLAUDE_CODE:
      return AgentProvider::CLAUDE_CODE;
    case persistence::AGENT_PROVIDER_ANTIGRAVITY:
      return AgentProvider::ANTIGRAVITY;
    default:
      throw std::invalid_argument("invalid persisted agent provider");
  }
}

persistence::AgentSessionStateProto to_proto(AgentSessionState const state) {
  switch (state) {
    case AgentSessionState::NEEDS_ACTION:
      return persistence::AGENT_SESSION_STATE_NEEDS_ACTION;
    case AgentSessionState::UNREAD_FINISHED:
      return persistence::AGENT_SESSION_STATE_UNREAD_FINISHED;
    case AgentSessionState::WORKING:
      return persistence::AGENT_SESSION_STATE_WORKING;
    case AgentSessionState::SEEN_IDLE:
      return persistence::AGENT_SESSION_STATE_SEEN_IDLE;
    case AgentSessionState::CLOSED:
      return persistence::AGENT_SESSION_STATE_CLOSED;
    case AgentSessionState::ARCHIVED:
      return persistence::AGENT_SESSION_STATE_ARCHIVED;
  }
  throw std::logic_error("unknown agent session state");
}

AgentSessionState from_proto(persistence::AgentSessionStateProto const state) {
  switch (state) {
    case persistence::AGENT_SESSION_STATE_NEEDS_ACTION:
      return AgentSessionState::NEEDS_ACTION;
    case persistence::AGENT_SESSION_STATE_UNREAD_FINISHED:
      return AgentSessionState::UNREAD_FINISHED;
    case persistence::AGENT_SESSION_STATE_WORKING:
      return AgentSessionState::WORKING;
    case persistence::AGENT_SESSION_STATE_SEEN_IDLE:
      return AgentSessionState::SEEN_IDLE;
    case persistence::AGENT_SESSION_STATE_CLOSED:
      return AgentSessionState::CLOSED;
    case persistence::AGENT_SESSION_STATE_ARCHIVED:
      return AgentSessionState::ARCHIVED;
    default:
      throw std::invalid_argument("invalid persisted agent session state");
  }
}

persistence::AgentNeedsActionReasonProto to_proto(
    std::optional<AgentNeedsActionReason> const reason) {
  if (!reason.has_value()) {
    return persistence::AGENT_NEEDS_ACTION_REASON_UNSPECIFIED;
  }
  switch (*reason) {
    case AgentNeedsActionReason::PERMISSION:
      return persistence::AGENT_NEEDS_ACTION_REASON_PERMISSION;
    case AgentNeedsActionReason::STRUCTURED_INPUT:
      return persistence::AGENT_NEEDS_ACTION_REASON_STRUCTURED_INPUT;
    case AgentNeedsActionReason::AUTHENTICATION:
      return persistence::AGENT_NEEDS_ACTION_REASON_AUTHENTICATION;
    case AgentNeedsActionReason::RECOVERABLE_FAILURE:
      return persistence::AGENT_NEEDS_ACTION_REASON_RECOVERABLE_FAILURE;
    case AgentNeedsActionReason::INTERRUPTED:
      return persistence::AGENT_NEEDS_ACTION_REASON_INTERRUPTED;
    case AgentNeedsActionReason::STALE_INTEGRATION:
      return persistence::AGENT_NEEDS_ACTION_REASON_STALE_INTEGRATION;
  }
  throw std::logic_error("unknown needs action reason");
}

std::optional<AgentNeedsActionReason> from_proto(
    persistence::AgentNeedsActionReasonProto const reason) {
  switch (reason) {
    case persistence::AGENT_NEEDS_ACTION_REASON_UNSPECIFIED:
      return std::nullopt;
    case persistence::AGENT_NEEDS_ACTION_REASON_PERMISSION:
      return AgentNeedsActionReason::PERMISSION;
    case persistence::AGENT_NEEDS_ACTION_REASON_STRUCTURED_INPUT:
      return AgentNeedsActionReason::STRUCTURED_INPUT;
    case persistence::AGENT_NEEDS_ACTION_REASON_AUTHENTICATION:
      return AgentNeedsActionReason::AUTHENTICATION;
    case persistence::AGENT_NEEDS_ACTION_REASON_RECOVERABLE_FAILURE:
      return AgentNeedsActionReason::RECOVERABLE_FAILURE;
    case persistence::AGENT_NEEDS_ACTION_REASON_INTERRUPTED:
      return AgentNeedsActionReason::INTERRUPTED;
    case persistence::AGENT_NEEDS_ACTION_REASON_STALE_INTEGRATION:
      return AgentNeedsActionReason::STALE_INTEGRATION;
    default:
      throw std::invalid_argument("invalid persisted needs action reason");
  }
}

persistence::AgentArchiveReasonProto to_proto(std::optional<AgentArchiveReason> const reason) {
  if (!reason.has_value()) {
    return persistence::AGENT_ARCHIVE_REASON_UNSPECIFIED;
  }
  switch (*reason) {
    case AgentArchiveReason::EXPLICIT:
      return persistence::AGENT_ARCHIVE_REASON_EXPLICIT;
    case AgentArchiveReason::TRAY_REMOVED:
      return persistence::AGENT_ARCHIVE_REASON_TRAY_REMOVED;
    case AgentArchiveReason::IDLE_EXPIRED:
      return persistence::AGENT_ARCHIVE_REASON_IDLE_EXPIRED;
  }
  throw std::logic_error("unknown archive reason");
}

std::optional<AgentArchiveReason> from_proto(persistence::AgentArchiveReasonProto const reason) {
  switch (reason) {
    case persistence::AGENT_ARCHIVE_REASON_UNSPECIFIED:
      return std::nullopt;
    case persistence::AGENT_ARCHIVE_REASON_EXPLICIT:
      return AgentArchiveReason::EXPLICIT;
    case persistence::AGENT_ARCHIVE_REASON_TRAY_REMOVED:
      return AgentArchiveReason::TRAY_REMOVED;
    case persistence::AGENT_ARCHIVE_REASON_IDLE_EXPIRED:
      return AgentArchiveReason::IDLE_EXPIRED;
    default:
      throw std::invalid_argument("invalid persisted archive reason");
  }
}

persistence::AgentResumeFailureReasonProto to_proto(
    std::optional<AgentResumeFailureReason> const reason) {
  if (!reason.has_value()) {
    return persistence::AGENT_RESUME_FAILURE_REASON_UNSPECIFIED;
  }
  switch (*reason) {
    case AgentResumeFailureReason::PROVIDER_HISTORY_UNAVAILABLE:
      return persistence::AGENT_RESUME_FAILURE_REASON_PROVIDER_HISTORY_UNAVAILABLE;
    case AgentResumeFailureReason::WORKSPACE_UNAVAILABLE:
      return persistence::AGENT_RESUME_FAILURE_REASON_WORKSPACE_UNAVAILABLE;
    case AgentResumeFailureReason::PROVIDER_LAUNCH_FAILED:
      return persistence::AGENT_RESUME_FAILURE_REASON_PROVIDER_LAUNCH_FAILED;
  }
  throw std::logic_error("unknown resume failure reason");
}

std::optional<AgentResumeFailureReason> from_proto(
    persistence::AgentResumeFailureReasonProto const reason) {
  switch (reason) {
    case persistence::AGENT_RESUME_FAILURE_REASON_UNSPECIFIED:
      return std::nullopt;
    case persistence::AGENT_RESUME_FAILURE_REASON_PROVIDER_HISTORY_UNAVAILABLE:
      return AgentResumeFailureReason::PROVIDER_HISTORY_UNAVAILABLE;
    case persistence::AGENT_RESUME_FAILURE_REASON_WORKSPACE_UNAVAILABLE:
      return AgentResumeFailureReason::WORKSPACE_UNAVAILABLE;
    case persistence::AGENT_RESUME_FAILURE_REASON_PROVIDER_LAUNCH_FAILED:
      return AgentResumeFailureReason::PROVIDER_LAUNCH_FAILED;
    default:
      throw std::invalid_argument("invalid persisted resume failure reason");
  }
}

}  // namespace

AgentSessionRegistryStore::AgentSessionRegistryStore(std::filesystem::path file_path)
    : store_path(std::move(file_path)) {
  if (store_path.empty()) {
    throw std::invalid_argument("agent session registry store path must not be empty");
  }
}

std::filesystem::path AgentSessionRegistryStore::default_path() {
  if (char const* const state_dir = std::getenv(STATE_DIRECTORY_ENVIRONMENT);
      has_non_empty_env(state_dir)) {
    return std::filesystem::path(state_dir) / REGISTRY_FILENAME;
  }
  if (char const* const xdg_state = std::getenv("XDG_STATE_HOME"); has_non_empty_env(xdg_state)) {
    return std::filesystem::path(xdg_state) / "my-opiniated-editor" / REGISTRY_FILENAME;
  }
  if (char const* const home = std::getenv("HOME"); has_non_empty_env(home)) {
    return std::filesystem::path(home) / ".local" / "state" / "my-opiniated-editor" /
           REGISTRY_FILENAME;
  }
  throw std::runtime_error(
      "unable to resolve agent session registry path: set MOE_STATE_DIRECTORY, XDG_STATE_HOME, or "
      "HOME");
}

AgentSessionRegistry AgentSessionRegistryStore::load() const {
  std::error_code error;
  if (!std::filesystem::exists(store_path, error)) {
    if (error != std::error_code{}) {
      throw std::filesystem::filesystem_error("check agent session registry existence", store_path,
                                              error);
    }
    return AgentSessionRegistry{};
  }

  std::ifstream input(store_path, std::ios::binary);
  if (!input.is_open()) {
    throw std::runtime_error("failed to open agent session registry: " + store_path.string());
  }
  std::string const bytes((std::istreambuf_iterator<char>(input)),
                          std::istreambuf_iterator<char>());
  if (input.bad()) {
    throw std::runtime_error("failed to read agent session registry: " + store_path.string());
  }

  persistence::AgentSessionRegistryRecord record;
  if (!record.ParseFromString(bytes)) {
    throw std::invalid_argument("failed to parse agent session registry protobuf");
  }
  if (record.format_version() != FORMAT_VERSION) {
    throw std::invalid_argument("unsupported agent session registry format version: " +
                                std::to_string(record.format_version()));
  }

  AgentSessionRegistrySnapshot snapshot;
  snapshot.sessions.reserve(static_cast<std::size_t>(record.sessions_size()));
  for (persistence::AgentSessionRecord const& entry : record.sessions()) {
    std::optional<ProviderSessionId> provider_session_id;
    if (!entry.provider_session_id().empty()) {
      provider_session_id = ProviderSessionId(entry.provider_session_id());
    }
    std::optional<PaneId> const pane_id = PaneId::from_value(entry.pane_id());
    if (!pane_id.has_value()) {
      throw std::invalid_argument("invalid persisted pane id");
    }
    snapshot.sessions.push_back(AgentSession{
        .id = AgentSessionId(entry.id()),
        .provider = from_proto(entry.provider()),
        .provider_session_id = std::move(provider_session_id),
        .location =
            AgentSessionLocation{
                .tray_key = entry.tray_key(),
                .tray_label = entry.tray_label(),
                .workspace_path = std::filesystem::path(entry.workspace_path()),
                .pane_id = *pane_id,
            },
        .state = from_proto(entry.state()),
        .needs_action_reason = from_proto(entry.needs_action_reason()),
        .archive_reason = from_proto(entry.archive_reason()),
        .resume_failure_reason = from_proto(entry.resume_failure_reason()),
        .state_entered_at = AgentSessionTimestamp(entry.state_entered_at_ms()),
        .last_activity_at = AgentSessionTimestamp(entry.last_activity_at_ms()),
        .prompt_snippet = entry.prompt_snippet().empty()
                              ? std::nullopt
                              : std::optional<std::string>(entry.prompt_snippet()),
        .spawned_by = entry.spawned_by().empty() ? std::nullopt
                                                 : std::optional<std::string>(entry.spawned_by()),
        .ledger_item_id = entry.ledger_item_id().empty()
                              ? std::nullopt
                              : std::optional<std::string>(entry.ledger_item_id()),
        .spawn_depth = entry.spawn_depth(),
    });
  }
  snapshot.priorities.reserve(static_cast<std::size_t>(record.priority_session_ids_size()));
  for (std::string const& id : record.priority_session_ids()) {
    snapshot.priorities.emplace_back(id);
  }
  snapshot.next_session_sequence = std::max<std::uint64_t>(1U, record.next_session_sequence());
  return AgentSessionRegistry::from_snapshot(snapshot);
}

void AgentSessionRegistryStore::save(AgentSessionRegistry const& registry) const {
  AgentSessionRegistrySnapshot const snapshot = registry.snapshot();
  persistence::AgentSessionRegistryRecord record;
  record.set_format_version(FORMAT_VERSION);
  for (AgentSession const& session : snapshot.sessions) {
    persistence::AgentSessionRecord* const entry = record.add_sessions();
    entry->set_id(session.id.value());
    entry->set_provider(to_proto(session.provider));
    if (session.provider_session_id.has_value()) {
      entry->set_provider_session_id(session.provider_session_id->value());
    }
    entry->set_tray_key(session.location.tray_key);
    entry->set_tray_label(session.location.tray_label);
    entry->set_workspace_path(session.location.workspace_path.string());
    entry->set_pane_id(session.location.pane_id.value());
    entry->set_state(to_proto(session.state));
    entry->set_needs_action_reason(to_proto(session.needs_action_reason));
    entry->set_archive_reason(to_proto(session.archive_reason));
    entry->set_resume_failure_reason(to_proto(session.resume_failure_reason));
    entry->set_state_entered_at_ms(session.state_entered_at.milliseconds_since_epoch());
    entry->set_last_activity_at_ms(session.last_activity_at.milliseconds_since_epoch());
    if (session.prompt_snippet.has_value()) {
      entry->set_prompt_snippet(*session.prompt_snippet);
    }
    if (session.spawned_by.has_value()) {
      entry->set_spawned_by(*session.spawned_by);
    }
    if (session.ledger_item_id.has_value()) {
      entry->set_ledger_item_id(*session.ledger_item_id);
    }
    if (session.spawn_depth > 0U) {
      entry->set_spawn_depth(session.spawn_depth);
    }
  }
  for (AgentSessionId const& id : snapshot.priorities) {
    record.add_priority_session_ids(id.value());
  }
  record.set_next_session_sequence(std::max<std::uint64_t>(1U, snapshot.next_session_sequence));

  std::string serialized;
  if (!record.SerializeToString(&serialized)) {
    throw std::runtime_error("failed to serialize agent session registry");
  }

  std::filesystem::path const directory =
      store_path.has_parent_path() ? store_path.parent_path() : std::filesystem::current_path();
  std::filesystem::create_directories(directory);

  std::string temp_template = (directory / ".agent_sessions.tmp.XXXXXX").string();
  int const fd = ::mkostemp(temp_template.data(), O_CLOEXEC);
  if (fd < 0) {
    throw_errno("create temporary agent session registry file");
  }
  std::filesystem::path const temp_path(temp_template);
  try {
    base::OwnedFileDescriptor const owned{base::FileDescriptor(fd)};
    if (::fchmod(owned.get().value(), REGISTRY_FILE_MODE) != 0) {
      throw_errno("set mode on temporary agent session registry file");
    }
    write_all_bytes(owned.get(), serialized);
    if (::fsync(owned.get().value()) != 0) {
      throw_errno("fsync temporary agent session registry file");
    }
  } catch (...) {
    std::error_code remove_error;
    std::filesystem::remove(temp_path, remove_error);
    throw;
  }

  if (::rename(temp_path.c_str(), store_path.c_str()) != 0) {
    int const saved_errno = errno;
    std::error_code remove_error;
    std::filesystem::remove(temp_path, remove_error);
    throw std::system_error(saved_errno, std::generic_category(),
                            "rename agent session registry file");
  }
  best_effort_sync_directory(directory);
}

}  // namespace moe::parent
