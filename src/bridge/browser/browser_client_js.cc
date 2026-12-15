#include "src/bridge/browser/browser_assets.h"
#include "src/bridge/browser/browser_font_families.h"
#include "src/bridge/protocol/application_message_discriminators.h"

namespace moe::bridge {

std::string browser_client_js() {
  return std::string(R"JS((async () => {
  const workspaceBodyElement = document.getElementById("workspace-body");
  const terminalElement = document.getElementById("terminal");
  const paneRootElement = document.getElementById("pane-root");
  const paneStagingElement = document.getElementById("pane-staging");
  const worktreeOverlayBackgroundElement =
    document.getElementById("worktree-overlay-background");
  const surfaceElement = document.getElementById("surface");
  const statusElement = document.getElementById("status");
  const hostResourcesElement = document.getElementById("host-resources");
  const hostCpuValueElement = document.getElementById("host-cpu-value");
  const hostCpuBarElement = document.getElementById("host-cpu-bar");
  const hostMemValueElement = document.getElementById("host-mem-value");
  const hostMemBarElement = document.getElementById("host-mem-bar");
  const hostCpuMetricElement = hostResourcesElement?.querySelector('[data-metric="cpu"]') || null;
  const hostMemMetricElement = hostResourcesElement?.querySelector('[data-metric="memory"]') || null;
  const agentSidePaneElement = document.getElementById("agent-side-pane");
  const agentSideSummaryElement = document.getElementById("agent-side-summary");
  const agentQueueListElement = document.getElementById("agent-queue-list");
  const agentSideNoticeElement = document.getElementById("agent-side-notice");
  const agentArchiveConfirmElement = document.getElementById("agent-archive-confirm");
  const agentArchiveConfirmTextElement = document.getElementById("agent-archive-confirm-text");
  const agentArchiveConfirmYesButton = document.getElementById("agent-archive-confirm-yes");
  const agentArchiveConfirmNoButton = document.getElementById("agent-archive-confirm-no");
  const agentLaunchDiscussionButton = document.getElementById("agent-launch-discussion");
  const agentOpenPickerButton = document.getElementById("agent-open-picker");
  const agentCloseSidePaneButton = document.getElementById("agent-close-side-pane");
  const agentQueueToggleButton = document.getElementById("agent-queue-toggle");
  const fitPanesButton = document.getElementById("fit-panes");
  const shortcutHelpButton = document.getElementById("shortcut-help");
  const shortcutReference = document.getElementById("shortcut-reference");

  async function awaitTerminalFont() {
    if (!document.fonts || !document.fonts.load) {
      return;
    }
    try {
      await document.fonts.load('14px )JS") +
         browser::PRIMARY_TERMINAL_FONT_FAMILY + R"JS(', "\ue0b0");
      await document.fonts.ready;
    } catch (error) {
      return;
    }
  }

  await awaitTerminalFont();

  function terminalOptions(transparent = false) {
    return {
      allowTransparency: transparent,
      cursorBlink: true,
      convertEol: false,
      customGlyphs: true,
      fontFamily: ')JS" +
         browser::TERMINAL_FONT_FAMILY + R"JS(',
      fontSize: 14,
      lineHeight: 1.15,
      theme: {
        background: transparent ? "rgba(0, 0, 0, 0)" : "#0b0d0e",
        foreground: "#d9e2df",
        cursor: "#f5d06f"
      }
    };
  }

  const terminal = new Terminal(terminalOptions(true));
  const fitAddon = new FitAddon.FitAddon();
  terminal.loadAddon(fitAddon);
  terminal.open(terminalElement);
  try {
    const webglAddon = new WebglAddon.WebglAddon();
    webglAddon.onContextLoss(() => {
      webglAddon.dispose();
    });
    terminal.loadAddon(webglAddon);
  } catch (error) {
    console.warn("WebGL terminal renderer unavailable", error);
  }

  const encoder = new TextEncoder();
  const decoder = new TextDecoder();
  const statusDecoder = new TextDecoder();
  const paneIdentityDecoder = new TextDecoder();
  const protocol = window.location.protocol === "https:" ? "wss:" : "ws:";
  const socket = new WebSocket(`${protocol}//${window.location.host}/ws`, "workspace-pty");
  socket.binaryType = "arraybuffer";
  let connectionState = "connecting";
  let activeTrayKey = "anonymous:1";
  let activeTrayLabel = "tray 1";
  let worktreeControls = null;
  let activeOverlay = "none";
  let paneMode = "none";
  let paneSelectedNodes = 0;
  let agentQueue = null;
  let armedArchiveConfirm = null;
  let lastUnresolvedArchiveKey = null;
  let clipboardStatus = null;
  let ledgerStatus = null;
  let latestRepositories = [];
  let latestRepositoryNicknames = {};
  let latestTrays = [];
  let hostResources = { cpuPercent: null, memoryPercent: null };
  let clipboardExtensionConnected = false;
  let worktreeLaunchProvider = null;
  let sidePaneWasOpen = true;
  let lastReportedVisibilityKey = null;
  let escapeHeld = false;
  let escapeUsed = false;
  const heldShortcutKeys = new Set();
  let activePaneView = null;
  let renderedPaneLayoutKey = null;
  let worktreeOverlayStartRow = null;
  let localNotice = null;
  let localNoticeTimer = null;
  let pendingDesktopClaimUntil = 0;
  const paneTerminals = new Map();
  const knownPaneSizes = new Map();
)JS" + browser_text_selection_js() +
         browser_mouse_selection_js() + browser_side_panels_js() + browser_ledger_js() +
         browser_discussion_js() +
         R"JS(
  function focusedPaneRecord() {
    if (activePaneView === null) {
      return null;
    }
    return paneTerminals.get(paneTerminalKey(activeTrayKey, activePaneView.focusedPane)) || null;
  }

  const paneTextSelection = createPaneTextSelectionController({
    getFocusedPaneRecord: focusedPaneRecord,
    onStatusChange: () => renderStatus(),
    onExit: () => focusActiveTerminal(),
    onRecordSearch: (query) => sendClipboardAction({ action: "recordSelectionSearch", text: query }),
  });

  const paneMouseSelection = createPaneMouseSelectionController({
    paneRootElement,
    paneTerminals,
    getFocusedPaneRecord: focusedPaneRecord,
    canInteractWithPanes: () =>
      activeOverlay === "none" && paneMode === "none" &&
      !agentQueue?.pendingArchiveSessionId && !agentQueue?.pendingArchiveDiscussionId &&
      !discussionPanel.isOpen() && activePaneView !== null,
    paneTextSelection,
    sendClipboardAction: (payload) => sendClipboardAction(payload),
    sendPaneFocus: (record) => {
      if (activePaneView !== null && record && record.trayKey === activeTrayKey &&
          record.paneId !== activePaneView.focusedPane) {
        sendPaneFocus(record);
      }
    },
    focusActiveTerminal: () => focusActiveTerminal(),
  });

  const KeyActionType = Object.freeze({
    PASS_TO_XTERM: "passToXterm",
    CONSUME: "consume",
    SWITCH_TRAY: "switchTray",
    FIT_DISPLAY: "fitDisplay",
    SHOW_SHORTCUTS: "showShortcuts",
    TOGGLE_WORKTREE_MANAGER: "toggleWorktreeManager",
    WORKTREE_PICKER_COMMAND: "worktreePickerCommand",
    WORKTREE_OVERLAY_NAVIGATION: "worktreeOverlayNavigation",
    PANE_ACTION: "paneAction",
    AGENT_ACTION: "agentAction",
    CLIPBOARD_ACTION: "clipboardAction",
    FILE_SEARCH_ACTION: "fileSearchAction",
    LEDGER_ACTION: "ledgerAction",
    DISCUSSION_ACTION: "discussionAction",
    ENTER_TEXT_SELECTION: "enterTextSelection",
    SCROLL_PANE: "scrollPane",
    TERMINAL_INPUT: "terminalInput",
  });
  const BrowserToBridgeDiscriminator = Object.freeze({
    TERMINAL_INPUT: ")JS" +
         protocol::browser_to_bridge_discriminator::TERMINAL_INPUT + R"JS(",
    RESIZE: ")JS" +
         protocol::browser_to_bridge_discriminator::RESIZE + R"JS(",
    SWITCH_ANONYMOUS_TRAY: ")JS" +
         protocol::browser_to_bridge_discriminator::SWITCH_ANONYMOUS_TRAY + R"JS(",
    TOGGLE_WORKTREE_OVERLAY: ")JS" +
         protocol::browser_to_bridge_discriminator::TOGGLE_WORKTREE_OVERLAY + R"JS(",
    PANE_INPUT: ")JS" +
         protocol::browser_to_bridge_discriminator::PANE_INPUT + R"JS(",
    WORKTREE_PICKER_ACTION: ")JS" +
         protocol::browser_to_bridge_discriminator::WORKTREE_PICKER_ACTION + R"JS(",
    OVERLAY_NAVIGATION: ")JS" +
         protocol::browser_to_bridge_discriminator::OVERLAY_NAVIGATION + R"JS(",
    PANE_ACTION: ")JS" +
         protocol::browser_to_bridge_discriminator::PANE_ACTION + R"JS(",
    PANE_RESIZE: ")JS" +
         protocol::browser_to_bridge_discriminator::PANE_RESIZE + R"JS(",
    ESCAPE: ")JS" +
         protocol::browser_to_bridge_discriminator::ESCAPE + R"JS(",
    AGENT_ACTION: ")JS" +
         protocol::browser_to_bridge_discriminator::AGENT_ACTION + R"JS(",
    PANE_FOCUS: ")JS" +
         protocol::browser_to_bridge_discriminator::PANE_FOCUS + R"JS(",
    CLIPBOARD_ACTION: ")JS" +
         protocol::browser_to_bridge_discriminator::CLIPBOARD_ACTION + R"JS(",
    FILE_SEARCH_ACTION: ")JS" +
         protocol::browser_to_bridge_discriminator::FILE_SEARCH_ACTION + R"JS(",
    USER_ACTIVITY: ")JS" +
         protocol::browser_to_bridge_discriminator::USER_ACTIVITY + R"JS(",
    LEDGER_ACTION: ")JS" +
         protocol::browser_to_bridge_discriminator::LEDGER_ACTION + R"JS(",
    DISCUSSION_ACTION: ")JS" +
         protocol::browser_to_bridge_discriminator::DISCUSSION_ACTION + R"JS(",
  });
  const BridgeToBrowserDiscriminator = Object.freeze({
    TERMINAL_OUTPUT: ")JS" +
         protocol::bridge_to_browser_discriminator::TERMINAL_OUTPUT + R"JS(",
    PARENT_STATUS: ")JS" +
         protocol::bridge_to_browser_discriminator::PARENT_STATUS + R"JS(",
    PANE_OUTPUT: ")JS" +
         protocol::bridge_to_browser_discriminator::PANE_OUTPUT + R"JS(",
    CLIPBOARD_SYNC: ")JS" +
         protocol::bridge_to_browser_discriminator::CLIPBOARD_SYNC + R"JS(",
    UI_EVENT: ")JS" +
         protocol::bridge_to_browser_discriminator::UI_EVENT + R"JS(",
  });

  function formatAgentSummary(counts) {
    if (!counts) {
      return null;
    }
    return `Agents ${counts.agents} | Working ${counts.working} | Action ${counts.action} | Unread ${counts.unread}`;
  }

  function showLocalNotice(text) {
    localNotice = text || null;
    if (localNoticeTimer !== null) {
      clearTimeout(localNoticeTimer);
      localNoticeTimer = null;
    }
    if (localNotice !== null) {
      localNoticeTimer = setTimeout(() => {
        localNotice = null;
        localNoticeTimer = null;
        renderStatus();
      }, 2500);
    }
    renderStatus();
  }

  function renderStatus() {
    const parts = [connectionState, activeTrayLabel];
    const counts = agentQueue?.counts;
    if (counts && counts.agents > 0) {
      parts.push(formatAgentSummary(counts));
    }
    if (activeOverlay === "searchEditor") {
      parts.push(
        "Search Editor (Vim)",
        ":wq / ZZ apply to / search; :cq cancel; Hold Esc + P paste",
      );
    } else if (activeOverlay === "searchHistory") {
      parts.push("Search History", "Enter jump to match; Up/Down navigate; Esc cancel");
    } else if (paneTextSelection.isActive()) {
      parts.push(paneTextSelection.statusText());
    } else if (agentQueue?.pendingArchiveSessionId) {
      const label = armedArchiveConfirm && armedArchiveConfirm.kind === "agent"
        ? armedArchiveConfirm.sessionId
        : agentQueue.pendingArchiveSessionId;
      parts.push(
        armedArchiveConfirm?.replaced
          ? `Archive target changed to agent ${label} \u2014 press Y twice to confirm; N or Esc cancel`
          : `Archive working agent ${label}? Y confirm; N or Esc cancel`,
      );
    } else if (agentQueue?.pendingArchiveDiscussionId) {
      const label = armedArchiveConfirm && armedArchiveConfirm.kind === "discussion"
        ? (armedArchiveConfirm.topic
            ? `"${armedArchiveConfirm.topic}" (${armedArchiveConfirm.discussionId})`
            : armedArchiveConfirm.discussionId)
        : agentQueue.pendingArchiveDiscussionId;
      parts.push(
        armedArchiveConfirm?.replaced
          ? `Archive target changed to ${label} \u2014 press Y twice to confirm; N or Esc cancel`
          : `Archive working discussion ${label}? Y confirm; N or Esc cancel`,
      );
    } else if (activeOverlay === "clipboardPicker") {
      parts.push(
        "Clipboard",
        "Enter paste; Hold Esc + Y promote to top; Hold Esc + G/O/L/I quote; Esc close",
      );
    } else if (activeOverlay === "ledgerPicker") {
      const isAll = ledgerStatus?.pickerView === "all";
      parts.push(
        `Ledger Picker (${isAll ? "All" : "Active"})`,
        "Enter dispatch; Tab Active/All; Hold Esc + O/G/L quick-dispatch; Hold Esc + J jump; Hold Esc + D done; Hold Esc + X archive; Esc close",
      );
    } else if (activeOverlay === "agentPicker") {
      const isArchive = agentQueue?.pickerView === "archive";
      const isSendQuote = agentQueue?.pickerMode === "sendQuote";
      parts.push(
        `${isSendQuote ? "Send Quote to Agent or Discussion" : "Agents"} (${isArchive ? "Archive" : "Recent"})`,
        isSendQuote
          ? "Enter send quote to session or discussion; Tab Recent/Archive; Esc cancel"
          : (isArchive
              ? "Tab Recent; Enter resume; Esc close"
              : "Tab Archive; Hold Esc + S priority; Hold Esc + Up/Down reorder; Hold Esc + X archive; Esc close"),
      );
    } else if (activeOverlay === "worktreeManagement") {
      parts.push(
        worktreeLaunchProvider
          ? `Select tray to launch ${worktreeLaunchProvider}`
          : "Worktrees",
      );
      if (worktreeControls?.running) {
        parts.push("Git operation in progress");
      } else if (worktreeControls?.confirming) {
        parts.push("Y confirm; Enter or Esc cancel");
      } else {
        parts.push("Esc close; Tab / Shift+Tab switch sections");
        if (worktreeControls?.canClear) {
          parts.push("Hold Esc + C clear tray and stop its panes");
        }
        if (worktreeControls?.canRemove) {
          parts.push("Hold Esc + D remove worktree from disk and registry");
        }
      }
    } else if (paneMode === "closeConfirm") {
      parts.push("Close last pane and clear this tray? Enter close; Esc cancel");
    } else if (paneMode === "selection") {
      parts.push(`${paneSelectedNodes} selected`, "Arrows extend; hold Esc + [ or ] for group; Esc cancel");
    } else if (paneMode === "moveTarget") {
      parts.push("Arrows choose move target; Enter lock; hold Esc + S swap; Esc cancel");
    } else if (paneMode === "moveDrop") {
      parts.push("Arrows choose side; Enter apply move; Esc cancel");
    } else if (paneMode === "swapTarget") {
      parts.push("Arrows choose swap target; Enter swap; hold Esc + S move; Esc cancel");
    } else if (localNotice) {
      parts.push(localNotice);
    } else if (clipboardStatus?.notice) {
      parts.push(clipboardStatus.notice);
    } else if (agentQueue?.notice) {
      parts.push(agentQueue.notice);
    } else if (ledgerStatus?.notice) {
      parts.push(ledgerStatus.notice);
    } else {
      parts.push("Hold Esc + W Worktrees; Q Queue; C Clipboard; T Select; Y/P Copy/Paste");
    }
    statusElement.textContent = parts.join(" | ");
    const activeWorktreePath = activeTrayKey.startsWith("worktree:")
      ? activeTrayKey.slice("worktree:".length)
      : "";
    statusElement.title = activeWorktreePath
      ? `${activeWorktreePath} | ${statusElement.textContent}`
      : statusElement.textContent;

    const actionCount = counts?.action || 0;
    const unreadCount = counts?.unread || 0;
    const activeCount = counts?.agents || 0;
    agentQueueToggleButton.classList.toggle("has-action", actionCount > 0);
    agentQueueToggleButton.classList.toggle("has-unread", actionCount === 0 && unreadCount > 0);
    agentQueueToggleButton.textContent = activeCount > 0 ? `Queue (${activeCount})` : "Queue";
    const sidePaneOpen = agentQueue ? Boolean(agentQueue.sidePaneOpen) : sidePaneWasOpen;
    agentQueueToggleButton.setAttribute("aria-expanded", String(sidePaneOpen));
  }

  function archiveTargetKey(target) {
    if (!target) {
      return null;
    }
    if (target.kind === "discussion") {
      return `discussion:${target.discussionId}:${target.generation}`;
    }
    return `agent:${target.sessionId}:${target.generation}`;
  }

  function renderAgentSidePane() {
    const isOpen = Boolean(agentQueue?.sidePaneOpen);
    workspaceBodyElement.classList.toggle("agent-side-pane-open", isOpen);
    agentSidePaneElement.setAttribute("aria-hidden", String(!isOpen));

    const counts = agentQueue?.counts || { agents: 0, working: 0, action: 0, unread: 0 };
    agentSideSummaryElement.textContent =
      `W:${counts.working} A:${counts.action} U:${counts.unread}`;

    if (agentQueue?.notice) {
      agentSideNoticeElement.textContent = agentQueue.notice;
      agentSideNoticeElement.hidden = false;
    } else {
      agentSideNoticeElement.hidden = true;
    }
    const pendingDiscId = agentQueue?.pendingArchiveDiscussionId || "";
    const pendingDiscGen = Number(agentQueue?.pendingArchiveDiscussionGeneration || 0);
    const pendingDiscTopic = agentQueue?.pendingArchiveDiscussionTopic || "";
    const pendingAgentId = agentQueue?.pendingArchiveSessionId || "";
    const pendingAgentGen = Number(agentQueue?.pendingArchiveSessionGeneration || 0);
    const hasPendingArchive = Boolean(pendingDiscId || pendingAgentId);
    if (!hasPendingArchive) {
      if (armedArchiveConfirm !== null && !armedArchiveConfirm.submitted) {
        lastUnresolvedArchiveKey = archiveTargetKey(armedArchiveConfirm);
      }
      armedArchiveConfirm = null;
    } else if (pendingDiscId) {
      const nextKey = `discussion:${pendingDiscId}:${pendingDiscGen}`;
      const sameTarget = armedArchiveConfirm !== null &&
        archiveTargetKey(armedArchiveConfirm) === nextKey;
      if (!sameTarget) {
        const replaced = (armedArchiveConfirm !== null &&
            archiveTargetKey(armedArchiveConfirm) !== nextKey) ||
          (armedArchiveConfirm === null && lastUnresolvedArchiveKey !== null &&
            lastUnresolvedArchiveKey !== nextKey);
        armedArchiveConfirm = {
          kind: "discussion",
          discussionId: pendingDiscId,
          generation: pendingDiscGen,
          topic: pendingDiscTopic,
          replaced,
          submitted: false,
        };
      } else if (pendingDiscTopic && !armedArchiveConfirm.topic) {
        armedArchiveConfirm.topic = pendingDiscTopic;
      }
    } else {
      const nextKey = `agent:${pendingAgentId}:${pendingAgentGen}`;
      const sameTarget = armedArchiveConfirm !== null &&
        archiveTargetKey(armedArchiveConfirm) === nextKey;
      if (!sameTarget) {
        const replaced = (armedArchiveConfirm !== null &&
            archiveTargetKey(armedArchiveConfirm) !== nextKey) ||
          (armedArchiveConfirm === null && lastUnresolvedArchiveKey !== null &&
            lastUnresolvedArchiveKey !== nextKey);
        armedArchiveConfirm = {
          kind: "agent",
          sessionId: pendingAgentId,
          generation: pendingAgentGen,
          replaced,
          submitted: false,
        };
      }
    }
    agentArchiveConfirmElement.hidden = !hasPendingArchive;
    if (agentArchiveConfirmTextElement) {
      if (armedArchiveConfirm && armedArchiveConfirm.kind === "discussion") {
        const label = armedArchiveConfirm.topic
          ? `"${armedArchiveConfirm.topic}" (${armedArchiveConfirm.discussionId})`
          : armedArchiveConfirm.discussionId;
        agentArchiveConfirmTextElement.textContent = armedArchiveConfirm.replaced
          ? `Archive target changed to ${label} \u2014 press Y again or click to confirm`
          : `Stop working discussion ${label} and archive?`;
      } else if (armedArchiveConfirm && armedArchiveConfirm.kind === "agent") {
        const label = armedArchiveConfirm.sessionId || "working agent";
        agentArchiveConfirmTextElement.textContent = armedArchiveConfirm.replaced
          ? `Archive target changed to agent ${label} \u2014 press Y again or click to confirm`
          : `Stop working agent ${label} and archive?`;
      } else {
        agentArchiveConfirmTextElement.textContent = "Stop working agent and archive?";
      }
    }

    const sessions = agentQueue?.sessions || [];
    agentQueueListElement.replaceChildren();
    if (sessions.length === 0) {
      const empty = document.createElement("div");
      empty.className = "agent-queue-empty";
      empty.textContent =
        "No active agents or discussions. Click + Discuss or hold Esc + O (Codex), L (Claude), or G (Agy).";
      agentQueueListElement.append(empty);
    } else {
      for (const session of sessions) {
        if (session.kind === "discussion") {
          const row = document.createElement("div");
          row.className = `agent-queue-row agent-queue-discussion agent-state-${session.state}`;
          row.setAttribute("role", "listitem");
          row.dataset.discussionId = session.id;
          if (discussionPanel.openDiscussionId() === session.id) {
            row.classList.add("agent-row-focused");
          }
          row.addEventListener("click", () => {
            discussionPanel.openDiscussion(session.id, { localInitiated: true });
            sendDiscussionAction({ action: "open", discussionId: session.id });
          });

          const top = document.createElement("div");
          top.className = "agent-row-top";
          const badges = document.createElement("div");
          badges.className = "agent-row-badges";

          if (Number.isInteger(session.priorityRank)) {
            const priorityBadge = document.createElement("span");
            priorityBadge.className = "agent-priority-badge";
            priorityBadge.textContent = `P${session.priorityRank}`;
            badges.append(priorityBadge);
          }

          const stateBadge = document.createElement("span");
          stateBadge.className = "agent-state-badge";
          stateBadge.textContent = session.stateLabel;
          badges.append(stateBadge);

          const kindBadge = document.createElement("span");
          kindBadge.className = "agent-provider-badge agent-discussion-badge";
          const participantsText = Array.isArray(session.participantLabels) &&
              session.participantLabels.length > 0
            ? session.participantLabels.join(" + ")
            : "Discuss";
          if (session.mode === "synthesis" && (session.managerProviderLabel || session.managerProvider)) {
            const mgrLabel = session.managerProviderLabel || session.managerProvider;
            kindBadge.textContent = `Synth \u00b7 ${mgrLabel} \u2190 ${participantsText}`;
          } else {
            kindBadge.textContent = `Discuss \u00b7 ${participantsText}`;
          }
          badges.append(kindBadge);

          const age = document.createElement("span");
          age.className = "agent-row-age";
          age.textContent = session.age;
          top.append(badges, age);
          row.append(top);

          const resRow = document.createElement("div");
          resRow.className = "agent-row-badges";
          if (session.resolutionLabel) {
            const resBadge = document.createElement("span");
            const resTone = session.resolutionStatus === "verified"
              ? "disc-res-verified"
              : (session.resolutionStatus === "synthesized"
                  ? "disc-res-synthesized"
                  : ((session.resolutionStatus === "recommendationWithDissent" ||
                      session.resolutionStatus === "operationalFailure")
                      ? "disc-res-controversial"
                      : ((session.resolutionStatus === "unverifiedPending" ||
                          session.resolutionStatus === "needsUserDecision" ||
                          session.resolutionStatus === "interrupted")
                          ? "disc-res-pending"
                          : "disc-res-working")));
            resBadge.className = `disc-pill ${resTone}`;
            resBadge.textContent = session.resolutionLabel;
            resRow.append(resBadge);
          }
          if (Number(session.openDecisionCount || 0) > 0) {
            const decBadge = document.createElement("span");
            decBadge.className = "disc-pill disc-res-pending";
            const n = Number(session.openDecisionCount);
            decBadge.textContent = `${n} decision${n === 1 ? "" : "s"}`;
            resRow.append(decBadge);
          }
          if (resRow.childElementCount > 0) {
            row.append(resRow);
          }

          if (session.reason) {
            const reason = document.createElement("div");
            reason.className = "agent-row-reason";
            reason.textContent = session.reason;
            row.append(reason);
          }

          if (session.topic) {
            const topic = document.createElement("div");
            topic.className = "agent-row-prompt";
            topic.textContent = session.topic;
            topic.title = session.topic;
            row.append(topic);
          }

          if (session.ledgerItemId || session.boundImplementerSessionId) {
            const provRow = document.createElement("div");
            provRow.className = "agent-row-provenance";
            if (session.ledgerItemId) {
              const ledgerBtn = document.createElement("button");
              ledgerBtn.type = "button";
              ledgerBtn.className = "agent-provenance-ledger";
              ledgerBtn.textContent = `Ledger ${session.ledgerItemId}`;
              ledgerBtn.addEventListener("click", (event) => {
                event.stopPropagation();
                ledgerPanel.revealItem(session.ledgerItemId);
              });
              provRow.append(ledgerBtn);
            }
            if (session.boundImplementerSessionId) {
              const implBtn = document.createElement("button");
              implBtn.type = "button";
              implBtn.className = "agent-provenance-ledger";
              implBtn.textContent = `Impl ${session.boundImplementerProvider || ""}`.trim();
              implBtn.title = `Focus implementer ${session.boundImplementerSessionId}`;
              implBtn.addEventListener("click", (event) => {
                event.stopPropagation();
                armPendingDesktopClaim();
                sendAgentAction({ action: "focus", sessionId: session.boundImplementerSessionId });
                focusActiveTerminal();
              });
              provRow.append(implBtn);
            }
            row.append(provRow);
          }

          const meta = document.createElement("div");
          meta.className = "agent-row-meta";
          const location = document.createElement("span");
          location.className = "agent-row-location";
          const wsParts = String(session.workspacePath || "").split("/").filter(Boolean);
          const wsShort = wsParts.length > 0 ? wsParts[wsParts.length - 1] : session.trayLabel;
          location.textContent =
            `${wsShort} \u00b7 ${session.isGitRepository ? "Git" : "Non-Git"} \u00b7 T${session.turnCount || 0}`;
          location.title = session.workspacePath || session.trayLabel;

          const actions = document.createElement("div");
          actions.className = "agent-row-actions";
          const makeDiscBtn = (label, title, payload) => {
            const button = document.createElement("button");
            button.type = "button";
            button.className = "agent-row-action";
            button.textContent = label;
            button.title = title;
            button.addEventListener("click", (event) => {
              event.stopPropagation();
              sendDiscussionAction(payload);
            });
            return button;
          };
          actions.append(
            makeDiscBtn(
              Number.isInteger(session.priorityRank) ? "★" : "☆",
              "Toggle priority",
              { action: "togglePriority", discussionId: session.id },
            ),
          );
          if (Number.isInteger(session.priorityRank)) {
            actions.append(
              makeDiscBtn("↑", "Move priority up", {
                action: "movePriority",
                direction: "up",
                discussionId: session.id,
              }),
              makeDiscBtn("↓", "Move priority down", {
                action: "movePriority",
                direction: "down",
                discussionId: session.id,
              }),
            );
          }
          actions.append(
            makeDiscBtn("×", "Archive discussion", {
              action: "archive",
              discussionId: session.id,
            }),
          );
          meta.append(location, actions);
          row.append(meta);
          agentQueueListElement.append(row);
          continue;
        }

        const row = document.createElement("div");
        row.className = `agent-queue-row agent-state-${session.state}`;
        row.setAttribute("role", "listitem");
        row.dataset.sessionId = session.id;
        if (session.state !== "closed" &&
            session.trayKey === activeTrayKey && session.paneId === activePaneView?.focusedPane) {
          row.classList.add("agent-row-focused");
        }
        if (session.state === "closed" && session.resumable) {
          row.title = "Click to reopen session";
        }
        row.addEventListener("click", () => {
          armPendingDesktopClaim();
          sendAgentAction({ action: "focus", sessionId: session.id });
          focusActiveTerminal();
        });

        const top = document.createElement("div");
        top.className = "agent-row-top";
        const badges = document.createElement("div");
        badges.className = "agent-row-badges";

        if (Number.isInteger(session.priorityRank)) {
          const priorityBadge = document.createElement("span");
          priorityBadge.className = "agent-priority-badge";
          priorityBadge.textContent = `P${session.priorityRank}`;
          badges.append(priorityBadge);
        }

        const stateBadge = document.createElement("span");
        stateBadge.className = "agent-state-badge";
        stateBadge.textContent = session.stateLabel;
        badges.append(stateBadge);

        const providerBadge = document.createElement("span");
        providerBadge.className = "agent-provider-badge";
        providerBadge.textContent = session.providerLabel;
        badges.append(providerBadge);

        const age = document.createElement("span");
        age.className = "agent-row-age";
        age.textContent = session.age;

        top.append(badges, age);
        row.append(top);

        if (session.reason) {
          const reason = document.createElement("div");
          reason.className = "agent-row-reason";
          reason.textContent = session.reason;
          row.append(reason);
        }

        if (session.prompt) {
          const prompt = document.createElement("div");
          prompt.className = "agent-row-prompt";
          prompt.textContent = session.prompt;
          prompt.title = session.prompt;
          row.append(prompt);
        }

        if (session.spawnedBy || session.ledgerItemId) {
          const provRow = document.createElement("div");
          provRow.className = "agent-row-provenance";
          if (session.spawnedBy) {
            const chip = document.createElement("span");
            chip.className = "agent-provenance-chip";
            chip.textContent = `via ${session.spawnedBy}`;
            provRow.append(chip);
          }
          if (session.ledgerItemId) {
            const ledgerBtn = document.createElement("button");
            ledgerBtn.type = "button";
            ledgerBtn.className = "agent-provenance-ledger";
            ledgerBtn.textContent = `Ledger ${session.ledgerItemId}`;
            ledgerBtn.title = `Open ${session.ledgerItemId} in Ledger`;
            ledgerBtn.addEventListener("click", (event) => {
              event.stopPropagation();
              ledgerPanel.revealItem(session.ledgerItemId);
            });
            provRow.append(ledgerBtn);
          }
          row.append(provRow);
        }

        const meta = document.createElement("div");
        meta.className = "agent-row-meta";
        const location = document.createElement("span");
        location.className = "agent-row-location";
        location.textContent = `${session.trayLabel} · pane ${session.paneId}`;
        if (typeof session.trayKey === "string" && session.trayKey.startsWith("worktree:")) {
          location.title = session.trayKey.slice("worktree:".length);
        }

        const actions = document.createElement("div");
        actions.className = "agent-row-actions";

        const makeActionButton = (label, title, payload) => {
          const button = document.createElement("button");
          button.type = "button";
          button.className = "agent-row-action";
          button.textContent = label;
          button.title = title;
          button.addEventListener("click", (event) => {
            event.stopPropagation();
            sendAgentAction(payload);
            focusActiveTerminal();
          });
          return button;
        };

        if (session.state !== "closed") {
          actions.append(
            makeActionButton(
              Number.isInteger(session.priorityRank) ? "★" : "☆",
              "Toggle priority",
              { action: "togglePriority", sessionId: session.id },
            ),
          );
          if (Number.isInteger(session.priorityRank)) {
            actions.append(
              makeActionButton("↑", "Move priority up", {
                action: "movePriority",
                direction: "up",
                sessionId: session.id,
              }),
              makeActionButton("↓", "Move priority down", {
                action: "movePriority",
                direction: "down",
                sessionId: session.id,
              }),
            );
          }
        }
        actions.append(
          makeActionButton("×", "Archive session", { action: "archive", sessionId: session.id }),
        );

        meta.append(location, actions);
        row.append(meta);
        agentQueueListElement.append(row);
      }
    }

    if (isOpen !== sidePaneWasOpen) {
      sidePaneWasOpen = isOpen;
      requestAnimationFrame(() => {
        fitAndSendSize();
        if (shouldAutoFocusTerminal()) {
          focusActiveTerminal();
        }
      });
    }
  }

  function normalizeUsagePercent(value) {
    if (typeof value !== "number" || !Number.isFinite(value)) {
      return null;
    }
    return Math.min(100, Math.max(0, Math.round(value)));
  }

  function updateHostMetric(metricEl, valueEl, barEl, percent) {
    if (!metricEl || !valueEl || !barEl) {
      return;
    }
    const hasValue = percent !== null;
    valueEl.textContent = hasValue ? `${percent}%` : "--%";
    barEl.style.width = hasValue ? `${percent}%` : "0%";
    metricEl.classList.toggle("load-warm", hasValue && percent >= 70 && percent < 90);
    metricEl.classList.toggle("load-high", hasValue && percent >= 90);
  }

  function renderHostResources() {
    if (!hostResourcesElement) {
      return;
    }
    updateHostMetric(
      hostCpuMetricElement,
      hostCpuValueElement,
      hostCpuBarElement,
      hostResources.cpuPercent,
    );
    updateHostMetric(
      hostMemMetricElement,
      hostMemValueElement,
      hostMemBarElement,
      hostResources.memoryPercent,
    );
    hostResourcesElement.classList.toggle("stale", connectionState !== "connected");
    const cpuText = hostResources.cpuPercent !== null ? `${hostResources.cpuPercent}%` : "--%";
    const memText = hostResources.memoryPercent !== null ? `${hostResources.memoryPercent}%` : "--%";
    hostResourcesElement.title = `Host CPU: ${cpuText} | Host Memory: ${memText}`;
  }

  function applyHostResources(resources) {
    if (!resources || typeof resources !== "object") {
      return;
    }
    const nextCpu = normalizeUsagePercent(resources.cpuPercent);
    const nextMem = normalizeUsagePercent(resources.memoryPercent);
    if (nextCpu !== null) {
      hostResources.cpuPercent = nextCpu;
    }
    if (nextMem !== null) {
      hostResources.memoryPercent = nextMem;
    }
    renderHostResources();
  }

  function setConnectionState(text) {
    connectionState = text;
    renderStatus();
    renderHostResources();
  }

  function paneTerminalKey(trayKey, paneId) {
    return `${trayKey}\u0000${paneId}`;
  }

  const RESIZE_COALESCE_ARM_MS = 180;
  const RESIZE_COALESCE_IDLE_MS = 45;
  const RESIZE_COALESCE_MAX_BURST_MS = 320;
  const RESIZE_COALESCE_MAX_BYTES = 2 * 1024 * 1024;
  const WINDOW_RESIZE_DEBOUNCE_MS = 120;
  let windowResizeTimer = null;

  function paneRecord(trayKey, paneId) {
    const key = paneTerminalKey(trayKey, paneId);
    let record = paneTerminals.get(key);
    if (record !== undefined) {
      return record;
    }
    const element = document.createElement("div");
    element.className = "pane-terminal";
    record = {
      key,
      trayKey,
      paneId,
      element,
      terminal: null,
      fitAddon: null,
      lastRows: 0,
      lastCols: 0,
      resizeArmTimer: null,
      resizeIdleTimer: null,
      resizeMaxTimer: null,
      resizeChunks: null,
      resizeBytes: 0,
    };
    element.addEventListener("pointerdown", () => {
      if (activeOverlay !== "none" || activePaneView === null) {
        return;
      }
      claimPaneSize(record);
      if (paneMode !== "none" || agentQueue?.pendingArchiveSessionId) {
        return;
      }
      if (record.trayKey === activeTrayKey && record.paneId !== activePaneView.focusedPane) {
        sendPaneFocus(record);
      }
    }, true);
    paneTerminals.set(key, record);
    return record;
  }

  function mountPaneTerminal(record) {
    if (record.terminal !== null) {
      return;
    }
    const options = terminalOptions();
    if (terminal.cols > 0 && terminal.rows > 0) {
      options.cols = terminal.cols;
      options.rows = terminal.rows;
    }
    const paneTerminal = new Terminal(options);
    const paneFitAddon = new FitAddon.FitAddon();
    paneTerminal.loadAddon(paneFitAddon);
    paneTerminal.open(record.element);
    paneTerminal.attachCustomKeyEventHandler((event) => {
      if (event.type === "keydown" && handleTerminalKey(event)) {
        return false;
      }
      return true;
    });
    paneTerminal.onData((data) => {
      if (paneTerminalOwnsInput()) {
        sendPaneInput(record, data);
      }
    });
    record.terminal = paneTerminal;
    record.fitAddon = paneFitAddon;
    paneMouseSelection.attachPane(record);
  }

  function appendPaneIdentity(view, offset, trayKey, paneId) {
    const trayBytes = encoder.encode(trayKey);
    if (trayBytes.length > 0xffff) {
      return null;
    }
    view.setUint16(offset, trayBytes.length);
    offset += 2;
    new Uint8Array(view.buffer, offset, trayBytes.length).set(trayBytes);
    offset += trayBytes.length;
    view.setBigUint64(offset, BigInt(paneId));
    return offset + 8;
  }

  function sendPaneFocus(record) {
    if (socket.readyState !== WebSocket.OPEN) {
      return;
    }
    const trayBytes = encoder.encode(record.trayKey);
    const body = new Uint8Array(1 + 2 + trayBytes.length + 8);
    body[0] = BrowserToBridgeDiscriminator.PANE_FOCUS.charCodeAt(0);
    const view = new DataView(body.buffer);
    if (appendPaneIdentity(view, 1, record.trayKey, record.paneId) === null) {
      return;
    }
    socket.send(body);
  }

  function sendPaneResize(record) {
    if (socket.readyState !== WebSocket.OPEN || record.terminal === null) {
      return;
    }
    const trayBytes = encoder.encode(record.trayKey);
    const body = new Uint8Array(1 + 2 + trayBytes.length + 8 + 4 + 4);
    body[0] = BrowserToBridgeDiscriminator.PANE_RESIZE.charCodeAt(0);
    const view = new DataView(body.buffer);
    const sizeOffset = appendPaneIdentity(view, 1, record.trayKey, record.paneId);
    if (sizeOffset === null) {
      return;
    }
    view.setUint32(sizeOffset, record.terminal.rows);
    view.setUint32(sizeOffset + 4, record.terminal.cols);
    recordKnownPaneSize(record.trayKey, record.paneId, record.terminal.rows, record.terminal.cols);
    socket.send(body);
  }

  function clearResizeCoalesceTimers(record) {
    if (record.resizeArmTimer !== null) {
      clearTimeout(record.resizeArmTimer);
      record.resizeArmTimer = null;
    }
    if (record.resizeIdleTimer !== null) {
      clearTimeout(record.resizeIdleTimer);
      record.resizeIdleTimer = null;
    }
    if (record.resizeMaxTimer !== null) {
      clearTimeout(record.resizeMaxTimer);
      record.resizeMaxTimer = null;
    }
  }

  function flushResizeCoalesce(record) {
    clearResizeCoalesceTimers(record);
    const chunks = record.resizeChunks;
    const totalBytes = record.resizeBytes;
    record.resizeChunks = null;
    record.resizeBytes = 0;
    if (chunks === null || chunks.length === 0 || record.terminal === null) {
      return;
    }
    if (chunks.length === 1) {
      record.terminal.write(chunks[0]);
      return;
    }
    const merged = new Uint8Array(totalBytes);
    let offset = 0;
    for (const chunk of chunks) {
      merged.set(chunk, offset);
      offset += chunk.length;
    }
    record.terminal.write(merged);
  }

  function beginResizeCoalesce(record) {
    if (record.resizeChunks === null) {
      record.resizeChunks = [];
      record.resizeBytes = 0;
    }
    clearResizeCoalesceTimers(record);
    if (record.resizeChunks.length === 0) {
      record.resizeArmTimer = setTimeout(() => {
        flushResizeCoalesce(record);
      }, RESIZE_COALESCE_ARM_MS);
    } else {
      record.resizeIdleTimer = setTimeout(() => {
        flushResizeCoalesce(record);
      }, RESIZE_COALESCE_IDLE_MS);
      record.resizeMaxTimer = setTimeout(() => {
        flushResizeCoalesce(record);
      }, RESIZE_COALESCE_MAX_BURST_MS);
    }
  }

  function sendPaneInput(record, data) {
    if (socket.readyState !== WebSocket.OPEN) {
      return;
    }
    claimPaneSize(record, false);
    if (record.resizeChunks !== null) {
      flushResizeCoalesce(record);
    }
    const trayBytes = encoder.encode(record.trayKey);
    const inputBytes = encoder.encode(data);
    const body = new Uint8Array(1 + 2 + trayBytes.length + 8 + inputBytes.length);
    body[0] = BrowserToBridgeDiscriminator.PANE_INPUT.charCodeAt(0);
    const view = new DataView(body.buffer);
    const inputOffset = appendPaneIdentity(view, 1, record.trayKey, record.paneId);
    if (inputOffset === null) {
      return;
    }
    body.set(inputBytes, inputOffset);
    socket.send(body);
  }

  function armPendingDesktopClaim() {
    pendingDesktopClaimUntil = performance.now() + 1000;
  }

  function recordKnownPaneSize(trayKey, paneId, rows, cols) {
    if (!trayKey || !paneId || !Number.isInteger(rows) || !Number.isInteger(cols) ||
        rows <= 0 || cols <= 0) {
      return;
    }
    knownPaneSizes.set(paneTerminalKey(trayKey, String(paneId)), { rows, cols });
  }

  function paneNeedsDesktopResize(record) {
    if (!record || record.terminal === null) {
      return false;
    }
    const known = knownPaneSizes.get(record.key);
    return known !== undefined &&
      (known.rows !== record.terminal.rows || known.cols !== record.terminal.cols);
  }

  function claimPaneSize(record, coalesce = true) {
    if (!record || record.terminal === null || !paneRootElement.contains(record.element) ||
        record.element.clientWidth < 4 || record.element.clientHeight < 4) {
      return false;
    }
    record.fitAddon.fit();
    const hadSize = record.lastRows > 0 && record.lastCols > 0;
    const sizeChanged =
      record.lastRows !== record.terminal.rows || record.lastCols !== record.terminal.cols;
    if (!sizeChanged && !paneNeedsDesktopResize(record)) {
      return false;
    }
    record.lastRows = record.terminal.rows;
    record.lastCols = record.terminal.cols;
    if (coalesce && hadSize) {
      beginResizeCoalesce(record);
    }
    sendPaneResize(record);
    return true;
  }

  function claimVisiblePaneSizes(coalesce = true) {
    if (!surfaceElement.classList.contains("pane-view-active") &&
        !surfaceElement.classList.contains("pane-overlay-background-active")) {
      return 0;
    }
    let resizedCount = 0;
    for (const record of paneTerminals.values()) {
      if (claimPaneSize(record, coalesce)) {
        resizedCount += 1;
      }
    }
    if (resizedCount > 0 && paneTextSelection.isActive()) {
      paneTextSelection.render();
    }
    return resizedCount;
  }

  function fitPaneTerminalsIn(rootElement, forceResize = false) {
    let resizedCount = 0;
    for (const record of paneTerminals.values()) {
      if (record.terminal === null || !rootElement.contains(record.element) ||
          record.element.clientWidth < 4 || record.element.clientHeight < 4) {
        continue;
      }
      record.fitAddon.fit();
      const hadSize = record.lastRows > 0 && record.lastCols > 0;
      const sizeChanged =
        record.lastRows !== record.terminal.rows || record.lastCols !== record.terminal.cols;
      if (forceResize || sizeChanged) {
        record.lastRows = record.terminal.rows;
        record.lastCols = record.terminal.cols;
        if (hadSize) {
          beginResizeCoalesce(record);
        }
        sendPaneResize(record);
        resizedCount += 1;
      }
    }
    return resizedCount;
  }

  function fitVisiblePaneTerminals(forceResize = false) {
    if (surfaceElement.classList.contains("pane-view-active") ||
        surfaceElement.classList.contains("pane-overlay-background-active")) {
      const resizedCount = fitPaneTerminalsIn(paneRootElement, forceResize);
      if (paneTextSelection.isActive()) {
        paneTextSelection.render();
      }
      return resizedCount;
    }
    return 0;
  }

  function collectPaneIds(node, output) {
    if (typeof node.pane === "string") {
      output.add(node.pane);
      return;
    }
    for (const child of node.children || []) {
      collectPaneIds(child, output);
    }
  }

  function findPaneNode(node, paneId) {
    if (node.pane === paneId) {
      return node;
    }
    for (const child of node.children || []) {
      const found = findPaneNode(child, paneId);
      if (found !== null) {
        return found;
      }
    }
    return null;
  }

  function findPaneNodeById(node, nodeId) {
    if (node.id === nodeId) {
      return node;
    }
    for (const child of node.children || []) {
      const found = findPaneNodeById(child, nodeId);
      if (found !== null) {
        return found;
      }
    }
    return null;
  }

  function findParentNodeId(node, nodeId, parentId = null) {
    if (node.id === nodeId) {
      return parentId;
    }
    for (const child of node.children || []) {
      const found = findParentNodeId(child, nodeId, node.id);
      if (found !== null) {
        return found;
      }
    }
    return null;
  }

  function paneDecorations(paneView) {
    const selectedPaneIds = new Set();
    const selection = paneView.selection;
    if (selection !== null) {
      for (const nodeId of selection.nodes) {
        const selectedNode = findPaneNodeById(paneView.layout, nodeId);
        if (selectedNode !== null) {
          collectPaneIds(selectedNode, selectedPaneIds);
        }
      }
    }
    return {
      selectedPaneIds,
      selectionParentId: selection === null
        ? null
        : findParentNodeId(paneView.layout, selection.active),
    };
  }

  function paneLayoutStructureKey(trayKey, node) {
    if (typeof node.pane === "string") {
      return `${trayKey}:L:${node.id}:${node.pane}`;
    }
    const children = (node.children || [])
      .map((child) => paneLayoutStructureKey(trayKey, child))
      .join(",");
    return `${trayKey}:S:${node.id}:${node.axis}:[${children}]`;
  }

  function applyPaneNodeDecorations(element, node, paneView, decorations) {
    element.classList.remove(
      "pane-selected",
      "pane-selection-active",
      "pane-move-preview",
      "pane-move-source",
      "pane-move-target",
      "pane-focused",
      "pane-muted",
      "pane-hierarchy-group",
      "pane-hierarchy-active",
    );
    const selected = paneView.selection;
    if (selected !== null && selected.nodes.includes(node.id)) {
      element.classList.add("pane-selected");
      if (selected.active === node.id) {
        element.classList.add("pane-selection-active");
      }
    }
    const move = paneView.move;
    if (move !== null && move.sourceNodes.includes(node.id)) {
      element.classList.add(move.preview ? "pane-move-preview" : "pane-move-source");
    }
    if (move !== null && move.targetNode === node.id) {
      element.classList.add("pane-move-target");
    }

    if (typeof node.pane === "string") {
      if (node.pane === paneView.focusedPane) {
        element.classList.add("pane-focused");
      }
      if ((selected !== null && !decorations.selectedPaneIds.has(node.pane)) ||
          (selected === null && move === null && node.pane !== paneView.focusedPane)) {
        element.classList.add("pane-muted");
      }
      return;
    }

    if (selected !== null) {
      element.classList.add("pane-hierarchy-group");
      if (node.id === decorations.selectionParentId) {
        element.classList.add("pane-hierarchy-active");
      }
    }
  }

  function updatePaneNodeInPlace(element, node, paneView, decorations) {
    applyPaneNodeDecorations(element, node, paneView, decorations);
    if (typeof node.pane === "string") {
      return;
    }
    for (let index = 0; index < node.children.length; ++index) {
      const childElement = element.children[index];
      childElement.style.flex = `0 0 ${node.percentages[index]}%`;
      updatePaneNodeInPlace(childElement, node.children[index], paneView, decorations);
    }
  }

  function buildPaneNode(node, paneView, trayKey, decorations, recordsToMount) {
    const element = document.createElement("div");
    element.classList.add("pane-node");
    element.dataset.nodeId = node.id;
    if (typeof node.pane === "string") {
      element.classList.add("pane-leaf");
      applyPaneNodeDecorations(element, node, paneView, decorations);
      const record = paneRecord(trayKey, node.pane);
      element.append(record.element);
      recordsToMount.push(record);
      return element;
    }

    element.classList.add("pane-split");
    element.classList.add(node.axis === "leftToRight"
      ? "pane-split-left-to-right"
      : "pane-split-top-to-bottom");
    applyPaneNodeDecorations(element, node, paneView, decorations);
    for (let index = 0; index < node.children.length; ++index) {
      const child = buildPaneNode(
        node.children[index], paneView, trayKey, decorations, recordsToMount);
      child.style.flex = `0 0 ${node.percentages[index]}%`;
      element.append(child);
    }
    return element;
  }

  function capturePaneScrollTops() {
    const scrollTops = new Map();
    for (const [key, record] of paneTerminals) {
      const viewport = record.element.querySelector(".xterm-viewport");
      if (viewport !== null) {
        const atBottom =
          viewport.scrollTop + viewport.clientHeight >= viewport.scrollHeight - 2;
        scrollTops.set(key, { scrollTop: viewport.scrollTop, atBottom });
      }
    }
    return scrollTops;
  }

  function restorePaneScrollTops(scrollTops) {
    for (const [key, state] of scrollTops) {
      const record = paneTerminals.get(key);
      if (record === undefined) {
        continue;
      }
      if (state.atBottom && record.terminal !== null) {
        record.terminal.scrollToBottom();
        continue;
      }
      const viewport = record.element.querySelector(".xterm-viewport");
      if (viewport !== null) {
        viewport.scrollTop = state.scrollTop;
      }
    }
  }

  function stagePaneTerminalsIn(rootElement) {
    for (const record of paneTerminals.values()) {
      if (rootElement.contains(record.element)) {
        paneStagingElement.append(record.element);
      }
    }
  }

  function overlayUsesTrayBackground(overlay) {
    return overlay === "worktreeManagement" || overlay === "agentPicker" ||
      overlay === "searchHistory" || overlay === "clipboardPicker" ||
      overlay === "ledgerPicker";
  }

  function renderPaneView(paneView) {
    activePaneView = paneView;
    const panesVisible = paneView !== null && activeOverlay === "none";
    const overlayBackgroundVisible =
      paneView !== null && overlayUsesTrayBackground(activeOverlay);
    surfaceElement.classList.toggle("pane-view-active", panesVisible);
    surfaceElement.classList.toggle(
      "pane-overlay-background-active", overlayBackgroundVisible);
    if (paneView === null || paneView.layout === undefined) {
      renderedPaneLayoutKey = null;
      paneRootElement.replaceChildren();
      return;
    }

    const renderedTrayKey =
      (typeof paneView.trayKey === "string" && paneView.trayKey.length > 0)
        ? paneView.trayKey
        : activeTrayKey;
    const currentPaneIds = new Set();
    collectPaneIds(paneView.layout, currentPaneIds);
    for (const [key, record] of paneTerminals) {
      if (record.trayKey === renderedTrayKey && !currentPaneIds.has(record.paneId)) {
        clearResizeCoalesceTimers(record);
        paneMouseSelection.detachPane(record);
        record.resizeChunks = null;
        record.resizeBytes = 0;
        if (record.terminal !== null) {
          record.terminal.dispose();
        }
        record.element.remove();
        paneTerminals.delete(key);
        knownPaneSizes.delete(key);
      }
    }

    const renderedRoot = paneView.maximized
      ? findPaneNode(paneView.layout, paneView.focusedPane)
      : paneView.layout;
    if (renderedRoot === null) {
      return;
    }
    const decorations = paneDecorations(paneView);
    const nextLayoutKey = paneLayoutStructureKey(renderedTrayKey, renderedRoot);
    if (nextLayoutKey === renderedPaneLayoutKey && paneRootElement.firstElementChild !== null) {
      updatePaneNodeInPlace(paneRootElement.firstElementChild, renderedRoot, paneView, decorations);
      requestAnimationFrame(() => {
        fitVisiblePaneTerminals();
        if (performance.now() <= pendingDesktopClaimUntil) {
          pendingDesktopClaimUntil = 0;
          claimVisiblePaneSizes();
        }
        if (shouldAutoFocusTerminal()) {
          focusActiveTerminal();
        }
      });
      return;
    }

    const savedScrollTops = capturePaneScrollTops();
    stagePaneTerminalsIn(paneRootElement);
    const recordsToMount = [];
    paneRootElement.replaceChildren(buildPaneNode(
      renderedRoot, paneView, renderedTrayKey, decorations, recordsToMount));
    renderedPaneLayoutKey = nextLayoutKey;
    for (const record of recordsToMount) {
      mountPaneTerminal(record);
    }
    fitVisiblePaneTerminals();
    requestAnimationFrame(() => {
      fitVisiblePaneTerminals();
      if (performance.now() <= pendingDesktopClaimUntil) {
        pendingDesktopClaimUntil = 0;
        claimVisiblePaneSizes();
      }
      restorePaneScrollTops(savedScrollTops);
      if (shouldAutoFocusTerminal()) {
        focusActiveTerminal();
      }
    });
  }

  function reportRenderedPaneVisibility(force = false) {
    if (socket.readyState !== WebSocket.OPEN) {
      return;
    }
    const visible = document.visibilityState === "visible" &&
      activeOverlay === "none" && activePaneView !== null;
    const panes = [];
    if (visible && activePaneView !== null) {
      if (activePaneView.maximized) {
        panes.push(Number(activePaneView.focusedPane));
      } else if (activePaneView.layout) {
        const ids = new Set();
        collectPaneIds(activePaneView.layout, ids);
        for (const id of ids) {
          panes.push(Number(id));
        }
      }
    }
    panes.sort((a, b) => a - b);
    const visibilityKey = `${visible}:${activeTrayKey}:${panes.join(",")}`;
    if (!force && visibilityKey === lastReportedVisibilityKey) {
      return;
    }
    lastReportedVisibilityKey = visibilityKey;
    sendAgentAction({
      action: "visibility",
      visible,
      trayKey: activeTrayKey,
      panes,
    });
  }

  function renderWorktreeOverlayBackground() {
    const visible = overlayUsesTrayBackground(activeOverlay) &&
      Number.isInteger(worktreeOverlayStartRow);
    surfaceElement.classList.toggle("worktree-overlay-background-active", visible);
    if (!visible) {
      return;
    }
    const screen = terminalElement.querySelector(".xterm-screen");
    if (screen === null || terminal.rows <= 0 || terminal.cols <= 0) {
      return;
    }
    const terminalRect = terminalElement.getBoundingClientRect();
    const screenRect = screen.getBoundingClientRect();
    const cellHeight = screenRect.height / terminal.rows;
    const startRow = Math.min(Math.max(worktreeOverlayStartRow, 0), terminal.rows - 1);
    worktreeOverlayBackgroundElement.style.left = `${screenRect.left - terminalRect.left}px`;
    worktreeOverlayBackgroundElement.style.top =
      `${screenRect.top - terminalRect.top + startRow * cellHeight}px`;
    worktreeOverlayBackgroundElement.style.width = `${screenRect.width}px`;
    worktreeOverlayBackgroundElement.style.height = `${(terminal.rows - startRow) * cellHeight}px`;
  }

  function consumePaneOutput(payload) {
    if (payload.length < 10) {
      return;
    }
    const view = new DataView(payload.buffer, payload.byteOffset, payload.byteLength);
    const trayLength = view.getUint16(0);
    const paneOffset = 2 + trayLength;
    if (payload.length < paneOffset + 8) {
      return;
    }
    const trayKey = paneIdentityDecoder.decode(payload.slice(2, paneOffset));
    const paneId = view.getBigUint64(paneOffset).toString();
    const bytes = payload.slice(paneOffset + 8);
    const record = paneRecord(trayKey, paneId);
    if (record.terminal === null) {
      paneStagingElement.append(record.element);
      mountPaneTerminal(record);
    }
    if (record.resizeChunks !== null) {
      if (record.resizeArmTimer !== null) {
        clearTimeout(record.resizeArmTimer);
        record.resizeArmTimer = null;
      }
      if (record.resizeMaxTimer === null) {
        record.resizeMaxTimer = setTimeout(() => {
          flushResizeCoalesce(record);
        }, RESIZE_COALESCE_MAX_BURST_MS);
      }
      if (record.resizeIdleTimer !== null) {
        clearTimeout(record.resizeIdleTimer);
      }
      record.resizeChunks.push(bytes);
      record.resizeBytes += bytes.length;
      if (record.resizeBytes >= RESIZE_COALESCE_MAX_BYTES) {
        flushResizeCoalesce(record);
        return;
      }
      record.resizeIdleTimer = setTimeout(() => {
        flushResizeCoalesce(record);
      }, RESIZE_COALESCE_IDLE_MS);
      return;
    }
    record.terminal.write(bytes);
  }

  function applyParentStatus(status) {
    if (status.type !== "parent.status") {
      return;
    }
    const statusIncomplete = Boolean(status.statusTruncated || !status.agentQueue);
    const discussionAuthorityIncomplete = statusIncomplete || Boolean(
      status.agentQueue?.sessionsTruncated &&
      typeof status.agentQueue?.openDiscussionId !== "string",
    );
    if (!statusIncomplete || status.worktreeControls) {
      worktreeControls = status.worktreeControls || null;
    }
    if (!statusIncomplete) {
      agentQueue = status.agentQueue || null;
      clipboardStatus = status.clipboard || null;
      ledgerStatus = status.ledger || null;
    } else {
      if (status.agentQueue) {
        agentQueue = status.agentQueue;
      }
      if (status.clipboard) {
        clipboardStatus = status.clipboard;
      }
      if (status.ledger) {
        ledgerStatus = status.ledger;
      }
    }
    if (Array.isArray(status.repositories)) {
      latestRepositories = status.repositories;
    }
    latestRepositoryNicknames =
      status.repositoryNicknames && typeof status.repositoryNicknames === "object"
        ? status.repositoryNicknames
        : {};
    if (Array.isArray(status.trays)) {
      latestTrays = status.trays;
    }
    if (status.hostResources) {
      applyHostResources(status.hostResources);
    }
    if (typeof status.worktreeLaunchProvider === "string") {
      worktreeLaunchProvider = status.worktreeLaunchProvider;
    } else if (!statusIncomplete) {
      worktreeLaunchProvider = null;
    }
    if (!statusIncomplete || status.fileSearch) {
      sidePanels.applyFileSearchStatus(status.fileSearch || null);
    }
    if (!statusIncomplete || status.ledger) {
      ledgerPanel.applyLedgerStatus(ledgerStatus);
    }
    if (typeof status.trayKey === "string" && status.trayKey.length > 0) {
      activeTrayKey = status.trayKey;
    }
    if (typeof status.trayLabel === "string" && status.trayLabel.length > 0) {
      activeTrayLabel = status.trayLabel;
    }
    const previousOverlay = activeOverlay;
    if (typeof status.overlay === "string") {
      activeOverlay = status.overlay;
    }
    worktreeOverlayStartRow = Number.isInteger(status.worktreeOverlayStartRow)
      ? status.worktreeOverlayStartRow
      : (statusIncomplete ? worktreeOverlayStartRow : null);
    if (typeof status.paneMode === "string") {
      paneMode = status.paneMode;
    }
    if (Number.isInteger(status.paneSelectedNodes) && status.paneSelectedNodes >= 0) {
      paneSelectedNodes = status.paneSelectedNodes;
    }
    if (activeOverlay !== "none" || paneMode !== "none") {
      paneMouseSelection.hideOverlays();
    }
    if ((activeOverlay !== "none" && activeOverlay !== "searchEditor" &&
         activeOverlay !== "searchHistory") || paneMode !== "none") {
      paneTextSelection.exit(false);
    }
    if (!statusIncomplete || status.paneView) {
      renderPaneView(status.paneView || null);
    }
    if (!statusIncomplete) {
      if (previousOverlay === "none" && activeOverlay !== "none" && shouldAutoFocusTerminal()) {
        focusActiveTerminal();
      }
    }
    if (paneTextSelection.isActive()) {
      requestAnimationFrame(() => paneTextSelection.render());
    }
    renderWorktreeOverlayBackground();
    if (!discussionAuthorityIncomplete) {
      discussionPanel.applyAgentQueueStatus(agentQueue);
    }
    renderAgentSidePane();
    renderStatus();
    reportRenderedPaneVisibility();
  }

  function sendCommand(command, payload) {
    if (!socket || socket.readyState !== WebSocket.OPEN) {
      return false;
    }
    try {
      const body = encoder.encode(`${command}${payload}`);
      socket.send(body);
      return true;
    } catch (_) {
      return false;
    }
  }

  function sendTraySwitch(trayNumber) {
    sendCommand(
      BrowserToBridgeDiscriminator.SWITCH_ANONYMOUS_TRAY,
      JSON.stringify({ tray: trayNumber }),
    );
  }

  function toggleWorktreeManager() {
    sendCommand(BrowserToBridgeDiscriminator.TOGGLE_WORKTREE_OVERLAY, "");
  }

  function sendWorktreePickerCommand(command) {
    sendCommand(BrowserToBridgeDiscriminator.WORKTREE_PICKER_ACTION, command);
  }

  function sendWorktreeOverlayNavigation(navigation) {
    sendCommand(BrowserToBridgeDiscriminator.OVERLAY_NAVIGATION, navigation);
  }

  function sendPaneAction(action) {
    sendCommand(BrowserToBridgeDiscriminator.PANE_ACTION, action);
  }

  function sendAgentAction(payload) {
    if (payload?.action === "archive" && armedArchiveConfirm === null) {
      lastUnresolvedArchiveKey = null;
    }
    sendCommand(BrowserToBridgeDiscriminator.AGENT_ACTION, JSON.stringify(payload));
  }

  function sendClipboardAction(payload) {
    sendCommand(BrowserToBridgeDiscriminator.CLIPBOARD_ACTION, JSON.stringify(payload));
  }

  function sendFileSearchAction(payload) {
    sendCommand(BrowserToBridgeDiscriminator.FILE_SEARCH_ACTION, JSON.stringify(payload));
  }

  function sendLedgerAction(payload) {
    sendCommand(BrowserToBridgeDiscriminator.LEDGER_ACTION, JSON.stringify(payload));
  }

  function sendDiscussionAction(payload) {
    if (payload?.action === "archive" && armedArchiveConfirm === null) {
      lastUnresolvedArchiveKey = null;
    }
    return sendCommand(BrowserToBridgeDiscriminator.DISCUSSION_ACTION, JSON.stringify(payload));
  }

  const USER_ACTIVITY_THROTTLE_MS = 5000;
  const USER_ACTIVITY_PENDING_MAX_AGE_MS = 30000;
  const USER_ACTIVITY_EVENTS = [
    "pointerdown",
    "touchstart",
    "click",
    "keydown",
    "beforeinput",
    "input",
    "paste",
  ];
  let lastUserActivitySentAt = -Infinity;
  let lastLocalUserActivityAt = -Infinity;
  let pendingUserActivity = false;
  let userActivityTimer = null;

  function sendUserActivity() {
    if (socket.readyState !== WebSocket.OPEN) {
      pendingUserActivity = true;
      return false;
    }
    if (userActivityTimer !== null) {
      clearTimeout(userActivityTimer);
      userActivityTimer = null;
    }
    pendingUserActivity = false;
    lastUserActivitySentAt = performance.now();
    socket.send(encoder.encode(BrowserToBridgeDiscriminator.USER_ACTIVITY));
    return true;
  }

  function flushPendingUserActivity() {
    if (
      pendingUserActivity &&
      performance.now() - lastLocalUserActivityAt <= USER_ACTIVITY_PENDING_MAX_AGE_MS
    ) {
      sendUserActivity();
      return;
    }
    pendingUserActivity = false;
  }

  function noteUserActivity(event) {
    if (event && event.isTrusted === false) {
      return;
    }
    const now = performance.now();
    lastLocalUserActivityAt = now;
    const elapsed = now - lastUserActivitySentAt;
    if (socket.readyState !== WebSocket.OPEN) {
      pendingUserActivity = true;
      return;
    }
    if (elapsed >= USER_ACTIVITY_THROTTLE_MS) {
      sendUserActivity();
      return;
    }
    pendingUserActivity = true;
    if (userActivityTimer === null) {
      userActivityTimer = setTimeout(() => {
        userActivityTimer = null;
        if (pendingUserActivity) {
          sendUserActivity();
        }
      }, Math.max(0, USER_ACTIVITY_THROTTLE_MS - elapsed));
    }
  }

  for (const eventType of USER_ACTIVITY_EVENTS) {
    window.addEventListener(eventType, noteUserActivity, { capture: true, passive: true });
  }

  function activeXtermMouseSelection() {
    if (activeOverlay !== "none" || activePaneView === null) {
      return "";
    }
    return paneMouseSelection.getSelectedText();
  }

  function clearActiveXtermMouseSelection() {
    if (activePaneView === null) {
      return;
    }
    paneMouseSelection.clearSelection();
  }

  function fitAndSendSize(forceResize = false) {
    fitAddon.fit();
    sendCommand(
      BrowserToBridgeDiscriminator.RESIZE,
      JSON.stringify({ columns: terminal.cols, rows: terminal.rows }),
    );
    requestAnimationFrame(() => {
      fitVisiblePaneTerminals(forceResize);
      if (paneTextSelection.isActive()) {
        paneTextSelection.render();
      }
    });
    requestAnimationFrame(renderWorktreeOverlayBackground);
  }

  function fitDisplayManually() {
    fitAddon.fit();
    sendCommand(
      BrowserToBridgeDiscriminator.RESIZE,
      JSON.stringify({ columns: terminal.cols, rows: terminal.rows }),
    );
    const resizedCount = fitVisiblePaneTerminals(true);
    requestAnimationFrame(renderWorktreeOverlayBackground);
    showLocalNotice(
      resizedCount === 1
        ? "Resized pane to desktop display"
        : (resizedCount > 1
            ? `Resized ${resizedCount} panes to desktop display`
            : "Resized display"),
    );
  }

  const sidePanels = createSidePanelsController({
    workspaceBodyElement,
    isEscapeHeld: () => escapeHeld,
    getActiveTray: () => ({ key: activeTrayKey, label: activeTrayLabel }),
    sendFileSearchAction,
    sendAgentAction,
    onDiscussQuote: (quote) => discussionPanel.quoteIntoDiscussion(quote),
    fitAndSendSize,
    focusActiveTerminal,
  });

  const ledgerPanel = createLedgerController({
    workspaceBodyElement,
    getActiveTray: () => ({ key: activeTrayKey, label: activeTrayLabel }),
    getRepositories: () => latestRepositories,
    getRepositoryNicknames: () => latestRepositoryNicknames,
    getTrays: () => latestTrays,
    sendLedgerAction,
    armPendingDesktopClaim,
    fitAndSendSize,
    focusActiveTerminal,
  });

  const discussionPanel = createDiscussionController({
    getActiveOverlay: () => activeOverlay,
    getAgentQueue: () => agentQueue,
    sendDiscussionAction,
    sendAgentAction,
    revealLedgerItem: (itemId) => ledgerPanel.revealItem(itemId),
    armPendingDesktopClaim,
    focusActiveTerminal,
    onPanelStateChange: () => {
      renderAgentSidePane();
      renderStatus();
    },
  });

  function focusInFileSearchPane() {
    return sidePanels.focusInFileSearchPane();
  }

  function shouldAutoFocusTerminal() {
    if (sidePanels.isComposerOpen() || ledgerPanel.isDialogOpen() ||
        discussionPanel.isDialogOpen() || discussionPanel.isOpen() || shortcutReference.open) {
      return false;
    }
    if (activeOverlay !== "none") {
      return true;
    }
    return !focusInFileSearchPane() && !ledgerPanel.focusInLedgerPane();
  }

  function terminalShouldReceiveKey() {
    if (shortcutReference.open || sidePanels.isComposerOpen() || ledgerPanel.isDialogOpen() ||
        discussionPanel.isDialogOpen()) {
      return false;
    }
    const activeElement = document.activeElement;
    return activeElement === document.body || activeElement === surfaceElement ||
      surfaceElement.contains(activeElement);
  }

  function focusActiveTerminal() {
    if (discussionPanel.isOpen() || discussionPanel.isDialogOpen()) {
      return;
    }
    if (activeOverlay === "none" && activePaneView !== null) {
      const focused = paneTerminals.get(paneTerminalKey(activeTrayKey, activePaneView.focusedPane));
      if (focused?.terminal) {
        focused.terminal.focus();
        return;
      }
    }
    terminal.focus();
  }

  function showShortcutReference() {
    if (!shortcutReference.open) {
      shortcutReference.showModal();
    }
  }

  agentQueueToggleButton.addEventListener("click", () => {
    sendAgentAction({ action: "toggleSidePane" });
    focusActiveTerminal();
  });
  agentCloseSidePaneButton.addEventListener("click", () => {
    sendAgentAction({ action: "toggleSidePane" });
    focusActiveTerminal();
  });
  agentOpenPickerButton.addEventListener("click", () => {
    sendAgentAction({ action: "togglePicker" });
    focusActiveTerminal();
  });
  function submitArmedArchiveConfirmation(confirmed) {
    if (!armedArchiveConfirm) {
      return false;
    }
    if (confirmed && armedArchiveConfirm.replaced) {
      // Another client cleared/replaced the pending confirmation while the user was looking at
      // an earlier target: require explicit re-confirmation so a stray 'Y' or click cannot
      // archive the replacement target accidentally.
      armedArchiveConfirm.replaced = false;
      lastUnresolvedArchiveKey = archiveTargetKey(armedArchiveConfirm);
      if (agentArchiveConfirmTextElement && armedArchiveConfirm.kind === "discussion") {
        const label = armedArchiveConfirm.topic
          ? `"${armedArchiveConfirm.topic}" (${armedArchiveConfirm.discussionId})`
          : armedArchiveConfirm.discussionId;
        agentArchiveConfirmTextElement.textContent =
          `Confirm archive of ${label}? Press Y again or click Stop & Archive.`;
      } else if (agentArchiveConfirmTextElement) {
        const label = armedArchiveConfirm.sessionId || "working agent";
        agentArchiveConfirmTextElement.textContent =
          `Confirm archive of agent ${label}? Press Y again or click Stop & Archive.`;
      }
      renderStatus();
      return true;
    }
    const target = armedArchiveConfirm;
    target.submitted = true;
    lastUnresolvedArchiveKey = null;
    if (target.kind === "discussion") {
      sendDiscussionAction({
        action: "confirmArchive",
        discussionId: target.discussionId,
        confirmationGeneration: target.generation,
        confirmed,
      });
    } else {
      sendAgentAction({
        action: "confirmArchive",
        sessionId: target.sessionId,
        confirmationGeneration: target.generation,
        confirmed,
      });
    }
    return true;
  }

  agentArchiveConfirmYesButton.addEventListener("click", () => {
    submitArmedArchiveConfirmation(true);
    if (!discussionPanel.isOpen()) {
      focusActiveTerminal();
    }
  });
  agentArchiveConfirmNoButton.addEventListener("click", () => {
    submitArmedArchiveConfirmation(false);
    if (!discussionPanel.isOpen()) {
      focusActiveTerminal();
    }
  });
  if (agentLaunchDiscussionButton) {
    agentLaunchDiscussionButton.addEventListener("click", () => {
      discussionPanel.openCreateDialog();
    });
  }
  for (const button of document.querySelectorAll(".agent-launch-button")) {
    button.addEventListener("click", () => {
      sendAgentAction({ action: "launch", provider: button.dataset.provider });
      focusActiveTerminal();
    });
  }

  if (fitPanesButton) {
    fitPanesButton.addEventListener("click", () => {
      fitDisplayManually();
      focusActiveTerminal();
    });
  }
  shortcutHelpButton.addEventListener("click", showShortcutReference);
  shortcutReference.addEventListener("close", focusActiveTerminal);
  shortcutReference.addEventListener("keydown", (event) => {
    if (isEscapeKey(event) && event.repeat) {
      event.preventDefault();
    }
  });

  function paneTerminalOwnsInput() {
    return activeOverlay === "none" && !paneTextSelection.isActive() &&
      !discussionPanel.isOpen() && !discussionPanel.isDialogOpen();
  }

  function primaryTerminalOwnsInput() {
    return (activeOverlay !== "none" || activePaneView === null) &&
      !discussionPanel.isOpen() && !discussionPanel.isDialogOpen();
  }

  function isEditableElement(el) {
    if (!el || typeof el !== "object") {
      return false;
    }
    const tag = String(el.tagName || "").toUpperCase();
    return tag === "INPUT" || tag === "TEXTAREA" || tag === "SELECT" || Boolean(el.isContentEditable);
  }

  function isTabKey(event) {
    return event.key === "Tab" || event.code === "Tab" || event.keyCode === 9;
  }

  function isEscapeKey(event) {
    return event.key === "Escape" || event.code === "Escape" || event.keyCode === 27;
  }

  function isModifierOnlyKey(event) {
    return event.key === "Shift" || event.key === "Control" || event.key === "Alt" ||
      event.key === "Meta" || event.code === "ShiftLeft" || event.code === "ShiftRight" ||
      event.code === "ControlLeft" || event.code === "ControlRight" ||
      event.code === "AltLeft" || event.code === "AltRight" ||
      event.code === "MetaLeft" || event.code === "MetaRight";
  }

  function trayNumberFromDigit(event) {
    const codeMatch = /^Digit([1-9])$/.exec(event.code || "");
    if (codeMatch) {
      return Number(codeMatch[1]);
    }
    if (/^[1-9]$/.test(event.key || "")) {
      return Number(event.key);
    }
    return null;
  }

  function trayActionConfirmationFromKey(event) {
    if (event.altKey || event.ctrlKey || event.metaKey) {
      return null;
    }
    const key = event.key || "";
    if (key.toLowerCase() === "y" || key.toLowerCase() === "n") {
      return key.toLowerCase();
    }
    return null;
  }

  function arrowDirectionFromKey(event) {
    const directions = {
      ArrowUp: "up",
      ArrowDown: "down",
      ArrowLeft: "left",
      ArrowRight: "right",
    };
    return directions[event.key] || directions[event.code] || null;
  }

  const MOUSE_WHEEL_LINES_PER_STEP = 3;

  function pageScrollDirectionFromKey(event) {
    if (event.key === "PageUp" || event.code === "PageUp") {
      return -1;
    }
    if (event.key === "PageDown" || event.code === "PageDown") {
      return 1;
    }
    return 0;
  }

  function halfPageLineCount(term) {
    const rows = Math.max(1, term?.rows || 24);
    return Math.max(1, Math.floor(rows / 2));
  }

  function scrollTerminalHalfPage(term, direction, sendInput) {
    if (!term || direction === 0) {
      return false;
    }
    const halfPage = halfPageLineCount(term);
    const mouseMode = term.modes?.mouseTrackingMode || "none";
    if (mouseMode !== "none" && mouseMode !== "x10") {
      const cols = Math.max(1, term.cols || 80);
      const rows = Math.max(1, term.rows || 24);
      const col = Math.max(1, Math.ceil(cols / 2));
      const row = Math.max(1, Math.ceil(rows / 2));
      const button = direction < 0 ? 64 : 65;
      const steps = Math.max(1, Math.round(halfPage / MOUSE_WHEEL_LINES_PER_STEP));
      sendInput(`\x1b[<${button};${col};${row}M`.repeat(steps));
      return true;
    }
    if (term.buffer?.active?.type === "alternate") {
      const appCursor = Boolean(term.modes?.applicationCursorKeysMode);
      const seq = direction < 0
        ? (appCursor ? "\x1bOA" : "\x1b[A")
        : (appCursor ? "\x1bOB" : "\x1b[B");
      sendInput(seq.repeat(halfPage));
      return true;
    }
    term.scrollLines(direction * halfPage);
    return true;
  }

  function scrollActivePaneHalfPage(direction) {
    const record = focusedPaneRecord();
    if (record?.terminal) {
      return scrollTerminalHalfPage(
        record.terminal,
        direction,
        (data) => sendPaneInput(record, data),
      );
    }
    if (activePaneView === null) {
      return scrollTerminalHalfPage(
        terminal,
        direction,
        (data) => sendCommand(BrowserToBridgeDiscriminator.TERMINAL_INPUT, data),
      );
    }
    return false;
  }

  const heldEscapePaneBindings = new Map([
    ["v", "splitLeftToRight"],
    ["h", "splitAboveBelow"],
    ["s", "toggleSelectionOrSwap"],
    ["[", "promote"],
    ["]", "descend"],
    ["=", "grow"],
    ["+", "grow"],
    ["-", "shrink"],
    ["e", "equalize"],
    ["m", "toggleMove"],
    ["r", "rotate"],
    ["z", "toggleMaximize"],
    ["x", "close"],
  ]);

  function classifyHeldEscapeAction(event) {
    if (event.altKey || event.ctrlKey || event.metaKey) {
      return null;
    }
    if (activeOverlay === "searchEditor") {
      if (!event.shiftKey && event.key?.toLowerCase() === "p") {
        return { type: KeyActionType.CLIPBOARD_ACTION, payload: { action: "paste" } };
      }
      return null;
    }
    if (activeOverlay === "searchHistory") {
      return null;
    }
    if (event.key === "?") {
      return { type: KeyActionType.SHOW_SHORTCUTS };
    }
    if (!event.shiftKey) {
      if (event.code === "Digit0" || event.key === "0") {
        return { type: KeyActionType.FIT_DISPLAY };
      }
      const trayNumber = trayNumberFromDigit(event);
      if (trayNumber !== null) {
        return { type: KeyActionType.SWITCH_TRAY, trayNumber };
      }
      const lower = event.key?.toLowerCase();
      if (lower === "w") {
        return { type: KeyActionType.TOGGLE_WORKTREE_MANAGER };
      }
      if (lower === "c" && activeOverlay !== "worktreeManagement") {
        return { type: KeyActionType.CLIPBOARD_ACTION, payload: { action: "togglePicker" } };
      }
      if (lower === "t" && activeOverlay === "none") {
        return { type: KeyActionType.ENTER_TEXT_SELECTION };
      }
      if (lower === "e" && activeOverlay === "none" && paneTextSelection.isActive()) {
        return {
          type: KeyActionType.CLIPBOARD_ACTION,
          payload: { action: "editSelectionSearch", text: paneTextSelection.searchQuery() },
        };
      }
      if (lower === "r" && activeOverlay === "none" && paneTextSelection.isActive()) {
        return {
          type: KeyActionType.CLIPBOARD_ACTION,
          payload: { action: "openSelectionSearchHistory" },
        };
      }
      if (lower === "y") {
        if (focusInFileSearchPane()) {
          const copyPath = sidePanels.selectedFileSearchCopyPath();
          if (copyPath) {
            return {
              type: KeyActionType.FILE_SEARCH_ACTION,
              payload: { action: "copySelectedPath", path: copyPath },
            };
          }
          return { type: KeyActionType.CONSUME };
        }
        if (activeOverlay === "clipboardPicker") {
          return { type: KeyActionType.CLIPBOARD_ACTION, payload: { action: "promote" } };
        }
        if (activeOverlay === "none") {
          if (paneTextSelection.isActive()) {
            if (!paneTextSelection.hasSelection()) {
              paneTextSelection.showAnchorHint();
              return { type: KeyActionType.CONSUME };
            }
            const text = paneTextSelection.extractText();
            paneTextSelection.exit();
            if (text.length > 0) {
              paneMouseSelection.writeTextToBrowserClipboard(text);
              return {
                type: KeyActionType.CLIPBOARD_ACTION,
                payload: { action: "copy", text, source: "paneSelection" },
              };
            }
            return { type: KeyActionType.CONSUME };
          }
          const mouseSelection = activeXtermMouseSelection();
          if (mouseSelection.length > 0) {
            clearActiveXtermMouseSelection();
            paneMouseSelection.writeTextToBrowserClipboard(mouseSelection);
            return {
              type: KeyActionType.CLIPBOARD_ACTION,
              payload: { action: "copy", text: mouseSelection, source: "paneSelection" },
            };
          }
          return {
            type: KeyActionType.CLIPBOARD_ACTION,
            payload: { action: "copy", source: "paneSelection" },
          };
        }
      }
      if (lower === "p" && activeOverlay === "none") {
        if (paneTextSelection.isActive()) {
          if (paneTextSelection.isSearching()) {
            return {
              type: KeyActionType.CLIPBOARD_ACTION,
              payload: { action: "pasteToSelectionSearch" },
            };
          }
          return { type: KeyActionType.CONSUME };
        }
        return { type: KeyActionType.CLIPBOARD_ACTION, payload: { action: "paste" } };
      }
      if (lower === "q") {
        return { type: KeyActionType.AGENT_ACTION, payload: { action: "toggleSidePane" } };
      }
      if (lower === "a") {
        return { type: KeyActionType.AGENT_ACTION, payload: { action: "togglePicker" } };
      }
      if (lower === "f") {
        if (sidePanels.isFileSearchOpen() && !focusInFileSearchPane()) {
          sidePanels.focusFileSearchInput();
          return { type: KeyActionType.CONSUME };
        }
        return { type: KeyActionType.FILE_SEARCH_ACTION, payload: { action: "toggle" } };
      }
      if (lower === "b") {
        return { type: KeyActionType.LEDGER_ACTION, payload: { action: "toggle" } };
      }
      if (lower === "j") {
        if (activeOverlay === "ledgerPicker") {
          return { type: KeyActionType.LEDGER_ACTION, payload: { action: "pickerJump" } };
        }
        return { type: KeyActionType.AGENT_ACTION, payload: { action: "quickJump" } };
      }
      if (lower === "i") {
        if (activeOverlay === "clipboardPicker") {
          return {
            type: KeyActionType.CLIPBOARD_ACTION,
            payload: { action: "quoteToExisting" },
          };
        }
        if (activeOverlay === "none") {
          if (focusInFileSearchPane()) {
            const quote = sidePanels.selectedFileSearchQuoteContext();
            if (quote !== null) {
              return {
                type: KeyActionType.AGENT_ACTION,
                payload: {
                  action: "quoteToExisting",
                  quotedText: quote.text,
                  quotedSource: quote.sourceLabel,
                  quotedLanguage: quote.language,
                },
              };
            }
            return { type: KeyActionType.CONSUME };
          }
          if (paneTextSelection.isActive()) {
            if (!paneTextSelection.hasSelection()) {
              paneTextSelection.showAnchorHint();
              return { type: KeyActionType.CONSUME };
            }
            const text = paneTextSelection.extractText();
            paneTextSelection.exit();
            if (text.length > 0) {
              return {
                type: KeyActionType.AGENT_ACTION,
                payload: {
                  action: "quoteToExisting",
                  quotedText: text,
                  quotedSource: "Pane selection",
                },
              };
            }
          }
          const mouseSelection = activeXtermMouseSelection();
          if (mouseSelection.length > 0) {
            clearActiveXtermMouseSelection();
            return {
              type: KeyActionType.AGENT_ACTION,
              payload: {
                action: "quoteToExisting",
                quotedText: mouseSelection,
                quotedSource: "Pane selection",
              },
            };
          }
          return {
            type: KeyActionType.AGENT_ACTION,
            payload: { action: "quoteToExisting" },
          };
        }
      }
      const providerForKey = (k) => {
        if (k === "l") return "claude";
        if (k === "o") return "codex";
        if (k === "g") return "antigravity";
        return null;
      };
      const agentProvider = providerForKey(lower);
      if (agentProvider !== null) {
        if (activeOverlay === "clipboardPicker") {
          return {
            type: KeyActionType.CLIPBOARD_ACTION,
            payload: { action: "quoteToAgent", provider: agentProvider, pickTray: false },
          };
        }
        if (activeOverlay === "ledgerPicker") {
          return {
            type: KeyActionType.LEDGER_ACTION,
            payload: { action: "pickerQuickDispatch", provider: agentProvider },
          };
        }
        if (activeOverlay === "none") {
          if (focusInFileSearchPane()) {
            const quote = sidePanels.selectedFileSearchQuoteContext();
            if (quote !== null) {
              sidePanels.openPromptComposer({
                provider: agentProvider,
                trayKey: activeTrayKey,
                trayLabel: activeTrayLabel,
                text: quote.text,
                sourceLabel: quote.sourceLabel,
                language: quote.language,
              });
            }
            return { type: KeyActionType.CONSUME };
          }
          if (paneTextSelection.isActive()) {
            if (!paneTextSelection.hasSelection()) {
              paneTextSelection.showAnchorHint();
              return { type: KeyActionType.CONSUME };
            }
            const text = paneTextSelection.extractText();
            paneTextSelection.exit();
            if (text.length > 0) {
              sidePanels.openPromptComposer({
                provider: agentProvider,
                trayKey: activeTrayKey,
                trayLabel: activeTrayLabel,
                text,
                sourceLabel: "Pane selection",
              });
              return { type: KeyActionType.CONSUME };
            }
          }
          const mouseSelection = activeXtermMouseSelection();
          if (mouseSelection.length > 0) {
            clearActiveXtermMouseSelection();
            sidePanels.openPromptComposer({
              provider: agentProvider,
              trayKey: activeTrayKey,
              trayLabel: activeTrayLabel,
              text: mouseSelection,
              sourceLabel: "Pane selection",
            });
            return { type: KeyActionType.CONSUME };
          }
          return {
            type: KeyActionType.AGENT_ACTION,
            payload: { action: "launch", provider: agentProvider },
          };
        }
      }
    }
    if (event.shiftKey) {
      const lower = event.key?.toLowerCase();
      if (lower === "b") {
        return { type: KeyActionType.LEDGER_ACTION, payload: { action: "togglePicker" } };
      }
      if (lower === "y" && focusInFileSearchPane()) {
        return { type: KeyActionType.FILE_SEARCH_ACTION, payload: { action: "copyAllPaths" } };
      }
      const shiftProvider = lower === "l" ? "claude" : lower === "o" ? "codex" : lower === "g" ? "antigravity" : null;
      if (shiftProvider !== null) {
        if (activeOverlay === "clipboardPicker") {
          return {
            type: KeyActionType.CLIPBOARD_ACTION,
            payload: { action: "quoteToAgent", provider: shiftProvider, pickTray: true },
          };
        }
        if (activeOverlay === "none") {
          if (focusInFileSearchPane()) {
            const quote = sidePanels.selectedFileSearchQuoteContext();
            if (quote !== null) {
              return {
                type: KeyActionType.AGENT_ACTION,
                payload: {
                  action: "launch",
                  provider: shiftProvider,
                  pickTray: true,
                  quotedText: quote.text,
                  quotedSource: quote.sourceLabel,
                  quotedLanguage: quote.language,
                },
              };
            }
            return { type: KeyActionType.CONSUME };
          }
          let quotedText = "";
          if (paneTextSelection.isActive()) {
            if (!paneTextSelection.hasSelection()) {
              paneTextSelection.showAnchorHint();
              return { type: KeyActionType.CONSUME };
            }
            quotedText = paneTextSelection.extractText();
            paneTextSelection.exit();
          } else {
            quotedText = activeXtermMouseSelection();
            if (quotedText.length > 0) {
              clearActiveXtermMouseSelection();
            }
          }
          return {
            type: KeyActionType.AGENT_ACTION,
            payload: quotedText.length > 0
              ? {
                action: "launch",
                provider: shiftProvider,
                pickTray: true,
                quotedText,
                quotedSource: "Pane selection",
              }
              : { action: "launch", provider: shiftProvider, pickTray: true },
          };
        }
      }
    }
    if (activeOverlay === "agentPicker" && !agentQueue?.pendingArchiveSessionId &&
        agentQueue?.pickerView !== "archive") {
      const lower = event.key?.toLowerCase();
      if (lower === "s") {
        return { type: KeyActionType.AGENT_ACTION, payload: { action: "togglePriority" } };
      }
      if (event.key === "ArrowUp" || event.code === "ArrowUp") {
        return {
          type: KeyActionType.AGENT_ACTION,
          payload: { action: "movePriority", direction: "up" },
        };
      }
      if (event.key === "ArrowDown" || event.code === "ArrowDown") {
        return {
          type: KeyActionType.AGENT_ACTION,
          payload: { action: "movePriority", direction: "down" },
        };
      }
      if (lower === "x") {
        return { type: KeyActionType.AGENT_ACTION, payload: { action: "archive" } };
      }
    }
    if (activeOverlay === "ledgerPicker" && !event.shiftKey) {
      const lower = event.key?.toLowerCase();
      if (lower === "d") {
        return { type: KeyActionType.LEDGER_ACTION, payload: { action: "pickerToggleDone" } };
      }
      if (lower === "x") {
        return { type: KeyActionType.LEDGER_ACTION, payload: { action: "pickerArchive" } };
      }
    }
    if (activeOverlay === "worktreeManagement" && !worktreeControls?.confirming) {
      if (worktreeControls?.canClear && event.key?.toLowerCase() === "c") {
        return { type: KeyActionType.WORKTREE_PICKER_COMMAND, command: "c" };
      }
      if (worktreeControls?.canRemove && event.key?.toLowerCase() === "d") {
        return { type: KeyActionType.WORKTREE_PICKER_COMMAND, command: "r" };
      }
    }
    if (activeOverlay === "none" && !event.shiftKey) {
      const action = heldEscapePaneBindings.get(event.key?.toLowerCase());
      if (action !== undefined) {
        return { type: KeyActionType.PANE_ACTION, action };
      }
    }
    return null;
  }

  function classifyTerminalKey(event) {
    if (paneMouseSelection.handleCopyShortcut(event)) {
      return { type: KeyActionType.CONSUME };
    }
    if (!isModifierOnlyKey(event)) {
      paneMouseSelection.hideOverlays();
    }
    if (activeOverlay === "none" && paneTextSelection.isActive()) {
      if (paneTextSelection.isSearching() &&
          (event.ctrlKey || event.metaKey) && !event.altKey &&
          (event.key || "").toLowerCase() === "v") {
        return { type: KeyActionType.PASS_TO_XTERM };
      }
      paneTextSelection.handleKey(event);
      return { type: KeyActionType.CONSUME };
    }
    if (armedArchiveConfirm !== null &&
        !event.altKey && !event.ctrlKey && !event.metaKey) {
      if (!event.repeat) {
        const decision = trayActionConfirmationFromKey(event);
        if (decision !== null) {
          submitArmedArchiveConfirmation(decision === "y");
          return { type: KeyActionType.CONSUME };
        }
      }
      return { type: KeyActionType.CONSUME };
    }
    if (paneMode === "closeConfirm") {
      if (event.key === "Enter" && !event.repeat && !event.altKey && !event.ctrlKey && !event.metaKey) {
        return { type: KeyActionType.PANE_ACTION, action: "confirmClose" };
      }
      return { type: KeyActionType.CONSUME };
    }
    if (worktreeControls?.confirming && !event.altKey && !event.ctrlKey && !event.metaKey) {
      if (!event.repeat) {
        const command = trayActionConfirmationFromKey(event);
        if (command !== null) {
          return { type: KeyActionType.WORKTREE_PICKER_COMMAND, command };
        }
        if (event.key === "Enter") {
          return { type: KeyActionType.WORKTREE_OVERLAY_NAVIGATION, navigation: "enter" };
        }
      }
      return { type: KeyActionType.CONSUME };
    }
    if (activeOverlay === "none" && !event.altKey && !event.ctrlKey && !event.metaKey) {
      if (event.shiftKey || paneMode !== "none") {
        const direction = arrowDirectionFromKey(event);
        if (direction !== null) {
          return { type: KeyActionType.PANE_ACTION, action: direction };
        }
      }
      if (paneMode === "none" && !event.shiftKey) {
        const scrollDirection = pageScrollDirectionFromKey(event);
        if (scrollDirection !== 0) {
          return { type: KeyActionType.SCROLL_PANE, direction: scrollDirection };
        }
      }
      if (paneMode !== "none" && paneMode !== "selection" && event.key === "Enter") {
        return event.repeat
          ? { type: KeyActionType.CONSUME }
          : { type: KeyActionType.PANE_ACTION, action: "confirmMove" };
      }
    }
    if (isTabKey(event) && !event.altKey && !event.ctrlKey && !event.metaKey) {
      if (activeOverlay === "worktreeManagement") {
        return event.repeat
          ? { type: KeyActionType.CONSUME }
          : {
            type: KeyActionType.WORKTREE_OVERLAY_NAVIGATION,
            navigation: event.shiftKey ? "backtab" : "tab",
          };
      }
      if (activeOverlay === "agentPicker") {
        return (event.repeat || event.shiftKey)
          ? { type: KeyActionType.CONSUME }
          : {
            type: KeyActionType.WORKTREE_OVERLAY_NAVIGATION,
            navigation: "tab",
          };
      }
      if (activeOverlay === "ledgerPicker") {
        return (event.repeat || event.shiftKey)
          ? { type: KeyActionType.CONSUME }
          : {
            type: KeyActionType.WORKTREE_OVERLAY_NAVIGATION,
            navigation: "tab",
          };
      }
      return {
        type: KeyActionType.TERMINAL_INPUT,
        data: event.shiftKey ? "\x1b[Z" : "\t",
      };
    }
    return { type: KeyActionType.PASS_TO_XTERM };
  }

  function dispatchKeyAction(event, action) {
    if (action.type === KeyActionType.PASS_TO_XTERM) {
      return false;
    }

    event.preventDefault();
    if (action.type === KeyActionType.SWITCH_TRAY) {
      if (discussionPanel.isOpen()) {
        discussionPanel.closePanel();
      }
      armPendingDesktopClaim();
      sendTraySwitch(action.trayNumber);
    } else if (action.type === KeyActionType.FIT_DISPLAY) {
      fitDisplayManually();
    } else if (action.type === KeyActionType.SHOW_SHORTCUTS) {
      showShortcutReference();
    } else if (action.type === KeyActionType.TOGGLE_WORKTREE_MANAGER) {
      toggleWorktreeManager();
    } else if (action.type === KeyActionType.WORKTREE_PICKER_COMMAND) {
      sendWorktreePickerCommand(action.command);
    } else if (action.type === KeyActionType.WORKTREE_OVERLAY_NAVIGATION) {
      if (action.navigation === "enter") {
        armPendingDesktopClaim();
      }
      sendWorktreeOverlayNavigation(action.navigation);
    } else if (action.type === KeyActionType.PANE_ACTION) {
      armPendingDesktopClaim();
      sendPaneAction(action.action);
      if (focusInFileSearchPane()) {
        focusActiveTerminal();
      }
    } else if (action.type === KeyActionType.AGENT_ACTION) {
      if (action.payload?.action === "quickJump" || action.payload?.action === "focus" ||
          action.payload?.action === "launch") {
        armPendingDesktopClaim();
      }
      sendAgentAction(action.payload);
      if (action.payload?.action === "quickJump" && focusInFileSearchPane()) {
        focusActiveTerminal();
      }
    } else if (action.type === KeyActionType.CLIPBOARD_ACTION) {
      sendClipboardAction(action.payload);
    } else if (action.type === KeyActionType.FILE_SEARCH_ACTION) {
      sendFileSearchAction(action.payload);
    } else if (action.type === KeyActionType.LEDGER_ACTION) {
      if (action.payload?.action === "pickerJump" ||
          action.payload?.action === "pickerQuickDispatch") {
        armPendingDesktopClaim();
      }
      sendLedgerAction(action.payload);
    } else if (action.type === KeyActionType.DISCUSSION_ACTION) {
      sendDiscussionAction(action.payload);
    } else if (action.type === KeyActionType.ENTER_TEXT_SELECTION) {
      claimPaneSize(focusedPaneRecord());
      paneMouseSelection.hideOverlays();
      if (paneTextSelection.enter()) {
        sendClipboardAction({ action: "requestSelectionSearchHistory" });
        focusActiveTerminal();
      }
    } else if (action.type === KeyActionType.SCROLL_PANE) {
      scrollActivePaneHalfPage(action.direction);
    } else if (action.type === KeyActionType.TERMINAL_INPUT) {
      sendCommand(BrowserToBridgeDiscriminator.TERMINAL_INPUT, action.data);
    }
    return true;
  }

  function handleTerminalKey(event) {
    if (event.isComposing) {
      return false;
    }
    if (isEscapeKey(event) && !event.shiftKey && !event.altKey && !event.ctrlKey && !event.metaKey) {
      if (!event.repeat) {
        escapeHeld = true;
        escapeUsed = false;
        if (paneMouseSelection.isContextMenuOpen()) {
          paneMouseSelection.closeContextMenu();
          escapeUsed = true;
        }
      }
      event.preventDefault();
      return true;
    }
    const key = event.code || event.key;
    if (heldShortcutKeys.has(key)) {
      if (event.repeat) {
        event.preventDefault();
        return true;
      }
      heldShortcutKeys.delete(key);
    }
    if (escapeHeld && !isModifierOnlyKey(event)) {
      escapeUsed = true;
      const action = classifyHeldEscapeAction(event);
      if (action !== null) {
        heldShortcutKeys.add(key);
        if (event.repeat) {
          event.preventDefault();
          return true;
        }
        return dispatchKeyAction(event, action);
      }
    }
    if (armedArchiveConfirm !== null &&
        !isEditableElement(document.activeElement) &&
        !event.altKey && !event.ctrlKey && !event.metaKey) {
      const decision = trayActionConfirmationFromKey(event);
      if (decision !== null) {
        if (event.repeat) {
          event.preventDefault();
          return true;
        }
        event.preventDefault();
        submitArmedArchiveConfirmation(decision === "y");
        return true;
      }
    }
    if (focusInFileSearchPane() || discussionPanel.isOpen()) {
      return false;
    }
    return dispatchKeyAction(event, classifyTerminalKey(event));
  }

  document.addEventListener("keydown", (event) => {
    if ((terminalShouldReceiveKey() || focusInFileSearchPane()) && handleTerminalKey(event)) {
      event.stopImmediatePropagation();
    }
  }, true);

  document.addEventListener("copy", (event) => {
    paneMouseSelection.handleNativeCopyEvent(
      event,
      terminalShouldReceiveKey() && !focusInFileSearchPane() && !discussionPanel.isOpen(),
    );
  }, true);

  document.addEventListener("paste", (event) => {
    if (activeOverlay !== "none" || !paneTextSelection.isActive()) {
      return;
    }
    event.preventDefault();
    event.stopImmediatePropagation();
    if (paneTextSelection.isSearching()) {
      const pasted = event.clipboardData ? event.clipboardData.getData("text/plain") : "";
      paneTextSelection.appendSearchText(pasted);
    }
  }, true);

  document.addEventListener("keyup", (event) => {
    if (heldShortcutKeys.delete(event.code || event.key)) {
      event.preventDefault();
      event.stopImmediatePropagation();
    }
    if (isEscapeKey(event) && escapeHeld) {
      escapeHeld = false;
      if (!escapeUsed) {
        if (focusInFileSearchPane()) {
          focusActiveTerminal();
        } else if (discussionPanel.isOpen()) {
          discussionPanel.handleEscapeKey();
        } else if (terminalShouldReceiveKey()) {
          if (activeOverlay === "none" && paneTextSelection.isActive()) {
            if (!paneTextSelection.cancelSearch()) {
              paneTextSelection.exit();
            }
          } else {
            if (armedArchiveConfirm !== null) {
              armedArchiveConfirm.submitted = true;
              lastUnresolvedArchiveKey = null;
            }
            sendCommand(BrowserToBridgeDiscriminator.ESCAPE, "");
          }
        }
      }
      event.preventDefault();
      event.stopImmediatePropagation();
    }
  }, true);

  function resetHeldEscape() {
    escapeHeld = false;
  }

  window.addEventListener("blur", resetHeldEscape);
  window.addEventListener("focus", () => {
    if (document.visibilityState === "visible" && activeOverlay === "none") {
      claimVisiblePaneSizes();
    }
  });
  document.addEventListener("visibilitychange", () => {
    reportRenderedPaneVisibility();
    if (document.visibilityState === "visible" && document.hasFocus() &&
        activeOverlay === "none") {
      claimVisiblePaneSizes();
    }
  });
  document.addEventListener("focusin", () => {
    if (!terminalShouldReceiveKey() && !focusInFileSearchPane()) {
      resetHeldEscape();
    }
  });

  terminal.attachCustomKeyEventHandler((event) => {
    if (event.type === "keydown" && handleTerminalKey(event)) {
      return false;
    }
    return true;
  });

  terminal.onData((data) => {
    if (primaryTerminalOwnsInput()) {
      sendCommand(BrowserToBridgeDiscriminator.TERMINAL_INPUT, data);
    }
  });

  socket.addEventListener("open", () => {
    setConnectionState("connected");
    fitAndSendSize();
    reportRenderedPaneVisibility(true);
    flushPendingUserActivity();
    discussionPanel.onSocketOpen();
    if (shouldAutoFocusTerminal()) {
      terminal.focus();
    }
  });

  socket.addEventListener("message", (event) => {
    const bytes = event.data instanceof ArrayBuffer ? new Uint8Array(event.data) : encoder.encode(event.data);
    if (bytes.length === 0) {
      return;
    }
    const command = String.fromCharCode(bytes[0]);
    if (command === BridgeToBrowserDiscriminator.TERMINAL_OUTPUT) {
      const payload = decoder.decode(bytes.slice(1), { stream: true });
      terminal.write(payload);
      return;
    }
    if (command === BridgeToBrowserDiscriminator.PARENT_STATUS) {
      try {
        applyParentStatus(JSON.parse(statusDecoder.decode(bytes.slice(1))));
      } catch (error) {
        console.warn("Invalid parent status", error);
      }
      return;
    }
    if (command === BridgeToBrowserDiscriminator.PANE_OUTPUT) {
      consumePaneOutput(bytes.slice(1));
      return;
    }
    if (command === BridgeToBrowserDiscriminator.CLIPBOARD_SYNC) {
      try {
        const sync = JSON.parse(statusDecoder.decode(bytes.slice(1)));
        window.postMessage(
          {
            channel: "moe-clipboard",
            type: "editorUpdate",
            entryId: sync.entryId || "",
            sequence: Number(sync.sequence || 0),
            hash: sync.sha256Hex || "",
            source: sync.source || "editor",
            text: sync.text || "",
          },
          window.location.origin,
        );
        if (!clipboardExtensionConnected && document.hasFocus() &&
            navigator.clipboard && navigator.clipboard.writeText &&
            typeof sync.text === "string" && sync.text.length > 0) {
          navigator.clipboard.writeText(sync.text).catch(() => {});
        }
      } catch (error) {
        console.warn("Invalid clipboard sync", error);
      }
      return;
    }
    if (command === BridgeToBrowserDiscriminator.UI_EVENT) {
      try {
        const uiEvent = JSON.parse(statusDecoder.decode(bytes.slice(1)));
        if (uiEvent && uiEvent.event === "selectionSearchPaste") {
          paneTextSelection.appendSearchText(uiEvent.text || "");
          return;
        }
        if (uiEvent && uiEvent.event === "selectionSearchEditResult") {
          if (uiEvent.applied) {
            paneTextSelection.setSearchText(uiEvent.text || "");
          }
          return;
        }
        if (uiEvent && uiEvent.event === "selectionSearchHistory") {
          paneTextSelection.setSearchHistory(uiEvent.entries || []);
          return;
        }
        if (uiEvent && uiEvent.event === "selectionSearchHistoryPicked") {
          paneTextSelection.applyPickedSearch(uiEvent.text || "");
          return;
        }
        if (uiEvent && uiEvent.event === "hostResources") {
          applyHostResources(uiEvent);
          return;
        }
        if (uiEvent && uiEvent.event === "paneResized") {
          recordKnownPaneSize(uiEvent.trayKey, uiEvent.paneId, uiEvent.rows, uiEvent.cols);
          return;
        }
        window.dispatchEvent(new CustomEvent("moe-ui-event", { detail: uiEvent }));
      } catch (error) {
        console.warn("Invalid ui event", error);
      }
    }
  });

  window.addEventListener("message", (event) => {
    if (event.source !== window || event.origin !== window.location.origin) {
      return;
    }
    const data = event.data;
    if (!data || data.channel !== "moe-clipboard") {
      return;
    }
    if (data.type === "bridgeReady") {
      clipboardExtensionConnected = true;
      return;
    }
    if (data.type === "bridgeDisconnected") {
      clipboardExtensionConnected = false;
      return;
    }
    if (data.type !== "clientUpdate") {
      return;
    }
    if (typeof data.text === "string" && data.text.length > 0) {
      sendClipboardAction({ action: "syncFromClient", text: data.text, source: "client" });
    }
  });
  window.postMessage(
    { channel: "moe-clipboard", type: "bridgePing" },
    window.location.origin,
  );

  socket.addEventListener("close", () => {
    discussionPanel.onSocketClose();
    for (const record of paneTerminals.values()) {
      flushResizeCoalesce(record);
    }
    const pendingPayload = decoder.decode();
    if (pendingPayload) {
      terminal.write(pendingPayload);
    }
    setConnectionState("disconnected");
    fetch("/auth/session", { cache: "no-store" })
      .then((response) => {
        if (response.status === 401) {
          window.location.replace("/login");
        }
      })
      .catch(() => {});
  });

  window.addEventListener("resize", () => {
    if (windowResizeTimer !== null) {
      clearTimeout(windowResizeTimer);
    }
    windowResizeTimer = setTimeout(() => {
      windowResizeTimer = null;
      fitAndSendSize();
    }, WINDOW_RESIZE_DEBOUNCE_MS);
  });

  renderStatus();
  renderHostResources();
})();
)JS";
}

}  // namespace moe::bridge
