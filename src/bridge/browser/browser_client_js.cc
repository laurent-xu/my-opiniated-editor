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
  const agentSidePaneElement = document.getElementById("agent-side-pane");
  const agentSideSummaryElement = document.getElementById("agent-side-summary");
  const agentQueueListElement = document.getElementById("agent-queue-list");
  const agentSideNoticeElement = document.getElementById("agent-side-notice");
  const agentArchiveConfirmElement = document.getElementById("agent-archive-confirm");
  const agentArchiveConfirmYesButton = document.getElementById("agent-archive-confirm-yes");
  const agentArchiveConfirmNoButton = document.getElementById("agent-archive-confirm-no");
  const agentOpenPickerButton = document.getElementById("agent-open-picker");
  const agentCloseSidePaneButton = document.getElementById("agent-close-side-pane");
  const agentQueueToggleButton = document.getElementById("agent-queue-toggle");
  const fileSearchSidePane = document.getElementById("file-search-side-pane");
  const fileSearchToggleButton = document.getElementById("file-search-toggle");
  const fileSearchCloseButton = document.getElementById("file-search-close");
  const fileSearchSummary = document.getElementById("file-search-summary");
  const fileSearchFolderInput = document.getElementById("file-search-folder");
  const fileSearchResetFolderButton = document.getElementById("file-search-reset-folder");
  const fileSearchFileInput = document.getElementById("file-search-file-query");
  const fileSearchFileRegexButton = document.getElementById("file-search-file-regex");
  const fileSearchContentInput = document.getElementById("file-search-content-query");
  const fileSearchContentRegexButton = document.getElementById("file-search-content-regex");
  const fileSearchOpenButton = document.getElementById("file-search-open-btn");
  const fileSearchCopyOneButton = document.getElementById("file-search-copy-one-btn");
  const fileSearchCopyAllButton = document.getElementById("file-search-copy-all-btn");
  const fileSearchError = document.getElementById("file-search-error");
  const fileSearchNotice = document.getElementById("file-search-notice");
  const fileSearchResults = document.getElementById("file-search-results");
  const shortcutHelpButton = document.getElementById("shortcut-help");
  const shortcutReference = document.getElementById("shortcut-reference");
  const agentPromptComposer = document.getElementById("agent-prompt-composer");
  const agentComposerProviders = document.getElementById("agent-composer-providers");
  const agentComposerTarget = document.getElementById("agent-composer-target");
  const agentComposerMeta = document.getElementById("agent-composer-meta");
  const agentComposerHint = document.getElementById("agent-composer-hint");
  const agentPromptInput = document.getElementById("agent-prompt-input");
  const agentComposerCancel = document.getElementById("agent-composer-cancel");
  const agentComposerPasteOnly = document.getElementById("agent-composer-paste-only");
  const agentComposerSend = document.getElementById("agent-composer-send");
  const composerProviderPills = Array.from(document.querySelectorAll(".composer-provider-pill"));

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
  let clipboardStatus = null;
  let clipboardExtensionConnected = false;
  let worktreeLaunchProvider = null;
  let fileSearchStatus = null;
  let fileSearchWasOpen = false;
  let fileSearchItems = [];
  let fileSearchTotalMatches = 0;
  let fileSearchTruncated = false;
  let fileSearchSelectedIndex = 0;
  let fileSearchDebounceTimer = null;
  let composerState = { provider: "codex", targetTrayKey: "", targetTrayLabel: "" };
  let sidePaneWasOpen = true;
  let lastReportedVisibilityKey = null;
  let escapeHeld = false;
  let escapeUsed = false;
  const heldShortcutKeys = new Set();
  let activePaneView = null;
  let renderedPaneLayoutKey = null;
  let worktreeOverlayStartRow = null;
  const paneTerminals = new Map();
)JS" + browser_text_selection_js() +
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
  });

  const KeyActionType = Object.freeze({
    PASS_TO_XTERM: "passToXterm",
    CONSUME: "consume",
    SWITCH_TRAY: "switchTray",
    SHOW_SHORTCUTS: "showShortcuts",
    TOGGLE_WORKTREE_MANAGER: "toggleWorktreeManager",
    WORKTREE_PICKER_COMMAND: "worktreePickerCommand",
    WORKTREE_OVERLAY_NAVIGATION: "worktreeOverlayNavigation",
    PANE_ACTION: "paneAction",
    AGENT_ACTION: "agentAction",
    CLIPBOARD_ACTION: "clipboardAction",
    FILE_SEARCH_ACTION: "fileSearchAction",
    ENTER_TEXT_SELECTION: "enterTextSelection",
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

  function renderStatus() {
    const parts = [connectionState, activeTrayLabel];
    const counts = agentQueue?.counts;
    if (counts && counts.agents > 0) {
      parts.push(formatAgentSummary(counts));
    }
    if (paneTextSelection.isActive()) {
      parts.push(paneTextSelection.statusText());
    } else if (agentQueue?.pendingArchiveSessionId) {
      parts.push("Archive working agent? Y confirm; N or Esc cancel");
    } else if (activeOverlay === "clipboardPicker") {
      const view = clipboardStatus?.pickerView || "all";
      parts.push(
        `Clipboard (${view})`,
        "Tab All/Short/Long; Enter paste; Hold Esc + Y promote to top; Hold Esc + A/G/O/I quote; Esc close",
      );
    } else if (activeOverlay === "agentPicker") {
      const isArchive = agentQueue?.pickerView === "archive";
      const isSendQuote = agentQueue?.pickerMode === "sendQuote";
      parts.push(
        `${isSendQuote ? "Send Quote to Agent" : "Agents"} (${isArchive ? "Archive" : "Recent"})`,
        isSendQuote
          ? "Enter send quote to session; Tab Recent/Archive; Esc cancel"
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
    } else if (clipboardStatus?.notice) {
      parts.push(clipboardStatus.notice);
    } else if (agentQueue?.notice) {
      parts.push(agentQueue.notice);
    } else {
      parts.push("Hold Esc + W Worktrees; Q Queue; C Clipboard; T Select; Y/P Copy/Paste");
    }
    statusElement.textContent = parts.join(" | ");
    statusElement.title = statusElement.textContent;

    const actionCount = counts?.action || 0;
    const unreadCount = counts?.unread || 0;
    const activeCount = counts?.agents || 0;
    agentQueueToggleButton.classList.toggle("has-action", actionCount > 0);
    agentQueueToggleButton.classList.toggle("has-unread", actionCount === 0 && unreadCount > 0);
    agentQueueToggleButton.textContent = activeCount > 0 ? `Queue (${activeCount})` : "Queue";
    const sidePaneOpen = agentQueue ? Boolean(agentQueue.sidePaneOpen) : sidePaneWasOpen;
    agentQueueToggleButton.setAttribute("aria-expanded", String(sidePaneOpen));
  }

  function renderAgentSidePane() {
    const isOpen = Boolean(agentQueue?.sidePaneOpen);
    workspaceBodyElement.classList.toggle("agent-side-pane-open", isOpen);
    agentSidePaneElement.setAttribute("aria-hidden", String(!isOpen));

    const counts = agentQueue?.counts || { agents: 0, working: 0, action: 0, unread: 0 };
    agentSideSummaryElement.textContent =
      `W:${counts.working} A:${counts.action} U:${counts.unread}`;
    const archivedCount = agentQueue?.archivedCount || 0;
    agentOpenPickerButton.textContent = archivedCount > 0 ? `Picker (${archivedCount})` : "Picker";

    if (agentQueue?.notice) {
      agentSideNoticeElement.textContent = agentQueue.notice;
      agentSideNoticeElement.hidden = false;
    } else {
      agentSideNoticeElement.hidden = true;
    }
    agentArchiveConfirmElement.hidden = !agentQueue?.pendingArchiveSessionId;

    const sessions = agentQueue?.sessions || [];
    agentQueueListElement.replaceChildren();
    if (sessions.length === 0) {
      const empty = document.createElement("div");
      empty.className = "agent-queue-empty";
      empty.textContent =
        "No active agents. Hold Esc + O (Codex), A (Claude), or G (Agy) to launch in the focused pane.";
      agentQueueListElement.append(empty);
    } else {
      for (const session of sessions) {
        const row = document.createElement("div");
        row.className = `agent-queue-row agent-state-${session.state}`;
        row.setAttribute("role", "listitem");
        row.dataset.sessionId = session.id;
        if (session.trayKey === activeTrayKey && session.paneId === activePaneView?.focusedPane) {
          row.classList.add("agent-row-focused");
        }
        row.addEventListener("click", () => {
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

        const meta = document.createElement("div");
        meta.className = "agent-row-meta";
        const location = document.createElement("span");
        location.className = "agent-row-location";
        location.textContent = `${session.trayLabel} · pane ${session.paneId}`;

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
        focusActiveTerminal();
      });
    }
  }

  function setConnectionState(text) {
    connectionState = text;
    renderStatus();
  }

  function paneTerminalKey(trayKey, paneId) {
    return `${trayKey}\u0000${paneId}`;
  }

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
    };
    element.addEventListener("pointerdown", () => {
      if (activeOverlay !== "none" || paneMode !== "none" ||
          agentQueue?.pendingArchiveSessionId || activePaneView === null) {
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
    socket.send(body);
  }

  function sendPaneInput(record, data) {
    if (socket.readyState !== WebSocket.OPEN) {
      return;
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

  function fitPaneTerminalsIn(rootElement) {
    for (const record of paneTerminals.values()) {
      if (record.terminal === null || !rootElement.contains(record.element) ||
          record.element.clientWidth < 4 || record.element.clientHeight < 4) {
        continue;
      }
      record.fitAddon.fit();
      if (record.lastRows !== record.terminal.rows || record.lastCols !== record.terminal.cols) {
        record.lastRows = record.terminal.rows;
        record.lastCols = record.terminal.cols;
        sendPaneResize(record);
      }
    }
  }

  function fitVisiblePaneTerminals() {
    if (surfaceElement.classList.contains("pane-view-active") ||
        surfaceElement.classList.contains("pane-overlay-background-active")) {
      fitPaneTerminalsIn(paneRootElement);
      if (paneTextSelection.isActive()) {
        paneTextSelection.render();
      }
    }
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
        scrollTops.set(key, viewport.scrollTop);
      }
    }
    return scrollTops;
  }

  function restorePaneScrollTops(scrollTops) {
    for (const [key, scrollTop] of scrollTops) {
      const record = paneTerminals.get(key);
      if (record === undefined) {
        continue;
      }
      const viewport = record.element.querySelector(".xterm-viewport");
      if (viewport !== null) {
        viewport.scrollTop = scrollTop;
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

  function renderPaneView(paneView) {
    activePaneView = paneView;
    const panesVisible = paneView !== null && activeOverlay === "none";
    const overlayBackgroundVisible =
      paneView !== null && activeOverlay === "worktreeManagement";
    surfaceElement.classList.toggle("pane-view-active", panesVisible);
    surfaceElement.classList.toggle(
      "pane-overlay-background-active", overlayBackgroundVisible);
    if (paneView === null || paneView.layout === undefined) {
      renderedPaneLayoutKey = null;
      paneRootElement.replaceChildren();
      return;
    }

    const currentPaneIds = new Set();
    collectPaneIds(paneView.layout, currentPaneIds);
    for (const [key, record] of paneTerminals) {
      if (record.trayKey === activeTrayKey && !currentPaneIds.has(record.paneId)) {
        if (record.terminal !== null) {
          record.terminal.dispose();
        }
        record.element.remove();
        paneTerminals.delete(key);
      }
    }

    const renderedRoot = paneView.maximized
      ? findPaneNode(paneView.layout, paneView.focusedPane)
      : paneView.layout;
    if (renderedRoot === null) {
      return;
    }
    const decorations = paneDecorations(paneView);
    const nextLayoutKey = paneLayoutStructureKey(activeTrayKey, renderedRoot);
    if (nextLayoutKey === renderedPaneLayoutKey && paneRootElement.firstElementChild !== null) {
      updatePaneNodeInPlace(paneRootElement.firstElementChild, renderedRoot, paneView, decorations);
      requestAnimationFrame(() => {
        fitVisiblePaneTerminals();
        focusActiveTerminal();
      });
      return;
    }

    const savedScrollTops = capturePaneScrollTops();
    stagePaneTerminalsIn(paneRootElement);
    const recordsToMount = [];
    paneRootElement.replaceChildren(buildPaneNode(
      renderedRoot, paneView, activeTrayKey, decorations, recordsToMount));
    renderedPaneLayoutKey = nextLayoutKey;
    for (const record of recordsToMount) {
      mountPaneTerminal(record);
    }
    fitVisiblePaneTerminals();
    requestAnimationFrame(() => {
      fitVisiblePaneTerminals();
      restorePaneScrollTops(savedScrollTops);
      focusActiveTerminal();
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
    const visible = activeOverlay === "worktreeManagement" &&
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
    record.terminal.write(bytes);
  }

  function applyParentStatus(status) {
    if (status.type !== "parent.status") {
      return;
    }
    worktreeControls = status.worktreeControls || null;
    agentQueue = status.agentQueue || null;
    clipboardStatus = status.clipboard || null;
    worktreeLaunchProvider = typeof status.worktreeLaunchProvider === "string"
      ? status.worktreeLaunchProvider
      : null;
    fileSearchStatus = status.fileSearch || null;
    renderFileSearchSidePane();
    if (typeof status.trayKey === "string" && status.trayKey.length > 0) {
      activeTrayKey = status.trayKey;
    }
    if (typeof status.trayLabel === "string" && status.trayLabel.length > 0) {
      activeTrayLabel = status.trayLabel;
    }
    if (typeof status.overlay === "string") {
      activeOverlay = status.overlay;
    }
    worktreeOverlayStartRow = Number.isInteger(status.worktreeOverlayStartRow)
      ? status.worktreeOverlayStartRow
      : null;
    if (typeof status.paneMode === "string") {
      paneMode = status.paneMode;
    }
    if (Number.isInteger(status.paneSelectedNodes) && status.paneSelectedNodes >= 0) {
      paneSelectedNodes = status.paneSelectedNodes;
    }
    if (activeOverlay !== "none" || paneMode !== "none") {
      paneTextSelection.exit(false);
    }
    renderPaneView(status.paneView || null);
    if (paneTextSelection.isActive()) {
      requestAnimationFrame(() => paneTextSelection.render());
    }
    renderWorktreeOverlayBackground();
    renderAgentSidePane();
    renderStatus();
    reportRenderedPaneVisibility();
  }

  function sendCommand(command, payload) {
    if (socket.readyState !== WebSocket.OPEN) {
      return;
    }
    const body = encoder.encode(`${command}${payload}`);
    socket.send(body);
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
    sendCommand(BrowserToBridgeDiscriminator.AGENT_ACTION, JSON.stringify(payload));
  }

  function sendClipboardAction(payload) {
    sendCommand(BrowserToBridgeDiscriminator.CLIPBOARD_ACTION, JSON.stringify(payload));
  }

  function sendFileSearchAction(payload) {
    sendCommand(BrowserToBridgeDiscriminator.FILE_SEARCH_ACTION, JSON.stringify(payload));
  }

  function activeXtermMouseSelection() {
    if (activeOverlay !== "none" || activePaneView === null) {
      return "";
    }
    const focused = paneTerminals.get(paneTerminalKey(activeTrayKey, activePaneView.focusedPane));
    if (!focused?.terminal || !focused.terminal.hasSelection()) {
      return "";
    }
    return focused.terminal.getSelection() || "";
  }

  function clearActiveXtermMouseSelection() {
    if (activePaneView === null) {
      return;
    }
    const focused = paneTerminals.get(paneTerminalKey(activeTrayKey, activePaneView.focusedPane));
    if (focused?.terminal) {
      focused.terminal.clearSelection();
    }
  }

  function fitAndSendSize() {
    fitAddon.fit();
    sendCommand(
      BrowserToBridgeDiscriminator.RESIZE,
      JSON.stringify({ columns: terminal.cols, rows: terminal.rows }),
    );
    requestAnimationFrame(() => {
      fitVisiblePaneTerminals();
      if (paneTextSelection.isActive()) {
        paneTextSelection.render();
      }
    });
    requestAnimationFrame(renderWorktreeOverlayBackground);
  }

  function focusInFileSearchPane() {
    const activeElement = document.activeElement;
    return activeElement !== null && fileSearchSidePane.contains(activeElement);
  }

  function terminalShouldReceiveKey() {
    if (shortcutReference.open || agentPromptComposer.open) {
      return false;
    }
    const activeElement = document.activeElement;
    return activeElement === document.body || activeElement === surfaceElement ||
      surfaceElement.contains(activeElement);
  }

  function dispatchFileSearchQuery() {
    if (fileSearchDebounceTimer !== null) {
      clearTimeout(fileSearchDebounceTimer);
      fileSearchDebounceTimer = null;
    }
    sendFileSearchAction({
      action: "query",
      folder: fileSearchFolderInput.value.trim(),
      fileQuery: fileSearchFileInput.value,
      fileRegex: fileSearchFileRegexButton.classList.contains("active"),
      contentQuery: fileSearchContentInput.value,
      contentRegex: fileSearchContentRegexButton.classList.contains("active"),
    });
  }

  function scheduleFileSearchQuery() {
    if (fileSearchDebounceTimer !== null) {
      clearTimeout(fileSearchDebounceTimer);
    }
    fileSearchDebounceTimer = setTimeout(dispatchFileSearchQuery, 90);
  }

  function selectedFileSearchItem() {
    if (fileSearchItems.length === 0) {
      return null;
    }
    const idx = Math.max(0, Math.min(fileSearchSelectedIndex, fileSearchItems.length - 1));
    return fileSearchItems[idx] || null;
  }

  function openSelectedSearchFile(forceNewPane = false) {
    const item = selectedFileSearchItem();
    if (!item) {
      return;
    }
    sendFileSearchAction({
      action: "openFile",
      path: item.absolutePath || item.relativePath,
      line: item.firstLine || 0,
      forceNewPane: Boolean(forceNewPane),
    });
    focusActiveTerminal();
  }

  function renderFileSearchResults() {
    fileSearchResults.replaceChildren();
    if (fileSearchItems.length === 0) {
      const empty = document.createElement("div");
      empty.className = "agent-queue-empty";
      empty.textContent = fileSearchStatus?.searching ? "Searching..." : "No matching files.";
      fileSearchResults.append(empty);
      fileSearchSummary.textContent = fileSearchStatus?.searching ? "..." : "0";
      return;
    }
    fileSearchSelectedIndex = Math.max(0, Math.min(fileSearchSelectedIndex, fileSearchItems.length - 1));
    fileSearchSummary.textContent = fileSearchTruncated
      ? `${fileSearchItems.length}/${fileSearchTotalMatches}`
      : `${fileSearchTotalMatches}`;
    for (let idx = 0; idx < fileSearchItems.length; ++idx) {
      const item = fileSearchItems[idx];
      const row = document.createElement("div");
      row.className = "file-search-item" + (idx === fileSearchSelectedIndex ? " selected" : "");
      row.setAttribute("role", "listitem");
      row.addEventListener("click", () => {
        fileSearchSelectedIndex = idx;
        renderFileSearchResults();
      });
      row.addEventListener("dblclick", () => {
        fileSearchSelectedIndex = idx;
        openSelectedSearchFile(false);
      });

      const top = document.createElement("div");
      top.className = "file-search-item-top";
      const pathEl = document.createElement("span");
      pathEl.className = "file-search-item-path";
      pathEl.textContent = item.relativePath;
      pathEl.title = item.absolutePath || item.relativePath;
      top.append(pathEl);
      if (item.matchCount > 0) {
        const badge = document.createElement("span");
        badge.className = "file-search-item-count";
        badge.textContent = `${item.matchCount}`;
        top.append(badge);
      }
      row.append(top);
      if (item.firstSnippet) {
        const snip = document.createElement("div");
        snip.className = "file-search-item-snippet";
        snip.textContent = item.firstLine > 0
          ? `L${item.firstLine}: ${item.firstSnippet}`
          : item.firstSnippet;
        row.append(snip);
      }
      fileSearchResults.append(row);
    }
    const selectedEl = fileSearchResults.children[fileSearchSelectedIndex];
    if (selectedEl && selectedEl.scrollIntoView) {
      selectedEl.scrollIntoView({ block: "nearest" });
    }
  }

  function renderFileSearchSidePane() {
    const isOpen = Boolean(fileSearchStatus?.open);
    workspaceBodyElement.classList.toggle("file-search-side-pane-open", isOpen);
    fileSearchSidePane.setAttribute("aria-hidden", String(!isOpen));
    fileSearchToggleButton.setAttribute("aria-expanded", String(isOpen));
    if (fileSearchStatus) {
      if (document.activeElement !== fileSearchFolderInput &&
          typeof fileSearchStatus.folder === "string") {
        fileSearchFolderInput.value = fileSearchStatus.folder;
      }
      if (document.activeElement !== fileSearchFileInput &&
          typeof fileSearchStatus.fileQuery === "string") {
        fileSearchFileInput.value = fileSearchStatus.fileQuery;
      }
      if (document.activeElement !== fileSearchContentInput &&
          typeof fileSearchStatus.contentQuery === "string") {
        fileSearchContentInput.value = fileSearchStatus.contentQuery;
      }
      fileSearchFileRegexButton.classList.toggle("active", Boolean(fileSearchStatus.fileRegex));
      fileSearchFileRegexButton.setAttribute("aria-pressed", String(Boolean(fileSearchStatus.fileRegex)));
      fileSearchFileInput.placeholder = fileSearchStatus.fileRegex
        ? "File name (regex)..."
        : "File name (fuzzy)...";
      fileSearchContentRegexButton.classList.toggle("active", Boolean(fileSearchStatus.contentRegex));
      fileSearchContentRegexButton.setAttribute("aria-pressed", String(Boolean(fileSearchStatus.contentRegex)));
      fileSearchContentInput.placeholder = fileSearchStatus.contentRegex
        ? "File content (regex)..."
        : "File content (literal)...";
      if (fileSearchStatus.error) {
        fileSearchError.textContent = fileSearchStatus.error;
        fileSearchError.hidden = false;
      } else {
        fileSearchError.hidden = true;
      }
      if (fileSearchStatus.notice) {
        fileSearchNotice.textContent = fileSearchStatus.notice;
        fileSearchNotice.hidden = false;
      } else {
        fileSearchNotice.hidden = true;
      }
    }
    if (isOpen !== fileSearchWasOpen) {
      fileSearchWasOpen = isOpen;
      requestAnimationFrame(() => {
        fitAndSendSize();
        if (isOpen) {
          fileSearchFileInput.focus();
          fileSearchFileInput.select();
        } else {
          focusActiveTerminal();
        }
      });
    }
  }

  fileSearchToggleButton.addEventListener("click", () => {
    sendFileSearchAction({ action: "toggle" });
  });
  fileSearchCloseButton.addEventListener("click", () => {
    sendFileSearchAction({ action: "toggle" });
  });
  fileSearchResetFolderButton.addEventListener("click", () => {
    sendFileSearchAction({ action: "resetFolder" });
  });
  fileSearchFolderInput.addEventListener("input", scheduleFileSearchQuery);
  fileSearchFileInput.addEventListener("input", scheduleFileSearchQuery);
  fileSearchContentInput.addEventListener("input", scheduleFileSearchQuery);
  fileSearchFileRegexButton.addEventListener("click", () => {
    fileSearchFileRegexButton.classList.toggle("active");
    dispatchFileSearchQuery();
  });
  fileSearchContentRegexButton.addEventListener("click", () => {
    fileSearchContentRegexButton.classList.toggle("active");
    dispatchFileSearchQuery();
  });
  function copyPathForSearchItem(item) {
    if (fileSearchStatus?.folderOverridden && item.absolutePath) {
      return item.absolutePath;
    }
    return item.relativePath;
  }

  fileSearchOpenButton.addEventListener("click", () => openSelectedSearchFile(false));
  fileSearchCopyOneButton.addEventListener("click", () => {
    const item = selectedFileSearchItem();
    if (item) {
      sendFileSearchAction({ action: "copySelectedPath", path: copyPathForSearchItem(item) });
    }
  });
  fileSearchCopyAllButton.addEventListener("click", () => {
    sendFileSearchAction({ action: "copyAllPaths" });
  });

  fileSearchSidePane.addEventListener("keydown", (event) => {
    if (escapeHeld) {
      return;
    }
    if ((event.key === "ArrowDown") || (event.ctrlKey && event.key.toLowerCase() === "j")) {
      event.preventDefault();
      if (fileSearchItems.length > 0) {
        fileSearchSelectedIndex = Math.min(fileSearchItems.length - 1, fileSearchSelectedIndex + 1);
        renderFileSearchResults();
      }
      return;
    }
    if ((event.key === "ArrowUp") || (event.ctrlKey && event.key.toLowerCase() === "k")) {
      event.preventDefault();
      if (fileSearchItems.length > 0) {
        fileSearchSelectedIndex = Math.max(0, fileSearchSelectedIndex - 1);
        renderFileSearchResults();
      }
      return;
    }
    if (event.key === "Enter" && !event.ctrlKey && !event.altKey && !event.metaKey) {
      event.preventDefault();
      openSelectedSearchFile(event.shiftKey);
    }
  });

  function formatQuotedMarkdown(text, language = "", sourceLabel = "") {
    let maxRun = 2;
    const matches = String(text || "").match(/`+/g) || [];
    for (const run of matches) {
      if (run.length > maxRun) {
        maxRun = run.length;
      }
    }
    const fence = "`".repeat(maxRun + 1);
    const header = sourceLabel && sourceLabel.includes(":") ? `${sourceLabel}\n` : "";
    const body = String(text || "").replace(/\r\n/g, "\n").replace(/\n$/, "");
    return `${header}${fence}${language || ""}\n${body}\n${fence}\n\n`;
  }

  function setComposerProvider(provider) {
    composerState.provider = provider || "codex";
    for (const pill of composerProviderPills) {
      pill.classList.toggle("active", pill.dataset.provider === composerState.provider);
    }
  }

  function openPromptComposer({
    mode = "newAgent",
    sessionId = "",
    provider,
    providerLabel = "",
    trayKey,
    trayLabel,
    paneId = "",
    text,
    sourceLabel = "",
    language = "",
    resuming = false,
  }) {
    composerState = {
      mode: mode === "existingSession" ? "existingSession" : "newAgent",
      sessionId: sessionId || "",
      provider: provider || "codex",
      targetTrayKey: trayKey || activeTrayKey,
      targetTrayLabel: trayLabel || activeTrayLabel,
      paneId: paneId || "",
    };
    const isExisting = composerState.mode === "existingSession";
    setComposerProvider(composerState.provider);
    agentComposerProviders.hidden = isExisting;
    agentComposerPasteOnly.hidden = !isExisting;
    agentComposerSend.textContent = isExisting ? "Send to Session" : "Send to Agent";
    agentComposerTarget.textContent = isExisting
      ? `to existing ${providerLabel || composerState.provider} (${composerState.targetTrayLabel}${composerState.paneId ? ` · pane ${composerState.paneId}` : ""})`
      : `in ${composerState.targetTrayLabel}`;
    agentComposerHint.innerHTML = isExisting
      ? "<kbd>Ctrl+Enter</kbd> paste &amp; send &middot; <kbd>Ctrl+Shift+Enter</kbd> paste only &middot; <kbd>Esc</kbd> cancel"
      : "<kbd>Ctrl+Enter</kbd> send &middot; <kbd>Alt+1/2/3</kbd> provider &middot; <kbd>Esc</kbd> cancel";
    const metaParts = [];
    if (sourceLabel) {
      metaParts.push(`Quoted from ${sourceLabel}`);
    }
    if (isExisting && resuming) {
      metaParts.push("Session is resuming — wait until ready before Send, or use Paste Only");
    }
    agentComposerMeta.textContent = metaParts.join(" · ");
    const formatted = formatQuotedMarkdown(text, language, sourceLabel);
    agentPromptInput.value = formatted;
    if (!agentPromptComposer.open) {
      agentPromptComposer.showModal();
    }
    requestAnimationFrame(() => {
      agentPromptInput.focus();
      agentPromptInput.setSelectionRange(formatted.length, formatted.length);
      agentPromptInput.scrollTop = agentPromptInput.scrollHeight;
    });
  }

  function submitPromptComposer(submit = true) {
    const promptText = agentPromptInput.value.trim();
    if (!promptText) {
      return;
    }
    const payload = composerState.mode === "existingSession"
      ? {
          action: "injectPrompt",
          sessionId: composerState.sessionId,
          initialPrompt: promptText,
          submit: Boolean(submit),
        }
      : {
          action: "launch",
          provider: composerState.provider,
          targetTrayKey: composerState.targetTrayKey,
          initialPrompt: promptText,
        };
    agentPromptComposer.close();
    sendAgentAction(payload);
    focusActiveTerminal();
  }

  for (const pill of composerProviderPills) {
    pill.addEventListener("click", () => {
      setComposerProvider(pill.dataset.provider);
      agentPromptInput.focus();
    });
  }
  agentComposerCancel.addEventListener("click", () => agentPromptComposer.close());
  agentComposerPasteOnly.addEventListener("click", () => submitPromptComposer(false));
  agentComposerSend.addEventListener("click", () => submitPromptComposer(true));
  agentPromptComposer.addEventListener("close", focusActiveTerminal);
  agentPromptComposer.addEventListener("keydown", (event) => {
    if ((event.ctrlKey || event.metaKey) && event.key === "Enter") {
      event.preventDefault();
      submitPromptComposer(!(composerState.mode === "existingSession" && event.shiftKey));
      return;
    }
    if (composerState.mode !== "existingSession" && event.altKey && !event.ctrlKey && !event.metaKey) {
      if (event.key === "1") {
        event.preventDefault();
        setComposerProvider("claude");
      } else if (event.key === "2") {
        event.preventDefault();
        setComposerProvider("codex");
      } else if (event.key === "3") {
        event.preventDefault();
        setComposerProvider("antigravity");
      }
    }
  });

  window.addEventListener("moe-ui-event", (event) => {
    const detail = event.detail;
    if (!detail) {
      return;
    }
    if (detail.event === "openPromptComposer") {
      openPromptComposer(detail);
    } else if (detail.event === "fileSearchResults") {
      fileSearchItems = Array.isArray(detail.items) ? detail.items : [];
      fileSearchTotalMatches = Number(detail.totalMatches || fileSearchItems.length);
      fileSearchTruncated = Boolean(detail.truncated);
      fileSearchSelectedIndex = 0;
      renderFileSearchResults();
    }
  });

  function focusActiveTerminal() {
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
  agentArchiveConfirmYesButton.addEventListener("click", () => {
    sendAgentAction({ action: "confirmArchive", confirmed: true });
    focusActiveTerminal();
  });
  agentArchiveConfirmNoButton.addEventListener("click", () => {
    sendAgentAction({ action: "confirmArchive", confirmed: false });
    focusActiveTerminal();
  });
  for (const button of document.querySelectorAll(".agent-launch-button")) {
    button.addEventListener("click", () => {
      sendAgentAction({ action: "launch", provider: button.dataset.provider });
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
    return activeOverlay === "none";
  }

  function primaryTerminalOwnsInput() {
    return activeOverlay !== "none" || activePaneView === null;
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
    if (event.key === "?") {
      return { type: KeyActionType.SHOW_SHORTCUTS };
    }
    if (!event.shiftKey) {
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
        return { type: KeyActionType.ENTER_TEXT_SELECTION, shape: "char" };
      }
      if (lower === "y") {
        if (focusInFileSearchPane()) {
          const item = selectedFileSearchItem();
          if (item) {
            return {
              type: KeyActionType.FILE_SEARCH_ACTION,
              payload: { action: "copySelectedPath", path: copyPathForSearchItem(item) },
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
        return { type: KeyActionType.CLIPBOARD_ACTION, payload: { action: "paste" } };
      }
      if (lower === "q") {
        return { type: KeyActionType.AGENT_ACTION, payload: { action: "toggleSidePane" } };
      }
      if (lower === "f") {
        return { type: KeyActionType.AGENT_ACTION, payload: { action: "togglePicker" } };
      }
      if (lower === "j" || event.code === "Space" || event.key === " ") {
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
        if (k === "a") return "claude";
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
        if (activeOverlay === "none") {
          if (paneTextSelection.isActive()) {
            if (!paneTextSelection.hasSelection()) {
              paneTextSelection.showAnchorHint();
              return { type: KeyActionType.CONSUME };
            }
            const text = paneTextSelection.extractText();
            paneTextSelection.exit();
            if (text.length > 0) {
              openPromptComposer({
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
            openPromptComposer({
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
      if (lower === "f") {
        if (fileSearchStatus?.open && !focusInFileSearchPane()) {
          fileSearchFileInput.focus();
          fileSearchFileInput.select();
          return { type: KeyActionType.CONSUME };
        }
        return { type: KeyActionType.FILE_SEARCH_ACTION, payload: { action: "toggle" } };
      }
      if (lower === "y" && focusInFileSearchPane()) {
        return { type: KeyActionType.FILE_SEARCH_ACTION, payload: { action: "copyAllPaths" } };
      }
      if (activeOverlay === "none" && lower === "t") {
        return { type: KeyActionType.ENTER_TEXT_SELECTION, shape: "line" };
      }
      const shiftProvider = lower === "a" ? "claude" : lower === "o" ? "codex" : lower === "g" ? "antigravity" : null;
      if (shiftProvider !== null) {
        if (activeOverlay === "clipboardPicker") {
          return {
            type: KeyActionType.CLIPBOARD_ACTION,
            payload: { action: "quoteToAgent", provider: shiftProvider, pickTray: true },
          };
        }
        if (activeOverlay === "none") {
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
    if (paneTextSelection.isActive()) {
      paneTextSelection.handleKey(event);
      return { type: KeyActionType.CONSUME };
    }
    if (agentQueue?.pendingArchiveSessionId && !event.altKey && !event.ctrlKey && !event.metaKey) {
      if (!event.repeat) {
        const decision = trayActionConfirmationFromKey(event);
        if (decision !== null) {
          return {
            type: KeyActionType.AGENT_ACTION,
            payload: { action: "confirmArchive", confirmed: decision === "y" },
          };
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
      if (paneMode !== "none" && paneMode !== "selection" && event.key === "Enter") {
        return event.repeat
          ? { type: KeyActionType.CONSUME }
          : { type: KeyActionType.PANE_ACTION, action: "confirmMove" };
      }
    }
    if (isTabKey(event) && !event.altKey && !event.ctrlKey && !event.metaKey) {
      if (activeOverlay === "worktreeManagement" || activeOverlay === "agentPicker" ||
          activeOverlay === "clipboardPicker") {
        return event.repeat
          ? { type: KeyActionType.CONSUME }
          : {
            type: KeyActionType.WORKTREE_OVERLAY_NAVIGATION,
            navigation: event.shiftKey ? "backtab" : "tab",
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
      sendTraySwitch(action.trayNumber);
    } else if (action.type === KeyActionType.SHOW_SHORTCUTS) {
      showShortcutReference();
    } else if (action.type === KeyActionType.TOGGLE_WORKTREE_MANAGER) {
      toggleWorktreeManager();
    } else if (action.type === KeyActionType.WORKTREE_PICKER_COMMAND) {
      sendWorktreePickerCommand(action.command);
    } else if (action.type === KeyActionType.WORKTREE_OVERLAY_NAVIGATION) {
      sendWorktreeOverlayNavigation(action.navigation);
    } else if (action.type === KeyActionType.PANE_ACTION) {
      sendPaneAction(action.action);
    } else if (action.type === KeyActionType.AGENT_ACTION) {
      sendAgentAction(action.payload);
    } else if (action.type === KeyActionType.CLIPBOARD_ACTION) {
      sendClipboardAction(action.payload);
    } else if (action.type === KeyActionType.FILE_SEARCH_ACTION) {
      sendFileSearchAction(action.payload);
    } else if (action.type === KeyActionType.ENTER_TEXT_SELECTION) {
      paneTextSelection.enter(action.shape);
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
    if (focusInFileSearchPane()) {
      return false;
    }
    return dispatchKeyAction(event, classifyTerminalKey(event));
  }

  document.addEventListener("keydown", (event) => {
    if ((terminalShouldReceiveKey() || focusInFileSearchPane()) && handleTerminalKey(event)) {
      event.stopImmediatePropagation();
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
        } else if (terminalShouldReceiveKey()) {
          if (paneTextSelection.isActive()) {
            if (!paneTextSelection.cancelSearch()) {
              paneTextSelection.exit();
            }
          } else {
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
  document.addEventListener("visibilitychange", () => {
    reportRenderedPaneVisibility();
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
    terminal.focus();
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
    fitAndSendSize();
  });

  renderStatus();
})();
)JS";
}

}  // namespace moe::bridge
