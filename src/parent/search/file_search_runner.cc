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
#include <fstream>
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

constexpr std::size_t MAX_COLLECTED_PATHS = 200000U;
constexpr std::size_t MAX_SNIPPET_CHARS = 180U;
constexpr std::size_t MAX_RG_STDOUT_BYTES = std::size_t{16} * 1024U * 1024U;
constexpr std::size_t MAX_RG_STDERR_BYTES = std::size_t{64} * 1024U;
constexpr std::size_t MAX_PREFILTERED_CONTENT_FILES = 4000U;
constexpr std::size_t RG_FILE_BATCH_SIZE = 500U;
constexpr int MAX_CONTENT_MATCHES_PER_FILE = 50;
constexpr int MAX_CONTENT_LINE_COLUMNS = 300;

struct ProcessOutput {
  int exit_code = -1;
  std::string stdout_bytes;
  std::string stderr_bytes;
  bool cancelled = false;
  bool stdout_truncated = false;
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
  if (command.empty()) {
    return {.exit_code = -1,
            .stdout_bytes = {},
            .stderr_bytes = "empty command",
            .cancelled = false,
            .stdout_truncated = false};
  }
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
    return {.exit_code = -1,
            .stdout_bytes = {},
            .stderr_bytes = "pipe failed",
            .cancelled = false,
            .stdout_truncated = false};
  }
  if (stdin_bytes.has_value() && ::pipe2(in_pipe.data(), O_CLOEXEC) != 0) {
    ::close(out_pipe[0]);
    ::close(out_pipe[1]);
    ::close(err_pipe[0]);
    ::close(err_pipe[1]);
    return {.exit_code = -1,
            .stdout_bytes = {},
            .stderr_bytes = "pipe failed",
            .cancelled = false,
            .stdout_truncated = false};
  }

  // Pre-build child argv and working directory C-string BEFORE fork() so the child process only
  // executes async-signal-safe syscalls (avoiding multithreaded malloc lock deadlocks).
  std::string const cwd_string = working_directory.string();
  char const* const cwd_cstr = cwd_string.empty() ? nullptr : cwd_string.c_str();
  std::vector<char*> argv;
  argv.reserve(command.size() + 1U);
  for (std::string const& arg : command) {
    argv.push_back(const_cast<char*>(arg.c_str()));
  }
  argv.push_back(nullptr);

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
    return {.exit_code = -1,
            .stdout_bytes = {},
            .stderr_bytes = "fork failed",
            .cancelled = false,
            .stdout_truncated = false};
  }

  if (pid == 0) {
    static_cast<void>(::setpgid(0, 0));
    if (cwd_cstr != nullptr) {
      if (::chdir(cwd_cstr) != 0) {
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
          auto const read_size = static_cast<std::size_t>(count);
          std::size_t const remaining = output.stdout_bytes.size() < MAX_RG_STDOUT_BYTES
                                            ? MAX_RG_STDOUT_BYTES - output.stdout_bytes.size()
                                            : 0U;
          if (read_size <= remaining) {
            output.stdout_bytes.append(chunk.data(), read_size);
          } else {
            if (remaining > 0U) {
              output.stdout_bytes.append(chunk.data(), remaining);
            }
            output.stdout_truncated = true;
            static_cast<void>(::kill(-pid, SIGKILL));
            static_cast<void>(::kill(pid, SIGKILL));
            out_open = false;
            err_open = false;
            in_fd.reset();
            break;
          }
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
          if (output.stderr_bytes.size() < MAX_RG_STDERR_BYTES) {
            std::size_t const take = std::min(static_cast<std::size_t>(count),
                                              MAX_RG_STDERR_BYTES - output.stderr_bytes.size());
            output.stderr_bytes.append(chunk.data(), take);
          }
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

  if (output.stdout_truncated) {
    // Discard any partial trailing line cut off at the output cap.
    std::size_t const last_nl = output.stdout_bytes.rfind('\n');
    if (last_nl == std::string::npos) {
      output.stdout_bytes.clear();
    } else {
      output.stdout_bytes.resize(last_nl + 1U);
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

std::vector<std::string> split_non_empty_lines(std::string_view const text,
                                               bool* const truncated = nullptr) {
  std::vector<std::string> lines;
  std::size_t pos = 0U;
  while (pos < text.size()) {
    std::size_t const nl = text.find('\n', pos);
    std::string_view const slice =
        nl == std::string_view::npos ? text.substr(pos) : text.substr(pos, nl - pos);
    std::string trimmed = trim_line_endings(slice);
    if (!trimmed.empty()) {
      if (lines.size() >= MAX_COLLECTED_PATHS) {
        if (truncated != nullptr) {
          *truncated = true;
        }
        break;
      }
      lines.push_back(std::move(trimmed));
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

void parse_rg_json_matches(std::string_view const stdout_bytes,
                           std::filesystem::path const& root_directory,
                           std::map<std::string, std::vector<FileSearchItem>>& by_path,
                           std::vector<std::string>& order) {
  google::protobuf::json::ParseOptions parse_opts;
  parse_opts.ignore_unknown_fields = true;

  std::size_t pos = 0U;
  while (pos < stdout_bytes.size()) {
    std::size_t const nl = stdout_bytes.find('\n', pos);
    std::string_view const line = nl == std::string_view::npos ? stdout_bytes.substr(pos)
                                                               : stdout_bytes.substr(pos, nl - pos);
    if (nl == std::string_view::npos) {
      pos = stdout_bytes.size();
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

    auto [it, inserted] = by_path.emplace(*rel_path, std::vector<FileSearchItem>{});
    if (inserted) {
      order.push_back(*rel_path);
    }
    if (static_cast<int>(it->second.size()) < MAX_CONTENT_MATCHES_PER_FILE) {
      it->second.push_back(FileSearchItem{
          .relative_path = *rel_path,
          .absolute_path = (root_directory / *rel_path).lexically_normal().string(),
          .match_count = 1,
          .first_line = line_number,
          .first_snippet = std::move(snippet),
          .fuzzy_score = 0,
      });
    }
  }
}

void append_file_match_group(std::vector<FileSearchItem>& out, int const fuzzy_score,
                             std::vector<FileSearchItem>&& group) {
  int const total_in_file = static_cast<int>(group.size());
  for (FileSearchItem& item : group) {
    item.match_count = total_in_file;
    item.fuzzy_score = fuzzy_score;
    out.push_back(std::move(item));
  }
}

}  // namespace

std::string configured_rg_executable() {
  char const* const env = std::getenv("MOE_RG_EXECUTABLE");
  if (env != nullptr && env[0] != '\0') {
    return env;
  }
  if (char const* const path_env = std::getenv("PATH"); path_env != nullptr) {
    std::string_view remaining(path_env);
    while (!remaining.empty()) {
      std::size_t const colon = remaining.find(':');
      std::string_view const dir =
          colon == std::string_view::npos ? remaining : remaining.substr(0U, colon);
      if (!dir.empty()) {
        std::filesystem::path const candidate = std::filesystem::path(dir) / "rg";
        if (::access(candidate.c_str(), X_OK) == 0) {
          return candidate.string();
        }
      }
      if (colon == std::string_view::npos) {
        break;
      }
      remaining.remove_prefix(colon + 1U);
    }
  }
  constexpr std::array<std::string_view, 3> FALLBACK_DIRS = {
      "/run/current-system/sw/bin",
      "/usr/local/bin",
      "/usr/bin",
  };
  for (std::string_view const dir : FALLBACK_DIRS) {
    std::filesystem::path const candidate = std::filesystem::path(dir) / "rg";
    if (::access(candidate.c_str(), X_OK) == 0) {
      return candidate.string();
    }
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
    if (!res.stdout_truncated && res.exit_code != 0 && res.exit_code != 1) {
      response.error = "File search failed: " + trim_line_endings(res.stderr_bytes);
      return std::nullopt;
    }
    if (res.stdout_truncated) {
      response.truncated = true;
    }
    return split_non_empty_lines(res.stdout_bytes, &response.truncated);
  };

  auto list_root_files = [&]() -> std::optional<std::vector<std::string>> {
    std::vector<std::string> const list_cmd{rg, "--files", "--color=never"};
    ProcessOutput const list_out =
        run_cancelable_process(list_cmd, request.root_directory, std::nullopt, cancelled);
    if (list_out.cancelled) {
      return std::nullopt;
    }
    if (!list_out.stdout_truncated && list_out.exit_code != 0 && list_out.exit_code != 1) {
      response.error = "Failed to list files: " + trim_line_endings(list_out.stderr_bytes);
      return std::nullopt;
    }
    if (list_out.stdout_truncated) {
      response.truncated = true;
    }
    return split_non_empty_lines(list_out.stdout_bytes, &response.truncated);
  };

  auto build_content_cmd = [&]() {
    std::vector<std::string> cmd{
        rg,
        "--json",
        "--with-filename",
        "--smart-case",
        "--max-count=" + std::to_string(MAX_CONTENT_MATCHES_PER_FILE),
        "--max-columns=" + std::to_string(MAX_CONTENT_LINE_COLUMNS),
        "--max-columns-preview",
    };
    if (!request.content_regex) {
      cmd.emplace_back("-F");
    }
    cmd.emplace_back("--");
    cmd.push_back(request.content_query);
    return cmd;
  };

  std::vector<FileSearchItem> matched_items;
  if (request.content_query.empty()) {
    // File-only mode (fuzzy or regex, or listing root when both queries are empty).
    std::optional<std::vector<std::string>> maybe_files = list_root_files();
    if (!maybe_files.has_value()) {
      return response;
    }
    std::vector<std::string> files = std::move(*maybe_files);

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
    // When a file filter is also present, pre-filter candidate filenames first so a broad content
    // query cannot hit the ripgrep stdout cap before reaching the matching files.
    bool ran_prefiltered = false;
    std::map<std::string, int> prefiltered_fuzzy_scores;
    std::map<std::string, std::vector<FileSearchItem>> by_path;
    std::vector<std::string> order;

    if (!request.file_query.empty()) {
      std::optional<std::vector<std::string>> maybe_files = list_root_files();
      if (!maybe_files.has_value()) {
        return response;
      }
      std::vector<std::string> candidate_paths;
      if (request.file_regex) {
        std::optional<std::vector<std::string>> filtered = filter_paths_by_file_regex(*maybe_files);
        if (!filtered.has_value()) {
          return response;
        }
        candidate_paths = std::move(*filtered);
      } else {
        for (std::string const& rel : *maybe_files) {
          if (std::optional<int> const score = fuzzy_match_path_score(request.file_query, rel);
              score.has_value()) {
            prefiltered_fuzzy_scores.emplace(rel, *score);
            candidate_paths.push_back(rel);
          }
        }
      }
      if (candidate_paths.empty()) {
        return response;
      }
      if (candidate_paths.size() <= MAX_PREFILTERED_CONTENT_FILES) {
        ran_prefiltered = true;
        std::vector<std::string> const base_cmd = build_content_cmd();
        for (std::size_t start = 0U; start < candidate_paths.size(); start += RG_FILE_BATCH_SIZE) {
          std::size_t const end = std::min(candidate_paths.size(), start + RG_FILE_BATCH_SIZE);
          std::vector<std::string> batch_cmd = base_cmd;
          batch_cmd.reserve(base_cmd.size() + (end - start));
          for (std::size_t index = start; index < end; ++index) {
            batch_cmd.push_back(candidate_paths[index]);
          }
          ProcessOutput const rg_out =
              run_cancelable_process(batch_cmd, request.root_directory, std::nullopt, cancelled);
          if (rg_out.cancelled) {
            return response;
          }
          if (rg_out.exit_code == 2 && rg_out.stdout_bytes.empty()) {
            response.error = "Invalid content pattern: " + trim_line_endings(rg_out.stderr_bytes);
            return response;
          }
          if (!rg_out.stdout_truncated && rg_out.exit_code != 0 && rg_out.exit_code != 1 &&
              rg_out.exit_code != 2) {
            response.error = "Content search failed: " + trim_line_endings(rg_out.stderr_bytes);
            return response;
          }
          if (rg_out.stdout_truncated) {
            response.truncated = true;
          }
          parse_rg_json_matches(rg_out.stdout_bytes, request.root_directory, by_path, order);
        }
      }
    }

    if (!ran_prefiltered) {
      std::vector<std::string> const cmd = build_content_cmd();
      ProcessOutput const rg_out =
          run_cancelable_process(cmd, request.root_directory, std::nullopt, cancelled);
      if (rg_out.cancelled) {
        return response;
      }
      if (rg_out.exit_code == 2) {
        response.error = "Invalid content pattern: " + trim_line_endings(rg_out.stderr_bytes);
        return response;
      }
      if (!rg_out.stdout_truncated && rg_out.exit_code != 0 && rg_out.exit_code != 1) {
        response.error = "Content search failed: " + trim_line_endings(rg_out.stderr_bytes);
        return response;
      }
      if (rg_out.stdout_truncated) {
        response.truncated = true;
      }
      parse_rg_json_matches(rg_out.stdout_bytes, request.root_directory, by_path, order);
    }

    if (ran_prefiltered && !request.file_regex) {
      for (std::string const& rel : order) {
        int score = 0;
        if (auto const score_it = prefiltered_fuzzy_scores.find(rel);
            score_it != prefiltered_fuzzy_scores.end()) {
          score = score_it->second;
        }
        append_file_match_group(matched_items, score, std::move(by_path.at(rel)));
      }
      std::ranges::sort(matched_items, [](FileSearchItem const& a, FileSearchItem const& b) {
        if (a.fuzzy_score != b.fuzzy_score) {
          return a.fuzzy_score > b.fuzzy_score;
        }
        if (a.relative_path != b.relative_path) {
          return a.relative_path < b.relative_path;
        }
        return a.first_line < b.first_line;
      });
    } else if (ran_prefiltered) {
      for (std::string const& rel : order) {
        append_file_match_group(matched_items, 0, std::move(by_path.at(rel)));
      }
    } else if (!request.file_query.empty() && request.file_regex) {
      std::optional<std::vector<std::string>> const allowed = filter_paths_by_file_regex(order);
      if (!allowed.has_value()) {
        return response;
      }
      for (std::string const& rel : *allowed) {
        if (auto const it = by_path.find(rel); it != by_path.end()) {
          append_file_match_group(matched_items, 0, std::move(it->second));
        }
      }
    } else if (!request.file_query.empty()) {
      for (std::string const& rel : order) {
        if (std::optional<int> const score = fuzzy_match_path_score(request.file_query, rel);
            score.has_value()) {
          append_file_match_group(matched_items, *score, std::move(by_path.at(rel)));
        }
      }
      std::ranges::sort(matched_items, [](FileSearchItem const& a, FileSearchItem const& b) {
        if (a.fuzzy_score != b.fuzzy_score) {
          return a.fuzzy_score > b.fuzzy_score;
        }
        if (a.relative_path != b.relative_path) {
          return a.relative_path < b.relative_path;
        }
        return a.first_line < b.first_line;
      });
    } else {
      for (std::string const& rel : order) {
        append_file_match_group(matched_items, 0, std::move(by_path.at(rel)));
      }
    }
  }

  response.total_matches = matched_items.size();
  response.all_matched_paths.reserve(std::min(matched_items.size(), MAX_COPY_ALL_FILE_PATHS + 1U));
  for (FileSearchItem const& item : matched_items) {
    if (response.all_matched_paths.size() >= MAX_COPY_ALL_FILE_PATHS + 1U) {
      break;
    }
    if (response.all_matched_paths.empty() ||
        response.all_matched_paths.back() != item.relative_path) {
      response.all_matched_paths.push_back(item.relative_path);
    }
  }
  if (matched_items.size() > MAX_DISPLAYED_FILE_SEARCH_RESULTS) {
    response.truncated = true;
    matched_items.resize(MAX_DISPLAYED_FILE_SEARCH_RESULTS);
  }
  response.items = std::move(matched_items);
  return response;
}

FilePreviewResponse read_file_preview(FilePreviewRequest const& request) {
  constexpr std::size_t MAX_PREVIEW_LINE_CHARS = 500U;
  constexpr std::size_t MAX_PREVIEW_TOTAL_BYTES = std::size_t{64} * std::size_t{1024};

  std::filesystem::path const& file_path = request.file_path;
  int const target_line = request.target_line;
  int const context_lines = request.context_lines;

  FilePreviewResponse response;
  response.path = file_path.string();
  response.highlight_line = target_line > 0 ? target_line : 0;

  std::error_code fs_err;
  if (file_path.empty() || !std::filesystem::exists(file_path, fs_err) ||
      !std::filesystem::is_regular_file(file_path, fs_err)) {
    response.error = "File not readable: " + file_path.string();
    return response;
  }

  std::ifstream input(file_path, std::ios::binary);
  if (!input.is_open()) {
    response.error = "Unable to open file: " + file_path.string();
    return response;
  }

  int const clamped_context = std::clamp(context_lines, 5, 120);
  int const start_line = target_line > 0 ? std::max(1, target_line - clamped_context) : 1;
  int const end_line = target_line > 0 ? (target_line + clamped_context) : (clamped_context * 2);
  response.start_line = start_line;

  std::string raw_line;
  int current_line = 0;
  std::size_t total_bytes = 0U;
  while (std::getline(input, raw_line)) {
    ++current_line;
    if (raw_line.find('\0') != std::string::npos) {
      response.lines.clear();
      response.error = "Binary file preview unavailable";
      return response;
    }
    if (current_line < start_line) {
      continue;
    }
    if (current_line > end_line) {
      break;
    }
    if (!raw_line.empty() && raw_line.back() == '\r') {
      raw_line.pop_back();
    }
    std::string cleaned;
    cleaned.reserve(std::min(raw_line.size(), MAX_PREVIEW_LINE_CHARS + 3U));
    for (unsigned char const c : raw_line) {
      if (cleaned.size() >= MAX_PREVIEW_LINE_CHARS) {
        cleaned.append("...");
        break;
      }
      if (c == '\t') {
        cleaned.append("  ");
      } else if (c >= 0x20U && c != 0x7fU) {
        cleaned.push_back(static_cast<char>(c));
      }
    }
    if (total_bytes + cleaned.size() > MAX_PREVIEW_TOTAL_BYTES) {
      break;
    }
    total_bytes += cleaned.size();
    response.lines.push_back(std::move(cleaned));
  }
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

AsyncFileSearchRunner::~AsyncFileSearchRunner() { shutdown_and_join(); }

void AsyncFileSearchRunner::reap_finished_workers() {
  for (auto it = workers.begin(); it != workers.end();) {
    if (it->done != nullptr && it->done->load()) {
      if (it->thread.joinable()) {
        it->thread.join();
      }
      it = workers.erase(it);
    } else {
      ++it;
    }
  }
}

void AsyncFileSearchRunner::shutdown_and_join() {
  {
    std::scoped_lock const lock(mutex);
    if (active_cancel != nullptr) {
      active_cancel->store(true);
    }
    active_cancel.reset();
    completed_response.reset();
  }
  for (WorkerEntry& entry : workers) {
    if (entry.cancel_flag != nullptr) {
      entry.cancel_flag->store(true);
    }
  }
  for (WorkerEntry& entry : workers) {
    if (entry.thread.joinable()) {
      entry.thread.join();
    }
  }
  workers.clear();
}

void AsyncFileSearchRunner::cancel() {
  {
    std::scoped_lock const lock(mutex);
    if (active_cancel != nullptr) {
      active_cancel->store(true);
    }
    active_cancel.reset();
    completed_response.reset();
  }
  reap_finished_workers();
}

void AsyncFileSearchRunner::start_search(FileSearchRequest request) {
  auto cancel_flag = std::make_shared<std::atomic<bool>>(false);
  auto done_flag = std::make_shared<std::atomic<bool>>(false);
  {
    std::scoped_lock const lock(mutex);
    if (active_cancel != nullptr) {
      active_cancel->store(true);
    }
    active_cancel = cancel_flag;
    completed_response.reset();
  }
  reap_finished_workers();

  WorkerEntry entry;
  entry.cancel_flag = cancel_flag;
  entry.done = done_flag;
  entry.thread = std::thread([this, req = std::move(request), cancel_flag, done_flag]() {
    FileSearchResponse result = execute_file_search(req, cancel_flag.get());
    if (!cancel_flag->load()) {
      bool should_notify = false;
      {
        std::scoped_lock const lock(mutex);
        if (active_cancel == cancel_flag) {
          completed_response = std::move(result);
          should_notify = true;
        }
      }
      if (should_notify) {
        notify_ready();
      }
    }
    done_flag->store(true);
  });
  workers.push_back(std::move(entry));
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
  reap_finished_workers();
  std::scoped_lock const lock(mutex);
  if (!completed_response.has_value()) {
    return std::nullopt;
  }
  std::optional<FileSearchResponse> out = std::move(completed_response);
  completed_response.reset();
  return out;
}

}  // namespace moe::parent
