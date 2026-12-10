#include "src/bridge/browser/browser_assets.h"

namespace moe::bridge {

std::string browser_side_panels_js() {
  return R"JS(
  function createSidePanelsController({
    workspaceBodyElement,
    isEscapeHeld,
    getActiveTray,
    sendFileSearchAction,
    sendAgentAction,
    fitAndSendSize,
    focusActiveTerminal,
  }) {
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

    let fileSearchStatus = null;
    let fileSearchWasOpen = false;
    let fileSearchItems = [];
    let fileSearchTotalMatches = 0;
    let fileSearchTruncated = false;
    let fileSearchSelectedIndex = 0;
    let fileSearchDebounceTimer = null;
    let composerState = {
      mode: "newAgent",
      sessionId: "",
      provider: "codex",
      targetTrayKey: "",
      targetTrayLabel: "",
      paneId: "",
    };

    function focusInFileSearchPane() {
      const activeElement = document.activeElement;
      return activeElement !== null && fileSearchSidePane.contains(activeElement);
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

    function copyPathForSearchItem(item) {
      if (fileSearchStatus?.folderOverridden && item.absolutePath) {
        return item.absolutePath;
      }
      return item.relativePath;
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

    function applyFileSearchStatus(status) {
      fileSearchStatus = status || null;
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
      if (isEscapeHeld()) {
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
      const activeTray = getActiveTray();
      composerState = {
        mode: mode === "existingSession" ? "existingSession" : "newAgent",
        sessionId: sessionId || "",
        provider: provider || "codex",
        targetTrayKey: trayKey || activeTray.key,
        targetTrayLabel: trayLabel || activeTray.label,
        paneId: paneId || "",
      };
      const isExisting = composerState.mode === "existingSession";
      setComposerProvider(composerState.provider);
      agentComposerProviders.hidden = isExisting;
      agentComposerPasteOnly.hidden = !isExisting;
      agentComposerSend.textContent = isExisting ? "Send to Session" : "Send to Agent";
      agentComposerTarget.textContent = isExisting
        ? `to existing ${providerLabel || composerState.provider} (${composerState.targetTrayLabel}${composerState.paneId ? ` \u00b7 pane ${composerState.paneId}` : ""})`
        : `in ${composerState.targetTrayLabel}`;
      agentComposerHint.innerHTML = isExisting
        ? "<kbd>Ctrl+Enter</kbd> paste &amp; send &middot; <kbd>Ctrl+Shift+Enter</kbd> paste only &middot; <kbd>Esc</kbd> cancel"
        : "<kbd>Ctrl+Enter</kbd> send &middot; <kbd>Alt+1/2/3</kbd> provider &middot; <kbd>Esc</kbd> cancel";
      const metaParts = [];
      if (sourceLabel) {
        metaParts.push(`Quoted from ${sourceLabel}`);
      }
      if (isExisting && resuming) {
        metaParts.push("Session is resuming \u2014 wait until ready before Send, or use Paste Only");
      }
      agentComposerMeta.textContent = metaParts.join(" \u00b7 ");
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

    return {
      isComposerOpen: () => Boolean(agentPromptComposer.open),
      isFileSearchOpen: () => Boolean(fileSearchStatus?.open),
      focusInFileSearchPane,
      focusFileSearchInput: () => {
        fileSearchFileInput.focus();
        fileSearchFileInput.select();
      },
      applyFileSearchStatus,
      selectedFileSearchCopyPath: () => {
        const item = selectedFileSearchItem();
        return item ? copyPathForSearchItem(item) : null;
      },
      openPromptComposer,
    };
  }
)JS";
}

}  // namespace moe::bridge
