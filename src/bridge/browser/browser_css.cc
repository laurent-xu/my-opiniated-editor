#include "src/bridge/browser/browser_assets.h"
#include "src/bridge/browser/browser_font_families.h"

namespace moe::bridge {

std::string browser_css() {
  return std::string(R"CSS(:root {
  color-scheme: dark;
  font-family: )CSS") +
         browser::TERMINAL_FONT_FAMILY + R"CSS(;
}

html,
body,
#workspace {
  height: 100%;
  margin: 0;
}

body {
  background: #0b0d0e;
  color: #d9e2df;
}

#workspace {
  display: grid;
  grid-template-rows: 1fr 24px;
}

#workspace-body {
  display: grid;
  grid-template-columns: minmax(0, 1fr);
  min-height: 0;
  min-width: 0;
}

#workspace-body.agent-side-pane-open {
  grid-template-columns: minmax(0, 1fr) 310px;
}

#workspace-body.file-search-side-pane-open {
  grid-template-columns: clamp(360px, 34vw, 520px) minmax(0, 1fr);
}

#workspace-body.file-search-side-pane-open.agent-side-pane-open {
  grid-template-columns: clamp(360px, 34vw, 520px) minmax(0, 1fr) 310px;
}

#workspace-body.ledger-side-pane-open {
  grid-template-columns: clamp(320px, 28vw, 420px) minmax(0, 1fr);
}

#workspace-body.ledger-side-pane-open.agent-side-pane-open {
  grid-template-columns: clamp(320px, 28vw, 420px) minmax(0, 1fr) 310px;
}

#workspace-body.file-search-side-pane-open.ledger-side-pane-open {
  grid-template-columns: clamp(320px, 28vw, 420px) clamp(300px, 26vw, 380px) minmax(0, 1fr);
}

#workspace-body.file-search-side-pane-open.ledger-side-pane-open.agent-side-pane-open {
  grid-template-columns: clamp(300px, 24vw, 380px) clamp(280px, 22vw, 360px) minmax(0, 1fr) 310px;
}

#surface,
#terminal,
#pane-root,
#worktree-overlay-background,
#file-search-side-pane,
#ledger-side-pane,
#agent-side-pane,
.pane-node,
.pane-terminal {
  min-height: 0;
  min-width: 0;
}

#file-search-side-pane {
  background: #0f1314;
  border-right: 1px solid #27302d;
  display: none;
  flex-direction: column;
  font-size: 12px;
  overflow: hidden;
}

#workspace-body.file-search-side-pane-open #file-search-side-pane {
  display: flex;
}

#file-search-header {
  align-items: center;
  border-bottom: 1px solid #232c29;
  display: flex;
  gap: 8px;
  justify-content: space-between;
  padding: 8px 10px;
}

#file-search-title-group {
  align-items: baseline;
  display: flex;
  gap: 8px;
  min-width: 0;
}

#file-search-title {
  color: #e6efec;
  font-weight: 600;
}

#file-search-summary {
  color: #8fa39c;
  font-size: 11px;
}

#file-search-controls {
  border-bottom: 1px solid #1d2523;
  display: flex;
  flex-direction: column;
  gap: 6px;
  padding: 8px;
}

.file-search-row {
  display: flex;
  gap: 4px;
}

.file-search-row input {
  background: #0b0d0e;
  border: 1px solid #303d38;
  border-radius: 3px;
  color: #d9e2df;
  flex: 1 1 auto;
  font: inherit;
  font-size: 12px;
  min-width: 0;
  padding: 4px 6px;
}

.file-search-row input:focus {
  border-color: #5ea38c;
  outline: none;
}

#file-search-header button,
#file-search-controls button,
#file-search-toggle {
  background: #18201e;
  border: 1px solid #303d38;
  border-radius: 3px;
  color: #d9e2df;
  cursor: pointer;
  font: inherit;
  font-size: 11px;
  padding: 2px 6px;
}

.regex-toggle.active {
  background: #234239 !important;
  border-color: #5ea38c !important;
  color: #eef7f4 !important;
  font-weight: 600;
}

#file-search-actions {
  display: grid;
  gap: 4px;
  grid-template-columns: repeat(4, minmax(0, 1fr));
}

#file-search-error {
  background: #2c1719;
  border-bottom: 1px solid #7d363d;
  color: #f4b7bd;
  font-size: 11px;
  padding: 6px 8px;
}

#file-search-notice {
  background: #1a2824;
  border-bottom: 1px solid #396154;
  color: #a9e0cc;
  font-size: 11px;
  padding: 6px 8px;
}

#file-search-error[hidden],
#file-search-notice[hidden] {
  display: none;
}

#file-search-results {
  display: flex;
  flex: 1 1 50%;
  flex-direction: column;
  gap: 4px;
  min-height: 110px;
  overflow-y: auto;
  padding: 6px 8px;
}

#file-search-preview {
  background: #0b0e0f;
  border-top: 1px solid #232c29;
  display: flex;
  flex: 1 1 50%;
  flex-direction: column;
  min-height: 120px;
  overflow: hidden;
}

#file-search-preview-header {
  background: #13191a;
  border-bottom: 1px solid #1f2826;
  color: #a7bab3;
  flex: 0 0 auto;
  font-size: 11px;
  overflow: hidden;
  padding: 4px 8px;
  text-overflow: ellipsis;
  white-space: nowrap;
}

#file-search-preview-body {
  flex: 1 1 auto;
  font-size: 11px;
  line-height: 1.45;
  overflow: auto;
  padding: 4px 0;
}

.file-search-preview-empty {
  color: #7d908a;
  padding: 10px 8px;
}

.file-search-preview-line {
  display: flex;
  padding: 0 8px 0 0;
  white-space: pre;
}

.file-search-preview-line.highlighted {
  background: rgba(245, 208, 111, 0.18);
  box-shadow: inset 3px 0 0 #f5d06f;
}

.file-search-preview-lineno {
  color: #5c6e68;
  flex: 0 0 auto;
  min-width: 42px;
  padding-right: 10px;
  text-align: right;
  user-select: none;
}

.file-search-preview-line.highlighted .file-search-preview-lineno {
  color: #f5d06f;
  font-weight: 600;
}

.file-search-preview-text {
  color: #cfd9d5;
  flex: 1 0 auto;
}

.file-search-preview-line.highlighted .file-search-preview-text {
  color: #f7faf8;
}

.file-search-item {
  background: #141a1b;
  border: 1px solid #242e2b;
  border-radius: 4px;
  cursor: pointer;
  display: flex;
  flex-direction: column;
  gap: 2px;
  padding: 5px 7px;
}

.file-search-item:hover {
  background: #192224;
}

.file-search-item.selected {
  background: #1d2d29;
  border-color: #5ea38c;
}

.file-search-item-top {
  align-items: center;
  display: flex;
  gap: 6px;
  justify-content: space-between;
}

.file-search-item-path {
  color: #e6efec;
  font-size: 12px;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.file-search-item-count {
  background: #233330;
  border-radius: 3px;
  color: #9dd4c1;
  flex: 0 0 auto;
  font-size: 10px;
  padding: 0 4px;
}

.file-search-item-snippet {
  color: #8fa39c;
  font-size: 11px;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

#surface {
  overflow: hidden;
  position: relative;
}

#agent-side-pane {
  background: #0f1314;
  border-left: 1px solid #27302d;
  display: none;
  flex-direction: column;
  font-size: 12px;
  overflow: hidden;
}

#workspace-body.agent-side-pane-open #agent-side-pane {
  display: flex;
}

#agent-side-header {
  align-items: center;
  border-bottom: 1px solid #232c29;
  display: flex;
  gap: 8px;
  justify-content: space-between;
  padding: 8px 10px;
}

#agent-side-title-group {
  align-items: baseline;
  display: flex;
  gap: 8px;
  min-width: 0;
}

#agent-side-title {
  color: #e6efec;
  font-weight: 600;
}

#agent-side-summary {
  color: #8fa39c;
  font-size: 11px;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

#agent-side-header-actions {
  display: flex;
  gap: 4px;
}

#agent-side-header-actions button,
.agent-launch-button,
.agent-launch-discussion-btn,
#agent-archive-confirm-actions button,
.agent-row-action {
  background: #18201e;
  border: 1px solid #303d38;
  border-radius: 3px;
  color: #d9e2df;
  cursor: pointer;
  font: inherit;
  font-size: 11px;
  padding: 2px 6px;
}

#agent-side-header-actions button:hover,
.agent-launch-button:hover,
.agent-launch-discussion-btn:hover,
.agent-row-action:hover {
  background: #232f2c;
  border-color: #4b6159;
}

.agent-launch-discussion-btn {
  background: #1a2e28;
  border-color: #427866;
  color: #c5f0e0;
  font-weight: 600;
}

#agent-side-launch-bar {
  border-bottom: 1px solid #1d2523;
  display: grid;
  gap: 5px;
  grid-template-columns: repeat(4, minmax(0, 1fr));
  padding: 6px 10px;
}

#agent-side-notice {
  background: #2b2114;
  border-bottom: 1px solid #6b4e24;
  color: #f3d08a;
  font-size: 11px;
  padding: 6px 10px;
}

#agent-archive-confirm {
  background: #2c1719;
  border-bottom: 1px solid #7d363d;
  color: #f4b7bd;
  display: flex;
  flex-direction: column;
  gap: 6px;
  padding: 8px 10px;
}

#agent-archive-confirm[hidden],
#agent-side-notice[hidden] {
  display: none;
}

#agent-archive-confirm-actions {
  display: flex;
  gap: 6px;
}

#agent-archive-confirm-yes {
  background: #61262c;
  border-color: #a34750;
  color: #ffdfe2;
}

#agent-queue-list {
  display: flex;
  flex: 1 1 auto;
  flex-direction: column;
  gap: 6px;
  overflow-y: auto;
  padding: 8px;
}

.agent-queue-empty {
  color: #7d908a;
  line-height: 1.45;
  padding: 12px 6px;
}

.agent-queue-row {
  background: #141a1b;
  border: 1px solid #242e2b;
  border-left: 3px solid #485853;
  border-radius: 4px;
  cursor: pointer;
  display: flex;
  flex-direction: column;
  gap: 4px;
  padding: 7px 8px;
}

.agent-queue-row:hover {
  background: #192224;
  border-color: #3a4a45;
}

.agent-queue-row.agent-row-focused {
  background: #1b2528;
  box-shadow: inset 0 0 0 1px #4f6f66;
}

.agent-queue-row.agent-state-action {
  border-left-color: #e06c75;
}

.agent-queue-row.agent-state-unread {
  border-left-color: #56b6c2;
}

.agent-queue-row.agent-state-working {
  border-left-color: #61afef;
}

.agent-queue-row.agent-state-idle {
  border-left-color: #5c6b66;
}

.agent-queue-row.agent-state-closed {
  border-left-color: #394441;
  opacity: 0.72;
}

.agent-queue-row.agent-state-closed:hover {
  opacity: 1;
}

.agent-row-top,
.agent-row-meta {
  align-items: center;
  display: flex;
  gap: 6px;
  justify-content: space-between;
}

.agent-row-badges {
  align-items: center;
  display: flex;
  flex-wrap: wrap;
  gap: 5px;
  min-width: 0;
}

.agent-priority-badge {
  background: #3a2d14;
  border: 1px solid #9e7528;
  border-radius: 3px;
  color: #f5d06f;
  font-size: 10px;
  font-weight: 600;
  padding: 0 4px;
}

.agent-state-badge {
  border-radius: 3px;
  font-size: 10px;
  font-weight: 600;
  padding: 1px 5px;
  text-transform: uppercase;
}

.agent-state-action .agent-state-badge {
  background: #421d21;
  color: #f49da4;
}

.agent-state-unread .agent-state-badge {
  background: #173439;
  color: #7cdce8;
}

.agent-state-working .agent-state-badge {
  background: #172b3d;
  color: #82c4f8;
}

.agent-state-idle .agent-state-badge {
  background: #1d2422;
  color: #93a69f;
}

.agent-state-closed .agent-state-badge {
  background: #1a2021;
  color: #7b8c87;
}

.agent-provider-badge {
  color: #d9e2df;
  font-weight: 600;
}

.agent-row-age {
  color: #7d908a;
  font-size: 11px;
}

.agent-row-location {
  color: #9fb2ab;
  font-size: 11px;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.agent-row-reason {
  color: #f3b587;
  font-size: 11px;
}

.agent-row-prompt {
  color: #cfd9d5;
  font-size: 11px;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.agent-row-actions {
  display: flex;
  gap: 3px;
}

.agent-row-action {
  line-height: 1.2;
  padding: 1px 4px;
}

#terminal,
#pane-root {
  inset: 0;
  position: absolute;
}

#terminal {
  z-index: 3;
}

#terminal .xterm-viewport {
  background-color: transparent;
}

#pane-staging {
  height: 100%;
  inset: 0;
  pointer-events: none;
  position: absolute;
  visibility: hidden;
  width: 100%;
}

#pane-root {
  visibility: hidden;
  z-index: 1;
}

#worktree-overlay-background {
  background: #0b0d0e;
  pointer-events: none;
  position: absolute;
  visibility: hidden;
  z-index: 2;
}

#surface.pane-view-active #terminal {
  pointer-events: none;
  visibility: hidden;
}

#surface.pane-view-active #pane-root {
  visibility: visible;
}

#surface.pane-overlay-background-active #pane-root {
  visibility: visible;
}

#surface.worktree-overlay-background-active #worktree-overlay-background {
  visibility: visible;
}

#pane-root > .pane-node {
  height: 100%;
  width: 100%;
}

.pane-node {
  box-sizing: border-box;
  overflow: hidden;
  position: relative;
}

.pane-split {
  display: flex;
  height: 100%;
  width: 100%;
}

.pane-split-left-to-right {
  flex-direction: row;
}

.pane-split-top-to-bottom {
  flex-direction: column;
}

.pane-split-left-to-right > .pane-node:not(:last-child) {
  border-right: 1px solid #27302d;
}

.pane-split-top-to-bottom > .pane-node:not(:last-child) {
  border-bottom: 1px solid #27302d;
}

.pane-terminal {
  height: 100%;
  position: relative;
  width: 100%;
}

.pane-text-selection-overlay {
  inset: 0;
  pointer-events: none;
  position: absolute;
  z-index: 4;
}

.pane-text-selection-search-match {
  background: rgba(86, 182, 194, 0.28);
  position: absolute;
}

.pane-text-selection-search-current {
  background: rgba(86, 182, 194, 0.52);
  box-shadow: inset 0 0 0 1px #7dd3fc;
  position: absolute;
}

.pane-text-selection-range {
  background: rgba(245, 208, 111, 0.32);
  position: absolute;
}

.pane-text-selection-cursor {
  background: rgba(245, 208, 111, 0.78);
  box-shadow: inset 0 0 0 1px #0b0d0e;
  position: absolute;
}

.pane-leaf::before {
  background: transparent;
  content: "";
  inset: 0;
  pointer-events: none;
  position: absolute;
  transition: background-color 80ms linear;
  z-index: 1;
}

.pane-leaf.pane-muted::before {
  background: rgba(5, 8, 7, 0.45);
}

.pane-node::after {
  border: 2px solid transparent;
  box-sizing: border-box;
  content: "";
  inset: 0;
  pointer-events: none;
  position: absolute;
  z-index: 2;
}

.pane-selected::after {
  border-color: #c58b32;
}

.pane-selection-active::after {
  border-color: #5b9bd5;
}

.pane-move-source::after {
  border-color: #d78700;
}

.pane-move-preview::after {
  border-color: #5faf5f;
}

.pane-move-target::after {
  border-color: #0087af;
}

.pane-focused:not(.pane-selected):not(.pane-move-source)::after {
  border-color: #3f4c48;
  border-width: 1px;
}

.pane-hierarchy-group::after {
  box-shadow: inset 0 0 0 1px rgba(91, 155, 213, 0.18);
}

.pane-hierarchy-active::after {
  box-shadow: inset 0 0 0 1px rgba(91, 155, 213, 0.5);
}

.pane-hierarchy-active::before {
  background: rgba(11, 13, 14, 0.82);
  border: 1px solid rgba(91, 155, 213, 0.65);
  border-radius: 3px;
  color: #8db7dc;
  font-size: 11px;
  line-height: 16px;
  min-width: 16px;
  padding: 0 2px;
  pointer-events: none;
  position: absolute;
  right: 3px;
  text-align: center;
  top: 3px;
  z-index: 3;
}

.pane-split-left-to-right.pane-hierarchy-active::before {
  content: "\2194";
}

.pane-split-top-to-bottom.pane-hierarchy-active::before {
  content: "\2195";
}

#workspace-footer {
  align-items: center;
  border-top: 1px solid #27302d;
  color: #9fb2ab;
  display: grid;
  font-size: 12px;
  gap: 10px;
  grid-template-columns: minmax(0, 1fr) auto auto;
  padding: 0 10px;
  position: relative;
}

#host-resources {
  align-items: center;
  display: inline-flex;
  font-size: 11px;
  font-variant-numeric: tabular-nums;
  gap: 6px;
  transition: opacity 160ms ease;
}

#host-resources.stale {
  opacity: 0.55;
}

.host-metric {
  align-items: center;
  background: #141a1b;
  border: 1px solid #27302d;
  border-radius: 3px;
  display: inline-flex;
  gap: 5px;
  height: 18px;
  padding: 0 6px;
  white-space: nowrap;
}

.host-metric-label {
  color: #7d908a;
  font-size: 10px;
  font-weight: 600;
  letter-spacing: 0.03em;
}

.host-metric-value {
  color: #d9e2df;
  min-width: 3.2ch;
  text-align: right;
}

.host-metric-track {
  background: #1d2624;
  border-radius: 2px;
  display: inline-block;
  height: 4px;
  overflow: hidden;
  width: 26px;
}

.host-metric-bar {
  background: #5ea38c;
  border-radius: 2px;
  display: block;
  height: 100%;
  transition: width 240ms ease, background-color 240ms ease;
  width: 0%;
}

.host-metric.load-warm {
  border-color: #6b5626;
}

.host-metric.load-warm .host-metric-value {
  color: #f5d06f;
}

.host-metric.load-warm .host-metric-bar {
  background: #f5d06f;
}

.host-metric.load-high {
  border-color: #7d363d;
}

.host-metric.load-high .host-metric-value {
  color: #f49da4;
}

.host-metric.load-high .host-metric-bar {
  background: #e06c75;
}

@media (max-width: 720px) {
  .host-metric-track {
    display: none;
  }
}

#footer-actions {
  align-items: center;
  display: flex;
  gap: 6px;
}

#status {
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

#fit-panes,
#ledger-toggle,
#agent-queue-toggle,
#shortcut-help,
#shortcut-reference button {
  background: #18201e;
  border: 1px solid #35443e;
  border-radius: 3px;
  color: #d9e2df;
  cursor: pointer;
  font: inherit;
  padding: 2px 6px;
}

#ledger-toggle.has-items {
  border-color: #466e60;
  color: #b7e5d5;
}

#agent-queue-toggle.has-action {
  background: #421d21;
  border-color: #a34750;
  color: #f49da4;
}

#agent-queue-toggle.has-unread {
  background: #173439;
  border-color: #3a7c87;
  color: #7cdce8;
}

#shortcut-reference {
  background: #111617;
  border: 1px solid #35443e;
  border-radius: 6px;
  box-sizing: border-box;
  color: #d9e2df;
  font-size: 12px;
  line-height: 1.45;
  max-height: calc(100dvh - 36px);
  overflow: auto;
  padding: 14px 16px;
  width: min(820px, calc(100vw - 24px));
}

#shortcut-reference::backdrop {
  background: rgba(0, 0, 0, 0.55);
}

#shortcut-reference-header {
  align-items: flex-start;
  border-bottom: 1px solid #232c29;
  display: flex;
  gap: 12px;
  justify-content: space-between;
  margin-bottom: 12px;
  padding-bottom: 10px;
}

#shortcut-reference-title-group {
  min-width: 0;
}

#shortcut-reference h2 {
  color: #e6efec;
  font-size: 14px;
  margin: 0;
}

#shortcut-reference-hint {
  color: #8fa39c;
  font-size: 12px;
  margin: 4px 0 0;
}

#shortcut-reference-grid {
  display: grid;
  gap: 12px;
  grid-template-columns: repeat(2, minmax(0, 1fr));
}

@media (max-width: 680px) {
  #shortcut-reference-grid {
    grid-template-columns: minmax(0, 1fr);
  }
}

.shortcut-group {
  background: #141a1b;
  border: 1px solid #242e2b;
  border-radius: 5px;
  padding: 10px 12px;
}

.shortcut-group h3 {
  border-bottom: 1px solid #232c29;
  color: #e6efec;
  font-size: 11px;
  letter-spacing: 0.04em;
  margin: 0 0 8px;
  padding-bottom: 5px;
  text-transform: uppercase;
}

#shortcut-reference dl {
  align-items: baseline;
  display: grid;
  gap: 6px 12px;
  grid-template-columns: max-content minmax(0, 1fr);
  margin: 0;
}

#shortcut-reference dt {
  white-space: nowrap;
}

#shortcut-reference dd {
  color: #c5d1cd;
  margin: 0;
}

#shortcut-reference kbd,
#agent-prompt-composer kbd {
  background: #18201e;
  border: 1px solid #35443e;
  border-radius: 3px;
  color: #e6efec;
  font: inherit;
  font-size: 11px;
  padding: 1px 5px;
}

#agent-prompt-composer {
  background: #111617;
  border: 1px solid #3a4c46;
  border-radius: 8px;
  box-sizing: border-box;
  color: #d9e2df;
  display: none;
  flex-direction: column;
  gap: 10px;
  max-height: calc(100dvh - 48px);
  padding: 14px 16px;
  width: min(760px, calc(100vw - 28px));
}

#agent-prompt-composer[open] {
  display: flex;
}

#agent-prompt-composer::backdrop {
  background: rgba(0, 0, 0, 0.6);
}

#agent-composer-header {
  align-items: center;
  border-bottom: 1px solid #232c29;
  display: flex;
  gap: 12px;
  justify-content: space-between;
  padding-bottom: 8px;
}

#agent-composer-title-group {
  align-items: baseline;
  display: flex;
  gap: 10px;
}

#agent-composer-title-group h2 {
  color: #e6efec;
  font-size: 14px;
  margin: 0;
}

#agent-composer-target {
  color: #8fa39c;
  font-size: 12px;
}

#agent-composer-providers {
  display: flex;
  gap: 5px;
}

.composer-provider-pill {
  background: #18201e;
  border: 1px solid #35443e;
  border-radius: 4px;
  color: #b7c7c1;
  cursor: pointer;
  font: inherit;
  font-size: 11px;
  padding: 3px 8px;
}

.composer-provider-pill.active {
  background: #223b34;
  border-color: #5ea38c;
  color: #eef7f4;
  font-weight: 600;
}

#agent-composer-meta {
  color: #9fb2ab;
  font-size: 11px;
}

#agent-prompt-input {
  background: #0b0d0e;
  border: 1px solid #303d38;
  border-radius: 5px;
  color: #d9e2df;
  font: inherit;
  font-size: 13px;
  line-height: 1.45;
  min-height: 200px;
  padding: 10px;
  resize: vertical;
  width: 100%;
  box-sizing: border-box;
}

#agent-prompt-input:focus {
  border-color: #5ea38c;
  outline: none;
}

#agent-composer-footer {
  align-items: center;
  display: flex;
  gap: 10px;
  justify-content: space-between;
}

#agent-composer-hint {
  color: #8fa39c;
  font-size: 11px;
}

#agent-composer-actions {
  display: flex;
  gap: 8px;
}

#agent-composer-cancel,
#agent-composer-paste-only,
#agent-composer-send {
  background: #18201e;
  border: 1px solid #35443e;
  border-radius: 4px;
  color: #d9e2df;
  cursor: pointer;
  font: inherit;
  font-size: 12px;
  padding: 5px 12px;
}

#agent-composer-send {
  background: #234239;
  border-color: #5ea38c;
  color: #f0f8f5;
  font-weight: 600;
}

.pane-mouse-selecting,
.pane-mouse-selecting * {
  cursor: text !important;
  user-select: none !important;
}

#pane-selection-toolbar {
  background: #141c1d;
  border: 1px solid #3d524b;
  border-radius: 6px;
  box-shadow: 0 6px 18px rgba(0, 0, 0, 0.55);
  display: inline-flex;
  gap: 4px;
  padding: 3px;
  position: fixed;
  z-index: 40;
}

#pane-selection-toolbar[hidden] {
  display: none;
}

#pane-selection-copy-btn {
  background: #234239;
  border: 1px solid #5ea38c;
  border-radius: 4px;
  color: #f0f8f5;
  cursor: pointer;
  font: inherit;
  font-size: 12px;
  font-weight: 600;
  line-height: 1.25;
  padding: 4px 10px;
}

#pane-selection-copy-btn:hover {
  background: #2c5247;
  border-color: #74bda4;
}

#pane-selection-copy-btn.copied {
  background: #1e3d2f;
  border-color: #6bc49c;
  color: #b7f5d8;
}

#pane-context-menu {
  background: #111617;
  border: 1px solid #35443e;
  border-radius: 6px;
  box-shadow: 0 8px 24px rgba(0, 0, 0, 0.65);
  display: flex;
  flex-direction: column;
  gap: 2px;
  min-width: 168px;
  padding: 4px;
  position: fixed;
  z-index: 45;
}

#pane-context-menu[hidden] {
  display: none;
}

#pane-context-menu button[role="menuitem"] {
  align-items: center;
  background: transparent;
  border: 1px solid transparent;
  border-radius: 4px;
  color: #d9e2df;
  cursor: pointer;
  display: flex;
  font: inherit;
  font-size: 12px;
  gap: 16px;
  justify-content: space-between;
  padding: 5px 8px;
  text-align: left;
  width: 100%;
}

#pane-context-menu button[role="menuitem"]:hover:not(:disabled),
#pane-context-menu button[role="menuitem"]:focus-visible:not(:disabled) {
  background: #1d2d29;
  border-color: #46665b;
  color: #f0f8f5;
  outline: none;
}

#pane-context-menu button[role="menuitem"]:disabled {
  color: #5f706a;
  cursor: default;
}

#pane-context-menu kbd {
  color: #8fa39c;
  font: inherit;
  font-size: 11px;
}

#pane-context-menu button[role="menuitem"]:disabled kbd {
  color: #4b5954;
}

.agent-row-provenance {
  display: flex;
  flex-wrap: wrap;
  gap: 4px;
}

.agent-provenance-chip {
  background: #192623;
  border: 1px solid #2e453e;
  border-radius: 3px;
  color: #9bc8b8;
  font-size: 10px;
  padding: 0 5px;
}

.agent-provenance-ledger {
  background: #222938;
  border: 1px solid #3d5274;
  border-radius: 3px;
  color: #a9c7f5;
  cursor: pointer;
  font: inherit;
  font-size: 10px;
  padding: 0 5px;
}

.agent-provenance-ledger:hover {
  background: #2b3850;
  border-color: #5b7eb3;
}

#ledger-side-pane {
  background: #0f1314;
  border-right: 1px solid #27302d;
  display: none;
  flex-direction: column;
  font-size: 12px;
  overflow: hidden;
}

#workspace-body.ledger-side-pane-open #ledger-side-pane {
  display: flex;
}

#ledger-header {
  align-items: center;
  border-bottom: 1px solid #232c29;
  display: flex;
  gap: 8px;
  justify-content: space-between;
  padding: 8px 10px;
}

#ledger-title-group {
  align-items: baseline;
  display: flex;
  gap: 8px;
  min-width: 0;
}

#ledger-title {
  color: #e6efec;
  font-weight: 600;
}

#ledger-summary {
  color: #8fa39c;
  font-size: 11px;
}

#ledger-header-actions {
  display: flex;
  gap: 4px;
}

#ledger-header-actions button,
#ledger-form-actions button,
.ledger-filter-btn,
#ledger-repo-scope,
.ledger-action-btn,
.ledger-mode-pill,
.ledger-provider-pill,
.ledger-tray-mode-pill,
#ledger-dispatch-actions button {
  background: #18201e;
  border: 1px solid #303d38;
  border-radius: 3px;
  color: #d9e2df;
  cursor: pointer;
  font: inherit;
  font-size: 11px;
  padding: 2px 6px;
}

#ledger-header-actions button:hover,
.ledger-filter-btn:hover,
#ledger-repo-scope:hover,
.ledger-action-btn:hover {
  background: #232f2c;
  border-color: #4b6159;
}

#ledger-notice {
  background: #1a2824;
  border-bottom: 1px solid #396154;
  color: #a9e0cc;
  font-size: 11px;
  padding: 6px 10px;
}

#ledger-notice[hidden],
#ledger-form[hidden],
#ledger-dispatch-discussion-note[hidden],
#ledger-dispatch-provider-section[hidden],
#ledger-dispatch-new-tray-fields[hidden],
#ledger-dispatch-existing-tray-fields[hidden] {
  display: none;
}

#ledger-form {
  background: #121819;
  border-bottom: 1px solid #232c29;
  display: flex;
  flex-direction: column;
  gap: 6px;
  padding: 8px;
}

.ledger-form-row,
.ledger-form-split {
  display: flex;
  gap: 6px;
}

#ledger-form input,
#ledger-form textarea,
#ledger-form select,
#ledger-search-input,
#ledger-sort-select,
.ledger-inline-score-input,
#ledger-dispatch-dialog input,
#ledger-dispatch-dialog select,
#ledger-dispatch-dialog textarea {
  background: #0b0d0e;
  border: 1px solid #303d38;
  border-radius: 3px;
  box-sizing: border-box;
  color: #d9e2df;
  font: inherit;
  font-size: 12px;
  min-width: 0;
  padding: 4px 6px;
  width: 100%;
}

#ledger-form input:focus,
#ledger-form textarea:focus,
#ledger-form select:focus,
#ledger-search-input:focus,
#ledger-sort-select:focus,
.ledger-inline-score-input:focus,
#ledger-dispatch-dialog input:focus,
#ledger-dispatch-dialog select:focus,
#ledger-dispatch-dialog textarea:focus {
  border-color: #5ea38c;
  outline: none;
}

#ledger-sort-select {
  font-size: 11px;
  padding: 3px 6px;
}

#ledger-form-actions {
  display: flex;
  gap: 6px;
  justify-content: flex-end;
}

#ledger-form-submit,
.ledger-action-primary,
#ledger-dispatch-launch {
  background: #234239 !important;
  border-color: #5ea38c !important;
  color: #f0f8f5 !important;
  font-weight: 600;
}

.ledger-action-danger {
  border-color: #7d363d !important;
  color: #f4b7bd !important;
}

#ledger-filters {
  border-bottom: 1px solid #1d2523;
  display: flex;
  flex-direction: column;
  gap: 6px;
  padding: 8px;
}

#ledger-status-tabs {
  display: grid;
  gap: 4px;
  grid-template-columns: repeat(4, minmax(0, 1fr));
}

.ledger-filter-btn.active,
#ledger-repo-scope.active,
.ledger-mode-pill.active,
.ledger-provider-pill.active,
.ledger-tray-mode-pill.active {
  background: #223b34;
  border-color: #5ea38c;
  color: #eef7f4;
  font-weight: 600;
}

.ledger-filter-row {
  display: flex;
  gap: 4px;
}

#ledger-repo-scope {
  flex: 0 0 auto;
  white-space: nowrap;
}

#ledger-list {
  display: flex;
  flex: 1 1 auto;
  flex-direction: column;
  gap: 6px;
  overflow-y: auto;
  padding: 8px;
}

.ledger-empty {
  color: #7d908a;
  line-height: 1.45;
  padding: 12px 6px;
}

.ledger-card {
  background: #141a1b;
  border: 1px solid #242e2b;
  border-left: 3px solid #4d6b61;
  border-radius: 4px;
  display: flex;
  flex-direction: column;
  gap: 5px;
  padding: 7px 8px;
}

.ledger-card.ledger-status-in_progress {
  border-left-color: #61afef;
}

.ledger-card.ledger-status-done {
  border-left-color: #5ea38c;
  opacity: 0.8;
}

.ledger-card.ledger-status-archived {
  border-left-color: #394441;
  opacity: 0.65;
}

.ledger-card.ledger-card-highlighted {
  border-color: #5ea38c;
  box-shadow: inset 0 0 0 1px #5ea38c;
}

.ledger-card-top {
  align-items: center;
  display: flex;
  justify-content: space-between;
}

.ledger-card-badges {
  align-items: center;
  display: flex;
  flex-wrap: wrap;
  gap: 4px;
}

.ledger-id-badge {
  color: #8fa39c;
  font-size: 10px;
  font-weight: 600;
}

.ledger-status-badge {
  background: #1d2c28;
  border-radius: 3px;
  color: #a9e0cc;
  font-size: 10px;
  font-weight: 600;
  padding: 1px 5px;
  text-transform: uppercase;
}

.ledger-status-in_progress .ledger-status-badge {
  background: #172b3d;
  color: #82c4f8;
}

.ledger-status-done .ledger-status-badge {
  background: #1a3128;
  color: #86d9b3;
}

.ledger-status-archived .ledger-status-badge {
  background: #1e2324;
  color: #7d8d88;
}

.ledger-author-badge {
  background: #232a33;
  border-radius: 3px;
  color: #b7c8e0;
  font-size: 10px;
  padding: 1px 5px;
}

.ledger-repo-badge {
  background: #1c2422;
  border: 1px solid #2b3834;
  border-radius: 3px;
  color: #a8bbb4;
  font-size: 10px;
  padding: 0 5px;
}

.ledger-card-title {
  color: #e6efec;
  font-size: 12px;
  font-weight: 600;
  line-height: 1.35;
  overflow-wrap: anywhere;
}

.ledger-card-details {
  color: #9fb2ab;
  font-size: 11px;
  line-height: 1.35;
  white-space: pre-wrap;
  word-break: break-word;
}

.ledger-card-tags {
  display: flex;
  flex-wrap: wrap;
  gap: 4px;
}

.ledger-tag {
  background: #182122;
  border-radius: 3px;
  color: #84b4c4;
  font-size: 10px;
  padding: 1px 4px;
}

.ledger-priority-badge {
  background: #172d28;
  border: 1px solid #3c7063;
  border-radius: 3px;
  color: #9ce0cb;
  cursor: pointer;
  flex: 0 0 auto;
  font: inherit;
  font-size: 10px;
  font-weight: 700;
  padding: 1px 6px;
  white-space: nowrap;
}

.ledger-priority-badge.ledger-priority-high {
  background: #332714;
  border-color: #8a6428;
  color: #f6cf7f;
}

.ledger-priority-badge.ledger-priority-low {
  background: #1d2224;
  border-color: #333c3f;
  color: #95a4a8;
}

.ledger-card-scores {
  display: flex;
  flex-wrap: wrap;
  gap: 4px;
}

.ledger-score-chip {
  align-items: center;
  background: #171e22;
  border: 1px solid #2b3840;
  border-radius: 3px;
  color: #b4c8d4;
  display: inline-flex;
  font-size: 10px;
  gap: 4px;
  padding: 1px 5px;
}

.ledger-score-chip.ledger-score-chip-human {
  background: #1a2a27;
  border-color: #3f6d61;
  color: #b5e6d7;
}

.ledger-score-clear-btn {
  background: transparent;
  border: 0;
  color: inherit;
  cursor: pointer;
  font: inherit;
  font-size: 11px;
  line-height: 1;
  opacity: 0.7;
  padding: 0 1px;
}

.ledger-score-clear-btn:hover {
  opacity: 1;
}

.ledger-inline-score-form {
  align-items: center;
  background: #101516;
  border: 1px solid #2b3834;
  border-radius: 3px;
  display: flex;
  gap: 4px;
  padding: 4px 6px;
}

.ledger-inline-score-label {
  color: #9fb2ab;
  flex: 0 0 auto;
  font-size: 11px;
}

.ledger-inline-score-input {
  flex: 1 1 64px;
  font-size: 11px !important;
  max-width: 88px;
  padding: 2px 5px !important;
}

.ledger-card-link {
  align-items: center;
  background: #111718;
  border: 1px solid #222e2a;
  border-radius: 3px;
  display: flex;
  gap: 6px;
  justify-content: space-between;
  padding: 3px 6px;
}

.ledger-card-link-text {
  color: #82c4f8;
  font-size: 11px;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.ledger-card-actions {
  display: flex;
  flex-wrap: wrap;
  gap: 4px;
  padding-top: 2px;
}

#ledger-dispatch-dialog {
  background: #111617;
  border: 1px solid #3a4c46;
  border-radius: 8px;
  box-sizing: border-box;
  color: #d9e2df;
  display: none;
  flex-direction: column;
  gap: 10px;
  max-height: calc(100dvh - 48px);
  padding: 14px 16px;
  width: min(720px, calc(100vw - 28px));
}

#ledger-dispatch-dialog[open] {
  display: flex;
}

#ledger-dispatch-dialog::backdrop {
  background: rgba(0, 0, 0, 0.6);
}

#ledger-dispatch-header {
  align-items: center;
  border-bottom: 1px solid #232c29;
  display: flex;
  flex-wrap: wrap;
  gap: 10px;
  justify-content: space-between;
  padding-bottom: 8px;
}

#ledger-dispatch-title-group {
  align-items: baseline;
  display: flex;
  gap: 10px;
  min-width: 0;
}

#ledger-dispatch-title-group h2 {
  color: #e6efec;
  font-size: 14px;
  margin: 0;
}

#ledger-dispatch-item-label {
  color: #8fa39c;
  font-size: 12px;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

#ledger-dispatch-modes,
#ledger-dispatch-providers,
#ledger-dispatch-tray-modes {
  display: flex;
  flex-wrap: wrap;
  gap: 5px;
}

#ledger-dispatch-discussion-note {
  background: #262014;
  border: 1px solid #6b5626;
  border-radius: 4px;
  color: #f3d08a;
  font-size: 11px;
  padding: 6px 8px;
}

.ledger-dispatch-section {
  display: flex;
  flex-direction: column;
  gap: 6px;
}

.ledger-dispatch-label {
  color: #8fa39c;
  font-size: 11px;
  font-weight: 600;
  letter-spacing: 0.03em;
  text-transform: uppercase;
}

#ledger-dispatch-new-tray-fields {
  display: grid;
  gap: 6px;
  grid-template-columns: minmax(0, 1fr) minmax(0, 1fr);
}

#ledger-dispatch-prompt {
  line-height: 1.45;
  min-height: 140px;
  padding: 8px;
  resize: vertical;
}

#ledger-dispatch-footer {
  align-items: center;
  display: flex;
  gap: 10px;
  justify-content: space-between;
}

#ledger-dispatch-hint {
  color: #8fa39c;
  font-size: 11px;
}

#ledger-dispatch-dialog kbd {
  background: #18201e;
  border: 1px solid #35443e;
  border-radius: 3px;
  color: #e6efec;
  font: inherit;
  font-size: 11px;
  padding: 1px 5px;
}

#ledger-dispatch-actions {
  display: flex;
  gap: 8px;
}

#ledger-dispatch-actions button {
  font-size: 12px;
  padding: 5px 12px;
}

/* Multi-provider Discussion Panel & Dialogs */
#discussion-panel {
  background: #0d1112;
  display: flex;
  flex-direction: column;
  font-size: 13px;
  inset: 0;
  overflow: hidden;
  position: absolute;
  z-index: 2;
}

#discussion-panel[hidden],
#discussion-status-banner[hidden],
#discussion-composer-chips[hidden] {
  display: none;
}

#discussion-header {
  align-items: flex-start;
  background: #111617;
  border-bottom: 1px solid #24302c;
  display: flex;
  flex: 0 0 auto;
  flex-wrap: wrap;
  gap: 10px;
  justify-content: space-between;
  padding: 10px 14px;
}

#discussion-header-main {
  display: flex;
  flex: 1 1 320px;
  flex-direction: column;
  gap: 6px;
  min-width: 0;
}

#discussion-header-topic {
  color: #edf5f2;
  font-size: 15px;
  font-weight: 600;
  line-height: 1.3;
  margin: 0;
}

#discussion-header-meta {
  align-items: center;
  display: flex;
  flex-wrap: wrap;
  gap: 5px;
}

#discussion-header-actions {
  align-items: center;
  display: flex;
  flex-wrap: wrap;
  gap: 5px;
}

.disc-pill {
  background: #192220;
  border: 1px solid #2b3834;
  border-radius: 3px;
  color: #c2d4ce;
  font-size: 11px;
  padding: 1px 6px;
}

.disc-pill-workspace {
  max-width: 340px;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.disc-pill-priority {
  background: #352915;
  border-color: #7c5c26;
  color: #f8d483;
  font-weight: 600;
}

.disc-state-action {
  background: #36191c;
  border-color: #8f3b43;
  color: #ffb8bf;
  font-weight: 600;
}

.disc-state-unread {
  background: #172e28;
  border-color: #3f8a71;
  color: #9ff0d3;
  font-weight: 600;
}

.disc-state-working {
  background: #16293a;
  border-color: #3b71a1;
  color: #92cfff;
  font-weight: 600;
}

.disc-res-verified {
  background: #153123;
  border-color: #3a8d60;
  color: #91ebb8;
  font-weight: 600;
}

.disc-res-synthesized {
  background: #162e36;
  border-color: #3a8b9c;
  color: #93e4f5;
  font-weight: 600;
}

.disc-pill-mode {
  background: #19262f;
  border-color: #3a6178;
  color: #a6d6f2;
  font-weight: 600;
}

.disc-res-controversial {
  background: #38191d;
  border-color: #a6404a;
  color: #ffadb5;
  font-weight: 600;
}

.disc-res-pending {
  background: #2f2616;
  border-color: #826730;
  color: #f4d38a;
  font-weight: 600;
}

.disc-res-working {
  background: #182838;
  border-color: #3c6991;
  color: #95ccf7;
}

.disc-link-pill,
.disc-action-btn,
.disc-preset-pill,
.disc-option-pill,
.disc-turn-link,
.disc-decision-chip,
.disc-dialog-actions button {
  background: #18201e;
  border: 1px solid #303d38;
  border-radius: 3px;
  color: #d9e2df;
  cursor: pointer;
  font: inherit;
  font-size: 11px;
  padding: 3px 8px;
}

.disc-link-pill:hover,
.disc-action-btn:hover,
.disc-preset-pill:hover,
.disc-option-pill:hover,
.disc-turn-link:hover {
  background: #232f2c;
  border-color: #4b6159;
}

.disc-link-impl {
  background: #172a3b;
  border-color: #3e709c;
  color: #9bd2ff;
}

.disc-action-primary,
.disc-preset-pill.active,
.disc-option-pill.active {
  background: #234239 !important;
  border-color: #5ea38c !important;
  color: #f0f8f5 !important;
  font-weight: 600;
}

.disc-action-danger {
  border-color: #8a3a42 !important;
  color: #f8b8bf !important;
}

.disc-autopilot-on {
  background: #1b382f !important;
  border-color: #4f9a7d !important;
  color: #b7f5d9 !important;
  font-weight: 600;
}

.disc-autopilot-off {
  color: #9ba8a3;
}

.disc-dialog-sub-field {
  display: flex;
  flex-direction: column;
  gap: 5px;
  margin-top: 6px;
}

.disc-banner {
  border-bottom: 1px solid #26332f;
  flex: 0 0 auto;
  font-size: 12px;
  padding: 7px 14px;
}

.disc-banner-working {
  background: #132230;
  border-bottom-color: #2f5578;
  color: #9ed2fc;
}

.disc-live-dot {
  animation: disc-live-pulse 1.4s ease-in-out infinite;
  background: #67c3ff;
  border-radius: 999px;
  display: inline-block;
  height: 7px;
  margin-right: 7px;
  vertical-align: middle;
  width: 7px;
}

@keyframes disc-live-pulse {
  0%, 100% {
    opacity: 0.35;
    transform: scale(0.85);
  }
  50% {
    opacity: 1;
    transform: scale(1.1);
  }
}

.disc-live-activity {
  color: #d6ecff;
  font-family: ui-monospace, SFMono-Regular, Menlo, Monaco, Consolas, monospace;
  font-size: 11px;
  margin-top: 4px;
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.disc-live-trail {
  color: #88b5d6;
  display: flex;
  flex-direction: column;
  font-family: ui-monospace, SFMono-Regular, Menlo, Monaco, Consolas, monospace;
  font-size: 10.5px;
  gap: 2px;
  margin-top: 4px;
  padding-left: 12px;
}

.disc-live-trail-item {
  overflow: hidden;
  text-overflow: ellipsis;
  white-space: nowrap;
}

.disc-banner-warn {
  background: #272013;
  border-bottom-color: #6b5323;
  color: #f3d08a;
}

.disc-banner-alert {
  background: #2d1619;
  border-bottom-color: #85363e;
  color: #f8b8bf;
}

.disc-banner-info {
  background: #15211e;
  color: #bfe0d4;
}

.disc-diag-details {
  margin-top: 6px;
}

.disc-diag-details summary {
  cursor: pointer;
  font-size: 11px;
  font-weight: 600;
}

.disc-diag-details pre {
  background: #090c0d;
  border: 1px solid #283330;
  border-radius: 4px;
  color: #d6c5c7;
  font-size: 11px;
  margin: 4px 0 0;
  max-height: 180px;
  overflow: auto;
  padding: 6px 8px;
  white-space: pre-wrap;
  word-break: break-word;
}

#discussion-body {
  display: flex;
  flex: 1 1 auto;
  flex-direction: column;
  gap: 14px;
  min-height: 0;
  overflow-y: auto;
  padding: 14px 16px;
}

.disc-section {
  background: #121718;
  border: 1px solid #222d2a;
  border-radius: 6px;
  display: flex;
  flex-direction: column;
  gap: 8px;
  padding: 12px 14px;
}

.disc-section-title {
  color: #9dc7b8;
  font-size: 12px;
  font-weight: 700;
  letter-spacing: 0.04em;
  margin: 0;
  text-transform: uppercase;
}

.disc-brief-body {
  color: #e6efec;
  line-height: 1.5;
  white-space: pre-wrap;
  word-break: break-word;
}

.disc-subhead {
  color: #8fa39c;
  font-size: 11px;
  font-weight: 600;
  margin-top: 4px;
  text-transform: uppercase;
}

.disc-list {
  color: #cad8d3;
  margin: 0;
  padding-left: 18px;
}

.disc-list li {
  line-height: 1.4;
  margin-bottom: 2px;
}

.disc-ref-chips {
  display: flex;
  flex-wrap: wrap;
  gap: 5px;
}

.disc-ref-chip {
  background: #182122;
  border: 1px solid #283634;
  border-radius: 3px;
  color: #93c6d6;
  font-size: 11px;
  padding: 1px 6px;
}

.disc-points-list {
  display: flex;
  flex-direction: column;
  gap: 8px;
}

.disc-point {
  background: #151b1c;
  border: 1px solid #283330;
  border-left: 4px solid #6b7d77;
  border-radius: 5px;
  display: flex;
  flex-direction: column;
  gap: 6px;
  padding: 10px 12px;
}

.disc-point.disc-consensus-controversial {
  background: #1d1416;
  border-color: #5c2a30;
  border-left-color: #e0525e;
}

.disc-point.disc-consensus-pending {
  background: #1b1812;
  border-color: #544527;
  border-left-color: #d9a74a;
}

.disc-point.disc-consensus-agreed {
  background: #121c17;
  border-color: #274a37;
  border-left-color: #46b87b;
}

.disc-point.disc-consensus-synthesized {
  background: #121c20;
  border-color: #274a54;
  border-left-color: #46b2c8;
}

.disc-point-top {
  align-items: center;
  display: flex;
  gap: 8px;
  justify-content: space-between;
}

.disc-point-title-wrap {
  align-items: center;
  display: flex;
  flex-wrap: wrap;
  gap: 7px;
  min-width: 0;
}

.disc-consensus-badge {
  border-radius: 3px;
  font-size: 10px;
  font-weight: 700;
  letter-spacing: 0.03em;
  padding: 2px 6px;
  text-transform: uppercase;
}

.disc-consensus-badge-controversial {
  background: #471c22;
  color: #ffb0b8;
}

.disc-consensus-badge-pending {
  background: #3d3017;
  color: #f6d58e;
}

.disc-consensus-badge-agreed {
  background: #183d29;
  color: #92eebc;
}

.disc-consensus-badge-synthesized {
  background: #183a44;
  color: #94e6f7;
}

.disc-point-title {
  color: #eff6f4;
  font-weight: 600;
}

.disc-point-id {
  color: #829690;
  flex: 0 0 auto;
  font-size: 11px;
}

.disc-point-flags {
  display: flex;
  flex-wrap: wrap;
  gap: 5px;
}

.disc-mini-badge {
  background: #1f2927;
  border-radius: 3px;
  color: #b4c8c1;
  font-size: 10px;
  padding: 1px 5px;
}

.disc-mini-warn {
  background: #382a15;
  color: #f5cd7e;
}

.disc-point-rec {
  color: #d3e1dc;
  font-size: 12px;
  line-height: 1.4;
}

.disc-stances-list {
  display: flex;
  flex-direction: column;
  gap: 4px;
  margin-top: 2px;
}

.disc-stance-row {
  align-items: baseline;
  background: rgba(11, 14, 15, 0.55);
  border-radius: 4px;
  display: flex;
  flex-wrap: wrap;
  gap: 6px;
  padding: 5px 8px;
}

.disc-stance-provider {
  color: #e4eeea;
  font-size: 12px;
  font-weight: 600;
}

.disc-stance-badge {
  border-radius: 3px;
  font-size: 10px;
  font-weight: 700;
  padding: 1px 5px;
  text-transform: uppercase;
}

.disc-stance-badge-support {
  background: #173c28;
  color: #8ceab6;
}

.disc-stance-badge-dissent {
  background: #471d22;
  color: #ffadb6;
}

.disc-stance-rationale {
  color: #c8d6d1;
  flex: 1 1 200px;
  font-size: 12px;
  line-height: 1.4;
}

.disc-stance-alt {
  color: #f3c4c9;
  font-size: 11px;
  margin-left: 12px;
}

.disc-pending-line,
.disc-muted,
.disc-empty {
  color: #8fa39c;
  font-size: 12px;
}

.disc-decision-card {
  background: #161c1d;
  border: 1px solid #2b3834;
  border-radius: 5px;
  display: flex;
  flex-direction: column;
  gap: 6px;
  padding: 9px 11px;
}

.disc-decision-card.selected {
  border-color: #5ea38c;
  box-shadow: inset 0 0 0 1px #5ea38c;
}

.disc-decision-head {
  align-items: baseline;
  display: flex;
  gap: 7px;
}

.disc-decision-q {
  color: #edf5f2;
  font-weight: 600;
}

.disc-decision-options {
  display: flex;
  flex-wrap: wrap;
  gap: 6px;
}

.disc-trail-card {
  background: #151b1c;
  border: 1px solid #242f2c;
  border-radius: 5px;
  display: flex;
  flex-direction: column;
  gap: 4px;
  padding: 8px 10px;
}

.disc-trail-top {
  align-items: baseline;
  display: flex;
  gap: 8px;
  justify-content: space-between;
}

.disc-trail-title {
  color: #e6efec;
  font-weight: 600;
}

.disc-trail-attr {
  color: #88b5c4;
  font-size: 11px;
}

.disc-trail-summary {
  color: #c4d3ce;
  font-size: 12px;
  line-height: 1.4;
}

.disc-trail-links {
  display: flex;
  flex-wrap: wrap;
  gap: 4px;
  margin-top: 2px;
}

.disc-turn-link {
  color: #93ccf5;
  font-size: 10px;
  padding: 1px 6px;
}

.disc-nudge-item {
  background: #141b1c;
  border-left: 3px solid #5ea38c;
  border-radius: 3px;
  padding: 6px 8px;
}

.disc-nudge-meta {
  color: #8fa39c;
  font-size: 11px;
}

.disc-nudge-msg {
  color: #e6efec;
  font-size: 12px;
  margin-top: 2px;
  white-space: pre-wrap;
}

.disc-transcript-list {
  display: flex;
  flex-direction: column;
  gap: 8px;
}

.disc-turn-card {
  background: #0f1415;
  border: 1px solid #232d2a;
  border-radius: 5px;
  display: flex;
  flex-direction: column;
  gap: 5px;
  padding: 9px 11px;
}

.disc-turn-card.disc-turn-highlighted {
  border-color: #f5d06f;
  box-shadow: inset 0 0 0 1px #f5d06f;
}

.disc-turn-head {
  color: #9dd4c1;
  font-size: 11px;
  font-weight: 600;
}

.disc-turn-prose {
  color: #dce6e3;
  font-size: 12px;
  line-height: 1.45;
  white-space: pre-wrap;
  word-break: break-word;
}

.disc-turn-extra {
  color: #9db0a9;
  font-size: 11px;
}

#discussion-composer {
  background: #111617;
  border-top: 1px solid #24302c;
  display: flex;
  flex: 0 0 auto;
  flex-direction: column;
  gap: 6px;
  padding: 10px 14px;
}

#discussion-composer-chips {
  align-items: center;
  display: flex;
  flex-wrap: wrap;
  gap: 5px;
}

.disc-composer-chips-label {
  color: #8fa39c;
  font-size: 11px;
}

.disc-decision-chip {
  background: #1e352e;
  border-color: #4f8c77;
  color: #c7f0e2;
}

#discussion-composer-form {
  display: flex;
  gap: 8px;
}

#discussion-nudge-input {
  background: #0b0d0e;
  border: 1px solid #303d38;
  border-radius: 4px;
  box-sizing: border-box;
  color: #e6efec;
  flex: 1 1 auto;
  font: inherit;
  font-size: 13px;
  min-height: 48px;
  padding: 7px 9px;
  resize: vertical;
}

#discussion-nudge-input:focus {
  border-color: #5ea38c;
  outline: none;
}

#discussion-composer-right {
  display: flex;
  flex: 0 0 auto;
  flex-direction: column;
  gap: 4px;
  justify-content: space-between;
}

#discussion-nudge-send {
  background: #234239;
  border: 1px solid #5ea38c;
  border-radius: 4px;
  color: #f0f8f5;
  cursor: pointer;
  font: inherit;
  font-size: 12px;
  font-weight: 600;
  padding: 7px 14px;
}

#discussion-composer-hint {
  color: #7d908a;
  font-size: 10px;
  text-align: center;
}

.agent-discussion-badge {
  background: #1b2f2a !important;
  color: #9de8cf !important;
}

#discussion-create-dialog,
#discussion-handoff-dialog {
  background: #111617;
  border: 1px solid #3a4c46;
  border-radius: 8px;
  box-sizing: border-box;
  color: #d9e2df;
  display: none;
  flex-direction: column;
  gap: 10px;
  max-height: calc(100dvh - 48px);
  padding: 14px 16px;
  width: min(720px, calc(100vw - 28px));
}

#discussion-create-dialog[open],
#discussion-handoff-dialog[open] {
  display: flex;
}

#discussion-create-dialog::backdrop,
#discussion-handoff-dialog::backdrop {
  background: rgba(0, 0, 0, 0.6);
}

.disc-dialog-header {
  align-items: baseline;
  border-bottom: 1px solid #232c29;
  display: flex;
  flex-wrap: wrap;
  gap: 10px;
  justify-content: space-between;
  padding-bottom: 8px;
}

.disc-dialog-header h2 {
  color: #e6efec;
  font-size: 14px;
  margin: 0;
}

.disc-dialog-sub {
  color: #8fa39c;
  font-size: 12px;
}

.disc-dialog-banner {
  background: #162220;
  border: 1px solid #2d443d;
  border-radius: 4px;
  color: #a8deca;
  font-size: 11px;
  padding: 6px 9px;
}

.disc-dialog-field {
  display: flex;
  flex-direction: column;
  gap: 5px;
}

.disc-dialog-label {
  color: #8fa39c;
  font-size: 11px;
  font-weight: 600;
  letter-spacing: 0.03em;
  text-transform: uppercase;
}

#discussion-create-dialog input,
#discussion-create-dialog textarea,
#discussion-handoff-dialog textarea {
  background: #0b0d0e;
  border: 1px solid #303d38;
  border-radius: 3px;
  box-sizing: border-box;
  color: #d9e2df;
  font: inherit;
  font-size: 12px;
  padding: 6px 8px;
  width: 100%;
}

#discussion-create-dialog input:focus,
#discussion-create-dialog textarea:focus,
#discussion-handoff-dialog textarea:focus {
  border-color: #5ea38c;
  outline: none;
}

#discussion-create-mode,
#discussion-create-manager,
#discussion-create-contributors,
#discussion-create-participants,
#discussion-handoff-providers {
  display: flex;
  flex-wrap: wrap;
  gap: 6px;
}

#discussion-create-synthesis-fields[hidden],
#discussion-create-iterative-fields[hidden] {
  display: none;
}

.disc-dialog-hint {
  color: #8fa39c;
  font-size: 11px;
}

.disc-dialog-footer {
  align-items: center;
  display: flex;
  gap: 10px;
  justify-content: space-between;
}

.disc-dialog-actions {
  display: flex;
  gap: 8px;
}

.disc-dialog-actions button {
  font-size: 12px;
  padding: 5px 12px;
}

#discussion-handoff-stale {
  align-items: center;
  display: flex;
  gap: 8px;
  justify-content: space-between;
}

.disc-checkbox-row {
  align-items: center;
  color: #d9e2df;
  display: flex;
  font-size: 12px;
  gap: 8px;
}

.disc-inline-error {
  color: #f48c95;
}

.disc-review-head {
  align-items: center;
  display: flex;
  flex-wrap: wrap;
  gap: 8px;
  justify-content: space-between;
}

.disc-review-meta {
  display: flex;
  flex-wrap: wrap;
  gap: 6px;
}

.disc-review-warning {
  background: #2c171a;
  border: 1px solid #7d363d;
  border-radius: 4px;
  color: #ffb4bc;
  font-size: 12px;
  padding: 6px 9px;
}

.disc-review-notice {
  background: #242114;
  border: 1px solid #6b5626;
  border-radius: 4px;
  color: #f5d88f;
  font-size: 12px;
  padding: 6px 9px;
}

.disc-review-actions {
  display: flex;
  flex-wrap: wrap;
  gap: 8px;
  margin-top: 4px;
}
)CSS";
}

}  // namespace moe::bridge
