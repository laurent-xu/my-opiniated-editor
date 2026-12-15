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
    <main id="workspace" data-moe-clipboard-bridge="v1">
      <div id="workspace-body" class="agent-side-pane-open">
        <aside id="file-search-side-pane" aria-label="File search" aria-hidden="true">
          <header id="file-search-header">
            <div id="file-search-title-group">
              <span id="file-search-title">Files</span>
              <span id="file-search-summary"></span>
            </div>
            <button id="file-search-close" type="button" title="Close File Search (Hold Esc + F)">&times;</button>
          </header>
          <div id="file-search-controls">
            <div class="file-search-row">
              <input id="file-search-folder" type="text" placeholder="Search folder (defaults to tray)"
                spellcheck="false" autocomplete="off">
              <button id="file-search-reset-folder" type="button" tabindex="-1" title="Reset to active tray folder">Tray</button>
            </div>
            <div class="file-search-row">
              <input id="file-search-file-query" type="text" placeholder="File name (fuzzy)..."
                spellcheck="false" autocomplete="off">
              <button id="file-search-file-regex" type="button" tabindex="-1" class="regex-toggle"
                aria-pressed="false" title="Toggle filename Regex mode">.*</button>
            </div>
            <div class="file-search-row">
              <input id="file-search-content-query" type="text" placeholder="File content (literal)..."
                spellcheck="false" autocomplete="off">
              <button id="file-search-content-regex" type="button" tabindex="-1" class="regex-toggle"
                aria-pressed="false" title="Toggle content Regex mode">.*</button>
            </div>
            <div id="file-search-actions">
              <button id="file-search-open-btn" type="button" tabindex="-1" title="Open in Neovim (Enter = tab, Shift+Enter = new pane)">Open</button>
              <button id="file-search-copy-one-btn" type="button" tabindex="-1" title="Copy selected path (Hold Esc + Y)">Copy Path</button>
              <button id="file-search-copy-all-btn" type="button" tabindex="-1" title="Copy all matching paths (Hold Esc + Shift + Y)">Copy All</button>
              <button id="file-search-discuss-btn" type="button" tabindex="-1" title="Quote selected match into a discussion">Discuss</button>
            </div>
          </div>
          <div id="file-search-error" role="alert" hidden></div>
          <div id="file-search-notice" role="status" aria-live="polite" hidden></div>
          <div id="file-search-results" role="list"></div>
          <section id="file-search-preview" aria-label="File preview">
            <div id="file-search-preview-header">Preview</div>
            <div id="file-search-preview-body"></div>
          </section>
        </aside>
        <aside id="ledger-side-pane" aria-label="Idea ledger" aria-hidden="true">
          <header id="ledger-header">
            <div id="ledger-title-group">
              <span id="ledger-title">Ledger</span>
              <span id="ledger-summary"></span>
            </div>
            <div id="ledger-header-actions">
              <button id="ledger-open-picker" type="button" title="Open fuzzy Ledger picker (Hold Esc + Shift + B)">Picker</button>
              <button id="ledger-add-toggle" type="button" title="Log new idea">+ Idea</button>
              <button id="ledger-refresh" type="button" title="Refresh ledger">Sync</button>
              <button id="ledger-close" type="button" title="Close Ledger (Hold Esc + B)">&times;</button>
            </div>
          </header>
          <div id="ledger-notice" role="status" aria-live="polite" hidden></div>
          <form id="ledger-form" hidden>
            <div class="ledger-form-row">
              <input id="ledger-form-title" type="text" placeholder="Idea or feature title..." autocomplete="off">
            </div>
            <div class="ledger-form-row">
              <textarea id="ledger-form-details" rows="3" placeholder="Details, context, acceptance notes (optional)..."></textarea>
            </div>
            <div class="ledger-form-row">
              <select id="ledger-form-repo" aria-label="Repository"></select>
            </div>
            <div class="ledger-form-split">
              <input id="ledger-form-branch" type="text" placeholder="Suggested branch (optional)" spellcheck="false" autocomplete="off">
              <input id="ledger-form-tags" type="text" placeholder="Tags (comma-separated)" spellcheck="false" autocomplete="off">
            </div>
            <div class="ledger-form-row">
              <input id="ledger-form-score" type="number" min="0" max="100" step="1" placeholder="Human priority score (0-100, optional)" autocomplete="off">
            </div>
            <div id="ledger-form-actions">
              <button id="ledger-form-cancel" type="button">Cancel</button>
              <button id="ledger-form-submit" type="submit">Save Idea</button>
            </div>
          </form>
          <div id="ledger-filters">
            <div id="ledger-status-tabs" role="tablist" aria-label="Filter by status">
              <button type="button" class="ledger-filter-btn active" data-status="open">Open</button>
              <button type="button" class="ledger-filter-btn" data-status="in_progress">Active</button>
              <button type="button" class="ledger-filter-btn" data-status="done">Done</button>
              <button type="button" class="ledger-filter-btn" data-status="all">All</button>
            </div>
            <div class="ledger-filter-row">
              <input id="ledger-search-input" type="search" placeholder="Filter ideas..." spellcheck="false" autocomplete="off">
              <button id="ledger-repo-scope" type="button" aria-pressed="false" title="Toggle between all repositories and active tray repository">All Repos</button>
            </div>
            <div class="ledger-filter-row">
              <select id="ledger-sort-select" aria-label="Sort ledger items">
                <option value="priority">Sort: Priority (Avg)</option>
                <option value="human">Sort: Human</option>
                <option value="recent">Sort: Recent</option>
              </select>
            </div>
          </div>
          <div id="ledger-list" role="list"></div>
        </aside>
        <div id="surface">
          <div id="pane-root" aria-label="workspace panes"></div>
          <div id="pane-staging" aria-hidden="true"></div>
          <section id="discussion-panel" tabindex="-1" aria-label="Multi-provider discussion" aria-hidden="true" hidden>
            <header id="discussion-header">
              <div id="discussion-header-main">
                <h2 id="discussion-header-topic">Discussion</h2>
                <div id="discussion-header-meta"></div>
              </div>
              <div id="discussion-header-actions"></div>
            </header>
            <div id="discussion-status-banner" role="status" aria-live="polite" hidden></div>
            <div id="discussion-body"></div>
            <footer id="discussion-composer">
              <div id="discussion-composer-notice" class="disc-dialog-hint disc-inline-error" role="status" aria-live="polite" hidden></div>
              <div id="discussion-composer-chips" hidden></div>
              <form id="discussion-composer-form" autocomplete="off">
                <textarea id="discussion-nudge-input" rows="2" spellcheck="true"
                  placeholder="Nudge Agy + Codex, answer decisions, or steer direction..."></textarea>
                <div id="discussion-composer-right">
                  <button id="discussion-nudge-send" type="submit">Send Nudge</button>
                  <span id="discussion-composer-hint">Enter send &middot; Shift+Enter newline</span>
                </div>
              </form>
            </footer>
          </section>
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
              <button id="agent-open-picker" type="button" title="Open Recent/Archive picker (Hold Esc + A)">Picker</button>
              <button id="agent-close-side-pane" type="button" title="Close Agent Queue (Hold Esc + Q)">&times;</button>
            </div>
          </header>
          <div id="agent-side-launch-bar" aria-label="Start agent or discussion">
            <button type="button" class="agent-launch-button" data-provider="codex" title="Hold Esc + O">Codex</button>
            <button type="button" class="agent-launch-button" data-provider="claude" title="Hold Esc + L">Claude</button>
            <button type="button" class="agent-launch-button" data-provider="antigravity" title="Hold Esc + G">Agy</button>
            <button id="agent-launch-discussion" type="button" class="agent-launch-discussion-btn" title="Start multi-provider discussion (Agy + Codex)">+ Discuss</button>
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
        <div id="host-resources" role="status" aria-label="Host CPU and memory usage" title="Host CPU and memory usage">
          <span class="host-metric" data-metric="cpu">
            <span class="host-metric-label">CPU</span>
            <span id="host-cpu-value" class="host-metric-value">--%</span>
            <span class="host-metric-track" aria-hidden="true"><span id="host-cpu-bar" class="host-metric-bar"></span></span>
          </span>
          <span class="host-metric" data-metric="memory">
            <span class="host-metric-label">MEM</span>
            <span id="host-mem-value" class="host-metric-value">--%</span>
            <span class="host-metric-track" aria-hidden="true"><span id="host-mem-bar" class="host-metric-bar"></span></span>
          </span>
        </div>
        <div id="footer-actions">
          <button id="fit-panes" type="button"
            title="Fit panes to desktop display (Hold Escape and press 0)">Fit</button>
          <button id="file-search-toggle" type="button" aria-controls="file-search-side-pane"
            aria-expanded="false" title="Hold Escape and press F">Files</button>
          <button id="ledger-toggle" type="button" aria-controls="ledger-side-pane"
            aria-expanded="false" title="Hold Escape and press B">Ledger</button>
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
                <dt><kbd>Esc+Y</kbd> / <kbd>Esc+P</kbd></dt><dd>Copy selection / Paste top clipboard entry</dd>
                <dt>Drag / Right-Click</dt><dd>Select text in any pane (even agent TUIs) &amp; Copy / Paste (<kbd>Ctrl+C</kbd> / <kbd>Cmd+C</kbd> copies when selected)</dd>
                <dt><kbd>Esc+T</kbd></dt><dd>Enter Pane Text Selection (see section below)</dd>
                <dt><kbd>Esc+C</kbd></dt><dd>Open Clipboard Manager (Enter paste, Esc+Y promote, Esc+G/O/L/I quote)</dd>
                <dt><kbd>Esc+F</kbd></dt><dd>Toggle File Search side pane (Tab switch file/content, Up/Down browse matches &amp; preview, Enter Neovim tab, Shift+Enter new pane, Esc+Y / Esc+Shift+Y copy path / all, Esc+G/O/L/I quote)</dd>
                <dt><kbd>Esc+B</kbd></dt><dd>Toggle Idea Ledger side pane (log ideas, pick and dispatch to agents or trays)</dd>
                <dt><kbd>Esc+Shift+B</kbd></dt><dd>Open fuzzy Idea Ledger picker (Tab Active/All, Enter dispatch dialog, Esc+O/G/L quick-dispatch, Esc+J jump, Esc+D done, Esc+X archive)</dd>
                <dt><kbd>Esc+?</kbd></dt><dd>Open keyboard shortcuts</dd>
                <dt><kbd>Esc</kbd></dt><dd>Cancel mode or confirmation, close overlay, or send Escape</dd>
              </dl>
            </section>
            <section class="shortcut-group" aria-labelledby="shortcuts-worktrees">
              <h3 id="shortcuts-worktrees">Worktrees Overlay</h3>
              <dl>
                <dt><kbd>Tab</kbd> / <kbd>Shift+Tab</kbd></dt><dd>Switch Worktrees, Add worktree, Add repository, and Repositories</dd>
                <dt><kbd>Up</kbd> / <kbd>Down</kbd>, <kbd>Enter</kbd></dt><dd>Navigate picker, open tray, or submit form</dd>
                <dt><kbd>Esc+C</kbd> / <kbd>Esc+D</kbd></dt><dd>Clear live tray / remove worktree from disk and registry</dd>
                <dt><kbd>Y</kbd> / <kbd>N</kbd> / <kbd>Enter</kbd></dt><dd>Confirm (Y) or cancel (N, Enter, Esc) clear or remove</dd>
              </dl>
            </section>
            <section class="shortcut-group" aria-labelledby="shortcuts-panes">
              <h3 id="shortcuts-panes">Panes &amp; Splits</h3>
              <dl>
                <dt><kbd>Shift+Arrow</kbd> / Click</dt><dd>Focus another pane</dd>
                <dt><kbd>PageUp</kbd> / <kbd>PageDown</kbd></dt><dd>Scroll focused pane half a page up / down</dd>
                <dt><kbd>Esc+V</kbd> / <kbd>Esc+H</kbd></dt><dd>Split right / below</dd>
                <dt><kbd>Esc+Z</kbd></dt><dd>Maximize or restore pane</dd>
                <dt><kbd>Esc+=</kbd> / <kbd>+</kbd> / <kbd>-</kbd></dt><dd>Grow / shrink pane or selection</dd>
                <dt><kbd>Esc+E</kbd></dt><dd>Equalize sibling panes</dd>
                <dt><kbd>Esc+R</kbd></dt><dd>Rotate pane layout</dd>
                <dt><kbd>Esc+0</kbd></dt><dd>Fit visible panes to desktop display</dd>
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
            <section class="shortcut-group" aria-labelledby="shortcuts-text-selection">
              <h3 id="shortcuts-text-selection">Pane Text Selection (Esc+T)</h3>
              <dl>
                <dt><kbd>hjkl</kbd> / <kbd>Arrows</kbd>, <kbd>w</kbd>/<kbd>b</kbd>/<kbd>e</kbd></dt><dd>Move cursor across pane and scrollback (<kbd>0</kbd>/<kbd>^</kbd>/<kbd>$</kbd>, <kbd>gg</kbd>/<kbd>G</kbd>, <kbd>PageUp</kbd>/<kbd>PageDown</kbd>, <kbd>Ctrl+U</kbd>/<kbd>D</kbd>)</dd>
                <dt><kbd>v</kbd> / <kbd>V</kbd> / <kbd>Ctrl+V</kbd></dt><dd>Anchor charwise / linewise / block selection (repeat unanchors; <kbd>o</kbd> swaps ends)</dd>
                <dt><kbd>/</kbd>, <kbd>n</kbd> / <kbd>N</kbd></dt><dd>Search pane buffer (multiline via <kbd>Shift+Enter</kbd> or paste; <kbd>Up</kbd>/<kbd>Down</kbd> history; <kbd>Esc+P</kbd> / <kbd>Ctrl+V</kbd> paste)</dd>
                <dt><kbd>Esc+E</kbd></dt><dd>Edit <kbd>/</kbd> search query in Neovim/Vim (<kbd>:wq</kbd> apply, <kbd>:cq</kbd> cancel)</dd>
                <dt><kbd>Esc+R</kbd></dt><dd>Fuzzy-search <kbd>/</kbd> history with fzf (<kbd>Enter</kbd> jump to match)</dd>
                <dt><kbd>Esc+Y</kbd></dt><dd>Copy selection and exit text selection</dd>
                <dt><kbd>Esc+G</kbd>/<kbd>O</kbd>/<kbd>L</kbd>/<kbd>I</kbd></dt><dd>Quote selection into new or existing agent (<kbd>+Shift</kbd> picks tray)</dd>
                <dt><kbd>Esc</kbd></dt><dd>Cancel <kbd>/</kbd> search or exit text selection</dd>
              </dl>
            </section>
            <section class="shortcut-group" aria-labelledby="shortcuts-agents">
              <h3 id="shortcuts-agents">Agents</h3>
              <dl>
                <dt><kbd>Esc+Q</kbd></dt><dd>Toggle Agent Queue side pane</dd>
                <dt><kbd>Esc+A</kbd></dt><dd>Toggle Agent Picker (Recent / Archive)</dd>
                <dt><kbd>Esc+J</kbd></dt><dd>Acknowledge focused Unread or jump to next agent (working last)</dd>
                <dt><kbd>Esc+O</kbd></dt><dd>Start Codex in focused pane (or quote active selection / file match)</dd>
                <dt><kbd>Esc+G</kbd></dt><dd>Start Antigravity (Agy) in focused pane (or quote active selection / file match)</dd>
                <dt><kbd>Esc+L</kbd></dt><dd>Start Claude Code in focused pane (or quote active selection / file match)</dd>
                <dt><kbd>Esc+Shift+O</kbd>/<kbd>G</kbd>/<kbd>L</kbd></dt><dd>Pick a tray first, then launch or quote into Codex / Agy / Claude</dd>
                <dt><kbd>Esc+I</kbd></dt><dd>Pick an existing agent session and quote active selection, file match, or clipboard entry into it</dd>
              </dl>
            </section>
            <section class="shortcut-group" aria-labelledby="shortcuts-agent-picker">
              <h3 id="shortcuts-agent-picker">Agent Picker</h3>
              <dl>
                <dt><kbd>Tab</kbd></dt><dd>Switch Recent / Archive views</dd>
                <dt><kbd>Up</kbd> / <kbd>Down</kbd>, <kbd>Enter</kbd></dt><dd>Navigate and focus or resume session</dd>
                <dt><kbd>Esc+S</kbd></dt><dd>Toggle priority on highlighted session (Recent)</dd>
                <dt><kbd>Esc+Up</kbd> / <kbd>Esc+Down</kbd></dt><dd>Move agent priority up / down (Recent)</dd>
                <dt><kbd>Esc+X</kbd></dt><dd>Archive highlighted session (Recent)</dd>
                <dt><kbd>Y</kbd> / <kbd>N</kbd></dt><dd>Confirm (Y) or cancel (N, Esc) archiving a working agent</dd>
              </dl>
            </section>
          </div>
        </dialog>
        <dialog id="agent-prompt-composer" aria-label="Compose quoted agent prompt">
          <header id="agent-composer-header">
            <div id="agent-composer-title-group">
              <h2>Ask Agent</h2>
              <span id="agent-composer-target"></span>
            </div>
            <div id="agent-composer-providers" role="radiogroup" aria-label="Agent provider">
              <button type="button" class="composer-provider-pill" data-provider="claude" title="Alt+1">Claude</button>
              <button type="button" class="composer-provider-pill" data-provider="codex" title="Alt+2">Codex</button>
              <button type="button" class="composer-provider-pill" data-provider="antigravity" title="Alt+3">Agy</button>
            </div>
          </header>
          <div id="agent-composer-meta"></div>
          <textarea id="agent-prompt-input" rows="12" spellcheck="true"
            placeholder="Type your question or instruction..."></textarea>
          <footer id="agent-composer-footer">
            <span id="agent-composer-hint"><kbd>Ctrl+Enter</kbd> send &middot; <kbd>Alt+1/2/3</kbd> provider &middot; <kbd>Esc</kbd> cancel</span>
            <div id="agent-composer-actions">
              <button id="agent-composer-cancel" type="button">Cancel</button>
              <button id="agent-composer-paste-only" type="button" hidden>Paste Only</button>
              <button id="agent-composer-send" type="button">Send to Agent</button>
            </div>
          </footer>
        </dialog>
        <dialog id="ledger-dispatch-dialog" aria-label="Dispatch ledger item">
          <header id="ledger-dispatch-header">
            <div id="ledger-dispatch-title-group">
              <h2>Send to Agent</h2>
              <span id="ledger-dispatch-item-label"></span>
            </div>
            <div id="ledger-dispatch-modes" role="radiogroup" aria-label="Dispatch mode">
              <button type="button" class="ledger-mode-pill active" data-mode="single">Single Agent</button>
              <button type="button" class="ledger-mode-pill" data-mode="discussion">Multi-Agent Discussion</button>
            </div>
          </header>
          <div id="ledger-dispatch-discussion-note" hidden>Starts a Synthesis discussion (Agy manager; Agy + Codex contributors) in the selected tray workspace (Git or Non-Git).</div>
          <div class="ledger-dispatch-section" id="ledger-dispatch-provider-section">
            <span class="ledger-dispatch-label">Provider</span>
            <div id="ledger-dispatch-providers" role="radiogroup" aria-label="Agent provider">
              <button type="button" class="ledger-provider-pill active" data-provider="codex">Codex</button>
              <button type="button" class="ledger-provider-pill" data-provider="antigravity">Agy</button>
              <button type="button" class="ledger-provider-pill" data-provider="claude">Claude</button>
              <button type="button" class="ledger-provider-pill" data-provider="zsh">Zsh</button>
            </div>
          </div>
          <div class="ledger-dispatch-section">
            <span class="ledger-dispatch-label">Destination Tray</span>
            <div id="ledger-dispatch-tray-modes" role="radiogroup" aria-label="Destination tray mode">
              <button type="button" class="ledger-tray-mode-pill active" data-tray-mode="new">New Worktree Tray</button>
              <button type="button" class="ledger-tray-mode-pill" data-tray-mode="existing">Existing Tray</button>
            </div>
            <div id="ledger-dispatch-new-tray-fields">
              <select id="ledger-dispatch-repo" aria-label="Repository"></select>
              <input id="ledger-dispatch-branch" type="text" placeholder="feat/branch-name" spellcheck="false" autocomplete="off">
            </div>
            <div id="ledger-dispatch-existing-tray-fields" hidden>
              <select id="ledger-dispatch-tray-select" aria-label="Existing tray"></select>
            </div>
          </div>
          <div class="ledger-dispatch-section">
            <label class="ledger-dispatch-label" for="ledger-dispatch-prompt">Initial Prompt</label>
            <textarea id="ledger-dispatch-prompt" rows="8" spellcheck="true"></textarea>
          </div>
          <footer id="ledger-dispatch-footer">
            <span id="ledger-dispatch-hint"><kbd>Ctrl+Enter</kbd> launch &middot; <kbd>Esc</kbd> cancel</span>
            <div id="ledger-dispatch-actions">
              <button id="ledger-dispatch-cancel" type="button">Cancel</button>
              <button id="ledger-dispatch-launch" type="button">Create Tray &amp; Launch</button>
            </div>
          </footer>
        </dialog>
        <dialog id="discussion-create-dialog" aria-label="Start multi-provider discussion">
          <header class="disc-dialog-header">
            <h2>New Multi-Provider Discussion</h2>
          </header>
          <div class="disc-dialog-field">
            <label class="disc-dialog-label" for="discussion-create-topic">Topic / Goal</label>
            <textarea id="discussion-create-topic" rows="4" spellcheck="true"
              placeholder="What should the agents design, critique, and converge on?"></textarea>
          </div>
          <div class="disc-dialog-field">
            <label class="disc-dialog-label" for="discussion-create-workspace">Workspace Directory</label>
            <input id="discussion-create-workspace" type="text" spellcheck="false" autocomplete="off"
              placeholder="/absolute/path/to/project">
            <span id="discussion-create-workspace-hint" class="disc-dialog-hint"></span>
          </div>
          <div class="disc-dialog-field">
            <span class="disc-dialog-label">Mode</span>
            <div id="discussion-create-mode" role="radiogroup" aria-label="Discussion mode"></div>
            <span id="discussion-create-mode-hint" class="disc-dialog-hint"></span>
          </div>
          <div id="discussion-create-synthesis-fields" class="disc-dialog-field">
            <div class="disc-dialog-field">
              <span class="disc-dialog-label">Manager (Synthesizer)</span>
              <div id="discussion-create-manager" role="radiogroup" aria-label="Synthesis manager provider"></div>
            </div>
            <div class="disc-dialog-field">
              <span class="disc-dialog-label">Contributors (Parallel Initial Drafts)</span>
              <div id="discussion-create-contributors" role="group" aria-label="Synthesis contributor providers"></div>
              <span id="discussion-create-contributors-error" class="disc-dialog-hint disc-inline-error" role="status" aria-live="polite" hidden></span>
            </div>
          </div>
          <div id="discussion-create-iterative-fields" class="disc-dialog-field" hidden>
            <span class="disc-dialog-label">Participants</span>
            <div id="discussion-create-participants" role="radiogroup" aria-label="Discussion participants"></div>
          </div>
          <div class="disc-dialog-field">
            <label class="disc-checkbox-row" for="discussion-create-autopilot">
              <input id="discussion-create-autopilot" type="checkbox" checked>
              <span><strong>Autopilot</strong> &mdash; auto-implement uncontested briefs, auto-review diffs, and auto-deliver findings (up to 4 passes)</span>
            </label>
            <div id="discussion-create-implementer-wrap" class="disc-dialog-sub-field">
              <span class="disc-dialog-label">Implementer</span>
              <div id="discussion-create-implementer" role="radiogroup" aria-label="Autopilot implementer provider"></div>
            </div>
          </div>
          <footer class="disc-dialog-footer">
            <span class="disc-dialog-hint"><kbd>Ctrl+Enter</kbd> start &middot; <kbd>Esc</kbd> cancel</span>
            <div class="disc-dialog-actions">
              <button id="discussion-create-cancel" type="button">Cancel</button>
              <button id="discussion-create-submit" type="button" class="disc-action-primary">Start Discussion</button>
            </div>
          </footer>
        </dialog>
        <dialog id="discussion-handoff-dialog" aria-label="Hand off discussion to implementer">
          <header class="disc-dialog-header">
            <h2>Hand Off to Implementer</h2>
            <span id="discussion-handoff-topic" class="disc-dialog-sub"></span>
          </header>
          <div id="discussion-handoff-workspace" class="disc-dialog-banner"></div>
          <div id="discussion-handoff-stale" class="disc-dialog-banner disc-banner-warn" hidden>
            <span id="discussion-handoff-stale-text">Discussion summary updated since this preview opened.</span>
            <button id="discussion-handoff-refresh" type="button" class="disc-action-btn">Refresh Preview</button>
          </div>
          <div class="disc-dialog-field">
            <span class="disc-dialog-label">Implementer (Discussion Provider)</span>
            <div id="discussion-handoff-providers" role="radiogroup" aria-label="Implementer provider"></div>
          </div>
          <label id="discussion-handoff-replace-wrap" class="disc-checkbox-row" hidden>
            <input id="discussion-handoff-replace" type="checkbox">
            <span id="discussion-handoff-replace-text">Replace existing live implementer session</span>
          </label>
          <div class="disc-dialog-field">
            <label class="disc-dialog-label" for="discussion-handoff-prompt">Editable Handoff Prompt Preview</label>
            <textarea id="discussion-handoff-prompt" rows="12" spellcheck="true"></textarea>
            <span class="disc-dialog-hint">Edits customize the implementer prompt without modifying the agreed brief.</span>
            <span id="discussion-handoff-error" class="disc-dialog-hint disc-inline-error" role="status" aria-live="polite" hidden></span>
          </div>
          <footer class="disc-dialog-footer">
            <span class="disc-dialog-hint"><kbd>Ctrl+Enter</kbd> launch &middot; <kbd>Esc</kbd> cancel</span>
            <div class="disc-dialog-actions">
              <button id="discussion-handoff-cancel" type="button">Cancel</button>
              <button id="discussion-handoff-submit" type="button" class="disc-action-primary">Launch Implementer</button>
            </div>
          </footer>
        </dialog>
      </footer>
      <div id="pane-selection-toolbar" role="toolbar" aria-label="Selection actions" hidden>
        <button id="pane-selection-copy-btn" type="button" title="Copy selection (Ctrl+C / Cmd+C / Esc+Y)">Copy</button>
      </div>
      <div id="pane-context-menu" role="menu" aria-label="Pane actions" hidden>
        <button id="pane-context-copy" type="button" role="menuitem"><span>Copy</span><kbd id="pane-context-copy-hint"></kbd></button>
        <button id="pane-context-paste" type="button" role="menuitem"><span>Paste</span><kbd>Esc+P</kbd></button>
        <button id="pane-context-select-all" type="button" role="menuitem"><span>Select All</span></button>
      </div>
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
