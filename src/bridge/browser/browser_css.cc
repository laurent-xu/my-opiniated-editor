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

#surface,
#terminal,
#pane-root,
#worktree-overlay-background,
#file-search-side-pane,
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
  grid-template-columns: repeat(3, minmax(0, 1fr));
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
.agent-row-action:hover {
  background: #232f2c;
  border-color: #4b6159;
}

#agent-side-launch-bar {
  border-bottom: 1px solid #1d2523;
  display: grid;
  gap: 6px;
  grid-template-columns: repeat(3, minmax(0, 1fr));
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
)CSS";
}

}  // namespace moe::bridge
