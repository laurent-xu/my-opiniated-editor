const statusElement = document.getElementById("status");
const lastSyncElement = document.getElementById("last-sync");
const togglePauseButton = document.getElementById("toggle-pause");
const focusOnlyCheckbox = document.getElementById("focus-only");

let currentState = {
  paused: false,
  mode: "continuous",
  connectedTabs: 0,
  lastSyncSummary: "Idle",
};

function render() {
  if (currentState.paused) {
    statusElement.textContent = "Paused";
    togglePauseButton.textContent = "Resume Sync";
    togglePauseButton.classList.add("paused");
  } else if (currentState.connectedTabs > 0) {
    statusElement.textContent = `Connected (${currentState.connectedTabs} editor tab${currentState.connectedTabs === 1 ? "" : "s"})`;
    togglePauseButton.textContent = "Pause Sync";
    togglePauseButton.classList.remove("paused");
  } else {
    statusElement.textContent = "No editor tab open";
    togglePauseButton.textContent = "Pause Sync";
    togglePauseButton.classList.remove("paused");
  }
  lastSyncElement.textContent = `Last sync: ${currentState.lastSyncSummary}`;
  focusOnlyCheckbox.checked = currentState.mode === "onFocus";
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

togglePauseButton.addEventListener("click", () => {
  currentState.paused = !currentState.paused;
  pushSettings();
});

focusOnlyCheckbox.addEventListener("change", () => {
  currentState.mode = focusOnlyCheckbox.checked ? "onFocus" : "continuous";
  pushSettings();
});

refresh();
