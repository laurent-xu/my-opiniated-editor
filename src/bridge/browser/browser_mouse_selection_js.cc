#include "src/bridge/browser/browser_assets.h"

namespace moe::bridge {

std::string browser_mouse_selection_js() {
  return R"JS(
  function createPaneMouseSelectionController({
    paneRootElement,
    paneTerminals,
    getFocusedPaneRecord,
    canInteractWithPanes,
    paneTextSelection,
    sendClipboardAction,
    sendPaneFocus,
    focusActiveTerminal,
  }) {
    const toolbarElement = document.getElementById("pane-selection-toolbar");
    const copyButton = document.getElementById("pane-selection-copy-btn");
    const contextMenuElement = document.getElementById("pane-context-menu");
    const contextCopyButton = document.getElementById("pane-context-copy");
    const contextCopyHint = document.getElementById("pane-context-copy-hint");
    const contextPasteButton = document.getElementById("pane-context-paste");
    const contextSelectAllButton = document.getElementById("pane-context-select-all");

    const DRAG_THRESHOLD_PX = 4;
    const LONG_PRESS_MS = 340;
    const LONG_PRESS_MOVE_LIMIT_PX = 8;
    const AUTO_SCROLL_INTERVAL_MS = 60;
    const COPIED_FEEDBACK_MS = 850;
    const WORD_SEPARATOR_RE = /[\s()[\]{}"'`,;<>]/;
    const isApplePlatform = /Mac|iPhone|iPad|iPod/i.test(
      navigator.platform || navigator.userAgent || "",
    );
    if (contextCopyHint) {
      contextCopyHint.textContent = isApplePlatform ? "Cmd+C" : "Ctrl+C";
    }

    const bypassedMouseEvents = new WeakSet();
    let selectedPaneRecord = null;
    let toolbarRecord = null;
    let contextMenuRecord = null;
    let copiedFeedbackTimer = null;
    let internalClipboardCopy = false;
    let nativeDragRecord = null;
    let suppressRightMouseUp = false;
    let trackedDrag = null;
    let touchDrag = null;

    function isPaneScreenHit(record, event) {
      const screen = record.element.querySelector(".xterm-screen");
      if (!screen) {
        return false;
      }
      if (event.target && typeof event.target.closest === "function" &&
          event.target.closest(".scrollbar, .slider")) {
        return false;
      }
      if (screen.contains(event.target)) {
        return true;
      }
      const rect = screen.getBoundingClientRect();
      const x = typeof event.clientX === "number" ? event.clientX : -1;
      const y = typeof event.clientY === "number" ? event.clientY : -1;
      return x >= rect.left && x <= rect.right && y >= rect.top && y <= rect.bottom;
    }

    function isMouseTrackingEnabled(terminal) {
      return Boolean(
        terminal && terminal.modes && terminal.modes.mouseTrackingMode &&
        terminal.modes.mouseTrackingMode !== "none",
      );
    }

    function recordIsVisible(record) {
      return Boolean(
        record && record.terminal && paneRootElement && paneRootElement.contains(record.element),
      );
    }

    function clearOtherPaneSelections(keepRecord = null) {
      for (const record of paneTerminals.values()) {
        if (record !== keepRecord && record.terminal && record.terminal.hasSelection()) {
          record.terminal.clearSelection();
        }
      }
    }

    function writeTextToBrowserClipboard(text) {
      if (typeof text !== "string" || text.length === 0) {
        return;
      }
      const fallbackCopy = () => {
        const helper = document.createElement("textarea");
        helper.value = text;
        helper.setAttribute("readonly", "");
        helper.style.position = "fixed";
        helper.style.top = "-9999px";
        helper.style.left = "-9999px";
        helper.style.opacity = "0";
        document.body.append(helper);
        const prevFocus = document.activeElement;
        helper.focus({ preventScroll: true });
        helper.select();
        internalClipboardCopy = true;
        try {
          document.execCommand("copy");
        } catch (error) {
          // Ignore if browser blocks execCommand.
        } finally {
          internalClipboardCopy = false;
          helper.remove();
          if (prevFocus && typeof prevFocus.focus === "function" && document.contains(prevFocus)) {
            prevFocus.focus({ preventScroll: true });
          }
        }
      };
      if (navigator.clipboard && typeof navigator.clipboard.writeText === "function") {
        navigator.clipboard.writeText(text).catch(() => {
          fallbackCopy();
        });
        return;
      }
      fallbackCopy();
    }

    function clearCopiedFeedbackTimer() {
      if (copiedFeedbackTimer !== null) {
        clearTimeout(copiedFeedbackTimer);
        copiedFeedbackTimer = null;
      }
    }

    function resetCopyButtonLabel() {
      if (copyButton) {
        copyButton.textContent = "Copy";
        copyButton.classList.remove("copied");
      }
    }

    function hideToolbar() {
      clearCopiedFeedbackTimer();
      toolbarRecord = null;
      resetCopyButtonLabel();
      if (toolbarElement) {
        toolbarElement.hidden = true;
      }
    }

    function closeContextMenu() {
      contextMenuRecord = null;
      if (contextMenuElement) {
        contextMenuElement.hidden = true;
      }
    }

    function hideOverlays() {
      hideToolbar();
      closeContextMenu();
    }

    function positionElementInViewport(element, x, y, preferAbove = false) {
      element.style.left = "0px";
      element.style.top = "0px";
      element.hidden = false;
      const rect = element.getBoundingClientRect();
      const margin = 8;
      const maxLeft = Math.max(margin, window.innerWidth - rect.width - margin);
      const maxTop = Math.max(margin, window.innerHeight - rect.height - 30);
      let left = preferAbove ? x - rect.width / 2 : x;
      let top = preferAbove ? y - rect.height - 10 : y;
      if (preferAbove && top < margin) {
        top = y + 12;
      }
      left = Math.max(margin, Math.min(maxLeft, Math.round(left)));
      top = Math.max(margin, Math.min(maxTop, Math.round(top)));
      element.style.left = `${left}px`;
      element.style.top = `${top}px`;
    }

    function showToolbarNear(record, clientX, clientY) {
      if (!toolbarElement || !copyButton || !recordIsVisible(record) ||
          !record.terminal.hasSelection() || !(record.terminal.getSelection() || "").length) {
        hideToolbar();
        return;
      }
      closeContextMenu();
      clearCopiedFeedbackTimer();
      resetCopyButtonLabel();
      toolbarRecord = record;
      positionElementInViewport(toolbarElement, clientX, clientY, true);
    }

    function showToolbarForRecord(record) {
      if (!recordIsVisible(record)) {
        return;
      }
      const rect = record.element.getBoundingClientRect();
      showToolbarNear(record, rect.right - 44, rect.top + 42);
    }

    function findActiveMouseSelectionRecord(preferredRecord = null) {
      if (!canInteractWithPanes()) {
        return null;
      }
      const candidates = [preferredRecord, getFocusedPaneRecord(), selectedPaneRecord];
      for (const candidate of candidates) {
        if (recordIsVisible(candidate) && candidate.terminal.hasSelection()) {
          const text = candidate.terminal.getSelection() || "";
          if (text.length > 0) {
            return candidate;
          }
        }
      }
      for (const candidate of paneTerminals.values()) {
        if (recordIsVisible(candidate) && candidate.terminal.hasSelection()) {
          const text = candidate.terminal.getSelection() || "";
          if (text.length > 0) {
            selectedPaneRecord = candidate;
            return candidate;
          }
        }
      }
      return null;
    }

    function getSelectedText(preferredRecord = null) {
      const record = findActiveMouseSelectionRecord(preferredRecord);
      if (!record) {
        return "";
      }
      return record.terminal.getSelection() || "";
    }

    function clearSelection(preferredRecord = null) {
      const record = findActiveMouseSelectionRecord(preferredRecord);
      if (record && record.terminal) {
        record.terminal.clearSelection();
      }
      if (selectedPaneRecord === record) {
        selectedPaneRecord = null;
      }
      hideToolbar();
    }

    function currentSelectableText(preferredRecord = null) {
      if (paneTextSelection.isActive()) {
        if (paneTextSelection.hasSelection()) {
          return {
            text: paneTextSelection.extractText() || "",
            record: null,
            fromKeyboardMode: true,
          };
        }
        return { text: "", record: null, fromKeyboardMode: true };
      }
      const record = findActiveMouseSelectionRecord(preferredRecord);
      if (!record) {
        return { text: "", record: null, fromKeyboardMode: false };
      }
      return {
        text: record.terminal.getSelection() || "",
        record,
        fromKeyboardMode: false,
      };
    }

    function copySelectionText(text, { clearRecord = null, showCopiedFeedback = false } = {}) {
      if (typeof text !== "string" || text.length === 0) {
        return false;
      }
      writeTextToBrowserClipboard(text);
      sendClipboardAction({ action: "copy", text, source: "paneSelection" });
      if (clearRecord && clearRecord.terminal) {
        clearRecord.terminal.clearSelection();
        if (selectedPaneRecord === clearRecord) {
          selectedPaneRecord = null;
        }
      } else {
        const activeRecord = findActiveMouseSelectionRecord();
        if (activeRecord && activeRecord.terminal) {
          activeRecord.terminal.clearSelection();
        }
        selectedPaneRecord = null;
      }
      closeContextMenu();
      if (showCopiedFeedback && toolbarElement && copyButton && !toolbarElement.hidden) {
        clearCopiedFeedbackTimer();
        toolbarRecord = null;
        copyButton.textContent = "Copied";
        copyButton.classList.add("copied");
        copiedFeedbackTimer = setTimeout(() => {
          hideToolbar();
        }, COPIED_FEEDBACK_MS);
      } else {
        hideToolbar();
      }
      focusActiveTerminal();
      return true;
    }

    function clientPointToBufferBoundary(record, clientX, clientY) {
      const term = record.terminal;
      const screen = record.element.querySelector(".xterm-screen");
      if (!screen || term.cols <= 0 || term.rows <= 0) {
        return null;
      }
      const rect = screen.getBoundingClientRect();
      if (rect.width <= 0 || rect.height <= 0) {
        return null;
      }
      const cols = term.cols;
      const rows = term.rows;
      const cellWidth = rect.width / cols;
      const cellHeight = rect.height / rows;
      const rawRow = Math.floor((clientY - rect.top) / cellHeight);
      const clampedRow = Math.max(0, Math.min(rows - 1, rawRow));
      const buf = term.buffer.active;
      const maxLine = Math.max(0, buf.length - 1);
      const line = Math.max(0, Math.min(maxLine, buf.viewportY + clampedRow));
      let boundary;
      if (clientY < rect.top) {
        boundary = 0;
      } else if (clientY >= rect.bottom) {
        boundary = cols;
      } else {
        boundary = Math.max(0, Math.min(cols, Math.round((clientX - rect.left) / cellWidth)));
      }
      return { line, boundary };
    }

    function clientPointToBufferCell(record, clientX, clientY) {
      const term = record.terminal;
      const screen = record.element.querySelector(".xterm-screen");
      if (!screen || term.cols <= 0 || term.rows <= 0) {
        return null;
      }
      const rect = screen.getBoundingClientRect();
      if (rect.width <= 0 || rect.height <= 0) {
        return null;
      }
      const cols = term.cols;
      const rows = term.rows;
      const cellWidth = rect.width / cols;
      const cellHeight = rect.height / rows;
      const col = Math.max(0, Math.min(cols - 1, Math.floor((clientX - rect.left) / cellWidth)));
      const row = Math.max(0, Math.min(rows - 1, Math.floor((clientY - rect.top) / cellHeight)));
      const buf = term.buffer.active;
      const maxLine = Math.max(0, buf.length - 1);
      return { line: Math.max(0, Math.min(maxLine, buf.viewportY + row)), col };
    }

    function applyBufferBoundarySelection(term, anchor, focus) {
      if (!term || !anchor || !focus) {
        return;
      }
      let start = anchor;
      let end = focus;
      if (end.line < start.line || (end.line === start.line && end.boundary < start.boundary)) {
        start = focus;
        end = anchor;
      }
      const cols = Math.max(1, term.cols);
      let startLine = start.line;
      let startCol = start.boundary;
      if (startCol >= cols) {
        startLine += 1;
        startCol = 0;
      }
      const length = (end.line - startLine) * cols + (end.boundary - startCol);
      if (length <= 0) {
        term.clearSelection();
        return;
      }
      term.select(startCol, startLine, length);
    }

    function cellCharAt(lineObj, col) {
      if (!lineObj) {
        return " ";
      }
      if (typeof lineObj.getCell === "function") {
        const cell = lineObj.getCell(col);
        if (!cell) {
          return " ";
        }
        if (cell.getWidth() === 0 && col > 0) {
          const prev = lineObj.getCell(col - 1);
          return prev ? (prev.getChars() || " ") : " ";
        }
        return cell.getChars() || " ";
      }
      const text = lineObj.translateToString(false);
      return col < text.length ? text[col] : " ";
    }

    function selectWordAtCell(term, lineIndex, col) {
      const buf = term.buffer.active;
      const lineObj = buf.getLine(lineIndex);
      if (!lineObj) {
        return false;
      }
      const cols = Math.max(1, term.cols);
      let startCol = Math.max(0, Math.min(cols - 1, col));
      if (typeof lineObj.getCell === "function") {
        const clicked = lineObj.getCell(startCol);
        if (clicked && clicked.getWidth() === 0 && startCol > 0) {
          startCol -= 1;
        }
      }
      const clickedChar = cellCharAt(lineObj, startCol);
      if (WORD_SEPARATOR_RE.test(clickedChar)) {
        term.select(startCol, lineIndex, 1);
        return term.hasSelection();
      }
      let left = startCol;
      while (left > 0 && !WORD_SEPARATOR_RE.test(cellCharAt(lineObj, left - 1))) {
        left -= 1;
      }
      let right = startCol;
      while (right + 1 < cols && !WORD_SEPARATOR_RE.test(cellCharAt(lineObj, right + 1))) {
        right += 1;
      }
      term.select(left, lineIndex, right - left + 1);
      return term.hasSelection();
    }

    function selectLogicalLineAt(term, lineIndex) {
      const buf = term.buffer.active;
      let first = lineIndex;
      while (first > 0 && buf.getLine(first)?.isWrapped) {
        first -= 1;
      }
      let last = lineIndex;
      while (last + 1 < buf.length && buf.getLine(last + 1)?.isWrapped) {
        last += 1;
      }
      term.selectLines(first, last);
      return term.hasSelection();
    }

    function replaySingleClickToXterm(drag) {
      if (!drag.target || !document.contains(drag.target)) {
        return;
      }
      const downInit = {
        bubbles: true,
        cancelable: true,
        view: window,
        clientX: drag.startX,
        clientY: drag.startY,
        screenX: drag.startScreenX,
        screenY: drag.startScreenY,
        button: 0,
        buttons: 1,
        detail: 1,
        ctrlKey: drag.ctrlKey,
        altKey: drag.altKey,
        shiftKey: drag.shiftKey,
        metaKey: drag.metaKey,
      };
      const upInit = {
        ...downInit,
        buttons: 0,
      };
      const synthDown = new MouseEvent("mousedown", downInit);
      const synthUp = new MouseEvent("mouseup", upInit);
      bypassedMouseEvents.add(synthDown);
      bypassedMouseEvents.add(synthUp);
      drag.target.dispatchEvent(synthDown);
      drag.target.dispatchEvent(synthUp);
    }

    function stopTrackedDragAutoScroll(drag) {
      if (drag && drag.autoScrollTimer !== null) {
        clearInterval(drag.autoScrollTimer);
        drag.autoScrollTimer = null;
      }
    }

    function cleanupTrackedDrag() {
      if (!trackedDrag) {
        return;
      }
      stopTrackedDragAutoScroll(trackedDrag);
      if (paneRootElement) {
        paneRootElement.classList.remove("pane-mouse-selecting");
      }
      trackedDrag = null;
    }

    function updateTrackedDragAutoScroll(drag) {
      const term = drag.record.terminal;
      const screen = drag.record.element.querySelector(".xterm-screen");
      if (!term || !screen || term.buffer.active.type !== "normal") {
        stopTrackedDragAutoScroll(drag);
        return;
      }
      const rect = screen.getBoundingClientRect();
      const direction = drag.lastClientY < rect.top ? -1 : (drag.lastClientY > rect.bottom ? 1 : 0);
      if (direction === 0) {
        stopTrackedDragAutoScroll(drag);
        return;
      }
      drag.autoScrollDirection = direction;
      if (drag.autoScrollTimer === null) {
        drag.autoScrollTimer = setInterval(() => {
          if (!trackedDrag || trackedDrag !== drag || !drag.dragging) {
            stopTrackedDragAutoScroll(drag);
            return;
          }
          term.scrollLines(drag.autoScrollDirection);
          const focus = clientPointToBufferBoundary(drag.record, drag.lastClientX, drag.lastClientY);
          applyBufferBoundarySelection(term, drag.anchor, focus);
        }, AUTO_SCROLL_INTERVAL_MS);
      }
    }

    function openContextMenu(record, clientX, clientY) {
      if (!contextMenuElement) {
        return;
      }
      hideToolbar();
      contextMenuRecord = record;
      const selectable = currentSelectableText(record);
      const hasCopyText = selectable.text.length > 0;
      const canPaste = !paneTextSelection.isActive() || paneTextSelection.isSearching();
      const canSelectAll = !paneTextSelection.isActive() && Boolean(record && record.terminal);
      if (contextCopyButton) {
        contextCopyButton.disabled = !hasCopyText;
      }
      if (contextPasteButton) {
        contextPasteButton.disabled = !canPaste;
      }
      if (contextSelectAllButton) {
        contextSelectAllButton.disabled = !canSelectAll;
      }
      positionElementInViewport(contextMenuElement, clientX, clientY, false);
    }

    function attachPane(record) {
      if (!record || !record.terminal || record.mouseSelectionAttached) {
        return;
      }
      record.mouseSelectionAttached = true;

      record.terminal.onSelectionChange(() => {
        if (!record.terminal) {
          return;
        }
        if (record.terminal.hasSelection() && (record.terminal.getSelection() || "").length > 0) {
          selectedPaneRecord = record;
          clearOtherPaneSelections(record);
        } else {
          if (selectedPaneRecord === record) {
            selectedPaneRecord = null;
          }
          if (toolbarRecord === record && copiedFeedbackTimer === null) {
            hideToolbar();
          }
        }
      });

      record.terminal.onScroll(() => {
        if (toolbarRecord === record && copiedFeedbackTimer === null) {
          hideToolbar();
        }
      });

      record.element.addEventListener("mousedown", (event) => {
        if (bypassedMouseEvents.has(event) || !canInteractWithPanes() || paneTextSelection.isActive()) {
          return;
        }
        if (!isPaneScreenHit(record, event)) {
          return;
        }
        if (event.button === 2 && !event.shiftKey) {
          if (isMouseTrackingEnabled(record.terminal)) {
            suppressRightMouseUp = true;
            event.stopPropagation();
          }
          return;
        }
        if (event.button !== 0) {
          return;
        }

        closeContextMenu();
        hideToolbar();
        clearOtherPaneSelections(record);

        if (!isMouseTrackingEnabled(record.terminal) || event.shiftKey) {
          nativeDragRecord = record;
          return;
        }
        if (event.altKey || event.ctrlKey || event.metaKey) {
          return;
        }

        const hadSelection = record.terminal.hasSelection();
        if (hadSelection) {
          record.terminal.clearSelection();
          if (selectedPaneRecord === record) {
            selectedPaneRecord = null;
          }
        }
        event.stopPropagation();
        record.terminal.focus();

        const anchor = clientPointToBufferBoundary(record, event.clientX, event.clientY);
        const cell = clientPointToBufferCell(record, event.clientX, event.clientY);
        let multiClickSelected = false;
        if (cell !== null) {
          if (event.detail === 2) {
            multiClickSelected = selectWordAtCell(record.terminal, cell.line, cell.col);
          } else if (event.detail >= 3) {
            multiClickSelected = selectLogicalLineAt(record.terminal, cell.line);
          }
        }

        trackedDrag = {
          record,
          target: event.target,
          startX: event.clientX,
          startY: event.clientY,
          startScreenX: event.screenX,
          startScreenY: event.screenY,
          lastClientX: event.clientX,
          lastClientY: event.clientY,
          ctrlKey: event.ctrlKey,
          altKey: event.altKey,
          shiftKey: event.shiftKey,
          metaKey: event.metaKey,
          anchor,
          hadSelection,
          dragging: false,
          multiClickSelected,
          autoScrollDirection: 0,
          autoScrollTimer: null,
        };
      }, true);

      record.element.addEventListener("touchstart", (event) => {
        if (event.touches.length !== 1 || !canInteractWithPanes() || paneTextSelection.isActive()) {
          return;
        }
        const touch = event.touches[0];
        if (!isPaneScreenHit(record, { target: event.target, clientX: touch.clientX, clientY: touch.clientY })) {
          return;
        }
        if (touchDrag && touchDrag.timer !== null) {
          clearTimeout(touchDrag.timer);
        }
        const state = {
          record,
          startX: touch.clientX,
          startY: touch.clientY,
          lastX: touch.clientX,
          lastY: touch.clientY,
          anchor: null,
          active: false,
          timer: null,
        };
        state.timer = setTimeout(() => {
          state.timer = null;
          if (touchDrag !== state || !recordIsVisible(record)) {
            return;
          }
          closeContextMenu();
          hideToolbar();
          clearOtherPaneSelections(record);
          const cell = clientPointToBufferCell(record, state.startX, state.startY);
          const anchor = clientPointToBufferBoundary(record, state.startX, state.startY);
          if (!cell || !anchor) {
            return;
          }
          state.active = true;
          state.anchor = anchor;
          if (navigator.vibrate) {
            navigator.vibrate(12);
          }
          selectWordAtCell(record.terminal, cell.line, cell.col);
          if (paneRootElement) {
            paneRootElement.classList.add("pane-mouse-selecting");
          }
        }, LONG_PRESS_MS);
        touchDrag = state;
      }, { passive: true });

      record.element.addEventListener("contextmenu", (event) => {
        if (event.shiftKey || !canInteractWithPanes()) {
          return;
        }
        event.preventDefault();
        event.stopPropagation();
        openContextMenu(record, event.clientX, event.clientY);
      });
    }

    function detachPane(record) {
      if (selectedPaneRecord === record) {
        selectedPaneRecord = null;
      }
      if (toolbarRecord === record) {
        hideToolbar();
      }
      if (contextMenuRecord === record) {
        closeContextMenu();
      }
      if (nativeDragRecord === record) {
        nativeDragRecord = null;
      }
      if (trackedDrag && trackedDrag.record === record) {
        cleanupTrackedDrag();
      }
      if (touchDrag && touchDrag.record === record) {
        if (touchDrag.timer !== null) {
          clearTimeout(touchDrag.timer);
        }
        if (paneRootElement) {
          paneRootElement.classList.remove("pane-mouse-selecting");
        }
        touchDrag = null;
      }
    }

    window.addEventListener("touchmove", (event) => {
      if (!touchDrag || event.touches.length !== 1) {
        return;
      }
      const touch = event.touches[0];
      touchDrag.lastX = touch.clientX;
      touchDrag.lastY = touch.clientY;
      if (!touchDrag.active) {
        if (Math.hypot(touch.clientX - touchDrag.startX, touch.clientY - touchDrag.startY) >
            LONG_PRESS_MOVE_LIMIT_PX) {
          if (touchDrag.timer !== null) {
            clearTimeout(touchDrag.timer);
          }
          touchDrag = null;
        }
        return;
      }
      event.preventDefault();
      event.stopPropagation();
      const focus = clientPointToBufferBoundary(touchDrag.record, touch.clientX, touch.clientY);
      applyBufferBoundarySelection(touchDrag.record.terminal, touchDrag.anchor, focus);
    }, { passive: false, capture: true });

    const finishDesktopTouchDrag = () => {
      if (!touchDrag) {
        return;
      }
      const state = touchDrag;
      touchDrag = null;
      if (state.timer !== null) {
        clearTimeout(state.timer);
      }
      if (paneRootElement) {
        paneRootElement.classList.remove("pane-mouse-selecting");
      }
      if (state.active && recordIsVisible(state.record) &&
          state.record.terminal.hasSelection() &&
          (state.record.terminal.getSelection() || "").length > 0) {
        selectedPaneRecord = state.record;
        showToolbarNear(state.record, state.lastX, state.lastY);
      }
    };
    window.addEventListener("touchend", finishDesktopTouchDrag, true);
    window.addEventListener("touchcancel", finishDesktopTouchDrag, true);

    window.addEventListener("mousemove", (event) => {
      if (!trackedDrag || bypassedMouseEvents.has(event)) {
        return;
      }
      const drag = trackedDrag;
      if (drag.multiClickSelected) {
        event.preventDefault();
        event.stopPropagation();
        return;
      }
      drag.lastClientX = event.clientX;
      drag.lastClientY = event.clientY;
      if (!drag.dragging) {
        const dist = Math.hypot(event.clientX - drag.startX, event.clientY - drag.startY);
        if (dist < DRAG_THRESHOLD_PX) {
          event.stopPropagation();
          return;
        }
        drag.dragging = true;
        if (paneRootElement) {
          paneRootElement.classList.add("pane-mouse-selecting");
        }
      }
      event.preventDefault();
      event.stopPropagation();
      const focus = clientPointToBufferBoundary(drag.record, event.clientX, event.clientY);
      applyBufferBoundarySelection(drag.record.terminal, drag.anchor, focus);
      updateTrackedDragAutoScroll(drag);
    }, true);

    window.addEventListener("mouseup", (event) => {
      if (bypassedMouseEvents.has(event)) {
        return;
      }
      if (suppressRightMouseUp && event.button === 2) {
        suppressRightMouseUp = false;
        event.stopPropagation();
        return;
      }
      if (event.button !== 0) {
        return;
      }
      if (trackedDrag) {
        const drag = trackedDrag;
        cleanupTrackedDrag();
        event.stopPropagation();
        if (drag.dragging || drag.multiClickSelected) {
          event.preventDefault();
          if (drag.record.terminal && drag.record.terminal.hasSelection() &&
              (drag.record.terminal.getSelection() || "").length > 0) {
            selectedPaneRecord = drag.record;
            showToolbarNear(drag.record, event.clientX, event.clientY);
          }
        } else if (!drag.hadSelection) {
          replaySingleClickToXterm(drag);
        }
        return;
      }
      if (nativeDragRecord !== null) {
        const record = nativeDragRecord;
        nativeDragRecord = null;
        const releaseX = event.clientX;
        const releaseY = event.clientY;
        requestAnimationFrame(() => {
          if (recordIsVisible(record) && record.terminal.hasSelection() &&
              (record.terminal.getSelection() || "").length > 0) {
            selectedPaneRecord = record;
            showToolbarNear(record, releaseX, releaseY);
          }
        });
      }
    }, true);

    if (toolbarElement) {
      toolbarElement.addEventListener("mousedown", (event) => {
        event.preventDefault();
        event.stopPropagation();
      });
    }
    if (copyButton) {
      copyButton.addEventListener("click", (event) => {
        event.preventDefault();
        event.stopPropagation();
        const record = toolbarRecord;
        const text = getSelectedText(record);
        if (text.length > 0) {
          copySelectionText(text, { clearRecord: record, showCopiedFeedback: true });
        } else {
          hideToolbar();
          focusActiveTerminal();
        }
      });
    }

    if (contextMenuElement) {
      contextMenuElement.addEventListener("mousedown", (event) => {
        event.preventDefault();
        event.stopPropagation();
      });
      contextMenuElement.addEventListener("keydown", (event) => {
        if (event.key === "Escape") {
          event.preventDefault();
          event.stopPropagation();
          closeContextMenu();
          focusActiveTerminal();
        }
      });
    }
    if (contextCopyButton) {
      contextCopyButton.addEventListener("click", (event) => {
        event.preventDefault();
        event.stopPropagation();
        const targetRecord = contextMenuRecord;
        const selectable = currentSelectableText(targetRecord);
        closeContextMenu();
        if (selectable.text.length === 0) {
          focusActiveTerminal();
          return;
        }
        if (selectable.fromKeyboardMode) {
          paneTextSelection.exit();
        }
        copySelectionText(selectable.text, {
          clearRecord: selectable.record,
          showCopiedFeedback: false,
        });
      });
    }
    if (contextPasteButton) {
      contextPasteButton.addEventListener("click", (event) => {
        event.preventDefault();
        event.stopPropagation();
        const targetRecord = contextMenuRecord;
        closeContextMenu();
        if (targetRecord && sendPaneFocus) {
          sendPaneFocus(targetRecord);
        }
        const fallbackPaste = () => {
          if (paneTextSelection.isActive() && paneTextSelection.isSearching()) {
            sendClipboardAction({ action: "pasteToSelectionSearch" });
          } else {
            sendClipboardAction({ action: "paste" });
          }
          focusActiveTerminal();
        };
        if (navigator.clipboard && typeof navigator.clipboard.readText === "function") {
          navigator.clipboard.readText().then((text) => {
            if (typeof text === "string" && text.length > 0) {
              if (paneTextSelection.isActive() && paneTextSelection.isSearching()) {
                paneTextSelection.appendSearchText(text);
              } else {
                sendClipboardAction({ action: "syncFromClient", text, source: "client" });
                sendClipboardAction({ action: "paste" });
              }
              focusActiveTerminal();
              return;
            }
            fallbackPaste();
          }).catch(() => {
            fallbackPaste();
          });
          return;
        }
        fallbackPaste();
      });
    }
    if (contextSelectAllButton) {
      contextSelectAllButton.addEventListener("click", (event) => {
        event.preventDefault();
        event.stopPropagation();
        const targetRecord = contextMenuRecord;
        closeContextMenu();
        if (recordIsVisible(targetRecord) && targetRecord.terminal) {
          clearOtherPaneSelections(targetRecord);
          targetRecord.terminal.selectAll();
          selectedPaneRecord = targetRecord;
          showToolbarForRecord(targetRecord);
          targetRecord.terminal.focus();
        } else {
          focusActiveTerminal();
        }
      });
    }

    document.addEventListener("mousedown", (event) => {
      if (contextMenuElement && !contextMenuElement.hidden &&
          !contextMenuElement.contains(event.target)) {
        closeContextMenu();
      }
      if (toolbarElement && !toolbarElement.hidden &&
          !toolbarElement.contains(event.target) &&
          !(paneRootElement && paneRootElement.contains(event.target))) {
        hideToolbar();
      }
    }, true);

    window.addEventListener("blur", () => {
      cleanupTrackedDrag();
      nativeDragRecord = null;
      suppressRightMouseUp = false;
      closeContextMenu();
    });
    window.addEventListener("resize", () => {
      hideOverlays();
    });

    function handleCopyShortcut(event) {
      if (!canInteractWithPanes() || event.altKey) {
        return false;
      }
      const lower = (event.key || "").toLowerCase();
      if (lower !== "c") {
        return false;
      }
      const isCmdCopy = event.metaKey && !event.ctrlKey && !event.shiftKey;
      const isCtrlShiftCopy = event.ctrlKey && event.shiftKey && !event.metaKey;
      const isCtrlCopy = event.ctrlKey && !event.shiftKey && !event.metaKey;
      if (!isCmdCopy && !isCtrlShiftCopy && !isCtrlCopy) {
        return false;
      }
      const selectable = currentSelectableText();
      if (selectable.text.length === 0) {
        return isCtrlShiftCopy;
      }
      if (selectable.fromKeyboardMode) {
        paneTextSelection.exit();
      }
      copySelectionText(selectable.text, {
        clearRecord: selectable.record,
        showCopiedFeedback: false,
      });
      return true;
    }

    function handleNativeCopyEvent(event, terminalShouldReceiveKey) {
      if (internalClipboardCopy || !canInteractWithPanes() || !terminalShouldReceiveKey) {
        return false;
      }
      const domSelection = window.getSelection ? window.getSelection() : null;
      if (domSelection && !domSelection.isCollapsed && domSelection.toString().length > 0) {
        const anchorNode = domSelection.anchorNode;
        if (anchorNode && (!paneRootElement || !paneRootElement.contains(anchorNode))) {
          return false;
        }
      }
      const selectable = currentSelectableText();
      if (selectable.text.length === 0) {
        return false;
      }
      if (event.clipboardData && typeof event.clipboardData.setData === "function") {
        event.clipboardData.setData("text/plain", selectable.text);
      }
      event.preventDefault();
      event.stopImmediatePropagation();
      if (selectable.fromKeyboardMode) {
        paneTextSelection.exit();
      }
      sendClipboardAction({ action: "copy", text: selectable.text, source: "paneSelection" });
      if (selectable.record && selectable.record.terminal) {
        selectable.record.terminal.clearSelection();
        if (selectedPaneRecord === selectable.record) {
          selectedPaneRecord = null;
        }
      }
      hideOverlays();
      return true;
    }

    return {
      attachPane,
      detachPane,
      getSelectedText,
      clearSelection,
      writeTextToBrowserClipboard,
      handleCopyShortcut,
      handleNativeCopyEvent,
      isContextMenuOpen: () => Boolean(contextMenuElement && !contextMenuElement.hidden),
      closeContextMenu,
      hideOverlays,
    };
  }
)JS";
}

}  // namespace moe::bridge
