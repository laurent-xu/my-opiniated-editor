#include "src/parent/shell/shell_configuration.h"

#include <fcntl.h>
#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace moe::parent {

namespace {

constexpr std::string_view DEFAULT_TERMINAL_TYPE = "xterm-256color";
constexpr mode_t INTEGRATION_DIR_MODE = 0700;

bool has_value(char const* const value) { return value != nullptr && value[0] != '\0'; }

std::string shell_basename(std::filesystem::path const& shell_path) {
  return shell_path.filename().string();
}

bool is_user_owned_directory(std::filesystem::path const& path) {
  struct stat info{};
  return ::lstat(path.c_str(), &info) == 0 && S_ISDIR(info.st_mode) && info.st_uid == ::getuid();
}

std::optional<std::filesystem::path> ensure_shell_integration_dir() {
  std::filesystem::path base;
  if (char const* const runtime_dir = std::getenv("XDG_RUNTIME_DIR"); has_value(runtime_dir)) {
    std::filesystem::path const candidate(runtime_dir);
    if (is_user_owned_directory(candidate)) {
      base = candidate;
    }
  }
  if (base.empty()) {
    std::error_code error;
    base = std::filesystem::temp_directory_path(error);
    if (error != std::error_code{}) {
      return std::nullopt;
    }
  }
  std::filesystem::path dir = base / ("moe-shell-" + std::to_string(::getuid()));
  std::error_code error;
  std::filesystem::create_directories(dir, error);
  if (error != std::error_code{} || !is_user_owned_directory(dir)) {
    return std::nullopt;
  }
  static_cast<void>(::chmod(dir.c_str(), INTEGRATION_DIR_MODE));
  return dir;
}

bool write_integration_file(std::filesystem::path const& path, std::string_view const content) {
  std::string temp_template = (path.parent_path() / ".moe-shell.tmp.XXXXXX").string();
  int const fd = ::mkostemp(temp_template.data(), O_CLOEXEC);
  if (fd < 0) {
    return false;
  }
  std::string_view remaining = content;
  while (!remaining.empty()) {
    ssize_t const written = ::write(fd, remaining.data(), remaining.size());
    if (written < 0) {
      if (errno == EINTR) {
        continue;
      }
      ::close(fd);
      std::error_code remove_error;
      std::filesystem::remove(temp_template, remove_error);
      return false;
    }
    remaining.remove_prefix(static_cast<std::size_t>(written));
  }
  ::close(fd);
  if (::rename(temp_template.c_str(), path.c_str()) != 0) {
    std::error_code remove_error;
    std::filesystem::remove(temp_template, remove_error);
    return false;
  }
  return true;
}

}  // namespace

std::filesystem::path configured_home_directory() {
  passwd const* const user = getpwuid(getuid());
  if (user != nullptr && has_value(user->pw_dir)) {
    return user->pw_dir;
  }

  char const* const home_from_environment = std::getenv("HOME");
  if (has_value(home_from_environment)) {
    return home_from_environment;
  }

  return "/";
}

std::filesystem::path configured_login_shell() {
  passwd const* const user = getpwuid(getuid());
  if (user != nullptr && has_value(user->pw_shell)) {
    return user->pw_shell;
  }

  char const* const shell_from_environment = std::getenv("SHELL");
  if (has_value(shell_from_environment)) {
    return shell_from_environment;
  }

  return "/bin/sh";
}

std::vector<std::string> interactive_shell_command(std::filesystem::path const& shell_path) {
  std::string const name = shell_basename(shell_path);
  if (name == "fish") {
    return {
        shell_path.string(),
        "-i",
        "-C",
        R"(function __moe_prompt_ready --on-event fish_prompt; printf '\033]7337;moe-prompt-ready\007'; end)",
    };
  }
  if (name == "bash") {
    if (std::optional<std::filesystem::path> const dir = ensure_shell_integration_dir();
        dir.has_value()) {
      std::filesystem::path const rcfile = *dir / "bashrc";
      constexpr std::string_view BASHRC_CONTENT =
          "if [ -f \"$HOME/.bashrc\" ]; then source \"$HOME/.bashrc\"; fi\n"
          "_moe_prompt_ready() { printf '\\033]7337;moe-prompt-ready\\007'; }\n"
          "if [[ \"$(declare -p PROMPT_COMMAND 2>/dev/null)\" == \"declare -a\"* ]]; then\n"
          "  PROMPT_COMMAND=(_moe_prompt_ready \"${PROMPT_COMMAND[@]}\")\n"
          "elif [ -n \"${PROMPT_COMMAND:-}\" ]; then\n"
          "  PROMPT_COMMAND=\"_moe_prompt_ready; ${PROMPT_COMMAND#;}\"\n"
          "else\n"
          "  PROMPT_COMMAND=\"_moe_prompt_ready\"\n"
          "fi\n";
      if (write_integration_file(rcfile, BASHRC_CONTENT)) {
        return {shell_path.string(), "--rcfile", rcfile.string(), "-i"};
      }
    }
    return {shell_path.string(), "-i"};
  }
  if (name == "zsh") {
    if (std::optional<std::filesystem::path> const dir = ensure_shell_integration_dir();
        dir.has_value()) {
      std::filesystem::path const zdotdir = *dir / "zsh";
      std::error_code error;
      std::filesystem::create_directories(zdotdir, error);
      if (error == std::error_code{} && is_user_owned_directory(zdotdir)) {
        static_cast<void>(::chmod(zdotdir.c_str(), INTEGRATION_DIR_MODE));
        constexpr std::string_view ZSHENV_CONTENT =
            "if [ -n \"${MOE_ORIG_ZDOTDIR:-}\" ]; then\n"
            "  if [ -f \"$MOE_ORIG_ZDOTDIR/.zshenv\" ]; then source \"$MOE_ORIG_ZDOTDIR/.zshenv\"; "
            "fi\n"
            "elif [ -f \"$HOME/.zshenv\" ]; then\n"
            "  source \"$HOME/.zshenv\"\n"
            "fi\n";
        constexpr std::string_view ZSHRC_CONTENT =
            "if [ -n \"${MOE_ORIG_ZDOTDIR:-}\" ]; then\n"
            "  export ZDOTDIR=\"$MOE_ORIG_ZDOTDIR\"\n"
            "else\n"
            "  unset ZDOTDIR\n"
            "fi\n"
            "if [ -f \"${ZDOTDIR:-$HOME}/.zshrc\" ]; then\n"
            "  source \"${ZDOTDIR:-$HOME}/.zshrc\"\n"
            "fi\n"
            "autoload -Uz add-zsh-hook 2>/dev/null || true\n"
            "_moe_prompt_ready() { printf '\\033]7337;moe-prompt-ready\\007'; }\n"
            "precmd_functions+=(_moe_prompt_ready)\n";
        if (write_integration_file(zdotdir / ".zshenv", ZSHENV_CONTENT) &&
            write_integration_file(zdotdir / ".zshrc", ZSHRC_CONTENT)) {
          char const* const orig_zdotdir = std::getenv("ZDOTDIR");
          std::vector<std::string> cmd{"env"};
          if (has_value(orig_zdotdir)) {
            cmd.push_back(std::string("MOE_ORIG_ZDOTDIR=") + orig_zdotdir);
          }
          cmd.push_back("ZDOTDIR=" + zdotdir.string());
          cmd.push_back(shell_path.string());
          cmd.emplace_back("-i");
          return cmd;
        }
      }
    }
    return {shell_path.string(), "-i"};
  }
  return {shell_path.string(), "-i"};
}

std::string_view terminal_type_for_child(char const* const current_terminal_type) {
  if (!has_value(current_terminal_type) || std::strcmp(current_terminal_type, "dumb") == 0) {
    return DEFAULT_TERMINAL_TYPE;
  }
  return current_terminal_type;
}

}  // namespace moe::parent
