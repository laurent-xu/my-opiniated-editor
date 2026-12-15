#include "src/bridge/browser/browser_assets.h"

namespace moe::bridge {
namespace {

constexpr char const* XTERM_VERSION = "6.0.0";
constexpr char const* XTERM_ADDON_FIT_VERSION = "0.11.0";

}  // namespace

std::string mobile_html() {
  return std::string(R"HTML(<!doctype html>
<html lang="en">
  <head>
    <meta charset="utf-8">
    <meta name="viewport" content="width=device-width, initial-scale=1, maximum-scale=1, user-scalable=no, viewport-fit=cover">
    <meta name="apple-mobile-web-app-capable" content="yes">
    <meta name="apple-mobile-web-app-status-bar-style" content="black-translucent">
    <meta name="apple-mobile-web-app-title" content="MOE">
    <meta name="theme-color" content="#0b1110">
    <title>MOE Mobile</title>
    <link rel="manifest" href="/m/manifest.webmanifest">
    <link rel="apple-touch-icon" href="/m/apple-touch-icon.png">
    <link rel="stylesheet" href="https://cdn.jsdelivr.net/npm/@xterm/xterm@)HTML") +
         XTERM_VERSION + R"HTML(/css/xterm.css">
    <link rel="stylesheet" href="/m/app.css">
  </head>
  <body>
    <div id="mobile-app">
      <header id="mobile-header">
        <button id="mobile-queue-btn" type="button" class="hdr-btn hdr-queue" aria-label="Open agent queue">
          <span class="hdr-queue-label">Agents</span>
          <span id="mobile-queue-badges" class="hdr-badges"></span>
        </button>
        <button id="mobile-active-btn" type="button" class="hdr-active" aria-label="Active session">
          <span id="mobile-active-title" class="hdr-active-title">No agent selected</span>
          <span id="mobile-active-sub" class="hdr-active-sub">connecting</span>
        </button>
        <div class="hdr-actions">
          <button id="mobile-fit-btn" type="button" class="hdr-btn" aria-label="Fit terminal to mobile display" title="Resize pane to mobile display" disabled>Fit</button>
          <button id="mobile-notify-btn" type="button" class="hdr-btn hdr-icon" aria-label="Notifications" title="Notifications">&#128276;</button>
          <button id="mobile-new-btn" type="button" class="hdr-btn hdr-primary" aria-label="New agent" title="New agent">+ New</button>
        </div>
      </header>

      <div id="mobile-host-bar" role="status" aria-label="Host CPU and memory usage">
        <span class="host-bar-title">Host</span>
        <div class="host-bar-metrics">
          <span class="mobile-host-metric" data-metric="cpu">
            <span class="mobile-host-label">CPU</span>
            <span id="mobile-host-cpu-value" class="mobile-host-value">--%</span>
            <span class="mobile-host-track" aria-hidden="true"><span id="mobile-host-cpu-bar" class="mobile-host-bar-fill"></span></span>
          </span>
          <span class="mobile-host-metric" data-metric="memory">
            <span class="mobile-host-label">MEM</span>
            <span id="mobile-host-mem-value" class="mobile-host-value">--%</span>
            <span class="mobile-host-track" aria-hidden="true"><span id="mobile-host-mem-bar" class="mobile-host-bar-fill"></span></span>
          </span>
        </div>
      </div>

      <div id="mobile-notice-bar" role="status" aria-live="polite" hidden></div>

      <main id="mobile-stage">
        <div id="mobile-terminal-slot" aria-label="Agent terminal"></div>
        <section id="mobile-discussion-view" class="mobile-discussion-view" aria-label="Multi-provider discussion" hidden>
          <div id="mobile-discussion-bar" class="mobile-discussion-bar"></div>
          <div id="mobile-discussion-banner" class="mobile-discussion-banner" hidden></div>
          <div id="mobile-discussion-body" class="mobile-discussion-body"></div>
        </section>
        <div id="mobile-selection-handles" aria-hidden="true" hidden>
          <div id="mobile-selection-handle-start" class="mobile-sel-handle mobile-sel-handle-start" data-handle="start"></div>
          <div id="mobile-selection-handle-end" class="mobile-sel-handle mobile-sel-handle-end" data-handle="end"></div>
        </div>
        <div id="mobile-selection-bar" role="toolbar" aria-label="Selection actions" hidden>
          <button id="mobile-sel-copy-btn" type="button" class="sel-btn sel-btn-primary">Copy</button>
          <button id="mobile-sel-line-btn" type="button" class="sel-btn">Line</button>
          <button id="mobile-sel-clear-btn" type="button" class="sel-btn" aria-label="Clear selection">&times;</button>
        </div>
        <button id="mobile-scroll-bottom-btn" type="button" class="scroll-bottom-btn" aria-label="Jump to bottom" hidden>&#8595; Bottom</button>
        <div id="mobile-pane-staging" aria-hidden="true"></div>
        <div id="mobile-empty-stage">
          <div class="empty-card">
            <h2>MOE Mobile</h2>
            <p id="mobile-empty-copy">Choose an agent from the queue or start a new one in any tray.</p>
            <div class="empty-actions">
              <button id="mobile-empty-queue-btn" type="button" class="btn-secondary">Open Queue</button>
              <button id="mobile-empty-new-btn" type="button" class="btn-primary">+ New Agent</button>
            </div>
          </div>
        </div>
      </main>

      <section id="mobile-controls" aria-label="Agent controls">
        <div id="mobile-keybar" role="toolbar" aria-label="Terminal keys">
          <button type="button" class="key-btn" data-key="up" aria-label="Up arrow">&#8593;</button>
          <button type="button" class="key-btn" data-key="down" aria-label="Down arrow">&#8595;</button>
          <button type="button" class="key-btn" data-key="left" aria-label="Left arrow">&#8592;</button>
          <button type="button" class="key-btn" data-key="right" aria-label="Right arrow">&#8594;</button>
          <button type="button" class="key-btn key-wide" data-key="enter">Enter</button>
          <button type="button" class="key-btn" data-key="tab">Tab</button>
          <button type="button" class="key-btn" data-key="esc">Esc</button>
          <button type="button" class="key-btn key-danger" data-key="ctrlc">^C</button>
          <button type="button" class="key-btn" data-key="ctrlo" aria-label="Ctrl+O">^O</button>
          <button type="button" class="key-btn" data-key="ctrlr" aria-label="Ctrl+R">^R</button>
          <button type="button" id="mobile-select-mode-btn" class="key-btn key-toggle" aria-pressed="false" title="Toggle touch drag text selection">Select</button>
          <button type="button" id="mobile-kbd-mode-btn" class="key-btn key-toggle" aria-pressed="false" title="Toggle direct terminal typing">Raw</button>
        </div>

        <div id="mobile-discussion-chips" class="mobile-discussion-chips" hidden></div>
        <form id="mobile-compose-form" autocomplete="off">
          <textarea id="mobile-compose-input" rows="1" placeholder="Message agent..." enterkeyhint="send"></textarea>
          <button id="mobile-compose-send" type="submit" class="send-btn" aria-label="Send message">Send</button>
        </form>
      </section>

      <section id="mobile-queue-sheet" class="sheet" aria-label="Agents, panes, and trays" hidden>
        <div class="sheet-header">
          <div>
            <h2>Agents &amp; Trays</h2>
            <p id="mobile-queue-summary" class="sheet-sub">0 active</p>
          </div>
          <div class="sheet-header-actions">
            <button id="mobile-reload-btn" type="button" class="btn-ghost btn-sm" title="Reload app">Reload</button>
            <button id="mobile-queue-new-btn" type="button" class="btn-primary btn-sm">+ New</button>
            <button id="mobile-queue-close-btn" type="button" class="btn-ghost btn-sm">Done</button>
          </div>
        </div>
        <div id="mobile-queue-host-bar" class="mobile-queue-host-bar" aria-label="Host CPU and memory usage">Host &middot; CPU --% &middot; MEM --%</div>
        <div id="mobile-queue-tabs" class="sheet-tabs" role="tablist" aria-label="List view">
          <button id="mobile-tab-agents" type="button" class="seg-btn active" role="tab" aria-selected="true" data-tab="agents">Agents</button>
          <button id="mobile-tab-panes" type="button" class="seg-btn" role="tab" aria-selected="false" data-tab="panes">Panes</button>
          <button id="mobile-tab-trays" type="button" class="seg-btn" role="tab" aria-selected="false" data-tab="trays">Trays</button>
          <button id="mobile-tab-ledger" type="button" class="seg-btn" role="tab" aria-selected="false" data-tab="ledger">Ledger</button>
        </div>
        <div id="mobile-archive-confirm" class="confirm-banner" hidden>
          <span id="mobile-archive-confirm-text">Stop working agent and archive?</span>
          <div class="confirm-actions">
            <button id="mobile-archive-yes" type="button" class="btn-danger btn-sm">Stop &amp; Archive</button>
            <button id="mobile-archive-no" type="button" class="btn-ghost btn-sm">Cancel</button>
          </div>
        </div>
        <div id="mobile-tray-progress" class="progress-banner" hidden>
          <span id="mobile-tray-progress-text">Creating worktree...</span>
        </div>
        <div id="mobile-tray-confirm" class="confirm-banner" hidden>
          <span id="mobile-tray-confirm-text">Delete worktree?</span>
          <div class="confirm-actions">
            <button id="mobile-tray-confirm-yes" type="button" class="btn-danger btn-sm">Delete</button>
            <button id="mobile-tray-confirm-no" type="button" class="btn-ghost btn-sm">Cancel</button>
          </div>
        </div>
        <div id="mobile-trays-controls" class="trays-controls" hidden>
          <div class="trays-toolbar">
            <input id="mobile-trays-filter" type="search" class="text-input" placeholder="Filter trays or worktrees..." autocomplete="off">
            <button id="mobile-repo-nicknames-toggle" type="button" class="btn-secondary btn-sm">Nicknames</button>
            <button id="mobile-tray-create-toggle" type="button" class="btn-primary btn-sm">+ New Tray</button>
          </div>
          <div id="mobile-repo-nicknames-panel" class="tray-create-panel" hidden>
            <p class="sheet-sub">Give repositories short nicknames shown as nickname:branch.</p>
            <div id="mobile-repo-nicknames-list" class="repo-nicknames-list"></div>
            <p id="mobile-repo-nicknames-empty" class="notify-help" hidden>No registered repositories yet. Add a repository from desktop (Esc+W -&gt; Add repository).</p>
          </div>
          <div id="mobile-tray-create-panel" class="tray-create-panel" hidden>
            <div class="field-group">
              <label class="field-label" for="mobile-tray-create-repo">Repository</label>
              <select id="mobile-tray-create-repo" class="text-input"></select>
            </div>
            <div class="field-group">
              <label class="field-label" for="mobile-tray-create-branch">Branch</label>
              <input id="mobile-tray-create-branch" type="text" class="text-input" placeholder="feat/my-branch" autocomplete="off" autocapitalize="off" autocorrect="off" spellcheck="false">
              <p id="mobile-tray-create-preview" class="sheet-sub" hidden></p>
            </div>
            <p id="mobile-tray-create-empty" class="notify-help" hidden>No registered repositories yet. Add a repository from desktop (Esc+W -&gt; Add repository).</p>
            <div class="tray-create-actions">
              <button id="mobile-tray-create-cancel" type="button" class="btn-ghost btn-sm">Cancel</button>
              <button id="mobile-tray-create-submit" type="button" class="btn-primary btn-sm">Create Worktree</button>
            </div>
          </div>
        </div>
        <div id="mobile-ledger-controls" class="trays-controls" hidden>
          <div class="trays-toolbar">
            <div id="mobile-ledger-status-tabs" class="ledger-status-pills" role="tablist" aria-label="Ledger status filter">
              <button type="button" class="seg-btn active" data-ledger-status="open">Open</button>
              <button type="button" class="seg-btn" data-ledger-status="in_progress">Active</button>
              <button type="button" class="seg-btn" data-ledger-status="done">Done</button>
              <button type="button" class="seg-btn" data-ledger-status="all">All</button>
            </div>
            <button id="mobile-ledger-add-toggle" type="button" class="btn-primary btn-sm">+ Idea</button>
          </div>
          <div id="mobile-ledger-add-panel" class="tray-create-panel" hidden>
            <div class="field-group">
              <label class="field-label" for="mobile-ledger-add-title">Title</label>
              <input id="mobile-ledger-add-title" type="text" class="text-input" placeholder="Feature or task idea..." autocomplete="off">
            </div>
            <div class="field-group">
              <label class="field-label" for="mobile-ledger-add-details">Details (optional)</label>
              <textarea id="mobile-ledger-add-details" rows="2" class="text-input" placeholder="Context, files, acceptance notes..."></textarea>
            </div>
            <div class="field-group">
              <label class="field-label" for="mobile-ledger-add-repo">Repository</label>
              <select id="mobile-ledger-add-repo" class="text-input"></select>
            </div>
            <div class="field-group">
              <label class="field-label" for="mobile-ledger-add-branch">Suggested branch (optional)</label>
              <input id="mobile-ledger-add-branch" type="text" class="text-input" placeholder="feat/my-idea" autocomplete="off" autocapitalize="off" autocorrect="off" spellcheck="false">
            </div>
            <div class="field-group">
              <label class="field-label" for="mobile-ledger-add-score">Priority score (0-100, optional)</label>
              <input id="mobile-ledger-add-score" type="number" min="0" max="100" step="1" inputmode="numeric" class="text-input" placeholder="Optional 0-100" autocomplete="off">
            </div>
            <div class="tray-create-actions">
              <button id="mobile-ledger-add-cancel" type="button" class="btn-ghost btn-sm">Cancel</button>
              <button id="mobile-ledger-add-submit" type="button" class="btn-primary btn-sm">Save Idea</button>
            </div>
          </div>
        </div>
        <div id="mobile-queue-list" class="sheet-body" role="list"></div>
      </section>

      <section id="mobile-new-sheet" class="sheet" aria-label="Start new session" hidden>
        <div class="sheet-header">
          <div>
            <h2>Start New</h2>
            <p class="sheet-sub">Choose agent or shell and tray</p>
          </div>
          <button id="mobile-new-close-btn" type="button" class="btn-ghost btn-sm">Close</button>
        </div>
        <div class="sheet-body new-agent-body">
          <div id="mobile-new-ledger-banner" class="ledger-dispatch-banner" hidden>
            <span id="mobile-new-ledger-text"></span>
            <button id="mobile-new-ledger-clear" type="button" class="btn-ghost btn-sm">Detach</button>
          </div>
          <div class="field-group">
            <label class="field-label">Type</label>
            <div id="mobile-provider-picker" class="segmented segmented-5" role="radiogroup" aria-label="Session type">
              <button type="button" class="seg-btn active" data-provider="codex">Codex</button>
              <button type="button" class="seg-btn" data-provider="claude">Claude</button>
              <button type="button" class="seg-btn" data-provider="antigravity">Agy</button>
              <button type="button" class="seg-btn" data-provider="zsh">Zsh</button>
              <button type="button" class="seg-btn" data-provider="discussion">Discuss</button>
            </div>
          </div>
          <div id="mobile-discussion-fields" class="field-group" hidden>
            <label class="field-label" for="mobile-discussion-workspace">Workspace Directory</label>
            <input id="mobile-discussion-workspace" type="text" class="text-input" placeholder="/absolute/path/to/project" autocomplete="off" autocapitalize="off" autocorrect="off" spellcheck="false">
            <p id="mobile-discussion-workspace-hint" class="sheet-sub"></p>
            <label class="field-label">Mode</label>
            <div id="mobile-discussion-mode" class="segmented segmented-2" role="radiogroup" aria-label="Discussion mode">
              <button type="button" class="seg-btn active" data-disc-mode="synthesis">Synthesis</button>
              <button type="button" class="seg-btn" data-disc-mode="iterative">Back-and-forth</button>
            </div>
            <div id="mobile-discussion-synthesis-fields" class="field-sub-group">
              <label class="field-label">Manager (Synthesizer)</label>
              <div id="mobile-discussion-manager" class="segmented segmented-3" role="radiogroup" aria-label="Synthesis manager provider">
                <button type="button" class="seg-btn active" data-disc-manager="antigravity">Agy</button>
                <button type="button" class="seg-btn" data-disc-manager="codex">Codex</button>
                <button type="button" class="seg-btn" data-disc-manager="claude">Claude</button>
              </div>
              <label class="field-label">Contributors</label>
              <div id="mobile-discussion-contributors" class="segmented segmented-3" role="group" aria-label="Synthesis contributor providers">
                <button type="button" class="seg-btn active" data-disc-contributor="antigravity" aria-pressed="true">Agy</button>
                <button type="button" class="seg-btn active" data-disc-contributor="codex" aria-pressed="true">Codex</button>
                <button type="button" class="seg-btn" data-disc-contributor="claude" aria-pressed="false">Claude</button>
              </div>
              <p id="mobile-discussion-contributors-error" class="sheet-sub mobile-inline-error" hidden></p>
            </div>
            <div id="mobile-discussion-iterative-fields" class="field-sub-group" hidden>
              <label class="field-label">Participants</label>
              <div id="mobile-discussion-participants" class="segmented segmented-2" role="radiogroup" aria-label="Discussion participants">
                <button type="button" class="seg-btn active" data-participants="antigravity,codex">Agy + Codex</button>
                <button type="button" class="seg-btn" data-participants="codex,antigravity">Codex + Agy</button>
                <button type="button" class="seg-btn" data-participants="antigravity,claude">Agy + Claude</button>
                <button type="button" class="seg-btn" data-participants="codex,claude">Codex + Claude</button>
              </div>
            </div>
            <div class="field-sub-group">
              <label class="mobile-checkbox-row" for="mobile-discussion-autopilot">
                <input id="mobile-discussion-autopilot" type="checkbox" checked>
                <span><strong>Autopilot</strong> &mdash; auto-implement &amp; auto-review (up to 4 passes)</span>
              </label>
              <div id="mobile-discussion-implementer-wrap" class="field-sub-group">
                <label class="field-label">Implementer</label>
                <div id="mobile-discussion-implementer" class="segmented segmented-3" role="radiogroup" aria-label="Autopilot implementer provider"></div>
              </div>
            </div>
          </div>
          <div id="mobile-tray-field-group" class="field-group">
            <label class="field-label">Tray / Worktree</label>
            <div id="mobile-tray-mode-picker" class="segmented segmented-2" role="radiogroup" aria-label="Tray selection mode">
              <button type="button" class="seg-btn active" data-tray-mode="existing">Existing Tray</button>
              <button type="button" class="seg-btn" data-tray-mode="new">+ New Worktree</button>
            </div>
            <div id="mobile-existing-tray-fields" class="field-sub-group">
              <input id="mobile-tray-filter" type="search" class="text-input" placeholder="Filter trays or worktrees..." autocomplete="off">
              <div id="mobile-tray-list" class="tray-list" role="radiogroup" aria-label="Target tray"></div>
            </div>
            <div id="mobile-new-tray-fields" class="field-sub-group" hidden>
              <label class="field-label" for="mobile-new-tray-repo">Repository</label>
              <select id="mobile-new-tray-repo" class="text-input"></select>
              <label class="field-label" for="mobile-new-tray-branch">Branch</label>
              <input id="mobile-new-tray-branch" type="text" class="text-input" placeholder="feat/my-branch" autocomplete="off" autocapitalize="off" autocorrect="off" spellcheck="false">
              <p id="mobile-new-tray-preview" class="sheet-sub" hidden></p>
              <p id="mobile-new-tray-empty" class="notify-help" hidden>No registered repositories yet. Add a repository from desktop (Esc+W -&gt; Add repository).</p>
            </div>
          </div>
          <div class="field-group">
            <label id="mobile-initial-prompt-label" class="field-label" for="mobile-initial-prompt">Initial prompt (optional)</label>
            <textarea id="mobile-initial-prompt" rows="3" class="text-input" placeholder="Optional first instruction..."></textarea>
          </div>
          <button id="mobile-launch-btn" type="button" class="btn-primary btn-block">Start Agent</button>
        </div>
      </section>

      <section id="mobile-handoff-sheet" class="sheet" aria-label="Hand off discussion" hidden>
        <div class="sheet-header">
          <div>
            <h2>Hand Off to Implementer</h2>
            <p id="mobile-handoff-topic" class="sheet-sub"></p>
          </div>
          <button id="mobile-handoff-close-btn" type="button" class="btn-ghost btn-sm">Close</button>
        </div>
        <div class="sheet-body new-agent-body">
          <p id="mobile-handoff-workspace" class="notify-help"></p>
          <div id="mobile-handoff-stale" class="mobile-discussion-banner banner-warn" hidden>
            <span id="mobile-handoff-stale-text">Summary updated since this preview opened.</span>
            <button id="mobile-handoff-refresh-btn" type="button" class="btn-secondary btn-sm">Refresh Preview</button>
          </div>
          <div class="field-group">
            <label class="field-label">Implementer</label>
            <div id="mobile-handoff-providers" class="segmented segmented-2" role="radiogroup" aria-label="Implementer provider"></div>
          </div>
          <label id="mobile-handoff-replace-wrap" class="field-group" hidden>
            <input id="mobile-handoff-replace" type="checkbox">
            <span id="mobile-handoff-replace-text">Replace existing live implementer</span>
          </label>
          <div class="field-group">
            <label class="field-label" for="mobile-handoff-prompt">Editable Handoff Prompt</label>
            <textarea id="mobile-handoff-prompt" rows="8" class="text-input"></textarea>
            <p class="sheet-sub">Edits customize the implementer prompt without modifying the agreed brief.</p>
          </div>
          <button id="mobile-handoff-submit-btn" type="button" class="btn-primary btn-block">Launch Implementer</button>
        </div>
      </section>

      <section id="mobile-notify-sheet" class="sheet" aria-label="Notifications" hidden>
        <div class="sheet-header">
          <div>
            <h2>Push Notifications</h2>
            <p class="sheet-sub">Alerts when agents finish or need action</p>
          </div>
          <button id="mobile-notify-close-btn" type="button" class="btn-ghost btn-sm">Done</button>
        </div>
        <div class="sheet-body notify-body">
          <p id="mobile-notify-status" class="notify-status"></p>
          <p id="mobile-notify-help" class="notify-help" hidden></p>
          <div class="notify-actions">
            <button id="mobile-notify-enable-btn" type="button" class="btn-primary btn-block">Enable Notifications</button>
            <button id="mobile-notify-test-btn" type="button" class="btn-secondary btn-block" hidden>Send Test Notification</button>
            <button id="mobile-notify-disable-btn" type="button" class="btn-ghost btn-block" hidden>Disable Notifications</button>
          </div>
        </div>
      </section>
    </div>

    <script src="https://cdn.jsdelivr.net/npm/@xterm/xterm@)HTML" +
         XTERM_VERSION + R"HTML(/lib/xterm.js"></script>
    <script src="https://cdn.jsdelivr.net/npm/@xterm/addon-fit@)HTML" +
         XTERM_ADDON_FIT_VERSION + R"HTML(/lib/addon-fit.js"></script>
    <script src="/m/app.js"></script>
  </body>
</html>
)HTML";
}

}  // namespace moe::bridge
