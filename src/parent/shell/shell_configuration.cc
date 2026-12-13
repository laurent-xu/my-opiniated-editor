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

std::optional<std::filesystem::path> shell_integration_dir_path() {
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
  return base / ("moe-shell-" + std::to_string(::getuid()) + "-" + std::to_string(::getpid()));
}

std::optional<std::filesystem::path> ensure_shell_integration_dir() {
  std::optional<std::filesystem::path> dir = shell_integration_dir_path();
  if (!dir.has_value()) {
    return std::nullopt;
  }
  std::error_code error;
  std::filesystem::create_directories(*dir, error);
  if (error != std::error_code{} || !is_user_owned_directory(*dir)) {
    return std::nullopt;
  }
  static_cast<void>(::chmod(dir->c_str(), INTEGRATION_DIR_MODE));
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

constexpr std::string_view MOE_NVIM_LUA_CONTENT = R"LUA(
if vim.g.moe_nvim_integration_loaded then
  return
end
vim.g.moe_nvim_integration_loaded = true

local sock = vim.env.MOE_WORKSPACE_SOCKET
local helper = vim.env.MOE_WORKSPACE_HELPER
if not sock or sock == "" or not helper or helper == "" then
  return
end

local bridge_job_id = 0

local function send_bridge_msg(tbl)
  if bridge_job_id <= 0 then
    return false
  end
  local ok, encoded = pcall(vim.json.encode, tbl)
  if not ok then
    return false
  end
  local sent = pcall(vim.fn.chansend, bridge_job_id, encoded .. "\n")
  return sent
end

local function moe_push_clipboard(text)
  if not text or #text == 0 then
    return
  end
  if send_bridge_msg({ op = "clipboard_copy", source = "editor", text = text }) then
    return
  end
  vim.fn.system({ helper, "--clipboard-copy" }, text)
end

local function moe_copy(lines, regtype)
  local text = table.concat(lines, "\n")
  if regtype == "V" and not text:match("\n$") then
    text = text .. "\n"
  end
  moe_push_clipboard(text)
end

local function moe_paste()
  local raw = vim.fn.system({ helper, "--clipboard-paste" })
  if not raw or #raw == 0 then
    return { { "" }, "v" }
  end
  local regtype = "v"
  if raw:sub(-1) == "\n" then
    regtype = "V"
    raw = raw:sub(1, -2)
  end
  return { vim.split(raw, "\n", { plain = true }), regtype }
end

local function apply_clipboard_to_registers(text)
  if not text or #text == 0 then
    return
  end
  local regtype = "v"
  local body = text
  if body:sub(-1) == "\n" then
    regtype = "V"
    body = body:sub(1, -2)
  end
  local lines = vim.split(body, "\n", { plain = true })
  pcall(vim.fn.setreg, '"', lines, regtype)
  pcall(vim.fn.setreg, "0", lines, regtype)
end

-- Keep explicit "+y / "+p wired to workspace clipboard while leaving the default
-- unnamed register local so deletes (d/x/c/s) never enter the workspace clipboard.
vim.g.clipboard = {
  name = "moe",
  copy = { ["+"] = moe_copy, ["*"] = moe_copy },
  paste = { ["+"] = moe_paste, ["*"] = moe_paste },
  cache_enabled = 0,
}

vim.api.nvim_create_autocmd("TextYankPost", {
  callback = function()
    local ev = vim.v.event
    if not ev or ev.operator ~= "y" then
      return
    end
    if ev.regname ~= nil and ev.regname ~= "" then
      return
    end
    local text = table.concat(ev.regcontents or {}, "\n")
    if ev.regtype == "V" and not text:match("\n$") then
      text = text .. "\n"
    end
    moe_push_clipboard(text)
  end,
})

vim.api.nvim_create_autocmd("VimEnter", {
  callback = function()
    local buf = ""

    local function reply(tbl)
      send_bridge_msg(tbl)
    end

    local function handle_request(req)
      if req.op == "clipboard_updated" then
        local text = req.text or ""
        if #text > 0 then
          vim.schedule(function()
            apply_clipboard_to_registers(text)
          end)
        end
      elseif req.op == "get_visual_selection" then
        vim.schedule(function()
          local ok_mode, mode_info = pcall(vim.api.nvim_get_mode)
          local mode = (ok_mode and mode_info and mode_info.mode) or ""
          if mode ~= "v" and mode ~= "V" and mode ~= "\22" then
            reply({ op = "reply", reqId = req.reqId, active = false })
            return
          end
          local ok_sel, payload = pcall(function()
            local p1 = vim.fn.getpos("v")
            local p2 = vim.fn.getpos(".")
            local lines = {}
            if vim.fn.exists("*getregion") == 1 then
              lines = vim.fn.getregion(p1, p2, { type = mode })
            else
              local s = math.min(p1[2], p2[2])
              local e = math.max(p1[2], p2[2])
              lines = vim.api.nvim_buf_get_lines(0, s - 1, e, false)
            end
            local start_line = math.min(p1[2], p2[2])
            local end_line = math.max(p1[2], p2[2])
            return {
              op = "reply",
              reqId = req.reqId,
              active = #lines > 0,
              text = table.concat(lines, "\n"),
              file = vim.fn.expand("%:p"),
              startLine = start_line,
              endLine = end_line,
              filetype = vim.bo.filetype or "",
            }
          end)
          if ok_sel and type(payload) == "table" then
            reply(payload)
          else
            reply({ op = "reply", reqId = req.reqId, active = false })
          end
        end)
      elseif req.op == "open_tab" then
        local mode_info = vim.api.nvim_get_mode()
        if mode_info.blocking then
          reply({
            op = "reply",
            reqId = req.reqId,
            ok = false,
            error = "Neovim is waiting on an interactive prompt",
          })
          return
        end
        vim.schedule(function()
          local cur = vim.api.nvim_get_mode()
          if cur.blocking then
            reply({
              op = "reply",
              reqId = req.reqId,
              ok = false,
              error = "Neovim is waiting on an interactive prompt",
            })
            return
          end
          if cur.mode ~= "n" then
            pcall(vim.cmd, "stopinsert")
            local esc = vim.api.nvim_replace_termcodes("<C-\\><C-n>", true, false, true)
            vim.api.nvim_feedkeys(esc, "nx", false)
          end
          local ok, err = pcall(vim.cmd, "tabedit " .. vim.fn.fnameescape(req.path or ""))
          if not ok then
            reply({ op = "reply", reqId = req.reqId, ok = false, error = tostring(err) })
            return
          end
          local line = tonumber(req.line or 0)
          if line and line > 0 then
            local max_line = math.max(1, vim.api.nvim_buf_line_count(0))
            local target = math.min(line, max_line)
            pcall(vim.api.nvim_win_set_cursor, 0, { target, 0 })
            pcall(vim.cmd, "normal! zz")
          end
          reply({ op = "reply", reqId = req.reqId, ok = true })
        end)
      end
    end

    bridge_job_id = vim.fn.jobstart({ helper, "--editor-bridge" }, {
      env = { MOE_EDITOR_KIND = "nvim" },
      on_stdout = function(_, data)
        if not data then
          return
        end
        for i, chunk in ipairs(data) do
          if i > 1 then
            local line = buf
            buf = ""
            if #line > 0 then
              local ok, req = pcall(vim.json.decode, line)
              if ok and type(req) == "table" then
                handle_request(req)
              end
            end
          end
          buf = buf .. chunk
        end
      end,
      on_exit = function()
        bridge_job_id = 0
      end,
    })
  end,
})
)LUA";

constexpr std::string_view MOE_VIM_SCRIPT_CONTENT = R"VIM(
if exists('g:moe_vim_integration_loaded')
  finish
endif
let g:moe_vim_integration_loaded = 1

if empty($MOE_WORKSPACE_SOCKET) || empty($MOE_WORKSPACE_HELPER)
  finish
endif

let s:moe_bridge_channel = v:null

function! s:MoePushClipboard(text) abort
  if empty(a:text)
    return
  endif
  if type(s:moe_bridge_channel) == v:t_channel && ch_status(s:moe_bridge_channel) ==# 'open'
    try
      call ch_sendraw(s:moe_bridge_channel, json_encode({'op': 'clipboard_copy', 'source': 'editor', 'text': a:text}) . "\n")
      return
    catch
    endtry
  endif
  call system([$MOE_WORKSPACE_HELPER, '--clipboard-copy'], a:text)
endfunction

function! s:MoeApplyClipboard(text) abort
  if empty(a:text)
    return
  endif
  let l:regtype = 'v'
  let l:body = a:text
  if l:body =~# "\n$"
    let l:regtype = 'V'
    let l:body = strpart(l:body, 0, strlen(l:body) - 1)
  endif
  let l:lines = split(l:body, "\n", 1)
  call setreg('"', l:lines, l:regtype)
  call setreg('0', l:lines, l:regtype)
endfunction

function! s:MoeClipAvailable() abort
  return 'moe'
endfunction

function! s:MoeClipCopy(regtype, lines) abort
  let l:text = join(a:lines, "\n")
  if a:regtype ==# 'V' && l:text !~# "\n$"
    let l:text .= "\n"
  endif
  call s:MoePushClipboard(l:text)
endfunction

function! s:MoeClipPaste() abort
  let l:raw = system([$MOE_WORKSPACE_HELPER, '--clipboard-paste'])
  if empty(l:raw)
    return ['v', ['']]
  endif
  let l:regtype = 'v'
  if l:raw =~# "\n$"
    let l:regtype = 'V'
    let l:raw = strpart(l:raw, 0, strlen(l:raw) - 1)
  endif
  return [l:regtype, split(l:raw, "\n", 1)]
endfunction

if has('clipboard_provider')
  let v:clipproviders['moe'] = {
        \ 'available': function('s:MoeClipAvailable'),
        \ 'copy': { '+': function('s:MoeClipCopy'), '*': function('s:MoeClipCopy') },
        \ 'paste': { '+': function('s:MoeClipPaste'), '*': function('s:MoeClipPaste') },
        \ }
  set clipmethod^=moe
endif

function! s:MoeOnTextYankPost() abort
  if v:event.operator !=# 'y' || !empty(v:event.regname)
    return
  endif
  let l:text = join(v:event.regcontents, "\n")
  if v:event.regtype ==# 'V' && l:text !~# "\n$"
    let l:text .= "\n"
  endif
  call s:MoePushClipboard(l:text)
endfunction

function! s:MoeBridgeCallback(channel, msg) abort
  try
    let l:req = json_decode(a:msg)
  catch
    return
  endtry
  if type(l:req) != v:t_dict
    return
  endif
  let l:op = get(l:req, 'op', '')
  let l:req_id = get(l:req, 'reqId', 0)
  if l:op ==# 'clipboard_updated'
    call s:MoeApplyClipboard(get(l:req, 'text', ''))
  elseif l:op ==# 'get_visual_selection'
    let l:m = mode()
    if l:m !=# 'v' && l:m !=# 'V' && l:m !=# "\<C-v>"
      call ch_sendraw(a:channel, json_encode({'op': 'reply', 'reqId': l:req_id, 'active': v:false}) . "\n")
      return
    endif
    let l:p1 = getpos('v')
    let l:p2 = getpos('.')
    let l:lines = exists('*getregion') ? getregion(l:p1, l:p2, {'type': l:m}) : getline(min([l:p1[1], l:p2[1]]), max([l:p1[1], l:p2[1]]))
    call ch_sendraw(a:channel, json_encode({
          \ 'op': 'reply',
          \ 'reqId': l:req_id,
          \ 'active': !empty(l:lines),
          \ 'text': join(l:lines, "\n"),
          \ 'file': expand('%:p'),
          \ 'startLine': min([l:p1[1], l:p2[1]]),
          \ 'endLine': max([l:p1[1], l:p2[1]]),
          \ 'filetype': &filetype,
          \ }) . "\n")
  elseif l:op ==# 'open_tab'
    let l:m = mode(1)
    if l:m[0] ==# 'c' || l:m[0] ==# 'r' || l:m[0] ==# '!'
      call ch_sendraw(a:channel, json_encode({'op': 'reply', 'reqId': l:req_id, 'ok': v:false, 'error': 'Vim is waiting on an interactive prompt'}) . "\n")
      return
    endif
    if l:m[0] !=# 'n'
      call feedkeys("\<C-\>\<C-n>", 'nx')
    endif
    try
      execute 'tabedit ' . fnameescape(get(l:req, 'path', ''))
      let l:line = str2nr(get(l:req, 'line', 0))
      if l:line > 0
        call cursor(l:line, 1)
        normal! zz
      endif
      call ch_sendraw(a:channel, json_encode({'op': 'reply', 'reqId': l:req_id, 'ok': v:true}) . "\n")
    catch
      call ch_sendraw(a:channel, json_encode({'op': 'reply', 'reqId': l:req_id, 'ok': v:false, 'error': v:exception}) . "\n")
    endtry
  endif
endfunction

function! s:MoeStartBridge() abort
  if has('job') && has('channel')
    let s:moe_bridge_job = job_start([$MOE_WORKSPACE_HELPER, '--editor-bridge'],
          \ {'env': {'MOE_EDITOR_KIND': 'vim'}, 'mode': 'nl', 'out_cb': function('s:MoeBridgeCallback')})
    let s:moe_bridge_channel = job_getchannel(s:moe_bridge_job)
  endif
endfunction

augroup MoeWorkspaceBridge
  autocmd!
  autocmd VimEnter * call s:MoeStartBridge()
  autocmd TextYankPost * call s:MoeOnTextYankPost()
augroup END
)VIM";

constexpr std::string_view MOE_PANE_INIT_POSIX_CONTENT = R"SH(
# Self-contained per-pane integration for my-opiniated-editor (zsh and bash).
# Uses per-pane env vars (MOE_TRAY_KEY, MOE_PANE_ID, MOE_WORKSPACE_SOCKET,
# MOE_AGENT_EVENT_SOCKET, MOE_WORKSPACE_HELPER) so CLI-launched editors and
# agents wire directly back to this pane without modifying host shell configs.

_moe_prompt_ready() { printf '\033]7337;moe-prompt-ready\007'; }

for _moe_cmd in nvim vim claude codex agy; do
  unalias "$_moe_cmd" 2>/dev/null || true
done
unset _moe_cmd

nvim() {
  if [ -n "${MOE_WORKSPACE_SOCKET:-}" ] && [ -r "${MOE_NVIM_INTEGRATION:-}" ]; then
    local _moe_arg
    for _moe_arg in "$@"; do
      case "$_moe_arg" in
        --headless|--version|--help|-h|-v)
          command nvim "$@"
          return $?
          ;;
      esac
    done
    command nvim --cmd "silent! luafile $MOE_NVIM_INTEGRATION" "$@"
  else
    command nvim "$@"
  fi
}

vim() {
  if command -v nvim >/dev/null 2>&1; then
    nvim "$@"
  elif [ -n "${MOE_WORKSPACE_SOCKET:-}" ] && [ -r "${MOE_VIM_INTEGRATION:-}" ]; then
    local _moe_arg
    for _moe_arg in "$@"; do
      case "$_moe_arg" in
        --version|--help|-h|-e|-s)
          command vim "$@"
          return $?
          ;;
      esac
    done
    command vim --cmd "silent! source $MOE_VIM_INTEGRATION" "$@"
  else
    command vim "$@"
  fi
}

claude() {
  if [ -n "${MOE_AGENT_EVENT_SOCKET:-}" ] && [ -z "${MOE_AGENT_LAUNCH_ID:-}" ] && [ -x "${MOE_WORKSPACE_HELPER:-}" ]; then
    "$MOE_WORKSPACE_HELPER" --exec-agent claude -- "$@"
  else
    command claude "$@"
  fi
}

codex() {
  if [ -n "${MOE_AGENT_EVENT_SOCKET:-}" ] && [ -z "${MOE_AGENT_LAUNCH_ID:-}" ] && [ -x "${MOE_WORKSPACE_HELPER:-}" ]; then
    "$MOE_WORKSPACE_HELPER" --exec-agent codex -- "$@"
  else
    command codex "$@"
  fi
}

agy() {
  if [ -n "${MOE_AGENT_EVENT_SOCKET:-}" ] && [ -z "${MOE_AGENT_LAUNCH_ID:-}" ] && [ -x "${MOE_WORKSPACE_HELPER:-}" ]; then
    "$MOE_WORKSPACE_HELPER" --exec-agent antigravity -- "$@"
  else
    command agy "$@"
  fi
}

moe() {
  if [ -x "${MOE_WORKSPACE_HELPER:-}" ]; then
    "$MOE_WORKSPACE_HELPER" --moe "$@"
  else
    printf 'moe: MOE_WORKSPACE_HELPER is not set\n' >&2
    return 127
  fi
}

if [ -n "${MOE_BIN_DIR:-}" ]; then
  case ":${PATH:-}:" in
    *":$MOE_BIN_DIR:"*) ;;
    *) export PATH="$MOE_BIN_DIR${PATH:+:$PATH}" ;;
  esac
fi
)SH";

constexpr std::string_view MOE_PANE_INIT_FISH_CONTENT = R"FISH(
# Self-contained per-pane integration for my-opiniated-editor (fish).
function __moe_prompt_ready --on-event fish_prompt
  printf '\033]7337;moe-prompt-ready\007'
end

function nvim --wraps nvim
  if test -n "$MOE_WORKSPACE_SOCKET"; and test -r "$MOE_NVIM_INTEGRATION"
    for _moe_arg in $argv
      switch $_moe_arg
        case --headless --version --help -h -v
          command nvim $argv
          return $status
      end
    end
    command nvim --cmd "silent! luafile $MOE_NVIM_INTEGRATION" $argv
  else
    command nvim $argv
  end
end

function vim --wraps nvim
  if type -q nvim
    nvim $argv
  else if test -n "$MOE_WORKSPACE_SOCKET"; and test -r "$MOE_VIM_INTEGRATION"
    for _moe_arg in $argv
      switch $_moe_arg
        case --version --help -h -e -s
          command vim $argv
          return $status
      end
    end
    command vim --cmd "silent! source $MOE_VIM_INTEGRATION" $argv
  else
    command vim $argv
  end
end

function claude --wraps claude
  if test -n "$MOE_AGENT_EVENT_SOCKET"; and test -z "$MOE_AGENT_LAUNCH_ID"; and test -x "$MOE_WORKSPACE_HELPER"
    "$MOE_WORKSPACE_HELPER" --exec-agent claude -- $argv
  else
    command claude $argv
  end
end

function codex --wraps codex
  if test -n "$MOE_AGENT_EVENT_SOCKET"; and test -z "$MOE_AGENT_LAUNCH_ID"; and test -x "$MOE_WORKSPACE_HELPER"
    "$MOE_WORKSPACE_HELPER" --exec-agent codex -- $argv
  else
    command codex $argv
  end
end

function agy --wraps agy
  if test -n "$MOE_AGENT_EVENT_SOCKET"; and test -z "$MOE_AGENT_LAUNCH_ID"; and test -x "$MOE_WORKSPACE_HELPER"
    "$MOE_WORKSPACE_HELPER" --exec-agent antigravity -- $argv
  else
    command agy $argv
  end
end

function moe
  if test -x "$MOE_WORKSPACE_HELPER"
    "$MOE_WORKSPACE_HELPER" --moe $argv
  else
    echo "moe: MOE_WORKSPACE_HELPER is not set" >&2
    return 127
  end
end

if test -n "$MOE_BIN_DIR"
  if not contains -- "$MOE_BIN_DIR" $PATH
    set -gx PATH "$MOE_BIN_DIR" $PATH
  end
end
)FISH";

constexpr std::string_view MOE_CLI_WRAPPER_SCRIPT = R"SH(#!/bin/sh
if [ -n "${MOE_WORKSPACE_HELPER:-}" ] && [ -x "${MOE_WORKSPACE_HELPER:-}" ]; then
  exec "$MOE_WORKSPACE_HELPER" --moe "$@"
fi
printf 'moe: MOE_WORKSPACE_HELPER is not set\n' >&2
exit 127
)SH";

std::string shell_single_quote(std::string_view const value) {
  std::string out("'");
  for (char const c : value) {
    if (c == '\'') {
      out.append("'\\''");
    } else {
      out.push_back(c);
    }
  }
  out.push_back('\'');
  return out;
}

}  // namespace

std::optional<EditorIntegrationPaths> ensure_editor_integration_scripts() {
  std::optional<std::filesystem::path> const dir = ensure_shell_integration_dir();
  if (!dir.has_value()) {
    return std::nullopt;
  }
  std::filesystem::path const nvim_path = *dir / "moe_nvim.lua";
  std::filesystem::path const vim_path = *dir / "moe_vim.vim";
  if (!write_integration_file(nvim_path, MOE_NVIM_LUA_CONTENT) ||
      !write_integration_file(vim_path, MOE_VIM_SCRIPT_CONTENT)) {
    return std::nullopt;
  }
  return EditorIntegrationPaths{.nvim_script = nvim_path, .vim_script = vim_path};
}

std::optional<PaneInitScriptPaths> ensure_pane_init_scripts() {
  std::optional<std::filesystem::path> const dir = ensure_shell_integration_dir();
  if (!dir.has_value()) {
    return std::nullopt;
  }
  std::filesystem::path const posix_path = *dir / "pane_init.sh";
  std::filesystem::path const fish_path = *dir / "pane_init.fish";
  std::filesystem::path const bin_dir = *dir / "bin";
  std::error_code bin_error;
  std::filesystem::create_directories(bin_dir, bin_error);
  if (bin_error != std::error_code{} || !is_user_owned_directory(bin_dir)) {
    return std::nullopt;
  }
  static_cast<void>(::chmod(bin_dir.c_str(), INTEGRATION_DIR_MODE));
  std::filesystem::path const moe_wrapper = bin_dir / "moe";
  if (!write_integration_file(posix_path, MOE_PANE_INIT_POSIX_CONTENT) ||
      !write_integration_file(fish_path, MOE_PANE_INIT_FISH_CONTENT) ||
      !write_integration_file(moe_wrapper, MOE_CLI_WRAPPER_SCRIPT)) {
    return std::nullopt;
  }
  static_cast<void>(::chmod(moe_wrapper.c_str(), INTEGRATION_DIR_MODE));
  return PaneInitScriptPaths{
      .posix_script = posix_path,
      .fish_script = fish_path,
      .bin_directory = bin_dir,
  };
}

void cleanup_shell_integration_dir() {
  std::optional<std::filesystem::path> const dir = shell_integration_dir_path();
  if (!dir.has_value() || !is_user_owned_directory(*dir)) {
    return;
  }
  std::error_code error;
  std::filesystem::remove_all(*dir, error);
}

std::vector<std::string> editor_open_file_command(
    std::string_view const editor_executable, std::filesystem::path const& target_path,
    std::optional<int> const line, std::optional<EditorIntegrationPaths> const& scripts) {
  std::vector<std::string> cmd{std::string(editor_executable)};
  if (scripts.has_value()) {
    std::string const base = std::filesystem::path(editor_executable).filename().string();
    if (base == "nvim" && !scripts->nvim_script.empty()) {
      cmd.emplace_back("--cmd");
      cmd.push_back("silent! luafile " + scripts->nvim_script.string());
    } else if ((base == "vim" || base == "gvim") && !scripts->vim_script.empty()) {
      cmd.emplace_back("--cmd");
      cmd.push_back("silent! source " + scripts->vim_script.string());
    }
  }
  if (line.has_value() && *line > 0) {
    cmd.push_back("+" + std::to_string(*line));
  }
  cmd.push_back(target_path.string());
  return cmd;
}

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
  std::optional<PaneInitScriptPaths> const pane_init = ensure_pane_init_scripts();
  if (name == "fish") {
    if (pane_init.has_value()) {
      return {
          shell_path.string(),
          "-i",
          "-C",
          "source " + shell_single_quote(pane_init->fish_script.string()),
      };
    }
    return {shell_path.string(), "-i"};
  }
  if (name == "bash") {
    if (std::optional<std::filesystem::path> const dir = ensure_shell_integration_dir();
        dir.has_value() && pane_init.has_value()) {
      std::filesystem::path const rcfile = *dir / "bashrc";
      std::string const quoted_init = shell_single_quote(pane_init->posix_script.string());
      std::string const bashrc_content =
          "if [ -f \"$HOME/.bashrc\" ]; then source \"$HOME/.bashrc\"; fi\n"
          "if [ -r " +
          quoted_init + " ]; then source " + quoted_init +
          "; fi\n"
          "export -f nvim vim claude codex agy moe 2>/dev/null || true\n"
          "if [[ \"$(declare -p PROMPT_COMMAND 2>/dev/null)\" == \"declare -a\"* ]]; then\n"
          "  PROMPT_COMMAND=(_moe_prompt_ready \"${PROMPT_COMMAND[@]}\")\n"
          "elif [ -n \"${PROMPT_COMMAND:-}\" ]; then\n"
          "  PROMPT_COMMAND=\"_moe_prompt_ready; ${PROMPT_COMMAND#;}\"\n"
          "else\n"
          "  PROMPT_COMMAND=\"_moe_prompt_ready\"\n"
          "fi\n";
      if (write_integration_file(rcfile, bashrc_content)) {
        return {shell_path.string(), "--rcfile", rcfile.string(), "-i"};
      }
    }
    return {shell_path.string(), "-i"};
  }
  if (name == "zsh") {
    if (std::optional<std::filesystem::path> const dir = ensure_shell_integration_dir();
        dir.has_value() && pane_init.has_value()) {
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
        std::string const quoted_init = shell_single_quote(pane_init->posix_script.string());
        std::string const zshrc_content =
            "if [ -n \"${MOE_ORIG_ZDOTDIR:-}\" ]; then\n"
            "  export ZDOTDIR=\"$MOE_ORIG_ZDOTDIR\"\n"
            "else\n"
            "  unset ZDOTDIR\n"
            "fi\n"
            "if [ -f \"${ZDOTDIR:-$HOME}/.zshrc\" ]; then\n"
            "  source \"${ZDOTDIR:-$HOME}/.zshrc\"\n"
            "fi\n"
            "if [ -r " +
            quoted_init + " ]; then source " + quoted_init +
            "; fi\n"
            "autoload -Uz add-zsh-hook 2>/dev/null || true\n"
            "add-zsh-hook precmd _moe_prompt_ready 2>/dev/null || "
            "precmd_functions+=(_moe_prompt_ready)\n";
        if (write_integration_file(zdotdir / ".zshenv", ZSHENV_CONTENT) &&
            write_integration_file(zdotdir / ".zshrc", zshrc_content)) {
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
