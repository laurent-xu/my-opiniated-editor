#include "src/bridge/browser/browser_assets.h"

namespace moe::bridge {
namespace {

constexpr char const* XTERM_VERSION = "6.0.0";
constexpr char const* XTERM_ADDON_FIT_VERSION = "0.11.0";
constexpr char const* XTERM_ADDON_WEBGL_VERSION = "0.19.0";

}  // namespace

std::string browser_html() {
  return std::string(R"HTML(<!doctype html>
<html lang="en">
  <head>
    <meta charset="utf-8">
    <meta name="viewport" content="width=device-width, initial-scale=1">
    <title>my-opiniated-editor</title>
    <link rel="stylesheet" href="https://cdn.jsdelivr.net/npm/@xterm/xterm@)HTML") +
         XTERM_VERSION + R"HTML(/css/xterm.css">
    <link rel="stylesheet" href="/style.css">
  </head>
  <body>
    <main id="workspace">
      <div id="surface">
        <div id="pane-root" aria-label="workspace panes"></div>
        <div id="pane-staging" aria-hidden="true"></div>
        <div id="worktree-overlay-background" aria-hidden="true"></div>
        <div id="terminal" aria-label="workspace terminal"></div>
        <div id="pane-preview-root" aria-label="read-only pane preview"></div>
      </div>
      <footer id="workspace-footer">
        <div id="status" aria-live="polite">connecting</div>
        <button id="shortcut-help" type="button" aria-haspopup="dialog"
          title="Hold Escape and press ?">Keys</button>
        <dialog id="shortcut-reference" aria-label="Keyboard shortcuts">
          <form method="dialog">
            <button type="submit" autofocus>Close</button>
          </form>
          <h2>Hold Esc and press</h2>
          <dl>
            <dt><kbd>W</kbd></dt><dd>Toggle Worktrees</dd>
            <dt><kbd>1</kbd>&ndash;<kbd>9</kbd></dt><dd>Switch to numbered tray</dd>
            <dt><kbd>P</kbd></dt><dd>Switch to previous tray</dd>
            <dt><kbd>V</kbd> / <kbd>H</kbd></dt><dd>Split right / below</dd>
            <dt><kbd>Z</kbd></dt><dd>Maximize or restore pane</dd>
            <dt><kbd>S</kbd></dt><dd>Select panes or switch between move and swap</dd>
            <dt><kbd>[</kbd> / <kbd>]</kbd></dt><dd>Select parent / child group</dd>
            <dt><kbd>=</kbd> / <kbd>-</kbd></dt><dd>Grow / shrink</dd>
            <dt><kbd>E</kbd></dt><dd>Equalize sibling panes</dd>
            <dt><kbd>R</kbd></dt><dd>Rotate pane layout</dd>
            <dt><kbd>M</kbd></dt><dd>Start or cancel move</dd>
            <dt><kbd>X</kbd></dt><dd>Close focused pane</dd>
            <dt><kbd>C</kbd> / <kbd>D</kbd></dt><dd>Clear tray / remove worktree in the picker</dd>
          </dl>
          <h2>In the active pane or picker</h2>
          <dl>
            <dt><kbd>Shift+Arrow</kbd></dt><dd>Focus another pane</dd>
            <dt><kbd>Arrow</kbd></dt><dd>Extend selection, choose move target or side, or navigate picker</dd>
            <dt><kbd>Tab</kbd> / <kbd>Shift+Tab</kbd></dt><dd>Next / previous Worktrees section</dd>
            <dt><kbd>Enter</kbd></dt><dd>Lock target, apply move, or select picker row</dd>
            <dt><kbd>Esc</kbd></dt><dd>Cancel, close picker, or send Escape to the terminal</dd>
          </dl>
        </dialog>
      </footer>
    </main>
    <script src="https://cdn.jsdelivr.net/npm/@xterm/xterm@)HTML" +
         XTERM_VERSION +
         R"HTML(/lib/xterm.js"></script>
    <script src="https://cdn.jsdelivr.net/npm/@xterm/addon-fit@)HTML" +
         XTERM_ADDON_FIT_VERSION + R"HTML(/lib/addon-fit.js"></script>
    <script src="https://cdn.jsdelivr.net/npm/@xterm/addon-webgl@)HTML" +
         XTERM_ADDON_WEBGL_VERSION + R"HTML(/lib/addon-webgl.js"></script>
    <script src="/client.js"></script>
  </body>
</html>
)HTML";
}

}  // namespace moe::bridge
