const OFFSCREEN_PATH = "offscreen.html";
const DEFAULT_SETTINGS = {
  paused: false,
  mode: "continuous", // "continuous" | "onFocus"
  trustedOrigins: [],
};

const connectedPorts = new Set();
let settings = { ...DEFAULT_SETTINGS, trustedOrigins: [] };
let lastSyncedHash = "";
let lastSyncSummary = "Idle";
let offscreenCreating = null;

function canonicalOrigin(rawUrl) {
  if (typeof rawUrl !== "string" || rawUrl.length === 0) {
    return null;
  }
  try {
    const parsed = new URL(rawUrl);
    if (parsed.protocol !== "https:" && parsed.protocol !== "http:") {
      return null;
    }
    return parsed.origin;
  } catch (_error) {
    return null;
  }
}

function sanitizeTrustedOrigins(entries) {
  if (!Array.isArray(entries)) {
    return [];
  }
  const unique = new Set();
  for (const item of entries) {
    const origin = canonicalOrigin(item);
    if (origin !== null) {
      unique.add(origin);
    }
  }
  return Array.from(unique).sort();
}

function isOriginTrusted(origin) {
  return typeof origin === "string" && settings.trustedOrigins.includes(origin);
}

function portOrigin(port) {
  return canonicalOrigin(port?.sender?.tab?.url || port?.sender?.url || "");
}

function trustedPorts() {
  const result = [];
  for (const port of Array.from(connectedPorts)) {
    if (isOriginTrusted(portOrigin(port))) {
      result.push(port);
    }
  }
  return result;
}

function notifyAllPortsTrustState() {
  for (const port of Array.from(connectedPorts)) {
    try {
      port.postMessage({
        type: "TRUST_STATE",
        trusted: isOriginTrusted(portOrigin(port)),
      });
    } catch (_error) {
      connectedPorts.delete(port);
    }
  }
}

function normalizeClipboardText(text) {
  return typeof text === "string" ? text.replace(/\r\n/g, "\n") : "";
}

async function sha256Hex(text) {
  const bytes = new TextEncoder().encode(normalizeClipboardText(text));
  const digest = await crypto.subtle.digest("SHA-256", bytes);
  return Array.from(new Uint8Array(digest))
    .map((b) => b.toString(16).padStart(2, "0"))
    .join("");
}

async function setLastSyncedHash(hash) {
  lastSyncedHash = hash || "";
  if (chrome.storage?.session) {
    try {
      await chrome.storage.session.set({ lastSyncedHash });
    } catch (_error) {
      // Session storage may be unavailable in restricted contexts.
    }
  }
}

async function loadSettings() {
  const stored = await chrome.storage.local.get(DEFAULT_SETTINGS);
  settings = {
    paused: Boolean(stored.paused),
    mode: stored.mode === "onFocus" ? "onFocus" : "continuous",
    trustedOrigins: sanitizeTrustedOrigins(stored.trustedOrigins),
  };
  if (chrome.storage?.session) {
    try {
      const session = await chrome.storage.session.get({ lastSyncedHash: "" });
      if (typeof session.lastSyncedHash === "string" && session.lastSyncedHash.length > 0) {
        lastSyncedHash = session.lastSyncedHash;
      }
    } catch (_error) {
      // Ignore session restore errors.
    }
  }
  await updateBadge();
}

const stateReady = loadSettings();

async function updateBadge() {
  if (settings.paused) {
    await chrome.action.setBadgeText({ text: "OFF" });
    await chrome.action.setBadgeBackgroundColor({ color: "#7d363d" });
    return;
  }
  const activeTrusted = trustedPorts().length;
  if (activeTrusted > 0) {
    await chrome.action.setBadgeText({ text: "ON" });
    await chrome.action.setBadgeBackgroundColor({ color: "#2d6b58" });
  } else if (connectedPorts.size > 0) {
    await chrome.action.setBadgeText({ text: "?" });
    await chrome.action.setBadgeBackgroundColor({ color: "#9a6f1f" });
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
  if (trustedPorts().length === 0 || settings.paused) {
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
    return false;
  }
  const normalized = normalizeClipboardText(text);
  const digest = hash || (await sha256Hex(normalized));
  await ensureOffscreenDocument();
  const response = await chrome.runtime.sendMessage({
    target: "offscreen",
    type: "WRITE_CLIPBOARD",
    text: normalized,
  });
  if (response && response.ok === false) {
    lastSyncSummary = `Editor -> Client blocked (${new Date().toLocaleTimeString()})`;
    return false;
  }
  await setLastSyncedHash(digest);
  lastSyncSummary = `Editor -> Client (${new Date().toLocaleTimeString()})`;
  return true;
}

async function pollOsClipboardOnce() {
  if (settings.paused || trustedPorts().length === 0) {
    return;
  }
  await ensureOffscreenDocument();
  await chrome.runtime.sendMessage({
    target: "offscreen",
    type: "READ_CLIPBOARD_ONCE",
  });
}

function sendToDistinctOrigins(message, excludeOrigin = null) {
  const sentOrigins = new Set();
  for (const port of trustedPorts()) {
    const origin = portOrigin(port);
    if (!origin || (excludeOrigin !== null && origin === excludeOrigin)) {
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

async function forwardClientClipboardToEditors(text, hash) {
  if (settings.paused || !text || trustedPorts().length === 0) {
    return;
  }
  if (hash === lastSyncedHash) {
    return;
  }
  await setLastSyncedHash(hash);
  lastSyncSummary = `Client -> Editor (${new Date().toLocaleTimeString()})`;
  // Send to one active trusted tab per distinct editor origin.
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
  stateReady.then(() => {
    try {
      port.postMessage({
        type: "TRUST_STATE",
        trusted: isOriginTrusted(portOrigin(port)),
      });
    } catch (_error) {
      connectedPorts.delete(port);
    }
    updateBadge();
    configureOffscreenPolling();
  });

  port.onMessage.addListener(async (message) => {
    await stateReady;
    if (!message || typeof message.type !== "string") {
      return;
    }
    const senderOrigin = portOrigin(port);
    if (!isOriginTrusted(senderOrigin)) {
      return;
    }
    if (message.type === "EDITOR_CLIPBOARD_UPDATE") {
      const normalized = normalizeClipboardText(message.text);
      if (!normalized || settings.paused) {
        return;
      }
      const digest = await sha256Hex(normalized);
      if (digest === lastSyncedHash) {
        return;
      }
      await writeToOsClipboard(normalized, digest);
      // Relay to any other connected trusted editor instances (distinct origins).
      sendToDistinctOrigins(
        {
          type: "CLIENT_CLIPBOARD_UPDATE",
          text: normalized,
          hash: digest,
        },
        senderOrigin,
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
      await stateReady;
      const normalized = normalizeClipboardText(message.text);
      if (!normalized) {
        return;
      }
      const hash = await sha256Hex(normalized);
      await forwardClientClipboardToEditors(normalized, hash);
    })();
    return false;
  }
  if (message.type === "POPUP_GET_STATE") {
    (async () => {
      await stateReady;
      const connectedOrigins = Array.from(
        new Set(Array.from(connectedPorts).map(portOrigin).filter(Boolean)),
      ).sort();
      sendResponse({
        paused: settings.paused,
        mode: settings.mode,
        trustedOrigins: settings.trustedOrigins,
        connectedTabs: trustedPorts().length,
        untrustedTabs: connectedPorts.size - trustedPorts().length,
        connectedOrigins,
        lastSyncSummary,
      });
    })();
    return true;
  }
  if (message.type === "POPUP_UPDATE_SETTINGS") {
    (async () => {
      await stateReady;
      settings = {
        ...settings,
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
  if (message.type === "POPUP_SET_ORIGIN_TRUST") {
    (async () => {
      await stateReady;
      const origin = canonicalOrigin(message.origin);
      if (!origin) {
        sendResponse({ ok: false });
        return;
      }
      const next = new Set(settings.trustedOrigins);
      if (message.trusted) {
        next.add(origin);
      } else {
        next.delete(origin);
      }
      settings = {
        ...settings,
        trustedOrigins: Array.from(next).sort(),
      };
      await chrome.storage.local.set(settings);
      notifyAllPortsTrustState();
      await updateBadge();
      await configureOffscreenPolling();
      if (message.trusted && !settings.paused) {
        await pollOsClipboardOnce();
      }
      sendResponse({ ok: true, trustedOrigins: settings.trustedOrigins });
    })();
    return true;
  }
  return false;
});
