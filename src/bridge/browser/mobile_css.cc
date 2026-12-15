#include "src/bridge/browser/browser_assets.h"

namespace moe::bridge {

std::string mobile_css() {
  return R"CSS(@font-face {
  font-family: "Moe Mobile Nerd Font";
  src: url("/m/font-regular.ttf") format("truetype");
  font-weight: 400;
  font-style: normal;
  font-display: swap;
}

@font-face {
  font-family: "Moe Mobile Nerd Font";
  src: url("/m/font-bold.ttf") format("truetype");
  font-weight: 700;
  font-style: normal;
  font-display: swap;
}

:root {
  --bg: #0b1110;
  --surface: #121b19;
  --surface-alt: #182522;
  --border: #253632;
  --text: #e6f0ed;
  --muted: #8ea39d;
  --accent: #34d399;
  --accent-dark: #064e3b;
  --action: #f97316;
  --unread: #38bdf8;
  --working: #a78bfa;
  --danger: #ef4444;
  --vv-height: 100dvh;
}

* {
  box-sizing: border-box;
  -webkit-tap-highlight-color: transparent;
}

html, body {
  margin: 0;
  padding: 0;
  width: 100%;
  height: 100%;
  overflow: hidden;
  overscroll-behavior: none;
  background: var(--bg);
  color: var(--text);
  font-family: -apple-system, BlinkMacSystemFont, "SF Pro Text", "Segoe UI", Roboto, sans-serif;
  -webkit-text-size-adjust: 100%;
}

button, input, textarea, select {
  font: inherit;
  color: inherit;
}

button {
  touch-action: manipulation;
  cursor: pointer;
}

button:disabled {
  opacity: 0.45;
  cursor: not-allowed;
}

#mobile-app {
  position: fixed;
  top: 0;
  left: 0;
  right: 0;
  height: var(--vv-height);
  display: flex;
  flex-direction: column;
  background: var(--bg);
  padding-top: env(safe-area-inset-top);
}

#mobile-header {
  flex: 0 0 auto;
  display: flex;
  align-items: center;
  gap: 8px;
  padding: 8px 10px;
  background: var(--surface);
  border-bottom: 1px solid var(--border);
  min-height: 52px;
}

.hdr-btn {
  border: 1px solid var(--border);
  background: var(--surface-alt);
  color: var(--text);
  border-radius: 10px;
  min-height: 36px;
  padding: 0 10px;
  font-size: 13px;
  font-weight: 600;
  display: inline-flex;
  align-items: center;
  gap: 6px;
  white-space: nowrap;
}

.hdr-btn:active {
  opacity: 0.75;
}

.hdr-primary {
  background: var(--accent);
  border-color: var(--accent);
  color: #052e22;
}

.hdr-icon {
  min-width: 36px;
  justify-content: center;
  padding: 0 8px;
  font-size: 15px;
}

.hdr-icon.notify-active {
  border-color: var(--accent);
  color: var(--accent);
}

.hdr-badges {
  display: inline-flex;
  gap: 4px;
}

.badge {
  display: inline-flex;
  align-items: center;
  justify-content: center;
  min-width: 18px;
  height: 18px;
  padding: 0 5px;
  border-radius: 999px;
  font-size: 11px;
  font-weight: 700;
  color: #08100e;
}

.badge-action { background: var(--action); }
.badge-unread { background: var(--unread); }
.badge-working { background: var(--working); }

.hdr-active {
  flex: 1 1 auto;
  min-width: 0;
  border: none;
  background: transparent;
  text-align: left;
  padding: 2px 4px;
  display: flex;
  flex-direction: column;
  gap: 1px;
}

.hdr-active-title {
  font-size: 14px;
  font-weight: 600;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.hdr-active-sub {
  font-size: 11px;
  color: var(--muted);
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.hdr-actions {
  display: flex;
  align-items: center;
  gap: 6px;
  flex-shrink: 0;
}

#mobile-host-bar {
  flex: 0 0 auto;
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 10px;
  min-height: 26px;
  padding: 4px 10px;
  background: #0e1614;
  border-bottom: 1px solid var(--border);
  font-size: 11px;
  font-variant-numeric: tabular-nums;
  transition: opacity 160ms ease;
}

#mobile-host-bar.stale {
  opacity: 0.55;
}

.host-bar-title {
  color: var(--muted);
  font-size: 10px;
  font-weight: 700;
  letter-spacing: 0.05em;
  text-transform: uppercase;
}

.host-bar-metrics {
  display: flex;
  align-items: center;
  gap: 10px;
}

.mobile-host-metric {
  display: inline-flex;
  align-items: center;
  gap: 5px;
  white-space: nowrap;
}

.mobile-host-label {
  color: var(--muted);
  font-size: 10px;
  font-weight: 700;
}

.mobile-host-value {
  color: var(--text);
  font-weight: 600;
  min-width: 3.2ch;
  text-align: right;
}

.mobile-host-track {
  display: inline-block;
  width: 34px;
  height: 5px;
  border-radius: 999px;
  background: var(--surface-alt);
  overflow: hidden;
}

.mobile-host-bar-fill {
  display: block;
  height: 100%;
  width: 0%;
  border-radius: 999px;
  background: var(--accent);
  transition: width 240ms ease, background-color 240ms ease;
}

.mobile-host-metric.load-warm .mobile-host-value {
  color: #fde047;
}

.mobile-host-metric.load-warm .mobile-host-bar-fill {
  background: #facc15;
}

.mobile-host-metric.load-high .mobile-host-value {
  color: #fca5a5;
}

.mobile-host-metric.load-high .mobile-host-bar-fill {
  background: var(--danger);
}

.mobile-queue-host-bar {
  flex: 0 0 auto;
  padding: 5px 14px;
  background: #0e1614;
  border-bottom: 1px solid var(--border);
  color: var(--muted);
  font-size: 11px;
  font-weight: 600;
  font-variant-numeric: tabular-nums;
}

#mobile-notice-bar {
  flex: 0 0 auto;
  padding: 6px 12px;
  background: #1d2d28;
  border-bottom: 1px solid var(--border);
  font-size: 12px;
  color: var(--accent);
}

#mobile-stage {
  flex: 1 1 auto;
  min-height: 0;
  position: relative;
  overflow: hidden;
  overscroll-behavior: none;
  background: #0b0d0e;
}

#mobile-terminal-slot {
  width: 100%;
  height: 100%;
  position: relative;
  touch-action: none;
  user-select: none;
  -webkit-user-select: none;
  -webkit-touch-callout: none;
}

#mobile-terminal-slot.select-mode-active {
  box-shadow: inset 0 0 0 2px rgba(52, 211, 153, 0.55);
}

#mobile-selection-handles {
  position: absolute;
  inset: 0;
  pointer-events: none;
  z-index: 8;
}

#mobile-selection-handles[hidden] {
  display: none;
}

.mobile-sel-handle {
  position: absolute;
  width: 34px;
  height: 34px;
  margin-left: -17px;
  pointer-events: auto;
  touch-action: none;
  display: flex;
  align-items: flex-start;
  justify-content: center;
}

.mobile-sel-handle::before {
  content: "";
  width: 14px;
  height: 14px;
  border-radius: 999px;
  background: var(--accent);
  border: 2px solid #052e22;
  box-shadow: 0 2px 8px rgba(0, 0, 0, 0.55);
}

.mobile-sel-handle-start::before {
  border-top-right-radius: 2px;
}

.mobile-sel-handle-end::before {
  border-top-left-radius: 2px;
}

#mobile-selection-bar {
  position: absolute;
  z-index: 10;
  display: inline-flex;
  align-items: center;
  gap: 5px;
  padding: 4px;
  border-radius: 10px;
  background: rgba(17, 25, 24, 0.96);
  border: 1px solid #385950;
  box-shadow: 0 6px 20px rgba(0, 0, 0, 0.6);
  touch-action: none;
}

#mobile-selection-bar[hidden] {
  display: none;
}

.sel-btn {
  min-height: 32px;
  padding: 0 12px;
  border-radius: 7px;
  border: 1px solid var(--border);
  background: var(--surface-alt);
  color: var(--text);
  font-size: 13px;
  font-weight: 600;
  user-select: none;
  -webkit-user-select: none;
}

.sel-btn:active {
  opacity: 0.82;
}

.sel-btn-primary {
  background: var(--accent);
  border-color: var(--accent);
  color: #052e22;
  font-weight: 700;
}

#mobile-terminal-slot .mobile-pane-host {
  width: 100%;
  height: 100%;
  padding: 4px 6px;
  touch-action: none;
}

#mobile-terminal-slot .xterm {
  width: 100%;
  height: 100%;
  touch-action: none;
}

.scroll-bottom-btn {
  position: absolute;
  right: 12px;
  bottom: 12px;
  z-index: 6;
  border: 1px solid var(--accent);
  background: rgba(11, 17, 16, 0.9);
  color: var(--accent);
  border-radius: 999px;
  padding: 6px 12px;
  font-size: 12px;
  font-weight: 700;
  box-shadow: 0 4px 12px rgba(0, 0, 0, 0.45);
}

.scroll-bottom-btn[hidden] {
  display: none;
}

#mobile-pane-staging {
  position: fixed;
  left: -10000px;
  top: -10000px;
  width: 320px;
  height: 240px;
  visibility: hidden;
  pointer-events: none;
}

#mobile-empty-stage {
  position: absolute;
  inset: 0;
  display: flex;
  align-items: center;
  justify-content: center;
  padding: 24px;
  background: var(--bg);
}

#mobile-empty-stage[hidden] {
  display: none;
}

.empty-card {
  width: 100%;
  max-width: 340px;
  background: var(--surface);
  border: 1px solid var(--border);
  border-radius: 16px;
  padding: 22px 18px;
  text-align: center;
}

.empty-card h2 {
  margin: 0 0 8px;
  font-size: 19px;
}

.empty-card p {
  margin: 0 0 18px;
  color: var(--muted);
  font-size: 14px;
  line-height: 1.4;
}

.empty-actions {
  display: flex;
  gap: 10px;
  justify-content: center;
}

#mobile-controls {
  flex: 0 0 auto;
  background: var(--surface);
  border-top: 1px solid var(--border);
  padding: 6px 8px calc(8px + env(safe-area-inset-bottom));
  display: flex;
  flex-direction: column;
  gap: 6px;
}

#mobile-app.kbd-open #mobile-controls {
  padding-bottom: 6px;
}

#mobile-keybar {
  display: flex;
  gap: 5px;
  overflow-x: auto;
  overflow-y: hidden;
  -webkit-overflow-scrolling: touch;
  touch-action: pan-x;
  overscroll-behavior-x: contain;
  scrollbar-width: none;
}

#mobile-keybar::-webkit-scrollbar {
  display: none;
}

.key-btn {
  flex: 1 0 38px;
  min-height: 38px;
  border-radius: 8px;
  border: 1px solid var(--border);
  background: var(--surface-alt);
  color: var(--text);
  font-size: 14px;
  font-weight: 600;
  padding: 0 8px;
  touch-action: pan-x;
  user-select: none;
  -webkit-user-select: none;
  -webkit-touch-callout: none;
}

.key-btn:active,
.key-btn.is-pressed {
  background: #28403a;
}

.key-wide {
  flex: 1.4 0 54px;
}

.key-danger {
  color: #fca5a5;
}

.key-toggle[aria-pressed="true"] {
  background: var(--accent-dark);
  border-color: var(--accent);
  color: var(--accent);
}

#mobile-compose-form {
  display: flex;
  align-items: flex-end;
  gap: 8px;
}

#mobile-compose-form[hidden] {
  display: none;
}

#mobile-compose-input {
  flex: 1 1 auto;
  min-height: 40px;
  max-height: 120px;
  resize: none;
  border-radius: 12px;
  border: 1px solid var(--border);
  background: var(--bg);
  color: var(--text);
  padding: 9px 12px;
  font-size: 16px;
  line-height: 1.3;
}

#mobile-compose-input:focus {
  outline: none;
  border-color: var(--accent);
}

.send-btn {
  flex: 0 0 auto;
  min-height: 40px;
  padding: 0 16px;
  border-radius: 12px;
  border: none;
  background: var(--accent);
  color: #052e22;
  font-size: 15px;
  font-weight: 700;
}

.send-btn:active {
  opacity: 0.8;
}

.sheet {
  position: fixed;
  inset: 0;
  z-index: 30;
  background: var(--bg);
  display: flex;
  flex-direction: column;
  padding-top: env(safe-area-inset-top);
  padding-bottom: env(safe-area-inset-bottom);
}

.sheet[hidden] {
  display: none;
}

.sheet-header {
  flex: 0 0 auto;
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 10px;
  padding: 12px 14px;
  background: var(--surface);
  border-bottom: 1px solid var(--border);
}

.sheet-header h2 {
  margin: 0;
  font-size: 17px;
}

.sheet-sub {
  margin: 2px 0 0;
  font-size: 12px;
  color: var(--muted);
}

.sheet-header-actions {
  display: flex;
  gap: 8px;
}

.sheet-body {
  flex: 1 1 auto;
  overflow-y: auto;
  -webkit-overflow-scrolling: touch;
  padding: 12px;
}

.confirm-banner {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 10px;
  padding: 10px 14px;
  background: #3a1919;
  border-bottom: 1px solid #6b2525;
  font-size: 13px;
}

.confirm-banner[hidden] {
  display: none;
}

.confirm-actions {
  display: flex;
  gap: 6px;
}

.btn-primary, .btn-secondary, .btn-ghost, .btn-danger, .btn-danger-ghost {
  border-radius: 10px;
  min-height: 40px;
  padding: 0 14px;
  font-size: 14px;
  font-weight: 600;
  border: 1px solid transparent;
}

.btn-sm {
  min-height: 34px;
  padding: 0 11px;
  font-size: 13px;
}

.btn-block {
  width: 100%;
  min-height: 46px;
  font-size: 16px;
}

.btn-primary {
  background: var(--accent);
  color: #052e22;
}

.btn-secondary {
  background: var(--surface-alt);
  border-color: var(--border);
  color: var(--text);
}

.btn-ghost {
  background: transparent;
  border-color: var(--border);
  color: var(--muted);
}

.btn-danger {
  background: var(--danger);
  color: #fff;
}

.btn-danger-ghost {
  background: transparent;
  border-color: rgba(239, 68, 68, 0.55);
  color: #fca5a5;
}

.queue-card {
  background: var(--surface);
  border: 1px solid var(--border);
  border-radius: 12px;
  padding: 12px;
  margin-bottom: 10px;
  display: flex;
  flex-direction: column;
  gap: 6px;
}

.queue-card.selected {
  border-color: var(--accent);
}

.queue-card.state-action {
  border-left: 4px solid var(--action);
}

.queue-card.state-unread {
  border-left: 4px solid var(--unread);
}

.queue-card.state-working {
  border-left: 4px solid var(--working);
}

.queue-card-top {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
}

.queue-card-badges {
  display: flex;
  align-items: center;
  gap: 6px;
  flex-wrap: wrap;
}

.pill {
  display: inline-flex;
  align-items: center;
  padding: 2px 8px;
  border-radius: 999px;
  font-size: 11px;
  font-weight: 700;
  background: var(--surface-alt);
  color: var(--text);
}

.pill-action { background: var(--action); color: #160902; }
.pill-unread { background: var(--unread); color: #04131c; }
.pill-working { background: var(--working); color: #140b24; }
.pill-idle { background: #263934; color: #b7ccc5; }
.pill-closed { background: #26292c; color: #9ea6ad; }
.pill-priority { background: #fde047; color: #1f1903; }
.pill-desktop { background: var(--accent-dark); color: var(--accent); border: 1px solid var(--accent); }
.pill-shell { background: #1e2d38; color: #93c5fd; }
.pill-provenance { background: #182b25; color: #86efac; border: 1px solid #2b4c40; }
.pill-ledger { background: #1e293b; color: #93c5fd; border: 1px solid #334e70; }
.pill-priority { background: #172d28; color: #9ce0cb; border: 1px solid #3c7063; font-weight: 700; }
.pill-priority-high { background: #332714; color: #f6cf7f; border: 1px solid #8a6428; }
.pill-priority-low { background: #1d2224; color: #95a4a8; border: 1px solid #333c3f; }
.pill-score-human { background: #1a2a27; color: #b5e6d7; border: 1px solid #3f6d61; }

.sheet-tabs {
  flex: 0 0 auto;
  display: grid;
  grid-template-columns: repeat(4, 1fr);
  gap: 6px;
  padding: 10px 10px;
  background: var(--surface);
  border-bottom: 1px solid var(--border);
}

.sheet-tabs .seg-btn {
  min-height: 36px;
  font-size: 12px;
  padding: 0 4px;
}

.ledger-status-pills {
  flex: 1 1 auto;
  display: grid;
  grid-template-columns: repeat(4, 1fr);
  gap: 4px;
  min-width: 0;
}

.ledger-status-pills .seg-btn {
  min-height: 32px;
  font-size: 11px;
  padding: 0 4px;
}

.ledger-dispatch-banner {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
  padding: 8px 10px;
  border-radius: 10px;
  background: #162e29;
  border: 1px solid var(--accent);
  color: var(--accent);
  font-size: 12px;
}

.ledger-dispatch-banner[hidden] {
  display: none;
}

.ledger-card-tags {
  display: flex;
  flex-wrap: wrap;
  gap: 4px;
}

.ledger-card-scores {
  display: flex;
  flex-wrap: wrap;
  gap: 4px;
}

.ledger-mobile-score-row {
  display: flex;
  align-items: center;
  gap: 6px;
  padding-top: 2px;
}

.ledger-mobile-score-input {
  width: 96px;
  padding: 6px 8px;
}

.progress-banner {
  display: flex;
  align-items: center;
  gap: 8px;
  padding: 10px 14px;
  background: #162e29;
  border-bottom: 1px solid var(--accent-dark);
  font-size: 13px;
  color: var(--accent);
}

.progress-banner[hidden] {
  display: none;
}

.trays-controls {
  flex: 0 0 auto;
  padding: 10px 12px;
  background: var(--surface);
  border-bottom: 1px solid var(--border);
  display: flex;
  flex-direction: column;
  gap: 10px;
}

.trays-controls[hidden] {
  display: none;
}

.trays-toolbar {
  display: flex;
  align-items: center;
  gap: 8px;
}

.trays-toolbar .text-input {
  flex: 1 1 auto;
  min-width: 0;
  padding: 8px 10px;
}

.trays-toolbar button {
  flex: 0 0 auto;
}

.tray-create-panel {
  background: var(--bg);
  border: 1px solid var(--border);
  border-radius: 12px;
  padding: 12px;
  display: flex;
  flex-direction: column;
  gap: 12px;
}

.tray-create-panel[hidden] {
  display: none;
}

.tray-create-actions {
  display: flex;
  justify-content: flex-end;
  gap: 8px;
}

.repo-nicknames-list {
  display: flex;
  flex-direction: column;
  gap: 10px;
  max-height: 220px;
  overflow-y: auto;
  -webkit-overflow-scrolling: touch;
}

.repo-nickname-row {
  display: flex;
  flex-direction: column;
  gap: 6px;
}

.repo-nickname-path {
  font-size: 11px;
  color: var(--muted);
  word-break: break-all;
}

.repo-nickname-controls {
  display: flex;
  align-items: center;
  gap: 6px;
}

.repo-nickname-controls .text-input {
  flex: 1 1 auto;
  min-width: 0;
  padding: 7px 10px;
  font-size: 14px;
}

.repo-nickname-controls button {
  flex: 0 0 auto;
}

.queue-card-sub {
  font-size: 11px;
  color: var(--muted);
  word-break: break-all;
}

.queue-card-age {
  font-size: 12px;
  color: var(--muted);
}

.queue-card-meta {
  font-size: 13px;
  color: var(--text);
  font-weight: 600;
  overflow-wrap: anywhere;
}

.queue-card-reason {
  font-size: 12px;
  color: #fdba74;
}

.queue-card-prompt {
  font-size: 13px;
  color: var(--muted);
  display: -webkit-box;
  -webkit-line-clamp: 2;
  -webkit-box-orient: vertical;
  overflow: hidden;
}

.queue-card-actions {
  display: flex;
  justify-content: flex-end;
  gap: 8px;
  margin-top: 2px;
}

.new-agent-body {
  display: flex;
  flex-direction: column;
  gap: 16px;
}

.field-group {
  display: flex;
  flex-direction: column;
  gap: 8px;
}

.field-sub-group {
  display: flex;
  flex-direction: column;
  gap: 8px;
}

.field-sub-group[hidden] {
  display: none;
}

.field-label {
  font-size: 12px;
  font-weight: 700;
  text-transform: uppercase;
  letter-spacing: 0.04em;
  color: var(--muted);
}

.segmented {
  display: grid;
  grid-template-columns: repeat(4, 1fr);
  gap: 8px;
}

.segmented-2 {
  grid-template-columns: repeat(2, 1fr);
}

.segmented-2 .seg-btn {
  min-height: 38px;
  font-size: 13px;
}

.segmented-3 {
  grid-template-columns: repeat(3, 1fr);
}

.segmented-3 .seg-btn {
  min-height: 38px;
  font-size: 13px;
}

.seg-btn {
  min-height: 44px;
  border-radius: 10px;
  border: 1px solid var(--border);
  background: var(--surface);
  font-size: 15px;
  font-weight: 600;
}

.seg-btn.active {
  background: var(--accent-dark);
  border-color: var(--accent);
  color: var(--accent);
}

.text-input {
  width: 100%;
  border-radius: 10px;
  border: 1px solid var(--border);
  background: var(--surface);
  color: var(--text);
  padding: 10px 12px;
  font-size: 16px;
}

.text-input:focus {
  outline: none;
  border-color: var(--accent);
}

.tray-list {
  display: flex;
  flex-direction: column;
  gap: 6px;
  max-height: 240px;
  overflow-y: auto;
  -webkit-overflow-scrolling: touch;
}

.tray-option {
  width: 100%;
  text-align: left;
  border-radius: 10px;
  border: 1px solid var(--border);
  background: var(--surface);
  padding: 10px 12px;
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 8px;
}

.tray-option.selected {
  border-color: var(--accent);
  background: var(--accent-dark);
}

.tray-option-text {
  min-width: 0;
  display: flex;
  flex-direction: column;
  gap: 2px;
}

.tray-option-label {
  font-size: 14px;
  font-weight: 600;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.tray-option-sub {
  font-size: 11px;
  color: var(--muted);
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.tray-option-tag {
  font-size: 11px;
  color: var(--muted);
  flex-shrink: 0;
}

.notify-body {
  display: flex;
  flex-direction: column;
  gap: 14px;
}

.notify-status {
  margin: 0;
  padding: 12px;
  border-radius: 12px;
  background: var(--surface);
  border: 1px solid var(--border);
  font-size: 14px;
  line-height: 1.45;
}

.notify-help {
  margin: 0;
  padding: 12px;
  border-radius: 12px;
  background: #1d2825;
  border: 1px solid var(--border);
  color: var(--muted);
  font-size: 13px;
  line-height: 1.5;
}

.notify-actions {
  display: flex;
  flex-direction: column;
  gap: 10px;
}

.segmented-5 {
  grid-template-columns: repeat(5, minmax(0, 1fr));
}

.segmented-5 .seg-btn {
  font-size: 13px;
  padding: 0 4px;
}

.mobile-discussion-view {
  position: absolute;
  inset: 0;
  display: flex;
  flex-direction: column;
  background: var(--bg);
  overflow: hidden;
  z-index: 4;
}

.mobile-discussion-view[hidden],
.mobile-discussion-banner[hidden],
.mobile-discussion-chips[hidden],
#mobile-discussion-fields[hidden],
#mobile-discussion-synthesis-fields[hidden],
#mobile-discussion-iterative-fields[hidden],
#mobile-discussion-implementer-wrap[hidden],
#mobile-discussion-contributors-error[hidden],
#mobile-tray-field-group[hidden] {
  display: none;
}

.mobile-checkbox-row {
  display: flex;
  align-items: flex-start;
  gap: 8px;
  font-size: 13px;
  line-height: 1.4;
  color: var(--text);
}

.mobile-checkbox-row input[type="checkbox"] {
  margin-top: 2px;
  flex-shrink: 0;
}

.mobile-inline-error {
  color: #ffb0b8;
}

.mobile-discussion-bar {
  display: flex;
  flex-wrap: wrap;
  gap: 6px;
  padding: 8px 10px;
  border-bottom: 1px solid var(--border);
  background: var(--surface);
  flex-shrink: 0;
}

.mobile-discussion-banner {
  padding: 8px 12px;
  font-size: 13px;
  border-bottom: 1px solid var(--border);
  background: #1a242c;
  color: #a9d5ff;
  flex-shrink: 0;
}

.mobile-discussion-banner.banner-alert {
  background: #2f171a;
  color: #ffb8bf;
}

.mobile-discussion-banner.banner-warn {
  background: #2b2314;
  color: #f6d58e;
}

.m-disc-live-dot {
  animation: m-disc-live-pulse 1.4s ease-in-out infinite;
  background: #67c3ff;
  border-radius: 999px;
  display: inline-block;
  height: 7px;
  margin-right: 6px;
  vertical-align: middle;
  width: 7px;
}

@keyframes m-disc-live-pulse {
  0%, 100% { opacity: 0.35; }
  50% { opacity: 1; }
}

.m-disc-live-activity {
  margin-top: 4px;
  font-family: ui-monospace, SFMono-Regular, Menlo, Monaco, Consolas, monospace;
  font-size: 11.5px;
  color: #d6ecff;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.m-disc-live-trail {
  margin-top: 3px;
  padding-left: 10px;
  font-family: ui-monospace, SFMono-Regular, Menlo, Monaco, Consolas, monospace;
  font-size: 10.5px;
  color: #88b5d6;
  display: flex;
  flex-direction: column;
  gap: 2px;
}

.mobile-discussion-body {
  flex: 1 1 auto;
  overflow-y: auto;
  -webkit-overflow-scrolling: touch;
  padding: 12px;
  display: flex;
  flex-direction: column;
  gap: 12px;
}

.m-disc-card {
  background: var(--surface);
  border: 1px solid var(--border);
  border-radius: 12px;
  padding: 12px;
  display: flex;
  flex-direction: column;
  gap: 8px;
}

.m-disc-heading {
  margin: 0;
  font-size: 12px;
  font-weight: 700;
  letter-spacing: 0.04em;
  text-transform: uppercase;
  color: var(--accent);
}

.m-disc-brief {
  font-size: 14px;
  line-height: 1.5;
  white-space: pre-wrap;
  word-break: break-word;
}

.m-disc-point {
  background: #101616;
  border: 1px solid var(--border);
  border-left: 4px solid var(--muted);
  border-radius: 10px;
  padding: 10px;
  display: flex;
  flex-direction: column;
  gap: 6px;
}

.m-disc-point.consensus-controversial {
  background: #1f1416;
  border-color: #632b32;
  border-left-color: #ef5360;
}

.m-disc-point.consensus-pending {
  background: #1d1912;
  border-color: #5b4926;
  border-left-color: #e0ad48;
}

.m-disc-point.consensus-agreed {
  background: #111d17;
  border-color: #274f3b;
  border-left-color: #46c27e;
}

.m-disc-point.consensus-synthesized {
  background: #121c20;
  border-color: #274a54;
  border-left-color: #46b2c8;
}

.pill-controversial {
  background: #471c22;
  color: #ffb0b8;
  border-color: #8a3640;
}

.pill-pending {
  background: #3d3017;
  color: #f6d58e;
  border-color: #7d622c;
}

.pill-agreed {
  background: #183d29;
  color: #92eebc;
  border-color: #357c56;
}

.pill-synthesized {
  background: #183a44;
  color: #94e6f7;
  border-color: #3a8b9c;
}

.m-disc-stance {
  font-size: 13px;
  line-height: 1.4;
  padding: 6px 8px;
  border-radius: 8px;
  background: rgba(8, 12, 12, 0.55);
  display: flex;
  flex-wrap: wrap;
  gap: 6px;
  align-items: baseline;
}

.m-disc-options {
  display: flex;
  flex-wrap: wrap;
  gap: 6px;
}

.m-disc-opt-btn {
  min-height: 34px;
  padding: 4px 10px;
  border-radius: 8px;
  border: 1px solid var(--border);
  background: #131b1a;
  color: var(--text);
  font-size: 13px;
}

.m-disc-opt-btn.active {
  background: var(--accent-dark);
  border-color: var(--accent);
  color: var(--accent);
  font-weight: 600;
}

.mobile-discussion-chips {
  display: flex;
  flex-wrap: wrap;
  gap: 6px;
  padding: 6px 10px 0;
}

.m-disc-turn-card {
  background: #0d1313;
  border: 1px solid var(--border);
  border-radius: 10px;
  padding: 10px;
  display: flex;
  flex-direction: column;
  gap: 5px;
}

.m-disc-turn-card.highlighted {
  border-color: #f5d06f;
}

.m-disc-review-warn {
  background: #2f171a;
  border: 1px solid #7d363d;
  border-radius: 8px;
  color: #ffb8bf;
  font-size: 12px;
  padding: 6px 9px;
}

.m-disc-review-notice {
  background: #2b2314;
  border: 1px solid #7d622c;
  border-radius: 8px;
  color: #f6d58e;
  font-size: 12px;
  padding: 6px 9px;
}
)CSS";
}

}  // namespace moe::bridge
