#include "src/bridge/browser/browser_assets.h"
#include "src/bridge/browser/browser_font_families.h"
#include "src/bridge/protocol/application_message_discriminators.h"

namespace moe::bridge {

std::string browser_client_js() {
  return std::string(R"JS((async () => {
  const terminalElement = document.getElementById("terminal");
  const paneRootElement = document.getElementById("pane-root");
  const panePreviewRootElement = document.getElementById("pane-preview-root");
  const paneStagingElement = document.getElementById("pane-staging");
  const worktreeOverlayBackgroundElement =
    document.getElementById("worktree-overlay-background");
  const surfaceElement = document.getElementById("surface");
  const statusElement = document.getElementById("status");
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
  let escapeHeld = false;
  let escapeUsed = false;
  const heldShortcutKeys = new Set();
  let activePaneView = null;
  let activePanePreview = null;
  let worktreeOverlayStartRow = null;
  const paneTerminals = new Map();

  const KeyActionType = Object.freeze({
    PASS_TO_XTERM: "passToXterm",
    CONSUME: "consume",
    SWITCH_TRAY: "switchTray",
    SWITCH_PREVIOUS_TRAY: "switchPreviousTray",
    SHOW_SHORTCUTS: "showShortcuts",
    TOGGLE_WORKTREE_MANAGER: "toggleWorktreeManager",
    WORKTREE_PICKER_COMMAND: "worktreePickerCommand",
    WORKTREE_OVERLAY_NAVIGATION: "worktreeOverlayNavigation",
    PANE_ACTION: "paneAction",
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
  });
  const BridgeToBrowserDiscriminator = Object.freeze({
    TERMINAL_OUTPUT: ")JS" +
         protocol::bridge_to_browser_discriminator::TERMINAL_OUTPUT + R"JS(",
    PARENT_STATUS: ")JS" +
         protocol::bridge_to_browser_discriminator::PARENT_STATUS + R"JS(",
    PANE_OUTPUT: ")JS" +
         protocol::bridge_to_browser_discriminator::PANE_OUTPUT + R"JS(",
  });

  function renderStatus() {
    const parts = [connectionState, activeTrayLabel];
    if (activeOverlay === "worktreeManagement") {
      parts.push("Worktrees");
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
    } else {
      parts.push("Hold Esc + W Worktrees; V split right; H split below");
    }
    statusElement.textContent = parts.join(" | ");
    statusElement.title = statusElement.textContent;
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
    paneTerminals.set(key, record);
    return record;
  }

  function mountPaneTerminal(record) {
    if (record.terminal !== null) {
      return;
    }
    const paneTerminal = new Terminal(terminalOptions());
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

  function fitPreviewPaneTerminalsIn(rootElement) {
    for (const record of paneTerminals.values()) {
      if (record.terminal === null || !rootElement.contains(record.element) ||
          record.element.clientWidth < 4 || record.element.clientHeight < 4) {
        continue;
      }
      const dimensions = record.fitAddon.proposeDimensions();
      if (dimensions === undefined || dimensions.rows <= 0) {
        continue;
      }
      const preservedCols = record.lastCols > 0 ? record.lastCols : record.terminal.cols;
      if (record.terminal.rows !== dimensions.rows || record.terminal.cols !== preservedCols) {
        record.terminal.resize(preservedCols, dimensions.rows);
      }
    }
  }

  function fitVisiblePaneTerminals() {
    if (surfaceElement.classList.contains("pane-view-active") ||
        surfaceElement.classList.contains("pane-overlay-background-active")) {
      fitPaneTerminalsIn(paneRootElement);
    }
    if (surfaceElement.classList.contains("pane-preview-active")) {
      fitPreviewPaneTerminalsIn(panePreviewRootElement);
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

  function buildPaneNode(node, paneView, trayKey, decorations, recordsToMount) {
    const element = document.createElement("div");
    element.classList.add("pane-node");
    element.dataset.nodeId = node.id;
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
      element.classList.add("pane-leaf");
      if (node.pane === paneView.focusedPane) {
        element.classList.add("pane-focused");
      }
      if ((selected !== null && !decorations.selectedPaneIds.has(node.pane)) ||
          (selected === null && move === null && node.pane !== paneView.focusedPane)) {
        element.classList.add("pane-muted");
      }
      const record = paneRecord(trayKey, node.pane);
      element.append(record.element);
      recordsToMount.push(record);
      return element;
    }

    element.classList.add("pane-split");
    element.classList.add(node.axis === "leftToRight"
      ? "pane-split-left-to-right"
      : "pane-split-top-to-bottom");
    if (selected !== null) {
      element.classList.add("pane-hierarchy-group");
      if (node.id === decorations.selectionParentId) {
        element.classList.add("pane-hierarchy-active");
      }
    }
    for (let index = 0; index < node.children.length; ++index) {
      const child = buildPaneNode(
        node.children[index], paneView, trayKey, decorations, recordsToMount);
      child.style.flex = `0 0 ${node.percentages[index]}%`;
      element.append(child);
    }
    return element;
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

    stagePaneTerminalsIn(paneRootElement);
    const renderedRoot = paneView.maximized
      ? findPaneNode(paneView.layout, paneView.focusedPane)
      : paneView.layout;
    if (renderedRoot === null) {
      return;
    }
    const recordsToMount = [];
    paneRootElement.replaceChildren(buildPaneNode(
      renderedRoot, paneView, activeTrayKey, paneDecorations(paneView), recordsToMount));
    for (const record of recordsToMount) {
      mountPaneTerminal(record);
    }
    requestAnimationFrame(() => {
      fitVisiblePaneTerminals();
      if (panesVisible) {
        focusActiveTerminal();
      }
    });
  }

  function positionPanePreview(preview) {
    const screen = terminalElement.querySelector(".xterm-screen");
    if (screen === null || terminal.rows <= 0 || terminal.cols <= 0) {
      return;
    }
    const terminalRect = terminalElement.getBoundingClientRect();
    const screenRect = screen.getBoundingClientRect();
    const cellWidth = screenRect.width / terminal.cols;
    const cellHeight = screenRect.height / terminal.rows;
    panePreviewRootElement.style.left =
      `${screenRect.left - terminalRect.left + preview.origin.column * cellWidth}px`;
    panePreviewRootElement.style.top =
      `${screenRect.top - terminalRect.top + preview.origin.row * cellHeight}px`;
    panePreviewRootElement.style.width = `${preview.size.cols * cellWidth}px`;
    panePreviewRootElement.style.height = `${preview.size.rows * cellHeight}px`;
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

  function renderPanePreview(preview) {
    activePanePreview = preview;
    stagePaneTerminalsIn(panePreviewRootElement);
    const previewVisible = preview !== null && activeOverlay === "worktreeManagement" &&
      preview.paneView !== undefined && preview.paneView.layout !== undefined;
    surfaceElement.classList.toggle("pane-preview-active", previewVisible);
    if (!previewVisible) {
      panePreviewRootElement.replaceChildren();
      requestAnimationFrame(() => {
        if (activeOverlay !== "none") {
          terminal.focus();
        }
      });
      return;
    }

    const paneView = preview.paneView;
    const renderedRoot = paneView.maximized
      ? findPaneNode(paneView.layout, paneView.focusedPane)
      : paneView.layout;
    if (renderedRoot === null) {
      return;
    }
    const recordsToMount = [];
    panePreviewRootElement.replaceChildren(buildPaneNode(
      renderedRoot, paneView, preview.trayKey, paneDecorations(paneView), recordsToMount));
    for (const record of recordsToMount) {
      mountPaneTerminal(record);
    }
    positionPanePreview(preview);
    requestAnimationFrame(() => {
      positionPanePreview(preview);
      fitVisiblePaneTerminals();
      terminal.focus();
    });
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
    renderPaneView(status.paneView || null);
    renderPanePreview(status.panePreview || null);
    renderWorktreeOverlayBackground();
    renderStatus();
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

  function fitAndSendSize() {
    fitAddon.fit();
    sendCommand(
      BrowserToBridgeDiscriminator.RESIZE,
      JSON.stringify({ columns: terminal.cols, rows: terminal.rows }),
    );
    requestAnimationFrame(fitVisiblePaneTerminals);
    requestAnimationFrame(renderWorktreeOverlayBackground);
    if (activePanePreview !== null) {
      requestAnimationFrame(() => positionPanePreview(activePanePreview));
    }
  }

  function terminalShouldReceiveKey() {
    if (shortcutReference.open) {
      return false;
    }
    const activeElement = document.activeElement;
    return activeElement === document.body || activeElement === surfaceElement ||
      surfaceElement.contains(activeElement);
  }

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
      if (event.key?.toLowerCase() === "w") {
        return { type: KeyActionType.TOGGLE_WORKTREE_MANAGER };
      }
      if (event.key?.toLowerCase() === "p") {
        return { type: KeyActionType.SWITCH_PREVIOUS_TRAY };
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
    if (activeOverlay === "none") {
      const action = heldEscapePaneBindings.get(event.key?.toLowerCase());
      if (action !== undefined) {
        return { type: KeyActionType.PANE_ACTION, action };
      }
    }
    return null;
  }

  function classifyTerminalKey(event) {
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
      if (activeOverlay === "worktreeManagement") {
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
    } else if (action.type === KeyActionType.SWITCH_PREVIOUS_TRAY) {
      sendCommand(BrowserToBridgeDiscriminator.SWITCH_ANONYMOUS_TRAY, "previous");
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
    return dispatchKeyAction(event, classifyTerminalKey(event));
  }

  document.addEventListener("keydown", (event) => {
    if (terminalShouldReceiveKey() && handleTerminalKey(event)) {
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
      if (!escapeUsed && terminalShouldReceiveKey()) {
        sendCommand(BrowserToBridgeDiscriminator.ESCAPE, "");
      }
      event.preventDefault();
      event.stopImmediatePropagation();
    }
  }, true);

  function resetHeldEscape() {
    escapeHeld = false;
  }

  window.addEventListener("blur", resetHeldEscape);
  document.addEventListener("focusin", () => {
    if (!terminalShouldReceiveKey()) {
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
    }
  });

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
