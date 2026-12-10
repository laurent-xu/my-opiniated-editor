const POLL_INTERVAL_MS = 500;
const buffer = document.getElementById("clipboard-buffer");
let pollTimer = null;
let lastObservedText = "";

function normalizeText(text) {
  return typeof text === "string" ? text.replace(/\r\n/g, "\n") : "";
}

function readClipboardText() {
  buffer.value = "";
  buffer.focus();
  buffer.select();
  const ok = document.execCommand("paste");
  if (!ok) {
    return "";
  }
  return normalizeText(buffer.value || "");
}

function writeClipboardText(text) {
  const normalized = normalizeText(text);
  lastObservedText = normalized;
  buffer.value = normalized;
  buffer.focus();
  buffer.select();
  document.execCommand("copy");
}

function checkClipboard() {
  const text = readClipboardText();
  if (text.length > 0 && text !== lastObservedText) {
    lastObservedText = text;
    chrome.runtime.sendMessage({
      type: "OFFSCREEN_CLIPBOARD_OBSERVED",
      text,
    });
  }
}

function setPolling(enabled) {
  if (pollTimer !== null) {
    clearInterval(pollTimer);
    pollTimer = null;
  }
  if (enabled) {
    checkClipboard();
    pollTimer = setInterval(checkClipboard, POLL_INTERVAL_MS);
  }
}

chrome.runtime.onMessage.addListener((message) => {
  if (!message || message.target !== "offscreen") {
    return;
  }
  if (message.type === "WRITE_CLIPBOARD" && typeof message.text === "string") {
    writeClipboardText(message.text);
  } else if (message.type === "SET_POLLING") {
    setPolling(Boolean(message.enabled));
  } else if (message.type === "READ_CLIPBOARD_ONCE") {
    checkClipboard();
  }
});
