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
          <header id="shortcut-reference-header">
            <div id="shortcut-reference-title-group">
              <h2>Keyboard shortcuts</h2>
              <p id="shortcut-reference-hint">Hold <kbd>Esc</kbd> and press the key for <kbd>Esc+...</kbd> commands.</p>
            </div>
            <form method="dialog">
              <button type="submit" autofocus>Close</button>
            </form>
          </header>
          <div id="shortcut-reference-grid">
            <section class="shortcut-group" aria-labelledby="shortcuts-trays-general">
              <h3 id="shortcuts-trays-general">Trays &amp; General</h3>
              <dl>
                <dt><kbd>Esc+W</kbd></dt><dd>Toggle Worktrees overlay</dd>
                <dt><kbd>Esc+1</kbd>&ndash;<kbd>9</kbd></dt><dd>Switch to numbered tray</dd>
                <dt><kbd>Esc+P</kbd></dt><dd>Switch to previous tray</dd>
                <dt><kbd>Esc+?</kbd></dt><dd>Open keyboard shortcuts</dd>
                <dt><kbd>Esc</kbd></dt><dd>Cancel mode or confirmation, close overlay, or send Escape</dd>
              </dl>
            </section>
            <section class="shortcut-group" aria-labelledby="shortcuts-worktrees">
              <h3 id="shortcuts-worktrees">Worktrees Overlay</h3>
              <dl>
                <dt><kbd>Tab</kbd> / <kbd>Shift+Tab</kbd></dt><dd>Switch Worktrees, Add worktree, and Add repository</dd>
                <dt><kbd>Up</kbd> / <kbd>Down</kbd>, <kbd>Enter</kbd></dt><dd>Navigate picker, open tray, or submit form</dd>
                <dt><kbd>Esc+C</kbd> / <kbd>Esc+D</kbd></dt><dd>Clear live tray / remove worktree from disk and registry</dd>
                <dt><kbd>Y</kbd> / <kbd>N</kbd> / <kbd>Enter</kbd></dt><dd>Confirm (Y) or cancel (N, Enter, Esc) clear or remove</dd>
              </dl>
            </section>
            <section class="shortcut-group" aria-labelledby="shortcuts-panes">
              <h3 id="shortcuts-panes">Panes &amp; Splits</h3>
              <dl>
                <dt><kbd>Shift+Arrow</kbd> / Click</dt><dd>Focus another pane</dd>
                <dt><kbd>Esc+V</kbd> / <kbd>Esc+H</kbd></dt><dd>Split right / below</dd>
                <dt><kbd>Esc+Z</kbd></dt><dd>Maximize or restore pane</dd>
                <dt><kbd>Esc+=</kbd> / <kbd>+</kbd> / <kbd>-</kbd></dt><dd>Grow / shrink pane or selection</dd>
                <dt><kbd>Esc+E</kbd></dt><dd>Equalize sibling panes</dd>
                <dt><kbd>Esc+R</kbd></dt><dd>Rotate pane layout</dd>
                <dt><kbd>Esc+X</kbd></dt><dd>Close pane (<kbd>Enter</kbd> confirms closing last pane)</dd>
              </dl>
            </section>
            <section class="shortcut-group" aria-labelledby="shortcuts-pane-layout">
              <h3 id="shortcuts-pane-layout">Pane Selection &amp; Move</h3>
              <dl>
                <dt><kbd>Esc+S</kbd></dt><dd>Start or cancel pane selection</dd>
                <dt><kbd>Esc+M</kbd></dt><dd>Start or cancel moving pane or selection</dd>
                <dt><kbd>Arrow</kbd></dt><dd>Extend selection, choose target, or pick drop side</dd>
                <dt><kbd>Esc+[</kbd> / <kbd>Esc+]</kbd></dt><dd>Select parent / child group</dd>
                <dt><kbd>Esc+S</kbd></dt><dd>Switch between Move and Swap while moving</dd>
                <dt><kbd>Enter</kbd></dt><dd>Lock target or apply move / swap</dd>
              </dl>
            </section>
            <section class="shortcut-group" aria-labelledby="shortcuts-agents">
              <h3 id="shortcuts-agents">Agents</h3>
              <dl>
                <dt><kbd>Esc+Q</kbd></dt><dd>Toggle Agent Queue side pane</dd>
                <dt><kbd>Esc+F</kbd></dt><dd>Toggle Agent Picker (Recent / Archive)</dd>
                <dt><kbd>Esc+J</kbd> / <kbd>Esc+Space</kbd></dt><dd>Acknowledge focused Unread or jump to next agent (working last)</dd>
                <dt><kbd>Esc+O</kbd></dt><dd>Start Codex in focused pane</dd>
                <dt><kbd>Esc+A</kbd></dt><dd>Start Claude Code in focused pane</dd>
                <dt><kbd>Esc+G</kbd></dt><dd>Start Antigravity (Agy) in focused pane</dd>
              </dl>
            </section>
            <section class="shortcut-group" aria-labelledby="shortcuts-agent-picker">
              <h3 id="shortcuts-agent-picker">Agent Picker</h3>
              <dl>
                <dt><kbd>Tab</kbd> / <kbd>Shift+Tab</kbd></dt><dd>Switch Recent / Archive views</dd>
                <dt><kbd>Up</kbd> / <kbd>Down</kbd>, <kbd>Enter</kbd></dt><dd>Navigate and focus or resume session</dd>
                <dt><kbd>Esc+S</kbd></dt><dd>Toggle priority on highlighted session (Recent)</dd>
                <dt><kbd>Esc+Up</kbd> / <kbd>Esc+Down</kbd></dt><dd>Move agent priority up / down (Recent)</dd>
                <dt><kbd>Esc+X</kbd></dt><dd>Archive highlighted session (Recent)</dd>
                <dt><kbd>Y</kbd> / <kbd>N</kbd></dt><dd>Confirm (Y) or cancel (N, Esc) archiving a working agent</dd>
              </dl>
            </section>
          </div>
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
