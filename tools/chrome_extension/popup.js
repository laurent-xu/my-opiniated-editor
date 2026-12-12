const statusElement = document.getElementById("status");
const lastSyncElement = document.getElementById("last-sync");
const originCardElement = document.getElementById("origin-card");
const activeOriginElement = document.getElementById("active-origin");
const toggleTrustButton = document.getElementById("toggle-trust");
const togglePauseButton = document.getElementById("toggle-pause");
const focusOnlyCheckbox = document.getElementById("focus-only");
const trustedListElement = document.getElementById("trusted-list");

let activeTabOrigin = null;
let currentState = {
  paused: false,
  mode: "continuous",
  trustedOrigins: [],
  connectedTabs: 0,
  untrustedTabs: 0,
  connectedOrigins: [],
  lastSyncSummary: "Idle",
};

function parseHttpOrigin(rawUrl) {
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

function setOriginTrust(origin, trusted) {
  chrome.runtime.sendMessage(
    {
      type: "POPUP_SET_ORIGIN_TRUST",
      origin,
      trusted: Boolean(trusted),
    },
    () => refresh(),
  );
}

function renderTrustedList() {
  trustedListElement.replaceChildren();
  const origins = Array.isArray(currentState.trustedOrigins)
    ? currentState.trustedOrigins
    : [];
  if (origins.length === 0) {
    const empty = document.createElement("div");
    empty.className = "meta";
    empty.textContent = "None yet. Open your editor tab and click Trust.";
    trustedListElement.append(empty);
    return;
  }
  for (const origin of origins) {
    const row = document.createElement("div");
    row.className = "trusted-row";
    const label = document.createElement("span");
    label.textContent = origin;
    const removeButton = document.createElement("button");
    removeButton.type = "button";
    removeButton.className = "revoke";
    removeButton.title = `Revoke ${origin}`;
    removeButton.textContent = "\u00d7";
    removeButton.addEventListener("click", () => setOriginTrust(origin, false));
    row.append(label, removeButton);
    trustedListElement.append(row);
  }
}

function render() {
  if (currentState.paused) {
    statusElement.textContent = "Paused";
    togglePauseButton.textContent = "Resume Sync";
    togglePauseButton.classList.add("paused");
  } else if (currentState.connectedTabs > 0) {
    statusElement.textContent = `Connected (${currentState.connectedTabs} trusted tab${currentState.connectedTabs === 1 ? "" : "s"})`;
    togglePauseButton.textContent = "Pause Sync";
    togglePauseButton.classList.remove("paused");
  } else if (currentState.untrustedTabs > 0) {
    statusElement.textContent = "Editor tab detected (origin not trusted yet)";
    togglePauseButton.textContent = "Pause Sync";
    togglePauseButton.classList.remove("paused");
  } else {
    statusElement.textContent = "No trusted editor tab open";
    togglePauseButton.textContent = "Pause Sync";
    togglePauseButton.classList.remove("paused");
  }
  lastSyncElement.textContent = `Last sync: ${currentState.lastSyncSummary}`;
  focusOnlyCheckbox.checked = currentState.mode === "onFocus";

  const candidateOrigin = activeTabOrigin ||
    (currentState.connectedOrigins && currentState.connectedOrigins[0]) ||
    null;
  if (candidateOrigin) {
    const trusted = Array.isArray(currentState.trustedOrigins) &&
      currentState.trustedOrigins.includes(candidateOrigin);
    originCardElement.hidden = false;
    activeOriginElement.textContent = candidateOrigin;
    toggleTrustButton.textContent = trusted
      ? "Revoke This Origin"
      : "Trust This Origin";
    toggleTrustButton.className = trusted ? "revoke" : "trust";
    toggleTrustButton.dataset.origin = candidateOrigin;
    toggleTrustButton.dataset.trusted = String(trusted);
  } else {
    originCardElement.hidden = true;
  }

  renderTrustedList();
}

function pushSettings() {
  chrome.runtime.sendMessage(
    {
      type: "POPUP_UPDATE_SETTINGS",
      paused: currentState.paused,
      mode: currentState.mode,
    },
    () => refresh(),
  );
}

function refresh() {
  chrome.runtime.sendMessage({ type: "POPUP_GET_STATE" }, (response) => {
    if (response) {
      currentState = response;
      render();
    }
  });
}

toggleTrustButton.addEventListener("click", () => {
  const origin = toggleTrustButton.dataset.origin;
  const currentlyTrusted = toggleTrustButton.dataset.trusted === "true";
  if (origin) {
    setOriginTrust(origin, !currentlyTrusted);
  }
});

togglePauseButton.addEventListener("click", () => {
  currentState.paused = !currentState.paused;
  pushSettings();
});

focusOnlyCheckbox.addEventListener("change", () => {
  currentState.mode = focusOnlyCheckbox.checked ? "onFocus" : "continuous";
  pushSettings();
});

if (chrome.tabs && chrome.tabs.query) {
  chrome.tabs.query({ active: true, currentWindow: true }, (tabs) => {
    activeTabOrigin = tabs && tabs[0] ? parseHttpOrigin(tabs[0].url) : null;
    refresh();
  });
} else {
  refresh();
}
