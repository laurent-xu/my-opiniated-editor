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
      <div id="workspace-body" class="agent-side-pane-open">
        <div id="surface">
          <div id="pane-root" aria-label="workspace panes"></div>
          <div id="pane-staging" aria-hidden="true"></div>
          <div id="worktree-overlay-background" aria-hidden="true"></div>
          <div id="terminal" aria-label="workspace terminal"></div>
        </div>
        <aside id="agent-side-pane" aria-label="Agent queue" aria-hidden="false">
          <header id="agent-side-header">
            <div id="agent-side-title-group">
              <span id="agent-side-title">Agents</span>
              <span id="agent-side-summary"></span>
            </div>
            <div id="agent-side-header-actions">
              <button id="agent-open-picker" type="button" title="Open Recent/Archive picker (Hold Esc + F)">Picker</button>
              <button id="agent-close-side-pane" type="button" title="Close Agent Queue (Hold Esc + Q)">&times;</button>
            </div>
          </header>
          <div id="agent-side-launch-bar" aria-label="Start agent in focused pane">
            <button type="button" class="agent-launch-button" data-provider="codex" title="Hold Esc + O">Codex</button>
            <button type="button" class="agent-launch-button" data-provider="claude" title="Hold Esc + A">Claude</button>
            <button type="button" class="agent-launch-button" data-provider="antigravity" title="Hold Esc + G">Agy</button>
          </div>
          <div id="agent-side-notice" role="status" aria-live="polite" hidden></div>
          <div id="agent-archive-confirm" role="alertdialog" aria-label="Confirm archiving working agent" hidden>
            <span id="agent-archive-confirm-text">Stop working agent and archive?</span>
            <div id="agent-archive-confirm-actions">
              <button id="agent-archive-confirm-yes" type="button">Stop &amp; Archive (Y)</button>
              <button id="agent-archive-confirm-no" type="button">Cancel (N)</button>
            </div>
          </div>
          <div id="agent-queue-list" role="list"></div>
        </aside>
      </div>
      <footer id="workspace-footer">
        <div id="status" aria-live="polite">connecting</div>
        <div id="footer-actions">
          <button id="agent-queue-toggle" type="button" aria-controls="agent-side-pane"
            aria-expanded="true" title="Hold Escape and press Q">Queue</button>
          <button id="shortcut-help" type="button" aria-haspopup="dialog"
            title="Hold Escape and press ?">Keys</button>
        </div>
        <dialog id="shortcut-reference" aria-label="Keyboard shortcuts">
          <form method="dialog">
            <button type="submit" autofocus>Close</button>
          </form>
          <h2>Hold Esc and press</h2>
          <dl>
            <dt><kbd>W</kbd></dt><dd>Toggle Worktrees</dd>
            <dt><kbd>Q</kbd></dt><dd>Toggle Agent Queue side pane</dd>
            <dt><kbd>F</kbd></dt><dd>Toggle Agent Recent / Archive fuzzy picker</dd>
            <dt><kbd>J</kbd> / <kbd>Space</kbd></dt><dd>Acknowledge focused Unread or quick-jump to next agent (working last)</dd>
            <dt><kbd>O</kbd> / <kbd>A</kbd> / <kbd>G</kbd></dt><dd>Start Codex / Claude Code / Antigravity in focused pane</dd>
            <dt><kbd>1</kbd>&ndash;<kbd>9</kbd></dt><dd>Switch to numbered tray</dd>
            <dt><kbd>P</kbd></dt><dd>Switch to previous tray</dd>
            <dt><kbd>V</kbd> / <kbd>H</kbd></dt><dd>Split right / below</dd>
            <dt><kbd>Z</kbd></dt><dd>Maximize or restore pane</dd>
            <dt><kbd>[</kbd> / <kbd>]</kbd></dt><dd>Select parent / child group</dd>
            <dt><kbd>=</kbd> / <kbd>-</kbd></dt><dd>Grow / shrink</dd>
            <dt><kbd>E</kbd></dt><dd>Equalize sibling panes</dd>
            <dt><kbd>R</kbd></dt><dd>Rotate pane layout</dd>
            <dt><kbd>M</kbd></dt><dd>Start or cancel move</dd>
            <dt><kbd>X</kbd></dt><dd>Close focused pane (or archive highlighted agent in Agent Picker)</dd>
            <dt><kbd>S</kbd></dt><dd>Select panes, switch move/swap, or toggle priority in Agent Picker</dd>
            <dt><kbd>Up</kbd> / <kbd>Down</kbd></dt><dd>Move agent priority up / down in Agent Picker</dd>
            <dt><kbd>C</kbd> / <kbd>D</kbd></dt><dd>Clear tray / remove worktree in the picker</dd>
          </dl>
          <h2>In the active pane or picker</h2>
          <dl>
            <dt><kbd>Shift+Arrow</kbd> / Click</dt><dd>Focus another pane</dd>
            <dt><kbd>Arrow</kbd></dt><dd>Extend selection, choose move target or side, or navigate picker</dd>
            <dt><kbd>Tab</kbd> / <kbd>Shift+Tab</kbd></dt><dd>Switch Worktrees sections or Agent Recent / Archive views</dd>
            <dt><kbd>Enter</kbd></dt><dd>Lock target, apply move, or select / resume picker row</dd>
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
