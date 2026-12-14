#include "src/bridge/browser/browser_assets.h"

namespace moe::bridge {

std::string browser_ledger_js() {
  return R"JS(
  function createLedgerController({
    workspaceBodyElement,
    getActiveTray,
    getRepositories,
    getRepositoryNicknames,
    getTrays,
    sendLedgerAction,
    armPendingDesktopClaim,
    fitAndSendSize,
    focusActiveTerminal,
  }) {
    const ledgerSidePane = document.getElementById("ledger-side-pane");
    const ledgerToggleButton = document.getElementById("ledger-toggle");
    const ledgerSummary = document.getElementById("ledger-summary");
    const ledgerOpenPickerButton = document.getElementById("ledger-open-picker");
    const ledgerAddToggleButton = document.getElementById("ledger-add-toggle");
    const ledgerRefreshButton = document.getElementById("ledger-refresh");
    const ledgerCloseButton = document.getElementById("ledger-close");
    const ledgerNotice = document.getElementById("ledger-notice");
    const ledgerForm = document.getElementById("ledger-form");
    const ledgerFormTitle = document.getElementById("ledger-form-title");
    const ledgerFormDetails = document.getElementById("ledger-form-details");
    const ledgerFormRepo = document.getElementById("ledger-form-repo");
    const ledgerFormBranch = document.getElementById("ledger-form-branch");
    const ledgerFormTags = document.getElementById("ledger-form-tags");
    const ledgerFormCancel = document.getElementById("ledger-form-cancel");
    const ledgerFormSubmit = document.getElementById("ledger-form-submit");
    const ledgerStatusTabs = document.getElementById("ledger-status-tabs");
    const ledgerSearchInput = document.getElementById("ledger-search-input");
    const ledgerRepoScopeButton = document.getElementById("ledger-repo-scope");
    const ledgerList = document.getElementById("ledger-list");

    const dispatchDialog = document.getElementById("ledger-dispatch-dialog");
    const dispatchItemLabel = document.getElementById("ledger-dispatch-item-label");
    const dispatchModesEl = document.getElementById("ledger-dispatch-modes");
    const dispatchDiscussionNote = document.getElementById("ledger-dispatch-discussion-note");
    const dispatchProviderSection = document.getElementById("ledger-dispatch-provider-section");
    const dispatchProvidersEl = document.getElementById("ledger-dispatch-providers");
    const dispatchTrayModesEl = document.getElementById("ledger-dispatch-tray-modes");
    const dispatchNewTrayFields = document.getElementById("ledger-dispatch-new-tray-fields");
    const dispatchExistingTrayFields =
      document.getElementById("ledger-dispatch-existing-tray-fields");
    const dispatchRepoSelect = document.getElementById("ledger-dispatch-repo");
    const dispatchBranchInput = document.getElementById("ledger-dispatch-branch");
    const dispatchTraySelect = document.getElementById("ledger-dispatch-tray-select");
    const dispatchPromptInput = document.getElementById("ledger-dispatch-prompt");
    const dispatchCancelButton = document.getElementById("ledger-dispatch-cancel");
    const dispatchLaunchButton = document.getElementById("ledger-dispatch-launch");

    let ledgerStatus = null;
    let ledgerWasOpen = false;
    let items = [];
    let statusFilter = "open";
    let repoScopeCurrent = false;
    let searchQuery = "";
    let editingItemId = null;
    let highlightedItemId = null;
    let pendingDispatchItemId = null;
    let dispatchState = {
      itemId: "",
      mode: "single",
      provider: "codex",
      trayMode: "new",
    };

    function repoBaseName(repoPath) {
      const parts = String(repoPath || "").split("/").filter(Boolean);
      return parts.length > 0 ? parts[parts.length - 1] : String(repoPath || "");
    }

    function repoDisplayName(repoPath) {
      const nicknames = typeof getRepositoryNicknames === "function"
        ? (getRepositoryNicknames() || {})
        : {};
      const nick = repoPath && typeof nicknames[repoPath] === "string"
        ? nicknames[repoPath].trim()
        : "";
      return nick || repoBaseName(repoPath);
    }

    function activeTrayRepoRoot() {
      const trayKey = getActiveTray()?.key || "";
      if (!trayKey.startsWith("worktree:")) {
        return "";
      }
      const activePath = trayKey.slice("worktree:".length);
      const repos = getRepositories() || [];
      for (const repo of repos) {
        if (activePath === repo || activePath.startsWith(`${repo}/`)) {
          return repo;
        }
      }
      return "";
    }

    function focusInLedgerPane() {
      const activeElement = document.activeElement;
      return activeElement !== null && ledgerSidePane !== null &&
        ledgerSidePane.contains(activeElement);
    }

    function isDialogOpen() {
      return Boolean(dispatchDialog && dispatchDialog.open);
    }

    function isLedgerOpen() {
      return Boolean(ledgerStatus?.open);
    }

    function populateRepoSelect(selectEl, includeGlobalOption, preferredRepo) {
      if (!selectEl) {
        return;
      }
      const repos = Array.isArray(getRepositories()) ? getRepositories() : [];
      const current = preferredRepo !== undefined ? preferredRepo : selectEl.value;
      selectEl.replaceChildren();
      if (includeGlobalOption) {
        const globalOpt = document.createElement("option");
        globalOpt.value = "";
        globalOpt.textContent = "Global (any repository)";
        selectEl.append(globalOpt);
      }
      const seen = new Set();
      for (const repo of repos) {
        if (!repo || seen.has(repo)) {
          continue;
        }
        seen.add(repo);
        const opt = document.createElement("option");
        opt.value = repo;
        opt.textContent = `${repoDisplayName(repo)} (${repo})`;
        selectEl.append(opt);
      }
      if (current && !seen.has(current)) {
        const extra = document.createElement("option");
        extra.value = current;
        extra.textContent = `${repoDisplayName(current)} (${current})`;
        selectEl.append(extra);
      }
      if (current !== undefined && current !== null) {
        selectEl.value = current;
      } else if (!includeGlobalOption && repos.length > 0) {
        selectEl.value = activeTrayRepoRoot() || repos[0];
      }
    }

    function populateTraySelect(preferredTrayKey) {
      if (!dispatchTraySelect) {
        return;
      }
      const trays = (Array.isArray(getTrays()) ? getTrays() : [])
        .filter((tray) => tray && tray.available !== false);
      const activeKey = getActiveTray()?.key || "";
      const targetKey = preferredTrayKey || dispatchTraySelect.value || activeKey;
      dispatchTraySelect.replaceChildren();
      for (const tray of trays) {
        const opt = document.createElement("option");
        opt.value = tray.key;
        const suffix = tray.active ? " (active)" : (tray.live ? " (live)" : "");
        opt.textContent = `${tray.label || tray.key}${suffix}`;
        dispatchTraySelect.append(opt);
      }
      if (targetKey && trays.some((tray) => tray.key === targetKey)) {
        dispatchTraySelect.value = targetKey;
      } else if (trays.length > 0) {
        dispatchTraySelect.value = trays[0].key;
      }
    }

    function openForm(item = null) {
      if (!ledgerForm) {
        return;
      }
      editingItemId = item ? item.id : null;
      ledgerForm.hidden = false;
      ledgerFormTitle.value = item ? (item.title || "") : "";
      ledgerFormDetails.value = item ? (item.details || "") : "";
      ledgerFormBranch.value = item ? (item.suggestedBranch || "") : "";
      ledgerFormTags.value = item && Array.isArray(item.tags) ? item.tags.join(", ") : "";
      const defaultRepo = item ? (item.repositoryRoot || "") : activeTrayRepoRoot();
      populateRepoSelect(ledgerFormRepo, true, defaultRepo);
      ledgerFormSubmit.textContent = item ? `Update ${item.id}` : "Save Idea";
      ledgerAddToggleButton.textContent = "Hide";
      ledgerFormTitle.focus();
    }

    function closeForm() {
      if (!ledgerForm) {
        return;
      }
      editingItemId = null;
      ledgerForm.hidden = true;
      ledgerFormTitle.value = "";
      ledgerFormDetails.value = "";
      ledgerFormBranch.value = "";
      ledgerFormTags.value = "";
      ledgerAddToggleButton.textContent = "+ Idea";
    }

    function parseTagsInput(raw) {
      return String(raw || "")
        .split(",")
        .map((part) => part.trim())
        .filter(Boolean);
    }

    function syncDispatchDialogUi() {
      const isDiscussion = dispatchState.mode === "discussion";
      for (const pill of dispatchModesEl.querySelectorAll("button[data-mode]")) {
        pill.classList.toggle("active", pill.dataset.mode === dispatchState.mode);
      }
      if (dispatchDiscussionNote) {
        dispatchDiscussionNote.hidden = !isDiscussion;
      }
      if (dispatchProviderSection) {
        dispatchProviderSection.hidden = isDiscussion;
      }
      for (const pill of dispatchProvidersEl.querySelectorAll("button[data-provider]")) {
        pill.classList.toggle("active", pill.dataset.provider === dispatchState.provider);
      }
      const isNewTray = dispatchState.trayMode === "new";
      for (const pill of dispatchTrayModesEl.querySelectorAll("button[data-tray-mode]")) {
        pill.classList.toggle("active", pill.dataset.trayMode === dispatchState.trayMode);
      }
      if (dispatchNewTrayFields) {
        dispatchNewTrayFields.hidden = !isNewTray;
      }
      if (dispatchExistingTrayFields) {
        dispatchExistingTrayFields.hidden = isNewTray;
      }
      if (dispatchLaunchButton) {
        if (isDiscussion) {
          dispatchLaunchButton.textContent = "Start Discussion";
        } else if (isNewTray) {
          dispatchLaunchButton.textContent = "Create Tray & Launch";
        } else {
          dispatchLaunchButton.textContent = "Launch in Tray";
        }
      }
    }

    function openDispatchDialog(item) {
      if (!dispatchDialog || !item) {
        return;
      }
      const repos = Array.isArray(getRepositories()) ? getRepositories() : [];
      const defaultRepo = item.repositoryRoot || activeTrayRepoRoot() || repos[0] || "";
      const canCreateWorktree = Boolean(defaultRepo);
      dispatchState = {
        itemId: item.id,
        mode: "single",
        provider: item.dispatchedProvider || "codex",
        trayMode: canCreateWorktree ? "new" : "existing",
      };
      if (dispatchItemLabel) {
        dispatchItemLabel.textContent = `${item.id} \u00b7 ${item.title}`;
      }
      populateRepoSelect(dispatchRepoSelect, false, defaultRepo);
      if (dispatchBranchInput) {
        dispatchBranchInput.value = item.autoBranch || item.suggestedBranch || "";
      }
      populateTraySelect(item.linkedTrayKey || getActiveTray()?.key || "");
      if (dispatchPromptInput) {
        dispatchPromptInput.value = item.dispatchPrompt || item.title || "";
      }
      syncDispatchDialogUi();
      if (!dispatchDialog.open) {
        dispatchDialog.showModal();
      }
      if (dispatchState.trayMode === "new" && dispatchBranchInput && !dispatchBranchInput.value) {
        dispatchBranchInput.focus();
      } else if (dispatchPromptInput) {
        dispatchPromptInput.focus();
      }
    }

    function submitDispatchDialog() {
      if (!dispatchDialog || !dispatchDialog.open || !dispatchState.itemId) {
        return;
      }
      const isNewTray = dispatchState.trayMode === "new";
      const payload = {
        action: "dispatch",
        itemId: dispatchState.itemId,
        dispatchMode: dispatchState.mode,
        provider: dispatchState.provider,
        trayMode: dispatchState.trayMode,
        initialPrompt: dispatchPromptInput ? dispatchPromptInput.value : "",
        focus: true,
      };
      if (isNewTray) {
        payload.repositoryRoot = dispatchRepoSelect ? dispatchRepoSelect.value.trim() : "";
        payload.branch = dispatchBranchInput ? dispatchBranchInput.value.trim() : "";
      } else {
        payload.targetTrayKey = dispatchTraySelect ? dispatchTraySelect.value.trim() : "";
      }
      armPendingDesktopClaim();
      sendLedgerAction(payload);
      dispatchDialog.close();
      focusActiveTerminal();
    }

    function filteredItems() {
      const query = searchQuery.trim().toLowerCase();
      const activeRepo = repoScopeCurrent ? activeTrayRepoRoot() : "";
      return items.filter((item) => {
        if (statusFilter !== "all" && item.status !== statusFilter) {
          return false;
        }
        if (repoScopeCurrent && activeRepo && item.repositoryRoot !== activeRepo) {
          return false;
        }
        if (!query) {
          return true;
        }
        const tagsText = Array.isArray(item.tags) ? item.tags.join(" ") : "";
        const haystack = [
          item.id,
          item.title,
          item.details,
          item.createdBy,
          item.repositoryRoot,
          item.repositoryRoot ? repoDisplayName(item.repositoryRoot) : "",
          item.suggestedBranch,
          tagsText,
        ].join(" ").toLowerCase();
        return haystack.includes(query);
      });
    }

    function renderList() {
      if (!ledgerList) {
        return;
      }
      if (ledgerRepoScopeButton) {
        const activeRepo = activeTrayRepoRoot();
        ledgerRepoScopeButton.classList.toggle("active", repoScopeCurrent);
        ledgerRepoScopeButton.setAttribute("aria-pressed", String(repoScopeCurrent));
        ledgerRepoScopeButton.textContent = repoScopeCurrent
          ? (activeRepo ? repoDisplayName(activeRepo) : "This Repo")
          : "All Repos";
      }
      for (const btn of ledgerStatusTabs.querySelectorAll("button[data-status]")) {
        btn.classList.toggle("active", btn.dataset.status === statusFilter);
      }

      const visible = filteredItems();
      ledgerList.replaceChildren();
      if (visible.length === 0) {
        const empty = document.createElement("div");
        empty.className = "ledger-empty";
        empty.textContent = items.length === 0
          ? "No ideas logged yet. Click + Idea or run `moe ledger add \"...\"` from any agent or shell."
          : "No ledger items match the current filter.";
        ledgerList.append(empty);
        return;
      }

      for (const item of visible) {
        const card = document.createElement("div");
        card.className = `ledger-card ledger-status-${item.status}`;
        if (highlightedItemId && item.id === highlightedItemId) {
          card.classList.add("ledger-card-highlighted");
        }
        card.setAttribute("role", "listitem");
        card.dataset.ledgerId = item.id;

        const top = document.createElement("div");
        top.className = "ledger-card-top";
        const badges = document.createElement("div");
        badges.className = "ledger-card-badges";

        const idBadge = document.createElement("span");
        idBadge.className = "ledger-id-badge";
        idBadge.textContent = item.id;
        badges.append(idBadge);

        const statusBadge = document.createElement("span");
        statusBadge.className = "ledger-status-badge";
        statusBadge.textContent = item.statusLabel || item.status;
        badges.append(statusBadge);

        if (item.createdBy) {
          const authorBadge = document.createElement("span");
          authorBadge.className = "ledger-author-badge";
          authorBadge.textContent = item.createdBy;
          badges.append(authorBadge);
        }

        if (item.repositoryRoot) {
          const repoBadge = document.createElement("span");
          repoBadge.className = "ledger-repo-badge";
          repoBadge.textContent = repoDisplayName(item.repositoryRoot);
          repoBadge.title = item.repositoryRoot;
          badges.append(repoBadge);
        }

        top.append(badges);
        card.append(top);

        const title = document.createElement("div");
        title.className = "ledger-card-title";
        title.textContent = item.title;
        card.append(title);

        if (item.details) {
          const details = document.createElement("div");
          details.className = "ledger-card-details";
          details.textContent = item.details;
          card.append(details);
        }

        if (Array.isArray(item.tags) && item.tags.length > 0) {
          const tagsRow = document.createElement("div");
          tagsRow.className = "ledger-card-tags";
          for (const tag of item.tags) {
            const tagEl = document.createElement("span");
            tagEl.className = "ledger-tag";
            tagEl.textContent = `#${tag}`;
            tagsRow.append(tagEl);
          }
          card.append(tagsRow);
        }

        if (item.linkedTrayKey || item.linkedSessionId) {
          const linkRow = document.createElement("div");
          linkRow.className = "ledger-card-link";
          const linkParts = [];
          if (item.dispatchedProvider) {
            linkParts.push(item.dispatchedProvider);
          }
          if (item.linkedTrayKey) {
            const trays = Array.isArray(getTrays()) ? getTrays() : [];
            const matchedTray = trays.find((tray) => tray && tray.key === item.linkedTrayKey);
            linkParts.push(
              (matchedTray && matchedTray.label)
                ? matchedTray.label
                : item.linkedTrayKey.replace(/^worktree:/, ""),
            );
          }
          const linkLabel = document.createElement("span");
          linkLabel.className = "ledger-card-link-text";
          linkLabel.textContent = linkParts.join(" \u00b7 ");
          linkLabel.title = item.linkedTrayKey
            ? item.linkedTrayKey.replace(/^worktree:/, "")
            : linkLabel.textContent;
          linkRow.append(linkLabel);

          const jumpBtn = document.createElement("button");
          jumpBtn.type = "button";
          jumpBtn.className = "ledger-action-btn";
          jumpBtn.textContent = "Jump";
          jumpBtn.addEventListener("click", (event) => {
            event.stopPropagation();
            armPendingDesktopClaim();
            sendLedgerAction({ action: "jump", itemId: item.id });
            focusActiveTerminal();
          });
          linkRow.append(jumpBtn);
          card.append(linkRow);
        }

        const actions = document.createElement("div");
        actions.className = "ledger-card-actions";

        const sendBtn = document.createElement("button");
        sendBtn.type = "button";
        sendBtn.className = "ledger-action-btn ledger-action-primary";
        sendBtn.textContent = "Send to Agent";
        sendBtn.addEventListener("click", (event) => {
          event.stopPropagation();
          openDispatchDialog(item);
        });
        actions.append(sendBtn);

        const editBtn = document.createElement("button");
        editBtn.type = "button";
        editBtn.className = "ledger-action-btn";
        editBtn.textContent = "Edit";
        editBtn.addEventListener("click", (event) => {
          event.stopPropagation();
          openForm(item);
        });
        actions.append(editBtn);

        const nextStatus = (item.status === "done" || item.status === "archived") ? "open" : "done";
        const toggleDoneBtn = document.createElement("button");
        toggleDoneBtn.type = "button";
        toggleDoneBtn.className = "ledger-action-btn";
        toggleDoneBtn.textContent = nextStatus === "done" ? "Done" : "Reopen";
        toggleDoneBtn.addEventListener("click", (event) => {
          event.stopPropagation();
          sendLedgerAction({ action: "setStatus", itemId: item.id, status: nextStatus });
        });
        actions.append(toggleDoneBtn);

        if (item.status !== "archived") {
          const archiveBtn = document.createElement("button");
          archiveBtn.type = "button";
          archiveBtn.className = "ledger-action-btn";
          archiveBtn.textContent = "Archive";
          archiveBtn.addEventListener("click", (event) => {
            event.stopPropagation();
            sendLedgerAction({ action: "setStatus", itemId: item.id, status: "archived" });
          });
          actions.append(archiveBtn);
        } else {
          const deleteBtn = document.createElement("button");
          deleteBtn.type = "button";
          deleteBtn.className = "ledger-action-btn ledger-action-danger";
          deleteBtn.textContent = "Delete";
          deleteBtn.addEventListener("click", (event) => {
            event.stopPropagation();
            sendLedgerAction({ action: "delete", itemId: item.id });
          });
          actions.append(deleteBtn);
        }

        card.append(actions);
        ledgerList.append(card);
      }
    }

    function applyLedgerStatus(status) {
      ledgerStatus = status || null;
      const isOpen = Boolean(ledgerStatus?.open);
      workspaceBodyElement.classList.toggle("ledger-side-pane-open", isOpen);
      if (ledgerSidePane) {
        ledgerSidePane.setAttribute("aria-hidden", String(!isOpen));
      }
      const counts = ledgerStatus?.counts || { open: 0, inProgress: 0, done: 0, archived: 0 };
      const pendingCount = (counts.open || 0) + (counts.inProgress || 0);
      if (ledgerSummary) {
        ledgerSummary.textContent = `O:${counts.open || 0} A:${counts.inProgress || 0} D:${counts.done || 0}`;
      }
      if (ledgerToggleButton) {
        ledgerToggleButton.textContent = pendingCount > 0 ? `Ledger (${pendingCount})` : "Ledger";
        ledgerToggleButton.setAttribute("aria-expanded", String(isOpen));
        ledgerToggleButton.classList.toggle("has-items", pendingCount > 0);
      }
      if (ledgerNotice) {
        if (ledgerStatus?.notice) {
          ledgerNotice.textContent = ledgerStatus.notice;
          ledgerNotice.hidden = false;
        } else {
          ledgerNotice.hidden = true;
        }
      }
      if (isOpen !== ledgerWasOpen) {
        ledgerWasOpen = isOpen;
        requestAnimationFrame(() => {
          fitAndSendSize();
        });
      }
      if (isOpen) {
        renderList();
      }
    }

    function revealItem(itemId) {
      if (!itemId) {
        return;
      }
      highlightedItemId = itemId;
      statusFilter = "all";
      repoScopeCurrent = false;
      if (!isLedgerOpen()) {
        sendLedgerAction({ action: "open" });
      }
      renderList();
      requestAnimationFrame(() => {
        const el = ledgerList?.querySelector(`[data-ledger-id="${CSS.escape(itemId)}"]`);
        if (el) {
          el.scrollIntoView({ block: "nearest" });
        }
      });
    }

    if (ledgerToggleButton) {
      ledgerToggleButton.addEventListener("click", () => {
        sendLedgerAction({ action: "toggle" });
        focusActiveTerminal();
      });
    }
    if (ledgerOpenPickerButton) {
      ledgerOpenPickerButton.addEventListener("click", () => {
        sendLedgerAction({ action: "togglePicker" });
        focusActiveTerminal();
      });
    }
    if (ledgerCloseButton) {
      ledgerCloseButton.addEventListener("click", () => {
        sendLedgerAction({ action: "close" });
        focusActiveTerminal();
      });
    }
    if (ledgerRefreshButton) {
      ledgerRefreshButton.addEventListener("click", () => {
        sendLedgerAction({ action: "refresh" });
      });
    }
    if (ledgerAddToggleButton) {
      ledgerAddToggleButton.addEventListener("click", () => {
        if (ledgerForm && !ledgerForm.hidden) {
          closeForm();
        } else {
          openForm(null);
        }
      });
    }
    if (ledgerFormCancel) {
      ledgerFormCancel.addEventListener("click", closeForm);
    }
    if (ledgerForm) {
      ledgerForm.addEventListener("submit", (event) => {
        event.preventDefault();
        const title = ledgerFormTitle.value.trim();
        if (!title) {
          ledgerFormTitle.focus();
          return;
        }
        const payload = {
          action: editingItemId ? "update" : "add",
          title,
          details: ledgerFormDetails.value.trim(),
          repositoryRoot: ledgerFormRepo.value.trim(),
          suggestedBranch: ledgerFormBranch.value.trim(),
          tags: parseTagsInput(ledgerFormTags.value),
          createdBy: "user",
        };
        if (editingItemId) {
          payload.itemId = editingItemId;
        }
        sendLedgerAction(payload);
        closeForm();
      });
    }
    if (ledgerStatusTabs) {
      for (const btn of ledgerStatusTabs.querySelectorAll("button[data-status]")) {
        btn.addEventListener("click", () => {
          statusFilter = btn.dataset.status || "open";
          renderList();
        });
      }
    }
    if (ledgerSearchInput) {
      ledgerSearchInput.addEventListener("input", () => {
        searchQuery = ledgerSearchInput.value || "";
        renderList();
      });
    }
    if (ledgerRepoScopeButton) {
      ledgerRepoScopeButton.addEventListener("click", () => {
        repoScopeCurrent = !repoScopeCurrent;
        renderList();
      });
    }
    if (ledgerSidePane) {
      ledgerSidePane.addEventListener("keydown", (event) => {
        if (event.key === "Escape") {
          event.preventDefault();
          event.stopPropagation();
          if (ledgerForm && !ledgerForm.hidden) {
            closeForm();
          } else {
            focusActiveTerminal();
          }
        }
      });
    }

    if (dispatchModesEl) {
      for (const pill of dispatchModesEl.querySelectorAll("button[data-mode]")) {
        pill.addEventListener("click", () => {
          dispatchState.mode = pill.dataset.mode || "single";
          syncDispatchDialogUi();
        });
      }
    }
    if (dispatchProvidersEl) {
      for (const pill of dispatchProvidersEl.querySelectorAll("button[data-provider]")) {
        pill.addEventListener("click", () => {
          dispatchState.provider = pill.dataset.provider || "codex";
          syncDispatchDialogUi();
        });
      }
    }
    if (dispatchTrayModesEl) {
      for (const pill of dispatchTrayModesEl.querySelectorAll("button[data-tray-mode]")) {
        pill.addEventListener("click", () => {
          dispatchState.trayMode = pill.dataset.trayMode || "new";
          syncDispatchDialogUi();
        });
      }
    }
    if (dispatchCancelButton) {
      dispatchCancelButton.addEventListener("click", () => {
        if (dispatchDialog?.open) {
          dispatchDialog.close();
        }
      });
    }
    if (dispatchLaunchButton) {
      dispatchLaunchButton.addEventListener("click", submitDispatchDialog);
    }
    if (dispatchDialog) {
      dispatchDialog.addEventListener("close", () => {
        focusActiveTerminal();
      });
      dispatchDialog.addEventListener("keydown", (event) => {
        if ((event.ctrlKey || event.metaKey) && event.key === "Enter") {
          event.preventDefault();
          submitDispatchDialog();
        }
      });
    }

    window.addEventListener("moe-ui-event", (event) => {
      const detail = event.detail;
      if (!detail) {
        return;
      }
      if (detail.event === "openLedgerDispatch" && detail.itemId) {
        const target = items.find((item) => item.id === detail.itemId);
        if (target) {
          pendingDispatchItemId = null;
          openDispatchDialog(target);
        } else {
          pendingDispatchItemId = detail.itemId;
          sendLedgerAction({ action: "refresh" });
        }
        return;
      }
      if (detail.event !== "ledgerSnapshot") {
        return;
      }
      items = Array.isArray(detail.items) ? detail.items : [];
      renderList();
      if (pendingDispatchItemId) {
        const target = items.find((item) => item.id === pendingDispatchItemId);
        if (target) {
          pendingDispatchItemId = null;
          openDispatchDialog(target);
        }
      }
    });

    return {
      applyLedgerStatus,
      focusInLedgerPane,
      isDialogOpen,
      isLedgerOpen,
      revealItem,
    };
  }
)JS";
}

}  // namespace moe::bridge
