#include "src/bridge/browser/browser_assets.h"
#include "src/bridge/browser/browser_font_families.h"
#include "src/bridge/protocol/application_message_discriminators.h"

namespace moe::bridge {

std::string mobile_js() {
  return std::string(R"JS((() => {
  const BrowserToBridgeDiscriminator = Object.freeze({
    PANE_INPUT: ")JS") +
         protocol::browser_to_bridge_discriminator::PANE_INPUT + R"JS(",
    PANE_RESIZE: ")JS" +
         protocol::browser_to_bridge_discriminator::PANE_RESIZE + R"JS(",
    AGENT_ACTION: ")JS" +
         protocol::browser_to_bridge_discriminator::AGENT_ACTION + R"JS(",
    PANE_FOCUS: ")JS" +
         protocol::browser_to_bridge_discriminator::PANE_FOCUS + R"JS(",
  });
  const BridgeToBrowserDiscriminator = Object.freeze({
    PARENT_STATUS: ")JS" +
         protocol::bridge_to_browser_discriminator::PARENT_STATUS + R"JS(",
    PANE_OUTPUT: ")JS" +
         protocol::bridge_to_browser_discriminator::PANE_OUTPUT + R"JS(",
    UI_EVENT: ")JS" +
         protocol::bridge_to_browser_discriminator::UI_EVENT + R"JS(",
  });

  const MOBILE_NERD_FONT = '"Moe Mobile Nerd Font"';
  const FONT_FAMILY = `${MOBILE_NERD_FONT}, ` + ')JS" +
         std::string(browser::TERMINAL_FONT_FAMILY) + R"JS(';

  const appElement = document.getElementById("mobile-app");
  const queueBtn = document.getElementById("mobile-queue-btn");
  const queueBadgesEl = document.getElementById("mobile-queue-badges");
  const activeBtn = document.getElementById("mobile-active-btn");
  const activeTitleEl = document.getElementById("mobile-active-title");
  const activeSubEl = document.getElementById("mobile-active-sub");
  const notifyBtn = document.getElementById("mobile-notify-btn");
  const newBtn = document.getElementById("mobile-new-btn");
  const hostBarEl = document.getElementById("mobile-host-bar");
  const hostCpuValueEl = document.getElementById("mobile-host-cpu-value");
  const hostCpuBarEl = document.getElementById("mobile-host-cpu-bar");
  const hostMemValueEl = document.getElementById("mobile-host-mem-value");
  const hostMemBarEl = document.getElementById("mobile-host-mem-bar");
  const hostCpuMetricEl = hostBarEl?.querySelector('[data-metric="cpu"]') || null;
  const hostMemMetricEl = hostBarEl?.querySelector('[data-metric="memory"]') || null;
  const queueHostBarEl = document.getElementById("mobile-queue-host-bar");
  const noticeBarEl = document.getElementById("mobile-notice-bar");
  const terminalSlotEl = document.getElementById("mobile-terminal-slot");
  const scrollBottomBtn = document.getElementById("mobile-scroll-bottom-btn");
  const paneStagingEl = document.getElementById("mobile-pane-staging");
  const emptyStageEl = document.getElementById("mobile-empty-stage");
  const emptyQueueBtn = document.getElementById("mobile-empty-queue-btn");
  const emptyNewBtn = document.getElementById("mobile-empty-new-btn");
  const keybarEl = document.getElementById("mobile-keybar");
  const kbdModeBtn = document.getElementById("mobile-kbd-mode-btn");
  const composeForm = document.getElementById("mobile-compose-form");
  const composeInput = document.getElementById("mobile-compose-input");

  const queueSheet = document.getElementById("mobile-queue-sheet");
  const queueSummaryEl = document.getElementById("mobile-queue-summary");
  const queueTabsEl = document.getElementById("mobile-queue-tabs");
  const tabAgentsBtn = document.getElementById("mobile-tab-agents");
  const tabPanesBtn = document.getElementById("mobile-tab-panes");
  const queueListEl = document.getElementById("mobile-queue-list");
  const reloadBtn = document.getElementById("mobile-reload-btn");
  const queueNewBtn = document.getElementById("mobile-queue-new-btn");
  const queueCloseBtn = document.getElementById("mobile-queue-close-btn");
  const archiveConfirmEl = document.getElementById("mobile-archive-confirm");
  const archiveYesBtn = document.getElementById("mobile-archive-yes");
  const archiveNoBtn = document.getElementById("mobile-archive-no");

  const newSheet = document.getElementById("mobile-new-sheet");
  const newCloseBtn = document.getElementById("mobile-new-close-btn");
  const providerPickerEl = document.getElementById("mobile-provider-picker");
  const trayFilterInput = document.getElementById("mobile-tray-filter");
  const trayListEl = document.getElementById("mobile-tray-list");
  const initialPromptLabelEl = document.getElementById("mobile-initial-prompt-label");
  const initialPromptInput = document.getElementById("mobile-initial-prompt");
  const launchBtn = document.getElementById("mobile-launch-btn");

  const notifySheet = document.getElementById("mobile-notify-sheet");
  const notifyCloseBtn = document.getElementById("mobile-notify-close-btn");
  const notifyStatusEl = document.getElementById("mobile-notify-status");
  const notifyHelpEl = document.getElementById("mobile-notify-help");
  const notifyEnableBtn = document.getElementById("mobile-notify-enable-btn");
  const notifyTestBtn = document.getElementById("mobile-notify-test-btn");
  const notifyDisableBtn = document.getElementById("mobile-notify-disable-btn");

  const encoder = new TextEncoder();
  const statusDecoder = new TextDecoder();
  const paneTerminals = new Map();

  let socket = null;
  let reconnectTimer = null;
  let reconnectDelayMs = 600;
  let connectionState = "connecting";
  let latestStatus = null;
  let hostResources = { cpuPercent: null, memoryPercent: null };
  let selectedSessionId = null;
  let selectedPaneRef = null;
  let queueSheetTab = "agents";
  let pendingDeepLinkSessionId = new URLSearchParams(window.location.search).get("session") || null;
  let pendingLaunchBaselineIds = null;
  let pendingLaunchProvider = null;
  let pendingShellLaunch = null;
  let activeMountedKey = null;
  let rawKeyboardMode = false;
  let selectedProvider = "codex";
  let selectedTrayKey = "";
  let fitTimer = null;
  let noticeTimer = null;
  let lastReportedVisibility = "";
  let visibilityHeartbeatTimer = null;
  let windowFocused = document.visibilityState === "visible";
  let swRegistration = null;

  const KEY_SEQUENCES = Object.freeze({
    up: "\x1b[A",
    down: "\x1b[B",
    right: "\x1b[C",
    left: "\x1b[D",
    enter: "\r",
    tab: "\t",
    esc: "\x1b",
    ctrlc: "\x03",
  });

  function showNotice(text) {
    if (!text) {
      noticeBarEl.hidden = true;
      return;
    }
    noticeBarEl.textContent = text;
    noticeBarEl.hidden = false;
    if (noticeTimer !== null) {
      clearTimeout(noticeTimer);
    }
    noticeTimer = setTimeout(() => {
      noticeBarEl.hidden = true;
      noticeTimer = null;
    }, 4500);
  }

  function paneMapKey(trayKey, paneId) {
    return `${trayKey}:${paneId}`;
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

  function sendAgentAction(payload) {
    if (!socket || socket.readyState !== WebSocket.OPEN) {
      return;
    }
    socket.send(encoder.encode(`${BrowserToBridgeDiscriminator.AGENT_ACTION}${JSON.stringify(payload)}`));
  }

  function sendPaneInput(trayKey, paneId, data) {
    if (!socket || socket.readyState !== WebSocket.OPEN || !trayKey || !paneId) {
      return;
    }
    const trayBytes = encoder.encode(trayKey);
    const inputBytes = encoder.encode(data);
    const body = new Uint8Array(1 + 2 + trayBytes.length + 8 + inputBytes.length);
    body[0] = BrowserToBridgeDiscriminator.PANE_INPUT.charCodeAt(0);
    const view = new DataView(body.buffer);
    const offset = appendPaneIdentity(view, 1, trayKey, paneId);
    if (offset === null) {
      return;
    }
    body.set(inputBytes, offset);
    socket.send(body);
  }

  function sendPaneResize(record) {
    if (!socket || socket.readyState !== WebSocket.OPEN || !record.terminal) {
      return;
    }
    const trayBytes = encoder.encode(record.trayKey);
    const body = new Uint8Array(1 + 2 + trayBytes.length + 8 + 4 + 4);
    body[0] = BrowserToBridgeDiscriminator.PANE_RESIZE.charCodeAt(0);
    const view = new DataView(body.buffer);
    const offset = appendPaneIdentity(view, 1, record.trayKey, record.paneId);
    if (offset === null) {
      return;
    }
    view.setUint32(offset, record.terminal.rows);
    view.setUint32(offset + 4, record.terminal.cols);
    socket.send(body);
  }

  function syncTerminalInputMode(record) {
    const helper = record?.element?.querySelector(".xterm-helper-textarea");
    if (!helper) {
      return;
    }
    if (rawKeyboardMode) {
      helper.removeAttribute("readonly");
      helper.removeAttribute("inputmode");
    } else {
      helper.setAttribute("readonly", "readonly");
      helper.setAttribute("inputmode", "none");
    }
  }

  function updateScrollBottomButton(record = null) {
    const active = record || (activeMountedKey ? paneTerminals.get(activeMountedKey) : null);
    if (!active || active.key !== activeMountedKey) {
      scrollBottomBtn.hidden = true;
      return;
    }
    const buf = active.terminal.buffer.active;
    const scrolledUp = buf.type === "normal" && buf.baseY > 0 && buf.viewportY < buf.baseY;
    scrollBottomBtn.hidden = !scrolledUp;
  }

  function ensurePaneRecord(trayKey, paneId) {
    const key = paneMapKey(trayKey, paneId);
    let record = paneTerminals.get(key);
    if (record !== undefined) {
      return record;
    }
    const element = document.createElement("div");
    element.className = "mobile-pane-host";
    const terminal = new Terminal({
      cursorBlink: true,
      convertEol: false,
      scrollback: 10000,
      fontSize: 13,
      lineHeight: 1.2,
      fontFamily: FONT_FAMILY,
      theme: {
        background: "#0b0d0e",
        foreground: "#e6f0ed",
        cursor: "#34d399",
      },
    });
    const fitAddon = new FitAddon.FitAddon();
    terminal.loadAddon(fitAddon);
    paneStagingEl.append(element);
    terminal.open(element);
    record = {
      key,
      trayKey,
      paneId,
      element,
      terminal,
      fitAddon,
      lastRows: 0,
      lastCols: 0,
    };
    syncTerminalInputMode(record);
    terminal.onData((data) => {
      if (activeMountedKey === record.key && (rawKeyboardMode || data.startsWith("\x1b[<"))) {
        sendPaneInput(record.trayKey, record.paneId, data);
      }
    });
    terminal.onScroll(() => {
      if (activeMountedKey === record.key) {
        updateScrollBottomButton(record);
      }
    });
    paneTerminals.set(key, record);
    return record;
  }

  function sessionsList() {
    return latestStatus?.agentQueue?.sessions || [];
  }

  function panesList() {
    return latestStatus?.panes || [];
  }

  function findSession(sessionId) {
    if (!sessionId) {
      return null;
    }
    return sessionsList().find((s) => s.id === sessionId) || null;
  }

  function findPane(trayKey, paneId) {
    if (!trayKey || !paneId) {
      return null;
    }
    const idStr = String(paneId);
    return panesList().find((p) => p.trayKey === trayKey && String(p.paneId) === idStr) || null;
  }

  function activeSession() {
    return findSession(selectedSessionId);
  }

  function activePaneTarget() {
    const session = activeSession();
    if (session && session.trayKey && session.paneId) {
      return {
        trayKey: session.trayKey,
        paneId: String(session.paneId),
        session,
        pane: findPane(session.trayKey, session.paneId),
      };
    }
    if (selectedPaneRef) {
      const pane = findPane(selectedPaneRef.trayKey, selectedPaneRef.paneId);
      if (pane) {
        return {
          trayKey: pane.trayKey,
          paneId: String(pane.paneId),
          session: pane.agentSessionId ? findSession(pane.agentSessionId) : null,
          pane,
        };
      }
    }
    return null;
  }

  function anySheetOpen() {
    return !queueSheet.hidden || !newSheet.hidden || !notifySheet.hidden;
  }

  function syncVisibilityHeartbeat(active) {
    if (active) {
      if (visibilityHeartbeatTimer === null) {
        visibilityHeartbeatTimer = setInterval(() => {
          reportVisibility(true);
        }, 15000);
      }
    } else if (visibilityHeartbeatTimer !== null) {
      clearInterval(visibilityHeartbeatTimer);
      visibilityHeartbeatTimer = null;
    }
  }

  function isAppFocusedOnPane() {
    return document.visibilityState === "visible" && windowFocused && !anySheetOpen() &&
      activePaneTarget() !== null;
  }

  function reportVisibility(force = false) {
    const target = activePaneTarget();
    const visible = document.visibilityState === "visible" && windowFocused &&
      !anySheetOpen() && target !== null;
    const trayKey = visible ? target.trayKey : "";
    const panes = visible ? [Number(target.paneId)] : [];
    const sig = `${visible}:${trayKey}:${panes.join(",")}`;
    syncVisibilityHeartbeat(visible);
    if (!force && sig === lastReportedVisibility) {
      return;
    }
    lastReportedVisibility = sig;
    sendAgentAction({ action: "mobileVisibility", visible, trayKey, panes });
  }

  function fitActiveTerminal(forceResize = false) {
    const target = activePaneTarget();
    if (!target) {
      return;
    }
    const record = ensurePaneRecord(target.trayKey, target.paneId);
    if (!terminalSlotEl.contains(record.element) ||
        terminalSlotEl.clientWidth < 16 || terminalSlotEl.clientHeight < 16) {
      return;
    }
    record.fitAddon.fit();
    if (forceResize || record.lastRows !== record.terminal.rows || record.lastCols !== record.terminal.cols) {
      record.lastRows = record.terminal.rows;
      record.lastCols = record.terminal.cols;
      sendPaneResize(record);
    }
  }

  function scheduleFit(delayMs = 120) {
    if (fitTimer !== null) {
      clearTimeout(fitTimer);
    }
    fitTimer = setTimeout(() => {
      fitTimer = null;
      fitActiveTerminal(false);
    }, delayMs);
  }

  function mountSelectedPane() {
    const target = activePaneTarget();
    if (!target) {
      for (const record of paneTerminals.values()) {
        if (terminalSlotEl.contains(record.element)) {
          paneStagingEl.append(record.element);
        }
      }
      activeMountedKey = null;
      emptyStageEl.hidden = false;
      updateScrollBottomButton(null);
      reportVisibility();
      return;
    }
    emptyStageEl.hidden = true;
    const record = ensurePaneRecord(target.trayKey, target.paneId);
    syncTerminalInputMode(record);
    if (activeMountedKey !== record.key) {
      for (const existing of paneTerminals.values()) {
        if (terminalSlotEl.contains(existing.element)) {
          paneStagingEl.append(existing.element);
        }
      }
      terminalSlotEl.append(record.element);
      activeMountedKey = record.key;
      requestAnimationFrame(() => {
        fitActiveTerminal(true);
        record.terminal.scrollToBottom();
        updateScrollBottomButton(record);
      });
    } else {
      updateScrollBottomButton(record);
    }
    reportVisibility();
  }

  function selectSession(sessionId, focusParent = true) {
    selectedSessionId = sessionId;
    const session = findSession(sessionId);
    selectedPaneRef = session
      ? { trayKey: session.trayKey, paneId: String(session.paneId) }
      : null;
    queueSheet.hidden = true;
    newSheet.hidden = true;
    notifySheet.hidden = true;
    if (focusParent && sessionId) {
      sendAgentAction({ action: "focus", sessionId });
    }
    renderHeader();
    mountSelectedPane();
    if (rawKeyboardMode) {
      const target = activePaneTarget();
      if (target) {
        ensurePaneRecord(target.trayKey, target.paneId).terminal.focus();
      }
    }
  }

  function selectPane(trayKey, paneId, focusParent = true) {
    const pane = findPane(trayKey, paneId);
    if (pane && pane.agentSessionId && findSession(pane.agentSessionId)) {
      selectSession(pane.agentSessionId, focusParent);
      return;
    }
    selectedSessionId = null;
    selectedPaneRef = { trayKey, paneId: String(paneId) };
    queueSheet.hidden = true;
    newSheet.hidden = true;
    notifySheet.hidden = true;
    if (focusParent && trayKey && paneId) {
      sendAgentAction({ action: "focusPane", trayKey, panes: [Number(paneId)] });
    }
    renderHeader();
    mountSelectedPane();
    if (rawKeyboardMode) {
      const target = activePaneTarget();
      if (target) {
        ensurePaneRecord(target.trayKey, target.paneId).terminal.focus();
      }
    }
  }

  function normalizeUsagePercent(value) {
    if (typeof value !== "number" || !Number.isFinite(value)) {
      return null;
    }
    return Math.min(100, Math.max(0, Math.round(value)));
  }

  function updateMobileHostMetric(metricEl, valueEl, barEl, percent) {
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
    if (hostBarEl) {
      updateMobileHostMetric(hostCpuMetricEl, hostCpuValueEl, hostCpuBarEl, hostResources.cpuPercent);
      updateMobileHostMetric(hostMemMetricEl, hostMemValueEl, hostMemBarEl, hostResources.memoryPercent);
      hostBarEl.classList.toggle("stale", connectionState !== "connected");
    }
    const cpuText = hostResources.cpuPercent !== null ? `${hostResources.cpuPercent}%` : "--%";
    const memText = hostResources.memoryPercent !== null ? `${hostResources.memoryPercent}%` : "--%";
    if (queueHostBarEl) {
      queueHostBarEl.textContent = `Host \u00b7 CPU ${cpuText} \u00b7 MEM ${memText}`;
    }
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

  function renderHeader() {
    renderHostResources();
    const counts = latestStatus?.agentQueue?.counts || { agents: 0, working: 0, action: 0, unread: 0 };
    const panes = panesList();
    queueBadgesEl.replaceChildren();
    if (counts.action > 0) {
      const b = document.createElement("span");
      b.className = "badge badge-action";
      b.textContent = String(counts.action);
      queueBadgesEl.append(b);
    }
    if (counts.unread > 0) {
      const b = document.createElement("span");
      b.className = "badge badge-unread";
      b.textContent = String(counts.unread);
      queueBadgesEl.append(b);
    }
    if (counts.action === 0 && counts.unread === 0 && counts.working > 0) {
      const b = document.createElement("span");
      b.className = "badge badge-working";
      b.textContent = String(counts.working);
      queueBadgesEl.append(b);
    }

    const target = activePaneTarget();
    const session = target?.session || null;
    if (session) {
      activeTitleEl.textContent = `${session.providerLabel || session.provider} \u00b7 ${session.trayLabel}`;
      const subParts = [session.stateLabel || session.state];
      if (session.reason) {
        subParts.push(session.reason);
      }
      if (connectionState !== "connected") {
        subParts.push(connectionState);
      }
      activeSubEl.textContent = subParts.join(" \u00b7 ");
      composeInput.placeholder = "Message agent...";
    } else if (target && target.pane) {
      const pane = target.pane;
      activeTitleEl.textContent = `${pane.busy ? "Pane" : "Zsh"} ${pane.paneId} \u00b7 ${pane.trayLabel}`;
      const subParts = [pane.busy ? "Running" : "Shell ready"];
      if (pane.focused) {
        subParts.push("Desktop active");
      }
      if (connectionState !== "connected") {
        subParts.push(connectionState);
      }
      activeSubEl.textContent = subParts.join(" \u00b7 ");
      composeInput.placeholder = "Send command to shell...";
    } else {
      activeTitleEl.textContent = counts.agents > 0
        ? `${counts.agents} active agent${counts.agents === 1 ? "" : "s"}`
        : `${panes.length} open pane${panes.length === 1 ? "" : "s"}`;
      activeSubEl.textContent = connectionState === "connected" ? "Tap Agents to pick a pane" : connectionState;
      composeInput.placeholder = "Message agent...";
    }
  }

  function renderPanesTab() {
    const panes = panesList();
    const activeTarget = activePaneTarget();
    queueListEl.replaceChildren();
    if (panes.length === 0) {
      const empty = document.createElement("p");
      empty.className = "notify-status";
      empty.textContent = "No live panes found yet. Tap + New to start an agent or vanilla Zsh pane.";
      queueListEl.append(empty);
      return;
    }

    for (const pane of panes) {
      const linkedSession = pane.agentSessionId ? findSession(pane.agentSessionId) : null;
      const card = document.createElement("div");
      card.className = linkedSession ? `queue-card state-${linkedSession.state}` : "queue-card";
      if (activeTarget && activeTarget.trayKey === pane.trayKey &&
          String(activeTarget.paneId) === String(pane.paneId)) {
        card.classList.add("selected");
      }
      card.setAttribute("role", "listitem");

      const top = document.createElement("div");
      top.className = "queue-card-top";
      const badges = document.createElement("div");
      badges.className = "queue-card-badges";

      if (linkedSession) {
        const statePill = document.createElement("span");
        statePill.className = `pill pill-${linkedSession.state}`;
        statePill.textContent = linkedSession.stateLabel || linkedSession.state;
        badges.append(statePill);

        const provPill = document.createElement("span");
        provPill.className = "pill";
        provPill.textContent = linkedSession.providerLabel || linkedSession.provider;
        badges.append(provPill);
      } else {
        const shellPill = document.createElement("span");
        shellPill.className = "pill pill-shell";
        shellPill.textContent = pane.busy ? "Running" : "Zsh";
        badges.append(shellPill);
      }

      if (pane.focused) {
        const desktopPill = document.createElement("span");
        desktopPill.className = "pill pill-desktop";
        desktopPill.textContent = "Desktop active";
        badges.append(desktopPill);
      } else if (pane.activeTray) {
        const trayPill = document.createElement("span");
        trayPill.className = "pill";
        trayPill.textContent = "Active tray";
        badges.append(trayPill);
      }

      top.append(badges);
      card.append(top);

      const meta = document.createElement("div");
      meta.className = "queue-card-meta";
      meta.textContent = `${pane.trayLabel} \u00b7 pane ${pane.paneId}`;
      card.append(meta);

      if (linkedSession && linkedSession.prompt) {
        const prompt = document.createElement("div");
        prompt.className = "queue-card-prompt";
        prompt.textContent = linkedSession.prompt;
        card.append(prompt);
      }

      card.addEventListener("click", () => {
        selectPane(pane.trayKey, pane.paneId, true);
      });
      queueListEl.append(card);
    }
  }

  function renderQueue() {
    const sessions = sessionsList();
    const panes = panesList();
    const counts = latestStatus?.agentQueue?.counts || { agents: 0, working: 0, action: 0, unread: 0 };
    tabAgentsBtn.textContent = `Agents (${sessions.length})`;
    tabPanesBtn.textContent = `All Panes (${panes.length})`;
    tabAgentsBtn.classList.toggle("active", queueSheetTab === "agents");
    tabPanesBtn.classList.toggle("active", queueSheetTab === "panes");
    tabAgentsBtn.setAttribute("aria-selected", String(queueSheetTab === "agents"));
    tabPanesBtn.setAttribute("aria-selected", String(queueSheetTab === "panes"));

    if (queueSheetTab === "panes") {
      queueSummaryEl.textContent = `${panes.length} live pane${panes.length === 1 ? "" : "s"} across workspace`;
      archiveConfirmEl.hidden = true;
      renderPanesTab();
      return;
    }

    queueSummaryEl.textContent =
      `${counts.agents} active \u00b7 ${counts.action} action \u00b7 ${counts.unread} unread \u00b7 ${counts.working} working`;
    archiveConfirmEl.hidden = !latestStatus?.agentQueue?.pendingArchiveSessionId;

    queueListEl.replaceChildren();
    if (sessions.length === 0) {
      const empty = document.createElement("p");
      empty.className = "notify-status";
      empty.textContent = "No active agent sessions yet. Switch to All Panes to view desktop panes, or tap + New to start Codex, Claude, Agy, or Zsh.";
      queueListEl.append(empty);
      return;
    }

    for (const session of sessions) {
      const card = document.createElement("div");
      card.className = `queue-card state-${session.state}`;
      if (session.id === selectedSessionId) {
        card.classList.add("selected");
      }
      card.setAttribute("role", "listitem");

      const top = document.createElement("div");
      top.className = "queue-card-top";
      const badges = document.createElement("div");
      badges.className = "queue-card-badges";

      const statePill = document.createElement("span");
      statePill.className = `pill pill-${session.state}`;
      statePill.textContent = session.stateLabel || session.state;
      badges.append(statePill);

      if (session.priorityRank) {
        const pri = document.createElement("span");
        pri.className = "pill pill-priority";
        pri.textContent = `P${session.priorityRank}`;
        badges.append(pri);
      }

      const prov = document.createElement("span");
      prov.className = "pill";
      prov.textContent = session.providerLabel || session.provider;
      badges.append(prov);

      const age = document.createElement("span");
      age.className = "queue-card-age";
      age.textContent = session.age || "";
      top.append(badges, age);
      card.append(top);

      const meta = document.createElement("div");
      meta.className = "queue-card-meta";
      meta.textContent = `${session.trayLabel} \u00b7 pane ${session.paneId}`;
      card.append(meta);

      if (session.reason) {
        const reason = document.createElement("div");
        reason.className = "queue-card-reason";
        reason.textContent = session.reason;
        card.append(reason);
      }

      if (session.prompt) {
        const prompt = document.createElement("div");
        prompt.className = "queue-card-prompt";
        prompt.textContent = session.prompt;
        card.append(prompt);
      }

      const actions = document.createElement("div");
      actions.className = "queue-card-actions";
      const archiveBtn = document.createElement("button");
      archiveBtn.type = "button";
      archiveBtn.className = "btn-ghost btn-sm";
      archiveBtn.textContent = "Archive";
      archiveBtn.addEventListener("click", (event) => {
        event.stopPropagation();
        sendAgentAction({ action: "archive", sessionId: session.id });
      });
      actions.append(archiveBtn);
      card.append(actions);

      card.addEventListener("click", () => {
        selectSession(session.id, true);
      });
      queueListEl.append(card);
    }
  }

  function renderTrayList() {
    const trays = latestStatus?.trays || [];
    const query = (trayFilterInput.value || "").trim().toLowerCase();
    if (!selectedTrayKey && latestStatus?.trayKey) {
      selectedTrayKey = latestStatus.trayKey;
    }
    trayListEl.replaceChildren();
    const filtered = trays.filter((tray) => {
      if (!query) {
        return true;
      }
      return tray.label.toLowerCase().includes(query) || tray.key.toLowerCase().includes(query);
    });
    if (filtered.length === 0) {
      const empty = document.createElement("p");
      empty.className = "sheet-sub";
      empty.textContent = "No matching trays.";
      trayListEl.append(empty);
      return;
    }
    for (const tray of filtered) {
      const btn = document.createElement("button");
      btn.type = "button";
      btn.className = "tray-option";
      if (tray.key === selectedTrayKey) {
        btn.classList.add("selected");
      }
      const label = document.createElement("span");
      label.className = "tray-option-label";
      label.textContent = tray.label;
      const tag = document.createElement("span");
      tag.className = "tray-option-tag";
      tag.textContent = tray.active ? "Active" : (tray.live ? "Live" : (tray.kind === "worktree" ? "Worktree" : "Idle"));
      btn.append(label, tag);
      btn.addEventListener("click", () => {
        selectedTrayKey = tray.key;
        renderTrayList();
      });
      trayListEl.append(btn);
    }
  }

  function applyParentStatus(status) {
    latestStatus = status;
    if (status.hostResources) {
      applyHostResources(status.hostResources);
    }
    const sessions = sessionsList();
    const panes = panesList();

    if (pendingDeepLinkSessionId) {
      const target = findSession(pendingDeepLinkSessionId);
      if (target) {
        const id = pendingDeepLinkSessionId;
        pendingDeepLinkSessionId = null;
        selectSession(id, true);
      }
    }

    if (pendingLaunchBaselineIds !== null) {
      const newcomer = sessions.find(
        (s) => !pendingLaunchBaselineIds.has(s.id) &&
          (!pendingLaunchProvider || s.provider === pendingLaunchProvider),
      );
      if (newcomer) {
        pendingLaunchBaselineIds = null;
        pendingLaunchProvider = null;
        selectSession(newcomer.id, false);
      }
    }

    if (pendingShellLaunch !== null) {
      const created = panes.find(
        (p) => !pendingShellLaunch.baselineKeys.has(paneMapKey(p.trayKey, p.paneId)) &&
          p.trayKey === pendingShellLaunch.targetTrayKey,
      ) || panes.find(
        (p) => !pendingShellLaunch.baselineKeys.has(paneMapKey(p.trayKey, p.paneId)),
      );
      if (created) {
        pendingShellLaunch = null;
        selectPane(created.trayKey, created.paneId, false);
      }
    }

    if (selectedSessionId && !findSession(selectedSessionId)) {
      selectedSessionId = null;
    }
    if (selectedPaneRef && !findPane(selectedPaneRef.trayKey, selectedPaneRef.paneId)) {
      selectedPaneRef = null;
    }
    if (!selectedSessionId && selectedPaneRef) {
      const pane = findPane(selectedPaneRef.trayKey, selectedPaneRef.paneId);
      if (pane && pane.agentSessionId && findSession(pane.agentSessionId)) {
        selectedSessionId = pane.agentSessionId;
      }
    }

    if (!selectedSessionId && !selectedPaneRef && queueSheet.hidden && newSheet.hidden) {
      if (sessions.length > 0) {
        // Auto-select the top-priority session if the user opened /m directly with active agents.
        const focused = sessions.find(
          (s) => s.trayKey === status.trayKey && String(s.paneId) === String(status.paneView?.focusedPane),
        );
        const chosen = focused || sessions[0];
        selectedSessionId = chosen.id;
        selectedPaneRef = { trayKey: chosen.trayKey, paneId: String(chosen.paneId) };
      } else if (panes.length > 0) {
        const focusedPane = panes.find((p) => p.focused) || panes[0];
        selectedPaneRef = { trayKey: focusedPane.trayKey, paneId: String(focusedPane.paneId) };
      }
    }

    if (status.agentQueue?.notice) {
      showNotice(status.agentQueue.notice);
    }

    renderHeader();
    if (!queueSheet.hidden) {
      renderQueue();
    }
    if (!newSheet.hidden) {
      renderTrayList();
    }
    mountSelectedPane();
    if (isAppFocusedOnPane() && activeSession()?.state === "unread") {
      reportVisibility(true);
    }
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
    const trayKey = statusDecoder.decode(payload.slice(2, paneOffset));
    const paneId = view.getBigUint64(paneOffset).toString();
    const bytes = payload.slice(paneOffset + 8);
    const record = ensurePaneRecord(trayKey, paneId);
    record.terminal.write(bytes);
  }

  function connectSocket() {
    if (reconnectTimer !== null) {
      clearTimeout(reconnectTimer);
      reconnectTimer = null;
    }
    if (socket && (socket.readyState === WebSocket.OPEN || socket.readyState === WebSocket.CONNECTING)) {
      return;
    }
    connectionState = "connecting";
    renderHeader();
    const protocol = window.location.protocol === "https:" ? "wss:" : "ws:";
    const ws = new WebSocket(`${protocol}//${window.location.host}/ws`, "workspace-pty");
    ws.binaryType = "arraybuffer";
    socket = ws;

    ws.addEventListener("open", () => {
      connectionState = "connected";
      reconnectDelayMs = 600;
      renderHeader();
      fitActiveTerminal(true);
      reportVisibility(true);
    });

    ws.addEventListener("message", (event) => {
      const bytes = event.data instanceof ArrayBuffer
        ? new Uint8Array(event.data)
        : encoder.encode(event.data);
      if (bytes.length === 0) {
        return;
      }
      const kind = String.fromCharCode(bytes[0]);
      if (kind === BridgeToBrowserDiscriminator.PARENT_STATUS) {
        try {
          applyParentStatus(JSON.parse(statusDecoder.decode(bytes.slice(1))));
        } catch (_) {}
      } else if (kind === BridgeToBrowserDiscriminator.PANE_OUTPUT) {
        consumePaneOutput(bytes.slice(1));
      } else if (kind === BridgeToBrowserDiscriminator.UI_EVENT) {
        try {
          const uiEvent = JSON.parse(statusDecoder.decode(bytes.slice(1)));
          if (uiEvent && uiEvent.event === "hostResources") {
            applyHostResources(uiEvent);
          }
        } catch (_) {}
      }
    });

    ws.addEventListener("close", () => {
      if (socket !== ws) {
        return;
      }
      socket = null;
      connectionState = "reconnecting";
      renderHeader();
      fetch("/auth/session", { cache: "no-store" })
        .then((resp) => {
          if (resp.status === 401) {
            const next = encodeURIComponent(window.location.pathname + window.location.search);
            window.location.replace(`/login?next=${next}`);
            return;
          }
          reconnectTimer = setTimeout(connectSocket, reconnectDelayMs);
          reconnectDelayMs = Math.min(reconnectDelayMs * 1.6, 5000);
        })
        .catch(() => {
          reconnectTimer = setTimeout(connectSocket, reconnectDelayMs);
          reconnectDelayMs = Math.min(reconnectDelayMs * 1.6, 5000);
        });
    });
  }

  function autoSizeComposeInput() {
    composeInput.style.height = "auto";
    composeInput.style.height = `${Math.min(composeInput.scrollHeight, 120)}px`;
    scheduleFit(60);
  }

  composeInput.addEventListener("input", autoSizeComposeInput);

  composeForm.addEventListener("submit", (event) => {
    event.preventDefault();
    const text = composeInput.value;
    const target = activePaneTarget();
    if (!target) {
      showNotice("Select an agent first");
      return;
    }
    if (!text.trim()) {
      sendPaneInput(target.trayKey, target.paneId, "\r");
      return;
    }
    if (target.session) {
      sendAgentAction({
        action: "injectPrompt",
        sessionId: target.session.id,
        initialPrompt: text,
        submit: true,
      });
    } else {
      sendPaneInput(target.trayKey, target.paneId, `${text}\r`);
    }
    composeInput.value = "";
    autoSizeComposeInput();
  });

  function sendKeyName(name) {
    const seq = KEY_SEQUENCES[name];
    const target = activePaneTarget();
    if (!seq || !target) {
      return;
    }
    sendPaneInput(target.trayKey, target.paneId, seq);
  }

  let repeatDelayTimer = null;
  let repeatIntervalTimer = null;
  function stopKeyRepeat() {
    if (repeatDelayTimer !== null) {
      clearTimeout(repeatDelayTimer);
      repeatDelayTimer = null;
    }
    if (repeatIntervalTimer !== null) {
      clearInterval(repeatIntervalTimer);
      repeatIntervalTimer = null;
    }
  }

  for (const btn of keybarEl.querySelectorAll("button[data-key]")) {
    const keyName = btn.dataset.key;
    const isRepeatable = keyName === "up" || keyName === "down" || keyName === "left" || keyName === "right";
    const startPress = (event) => {
      event.preventDefault();
      stopKeyRepeat();
      sendKeyName(keyName);
      if (isRepeatable) {
        repeatDelayTimer = setTimeout(() => {
          repeatIntervalTimer = setInterval(() => sendKeyName(keyName), 75);
        }, 320);
      }
    };
    btn.addEventListener("pointerdown", startPress);
    btn.addEventListener("pointerup", stopKeyRepeat);
    btn.addEventListener("pointercancel", stopKeyRepeat);
    btn.addEventListener("pointerleave", stopKeyRepeat);
  }

  kbdModeBtn.addEventListener("pointerdown", (event) => {
    event.preventDefault();
    rawKeyboardMode = !rawKeyboardMode;
    kbdModeBtn.setAttribute("aria-pressed", String(rawKeyboardMode));
    composeForm.hidden = rawKeyboardMode;
    for (const record of paneTerminals.values()) {
      syncTerminalInputMode(record);
    }
    if (rawKeyboardMode) {
      const target = activePaneTarget();
      if (target) {
        ensurePaneRecord(target.trayKey, target.paneId).terminal.focus();
      }
    } else {
      composeInput.focus();
    }
    scheduleFit(80);
  });

  // Touch drag + momentum scrolling for iOS Safari on the active terminal pane.
  let touchScrollActive = false;
  let touchStartY = 0;
  let touchLastY = 0;
  let touchLastTime = 0;
  let touchPixelRemainder = 0;
  let touchVelocity = 0;
  let touchDidDrag = false;
  let touchMomentumFrame = null;

  function cancelTouchMomentum() {
    if (touchMomentumFrame !== null) {
      cancelAnimationFrame(touchMomentumFrame);
      touchMomentumFrame = null;
    }
  }

  function terminalLineHeightPx(record) {
    const rows = Math.max(1, record.terminal.rows || 24);
    const height = record.element.clientHeight || terminalSlotEl.clientHeight;
    return height > 0 ? Math.max(10, height / rows) : 16;
  }

  function touchToCell(record, clientX, clientY) {
    const rect = record.element.getBoundingClientRect();
    const cols = Math.max(1, record.terminal.cols || 80);
    const rows = Math.max(1, record.terminal.rows || 24);
    const col = Math.min(cols, Math.max(1, Math.floor(((clientX - rect.left) / Math.max(1, rect.width)) * cols) + 1));
    const row = Math.min(rows, Math.max(1, Math.floor(((clientY - rect.top) / Math.max(1, rect.height)) * rows) + 1));
    return { col, row };
  }

  function scrollTerminalLines(record, lines, clientX, clientY) {
    if (!record || lines === 0) {
      return false;
    }
    const term = record.terminal;
    const buf = term.buffer.active;
    if (term.modes && term.modes.mouseTrackingMode && term.modes.mouseTrackingMode !== "none") {
      const { col, row } = touchToCell(record, clientX, clientY);
      const button = lines < 0 ? 64 : 65;
      const count = Math.min(Math.abs(lines), 6);
      let seq = "";
      for (let i = 0; i < count; ++i) {
        seq += `\x1b[<${button};${col};${row}M`;
      }
      sendPaneInput(record.trayKey, record.paneId, seq);
      return true;
    }
    if (buf.type === "alternate") {
      const key = lines < 0 ? "\x1b[A" : "\x1b[B";
      const count = Math.min(Math.abs(lines), 6);
      sendPaneInput(record.trayKey, record.paneId, key.repeat(count));
      return true;
    }
    const before = buf.viewportY;
    term.scrollLines(lines);
    updateScrollBottomButton(record);
    return buf.viewportY !== before;
  }

  terminalSlotEl.addEventListener("touchstart", (event) => {
    cancelTouchMomentum();
    if (event.touches.length !== 1 || !activeMountedKey) {
      touchScrollActive = false;
      return;
    }
    const touch = event.touches[0];
    touchScrollActive = true;
    touchStartY = touch.clientY;
    touchLastY = touch.clientY;
    touchLastTime = performance.now();
    touchPixelRemainder = 0;
    touchVelocity = 0;
    touchDidDrag = false;
  }, { passive: true });

  terminalSlotEl.addEventListener("touchmove", (event) => {
    if (!touchScrollActive || event.touches.length !== 1 || !activeMountedKey) {
      return;
    }
    const record = paneTerminals.get(activeMountedKey);
    if (!record) {
      return;
    }
    const touch = event.touches[0];
    const now = performance.now();
    const dy = touch.clientY - touchLastY;
    const dt = Math.max(1, now - touchLastTime);
    if (!touchDidDrag && Math.abs(touch.clientY - touchStartY) > 4) {
      touchDidDrag = true;
    }
    if (touchDidDrag) {
      event.preventDefault();
    }
    touchLastY = touch.clientY;
    touchLastTime = now;

    const instVelocity = dy / dt;
    touchVelocity = touchVelocity * 0.55 + instVelocity * 0.45;
    touchPixelRemainder -= dy;
    const lineHeight = terminalLineHeightPx(record);
    const wholeLines = Math.trunc(touchPixelRemainder / lineHeight);
    if (wholeLines !== 0) {
      touchPixelRemainder -= wholeLines * lineHeight;
      scrollTerminalLines(record, wholeLines, touch.clientX, touch.clientY);
    }
  }, { passive: false });

  function finishTouchScroll() {
    if (!touchScrollActive) {
      return;
    }
    touchScrollActive = false;
    const record = activeMountedKey ? paneTerminals.get(activeMountedKey) : null;
    if (!record) {
      return;
    }
    if (!touchDidDrag) {
      if (rawKeyboardMode) {
        record.terminal.focus();
      }
      return;
    }
    // Run smooth momentum only on local normal-buffer scrollback (never flood a PTY).
    const buf = record.terminal.buffer.active;
    const isLocalScrollback = buf.type === "normal" &&
      (!record.terminal.modes || record.terminal.modes.mouseTrackingMode === "none");
    if (!isLocalScrollback || Math.abs(touchVelocity) < 0.08) {
      return;
    }
    let velocity = Math.max(-3.5, Math.min(3.5, touchVelocity));
    let remainder = touchPixelRemainder;
    let lastFrameTime = performance.now();
    const step = (now) => {
      if (!activeMountedKey || activeMountedKey !== record.key) {
        touchMomentumFrame = null;
        return;
      }
      const dt = Math.min(48, Math.max(1, now - lastFrameTime));
      lastFrameTime = now;
      remainder -= velocity * dt;
      const lineHeight = terminalLineHeightPx(record);
      const wholeLines = Math.trunc(remainder / lineHeight);
      if (wholeLines !== 0) {
        remainder -= wholeLines * lineHeight;
        const moved = scrollTerminalLines(record, wholeLines, 0, 0);
        if (!moved) {
          touchMomentumFrame = null;
          return;
        }
      }
      velocity *= Math.pow(0.92, dt / 16.67);
      if (Math.abs(velocity) < 0.04) {
        touchMomentumFrame = null;
        return;
      }
      touchMomentumFrame = requestAnimationFrame(step);
    };
    touchMomentumFrame = requestAnimationFrame(step);
  }

  terminalSlotEl.addEventListener("touchend", finishTouchScroll, { passive: true });
  terminalSlotEl.addEventListener("touchcancel", () => {
    touchScrollActive = false;
    cancelTouchMomentum();
  }, { passive: true });

  scrollBottomBtn.addEventListener("click", () => {
    cancelTouchMomentum();
    const record = activeMountedKey ? paneTerminals.get(activeMountedKey) : null;
    if (record) {
      record.terminal.scrollToBottom();
      updateScrollBottomButton(record);
    }
  });

  function openQueueSheet() {
    newSheet.hidden = true;
    notifySheet.hidden = true;
    queueSheet.hidden = false;
    renderQueue();
    reportVisibility();
  }

  function openNewSheet() {
    queueSheet.hidden = true;
    notifySheet.hidden = true;
    newSheet.hidden = false;
    if (!selectedTrayKey && latestStatus?.trayKey) {
      selectedTrayKey = latestStatus.trayKey;
    }
    renderTrayList();
    reportVisibility();
  }

  queueBtn.addEventListener("click", openQueueSheet);
  activeBtn.addEventListener("click", openQueueSheet);
  emptyQueueBtn.addEventListener("click", openQueueSheet);
  queueCloseBtn.addEventListener("click", () => {
    queueSheet.hidden = true;
    reportVisibility();
    scheduleFit(60);
  });

  newBtn.addEventListener("click", openNewSheet);
  emptyNewBtn.addEventListener("click", openNewSheet);
  queueNewBtn.addEventListener("click", openNewSheet);
  reloadBtn.addEventListener("click", () => {
    window.location.reload();
  });
  newCloseBtn.addEventListener("click", () => {
    newSheet.hidden = true;
    reportVisibility();
    scheduleFit(60);
  });

  archiveYesBtn.addEventListener("click", () => {
    sendAgentAction({ action: "confirmArchive", confirmed: true });
  });
  archiveNoBtn.addEventListener("click", () => {
    sendAgentAction({ action: "confirmArchive", confirmed: false });
  });

  for (const tabBtn of queueTabsEl.querySelectorAll("button[data-tab]")) {
    tabBtn.addEventListener("click", () => {
      queueSheetTab = tabBtn.dataset.tab;
      renderQueue();
    });
  }

  function syncNewSheetLabels() {
    const isShell = selectedProvider === "zsh";
    initialPromptLabelEl.textContent = isShell
      ? "Initial command (optional)"
      : "Initial prompt (optional)";
    initialPromptInput.placeholder = isShell
      ? "Optional command to run in zsh..."
      : "Optional first instruction...";
    launchBtn.textContent = isShell ? "Start Zsh Pane" : "Start Agent";
  }

  for (const seg of providerPickerEl.querySelectorAll("button[data-provider]")) {
    seg.addEventListener("click", () => {
      selectedProvider = seg.dataset.provider;
      for (const other of providerPickerEl.querySelectorAll("button[data-provider]")) {
        other.classList.toggle("active", other === seg);
      }
      syncNewSheetLabels();
    });
  }
  syncNewSheetLabels();

  trayFilterInput.addEventListener("input", renderTrayList);

  launchBtn.addEventListener("click", () => {
    const targetTrayKey = selectedTrayKey || latestStatus?.trayKey || "anonymous:1";
    const initialPrompt = initialPromptInput.value.trim();
    if (selectedProvider === "zsh") {
      pendingLaunchBaselineIds = null;
      pendingLaunchProvider = null;
      pendingShellLaunch = {
        targetTrayKey,
        baselineKeys: new Set(panesList().map((p) => paneMapKey(p.trayKey, p.paneId))),
      };
      const payload = {
        action: "launchShell",
        targetTrayKey,
      };
      if (initialPrompt) {
        payload.initialPrompt = initialPrompt;
      }
      sendAgentAction(payload);
      initialPromptInput.value = "";
      newSheet.hidden = true;
      showNotice(`Starting Zsh in ${targetTrayKey}...`);
      reportVisibility();
      return;
    }
    pendingShellLaunch = null;
    pendingLaunchBaselineIds = new Set(sessionsList().map((s) => s.id));
    pendingLaunchProvider = selectedProvider;
    const payload = {
      action: "launch",
      provider: selectedProvider,
      targetTrayKey,
    };
    if (initialPrompt) {
      payload.initialPrompt = initialPrompt;
    }
    sendAgentAction(payload);
    initialPromptInput.value = "";
    newSheet.hidden = true;
    showNotice(`Starting ${selectedProvider} in ${targetTrayKey}...`);
    reportVisibility();
  });

  // Web Push notifications (iOS Safari Home Screen PWA + desktop browsers).
  function urlBase64ToUint8Array(base64Url) {
    const pad = "=".repeat((4 - (base64Url.length % 4)) % 4);
    const b64 = (base64Url + pad).replace(/-/g, "+").replace(/_/g, "/");
    const raw = atob(b64);
    const out = new Uint8Array(raw.length);
    for (let i = 0; i < raw.length; ++i) {
      out[i] = raw.charCodeAt(i);
    }
    return out;
  }

  function isStandalonePwa() {
    return window.matchMedia("(display-mode: standalone)").matches || window.navigator.standalone === true;
  }

  async function ensureServiceWorker() {
    if (!("serviceWorker" in navigator)) {
      return null;
    }
    if (swRegistration) {
      return swRegistration;
    }
    swRegistration = await navigator.serviceWorker.register("/sw.js", { scope: "/" });
    await navigator.serviceWorker.ready;
    return swRegistration;
  }

  async function refreshNotifyUi() {
    notifyHelpEl.hidden = true;
    notifyEnableBtn.hidden = false;
    notifyTestBtn.hidden = true;
    notifyDisableBtn.hidden = true;
    notifyBtn.classList.remove("notify-active");

    const hasPush = "serviceWorker" in navigator && "PushManager" in window && "Notification" in window;
    if (!hasPush) {
      notifyStatusEl.textContent = "Push notifications are not available in this browser tab.";
      notifyEnableBtn.hidden = true;
      notifyHelpEl.hidden = false;
      notifyHelpEl.textContent = isStandalonePwa()
        ? "Ensure iOS 16.4+ and HTTPS are active."
        : "On iPhone, tap Safari's Share button, choose 'Add to Home Screen', and open MOE from the Home Screen icon to enable push notifications.";
      return;
    }

    try {
      const reg = await ensureServiceWorker();
      const sub = reg ? await reg.pushManager.getSubscription() : null;
      if (sub) {
        notifyBtn.classList.add("notify-active");
        notifyStatusEl.textContent = "Push notifications are enabled for this device.";
        notifyEnableBtn.hidden = true;
        notifyTestBtn.hidden = false;
        notifyDisableBtn.hidden = false;
      } else if (Notification.permission === "denied") {
        notifyStatusEl.textContent = "Notification permission is blocked. Enable it in iOS Settings -> Notifications -> MOE.";
        notifyEnableBtn.hidden = true;
      } else {
        notifyStatusEl.textContent = "Notifications are off. Enable them to get alerts when an agent finishes or needs approval.";
      }
    } catch (error) {
      notifyStatusEl.textContent = `Unable to check notification status: ${error.message || error}`;
    }
  }

  notifyBtn.addEventListener("click", () => {
    queueSheet.hidden = true;
    newSheet.hidden = true;
    notifySheet.hidden = false;
    reportVisibility();
    refreshNotifyUi();
  });

  notifyCloseBtn.addEventListener("click", () => {
    notifySheet.hidden = true;
    reportVisibility();
    scheduleFit(60);
  });

  notifyEnableBtn.addEventListener("click", async () => {
    try {
      const permission = await Notification.requestPermission();
      if (permission !== "granted") {
        await refreshNotifyUi();
        return;
      }
      const configResp = await fetch("/push/config", { cache: "no-store" });
      if (!configResp.ok) {
        throw new Error(`Push server unavailable (${configResp.status})`);
      }
      const config = await configResp.json();
      const reg = await ensureServiceWorker();
      const sub = await reg.pushManager.subscribe({
        userVisibleOnly: true,
        applicationServerKey: urlBase64ToUint8Array(config.vapidPublicKey),
      });
      const saveResp = await fetch("/push/subscribe", {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify(sub.toJSON()),
      });
      if (!saveResp.ok) {
        throw new Error(`Failed to register subscription (${saveResp.status})`);
      }
      showNotice("Push notifications enabled");
      await refreshNotifyUi();
    } catch (error) {
      notifyStatusEl.textContent = `Failed to enable notifications: ${error.message || error}`;
    }
  });

  notifyTestBtn.addEventListener("click", async () => {
    try {
      const resp = await fetch("/push/test", { method: "POST" });
      if (!resp.ok) {
        throw new Error(`HTTP ${resp.status}`);
      }
      const data = await resp.json().catch(() => ({}));
      if (data && typeof data.sent === "number" && data.sent === 0) {
        const detail = data.error || (data.failed ? `${data.failed} failed` : "no active subscriptions");
        notifyStatusEl.textContent = `Test notification failed: ${detail}`;
        return;
      }
      showNotice("Test notification sent");
      notifyStatusEl.textContent = "Test notification sent! Check your iPhone notifications.";
    } catch (error) {
      notifyStatusEl.textContent = `Test notification failed: ${error.message || error}`;
    }
  });

  notifyDisableBtn.addEventListener("click", async () => {
    try {
      const reg = await ensureServiceWorker();
      const sub = reg ? await reg.pushManager.getSubscription() : null;
      if (sub) {
        await fetch("/push/unsubscribe", {
          method: "POST",
          headers: { "Content-Type": "application/json" },
          body: JSON.stringify({ endpoint: sub.endpoint }),
        }).catch(() => {});
        await sub.unsubscribe();
      }
      showNotice("Push notifications disabled");
      await refreshNotifyUi();
    } catch (error) {
      notifyStatusEl.textContent = `Failed to disable notifications: ${error.message || error}`;
    }
  });

  if ("serviceWorker" in navigator) {
    navigator.serviceWorker.addEventListener("message", (event) => {
      if (event.data && event.data.type === "openSession" && event.data.sessionId) {
        if (findSession(event.data.sessionId)) {
          selectSession(event.data.sessionId, true);
        } else {
          pendingDeepLinkSessionId = event.data.sessionId;
        }
      }
    });
    ensureServiceWorker().then(() => refreshNotifyUi()).catch(() => {});
  }

  // Track iOS Safari visualViewport so keyboard shrinks the terminal cleanly.
  function syncVisualViewport() {
    const vv = window.visualViewport;
    const height = vv ? Math.round(vv.height) : window.innerHeight;
    document.documentElement.style.setProperty("--vv-height", `${height}px`);
    const keyboardOpen = vv ? (window.innerHeight - vv.height > 120) : false;
    appElement.classList.toggle("kbd-open", keyboardOpen);
    window.scrollTo(0, 0);
    scheduleFit(100);
  }

  if (window.visualViewport) {
    window.visualViewport.addEventListener("resize", syncVisualViewport);
    window.visualViewport.addEventListener("scroll", syncVisualViewport);
  }
  window.addEventListener("resize", syncVisualViewport);

  document.addEventListener("visibilitychange", () => {
    windowFocused = document.visibilityState === "visible";
    if (document.visibilityState === "visible") {
      connectSocket();
      scheduleFit(120);
    }
    reportVisibility(true);
  });

  window.addEventListener("focus", () => {
    windowFocused = true;
    connectSocket();
    reportVisibility(true);
  });
  window.addEventListener("blur", () => {
    windowFocused = false;
    reportVisibility(true);
  });
  window.addEventListener("pageshow", () => {
    windowFocused = document.visibilityState === "visible";
    connectSocket();
    reportVisibility(true);
  });
  window.addEventListener("pagehide", () => {
    windowFocused = false;
    reportVisibility(true);
  });

  syncVisualViewport();
  connectSocket();

  if (document.fonts && document.fonts.load) {
    Promise.allSettled([
      document.fonts.load(`400 13px ${MOBILE_NERD_FONT}`, "\ue0b0"),
      document.fonts.load(`700 13px ${MOBILE_NERD_FONT}`, "\ue0b0"),
    ]).then(() => {
      for (const record of paneTerminals.values()) {
        record.terminal.options.fontFamily = FONT_FAMILY;
        record.terminal.refresh(0, Math.max(0, record.terminal.rows - 1));
      }
      fitActiveTerminal(true);
    });
  }
})();
)JS";
}

}  // namespace moe::bridge
