#include "src/parent/shell/shell_configuration.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "gtest/gtest.h"

namespace {

TEST(ShellConfigurationTest, ConfiguredHomeDirectoryIsAbsolutePath) {
  std::filesystem::path const home = moe::parent::configured_home_directory();

  EXPECT_TRUE(home.is_absolute()) << home;
  EXPECT_FALSE(home.empty());
}

TEST(ShellConfigurationTest, ConfiguredLoginShellIsAbsolutePath) {
  std::filesystem::path const shell = moe::parent::configured_login_shell();

  EXPECT_TRUE(shell.is_absolute()) << shell;
  EXPECT_FALSE(shell.empty());
}

TEST(ShellConfigurationTest, InteractiveShellCommandRunsShellInteractively) {
  std::vector<std::string> const command =
      moe::parent::interactive_shell_command(std::filesystem::path("/bin/example-shell"));

  ASSERT_EQ(command.size(), 2U);
  EXPECT_EQ(command[0], "/bin/example-shell");
  EXPECT_EQ(command[1], "-i");
}

TEST(ShellConfigurationTest, TerminalTypeDefaultsToXtermWhenMissing) {
  EXPECT_EQ(moe::parent::terminal_type_for_child(nullptr), "xterm-256color");
  EXPECT_EQ(moe::parent::terminal_type_for_child(""), "xterm-256color");
}

TEST(ShellConfigurationTest, TerminalTypeDefaultsToXtermWhenDumb) {
  EXPECT_EQ(moe::parent::terminal_type_for_child("dumb"), "xterm-256color");
}

TEST(ShellConfigurationTest, TerminalTypePreservesUsefulValue) {
  EXPECT_EQ(moe::parent::terminal_type_for_child("xterm-kitty"), "xterm-kitty");
}

TEST(ShellConfigurationTest, MaterializesNeovimAndVimIntegrationScripts) {
  std::optional<moe::parent::EditorIntegrationPaths> const paths =
      moe::parent::ensure_editor_integration_scripts();
  if (!paths.has_value()) {
    FAIL() << "expected editor integration scripts";
    return;
  }
  EXPECT_TRUE(std::filesystem::exists(paths->nvim_script));
  EXPECT_TRUE(std::filesystem::exists(paths->vim_script));

  auto read_all = [](std::filesystem::path const& path) {
    std::ifstream in(path);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  };
  std::string const nvim_src = read_all(paths->nvim_script);
  std::string const vim_src = read_all(paths->vim_script);

  // Neither script should enable unnamedplus (deletes d/x/c must not enter workspace clipboard).
  EXPECT_EQ(nvim_src.find("unnamedplus"), std::string::npos);
  EXPECT_EQ(vim_src.find("unnamedplus"), std::string::npos);

  // Both scripts sync explicit yanks via TextYankPost and receive pushed clipboard updates.
  EXPECT_NE(nvim_src.find("TextYankPost"), std::string::npos);
  EXPECT_NE(nvim_src.find("ev.operator ~= \"y\""), std::string::npos);
  EXPECT_NE(nvim_src.find("clipboard_updated"), std::string::npos);
  EXPECT_NE(vim_src.find("TextYankPost"), std::string::npos);
  EXPECT_NE(vim_src.find("v:event.operator !=# 'y'"), std::string::npos);
  EXPECT_NE(vim_src.find("clipboard_updated"), std::string::npos);
  EXPECT_NE(vim_src.find("mode(1)"), std::string::npos);

  std::vector<std::string> const nvim_cmd = moe::parent::editor_open_file_command(
      "/usr/local/bin/nvim", std::filesystem::path("/repo/a.cc"), 42, paths);
  ASSERT_EQ(nvim_cmd.size(), 5U);
  EXPECT_EQ(nvim_cmd[0], "/usr/local/bin/nvim");
  EXPECT_EQ(nvim_cmd[1], "--cmd");
  EXPECT_EQ(nvim_cmd[2], "silent! luafile " + paths->nvim_script.string());
  EXPECT_EQ(nvim_cmd[3], "+42");
  EXPECT_EQ(nvim_cmd[4], "/repo/a.cc");

  std::vector<std::string> const vim_cmd = moe::parent::editor_open_file_command(
      "vim", std::filesystem::path("/repo/b.cc"), std::nullopt, paths);
  ASSERT_EQ(vim_cmd.size(), 4U);
  EXPECT_EQ(vim_cmd[1], "--cmd");
  EXPECT_EQ(vim_cmd[2], "silent! source " + paths->vim_script.string());
  EXPECT_EQ(vim_cmd[3], "/repo/b.cc");
}

TEST(ShellConfigurationTest, MaterializesSelfContainedPaneInitScriptsForZshBashAndFish) {
  std::optional<moe::parent::PaneInitScriptPaths> const scripts =
      moe::parent::ensure_pane_init_scripts();
  if (!scripts.has_value()) {
    FAIL() << "expected pane init scripts";
    return;
  }
  EXPECT_TRUE(std::filesystem::exists(scripts->posix_script));
  EXPECT_TRUE(std::filesystem::exists(scripts->fish_script));
  EXPECT_TRUE(std::filesystem::exists(scripts->bin_directory / "moe"));

  auto read_all = [](std::filesystem::path const& path) {
    std::ifstream in(path);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  };
  std::string const posix_src = read_all(scripts->posix_script);
  std::string const fish_src = read_all(scripts->fish_script);

  for (std::string_view const token :
       {"_moe_prompt_ready", "nvim()", "vim()", "if command -v nvim", "claude()", "codex()",
        "agy()", "--exec-agent claude", "--exec-agent codex", "--exec-agent antigravity",
        "MOE_AGENT_EVENT_SOCKET", "MOE_AGENT_LAUNCH_ID"}) {
    EXPECT_NE(posix_src.find(token), std::string::npos) << token;
  }
  for (std::string_view const token :
       {"__moe_prompt_ready", "function nvim", "function vim --wraps nvim", "if type -q nvim",
        "function claude", "function codex", "function agy", "--exec-agent claude",
        "--exec-agent codex", "--exec-agent antigravity"}) {
    EXPECT_NE(fish_src.find(token), std::string::npos) << token;
  }

  std::vector<std::string> const zsh_cmd =
      moe::parent::interactive_shell_command(std::filesystem::path("/bin/zsh"));
  ASSERT_GE(zsh_cmd.size(), 4U);
  EXPECT_EQ(zsh_cmd.front(), "env");
  std::string zdotdir_arg;
  for (std::string const& arg : zsh_cmd) {
    if (arg.starts_with("ZDOTDIR=")) {
      zdotdir_arg = arg.substr(std::string("ZDOTDIR=").size());
    }
  }
  ASSERT_FALSE(zdotdir_arg.empty());
  std::string const zshrc_src = read_all(std::filesystem::path(zdotdir_arg) / ".zshrc");
  EXPECT_NE(zshrc_src.find(scripts->posix_script.string()), std::string::npos);
  EXPECT_NE(zshrc_src.find("add-zsh-hook precmd _moe_prompt_ready"), std::string::npos);

  std::vector<std::string> const bash_cmd =
      moe::parent::interactive_shell_command(std::filesystem::path("/bin/bash"));
  ASSERT_EQ(bash_cmd.size(), 4U);
  EXPECT_EQ(bash_cmd[1], "--rcfile");
  std::string const bashrc_src = read_all(std::filesystem::path(bash_cmd[2]));
  EXPECT_NE(bashrc_src.find(scripts->posix_script.string()), std::string::npos);
  EXPECT_NE(bashrc_src.find("export -f nvim vim claude codex agy"), std::string::npos);

  std::vector<std::string> const fish_cmd =
      moe::parent::interactive_shell_command(std::filesystem::path("/bin/fish"));
  ASSERT_EQ(fish_cmd.size(), 4U);
  EXPECT_EQ(fish_cmd[2], "-C");
  EXPECT_NE(fish_cmd[3].find(scripts->fish_script.string()), std::string::npos);
}

}  // namespace
