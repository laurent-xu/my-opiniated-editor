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

#surface,
#terminal,
#pane-root,
#worktree-overlay-background,
#agent-side-pane,
.pane-node,
.pane-terminal {
  min-height: 0;
  min-width: 0;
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
  width: 100%;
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
  gap: 12px;
  grid-template-columns: minmax(0, 1fr) auto;
  padding: 0 10px;
  position: relative;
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

#shortcut-reference kbd {
  background: #18201e;
  border: 1px solid #35443e;
  border-radius: 3px;
  color: #e6efec;
  font: inherit;
  font-size: 11px;
  padding: 1px 5px;
}
)CSS";
}

}  // namespace moe::bridge
