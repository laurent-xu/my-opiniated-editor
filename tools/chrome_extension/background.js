const OFFSCREEN_PATH = "offscreen.html";
const DEFAULT_SETTINGS = {
  paused: false,
  mode: "continuous", // "continuous" | "onFocus"
};

const connectedPorts = new Set();
let settings = { ...DEFAULT_SETTINGS };
let lastSyncedHash = "";
let lastSyncSummary = "Idle";
let offscreenCreating = null;

async function sha256Hex(text) {
  const bytes = new TextEncoder().encode(text);
  const digest = await crypto.subtle.digest("SHA-256", bytes);
  return Array.from(new Uint8Array(digest))
    .map((b) => b.toString(16).padStart(2, "0"))
    .join("");
}

async function loadSettings() {
  const stored = await chrome.storage.local.get(DEFAULT_SETTINGS);
  settings = {
    paused: Boolean(stored.paused),
    mode: stored.mode === "onFocus" ? "onFocus" : "continuous",
  };
  await updateBadge();
}

async function updateBadge() {
  if (settings.paused) {
    await chrome.action.setBadgeText({ text: "OFF" });
    await chrome.action.setBadgeBackgroundColor({ color: "#7d363d" });
    return;
  }
  if (connectedPorts.size > 0) {
    await chrome.action.setBadgeText({ text: "ON" });
    await chrome.action.setBadgeBackgroundColor({ color: "#2d6b58" });
  } else {
    await chrome.action.setBadgeText({ text: "" });
  }
}

async function ensureOffscreenDocument() {
  const existingContexts = await chrome.runtime.getContexts({
    contextTypes: ["OFFSCREEN_DOCUMENT"],
    documentUrls: [chrome.runtime.getURL(OFFSCREEN_PATH)],
  });
  if (existingContexts.length > 0) {
    return;
  }
  if (offscreenCreating) {
    await offscreenCreating;
    return;
  }
  offscreenCreating = chrome.offscreen.createDocument({
    url: OFFSCREEN_PATH,
    reasons: ["CLIPBOARD"],
    justification: "Two-way clipboard synchronization with my-opiniated-editor.",
  });
  try {
    await offscreenCreating;
  } finally {
    offscreenCreating = null;
  }
}

async function configureOffscreenPolling() {
  if (connectedPorts.size === 0 || settings.paused) {
    try {
      await chrome.runtime.sendMessage({
        target: "offscreen",
        type: "SET_POLLING",
        enabled: false,
      });
    } catch (_error) {
      // Offscreen document may not be open.
    }
    return;
  }
  await ensureOffscreenDocument();
  await chrome.runtime.sendMessage({
    target: "offscreen",
    type: "SET_POLLING",
    enabled: settings.mode === "continuous",
  });
}

async function writeToOsClipboard(text, hash) {
  if (settings.paused || !text) {
    return;
  }
  const digest = hash || (await sha256Hex(text));
  lastSyncedHash = digest;
  await ensureOffscreenDocument();
  await chrome.runtime.sendMessage({
    target: "offscreen",
    type: "WRITE_CLIPBOARD",
    text,
  });
  lastSyncSummary = `Editor -> Client (${new Date().toLocaleTimeString()})`;
}

async function pollOsClipboardOnce() {
  if (settings.paused || connectedPorts.size === 0) {
    return;
  }
  await ensureOffscreenDocument();
  await chrome.runtime.sendMessage({
    target: "offscreen",
    type: "READ_CLIPBOARD_ONCE",
  });
}

function portOrigin(port) {
  const rawUrl = port?.sender?.tab?.url || port?.sender?.url || "";
  if (rawUrl) {
    try {
      return new URL(rawUrl).origin;
    } catch (_error) {
      // Fallback below.
    }
  }
  return `port:${port?.sender?.tab?.id ?? "unknown"}`;
}

function sendToDistinctOrigins(message, excludeOrigin = null) {
  const sentOrigins = new Set();
  for (const port of Array.from(connectedPorts)) {
    const origin = portOrigin(port);
    if (excludeOrigin !== null && origin === excludeOrigin) {
      continue;
    }
    if (sentOrigins.has(origin)) {
      continue;
    }
    try {
      port.postMessage(message);
      sentOrigins.add(origin);
    } catch (_error) {
      connectedPorts.delete(port);
    }
  }
}

function forwardClientClipboardToEditors(text, hash) {
  if (settings.paused || !text || connectedPorts.size === 0) {
    return;
  }
  if (hash === lastSyncedHash) {
    return;
  }
  lastSyncedHash = hash;
  lastSyncSummary = `Client -> Editor (${new Date().toLocaleTimeString()})`;
  // Send to one active tab per distinct editor origin (each parent broadcasts to its own tabs).
  sendToDistinctOrigins({
    type: "CLIENT_CLIPBOARD_UPDATE",
    text,
    hash,
  });
}

chrome.runtime.onConnect.addListener((port) => {
  if (port.name !== "moe-clipboard-tab") {
    return;
  }
  connectedPorts.add(port);
  updateBadge();
  configureOffscreenPolling();

  port.onMessage.addListener(async (message) => {
    if (!message || typeof message.type !== "string") {
      return;
    }
    if (message.type === "EDITOR_CLIPBOARD_UPDATE") {
      const text = typeof message.text === "string" ? message.text : "";
      if (!text || settings.paused) {
        return;
      }
      const digest = message.hash || (await sha256Hex(text));
      if (digest === lastSyncedHash) {
        return;
      }
      await writeToOsClipboard(text, digest);
      // Relay to any other connected editor instances (distinct origins) as well.
      sendToDistinctOrigins(
        {
          type: "CLIENT_CLIPBOARD_UPDATE",
          text,
          hash: digest,
        },
        portOrigin(port),
      );
    } else if (message.type === "TAB_FOCUS" || message.type === "CLIENT_COPY_HINT") {
      await pollOsClipboardOnce();
    }
  });

  port.onDisconnect.addListener(() => {
    connectedPorts.delete(port);
    updateBadge();
    configureOffscreenPolling();
  });
});

chrome.runtime.onMessage.addListener((message, _sender, sendResponse) => {
  if (!message || typeof message.type !== "string") {
    return false;
  }
  if (message.type === "OFFSCREEN_CLIPBOARD_OBSERVED") {
    (async () => {
      const text = typeof message.text === "string" ? message.text : "";
      if (!text) {
        return;
      }
      const hash = await sha256Hex(text);
      forwardClientClipboardToEditors(text, hash);
    })();
    return false;
  }
  if (message.type === "POPUP_GET_STATE") {
    sendResponse({
      paused: settings.paused,
      mode: settings.mode,
      connectedTabs: connectedPorts.size,
      lastSyncSummary,
    });
    return false;
  }
  if (message.type === "POPUP_UPDATE_SETTINGS") {
    (async () => {
      settings = {
        paused: Boolean(message.paused),
        mode: message.mode === "onFocus" ? "onFocus" : "continuous",
      };
      await chrome.storage.local.set(settings);
      await updateBadge();
      await configureOffscreenPolling();
      sendResponse({ ok: true });
    })();
    return true;
  }
  return false;
});

loadSettings();
