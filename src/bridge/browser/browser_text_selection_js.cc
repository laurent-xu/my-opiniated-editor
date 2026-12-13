#include "src/bridge/browser/browser_assets.h"

namespace moe::bridge {

std::string browser_text_selection_js() {
  return R"JS(
  function createPaneTextSelectionController({
    getFocusedPaneRecord,
    onStatusChange,
    onExit,
    onRecordSearch,
  }) {
    const state = {
      active: false,
      trayKey: null,
      paneId: null,
      shape: "char",
      cursor: { line: 0, col: 0 },
      anchor: null,
      pendingG: false,
      searching: false,
      searchInput: "",
      lastSearch: "",
      searchHistory: [],
      historyIndex: -1,
      historyDraft: "",
      searchMatches: [],
      activeMatchIndex: -1,
      hint: "",
      overlayElement: null,
      scrollCleanup: null,
    };

    function currentRecord() {
      if (!state.active) {
        return null;
      }
      const record = getFocusedPaneRecord();
      if (!record || !record.terminal || record.trayKey !== state.trayKey ||
          record.paneId !== state.paneId) {
        exit();
        return null;
      }
      return record;
    }

    function bufferInfo(terminal) {
      const buf = terminal.buffer.active;
      return {
        buf,
        length: Math.max(1, buf.length),
        cols: Math.max(1, terminal.cols),
        rows: Math.max(1, terminal.rows),
      };
    }

    function lineCellModel(buf, lineIndex) {
      const line = buf.getLine(lineIndex);
      if (!line) {
        return { entries: [], text: "", colForOffset: [], firstNonSpaceCol: 0, lastCol: 0 };
      }
      if (typeof line.getCell !== "function") {
        const text = line.translateToString(true);
        const entries = [];
        const colForOffset = [];
        let firstNonSpaceCol = 0;
        let foundNonSpace = false;
        for (let i = 0; i < text.length; ++i) {
          entries.push({ col: i, chars: text[i] });
          colForOffset.push(i);
          if (!foundNonSpace && /\S/.test(text[i])) {
            firstNonSpaceCol = i;
            foundNonSpace = true;
          }
        }
        return {
          entries,
          text,
          colForOffset,
          firstNonSpaceCol,
          lastCol: text.length > 0 ? text.length - 1 : 0,
        };
      }
      const raw = [];
      let lastNonEmpty = -1;
      for (let col = 0; col < line.length; ++col) {
        const cell = line.getCell(col);
        const width = cell ? cell.getWidth() : 1;
        if (width === 0) {
          continue;
        }
        const chars = cell ? cell.getChars() : "";
        const empty = chars.length === 0;
        if (!empty) {
          lastNonEmpty = raw.length;
        }
        raw.push({ col, chars: empty ? " " : chars, width });
      }
      const entries = lastNonEmpty >= 0 ? raw.slice(0, lastNonEmpty + 1) : [];
      let text = "";
      const colForOffset = [];
      let firstNonSpaceCol = 0;
      let foundNonSpace = false;
      for (const entry of entries) {
        if (!foundNonSpace && /\S/.test(entry.chars)) {
          firstNonSpaceCol = entry.col;
          foundNonSpace = true;
        }
        for (let k = 0; k < entry.chars.length; ++k) {
          colForOffset.push(entry.col);
        }
        text += entry.chars;
      }
      const lastCol = entries.length > 0 ? entries[entries.length - 1].col : 0;
      return { entries, text, colForOffset, firstNonSpaceCol, lastCol };
    }

    function snapOffContinuationCell(buf, lineIndex, col, direction = -1) {
      const line = buf.getLine(lineIndex);
      if (!line || typeof line.getCell !== "function") {
        return col;
      }
      const cell = line.getCell(col);
      if (cell && cell.getWidth() === 0) {
        if (direction > 0 && col + 1 < line.length) {
          return col + 1;
        }
        if (col > 0) {
          return col - 1;
        }
      }
      return col;
    }

    function lineCellSlice(buf, lineIndex, startCol, endColExclusive, trimRight = true) {
      const line = buf.getLine(lineIndex);
      if (!line) {
        return "";
      }
      return line.translateToString(trimRight, startCol, endColExclusive);
    }

    function clampCursor(terminal) {
      const { buf, length, cols } = bufferInfo(terminal);
      state.cursor.line = Math.max(0, Math.min(state.cursor.line, length - 1));
      state.cursor.col = Math.max(0, Math.min(state.cursor.col, cols - 1));
      state.cursor.col = snapOffContinuationCell(buf, state.cursor.line, state.cursor.col, -1);
      if (state.anchor !== null) {
        state.anchor.line = Math.max(0, Math.min(state.anchor.line, length - 1));
        state.anchor.col = Math.max(0, Math.min(state.anchor.col, cols - 1));
      }
    }

    function ensureCursorVisible(terminal) {
      const { buf, rows } = bufferInfo(terminal);
      const top = buf.viewportY;
      const bottom = top + rows - 1;
      if (state.cursor.line < top) {
        terminal.scrollToLine(state.cursor.line);
      } else if (state.cursor.line > bottom) {
        terminal.scrollToLine(Math.max(0, state.cursor.line - rows + 1));
      }
    }

    function orderedRange() {
      const a = state.anchor || state.cursor;
      const b = state.cursor;
      if (a.line < b.line || (a.line === b.line && a.col <= b.col)) {
        return { start: a, end: b };
      }
      return { start: b, end: a };
    }

    function extractText() {
      const record = currentRecord();
      if (!record || state.anchor === null) {
        return "";
      }
      const terminal = record.terminal;
      const { buf, cols } = bufferInfo(terminal);
      clampCursor(terminal);

      if (state.shape === "line") {
        const startLine = Math.min(state.anchor.line, state.cursor.line);
        const endLine = Math.max(state.anchor.line, state.cursor.line);
        const chunks = [];
        for (let lineIndex = startLine; lineIndex <= endLine; ++lineIndex) {
          const lineObj = buf.getLine(lineIndex);
          const text = lineObj ? lineObj.translateToString(true) : "";
          if (lineIndex > startLine && lineObj && lineObj.isWrapped && chunks.length > 0) {
            chunks[chunks.length - 1] += text;
          } else {
            chunks.push(text);
          }
        }
        return chunks.join("\n");
      }

      if (state.shape === "block") {
        const startLine = Math.min(state.anchor.line, state.cursor.line);
        const endLine = Math.max(state.anchor.line, state.cursor.line);
        const minCol = Math.min(state.anchor.col, state.cursor.col);
        const maxCol = Math.max(state.anchor.col, state.cursor.col);
        const lines = [];
        for (let lineIndex = startLine; lineIndex <= endLine; ++lineIndex) {
          lines.push(lineCellSlice(buf, lineIndex, minCol, Math.min(cols, maxCol + 1), true));
        }
        return lines.join("\n");
      }

      // Characterwise stream selection using terminal cell columns (wide/CJK/emoji-safe).
      const { start, end } = orderedRange();
      if (start.line === end.line) {
        return lineCellSlice(buf, start.line, start.col, Math.min(cols, end.col + 1), true);
      }
      const chunks = [];
      for (let lineIndex = start.line; lineIndex <= end.line; ++lineIndex) {
        const lineObj = buf.getLine(lineIndex);
        const nextLineObj = lineIndex < end.line ? buf.getLine(lineIndex + 1) : null;
        const continuesWrapped = Boolean(nextLineObj && nextLineObj.isWrapped);
        let piece = "";
        if (lineIndex === start.line) {
          piece = lineCellSlice(buf, lineIndex, start.col, cols, !continuesWrapped);
        } else if (lineIndex === end.line) {
          piece = lineCellSlice(buf, lineIndex, 0, Math.min(cols, end.col + 1), true);
        } else {
          piece = lineCellSlice(buf, lineIndex, 0, cols, !continuesWrapped);
        }
        if (lineIndex > start.line && lineObj && lineObj.isWrapped && chunks.length > 0) {
          chunks[chunks.length - 1] += piece;
        } else {
          chunks.push(piece);
        }
      }
      return chunks.join("\n");
    }

    function render() {
      const record = currentRecord();
      if (!record || !state.overlayElement) {
        return;
      }
      const terminal = record.terminal;
      const screen = record.element.querySelector(".xterm-screen");
      if (!screen || terminal.rows <= 0 || terminal.cols <= 0) {
        return;
      }
      const hostRect = record.element.getBoundingClientRect();
      const screenRect = screen.getBoundingClientRect();
      const cellWidth = screenRect.width / terminal.cols;
      const cellHeight = screenRect.height / terminal.rows;
      const offsetLeft = screenRect.left - hostRect.left;
      const offsetTop = screenRect.top - hostRect.top;

      state.overlayElement.replaceChildren();
      const { buf, rows, cols } = bufferInfo(terminal);
      const viewportY = buf.viewportY;
      const viewportBottom = viewportY + rows - 1;

      const addBox = (className, rowInView, colStart, colEnd) => {
        if (rowInView < 0 || rowInView >= rows || colEnd < colStart) {
          return;
        }
        const box = document.createElement("div");
        box.className = className;
        box.style.left = `${offsetLeft + colStart * cellWidth}px`;
        box.style.top = `${offsetTop + rowInView * cellHeight}px`;
        box.style.width = `${Math.max(1, colEnd - colStart + 1) * cellWidth}px`;
        box.style.height = `${cellHeight}px`;
        state.overlayElement.append(box);
      };

      if (state.searchMatches.length > 0) {
        for (let idx = 0; idx < state.searchMatches.length; ++idx) {
          const match = state.searchMatches[idx];
          const className = idx === state.activeMatchIndex
            ? "pane-text-selection-search-current"
            : "pane-text-selection-search-match";
          for (const span of match.spans) {
            if (span.line >= viewportY && span.line <= viewportBottom) {
              addBox(className, span.line - viewportY, span.startCol, span.endCol);
            }
          }
        }
      }

      if (state.anchor !== null) {
        if (state.shape === "line") {
          const minL = Math.max(viewportY, Math.min(state.anchor.line, state.cursor.line));
          const maxL = Math.min(viewportBottom, Math.max(state.anchor.line, state.cursor.line));
          for (let lineIndex = minL; lineIndex <= maxL; ++lineIndex) {
            addBox("pane-text-selection-range", lineIndex - viewportY, 0, cols - 1);
          }
        } else if (state.shape === "block") {
          const minL = Math.max(viewportY, Math.min(state.anchor.line, state.cursor.line));
          const maxL = Math.min(viewportBottom, Math.max(state.anchor.line, state.cursor.line));
          const minC = Math.min(state.anchor.col, state.cursor.col);
          const maxC = Math.max(state.anchor.col, state.cursor.col);
          for (let lineIndex = minL; lineIndex <= maxL; ++lineIndex) {
            addBox("pane-text-selection-range", lineIndex - viewportY, minC, maxC);
          }
        } else {
          const { start, end } = orderedRange();
          const minL = Math.max(viewportY, start.line);
          const maxL = Math.min(viewportBottom, end.line);
          for (let lineIndex = minL; lineIndex <= maxL; ++lineIndex) {
            const c0 = lineIndex === start.line ? start.col : 0;
            const c1 = lineIndex === end.line ? end.col : cols - 1;
            addBox("pane-text-selection-range", lineIndex - viewportY, c0, c1);
          }
        }
      }

      if (state.cursor.line >= viewportY && state.cursor.line <= viewportBottom) {
        addBox("pane-text-selection-cursor", state.cursor.line - viewportY, state.cursor.col, state.cursor.col);
      }
    }

    function enter() {
      const record = getFocusedPaneRecord();
      if (!record || !record.terminal) {
        return false;
      }
      exit(false);
      const terminal = record.terminal;
      const buf = terminal.buffer.active;
      state.active = true;
      state.trayKey = record.trayKey;
      state.paneId = record.paneId;
      state.shape = "char";
      state.anchor = null;
      state.pendingG = false;
      state.searching = false;
      state.searchInput = "";
      state.lastSearch = "";
      state.historyIndex = -1;
      state.historyDraft = "";
      state.searchMatches = [];
      state.activeMatchIndex = -1;
      state.hint = "";
      state.cursor = {
        line: buf.baseY + buf.cursorY,
        col: buf.cursorX,
      };
      clampCursor(terminal);
      ensureCursorVisible(terminal);

      const overlay = document.createElement("div");
      overlay.className = "pane-text-selection-overlay";
      record.element.append(overlay);
      state.overlayElement = overlay;
      const scrollDisposable = terminal.onScroll(() => render());
      const lineFeedDisposable = terminal.onLineFeed(() => {
        const currentBuf = terminal.buffer.active;
        const maxLines = (terminal.options?.scrollback ?? 1000) + terminal.rows;
        if (currentBuf.length >= maxLines && currentBuf.cursorY >= terminal.rows - 1) {
          state.cursor.line = Math.max(0, state.cursor.line - 1);
          if (state.anchor !== null) {
            state.anchor.line = Math.max(0, state.anchor.line - 1);
          }
          if (state.searchMatches.length > 0) {
            const shifted = [];
            let nextActive = -1;
            for (let i = 0; i < state.searchMatches.length; ++i) {
              const match = state.searchMatches[i];
              const spans = [];
              for (const span of match.spans) {
                if (span.line > 0) {
                  spans.push({
                    line: span.line - 1,
                    startCol: span.startCol,
                    endCol: span.endCol,
                  });
                }
              }
              if (spans.length > 0) {
                if (i === state.activeMatchIndex) {
                  nextActive = shifted.length;
                }
                shifted.push({
                  start: { line: Math.max(0, match.start.line - 1), col: match.start.col },
                  spans,
                });
              }
            }
            state.searchMatches = shifted;
            state.activeMatchIndex = nextActive;
          }
          render();
        }
      });
      state.scrollCleanup = () => {
        scrollDisposable.dispose();
        lineFeedDisposable.dispose();
      };

      render();
      onStatusChange();
      return true;
    }

    function exit(notify = true) {
      if (!state.active) {
        return;
      }
      state.active = false;
      state.anchor = null;
      state.pendingG = false;
      state.searching = false;
      state.searchInput = "";
      state.lastSearch = "";
      state.historyIndex = -1;
      state.historyDraft = "";
      state.searchMatches = [];
      state.activeMatchIndex = -1;
      state.hint = "";
      if (state.scrollCleanup) {
        state.scrollCleanup();
        state.scrollCleanup = null;
      }
      if (state.overlayElement) {
        state.overlayElement.remove();
        state.overlayElement = null;
      }
      if (notify) {
        onStatusChange();
        if (onExit) {
          onExit();
        }
      }
    }

    function formatSearchDisplay(query) {
      const visible = String(query || "").replace(/\n/g, "\u21b5");
      if (visible.length <= 60) {
        return visible;
      }
      return `${visible.slice(0, 57)}...`;
    }

    function comparePos(a, b) {
      if (a.line !== b.line) {
        return a.line - b.line;
      }
      return a.col - b.col;
    }

    function buildBufferSearchModel(buf, length) {
      const textParts = [];
      const positions = [];
      for (let lineIndex = 0; lineIndex < length; ++lineIndex) {
        const nextLine = lineIndex + 1 < length ? buf.getLine(lineIndex + 1) : null;
        const continuesWrapped = Boolean(nextLine && nextLine.isWrapped);
        const { entries } = lineCellModel(buf, lineIndex);
        let endIdx = entries.length;
        if (!continuesWrapped) {
          while (endIdx > 0 && entries[endIdx - 1].chars === " ") {
            endIdx--;
          }
        }
        for (let i = 0; i < endIdx; ++i) {
          const entry = entries[i];
          const cellWidth = Math.max(1, entry.width || 1);
          const lowerChars = entry.chars.toLowerCase();
          textParts.push(lowerChars);
          for (let k = 0; k < lowerChars.length; ++k) {
            positions.push({ line: lineIndex, col: entry.col, width: cellWidth });
          }
        }
        if (lineIndex + 1 < length && !continuesWrapped) {
          textParts.push("\n");
          positions.push(null);
        }
      }
      return { text: textParts.join(""), positions };
    }

    function findBufferMatches(buf, length, query) {
      if (!query) {
        return [];
      }
      const { text: hay, positions } = buildBufferSearchModel(buf, length);
      const needle = query.toLowerCase();
      const matches = [];
      let fromIndex = 0;
      while (fromIndex <= hay.length - needle.length) {
        const found = hay.indexOf(needle, fromIndex);
        if (found === -1) {
          break;
        }
        const end = found + needle.length;
        const spans = [];
        let start = null;
        for (let offset = found; offset < end; ++offset) {
          const pos = positions[offset];
          if (pos === null) {
            continue;
          }
          if (start === null) {
            start = { line: pos.line, col: pos.col };
          }
          const cellEndCol = pos.col + pos.width - 1;
          const prev = spans.length > 0 ? spans[spans.length - 1] : null;
          if (prev !== null && prev.line === pos.line && pos.col <= prev.endCol + 1) {
            prev.endCol = Math.max(prev.endCol, cellEndCol);
          } else {
            spans.push({ line: pos.line, startCol: pos.col, endCol: cellEndCol });
          }
        }
        if (start !== null && spans.length > 0) {
          matches.push({ start, spans });
        }
        fromIndex = found + 1;
      }
      return matches;
    }

    function refreshSearchMatches(query) {
      const record = currentRecord();
      if (!record || !query) {
        state.searchMatches = [];
        state.activeMatchIndex = -1;
        return;
      }
      const { buf, length } = bufferInfo(record.terminal);
      state.searchMatches = findBufferMatches(buf, length, query);
      if (state.activeMatchIndex >= state.searchMatches.length) {
        state.activeMatchIndex = -1;
      }
    }

    function jumpSearch(query, backwards = false, includeCursor = false) {
      const record = currentRecord();
      if (!record || !query) {
        state.searchMatches = [];
        state.activeMatchIndex = -1;
        render();
        onStatusChange();
        return false;
      }
      const { buf, length } = bufferInfo(record.terminal);
      const matches = findBufferMatches(buf, length, query);
      state.searchMatches = matches;
      if (matches.length === 0) {
        state.activeMatchIndex = -1;
        render();
        onStatusChange();
        return false;
      }

      let targetIndex = -1;
      if (!backwards) {
        for (let i = 0; i < matches.length; ++i) {
          const cmp = comparePos(matches[i].start, state.cursor);
          if (includeCursor ? cmp >= 0 : cmp > 0) {
            targetIndex = i;
            break;
          }
        }
        if (targetIndex === -1) {
          targetIndex = 0;
        }
      } else {
        for (let i = matches.length - 1; i >= 0; --i) {
          const cmp = comparePos(matches[i].start, state.cursor);
          if (includeCursor ? cmp <= 0 : cmp < 0) {
            targetIndex = i;
            break;
          }
        }
        if (targetIndex === -1) {
          targetIndex = matches.length - 1;
        }
      }

      state.activeMatchIndex = targetIndex;
      state.cursor.line = matches[targetIndex].start.line;
      state.cursor.col = matches[targetIndex].start.col;
      clampCursor(record.terminal);
      ensureCursorVisible(record.terminal);
      render();
      onStatusChange();
      return true;
    }

    function moveWord(terminal, direction) {
      const { buf } = bufferInfo(terminal);
      const { entries } = lineCellModel(buf, state.cursor.line);
      if (!entries.length) {
        return;
      }
      const isWord = (chars) => /[A-Za-z0-9_]/.test(chars);
      let idx = entries.length - 1;
      for (let i = 0; i < entries.length; ++i) {
        if (entries[i].col >= state.cursor.col) {
          idx = i;
          break;
        }
      }
      if (direction === "w") {
        while (idx < entries.length && isWord(entries[idx].chars)) idx++;
        while (idx < entries.length && !isWord(entries[idx].chars)) idx++;
        idx = Math.min(idx, entries.length - 1);
      } else if (direction === "b") {
        if (idx > 0) idx--;
        while (idx > 0 && !isWord(entries[idx].chars)) idx--;
        while (idx > 0 && isWord(entries[idx - 1].chars)) idx--;
      } else if (direction === "e") {
        if (idx + 1 < entries.length) idx++;
        while (idx < entries.length && !isWord(entries[idx].chars)) idx++;
        while (idx + 1 < entries.length && isWord(entries[idx + 1].chars)) idx++;
        idx = Math.min(idx, entries.length - 1);
      }
      state.cursor.col = entries[idx].col;
    }

    function toggleSelectionShape(targetShape) {
      if (state.anchor === null) {
        state.anchor = { ...state.cursor };
        state.shape = targetShape;
      } else if (state.shape === targetShape) {
        state.anchor = null;
        state.shape = "char";
      } else {
        state.shape = targetShape;
      }
    }

    function recordSearchHistoryLocal(query) {
      const normalized = String(query || "").replace(/\r\n/g, "\n").replace(/\r/g, "\n").replace(/\n+$/, "");
      if (!normalized) {
        return;
      }
      const filtered = state.searchHistory.filter((entry) => entry !== normalized);
      filtered.unshift(normalized);
      if (filtered.length > 500) {
        filtered.length = 500;
      }
      state.searchHistory = filtered;
    }

    function setSearchHistory(entries) {
      if (!Array.isArray(entries)) {
        return;
      }
      state.searchHistory = entries
        .filter((entry) => typeof entry === "string" && entry.length > 0)
        .slice(0, 500);
      if (state.historyIndex >= state.searchHistory.length) {
        state.historyIndex = -1;
      }
    }

    function appendSearchText(text) {
      if (!state.active || !state.searching || typeof text !== "string" || text.length === 0) {
        return false;
      }
      const normalized = text.replace(/\r\n/g, "\n").replace(/\r/g, "\n").replace(/\n+$/, "");
      if (normalized.length === 0) {
        return false;
      }
      state.historyIndex = -1;
      state.searchInput += normalized;
      refreshSearchMatches(state.searchInput);
      render();
      onStatusChange();
      return true;
    }

    function setSearchText(text) {
      if (!state.active) {
        return false;
      }
      const normalized = String(text || "").replace(/\r\n/g, "\n").replace(/\r/g, "\n");
      state.searching = true;
      state.historyIndex = -1;
      state.searchInput = normalized;
      refreshSearchMatches(state.searchInput);
      render();
      onStatusChange();
      return true;
    }

    function applyPickedSearch(text) {
      if (!state.active) {
        return false;
      }
      const normalized = String(text || "").replace(/\r\n/g, "\n").replace(/\r/g, "\n").replace(/\n+$/, "");
      if (!normalized) {
        return false;
      }
      state.searching = false;
      state.searchInput = "";
      state.historyIndex = -1;
      state.historyDraft = "";
      state.lastSearch = normalized;
      recordSearchHistoryLocal(normalized);
      jumpSearch(state.lastSearch, false, true);
      return true;
    }

    function handleKey(event) {
      const record = currentRecord();
      if (!record) {
        return false;
      }
      state.hint = "";
      const terminal = record.terminal;
      const { buf, length, rows, cols } = bufferInfo(terminal);

      if (state.searching) {
        if (event.key === "ArrowUp") {
          if (state.searchHistory.length > 0) {
            if (state.historyIndex === -1) {
              state.historyDraft = state.searchInput;
              state.historyIndex = 0;
            } else if (state.historyIndex + 1 < state.searchHistory.length) {
              state.historyIndex += 1;
            }
            state.searchInput = state.searchHistory[state.historyIndex];
            refreshSearchMatches(state.searchInput);
            render();
            onStatusChange();
          }
          return true;
        }
        if (event.key === "ArrowDown") {
          if (state.historyIndex > 0) {
            state.historyIndex -= 1;
            state.searchInput = state.searchHistory[state.historyIndex];
            refreshSearchMatches(state.searchInput);
            render();
            onStatusChange();
          } else if (state.historyIndex === 0) {
            state.historyIndex = -1;
            state.searchInput = state.historyDraft;
            refreshSearchMatches(state.searchInput);
            render();
            onStatusChange();
          }
          return true;
        }
        if (event.key === "Enter") {
          if (event.shiftKey) {
            state.historyIndex = -1;
            state.searchInput += "\n";
            refreshSearchMatches(state.searchInput);
            render();
            onStatusChange();
            return true;
          }
          state.searching = false;
          state.historyIndex = -1;
          state.historyDraft = "";
          state.lastSearch = state.searchInput;
          if (state.lastSearch.length > 0) {
            recordSearchHistoryLocal(state.lastSearch);
            if (onRecordSearch) {
              onRecordSearch(state.lastSearch);
            }
            jumpSearch(state.lastSearch, false, true);
          } else {
            state.searchMatches = [];
            state.activeMatchIndex = -1;
            render();
            onStatusChange();
          }
          return true;
        }
        if (event.key === "Backspace") {
          state.historyIndex = -1;
          state.searchInput = state.searchInput.slice(0, -1);
          refreshSearchMatches(state.searchInput);
          render();
          onStatusChange();
          return true;
        }
        if (event.key.length === 1 && !event.ctrlKey && !event.altKey && !event.metaKey) {
          state.historyIndex = -1;
          state.searchInput += event.key;
          refreshSearchMatches(state.searchInput);
          render();
          onStatusChange();
          return true;
        }
        return true;
      }

      if (event.ctrlKey && !event.altKey && !event.metaKey) {
        const lower = (event.key || "").toLowerCase();
        if (lower === "v") {
          toggleSelectionShape("block");
          render();
          onStatusChange();
          return true;
        }
        if (lower === "u") {
          state.cursor.line = Math.max(0, state.cursor.line - Math.max(1, Math.floor(rows / 2)));
          ensureCursorVisible(terminal);
          render();
          onStatusChange();
          return true;
        }
        if (lower === "d") {
          state.cursor.line = Math.min(length - 1, state.cursor.line + Math.max(1, Math.floor(rows / 2)));
          ensureCursorVisible(terminal);
          render();
          onStatusChange();
          return true;
        }
        return true;
      }

      if (event.altKey || event.metaKey) {
        return true;
      }

      const key = event.key || "";
      if (state.pendingG) {
        state.pendingG = false;
        if (key === "g") {
          state.cursor.line = 0;
          state.cursor.col = 0;
          ensureCursorVisible(terminal);
          render();
          onStatusChange();
          return true;
        }
      }

      if (key === "h" || key === "ArrowLeft") {
        state.cursor.col = Math.max(0, state.cursor.col - 1);
      } else if (key === "l" || key === "ArrowRight") {
        state.cursor.col = snapOffContinuationCell(
          buf,
          state.cursor.line,
          Math.min(cols - 1, state.cursor.col + 1),
          1,
        );
      } else if (key === "k" || key === "ArrowUp") {
        state.cursor.line = Math.max(0, state.cursor.line - 1);
      } else if (key === "j" || key === "ArrowDown") {
        state.cursor.line = Math.min(length - 1, state.cursor.line + 1);
      } else if (key === "PageUp") {
        state.cursor.line = Math.max(0, state.cursor.line - Math.max(1, Math.floor(rows / 2)));
      } else if (key === "PageDown") {
        state.cursor.line = Math.min(length - 1, state.cursor.line + Math.max(1, Math.floor(rows / 2)));
      } else if (key === "0" || key === "Home") {
        state.cursor.col = 0;
      } else if (key === "^") {
        state.cursor.col = lineCellModel(buf, state.cursor.line).firstNonSpaceCol;
      } else if (key === "$" || key === "End") {
        state.cursor.col = Math.max(0, Math.min(cols - 1, lineCellModel(buf, state.cursor.line).lastCol));
      } else if (key === "g") {
        state.pendingG = true;
        return true;
      } else if (key === "G") {
        state.cursor.line = length - 1;
      } else if (key === "w" || key === "b" || key === "e") {
        moveWord(terminal, key);
      } else if (key === "v") {
        toggleSelectionShape("char");
      } else if (key === "V") {
        toggleSelectionShape("line");
      } else if (key === "o") {
        if (state.anchor !== null) {
          const prev = state.anchor;
          state.anchor = { ...state.cursor };
          state.cursor = prev;
        }
      } else if (key === "/") {
        state.searching = true;
        state.searchInput = "";
        state.historyIndex = -1;
        state.historyDraft = "";
        state.searchMatches = [];
        state.activeMatchIndex = -1;
      } else if (key === "n" && state.lastSearch) {
        jumpSearch(state.lastSearch, false, false);
        return true;
      } else if (key === "N" && state.lastSearch) {
        jumpSearch(state.lastSearch, true, false);
        return true;
      } else {
        return true;
      }

      clampCursor(terminal);
      ensureCursorVisible(terminal);
      render();
      onStatusChange();
      return true;
    }

    function statusText() {
      if (!state.active) {
        return null;
      }
      if (state.searching) {
        const display = formatSearchDisplay(state.searchInput);
        const matchSummary = state.searchInput.length > 0
          ? ` [${state.searchMatches.length} match${state.searchMatches.length === 1 ? "" : "es"}]`
          : "";
        return `Text Select search: /${display}${matchSummary} (Enter search; Up/Down history; Esc+R fzf; Esc+E vim; Esc+P paste; Esc cancel)`;
      }
      const prefix = state.hint ? `${state.hint} | ` : "";
      let searchSegment = "";
      if (state.lastSearch.length > 0) {
        const display = formatSearchDisplay(state.lastSearch);
        const countLabel = state.searchMatches.length > 0 && state.activeMatchIndex >= 0
          ? `${state.activeMatchIndex + 1}/${state.searchMatches.length}`
          : `${state.searchMatches.length} matches`;
        searchSegment = ` | Search /${display} [${countLabel}] (n/N)`;
      }
      if (state.anchor === null) {
        return `${prefix}Text Select [CURSOR | v/V/Ctrl+V select]${searchSegment} | / search; Esc+R history; Esc exit`;
      }
      const modeLabel = state.shape.toUpperCase();
      const lineCount = Math.abs(state.cursor.line - state.anchor.line) + 1;
      return `${prefix}Text Select [${modeLabel} | ${lineCount} line(s) selected]${searchSegment} | v/V/Ctrl+V shape; Esc+Y copy; Esc+G/O/L/I quote; Esc exit`;
    }

    function hasSelection() {
      return state.active && state.anchor !== null;
    }

    function showAnchorHint() {
      if (!state.active) {
        return;
      }
      state.hint = "Press v, V, or Ctrl+V first to select";
      onStatusChange();
    }

    return {
      isActive: () => state.active,
      isSearching: () => state.active && state.searching,
      searchQuery: () => (state.searching ? state.searchInput : state.lastSearch),
      hasSelection,
      showAnchorHint,
      appendSearchText,
      setSearchText,
      setSearchHistory,
      applyPickedSearch,
      enter,
      exit,
      handleKey,
      extractText,
      render,
      statusText,
      cancelSearch: () => {
        if (state.searching) {
          state.searching = false;
          state.searchInput = "";
          state.historyIndex = -1;
          state.historyDraft = "";
          refreshSearchMatches(state.lastSearch);
          render();
          onStatusChange();
          return true;
        }
        return false;
      },
    };
  }
)JS";
}

}  // namespace moe::bridge
