import http.client
import json
import os
import sys
import unittest

sys.path.append(os.path.dirname(__file__))

from bridge_test_support import fetch_text


def assert_browser_assets(test_case: unittest.TestCase, port: int):
    expected_font_stack = (
        '"JetBrainsMono Nerd Font Mono", "JetBrainsMono NFM", '
        '"JetBrainsMonoNL Nerd Font Mono", "JetBrainsMonoNL NFM", '
        '"MesloLGS NF", "FiraCode Nerd Font Mono", "Hack Nerd Font Mono", '
        '"CaskaydiaCove Nerd Font Mono", "Symbols Nerd Font Mono", '
        '"PowerlineSymbols", "DejaVu Sans Mono for Powerline", '
        '"DejaVu Sans Mono", "Liberation Mono", "Noto Sans Mono", '
        '"Cascadia Mono", "JetBrains Mono", monospace'
    )

    html = fetch_text(port, "/")
    test_case.assertIn('id="workspace-body" class="agent-side-pane-open"', html)
    test_case.assertIn('id="pane-root"', html)
    test_case.assertIn(
        'id="agent-side-pane" aria-label="Agent queue" aria-hidden="false"', html
    )
    test_case.assertIn('id="agent-queue-list"', html)
    test_case.assertIn(
        '<button id="agent-open-picker" type="button" '
        'title="Open Recent/Archive picker (Hold Esc + A)">Picker</button>',
        html,
    )
    test_case.assertIn('id="fit-panes"', html)
    test_case.assertIn('id="agent-queue-toggle"', html)
    test_case.assertIn('id="host-resources"', html)
    test_case.assertIn('id="host-cpu-value"', html)
    test_case.assertIn('id="host-mem-value"', html)
    test_case.assertIn('id="host-cpu-bar"', html)
    test_case.assertIn('id="host-mem-bar"', html)
    test_case.assertIn('aria-expanded="true"', html)
    test_case.assertNotIn('id="pane-preview-root"', html)
    test_case.assertIn('id="shortcut-help"', html)
    test_case.assertIn('<dialog id="shortcut-reference"', html)
    test_case.assertIn('id="shortcut-reference-grid"', html)
    expected_shortcut_headings = (
        ">Trays &amp; General</h3>",
        ">Worktrees Overlay</h3>",
        ">Panes &amp; Splits</h3>",
        ">Pane Selection &amp; Move</h3>",
        ">Pane Text Selection (Esc+T)</h3>",
        ">Agents</h3>",
        ">Agent Picker</h3>",
    )
    for heading in expected_shortcut_headings:
        test_case.assertIn(heading, html)
    expected_shortcut_entries = (
        "<kbd>Esc+W</kbd>",
        "<kbd>Esc+1</kbd>&ndash;<kbd>9</kbd>",
        "<kbd>Esc+P</kbd>",
        "<kbd>Esc+?</kbd>",
        "<kbd>Esc+C</kbd> / <kbd>Esc+D</kbd>",
        "<kbd>Y</kbd> / <kbd>N</kbd> / <kbd>Enter</kbd>",
        "<kbd>Shift+Arrow</kbd> / Click",
        "<kbd>PageUp</kbd> / <kbd>PageDown</kbd>",
        "Scroll focused pane half a page up / down",
        "<kbd>Esc+V</kbd> / <kbd>Esc+H</kbd>",
        "<kbd>Esc+Z</kbd>",
        "<kbd>Esc+=</kbd> / <kbd>+</kbd> / <kbd>-</kbd>",
        "<kbd>Esc+E</kbd>",
        "<kbd>Esc+R</kbd>",
        "<kbd>Esc+0</kbd>",
        "<kbd>Esc+X</kbd>",
        "<kbd>Esc+S</kbd>",
        "<kbd>Esc+M</kbd>",
        "<kbd>Esc+[</kbd> / <kbd>Esc+]</kbd>",
        "<kbd>Esc+Q</kbd>",
        "<kbd>Esc+F</kbd>",
        "<kbd>Esc+J</kbd>",
        "<kbd>Esc+O</kbd>",
        "<kbd>Esc+A</kbd>",
        "<kbd>Esc+G</kbd>",
        "<kbd>Esc+Up</kbd> / <kbd>Esc+Down</kbd>",
        "archiving a working agent",
        "confirms closing last pane",
    )
    for entry in expected_shortcut_entries:
        test_case.assertIn(entry, html)
    test_case.assertNotIn("Esc+Space", html)
    test_case.assertIn(
        "<dt><kbd>Tab</kbd></dt><dd>Switch Recent / Archive views</dd>", html
    )
    test_case.assertIn("@xterm/xterm@6.0.0/css/xterm.css", html)
    test_case.assertIn("@xterm/xterm@6.0.0/lib/xterm.js", html)
    test_case.assertIn("@xterm/addon-fit@0.11.0/lib/addon-fit.js", html)
    test_case.assertIn("@xterm/addon-webgl@0.19.0/lib/addon-webgl.js", html)
    test_case.assertNotIn("@xterm/xterm/css/xterm.css", html)
    test_case.assertNotIn("@xterm/xterm/lib/xterm.js", html)
    test_case.assertNotIn("@xterm/addon-fit/lib/addon-fit.js", html)
    test_case.assertNotIn("@xterm/addon-canvas", html)
    test_case.assertNotIn("@xterm/addon-webgl/lib/addon-webgl.js", html)
    test_case.assertIn("/client.js", html)

    client_js = fetch_text(port, "/client.js")
    test_case.assertTrue(client_js.startswith("(async () => {"), client_js[:32])
    test_case.assertTrue(client_js.rstrip().endswith("})();"))
    expected_browser_to_bridge_discriminators = """\
  const BrowserToBridgeDiscriminator = Object.freeze({
    TERMINAL_INPUT: "0",
    RESIZE: "1",
    SWITCH_ANONYMOUS_TRAY: "2",
    TOGGLE_WORKTREE_OVERLAY: "3",
    PANE_INPUT: "4",
    WORKTREE_PICKER_ACTION: "6",
    OVERLAY_NAVIGATION: "7",
    PANE_ACTION: "8",
    PANE_RESIZE: "9",
    ESCAPE: "A",
    AGENT_ACTION: "B",
    PANE_FOCUS: "C",
    CLIPBOARD_ACTION: "D",
    FILE_SEARCH_ACTION: "E",
    USER_ACTIVITY: "F",
    LEDGER_ACTION: "G",
    DISCUSSION_ACTION: "H",
  });"""
    expected_bridge_to_browser_discriminators = """\
  const BridgeToBrowserDiscriminator = Object.freeze({
    TERMINAL_OUTPUT: "0",
    PARENT_STATUS: "1",
    PANE_OUTPUT: "2",
    CLIPBOARD_SYNC: "3",
    UI_EVENT: "4",
  });"""
    test_case.assertIn(expected_browser_to_bridge_discriminators, client_js)
    test_case.assertIn(expected_bridge_to_browser_discriminators, client_js)
    expected_discriminator_uses = (
        "sendCommand(BrowserToBridgeDiscriminator.TERMINAL_INPUT, action.data)",
        "sendCommand(BrowserToBridgeDiscriminator.TERMINAL_INPUT, data)",
        "BrowserToBridgeDiscriminator.RESIZE,\n"
        "      JSON.stringify({ columns: terminal.cols, rows: terminal.rows })",
        "BrowserToBridgeDiscriminator.SWITCH_ANONYMOUS_TRAY,\n"
        "      JSON.stringify({ tray: trayNumber })",
        'sendCommand(BrowserToBridgeDiscriminator.TOGGLE_WORKTREE_OVERLAY, "")',
        "sendCommand(BrowserToBridgeDiscriminator.WORKTREE_PICKER_ACTION, command)",
        "sendCommand(BrowserToBridgeDiscriminator.OVERLAY_NAVIGATION, navigation)",
        "sendCommand(BrowserToBridgeDiscriminator.PANE_ACTION, action)",
        "BrowserToBridgeDiscriminator.PANE_RESIZE.charCodeAt(0)",
        "BrowserToBridgeDiscriminator.PANE_FOCUS.charCodeAt(0)",
        "sendPaneFocus(record)",
        "socket.send(encoder.encode(BrowserToBridgeDiscriminator.USER_ACTIVITY))",
        "if (event && event.isTrusted === false)",
        "window.addEventListener(eventType, noteUserActivity, { capture: true, passive: true })",
        "if (command === BridgeToBrowserDiscriminator.TERMINAL_OUTPUT)",
        "if (command === BridgeToBrowserDiscriminator.PARENT_STATUS)",
        "if (command === BridgeToBrowserDiscriminator.PANE_OUTPUT)",
    )
    for discriminator_use in expected_discriminator_uses:
        test_case.assertIn(discriminator_use, client_js)
    test_case.assertNotIn('sendCommand("', client_js)
    test_case.assertNotIn('command === "0"', client_js)
    test_case.assertNotIn('command === "1"', client_js)
    test_case.assertIn("async function awaitTerminalFont()", client_js)
    test_case.assertIn(
        'document.fonts.load(\'14px "JetBrainsMono Nerd Font Mono"\', "\\ue0b0")',
        client_js,
    )
    test_case.assertIn("await document.fonts.ready", client_js)
    test_case.assertIn("await awaitTerminalFont()", client_js)
    test_case.assertIn("new Terminal", client_js)
    test_case.assertIn("new Terminal(terminalOptions(true))", client_js)
    test_case.assertIn("allowTransparency: transparent", client_js)
    test_case.assertIn(
        'background: transparent ? "rgba(0, 0, 0, 0)" : "#0b0d0e"',
        client_js,
    )
    test_case.assertIn('document.getElementById("pane-root")', client_js)
    test_case.assertIn(
        'document.getElementById("worktree-overlay-background")', client_js
    )
    test_case.assertIn("const paneTerminals = new Map()", client_js)
    test_case.assertIn("record.terminal.write(bytes)", client_js)
    test_case.assertIn("function beginResizeCoalesce(record)", client_js)
    test_case.assertIn("function flushResizeCoalesce(record)", client_js)
    test_case.assertIn("WINDOW_RESIZE_DEBOUNCE_MS", client_js)
    test_case.assertIn(
        "function fitPaneTerminalsIn(rootElement, forceResize = false)", client_js
    )
    test_case.assertIn("function fitDisplayManually()", client_js)
    test_case.assertIn('FIT_DISPLAY: "fitDisplay"', client_js)
    test_case.assertIn('if (event.code === "Digit0" || event.key === "0")', client_js)
    test_case.assertIn("record.fitAddon.fit()", client_js)
    test_case.assertIn("renderPaneView(status.paneView || null)", client_js)
    test_case.assertIn("function paneLayoutStructureKey(", client_js)
    test_case.assertIn("function updatePaneNodeInPlace(", client_js)
    test_case.assertIn("restorePaneScrollTops(savedScrollTops)", client_js)
    test_case.assertNotIn("renderPanePreview", client_js)
    test_case.assertNotIn("fitPreviewPaneTerminalsIn", client_js)
    test_case.assertNotIn("pane-preview-root", client_js)
    test_case.assertIn("function renderWorktreeOverlayBackground()", client_js)
    test_case.assertIn("status.worktreeOverlayStartRow", client_js)
    test_case.assertIn("`${(terminal.rows - startRow) * cellHeight}px`", client_js)
    test_case.assertIn("terminal.focus()", client_js)
    test_case.assertIn('element.classList.add("pane-muted")', client_js)
    test_case.assertIn('element.classList.add("pane-hierarchy-group")', client_js)
    test_case.assertIn('element.classList.add("pane-hierarchy-active")', client_js)
    test_case.assertIn("convertEol: false", client_js)
    test_case.assertNotIn("convertEol: true", client_js)
    test_case.assertIn("customGlyphs: true", client_js)
    test_case.assertIn(f"fontFamily: '{expected_font_stack}'", client_js)
    test_case.assertIn("lineHeight: 1.15", client_js)
    test_case.assertIn("new WebglAddon.WebglAddon()", client_js)
    test_case.assertIn("webglAddon.onContextLoss(", client_js)
    test_case.assertIn("terminal.loadAddon(webglAddon)", client_js)
    test_case.assertIn('console.warn("WebGL terminal renderer unavailable"', client_js)
    test_case.assertIn(
        "new WebSocket(`${protocol}//${window.location.host}/ws`",
        client_js,
    )
    test_case.assertIn('fetch("/auth/session", { cache: "no-store" })', client_js)
    test_case.assertIn('window.location.replace("/login")', client_js)
    test_case.assertNotIn("?token=", client_js)
    test_case.assertNotIn("window.location.search", client_js)
    test_case.assertIn(
        "const payload = decoder.decode(bytes.slice(1), { stream: true })",
        client_js,
    )
    test_case.assertIn(
        "applyParentStatus(JSON.parse(statusDecoder.decode(bytes.slice(1))))",
        client_js,
    )
    test_case.assertIn("const pendingPayload = decoder.decode()", client_js)
    test_case.assertIn("terminal.attachCustomKeyEventHandler", client_js)
    test_case.assertIn("PANE_INPUT:", client_js)
    test_case.assertIn("sendPaneInput(record, data)", client_js)
    test_case.assertIn(
        'return activeOverlay === "none" && !paneTextSelection.isActive() &&\n'
        "      !discussionPanel.isOpen() && !discussionPanel.isDialogOpen();",
        client_js,
    )
    test_case.assertIn(
        'return (activeOverlay !== "none" || activePaneView === null) &&\n'
        "      !discussionPanel.isOpen() && !discussionPanel.isDialogOpen();",
        client_js,
    )
    test_case.assertIn('document.addEventListener("keydown"', client_js)
    test_case.assertIn('let activeTrayLabel = "tray 1"', client_js)
    test_case.assertNotIn("let commandMode", client_js)
    test_case.assertIn("worktreeControls = status.worktreeControls || null", client_js)
    test_case.assertIn('let activeOverlay = "none"', client_js)
    test_case.assertIn('let paneMode = "none"', client_js)
    test_case.assertIn("let paneSelectedNodes = 0", client_js)
    test_case.assertNotIn("let worktreeManagerOpen", client_js)
    test_case.assertNotIn("activeTrayNumber", client_js)
    test_case.assertNotIn("setCommandMode", client_js)
    test_case.assertIn("activeTrayLabel = status.trayLabel", client_js)
    test_case.assertIn("activeOverlay = status.overlay", client_js)
    test_case.assertIn("paneMode = status.paneMode", client_js)
    test_case.assertIn("paneSelectedNodes = status.paneSelectedNodes", client_js)
    test_case.assertIn(
        "Hold Esc + W Worktrees; Q Queue; C Clipboard; T Select; Y/P Copy/Paste",
        client_js,
    )
    test_case.assertIn('id="file-search-side-pane"', html)
    test_case.assertIn('id="file-search-preview"', html)
    test_case.assertIn('id="ledger-side-pane"', html)
    test_case.assertIn('id="ledger-form-score"', html)
    test_case.assertIn('id="ledger-sort-select"', html)
    test_case.assertIn('id="ledger-open-picker"', html)
    test_case.assertIn('id="ledger-toggle"', html)
    test_case.assertIn('<dialog id="ledger-dispatch-dialog"', html)
    test_case.assertIn('id="discussion-panel"', html)
    test_case.assertIn('id="discussion-panel" tabindex="-1"', html)
    test_case.assertIn('id="agent-launch-discussion"', html)
    test_case.assertIn('<dialog id="discussion-create-dialog"', html)
    test_case.assertIn('<dialog id="discussion-handoff-dialog"', html)
    test_case.assertIn('id="discussion-handoff-stale"', html)
    test_case.assertIn('id="discussion-handoff-refresh"', html)
    test_case.assertIn('id="discussion-handoff-replace"', html)
    test_case.assertIn("createDiscussionController", client_js)
    test_case.assertIn('detail.event === "openDiscussion"', client_js)
    test_case.assertIn('detail.event === "discussionDetail"', client_js)
    test_case.assertIn('detail.event === "discussionTranscriptPage"', client_js)
    test_case.assertIn("sendDiscussionAction", client_js)
    test_case.assertIn("confirmationGeneration", client_js)
    test_case.assertIn("composeNudgePayload", client_js)
    test_case.assertIn("fromProseByteOffset", client_js)
    test_case.assertIn("onSocketClose", client_js)
    test_case.assertIn("<kbd>Esc+F</kbd>", html)
    test_case.assertIn("<kbd>Esc+B</kbd>", html)
    test_case.assertIn("<kbd>Esc+Shift+B</kbd>", html)
    test_case.assertIn("createLedgerController", client_js)
    test_case.assertIn("latestRepositoryNicknames", client_js)
    test_case.assertIn("getRepositoryNicknames", client_js)
    test_case.assertIn("ledger-priority-badge", client_js)
    test_case.assertIn('action: "setScore"', client_js)
    test_case.assertIn('action: "clearScore"', client_js)
    test_case.assertIn('detail.event !== "ledgerSnapshot"', client_js)
    test_case.assertIn('detail.event === "openLedgerDispatch"', client_js)
    test_case.assertIn('overlay === "ledgerPicker"', client_js)
    test_case.assertIn("agent-row-provenance", client_js)
    test_case.assertIn("<kbd>Esc+A</kbd>", html)
    test_case.assertNotIn("<kbd>Esc+Shift+F</kbd>", html)
    test_case.assertIn("function shouldAutoFocusTerminal()", client_js)
    test_case.assertIn(
        'if (previousOverlay === "none" && activeOverlay !== "none" && shouldAutoFocusTerminal())',
        client_js,
    )
    test_case.assertIn("selectedFileSearchQuoteContext", client_js)
    test_case.assertIn('detail.event === "fileSearchPreview"', client_js)
    test_case.assertIn('action: "previewFile"', client_js)
    test_case.assertIn("fileSearchPreviewBody.scrollLeft", client_js)
    test_case.assertIn('<dialog id="agent-prompt-composer"', html)
    test_case.assertIn('id="pane-selection-toolbar"', html)
    test_case.assertIn('id="pane-selection-copy-btn"', html)
    test_case.assertIn('id="pane-context-menu"', html)
    test_case.assertIn('id="pane-context-copy"', html)
    test_case.assertIn('id="pane-context-paste"', html)
    test_case.assertIn('id="pane-context-select-all"', html)
    test_case.assertIn("Drag / Right-Click", html)
    test_case.assertIn("<kbd>Esc+I</kbd>", html)
    test_case.assertIn('action: "quoteToExisting"', client_js)
    test_case.assertIn('action: "injectPrompt"', client_js)
    test_case.assertIn("createPaneTextSelectionController", client_js)
    test_case.assertIn("createPaneMouseSelectionController", client_js)
    test_case.assertIn("function isMouseTrackingEnabled(", client_js)
    test_case.assertIn("function applyBufferBoundarySelection(", client_js)
    test_case.assertIn("function selectWordAtCell(", client_js)
    test_case.assertIn("function selectLogicalLineAt(", client_js)
    test_case.assertIn("function replaySingleClickToXterm(", client_js)
    test_case.assertIn("function writeTextToBrowserClipboard(", client_js)
    test_case.assertIn("function handleCopyShortcut(", client_js)
    test_case.assertIn("function handleNativeCopyEvent(", client_js)
    test_case.assertIn("paneMouseSelection.attachPane(record)", client_js)
    test_case.assertIn('document.addEventListener("copy"', client_js)
    test_case.assertIn("createSidePanelsController", client_js)
    test_case.assertIn("function lineCellModel(", client_js)
    test_case.assertIn("function snapOffContinuationCell(", client_js)
    test_case.assertIn("function toggleSelectionShape(", client_js)
    test_case.assertIn("function appendSearchText(", client_js)
    test_case.assertIn("function buildBufferSearchModel(", client_js)
    test_case.assertIn("function findBufferMatches(", client_js)
    test_case.assertIn("pane-text-selection-search-match", client_js)
    test_case.assertIn("pane-text-selection-search-current", client_js)
    test_case.assertIn('action: "pasteToSelectionSearch"', client_js)
    test_case.assertIn('action: "editSelectionSearch"', client_js)
    test_case.assertIn('action: "recordSelectionSearch"', client_js)
    test_case.assertIn('action: "requestSelectionSearchHistory"', client_js)
    test_case.assertIn('action: "openSelectionSearchHistory"', client_js)
    test_case.assertIn('uiEvent.event === "selectionSearchPaste"', client_js)
    test_case.assertIn('uiEvent.event === "selectionSearchEditResult"', client_js)
    test_case.assertIn('uiEvent.event === "selectionSearchHistory"', client_js)
    test_case.assertIn('uiEvent.event === "selectionSearchHistoryPicked"', client_js)
    test_case.assertIn('uiEvent.event === "hostResources"', client_js)
    test_case.assertIn('uiEvent.event === "paneResized"', client_js)
    test_case.assertIn("const knownPaneSizes = new Map()", client_js)
    test_case.assertIn("function claimPaneSize(record, coalesce = true)", client_js)
    test_case.assertIn("function claimVisiblePaneSizes(coalesce = true)", client_js)
    test_case.assertIn("function applyHostResources(resources)", client_js)
    test_case.assertIn("status.hostResources", client_js)
    test_case.assertIn('activeOverlay === "searchEditor"', client_js)
    test_case.assertIn('activeOverlay === "searchHistory"', client_js)
    test_case.assertIn("function overlayUsesTrayBackground(overlay)", client_js)
    test_case.assertIn('overlay === "agentPicker"', client_js)
    test_case.assertIn("paneView.trayKey", client_js)
    test_case.assertIn("function setSearchText(", client_js)
    test_case.assertIn("function setSearchHistory(", client_js)
    test_case.assertIn("function applyPickedSearch(", client_js)
    test_case.assertIn('document.addEventListener("paste"', client_js)
    test_case.assertNotIn("Esc+Shift+T", html)
    test_case.assertNotIn("Tab All/Short/Long", html)
    test_case.assertNotIn("Tab All/Short/Long", client_js)
    test_case.assertNotIn("Space to anchor", client_js)
    test_case.assertIn(
        "if (paneTextSelection.enter()) {\n"
        '        sendClipboardAction({ action: "requestSelectionSearchHistory" });\n'
        "        focusActiveTerminal();",
        client_js,
    )
    test_case.assertIn("function renderAgentSidePane()", client_js)
    test_case.assertNotIn("agentOpenPickerButton.textContent", client_js)
    test_case.assertNotIn("Picker (${archivedCount})", client_js)
    test_case.assertIn("let sidePaneWasOpen = true", client_js)
    test_case.assertIn('prompt.className = "agent-row-prompt"', client_js)
    test_case.assertIn("function reportRenderedPaneVisibility(", client_js)
    test_case.assertIn(
        "sendCommand(BrowserToBridgeDiscriminator.AGENT_ACTION", client_js
    )
    test_case.assertIn('payload: { action: "toggleSidePane" }', client_js)
    test_case.assertIn('payload: { action: "togglePicker" }', client_js)
    test_case.assertIn('payload: { action: "quickJump" }', client_js)
    test_case.assertNotIn('event.code === "Space"', client_js)
    test_case.assertNotIn('event.ctrlKey && event.key.toLowerCase() === "j"', client_js)
    test_case.assertNotIn('event.ctrlKey && event.key.toLowerCase() === "k"', client_js)
    test_case.assertIn(
        'if (activeOverlay === "agentPicker") {\n'
        "        return (event.repeat || event.shiftKey)",
        client_js,
    )
    test_case.assertIn('if (k === "g") return "antigravity";', client_js)
    test_case.assertIn(
        'payload: { action: "launch", provider: agentProvider }', client_js
    )
    test_case.assertIn(
        "Hold Esc + S priority; Hold Esc + Up/Down reorder; Hold Esc + X archive",
        client_js,
    )
    test_case.assertNotIn("Ctrl+Space", html)
    test_case.assertNotIn("Ctrl+Up", html)
    test_case.assertNotIn("Ctrl+X", html)
    test_case.assertNotIn("Ctrl+Space", client_js)
    test_case.assertNotIn("Ctrl+Up", client_js)
    test_case.assertNotIn("Ctrl+X", client_js)
    test_case.assertIn(
        "Arrows choose side; Enter apply move; Esc cancel",
        client_js,
    )
    test_case.assertIn('event.key === "Escape"', client_js)
    test_case.assertIn('event.key === "Shift"', client_js)
    test_case.assertIn('PASS_TO_XTERM: "passToXterm"', client_js)
    test_case.assertIn("function classifyTerminalKey(event)", client_js)
    test_case.assertIn('document.addEventListener("keyup"', client_js)
    test_case.assertIn("function classifyHeldEscapeAction(event)", client_js)
    test_case.assertIn('event.key === "?"', client_js)
    test_case.assertIn("shortcutReference.showModal()", client_js)
    test_case.assertIn(
        'shortcutReference.addEventListener("close", focusActiveTerminal)', client_js
    )
    test_case.assertIn("heldShortcutKeys.has(key)", client_js)
    test_case.assertIn(
        'sendCommand(BrowserToBridgeDiscriminator.ESCAPE, "")', client_js
    )
    test_case.assertIn(
        "return dispatchKeyAction(event, classifyTerminalKey(event))", client_js
    )
    test_case.assertIn('/^Digit([1-9])$/.exec(event.code || "")', client_js)
    test_case.assertNotIn('event.code === "KeyT" || event.key === "T"', client_js)
    test_case.assertIn('if (event.shiftKey || paneMode !== "none")', client_js)
    test_case.assertIn('["v", "splitLeftToRight"]', client_js)
    test_case.assertIn('["h", "splitAboveBelow"]', client_js)
    test_case.assertIn('["s", "toggleSelectionOrSwap"]', client_js)
    test_case.assertIn('["m", "toggleMove"]', client_js)
    test_case.assertIn('action: "confirmMove"', client_js)
    test_case.assertIn('["r", "rotate"]', client_js)
    test_case.assertIn('["x", "close"]', client_js)
    test_case.assertIn('activeOverlay === "worktreeManagement"', client_js)
    test_case.assertIn("toggleWorktreeManager()", client_js)
    test_case.assertIn('command: "c"', client_js)
    test_case.assertIn('command: "r"', client_js)
    test_case.assertIn('ArrowUp: "up"', client_js)
    test_case.assertIn('ArrowDown: "down"', client_js)
    test_case.assertIn('SCROLL_PANE: "scrollPane"', client_js)
    test_case.assertIn("const MOUSE_WHEEL_LINES_PER_STEP = 3;", client_js)
    test_case.assertIn("function pageScrollDirectionFromKey(event)", client_js)
    test_case.assertIn("function halfPageLineCount(term)", client_js)
    test_case.assertIn(
        "function scrollTerminalHalfPage(term, direction, sendInput)", client_js
    )
    test_case.assertIn("function scrollActivePaneHalfPage(direction)", client_js)
    test_case.assertIn(
        'if (paneMode === "none" && !event.shiftKey) {\n'
        "        const scrollDirection = pageScrollDirectionFromKey(event);\n"
        "        if (scrollDirection !== 0) {\n"
        "          return { type: KeyActionType.SCROLL_PANE, direction: scrollDirection };",
        client_js,
    )
    test_case.assertIn(
        "} else if (action.type === KeyActionType.SCROLL_PANE) {\n"
        "      scrollActivePaneHalfPage(action.direction);",
        client_js,
    )
    test_case.assertIn(
        '} else if (key === "PageUp") {\n'
        "        state.cursor.line = Math.max(0, state.cursor.line - Math.max(1, Math.floor(rows / 2)));\n"
        '      } else if (key === "PageDown") {\n'
        "        state.cursor.line = Math.min(length - 1, state.cursor.line + Math.max(1, Math.floor(rows / 2)));",
        client_js,
    )
    test_case.assertNotIn("toggleWorktreePicker()", client_js)
    test_case.assertNotIn("tray find not implemented", client_js)
    test_case.assertIn('event.key === "Tab"', client_js)
    test_case.assertIn('event.code === "Tab"', client_js)
    test_case.assertIn("event.keyCode === 9", client_js)
    test_case.assertIn("terminalShouldReceiveKey()", client_js)
    test_case.assertIn(
        "if ((terminalShouldReceiveKey() || focusInFileSearchPane()) && handleTerminalKey(event))",
        client_js,
    )
    test_case.assertIn("event.stopImmediatePropagation()", client_js)
    test_case.assertIn(
        'if (event.type === "keydown" && handleTerminalKey(event))', client_js
    )
    test_case.assertIn('data: event.shiftKey ? "\\x1b[Z" : "\\t"', client_js)
    test_case.assertIn('navigation: event.shiftKey ? "backtab" : "tab"', client_js)
    test_case.assertIn("Tab / Shift+Tab switch sections", client_js)

    css = fetch_text(port, "/style.css")
    test_case.assertIn("#terminal", css)
    test_case.assertIn("#workspace-body.agent-side-pane-open", css)
    test_case.assertIn("#workspace-body.file-search-side-pane-open {", css)
    test_case.assertIn(
        "#workspace-body.file-search-side-pane-open.agent-side-pane-open {", css
    )
    test_case.assertIn("#file-search-side-pane {\n", css)
    test_case.assertIn("#fit-panes,", css)
    test_case.assertIn("#agent-side-pane", css)
    test_case.assertIn("#host-resources", css)
    test_case.assertIn(".host-metric-bar", css)
    test_case.assertIn(".host-metric.load-warm", css)
    test_case.assertIn(".host-metric.load-high", css)
    test_case.assertIn(".agent-row-prompt", css)
    test_case.assertIn("#shortcut-reference-grid", css)
    test_case.assertIn(".shortcut-group", css)
    test_case.assertIn("#shortcut-reference kbd", css)
    test_case.assertNotIn("#pane-preview-root", css)
    test_case.assertIn("#surface.pane-overlay-background-active #pane-root", css)
    test_case.assertIn("#worktree-overlay-background", css)
    test_case.assertIn(
        "#surface.worktree-overlay-background-active #worktree-overlay-background",
        css,
    )
    test_case.assertNotIn("#surface.pane-overlay-background-active #terminal {", css)
    test_case.assertIn(
        """#terminal .xterm-viewport {
  background-color: transparent;
}""",
        css,
    )
    test_case.assertIn(".pane-leaf.pane-muted::before", css)
    test_case.assertIn(".pane-text-selection-search-match", css)
    test_case.assertIn(".pane-text-selection-search-current", css)
    test_case.assertIn(".pane-mouse-selecting", css)
    test_case.assertIn("#pane-selection-toolbar", css)
    test_case.assertIn("#pane-selection-copy-btn", css)
    test_case.assertIn("#pane-context-menu", css)
    test_case.assertIn("#discussion-panel", css)
    test_case.assertIn(".disc-consensus-controversial", css)
    test_case.assertIn(".disc-consensus-pending", css)
    test_case.assertIn(".disc-consensus-agreed", css)
    test_case.assertIn("background: rgba(5, 8, 7, 0.45)", css)
    test_case.assertIn(".pane-hierarchy-active::before", css)
    test_case.assertIn('content: "\\2194"', css)
    test_case.assertIn('content: "\\2195"', css)
    test_case.assertNotIn('@font-face {\n  font-family: "Moe Terminal Nerd Font"', css)
    test_case.assertIn(f"font-family: {expected_font_stack};", css)

    mobile_html = fetch_text(port, "/m?session=agent-1")
    test_case.assertIn(
        '<link rel="manifest" href="/m/manifest.webmanifest">', mobile_html
    )
    test_case.assertIn('name="apple-mobile-web-app-capable" content="yes"', mobile_html)
    test_case.assertIn('id="mobile-fit-btn"', mobile_html)
    test_case.assertIn('id="mobile-keybar"', mobile_html)
    test_case.assertIn('data-key="ctrlc">^C</button>', mobile_html)
    test_case.assertIn('data-key="ctrlo" aria-label="Ctrl+O">^O</button>', mobile_html)
    test_case.assertIn('data-key="ctrlr" aria-label="Ctrl+R">^R</button>', mobile_html)
    test_case.assertIn('id="mobile-host-bar"', mobile_html)
    test_case.assertIn('id="mobile-host-cpu-value"', mobile_html)
    test_case.assertIn('id="mobile-host-mem-value"', mobile_html)
    test_case.assertIn('id="mobile-queue-host-bar"', mobile_html)
    test_case.assertIn('id="mobile-compose-input"', mobile_html)
    test_case.assertIn('id="mobile-queue-sheet"', mobile_html)
    test_case.assertIn('id="mobile-tab-panes"', mobile_html)
    test_case.assertIn('id="mobile-tab-trays"', mobile_html)
    test_case.assertIn('id="mobile-tab-ledger"', mobile_html)
    test_case.assertIn('id="mobile-ledger-controls"', mobile_html)
    test_case.assertIn('id="mobile-ledger-add-panel"', mobile_html)
    test_case.assertIn('id="mobile-ledger-add-score"', mobile_html)
    test_case.assertIn('id="mobile-new-ledger-banner"', mobile_html)
    test_case.assertIn('id="mobile-trays-controls"', mobile_html)
    test_case.assertIn('id="mobile-repo-nicknames-toggle"', mobile_html)
    test_case.assertIn('id="mobile-repo-nicknames-panel"', mobile_html)
    test_case.assertIn('id="mobile-repo-nicknames-list"', mobile_html)
    test_case.assertIn('id="mobile-tray-create-panel"', mobile_html)
    test_case.assertIn('id="mobile-tray-confirm"', mobile_html)
    test_case.assertIn('id="mobile-new-sheet"', mobile_html)
    test_case.assertIn('id="mobile-tray-mode-picker"', mobile_html)
    test_case.assertIn('id="mobile-new-tray-fields"', mobile_html)
    test_case.assertIn('data-provider="zsh"', mobile_html)
    test_case.assertIn('data-provider="discussion"', mobile_html)
    test_case.assertIn('id="mobile-discussion-view"', mobile_html)
    test_case.assertIn('id="mobile-discussion-workspace"', mobile_html)
    test_case.assertIn('id="mobile-handoff-sheet"', mobile_html)
    test_case.assertIn('id="mobile-notify-sheet"', mobile_html)
    test_case.assertIn('id="mobile-scroll-bottom-btn"', mobile_html)
    test_case.assertIn('id="mobile-selection-handles"', mobile_html)
    test_case.assertIn('id="mobile-selection-handle-start"', mobile_html)
    test_case.assertIn('id="mobile-selection-handle-end"', mobile_html)
    test_case.assertIn('id="mobile-selection-bar"', mobile_html)
    test_case.assertIn('id="mobile-sel-copy-btn"', mobile_html)
    test_case.assertIn('id="mobile-sel-line-btn"', mobile_html)
    test_case.assertIn('id="mobile-sel-clear-btn"', mobile_html)
    test_case.assertIn('id="mobile-select-mode-btn"', mobile_html)
    test_case.assertIn("/m/app.js", mobile_html)

    mobile_css = fetch_text(port, "/m/app.css")
    test_case.assertIn('font-family: "Moe Mobile Nerd Font";', mobile_css)
    test_case.assertIn('url("/m/font-regular.ttf")', mobile_css)
    test_case.assertIn('url("/m/font-bold.ttf")', mobile_css)
    test_case.assertIn("--vv-height", mobile_css)
    test_case.assertIn("#mobile-keybar", mobile_css)
    test_case.assertIn("touch-action: pan-x;", mobile_css)
    test_case.assertIn("overscroll-behavior-x: contain;", mobile_css)
    test_case.assertIn(".key-btn.is-pressed", mobile_css)
    test_case.assertIn("#mobile-host-bar", mobile_css)
    test_case.assertIn(".mobile-host-bar-fill", mobile_css)
    test_case.assertIn(".mobile-queue-host-bar", mobile_css)
    test_case.assertIn("touch-action: none;", mobile_css)
    test_case.assertIn("#mobile-selection-handles", mobile_css)
    test_case.assertIn(".mobile-sel-handle", mobile_css)
    test_case.assertIn("#mobile-selection-bar", mobile_css)
    test_case.assertIn("#mobile-terminal-slot.select-mode-active", mobile_css)

    mobile_js = fetch_text(port, "/m/app.js")
    test_case.assertIn("Moe Mobile Nerd Font", mobile_js)
    test_case.assertIn("document.fonts.load", mobile_js)
    test_case.assertIn(
        'new WebSocket(`${protocol}//${window.location.host}/ws`, "workspace-pty")',
        mobile_js,
    )
    test_case.assertIn("function fitActiveTerminalForDisplay()", mobile_js)
    test_case.assertIn(
        'fitBtn.addEventListener("click", fitActiveTerminalForDisplay)', mobile_js
    )
    test_case.assertIn("function scrollTerminalLines(", mobile_js)
    test_case.assertIn("function setSelectMode(", mobile_js)
    test_case.assertIn("function clearMobileSelection(", mobile_js)
    test_case.assertIn("function mobileWordBoundsAtPoint(", mobile_js)
    test_case.assertIn("function applyMobileSelection(", mobile_js)
    test_case.assertIn("function renderMobileSelectionUi(", mobile_js)
    test_case.assertIn("function writeMobileClipboard(", mobile_js)
    test_case.assertIn("function attachHandleTouch(", mobile_js)
    test_case.assertIn('CLIPBOARD_ACTION: "D"', mobile_js)
    test_case.assertIn('USER_ACTIVITY: "F"', mobile_js)
    test_case.assertIn('LEDGER_ACTION: "G"', mobile_js)
    test_case.assertIn('DISCUSSION_ACTION: "H"', mobile_js)
    test_case.assertIn('uiEvent.event === "openDiscussion"', mobile_js)
    test_case.assertIn('uiEvent.event === "discussionDetail"', mobile_js)
    test_case.assertIn('uiEvent.event === "discussionTranscriptPage"', mobile_js)
    test_case.assertIn("function renderMobileDiscussionView()", mobile_js)
    test_case.assertIn("function composeMobileNudgePayload(", mobile_js)
    test_case.assertIn("confirmationGeneration", mobile_js)
    test_case.assertIn("fromProseByteOffset", mobile_js)
    test_case.assertIn("pendingMobileHandoff", mobile_js)
    test_case.assertIn('id="mobile-handoff-stale"', mobile_html)
    test_case.assertIn('id="mobile-handoff-refresh-btn"', mobile_html)
    test_case.assertIn('id="mobile-handoff-replace"', mobile_html)
    test_case.assertIn(".mobile-discussion-view", mobile_css)
    test_case.assertIn(".m-disc-point.consensus-controversial", mobile_css)
    test_case.assertIn(".m-disc-point.consensus-agreed", mobile_css)
    test_case.assertIn('uiEvent.event === "ledgerSnapshot"', mobile_js)
    test_case.assertIn("function renderLedgerTab()", mobile_js)
    test_case.assertIn("pill-priority", mobile_js)
    test_case.assertIn('action: "setScore"', mobile_js)
    test_case.assertIn('action: "clearScore"', mobile_js)
    test_case.assertIn("pill-provenance", mobile_js)
    test_case.assertIn("function noteUserActivity(event)", mobile_js)
    test_case.assertIn("if (event && event.isTrusted === false)", mobile_js)
    test_case.assertIn(
        "window.addEventListener(eventType, noteUserActivity, { capture: true, passive: true })",
        mobile_js,
    )
    test_case.assertIn("LONG_PRESS_MS", mobile_js)
    test_case.assertIn('action: "mobileVisibility"', mobile_js)
    test_case.assertIn('action: "launchShell"', mobile_js)
    test_case.assertIn('action: "focusPane"', mobile_js)
    test_case.assertIn('action: "injectPrompt"', mobile_js)
    test_case.assertIn('action: "openTray"', mobile_js)
    test_case.assertIn('action: "createTray"', mobile_js)
    test_case.assertIn('action: "setRepositoryNickname"', mobile_js)
    test_case.assertIn("function repoDisplayName(repoPath)", mobile_js)
    test_case.assertIn('"clearTray"', mobile_js)
    test_case.assertIn('"removeTray"', mobile_js)
    test_case.assertIn("/push/subscribe", mobile_js)
    test_case.assertIn('UI_EVENT: "4"', mobile_js)
    test_case.assertIn('uiEvent.event === "hostResources"', mobile_js)
    test_case.assertIn('uiEvent.event === "paneResized"', mobile_js)
    test_case.assertIn("const knownPaneSizes = new Map()", mobile_js)
    test_case.assertIn("function claimActivePaneSize()", mobile_js)
    test_case.assertIn("status.hostResources", mobile_js)
    test_case.assertIn("visualViewport", mobile_js)
    test_case.assertIn('ctrlc: "\\x03",', mobile_js)
    test_case.assertIn('ctrlo: "\\x0f",', mobile_js)
    test_case.assertIn('ctrlr: "\\x12",', mobile_js)
    test_case.assertIn("const KEYBAR_DRAG_THRESHOLD_PX = 8;", mobile_js)
    test_case.assertIn("const KEYBAR_SCROLL_TOLERANCE_PX = 2;", mobile_js)
    test_case.assertIn("function clearKeybarPress()", mobile_js)
    test_case.assertIn(
        "function keybarPressDragged(press, clientX, clientY)", mobile_js
    )
    test_case.assertIn(
        "function bindKeybarButton(btn, onActivate, options = {})", mobile_js
    )
    test_case.assertIn(
        "bindKeybarButton(btn, () => sendKeyName(keyName), { repeatable: isRepeatable });",
        mobile_js,
    )
    test_case.assertIn("bindKeybarButton(kbdModeBtn, () => {", mobile_js)
    test_case.assertIn("bindKeybarButton(selectModeBtn, () => {", mobile_js)
    test_case.assertNotIn('kbdModeBtn.addEventListener("pointerdown"', mobile_js)
    test_case.assertNotIn('selectModeBtn.addEventListener("pointerdown"', mobile_js)
    test_case.assertIn("function defaultRawModeForTarget(target)", mobile_js)
    test_case.assertIn(
        "return Boolean(target && !target.session && target.pane && !target.pane.agentSessionId);",
        mobile_js,
    )
    test_case.assertIn("function desiredRawModeForTarget(target)", mobile_js)
    test_case.assertIn("const paneRawModeOverrides = new Map();", mobile_js)
    test_case.assertIn("function syncComposeInputAttributes(target)", mobile_js)
    test_case.assertIn(
        "function applyKeyboardMode(nextRawMode, options = {})", mobile_js
    )
    test_case.assertIn('helper.setAttribute("autocapitalize", "off");', mobile_js)
    test_case.assertIn('helper.setAttribute("autocorrect", "off");', mobile_js)
    test_case.assertIn("function submitComposeInput()", mobile_js)
    test_case.assertIn(
        "sendPaneInput(target.trayKey, target.paneId, `${buffered}${seq}`);",
        mobile_js,
    )
    test_case.assertIn('if (event.key === "Tab")', mobile_js)
    test_case.assertIn(
        'if (event.key === "Backspace" && composeInput.value.length === 0)',
        mobile_js,
    )
    test_case.assertIn(
        'if (event.inputType === "deleteContentBackward" && composeInput.value.length === 0)',
        mobile_js,
    )
    test_case.assertIn(
        'sendPaneInput(target.trayKey, target.paneId, "\\x7f");', mobile_js
    )

    manifest = json.loads(fetch_text(port, "/m/manifest.webmanifest"))
    test_case.assertEqual(manifest.get("start_url"), "/m")
    test_case.assertEqual(manifest.get("display"), "standalone")

    sw_js = fetch_text(port, "/sw.js")
    test_case.assertIn("showNotification", sw_js)
    test_case.assertIn("notificationclick", sw_js)

    for icon_path in ("/m/icon-192.png", "/m/icon-512.png", "/m/apple-touch-icon.png"):
        conn = http.client.HTTPConnection("127.0.0.1", port, timeout=5)
        try:
            conn.request("GET", icon_path)
            resp = conn.getresponse()
            body = resp.read()
        finally:
            conn.close()
        test_case.assertEqual(resp.status, 200, icon_path)
        test_case.assertEqual(resp.getheader("Content-Type"), "image/png", icon_path)
        test_case.assertTrue(body.startswith(b"\x89PNG\r\n\x1a\n"), icon_path)

    status_json = json.loads(fetch_text(port, "/api/status"))
    test_case.assertIn("trayKey", status_json)
    test_case.assertIsInstance(status_json.get("trays"), list)
    test_case.assertIsInstance(status_json.get("panes"), list)
    test_case.assertTrue(
        any(
            t.get("key") == "anonymous:1" and t.get("active") is True
            for t in status_json["trays"]
        )
    )
    test_case.assertTrue(
        any(
            p.get("trayKey") == "anonymous:1" and p.get("focused") is True
            for p in status_json["panes"]
        )
    )
    host_resources = status_json.get("hostResources")
    test_case.assertIsInstance(host_resources, dict)
    mem_percent = host_resources.get("memoryPercent")
    test_case.assertIsInstance(mem_percent, int)
    test_case.assertGreaterEqual(mem_percent, 0)
    test_case.assertLessEqual(mem_percent, 100)
