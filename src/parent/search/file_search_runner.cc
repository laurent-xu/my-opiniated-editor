#include "src/parent/search/file_search_runner.h"

#include <fcntl.h>
#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "google/protobuf/json/json.h"
#include "google/protobuf/struct.pb.h"
#include "src/parent/search/fuzzy_matcher.h"

namespace moe::parent {
namespace {

constexpr std::size_t MAX_COLLECTED_PATHS = 20000U;
constexpr std::size_t MAX_SNIPPET_CHARS = 180U;

struct ProcessOutput {
  int exit_code = -1;
  std::string stdout_bytes;
  std::string stderr_bytes;
  bool cancelled = false;
};

std::string trim_line_endings(std::string_view value) {
  while (!value.empty() && (value.back() == '\n' || value.back() == '\r')) {
    value.remove_suffix(1U);
  }
  return std::string(value);
}

std::string sanitize_snippet(std::string_view text) {
  while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
    text.remove_prefix(1U);
  }
  std::string out;
  out.reserve(std::min(text.size(), MAX_SNIPPET_CHARS + 3U));
  for (unsigned char const c : text) {
    if (c == '\r' || c == '\n') {
      break;
    }
    if (out.size() >= MAX_SNIPPET_CHARS) {
      out.append("...");
      break;
    }
    if (c == '\t') {
      out.push_back(' ');
    } else if (c >= 0x20U && c != 0x7fU) {
      out.push_back(static_cast<char>(c));
    }
  }
  return out;
}

ProcessOutput run_cancelable_process(std::vector<std::string> const& command,
                                     std::filesystem::path const& working_directory,
                                     std::optional<std::string_view> const stdin_bytes,
                                     std::atomic<bool> const* const cancelled) {
  std::array<int, 2> out_pipe{-1, -1};
  std::array<int, 2> err_pipe{-1, -1};
  std::array<int, 2> in_pipe{-1, -1};
  if (::pipe2(out_pipe.data(), O_CLOEXEC) != 0 || ::pipe2(err_pipe.data(), O_CLOEXEC) != 0) {
    if (out_pipe[0] >= 0) {
      ::close(out_pipe[0]);
    }
    if (out_pipe[1] >= 0) {
      ::close(out_pipe[1]);
    }
    return {.exit_code = -1, .stdout_bytes = {}, .stderr_bytes = "pipe failed", .cancelled = false};
  }
  if (stdin_bytes.has_value() && ::pipe2(in_pipe.data(), O_CLOEXEC) != 0) {
    ::close(out_pipe[0]);
    ::close(out_pipe[1]);
    ::close(err_pipe[0]);
    ::close(err_pipe[1]);
    return {.exit_code = -1, .stdout_bytes = {}, .stderr_bytes = "pipe failed", .cancelled = false};
  }

  pid_t const pid = ::fork();
  if (pid < 0) {
    ::close(out_pipe[0]);
    ::close(out_pipe[1]);
    ::close(err_pipe[0]);
    ::close(err_pipe[1]);
    if (in_pipe[0] >= 0) {
      ::close(in_pipe[0]);
    }
    if (in_pipe[1] >= 0) {
      ::close(in_pipe[1]);
    }
    return {.exit_code = -1, .stdout_bytes = {}, .stderr_bytes = "fork failed", .cancelled = false};
  }

  if (pid == 0) {
    static_cast<void>(::setpgid(0, 0));
    if (!working_directory.empty()) {
      if (::chdir(working_directory.c_str()) != 0) {
        _exit(126);
      }
    }
    if (stdin_bytes.has_value()) {
      static_cast<void>(::dup2(in_pipe[0], STDIN_FILENO));
      ::close(in_pipe[0]);
      ::close(in_pipe[1]);
    } else {
      int const devnull = ::open("/dev/null", O_RDONLY);
      if (devnull >= 0) {
        static_cast<void>(::dup2(devnull, STDIN_FILENO));
        ::close(devnull);
      }
    }
    static_cast<void>(::dup2(out_pipe[1], STDOUT_FILENO));
    static_cast<void>(::dup2(err_pipe[1], STDERR_FILENO));
    ::close(out_pipe[0]);
    ::close(out_pipe[1]);
    ::close(err_pipe[0]);
    ::close(err_pipe[1]);

    std::vector<char*> argv;
    argv.reserve(command.size() + 1U);
    for (std::string const& arg : command) {
      argv.push_back(const_cast<char*>(arg.c_str()));
    }
    argv.push_back(nullptr);
    ::execvp(argv[0], argv.data());
    _exit(127);
  }

  ::close(out_pipe[1]);
  ::close(err_pipe[1]);
  if (in_pipe[0] >= 0) {
    ::close(in_pipe[0]);
  }
  base::OwnedFileDescriptor out_fd{base::FileDescriptor(out_pipe[0])};
  base::OwnedFileDescriptor err_fd{base::FileDescriptor(err_pipe[0])};
  base::OwnedFileDescriptor in_fd;
  if (in_pipe[1] >= 0) {
    in_fd = base::OwnedFileDescriptor(base::FileDescriptor(in_pipe[1]));
    int const flags = ::fcntl(in_fd.get().value(), F_GETFL);
    if (flags >= 0) {
      static_cast<void>(::fcntl(in_fd.get().value(), F_SETFL, flags | O_NONBLOCK));
    }
  }
  for (int const fd : {out_fd.get().value(), err_fd.get().value()}) {
    int const flags = ::fcntl(fd, F_GETFL);
    if (flags >= 0) {
      static_cast<void>(::fcntl(fd, F_SETFL, flags | O_NONBLOCK));
    }
  }

  ProcessOutput output;
  std::size_t stdin_offset = 0U;
  bool out_open = true;
  bool err_open = true;
  std::array<char, 8192> chunk{};

  while (out_open || err_open || in_fd.valid()) {
    if (cancelled != nullptr && cancelled->load()) {
      output.cancelled = true;
      static_cast<void>(::kill(-pid, SIGKILL));
      static_cast<void>(::kill(pid, SIGKILL));
      break;
    }
    std::array<pollfd, 3> fds{
        pollfd{.fd = out_open ? out_fd.get().value() : -1, .events = POLLIN, .revents = 0},
        pollfd{.fd = err_open ? err_fd.get().value() : -1, .events = POLLIN, .revents = 0},
        pollfd{.fd = in_fd.valid() ? in_fd.get().value() : -1, .events = POLLOUT, .revents = 0},
    };
    int const ready = ::poll(fds.data(), static_cast<nfds_t>(fds.size()), 25);
    if (ready <= 0) {
      continue;
    }
    if (in_fd.valid() && (fds[2].revents & (POLLOUT | POLLERR | POLLHUP)) != 0) {
      if ((fds[2].revents & (POLLERR | POLLHUP)) != 0 || !stdin_bytes.has_value() ||
          stdin_offset >= stdin_bytes->size()) {
        in_fd.reset();
      } else {
        ssize_t const written = ::write(in_fd.get().value(), stdin_bytes->data() + stdin_offset,
                                        stdin_bytes->size() - stdin_offset);
        if (written > 0) {
          stdin_offset += static_cast<std::size_t>(written);
          if (stdin_offset >= stdin_bytes->size()) {
            in_fd.reset();
          }
        } else if (written < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
          in_fd.reset();
        }
      }
    }
    if (out_open && (fds[0].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
      while (true) {
        ssize_t const count = ::read(out_fd.get().value(), chunk.data(), chunk.size());
        if (count > 0) {
          output.stdout_bytes.append(chunk.data(), static_cast<std::size_t>(count));
        } else if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
          break;
        } else if (count < 0 && errno == EINTR) {
          continue;
        } else {
          out_open = false;
          break;
        }
      }
    }
    if (err_open && (fds[1].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
      while (true) {
        ssize_t const count = ::read(err_fd.get().value(), chunk.data(), chunk.size());
        if (count > 0) {
          output.stderr_bytes.append(chunk.data(), static_cast<std::size_t>(count));
        } else if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
          break;
        } else if (count < 0 && errno == EINTR) {
          continue;
        } else {
          err_open = false;
          break;
        }
      }
    }
  }

  int status = 0;
  while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
  }
  if (WIFEXITED(status)) {
    output.exit_code = WEXITSTATUS(status);
  }
  return output;
}

std::vector<std::string> split_non_empty_lines(std::string_view const text) {
  std::vector<std::string> lines;
  std::size_t pos = 0U;
  while (pos < text.size()) {
    std::size_t const nl = text.find('\n', pos);
    std::string_view const slice =
        nl == std::string_view::npos ? text.substr(pos) : text.substr(pos, nl - pos);
    std::string trimmed = trim_line_endings(slice);
    if (!trimmed.empty()) {
      lines.push_back(std::move(trimmed));
      if (lines.size() >= MAX_COLLECTED_PATHS) {
        break;
      }
    }
    if (nl == std::string_view::npos) {
      break;
    }
    pos = nl + 1U;
  }
  return lines;
}

std::optional<std::string> extract_rg_text_field(google::protobuf::Struct const& obj,
                                                 std::string const& field_name) {
  auto const it = obj.fields().find(field_name);
  if (it == obj.fields().end() || !it->second.has_struct_value()) {
    return std::nullopt;
  }
  auto const text_it = it->second.struct_value().fields().find("text");
  if (text_it == it->second.struct_value().fields().end() ||
      text_it->second.kind_case() != google::protobuf::Value::kStringValue) {
    return std::nullopt;
  }
  return text_it->second.string_value();
}

}  // namespace

std::string configured_rg_executable() {
  char const* const env = std::getenv("MOE_RG_EXECUTABLE");
  if (env != nullptr && env[0] != '\0') {
    return env;
  }
  return "rg";
}

std::filesystem::path expand_search_folder(std::string_view const raw_folder,
                                           std::filesystem::path const& fallback_root) {
  if (raw_folder.empty()) {
    return fallback_root;
  }
  if (raw_folder == "~" || raw_folder.starts_with("~/")) {
    char const* const home = std::getenv("HOME");
    if (home != nullptr && home[0] != '\0') {
      if (raw_folder.size() == 1U) {
        return {home};
      }
      return std::filesystem::path(home) / raw_folder.substr(2U);
    }
  }
  std::filesystem::path candidate(raw_folder);
  if (candidate.is_relative() && !fallback_root.empty()) {
    return fallback_root / candidate;
  }
  return candidate;
}

FileSearchResponse execute_file_search(FileSearchRequest const& request,
                                       std::atomic<bool> const* const cancelled) {
  FileSearchResponse response;
  response.search_id = request.search_id;
  response.root_directory = request.root_directory.string();

  std::error_code fs_err;
  if (request.root_directory.empty() || !std::filesystem::exists(request.root_directory, fs_err) ||
      !std::filesystem::is_directory(request.root_directory, fs_err)) {
    response.error = "Folder does not exist: " + request.root_directory.string();
    return response;
  }

  std::string const rg =
      request.rg_executable.empty() ? configured_rg_executable() : request.rg_executable;

  auto filter_paths_by_file_regex =
      [&](std::vector<std::string> const& paths) -> std::optional<std::vector<std::string>> {
    if (paths.empty()) {
      return std::vector<std::string>{};
    }
    std::string joined;
    for (std::string const& p : paths) {
      joined.append(p);
      joined.push_back('\n');
    }
    std::vector<std::string> const regex_cmd{rg, "--color=never", "--smart-case", "-e",
                                             request.file_query};
    ProcessOutput const res =
        run_cancelable_process(regex_cmd, request.root_directory, joined, cancelled);
    if (res.cancelled) {
      return std::vector<std::string>{};
    }
    if (res.exit_code == 2) {
      response.error = "Invalid file regex: " + trim_line_endings(res.stderr_bytes);
      return std::nullopt;
    }
    if (res.exit_code != 0 && res.exit_code != 1) {
      response.error = "File search failed: " + trim_line_endings(res.stderr_bytes);
      return std::nullopt;
    }
    return split_non_empty_lines(res.stdout_bytes);
  };

  std::vector<FileSearchItem> matched_items;
  if (request.content_query.empty()) {
    // File-only mode (fuzzy or regex, or listing root when both queries are empty).
    std::vector<std::string> const list_cmd{rg, "--files", "--color=never"};
    ProcessOutput const list_out =
        run_cancelable_process(list_cmd, request.root_directory, std::nullopt, cancelled);
    if (list_out.cancelled) {
      return response;
    }
    if (list_out.exit_code != 0 && list_out.exit_code != 1) {
      response.error = "Failed to list files: " + trim_line_endings(list_out.stderr_bytes);
      return response;
    }
    std::vector<std::string> files = split_non_empty_lines(list_out.stdout_bytes);

    if (!request.file_query.empty() && request.file_regex) {
      std::optional<std::vector<std::string>> filtered = filter_paths_by_file_regex(files);
      if (!filtered.has_value()) {
        return response;
      }
      files = std::move(*filtered);
      for (std::string const& rel : files) {
        matched_items.push_back(FileSearchItem{
            .relative_path = rel,
            .absolute_path = (request.root_directory / rel).lexically_normal().string(),
            .match_count = 0,
            .first_line = 0,
            .first_snippet = {},
            .fuzzy_score = 0,
        });
      }
    } else if (!request.file_query.empty()) {
      for (std::string const& rel : files) {
        if (std::optional<int> const score = fuzzy_match_path_score(request.file_query, rel);
            score.has_value()) {
          matched_items.push_back(FileSearchItem{
              .relative_path = rel,
              .absolute_path = (request.root_directory / rel).lexically_normal().string(),
              .match_count = 0,
              .first_line = 0,
              .first_snippet = {},
              .fuzzy_score = *score,
          });
        }
      }
      std::ranges::sort(matched_items, [](FileSearchItem const& a, FileSearchItem const& b) {
        if (a.fuzzy_score != b.fuzzy_score) {
          return a.fuzzy_score > b.fuzzy_score;
        }
        return a.relative_path < b.relative_path;
      });
    } else {
      std::ranges::sort(files);
      for (std::string const& rel : files) {
        matched_items.push_back(FileSearchItem{
            .relative_path = rel,
            .absolute_path = (request.root_directory / rel).lexically_normal().string(),
            .match_count = 0,
            .first_line = 0,
            .first_snippet = {},
            .fuzzy_score = 0,
        });
      }
    }
  } else {
    // Content search (literal or regex), optionally AND-filtered by file query (fuzzy or regex).
    std::vector<std::string> cmd{rg, "--json", "--smart-case"};
    if (!request.content_regex) {
      cmd.emplace_back("-F");
    }
    cmd.emplace_back("--");
    cmd.push_back(request.content_query);

    ProcessOutput const rg_out =
        run_cancelable_process(cmd, request.root_directory, std::nullopt, cancelled);
    if (rg_out.cancelled) {
      return response;
    }
    if (rg_out.exit_code == 2) {
      response.error = "Invalid content pattern: " + trim_line_endings(rg_out.stderr_bytes);
      return response;
    }
    if (rg_out.exit_code != 0 && rg_out.exit_code != 1) {
      response.error = "Content search failed: " + trim_line_endings(rg_out.stderr_bytes);
      return response;
    }

    std::map<std::string, FileSearchItem> by_path;
    std::vector<std::string> order;
    google::protobuf::json::ParseOptions parse_opts;
    parse_opts.ignore_unknown_fields = true;

    std::size_t pos = 0U;
    while (pos < rg_out.stdout_bytes.size()) {
      std::size_t const nl = rg_out.stdout_bytes.find('\n', pos);
      std::string_view const line =
          nl == std::string_view::npos
              ? std::string_view(rg_out.stdout_bytes).substr(pos)
              : std::string_view(rg_out.stdout_bytes).substr(pos, nl - pos);
      if (nl == std::string_view::npos) {
        pos = rg_out.stdout_bytes.size();
      } else {
        pos = nl + 1U;
      }
      if (line.empty()) {
        continue;
      }
      google::protobuf::Struct obj;
      if (!google::protobuf::json::JsonStringToMessage(line, &obj, parse_opts).ok()) {
        continue;
      }
      auto const type_it = obj.fields().find("type");
      if (type_it == obj.fields().end() || type_it->second.string_value() != "match") {
        continue;
      }
      auto const data_it = obj.fields().find("data");
      if (data_it == obj.fields().end() || !data_it->second.has_struct_value()) {
        continue;
      }
      google::protobuf::Struct const& data = data_it->second.struct_value();
      std::optional<std::string> const rel_path = extract_rg_text_field(data, "path");
      if (!rel_path.has_value() || rel_path->empty()) {
        continue;
      }
      int line_number = 0;
      if (auto const ln_it = data.fields().find("line_number");
          ln_it != data.fields().end() &&
          ln_it->second.kind_case() == google::protobuf::Value::kNumberValue) {
        line_number = static_cast<int>(ln_it->second.number_value());
      }
      std::string snippet;
      if (std::optional<std::string> const raw_line = extract_rg_text_field(data, "lines");
          raw_line.has_value()) {
        snippet = sanitize_snippet(*raw_line);
      }

      auto [it, inserted] = by_path.emplace(
          *rel_path,
          FileSearchItem{
              .relative_path = *rel_path,
              .absolute_path = (request.root_directory / *rel_path).lexically_normal().string(),
              .match_count = 1,
              .first_line = line_number,
              .first_snippet = std::move(snippet),
              .fuzzy_score = 0,
          });
      if (inserted) {
        order.push_back(*rel_path);
      } else {
        ++it->second.match_count;
      }
    }

    if (!request.file_query.empty() && request.file_regex) {
      std::optional<std::vector<std::string>> const allowed = filter_paths_by_file_regex(order);
      if (!allowed.has_value()) {
        return response;
      }
      for (std::string const& rel : *allowed) {
        if (auto const it = by_path.find(rel); it != by_path.end()) {
          matched_items.push_back(std::move(it->second));
        }
      }
    } else if (!request.file_query.empty()) {
      for (std::string const& rel : order) {
        if (std::optional<int> const score = fuzzy_match_path_score(request.file_query, rel);
            score.has_value()) {
          FileSearchItem item = std::move(by_path.at(rel));
          item.fuzzy_score = *score;
          matched_items.push_back(std::move(item));
        }
      }
      std::ranges::sort(matched_items, [](FileSearchItem const& a, FileSearchItem const& b) {
        if (a.fuzzy_score != b.fuzzy_score) {
          return a.fuzzy_score > b.fuzzy_score;
        }
        return a.relative_path < b.relative_path;
      });
    } else {
      for (std::string const& rel : order) {
        matched_items.push_back(std::move(by_path.at(rel)));
      }
    }
  }

  response.total_matches = matched_items.size();
  response.all_matched_paths.reserve(std::min(matched_items.size(), MAX_COPY_ALL_FILE_PATHS + 1U));
  for (std::size_t index = 0U; index < matched_items.size() && index < MAX_COPY_ALL_FILE_PATHS + 1U;
       ++index) {
    response.all_matched_paths.push_back(matched_items[index].relative_path);
  }
  if (matched_items.size() > MAX_DISPLAYED_FILE_SEARCH_RESULTS) {
    response.truncated = true;
    matched_items.resize(MAX_DISPLAYED_FILE_SEARCH_RESULTS);
  }
  response.items = std::move(matched_items);
  return response;
}

AsyncFileSearchRunner::AsyncFileSearchRunner() {
  std::array<int, 2> pipe_fds{-1, -1};
  if (::pipe2(pipe_fds.data(), O_NONBLOCK | O_CLOEXEC) != 0) {
    throw std::runtime_error(std::string("create file search notify pipe failed: ") +
                             std::strerror(errno));
  }
  notify_read = base::OwnedFileDescriptor(base::FileDescriptor(pipe_fds[0]));
  notify_write = base::OwnedFileDescriptor(base::FileDescriptor(pipe_fds[1]));
}

AsyncFileSearchRunner::~AsyncFileSearchRunner() { cancel(); }

void AsyncFileSearchRunner::cancel() {
  {
    std::scoped_lock const lock(mutex);
    if (active_cancel != nullptr) {
      active_cancel->store(true);
    }
  }
  if (worker.joinable()) {
    worker.join();
  }
}

void AsyncFileSearchRunner::start_search(FileSearchRequest request) {
  cancel();
  auto cancel_flag = std::make_shared<std::atomic<bool>>(false);
  {
    std::scoped_lock const lock(mutex);
    active_cancel = cancel_flag;
    completed_response.reset();
  }
  worker = std::thread([this, req = std::move(request), cancel_flag]() {
    FileSearchResponse result = execute_file_search(req, cancel_flag.get());
    if (cancel_flag->load()) {
      return;
    }
    {
      std::scoped_lock const lock(mutex);
      if (active_cancel == cancel_flag) {
        completed_response = std::move(result);
      }
    }
    notify_ready();
  });
}

void AsyncFileSearchRunner::notify_ready() {
  char const byte = '!';
  static_cast<void>(::write(notify_write.get().value(), &byte, 1U));
}

void AsyncFileSearchRunner::drain_notifications() {
  std::array<char, 64> drain{};
  while (::read(notify_read.get().value(), drain.data(), drain.size()) > 0) {
  }
}

std::optional<FileSearchResponse> AsyncFileSearchRunner::take_completed_response() {
  drain_notifications();
  std::scoped_lock const lock(mutex);
  if (!completed_response.has_value()) {
    return std::nullopt;
  }
  std::optional<FileSearchResponse> out = std::move(completed_response);
  completed_response.reset();
  return out;
}

}  // namespace moe::parent
