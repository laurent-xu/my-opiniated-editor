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
    CLIPBOARD_ACTION: ")JS" +
         protocol::browser_to_bridge_discriminator::CLIPBOARD_ACTION + R"JS(",
    USER_ACTIVITY: ")JS" +
         protocol::browser_to_bridge_discriminator::USER_ACTIVITY + R"JS(",
    LEDGER_ACTION: ")JS" +
         protocol::browser_to_bridge_discriminator::LEDGER_ACTION + R"JS(",
    DISCUSSION_ACTION: ")JS" +
         protocol::browser_to_bridge_discriminator::DISCUSSION_ACTION + R"JS(",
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
  const fitBtn = document.getElementById("mobile-fit-btn");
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
  const stageEl = document.getElementById("mobile-stage");
  const terminalSlotEl = document.getElementById("mobile-terminal-slot");
  const discussionViewEl = document.getElementById("mobile-discussion-view");
  const discussionBarEl = document.getElementById("mobile-discussion-bar");
  const discussionBannerEl = document.getElementById("mobile-discussion-banner");
  const discussionBodyEl = document.getElementById("mobile-discussion-body");
  const discussionChipsEl = document.getElementById("mobile-discussion-chips");
  const selectionHandlesEl = document.getElementById("mobile-selection-handles");
  const selectionStartHandleEl = document.getElementById("mobile-selection-handle-start");
  const selectionEndHandleEl = document.getElementById("mobile-selection-handle-end");
  const selectionBarEl = document.getElementById("mobile-selection-bar");
  const selCopyBtn = document.getElementById("mobile-sel-copy-btn");
  const selLineBtn = document.getElementById("mobile-sel-line-btn");
  const selClearBtn = document.getElementById("mobile-sel-clear-btn");
  const scrollBottomBtn = document.getElementById("mobile-scroll-bottom-btn");
  const paneStagingEl = document.getElementById("mobile-pane-staging");
  const emptyStageEl = document.getElementById("mobile-empty-stage");
  const emptyQueueBtn = document.getElementById("mobile-empty-queue-btn");
  const emptyNewBtn = document.getElementById("mobile-empty-new-btn");
  const keybarEl = document.getElementById("mobile-keybar");
  const selectModeBtn = document.getElementById("mobile-select-mode-btn");
  const kbdModeBtn = document.getElementById("mobile-kbd-mode-btn");
  const composeForm = document.getElementById("mobile-compose-form");
  const composeInput = document.getElementById("mobile-compose-input");
  const composeSendBtn = document.getElementById("mobile-compose-send");

  const queueSheet = document.getElementById("mobile-queue-sheet");
  const queueSummaryEl = document.getElementById("mobile-queue-summary");
  const queueTabsEl = document.getElementById("mobile-queue-tabs");
  const tabAgentsBtn = document.getElementById("mobile-tab-agents");
  const tabPanesBtn = document.getElementById("mobile-tab-panes");
  const tabTraysBtn = document.getElementById("mobile-tab-trays");
  const tabLedgerBtn = document.getElementById("mobile-tab-ledger");
  const queueListEl = document.getElementById("mobile-queue-list");
  const reloadBtn = document.getElementById("mobile-reload-btn");
  const queueNewBtn = document.getElementById("mobile-queue-new-btn");
  const queueCloseBtn = document.getElementById("mobile-queue-close-btn");
  const archiveConfirmEl = document.getElementById("mobile-archive-confirm");
  const archiveConfirmTextEl = document.getElementById("mobile-archive-confirm-text");
  const archiveYesBtn = document.getElementById("mobile-archive-yes");
  const archiveNoBtn = document.getElementById("mobile-archive-no");
  const trayProgressEl = document.getElementById("mobile-tray-progress");
  const trayProgressTextEl = document.getElementById("mobile-tray-progress-text");
  const trayConfirmEl = document.getElementById("mobile-tray-confirm");
  const trayConfirmTextEl = document.getElementById("mobile-tray-confirm-text");
  const trayConfirmYesBtn = document.getElementById("mobile-tray-confirm-yes");
  const trayConfirmNoBtn = document.getElementById("mobile-tray-confirm-no");
  const traysControlsEl = document.getElementById("mobile-trays-controls");
  const traysFilterInput = document.getElementById("mobile-trays-filter");
  const repoNicknamesToggleBtn = document.getElementById("mobile-repo-nicknames-toggle");
  const repoNicknamesPanelEl = document.getElementById("mobile-repo-nicknames-panel");
  const repoNicknamesListEl = document.getElementById("mobile-repo-nicknames-list");
  const repoNicknamesEmptyEl = document.getElementById("mobile-repo-nicknames-empty");
  const trayCreateToggleBtn = document.getElementById("mobile-tray-create-toggle");
  const trayCreatePanelEl = document.getElementById("mobile-tray-create-panel");
  const trayCreateRepoSelect = document.getElementById("mobile-tray-create-repo");
  const trayCreateBranchInput = document.getElementById("mobile-tray-create-branch");
  const trayCreatePreviewEl = document.getElementById("mobile-tray-create-preview");
  const trayCreateEmptyEl = document.getElementById("mobile-tray-create-empty");
  const trayCreateCancelBtn = document.getElementById("mobile-tray-create-cancel");
  const trayCreateSubmitBtn = document.getElementById("mobile-tray-create-submit");
  const ledgerControlsEl = document.getElementById("mobile-ledger-controls");
  const ledgerStatusTabsEl = document.getElementById("mobile-ledger-status-tabs");
  const ledgerAddToggleBtn = document.getElementById("mobile-ledger-add-toggle");
  const ledgerAddPanelEl = document.getElementById("mobile-ledger-add-panel");
  const ledgerAddTitleInput = document.getElementById("mobile-ledger-add-title");
  const ledgerAddDetailsInput = document.getElementById("mobile-ledger-add-details");
  const ledgerAddRepoSelect = document.getElementById("mobile-ledger-add-repo");
  const ledgerAddBranchInput = document.getElementById("mobile-ledger-add-branch");
  const ledgerAddScoreInput = document.getElementById("mobile-ledger-add-score");
  const ledgerAddCancelBtn = document.getElementById("mobile-ledger-add-cancel");
  const ledgerAddSubmitBtn = document.getElementById("mobile-ledger-add-submit");

  const newSheet = document.getElementById("mobile-new-sheet");
  const newCloseBtn = document.getElementById("mobile-new-close-btn");
  const newLedgerBannerEl = document.getElementById("mobile-new-ledger-banner");
  const newLedgerTextEl = document.getElementById("mobile-new-ledger-text");
  const newLedgerClearBtn = document.getElementById("mobile-new-ledger-clear");
  const providerPickerEl = document.getElementById("mobile-provider-picker");
  const discussionFieldsEl = document.getElementById("mobile-discussion-fields");
  const discussionWorkspaceInput = document.getElementById("mobile-discussion-workspace");
  const discussionWorkspaceHintEl = document.getElementById("mobile-discussion-workspace-hint");
  const discussionModeEl = document.getElementById("mobile-discussion-mode");
  const discussionSynthesisFieldsEl = document.getElementById("mobile-discussion-synthesis-fields");
  const discussionManagerEl = document.getElementById("mobile-discussion-manager");
  const discussionContributorsEl = document.getElementById("mobile-discussion-contributors");
  const discussionContributorsErrorEl = document.getElementById("mobile-discussion-contributors-error");
  const discussionIterativeFieldsEl = document.getElementById("mobile-discussion-iterative-fields");
  const discussionParticipantsEl = document.getElementById("mobile-discussion-participants");
  const discussionAutopilotInput = document.getElementById("mobile-discussion-autopilot");
  const discussionImplementerWrapEl = document.getElementById("mobile-discussion-implementer-wrap");
  const discussionImplementerEl = document.getElementById("mobile-discussion-implementer");
  const trayFieldGroupEl = document.getElementById("mobile-tray-field-group");
  const trayModePickerEl = document.getElementById("mobile-tray-mode-picker");
  const existingTrayFieldsEl = document.getElementById("mobile-existing-tray-fields");
  const newTrayFieldsEl = document.getElementById("mobile-new-tray-fields");
  const trayFilterInput = document.getElementById("mobile-tray-filter");
  const trayListEl = document.getElementById("mobile-tray-list");
  const newTrayRepoSelect = document.getElementById("mobile-new-tray-repo");
  const newTrayBranchInput = document.getElementById("mobile-new-tray-branch");
  const newTrayPreviewEl = document.getElementById("mobile-new-tray-preview");
  const newTrayEmptyEl = document.getElementById("mobile-new-tray-empty");
  const initialPromptLabelEl = document.getElementById("mobile-initial-prompt-label");
  const initialPromptInput = document.getElementById("mobile-initial-prompt");
  const launchBtn = document.getElementById("mobile-launch-btn");

  const handoffSheet = document.getElementById("mobile-handoff-sheet");
  const handoffCloseBtn = document.getElementById("mobile-handoff-close-btn");
  const handoffTopicEl = document.getElementById("mobile-handoff-topic");
  const handoffWorkspaceEl = document.getElementById("mobile-handoff-workspace");
  const handoffStaleEl = document.getElementById("mobile-handoff-stale");
  const handoffStaleTextEl = document.getElementById("mobile-handoff-stale-text");
  const handoffRefreshBtn = document.getElementById("mobile-handoff-refresh-btn");
  const handoffProvidersEl = document.getElementById("mobile-handoff-providers");
  const handoffReplaceWrapEl = document.getElementById("mobile-handoff-replace-wrap");
  const handoffReplaceCheckbox = document.getElementById("mobile-handoff-replace");
  const handoffReplaceTextEl = document.getElementById("mobile-handoff-replace-text");
  const handoffPromptInput = document.getElementById("mobile-handoff-prompt");
  const handoffSubmitBtn = document.getElementById("mobile-handoff-submit-btn");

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
  const knownPaneSizes = new Map();
  const paneRawModeOverrides = new Map();

  let socket = null;
  let reconnectTimer = null;
  let reconnectDelayMs = 600;
  let connectionState = "connecting";
  let latestStatus = null;
  let hostResources = { cpuPercent: null, memoryPercent: null };
  const MOBILE_CLIENT_TAB_ID = Math.random().toString(36).slice(2, 10);
  let selectedSessionId = null;
  let selectedDiscussionId = null;
  let selectedDiscussionSeenInStatus = false;
  let mobileReconnectSyncPending = false;
  let mobileAuthorityPending = true;
  let activeDiscussionDetail = null;
  let mobileDiscussionElapsedTimer = null;
  let discussionTranscriptExpanded = false;
  let discussionTranscriptLoading = false;
  let mobileTranscriptRetryOnOpen = false;
  let mobileTranscriptLoadedTurnCount = 0;
  let mobileTranscriptRequestCounter = 0;
  let pendingMobileTranscriptRequest = null;
  let discussionTranscriptState = {
    discussionId: null,
    totalTurns: 0,
    nextIndex: 0,
    nextProseByteOffset: 0,
    nextAuxContinuation: false,
    nextAuxByteOffset: 0,
    hasMore: false,
    turns: [],
  };
  let pendingDiscussionScrollTurn = null;
  let highlightedDiscussionTurn = null;
  let mobileDecisionsLoading = false;
  let mobileDecisionsRequestCounter = 0;
  let pendingMobileDecisionsRequest = null;
  let mobileDecisionsPagination = {
    discussionId: null,
    summaryRevision: 0,
    fullById: new Map(),
    previewBaselineById: new Map(),
    orderByIndex: new Map(),
    coveredIndices: new Set(),
    nextIndex: 0,
    nextOptionIndex: 0,
    nextField: "",
    nextByteOffset: 0,
    hasMore: false,
    totalDecisions: 0,
  };
  let destinationInvalidated = null;
  let mobileDraftRestoredForCurrentTarget = true;
  let unboundPreAuthorityInputCleared = false;
  let mobileInitialSelectionDone = false;
  let mobileNavigationEpoch = 0;
  let mobileDestinationEpoch = 0;
  let mobileExplicitNavigationEpoch = 0;
  let lastAuthoritativeOpenDiscussionId = null;
  let mobileHandoffPromptRequestCounter = 0;
  let pendingMobileHandoffPromptLoad = null;
  const MAX_HANDOFF_PROMPT_BYTES = 120 * 1024;
  const selectedDecisionsByDiscussionId = new Map();
  let activeMobileDecisions = new Map();
  const mobileDiscussionNoticeById = new Map();
  const mobileDraftsByTarget = new Map();
  const lastAckedDiscussionRev = new Map();

  function utf8ByteLength(value) {
    return encoder.encode(String(value || "")).length;
  }

  function resetMobileDecisionsPagination(discussionId, summaryRevision = 0) {
    mobileDecisionsPagination = {
      discussionId: discussionId || null,
      summaryRevision: Number(summaryRevision || 0),
      fullById: new Map(),
      previewBaselineById: new Map(),
      orderByIndex: new Map(),
      coveredIndices: new Set(),
      nextIndex: 0,
      nextOptionIndex: 0,
      nextField: "",
      nextByteOffset: 0,
      hasMore: false,
      totalDecisions: 0,
    };
  }

  function recordMobileDecisionPreviewBaseline(dec) {
    if (!dec || !dec.id || mobileDecisionsPagination.previewBaselineById.has(dec.id)) {
      return;
    }
    const hasPreviewTotal = dec.totalOptions !== undefined && dec.totalOptions !== null &&
      Number.isInteger(Number(dec.totalOptions)) && Number(dec.totalOptions) >= 0;
    const previewTotal = hasPreviewTotal
      ? Number(dec.totalOptions)
      : ((!dec.optionsTruncated && !dec.optionsElided && Array.isArray(dec.options))
          ? dec.options.length
          : null);
    mobileDecisionsPagination.previewBaselineById.set(dec.id, {
      knownTotalOptions: previewTotal,
      exactQuestion: !dec.textTruncated && typeof dec.question === "string" ? dec.question : null,
      exactRecommendation: !dec.textTruncated && typeof dec.recommendation === "string"
        ? dec.recommendation
        : null,
    });
  }

  function mergeMobileDecisionOptions(
    existingDec,
    incomingDec,
    fromDecisionsPage = false,
    continuationContext = null,
    previewBaseline = null,
  ) {
    const optStart = Number(incomingDec.optionStartIndex || 0);
    const incomingOpts = Array.isArray(incomingDec.options) ? incomingDec.options : [];
    const incomingTokens = Array.isArray(incomingDec.optionTokens) ? incomingDec.optionTokens : [];
    const hasDeclaredTotal = incomingDec.totalOptions !== undefined && incomingDec.totalOptions !== null;
    const declaredTotalOpts = hasDeclaredTotal ? Number(incomingDec.totalOptions) : NaN;
    const prevKnownTotal = existingDec && Number.isInteger(existingDec._knownTotalOptions)
      ? existingDec._knownTotalOptions
      : null;
    const baselineKnownTotal = previewBaseline && Number.isInteger(previewBaseline.knownTotalOptions)
      ? previewBaseline.knownTotalOptions
      : null;
    const expectedKnownTotal = prevKnownTotal !== null ? prevKnownTotal : baselineKnownTotal;
    const qOffset = Number(incomingDec.questionByteOffset || 0);
    const rOffset = Number(incomingDec.recommendationByteOffset || 0);
    const optByteOffset = Number(incomingDec.optionByteOffset || 0);
    const optTotalBytes = Number(incomingDec.optionTotalBytes || 0);
    const qTotalBytes = Number(incomingDec.questionTotalBytes || 0);
    const rTotalBytes = Number(incomingDec.recommendationTotalBytes || 0);
    const qLen = utf8ByteLength(incomingDec.question || "");
    const rLen = utf8ByteLength(incomingDec.recommendation || "");

    let inconsistent = false;
    const reqField = (continuationContext && continuationContext.fromField) || "";
    const reqOptIdx = Number((continuationContext && continuationContext.fromOptionIndex) || 0);
    const isOptionStream = fromDecisionsPage && (reqField === "option" || optByteOffset > 0);
    const isWholeOptionContinuation = fromDecisionsPage && !isOptionStream && (reqOptIdx > 0 || optStart > 0);
    const isQuestionStream = fromDecisionsPage && (reqField === "question" || qOffset > 0);
    const isRecommendationStream = fromDecisionsPage && (reqField === "recommendation" || rOffset > 0);

    if (fromDecisionsPage) {
      if (hasDeclaredTotal && (!Number.isInteger(declaredTotalOpts) || declaredTotalOpts < 0)) {
        inconsistent = true;
      }
      // R14-M1 + R15-M1: Option cardinality must remain immutable from preview through final option.
      if (expectedKnownTotal !== null && hasDeclaredTotal && declaredTotalOpts !== expectedKnownTotal) {
        inconsistent = true;
      }
      // R14-M1 + R15-M1: Enforce strict serializer field ownership during single-field streaming
      // and whole-option continuations.
      if (isOptionStream) {
        if (!existingDec || qLen > 0 || rLen > 0 ||
            qOffset !== 0 || qTotalBytes !== 0 ||
            rOffset !== 0 || rTotalBytes !== 0 ||
            Boolean(incomingDec.textTruncated)) {
          inconsistent = true;
        }
      } else if (isWholeOptionContinuation) {
        if (!existingDec || qOffset !== 0 || qTotalBytes !== 0 ||
            rOffset !== 0 || rTotalBytes !== 0 ||
            Boolean(incomingDec.textTruncated) ||
            (reqOptIdx > 0 && optStart !== reqOptIdx) ||
            (qLen > 0 && incomingDec.question !== (existingDec.question || "")) ||
            (rLen > 0 && incomingDec.recommendation !== (existingDec.recommendation || ""))) {
          inconsistent = true;
        }
      } else if (isQuestionStream) {
        if (rLen > 0 || rOffset !== 0 || rTotalBytes !== 0 ||
            incomingOpts.length > 0 || incomingTokens.length > 0 ||
            optStart !== 0 || optByteOffset !== 0 || optTotalBytes !== 0) {
          inconsistent = true;
        }
      } else if (isRecommendationStream) {
        if (!existingDec || qLen > 0 || qOffset !== 0 || qTotalBytes !== 0 ||
            incomingOpts.length > 0 || incomingTokens.length > 0 ||
            optStart !== 0 || optByteOffset !== 0 || optTotalBytes !== 0) {
          inconsistent = true;
        }
        if (rOffset === 0 && utf8ByteLength(existingDec ? (existingDec.recommendation || "") : "") > 0) {
          inconsistent = true;
        }
      }
    }

    const totalOpts = expectedKnownTotal !== null
      ? expectedKnownTotal
      : (hasDeclaredTotal && Number.isInteger(declaredTotalOpts) && declaredTotalOpts >= 0
          ? declaredTotalOpts
          : (optStart + incomingOpts.length));

    const prevQTotalBytes = existingDec ? Number(existingDec._qTotalBytes || 0) : 0;
    const prevRTotalBytes = existingDec ? Number(existingDec._rTotalBytes || 0) : 0;
    const optionTotalBytesByIndex = existingDec && existingDec._optionTotalBytesByIndex
      ? { ...existingDec._optionTotalBytesByIndex }
      : {};
    let mergedQuestion = existingDec ? (existingDec.question || "") : "";
    let trackedQTotalBytes = prevQTotalBytes;
    if (qOffset > 0) {
      const qChunkBytes = qLen;
      const nextQEnd = qOffset + qChunkBytes;
      if (!existingDec || qChunkBytes <= 0 || qTotalBytes <= 0 ||
          qOffset !== utf8ByteLength(mergedQuestion) ||
          (prevQTotalBytes > 0 && qTotalBytes !== prevQTotalBytes) ||
          nextQEnd > qTotalBytes) {
        inconsistent = true;
      } else {
        mergedQuestion = `${mergedQuestion}${incomingDec.question}`;
        trackedQTotalBytes = qTotalBytes;
      }
    } else if (incomingDec.question) {
      if (fromDecisionsPage && existingDec && existingDec.loadedFromDecisionsPage &&
          incomingDec.question !== (existingDec.question || "")) {
        inconsistent = true;
      } else if (optStart > 0 && existingDec && existingDec.question &&
          incomingDec.question !== existingDec.question) {
        inconsistent = true;
      } else if (qTotalBytes > 0 && qLen > qTotalBytes) {
        inconsistent = true;
      } else {
        mergedQuestion = incomingDec.question;
        if (qTotalBytes > 0) {
          trackedQTotalBytes = qTotalBytes;
        }
      }
    }

    let mergedRec = existingDec ? (existingDec.recommendation || "") : "";
    let trackedRTotalBytes = prevRTotalBytes;
    if (rOffset > 0) {
      const rChunkBytes = rLen;
      const nextREnd = rOffset + rChunkBytes;
      if (!existingDec || rChunkBytes <= 0 || rTotalBytes <= 0 ||
          rOffset !== utf8ByteLength(mergedRec) ||
          (prevRTotalBytes > 0 && rTotalBytes !== prevRTotalBytes) ||
          nextREnd > rTotalBytes) {
        inconsistent = true;
      } else {
        mergedRec = `${mergedRec}${incomingDec.recommendation}`;
        trackedRTotalBytes = rTotalBytes;
      }
    } else if (incomingDec.recommendation) {
      const allowedRecTransition = isRecommendationStream && existingDec &&
        utf8ByteLength(existingDec.recommendation || "") === 0;
      if (fromDecisionsPage && existingDec && existingDec.loadedFromDecisionsPage &&
          !allowedRecTransition && incomingDec.recommendation !== (existingDec.recommendation || "")) {
        inconsistent = true;
      } else if (rTotalBytes > 0 && rLen > rTotalBytes) {
        inconsistent = true;
      } else {
        mergedRec = incomingDec.recommendation;
        if (rTotalBytes > 0) {
          trackedRTotalBytes = rTotalBytes;
        }
      }
    }

    const partialOpts = new Set(
      existingDec && existingDec.partialOptionIndices ? existingDec.partialOptionIndices : [],
    );
    const mergedOpts = existingDec && Array.isArray(existingDec.options)
      ? existingDec.options.slice()
      : [];
    const mergedTokens = existingDec && Array.isArray(existingDec.optionTokens)
      ? existingDec.optionTokens.slice()
      : [];

    if (fromDecisionsPage) {
      if (incomingTokens.length > 0 && incomingTokens.length !== incomingOpts.length) {
        inconsistent = true;
      }
      if ((optStart + incomingOpts.length) > totalOpts) {
        inconsistent = true;
      }
      const qPartialNow = qTotalBytes > 0 && (qOffset + qLen) < qTotalBytes;
      const rPartialNow = rTotalBytes > 0 && (rOffset + rLen) < rTotalBytes;
      if (qPartialNow && (incomingOpts.length > 0 || rLen > 0)) {
        inconsistent = true;
      }
      if (rPartialNow && incomingOpts.length > 0) {
        inconsistent = true;
      }
      // R15-M1: Verify complete (non-truncated) preview question/recommendation against
      // incoming decision pages so an option-elided preview cannot be contradicted on page 1.
      if (previewBaseline) {
        if (previewBaseline.exactQuestion !== null) {
          if (qTotalBytes > 0) {
            const expectedQBytes = utf8ByteLength(previewBaseline.exactQuestion);
            if (qTotalBytes !== expectedQBytes ||
                (qPartialNow && !previewBaseline.exactQuestion.startsWith(mergedQuestion)) ||
                (!qPartialNow && mergedQuestion !== previewBaseline.exactQuestion)) {
              inconsistent = true;
            }
          } else if (!isOptionStream && !isWholeOptionContinuation && !isRecommendationStream &&
                     mergedQuestion !== previewBaseline.exactQuestion) {
            inconsistent = true;
          }
        }
        if (previewBaseline.exactRecommendation !== null) {
          if (rTotalBytes > 0) {
            const expectedRBytes = utf8ByteLength(previewBaseline.exactRecommendation);
            if (rTotalBytes !== expectedRBytes ||
                (rPartialNow && !previewBaseline.exactRecommendation.startsWith(mergedRec)) ||
                (!rPartialNow && mergedRec !== previewBaseline.exactRecommendation)) {
              inconsistent = true;
            }
          } else if (!isOptionStream && !isWholeOptionContinuation && !isQuestionStream &&
                     !qPartialNow && mergedRec !== previewBaseline.exactRecommendation) {
            inconsistent = true;
          }
        }
      }
    }

    if (optByteOffset > 0) {
      const existingOpt = mergedOpts[optStart] || "";
      const existingToken = typeof mergedTokens[optStart] === "string"
        ? mergedTokens[optStart]
        : "";
      const incomingOptChunk = incomingOpts.length > 0 ? String(incomingOpts[0] || "") : "";
      const incomingOptBytes = utf8ByteLength(incomingOptChunk);
      const incomingToken = typeof incomingTokens[0] === "string" ? incomingTokens[0] : "";
      const prevOptTotal = Number(optionTotalBytesByIndex[optStart] || 0);
      const nextOptEnd = optByteOffset + incomingOptBytes;
      const contiguousOffset = existingDec !== null &&
        optByteOffset === utf8ByteLength(existingOpt);
      // R10-M5 + R11-M2 + R13-M2: Continuation chunks must follow the serializer's single-option
      // byte-streaming contract, have no options after optStart, and make strict byte progress
      // with non-zero consistent optionTotalBytes and identical non-empty tokens.
      const tokenMatches = Boolean(existingToken) && Boolean(incomingToken) &&
        existingToken === incomingToken;
      const totalBytesConsistent = optTotalBytes > 0 &&
        (prevOptTotal === 0 || optTotalBytes === prevOptTotal) &&
        nextOptEnd <= optTotalBytes;
      if (incomingOpts.length !== 1 || mergedOpts.length !== optStart + 1 ||
          incomingOptBytes <= 0 || !contiguousOffset ||
          !tokenMatches || !totalBytesConsistent) {
        inconsistent = true;
        mergedOpts[optStart] = "";
        mergedTokens[optStart] = "";
        partialOpts.add(optStart);
      } else {
        mergedOpts[optStart] = `${existingOpt}${incomingOptChunk}`;
        mergedTokens[optStart] = incomingToken;
        optionTotalBytesByIndex[optStart] = optTotalBytes;
        if (nextOptEnd < optTotalBytes) {
          partialOpts.add(optStart);
        } else {
          partialOpts.delete(optStart);
        }
      }
    } else if (incomingOpts.length > 0) {
      if (fromDecisionsPage) {
        if (optStart < 0 || optStart > mergedOpts.length) {
          inconsistent = true;
        }
        // R15-M1: Once a decision is loaded via paginated pages, whole-option delivery must be
        // strictly append-only (never rewinding to overwrite previously loaded completed options).
        if (existingDec && existingDec.loadedFromDecisionsPage && optStart !== mergedOpts.length) {
          inconsistent = true;
        }
        for (const pIdx of partialOpts) {
          if (pIdx < optStart || (optTotalBytes > 0 && pIdx !== optStart)) {
            inconsistent = true;
          }
        }
        // R13-M2: Single-option byte-streaming contract — when optionTotalBytes is set,
        // the page must deliver only that option and never append subsequent options after it.
        if (optTotalBytes > 0 && (incomingOpts.length !== 1 || mergedOpts.length > optStart + 1)) {
          inconsistent = true;
        }
      }
      if (optStart === 0 && !existingDec) {
        mergedOpts.length = 0;
        mergedTokens.length = 0;
      }
      for (let k = 0; k < incomingOpts.length; ++k) {
        const optIdx = optStart + k;
        const incomingToken = typeof incomingTokens[k] === "string"
          ? incomingTokens[k]
          : "";
        if (fromDecisionsPage && optIdx < mergedOpts.length && !partialOpts.has(optIdx)) {
          const prevTok = typeof mergedTokens[optIdx] === "string" ? mergedTokens[optIdx] : "";
          if (mergedOpts[optIdx] !== incomingOpts[k] ||
              (prevTok && incomingToken && prevTok !== incomingToken)) {
            inconsistent = true;
          }
        }
        mergedOpts[optIdx] = incomingOpts[k];
        mergedTokens[optIdx] = incomingToken;
        if (k === 0 && optTotalBytes > 0) {
          const firstChunkBytes = utf8ByteLength(incomingOpts[0]);
          if (firstChunkBytes > optTotalBytes ||
              (firstChunkBytes < optTotalBytes && !incomingToken)) {
            inconsistent = true;
            partialOpts.add(optStart);
          } else {
            optionTotalBytesByIndex[optStart] = optTotalBytes;
            if (firstChunkBytes < optTotalBytes) {
              partialOpts.add(optStart);
            } else {
              partialOpts.delete(optStart);
            }
          }
        } else {
          partialOpts.delete(optIdx);
        }
      }
    }
    if (fromDecisionsPage && partialOpts.size > 0) {
      // R13-M2: An incomplete option must be the sole partial option and the final loaded option.
      if (partialOpts.size !== 1 || !partialOpts.has(mergedOpts.length - 1)) {
        inconsistent = true;
      }
    }

    const effectiveTotal = Math.max(totalOpts, mergedOpts.length);
    const qIncomplete = qTotalBytes > 0 && (qOffset + utf8ByteLength(incomingDec.question)) < qTotalBytes;
    const rIncomplete = rTotalBytes > 0 && (rOffset + utf8ByteLength(incomingDec.recommendation)) < rTotalBytes;
    const textTruncated = inconsistent || Boolean(incomingDec.textTruncated) || qIncomplete || rIncomplete;
    const loadedFromDecisionsPage = inconsistent
      ? false
      : (Boolean(fromDecisionsPage) || Boolean(existingDec && existingDec.loadedFromDecisionsPage));
    const optionsElided = inconsistent
      ? true
      : (fromDecisionsPage
          ? false
          : (Boolean(incomingDec.optionsElided) || Boolean(existingDec && existingDec.optionsElided)));
    const optsTruncated = inconsistent ||
      Boolean(incomingDec.optionsTruncated) ||
      optionsElided ||
      partialOpts.size > 0 ||
      mergedOpts.length < effectiveTotal;
    return {
      ...(existingDec || {}),
      ...incomingDec,
      question: mergedQuestion,
      recommendation: mergedRec,
      options: mergedOpts,
      optionTokens: mergedTokens,
      partialOptionIndices: Array.from(partialOpts),
      optionStartIndex: 0,
      totalOptions: effectiveTotal,
      textTruncated,
      optionsElided,
      optionsTruncated: optsTruncated,
      loadedFromDecisionsPage,
      _qTotalBytes: trackedQTotalBytes,
      _rTotalBytes: trackedRTotalBytes,
      _optionTotalBytesByIndex: optionTotalBytesByIndex,
      _knownTotalOptions: totalOpts,
      _inconsistent: inconsistent,
    };
  }

  function rebuildMobilePaginatedDecisions(previewDecisions) {
    const out = [];
    const seen = new Set();
    const orderedEntries = Array.from(mobileDecisionsPagination.orderByIndex.entries()).sort(
      (a, b) => a[0] - b[0],
    );
    for (const [, decId] of orderedEntries) {
      const full = mobileDecisionsPagination.fullById.get(decId);
      if (full && !seen.has(decId)) {
        seen.add(decId);
        out.push(full);
      }
    }
    for (const dec of (Array.isArray(previewDecisions) ? previewDecisions : [])) {
      if (!dec || !dec.id || seen.has(dec.id)) {
        continue;
      }
      seen.add(dec.id);
      out.push(mobileDecisionsPagination.fullById.get(dec.id) || dec);
    }
    return out;
  }

  function computeMobileDecisionsCursor(totalDecisions) {
    const total = Math.max(0, Number(totalDecisions || 0));
    if (mobileDecisionsPagination.nextOptionIndex > 0 || mobileDecisionsPagination.nextField ||
        mobileDecisionsPagination.nextByteOffset > 0) {
      return {
        fromIndex: mobileDecisionsPagination.nextIndex,
        fromOptionIndex: mobileDecisionsPagination.nextOptionIndex,
        fromField: mobileDecisionsPagination.nextField || "",
        fromByteOffset: mobileDecisionsPagination.nextByteOffset || 0,
        hasMore: true,
      };
    }
    let firstUncovered = 0;
    while (firstUncovered < total && mobileDecisionsPagination.coveredIndices.has(firstUncovered)) {
      ++firstUncovered;
    }
    return {
      fromIndex: firstUncovered,
      fromOptionIndex: 0,
      fromField: "",
      fromByteOffset: 0,
      hasMore: firstUncovered < total,
    };
  }

  function reconcileMobileSelectedDecisionOption(selectedDecisions, id, entry, matched) {
    if (!entry || !Number.isInteger(entry.optionIndex) || entry.optionIndex < 0) {
      return false;
    }
    const opts = Array.isArray(matched.options) ? matched.options : [];
    const tokens = Array.isArray(matched.optionTokens) ? matched.optionTokens : [];
    if (entry.optionIndex >= opts.length) {
      selectedDecisions.delete(id);
      return true;
    }
    const nextToken = typeof tokens[entry.optionIndex] === "string"
      ? tokens[entry.optionIndex]
      : "";
    const prevToken = typeof entry.optionToken === "string" ? entry.optionToken : "";
    const matchedElidedPreview = Boolean(matched.optionsElided) ||
      (Boolean(matched.optionsTruncated) && !matched.loadedFromDecisionsPage);
    if (prevToken || nextToken) {
      if (prevToken !== nextToken) {
        selectedDecisions.delete(id);
        return true;
      }
    } else if (!entry.wasTruncated && !matchedElidedPreview && entry.label &&
               entry.label !== opts[entry.optionIndex]) {
      selectedDecisions.delete(id);
      return true;
    }
    if (!matchedElidedPreview || !entry.label) {
      entry.label = opts[entry.optionIndex];
    }
    entry.optionToken = nextToken || prevToken;
    entry.wasTruncated = Boolean(matched.optionsTruncated) && !entry.label;
    return false;
  }

  function isIncompleteQueueStatus(status) {
    return Boolean(status?.statusTruncated || !status?.agentQueue || status.agentQueue.sessionsTruncated);
  }
  const MOBILE_PROVIDER_ORDER = ["antigravity", "codex", "claude"];
  let selectedDiscussionMode = "synthesis";
  let selectedDiscussionManager = "antigravity";
  let selectedDiscussionContributors = new Set(["antigravity", "codex"]);
  let selectedDiscussionParticipants = "antigravity,codex";
  let selectedDiscussionAutopilot = true;
  let selectedDiscussionImplementer = "";
  let mobileHandoffProvider = "";
  let mobileHandoffTarget = null;
  let mobileHandoffRequestCounter = 0;
  let pendingMobileHandoff = null;
  let pendingConfirmedMobileHandoffSessionId = null;
  let mobileNudgeRequestCounter = 0;
  let pendingMobileNudge = null;
  let armedMobileArchive = null;
  let lastUnresolvedMobileArchiveKey = null;
  let selectedPaneRef = null;
  let queueSheetTab = "agents";
  const initialDeepLinkSessionId = new URLSearchParams(window.location.search).get("session") || null;
  let pendingDeepLinkSession = initialDeepLinkSessionId
    ? { sessionId: initialDeepLinkSessionId, explicitNavigationEpoch: 0 }
    : null;
  // R15-H1: Track every outstanding pointer and keyboard Send activation independently so
  // overlapping mixed-input presses can never overwrite or authorize a stale activation.
  const activePointerSendGestures = new Map();
  const activeKeyboardSendGestures = new Map();
  const releasedSendActivations = [];
  let authorizedClickSubmit = null;
  let lastRejectedClickEpoch = null;
  let suppressedSubmitEpoch = null;
  let pendingLaunchBaselineIds = null;
  let pendingLaunchProvider = null;
  let pendingShellLaunch = null;
  let activeMountedKey = null;
  let rawKeyboardMode = false;
  let selectMode = false;
  let mobileSelectionState = null;
  let selectedProvider = "codex";
  let selectedTrayKey = "";
  let newSheetTrayMode = "existing";
  let trayCreatePanelOpen = false;
  let repoNicknamesPanelOpen = false;
  let pendingTrayConfirm = null;
  let lastTrayCreateReposSig = null;
  let lastNewTrayReposSig = null;
  let lastLedgerAddReposSig = null;
  let lastRepoNicknamesPanelSig = null;
  let ledgerItems = [];
  let ledgerStatusFilter = "open";
  let ledgerAddPanelOpen = false;
  let mobileScoringLedgerId = null;
  let pendingDispatchLedgerItem = null;
  let lastLedgerNotice = "";
  let wasTrayOpRunning = false;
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
    ctrlo: "\x0f",
    ctrlr: "\x12",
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
    if (payload?.action === "archive" && armedMobileArchive === null) {
      lastUnresolvedMobileArchiveKey = null;
    }
    if (!socket || socket.readyState !== WebSocket.OPEN) {
      return;
    }
    socket.send(encoder.encode(`${BrowserToBridgeDiscriminator.AGENT_ACTION}${JSON.stringify(payload)}`));
  }

  function sendClipboardAction(payload) {
    if (!socket || socket.readyState !== WebSocket.OPEN) {
      return;
    }
    socket.send(encoder.encode(`${BrowserToBridgeDiscriminator.CLIPBOARD_ACTION}${JSON.stringify(payload)}`));
  }

  function sendLedgerAction(payload) {
    if (!socket || socket.readyState !== WebSocket.OPEN) {
      return;
    }
    socket.send(encoder.encode(`${BrowserToBridgeDiscriminator.LEDGER_ACTION}${JSON.stringify(payload)}`));
  }

  function sendDiscussionAction(payload) {
    if (payload?.action === "archive" && armedMobileArchive === null) {
      lastUnresolvedMobileArchiveKey = null;
    }
    if (!socket || socket.readyState !== WebSocket.OPEN) {
      return false;
    }
    try {
      socket.send(
        encoder.encode(`${BrowserToBridgeDiscriminator.DISCUSSION_ACTION}${JSON.stringify(payload)}`),
      );
      return true;
    } catch (_) {
      return false;
    }
  }

  const USER_ACTIVITY_THROTTLE_MS = 5000;
  const USER_ACTIVITY_PENDING_MAX_AGE_MS = 30000;
  const USER_ACTIVITY_EVENTS = [
    "pointerdown",
    "touchstart",
    "click",
    "keydown",
    "beforeinput",
    "input",
    "paste",
  ];
  let lastUserActivitySentAt = -Infinity;
  let lastLocalUserActivityAt = -Infinity;
  let pendingUserActivity = false;
  let userActivityTimer = null;

  function sendUserActivity() {
    if (!socket || socket.readyState !== WebSocket.OPEN) {
      pendingUserActivity = true;
      return false;
    }
    if (userActivityTimer !== null) {
      clearTimeout(userActivityTimer);
      userActivityTimer = null;
    }
    pendingUserActivity = false;
    lastUserActivitySentAt = performance.now();
    socket.send(encoder.encode(BrowserToBridgeDiscriminator.USER_ACTIVITY));
    return true;
  }

  function flushPendingUserActivity() {
    if (
      pendingUserActivity &&
      performance.now() - lastLocalUserActivityAt <= USER_ACTIVITY_PENDING_MAX_AGE_MS
    ) {
      sendUserActivity();
      return;
    }
    pendingUserActivity = false;
  }

  function noteUserActivity(event) {
    if (event && event.isTrusted === false) {
      return;
    }
    const now = performance.now();
    lastLocalUserActivityAt = now;
    const elapsed = now - lastUserActivitySentAt;
    if (!socket || socket.readyState !== WebSocket.OPEN) {
      pendingUserActivity = true;
      return;
    }
    if (elapsed >= USER_ACTIVITY_THROTTLE_MS) {
      sendUserActivity();
      return;
    }
    pendingUserActivity = true;
    if (userActivityTimer === null) {
      userActivityTimer = setTimeout(() => {
        userActivityTimer = null;
        if (pendingUserActivity) {
          sendUserActivity();
        }
      }, Math.max(0, USER_ACTIVITY_THROTTLE_MS - elapsed));
    }
  }

  for (const eventType of USER_ACTIVITY_EVENTS) {
    window.addEventListener(eventType, noteUserActivity, { capture: true, passive: true });
  }

  function sendPaneInput(trayKey, paneId, data) {
    if (!socket || socket.readyState !== WebSocket.OPEN || !trayKey || !paneId) {
      return;
    }
    if (mobileAuthorityPending || destinationInvalidated !== null || selectedDiscussionId !== null) {
      return;
    }
    const target = activePaneTarget();
    if (!target || target.trayKey !== trayKey || String(target.paneId) !== String(paneId) ||
        isNonWritableAgentTarget(target)) {
      return;
    }
    claimActivePaneSize();
    if (target.session) {
      sendAgentAction({
        action: "sendInput",
        sessionId: target.session.id,
        initialPrompt: data,
      });
      return;
    }
    if (!target.pane || target.pane.agentSessionId) {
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
    recordKnownPaneSize(record.trayKey, record.paneId, record.terminal.rows, record.terminal.cols);
    socket.send(body);
  }

  function syncTerminalInputMode(record) {
    const helper = record?.element?.querySelector(".xterm-helper-textarea");
    if (!helper) {
      return;
    }
    helper.setAttribute("autocapitalize", "off");
    helper.setAttribute("autocorrect", "off");
    helper.setAttribute("autocomplete", "off");
    helper.setAttribute("spellcheck", "false");
    if (rawKeyboardMode) {
      helper.removeAttribute("readonly");
      helper.removeAttribute("inputmode");
    } else {
      helper.setAttribute("readonly", "readonly");
      helper.setAttribute("inputmode", "none");
    }
  }

  function isLiveAgentSessionForPane(session, pane) {
    if (!session || session.kind === "discussion") {
      return false;
    }
    if (session.state === "closed" || session.state === "archived") {
      return false;
    }
    if (session.state === "action" &&
        String(session.reason || "").toLowerCase().includes("interrupt")) {
      return false;
    }
    if (!pane || !pane.busy || pane.agentSessionId !== session.id) {
      return false;
    }
    return true;
  }

  function isSyncingAgentPaneTarget(target) {
    return Boolean(target && !target.session && target.pane && target.pane.agentSessionId);
  }

  function isInactiveAgentTarget(target) {
    return Boolean(target && target.inactiveAgent);
  }

  function isNonWritableAgentTarget(target) {
    return isSyncingAgentPaneTarget(target) || isInactiveAgentTarget(target);
  }

  function defaultRawModeForTarget(target) {
    return Boolean(target && !target.session && target.pane && !target.pane.agentSessionId);
  }

  function desiredRawModeForTarget(target) {
    if (!target || isNonWritableAgentTarget(target)) {
      return false;
    }
    const key = paneMapKey(target.trayKey, target.paneId);
    if (paneRawModeOverrides.has(key)) {
      return paneRawModeOverrides.get(key);
    }
    return defaultRawModeForTarget(target);
  }

  function syncComposeInputAttributes(target) {
    const isShell = Boolean(target && !target.session && target.pane && !target.pane.agentSessionId);
    if (isShell) {
      composeInput.setAttribute("autocapitalize", "off");
      composeInput.setAttribute("autocorrect", "off");
      composeInput.setAttribute("autocomplete", "off");
      composeInput.setAttribute("spellcheck", "false");
    } else {
      composeInput.removeAttribute("autocapitalize");
      composeInput.removeAttribute("autocorrect");
      composeInput.removeAttribute("autocomplete");
      composeInput.removeAttribute("spellcheck");
    }
  }

  function applyKeyboardMode(nextRawMode, options = {}) {
    const { focus = false } = options;
    const changed = rawKeyboardMode !== nextRawMode;
    rawKeyboardMode = nextRawMode;
    kbdModeBtn.setAttribute("aria-pressed", String(rawKeyboardMode));
    composeForm.hidden = rawKeyboardMode;
    for (const record of paneTerminals.values()) {
      syncTerminalInputMode(record);
    }
    if (focus) {
      if (rawKeyboardMode) {
        const target = activePaneTarget();
        if (target) {
          ensurePaneRecord(target.trayKey, target.paneId).terminal.focus();
        }
      } else {
        composeInput.focus();
      }
    }
    if (changed) {
      scheduleFit(80);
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
      if (activeMountedKey === record.key && !mobileAuthorityPending &&
          destinationInvalidated === null && !isNonWritableAgentTarget(activePaneTarget()) &&
          (rawKeyboardMode || data.startsWith("\x1b[<"))) {
        sendPaneInput(record.trayKey, record.paneId, data);
      }
    });
    terminal.onScroll(() => {
      if (activeMountedKey === record.key) {
        updateScrollBottomButton(record);
        if (mobileSelectionState && mobileSelectionState.recordKey === record.key) {
          renderMobileSelectionUi(record);
        }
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

  function traysList() {
    return latestStatus?.trays || [];
  }

  function repositoriesList() {
    return latestStatus?.repositories || [];
  }

  function repositoryNicknamesMap() {
    const map = latestStatus?.repositoryNicknames;
    return map && typeof map === "object" ? map : {};
  }

  function repoNicknamesSig(repos) {
    const nicknames = repositoryNicknamesMap();
    return repos.map((repo) => `${repo}=${nicknames[repo] || ""}`).join("\0");
  }

  function activeTrayOperation() {
    return latestStatus?.trayOperation || null;
  }

  function trayWorktreePath(tray) {
    if (!tray || tray.kind !== "worktree") {
      return "";
    }
    if (typeof tray.key === "string" && tray.key.startsWith("worktree:")) {
      return tray.key.slice("worktree:".length);
    }
    if (typeof tray.label === "string" && tray.label.startsWith("worktree ")) {
      return tray.label.slice("worktree ".length);
    }
    return "";
  }

  function trayShortLabel(tray) {
    if (!tray) {
      return "";
    }
    if (tray.kind !== "worktree") {
      return tray.label || tray.key;
    }
    if (typeof tray.label === "string" && tray.label.length > 0 && !tray.label.startsWith("worktree ")) {
      return tray.label;
    }
    const path = trayWorktreePath(tray);
    const parts = path.split("/").filter(Boolean);
    if (parts.length >= 2) {
      return `${parts[parts.length - 2]}/${parts[parts.length - 1]}`;
    }
    return path || tray.label || tray.key;
  }

  function repoBaseName(repoPath) {
    const parts = String(repoPath || "").split("/").filter(Boolean);
    return parts.length > 0 ? parts[parts.length - 1] : String(repoPath || "");
  }

  function repoDisplayName(repoPath) {
    const nicknames = repositoryNicknamesMap();
    const nick = repoPath && typeof nicknames[repoPath] === "string"
      ? nicknames[repoPath].trim()
      : "";
    return nick || repoBaseName(repoPath);
  }

  function preferredDefaultRepo(repos) {
    if (!repos.length) {
      return "";
    }
    const activeKey = latestStatus?.trayKey || "";
    if (activeKey.startsWith("worktree:")) {
      const activePath = activeKey.slice("worktree:".length);
      const match = repos.find((repo) => activePath === repo || activePath.startsWith(`${repo}/`));
      if (match) {
        return match;
      }
    }
    return repos[0];
  }

  function syncRepoSelect(selectEl, prevSig) {
    const repos = repositoriesList();
    const sig = repoNicknamesSig(repos);
    if (sig === prevSig) {
      return sig;
    }
    const previousValue = selectEl.value;
    selectEl.replaceChildren();
    for (const repo of repos) {
      const opt = document.createElement("option");
      opt.value = repo;
      opt.textContent = `${repoDisplayName(repo)} (${repo})`;
      selectEl.append(opt);
    }
    if (previousValue && repos.includes(previousValue)) {
      selectEl.value = previousValue;
    } else if (repos.length > 0) {
      selectEl.value = preferredDefaultRepo(repos);
    }
    return sig;
  }

  function updateBranchPreview(repoSelectEl, branchInputEl, previewEl) {
    const repo = repoSelectEl.value || "";
    const branch = (branchInputEl.value || "").trim();
    if (!repo || !branch) {
      previewEl.hidden = true;
      previewEl.textContent = "";
      return;
    }
    previewEl.textContent = `Tray: ${repoDisplayName(repo)}:${branch}`;
    previewEl.hidden = false;
  }

  function findSession(sessionId) {
    if (!sessionId) {
      return null;
    }
    return sessionsList().find((s) => s.kind !== "discussion" && s.id === sessionId) || null;
  }

  function findDiscussion(discussionId) {
    if (!discussionId) {
      return null;
    }
    return sessionsList().find((s) => s.kind === "discussion" && s.id === discussionId) || null;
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
    if (destinationInvalidated !== null) {
      if (selectedPaneRef) {
        const pane = findPane(selectedPaneRef.trayKey, selectedPaneRef.paneId);
        if (pane) {
          return {
            trayKey: pane.trayKey,
            paneId: String(pane.paneId),
            session: null,
            pane,
            inactiveAgent: true,
            destinationInvalidated: true,
          };
        }
      }
      return null;
    }
    const session = activeSession();
    if (session && session.trayKey && session.paneId) {
      const pane = findPane(session.trayKey, session.paneId);
      const live = isLiveAgentSessionForPane(session, pane);
      return {
        trayKey: session.trayKey,
        paneId: String(session.paneId),
        session,
        pane,
        inactiveAgent: !live,
      };
    }
    if (selectedPaneRef) {
      const pane = findPane(selectedPaneRef.trayKey, selectedPaneRef.paneId);
      if (pane) {
        const linked = pane.agentSessionId ? findSession(pane.agentSessionId) : null;
        const live = linked ? isLiveAgentSessionForPane(linked, pane) : false;
        return {
          trayKey: pane.trayKey,
          paneId: String(pane.paneId),
          session: linked,
          pane,
          inactiveAgent: Boolean(linked && !live),
        };
      }
    }
    return null;
  }

  function anySheetOpen() {
    return !queueSheet.hidden || !newSheet.hidden || !notifySheet.hidden ||
      (handoffSheet ? !handoffSheet.hidden : false);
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

  function recordKnownPaneSize(trayKey, paneId, rows, cols) {
    if (!trayKey || !paneId || !Number.isInteger(rows) || !Number.isInteger(cols) ||
        rows <= 0 || cols <= 0) {
      return;
    }
    knownPaneSizes.set(paneMapKey(trayKey, String(paneId)), { rows, cols });
  }

  function paneNeedsMobileResize(record) {
    if (!record || !record.terminal) {
      return false;
    }
    const known = knownPaneSizes.get(record.key);
    return known !== undefined &&
      (known.rows !== record.terminal.rows || known.cols !== record.terminal.cols);
  }

  function claimActivePaneSize() {
    if (document.visibilityState !== "visible" || anySheetOpen()) {
      return false;
    }
    const target = activePaneTarget();
    if (!target) {
      return false;
    }
    const record = ensurePaneRecord(target.trayKey, target.paneId);
    if (!terminalSlotEl.contains(record.element) ||
        terminalSlotEl.clientWidth < 16 || terminalSlotEl.clientHeight < 16) {
      return false;
    }
    record.fitAddon.fit();
    const localChanged =
      record.lastRows !== record.terminal.rows || record.lastCols !== record.terminal.cols;
    if (!localChanged && !paneNeedsMobileResize(record)) {
      return false;
    }
    record.lastRows = record.terminal.rows;
    record.lastCols = record.terminal.cols;
    sendPaneResize(record);
    return true;
  }

  function fitActiveTerminal(forceResize = false) {
    const target = activePaneTarget();
    if (!target) {
      return false;
    }
    const record = ensurePaneRecord(target.trayKey, target.paneId);
    if (!terminalSlotEl.contains(record.element) ||
        terminalSlotEl.clientWidth < 16 || terminalSlotEl.clientHeight < 16) {
      return false;
    }
    record.fitAddon.fit();
    if (forceResize || record.lastRows !== record.terminal.rows || record.lastCols !== record.terminal.cols) {
      record.lastRows = record.terminal.rows;
      record.lastCols = record.terminal.cols;
      sendPaneResize(record);
      return true;
    }
    return false;
  }

  function fitActiveTerminalForDisplay() {
    const target = activePaneTarget();
    if (!target) {
      showNotice("Select a pane first");
      return;
    }
    clearMobileSelection(false);
    const record = ensurePaneRecord(target.trayKey, target.paneId);
    if (fitActiveTerminal(true)) {
      updateScrollBottomButton(record);
      showNotice(`Resized pane to ${record.terminal.cols}x${record.terminal.rows}`);
    }
  }

  function scheduleFit(delayMs = 120) {
    if (fitTimer !== null) {
      clearTimeout(fitTimer);
    }
    fitTimer = setTimeout(() => {
      fitTimer = null;
      if (document.visibilityState === "visible") {
        fitActiveTerminal(false);
      }
    }, delayMs);
  }

  function maybeMarkMobileDiscussionSeen() {
    if (!selectedDiscussionId || !activeDiscussionDetail ||
        activeDiscussionDetail.id !== selectedDiscussionId) {
      return;
    }
    if (document.visibilityState !== "visible" || !windowFocused || anySheetOpen()) {
      return;
    }
    if (activeDiscussionDetail.state !== "unread") {
      return;
    }
    const rev = Number(activeDiscussionDetail.summaryRevision || 0);
    if (!Number.isFinite(rev) || rev <= 0) {
      return;
    }
    const lastAcked = Number(lastAckedDiscussionRev.get(activeDiscussionDetail.id) || 0);
    if (rev <= lastAcked) {
      return;
    }
    const sent = sendDiscussionAction({
      action: "markSeen",
      discussionId: activeDiscussionDetail.id,
      summaryRevision: rev,
    });
    if (sent === true) {
      lastAckedDiscussionRev.set(activeDiscussionDetail.id, rev);
    }
  }

  function mobileDecisionsMapFor(discussionId) {
    if (!discussionId) {
      return new Map();
    }
    let map = selectedDecisionsByDiscussionId.get(discussionId);
    if (!map) {
      map = new Map();
      selectedDecisionsByDiscussionId.set(discussionId, map);
    }
    return map;
  }

  function currentMobileDraftKey() {
    if (destinationInvalidated !== null) {
      return "";
    }
    if (selectedDiscussionId) {
      return `disc:${selectedDiscussionId}`;
    }
    if (selectedSessionId) {
      return `session:${selectedSessionId}`;
    }
    if (selectedPaneRef) {
      const pane = findPane(selectedPaneRef.trayKey, selectedPaneRef.paneId);
      if (pane && pane.agentSessionId) {
        return `session:${pane.agentSessionId}`;
      }
      return `pane:${selectedPaneRef.trayKey}:${selectedPaneRef.paneId}`;
    }
    return "";
  }

  function saveCurrentMobileDraft() {
    if (destinationInvalidated !== null) {
      return;
    }
    const key = currentMobileDraftKey();
    if (!key) {
      return;
    }
    const hasText = Boolean(composeInput && composeInput.value);
    const hasDecisions = Boolean(selectedDiscussionId && activeMobileDecisions.size > 0);
    if (!mobileDraftRestoredForCurrentTarget && !hasText && !hasDecisions) {
      return;
    }
    if (hasText || hasDecisions) {
      mobileDraftRestoredForCurrentTarget = true;
    }
    if (composeInput) {
      if (composeInput.value) {
        mobileDraftsByTarget.set(key, composeInput.value);
      } else if (mobileDraftRestoredForCurrentTarget) {
        mobileDraftsByTarget.delete(key);
      }
    }
    if (selectedDiscussionId) {
      if (activeMobileDecisions.size > 0) {
        selectedDecisionsByDiscussionId.set(selectedDiscussionId, new Map(activeMobileDecisions));
      } else if (mobileDraftRestoredForCurrentTarget) {
        selectedDecisionsByDiscussionId.delete(selectedDiscussionId);
      }
    }
  }

  function hasBoundMobileDestination() {
    return Boolean(selectedDiscussionId || selectedSessionId || selectedPaneRef);
  }

  function syncMobileInputAvailability() {
    const hasDestination = hasBoundMobileDestination();
    // R11-H1: Disable composer, send button, and terminal keybar before an authoritative
    // destination exists (while still preserving existing reconnect-time drafts for an already
    // established destination).
    const allowComposer = hasDestination && destinationInvalidated === null &&
      (!mobileAuthorityPending || latestStatus !== null);
    const allowSend = hasDestination && destinationInvalidated === null && !mobileAuthorityPending;
    const allowKeybar = allowSend && selectedDiscussionId === null;
    if (composeInput) {
      composeInput.disabled = !allowComposer;
    }
    if (composeSendBtn) {
      composeSendBtn.disabled = !allowSend;
    }
    if (keybarEl && typeof keybarEl.querySelectorAll === "function") {
      for (const btn of keybarEl.querySelectorAll("button")) {
        btn.disabled = !allowKeybar;
      }
    }
    if (!allowSend) {
      cancelPendingSendGesture();
    }
    if (!allowKeybar) {
      clearKeybarPress();
    }
  }

  function canFollowConfirmedMobileHandoff(
    fromDiscussionId,
    expectedNavigationEpoch,
    authoritativeOpenDisc = lastAuthoritativeOpenDiscussionId,
  ) {
    // R11-M3: Single shared conflict/epoch eligibility rule for BOTH immediate and deferred
    // confirmed handoff redirection so result ordering never produces conflicting navigation.
    if (!fromDiscussionId || selectedDiscussionId !== fromDiscussionId ||
        mobileNavigationEpoch !== expectedNavigationEpoch) {
      return false;
    }
    if (typeof authoritativeOpenDisc === "string" &&
        authoritativeOpenDisc.length > 0 &&
        authoritativeOpenDisc !== fromDiscussionId) {
      return false;
    }
    return true;
  }

  function restoreMobileDraftForCurrentTarget() {
    mobileDraftRestoredForCurrentTarget = true;
    unboundPreAuthorityInputCleared = false;
    if (composeInput) {
      const key = currentMobileDraftKey();
      composeInput.value = (key && mobileDraftsByTarget.get(key)) || "";
    }
    const parked = selectedDiscussionId
      ? selectedDecisionsByDiscussionId.get(selectedDiscussionId)
      : null;
    activeMobileDecisions = parked ? new Map(parked) : new Map();
  }

  function blurActiveComposerOrKeybarControl() {
    const active = document.activeElement;
    if (!active || typeof active.blur !== "function") {
      return;
    }
    const insideComposeForm = active === composeInput ||
      active === composeSendBtn ||
      Boolean(composeForm && typeof composeForm.contains === "function" && composeForm.contains(active));
    const insideKeybar = Boolean(
      keybarEl && typeof keybarEl.contains === "function" && keybarEl.contains(active),
    );
    if (insideComposeForm || insideKeybar) {
      active.blur();
    }
  }

  function deactivateCurrentMobileDraftAndDecisions(options = {}) {
    // R10-H2 + R11-H1 + R13-H1: Treat free text, option selections, custom-answer markers, and
    // focused composer/Send/keybar controls as one destination-bound draft, cancelling any pending
    // keybar or Send activation and blurring focused composer controls on automatic switches.
    const { fromAutoInitialSelection = false } = options;
    clearKeybarPress();
    cancelPendingSendGesture();
    const hadUnboundInput = Boolean(
      composeInput &&
      (composeInput.value.length > 0 || document.activeElement === composeInput),
    );
    if (fromAutoInitialSelection && hadUnboundInput) {
      unboundPreAuthorityInputCleared = true;
    }
    mobileDraftRestoredForCurrentTarget = false;
    activeMobileDecisions = new Map();
    blurActiveComposerOrKeybarControl();
    if (composeInput) {
      composeInput.value = "";
    }
  }

  function composeMobileNudgePayload(freeText, decisionMap) {
    const trimmedFreeText = String(freeText || "").trim();
    const answeredDecisionIds = [];
    const selectedOptions = [];
    const unansweredCustomIds = [];
    for (const [decId, entry] of decisionMap.entries()) {
      if (entry && Number.isInteger(entry.optionIndex) && entry.optionIndex >= 0) {
        const selectedOpt = { decisionId: decId, optionIndex: entry.optionIndex };
        if (typeof entry.optionToken === "string" && entry.optionToken.length > 0) {
          selectedOpt.optionToken = entry.optionToken;
        }
        selectedOptions.push(selectedOpt);
        answeredDecisionIds.push(decId);
      } else if (trimmedFreeText.length > 0) {
        answeredDecisionIds.push(decId);
      } else {
        unansweredCustomIds.push(decId);
      }
    }
    return {
      message: trimmedFreeText,
      answeredDecisionIds,
      selectedOptions,
      unansweredCustomIds,
    };
  }

  function isMobileDetailHandoffEligible(detail) {
    if (!detail) {
      return false;
    }
    if (typeof detail.handoffEligible === "boolean") {
      return detail.handoffEligible;
    }
    const settled = detail.resolutionStatus === "verified" ||
      detail.resolutionStatus === "synthesized" ||
      detail.resolutionStatus === "recommendationWithDissent";
    return detail.state !== "archived" && detail.state !== "working" &&
      !detail.burstInProgress && settled && Boolean((detail.currentBrief || "").trim());
  }

  function renderMobileDiscussionChips() {
    if (!discussionChipsEl) {
      return;
    }
    discussionChipsEl.replaceChildren();
    const selectedDecisions = activeMobileDecisions;
    if (!selectedDiscussionId || selectedDecisions.size === 0) {
      discussionChipsEl.hidden = true;
      return;
    }
    discussionChipsEl.hidden = false;
    for (const [decId, entry] of selectedDecisions.entries()) {
      const btn = document.createElement("button");
      btn.type = "button";
      btn.className = "m-disc-opt-btn active";
      const chosenLabel = entry && entry.label ? entry.label : "";
      btn.textContent = chosenLabel ? `${decId}: ${chosenLabel} \u00d7` : `${decId} \u00d7`;
      btn.addEventListener("click", () => {
        mobileDraftRestoredForCurrentTarget = true;
        activeMobileDecisions.delete(decId);
        saveCurrentMobileDraft();
        renderMobileDiscussionChips();
        renderMobileDiscussionView();
      });
      discussionChipsEl.append(btn);
    }
  }

  function requestMobileDecisionsPage(
    fromIndex,
    fromOptionIndex = 0,
    fromField = "",
    fromByteOffset = 0,
  ) {
    if (!selectedDiscussionId || mobileDecisionsLoading) {
      return;
    }
    const requestId = `mdc-${MOBILE_CLIENT_TAB_ID}-${++mobileDecisionsRequestCounter}`;
    pendingMobileDecisionsRequest = {
      requestId,
      discussionId: selectedDiscussionId,
      summaryRevision: Number(activeDiscussionDetail?.summaryRevision || 0),
      fromIndex,
      fromOptionIndex,
      fromField: String(fromField || ""),
      fromByteOffset: Number(fromByteOffset || 0),
    };
    mobileDecisionsLoading = true;
    renderMobileDiscussionView();
    const actionPayload = {
      action: "loadDecisions",
      discussionId: selectedDiscussionId,
      summaryRevision: pendingMobileDecisionsRequest.summaryRevision,
      fromIndex,
      maxTurns: 10,
      requestId,
    };
    if (fromOptionIndex > 0) {
      actionPayload.fromOptionIndex = fromOptionIndex;
    }
    if (fromField) {
      actionPayload.fromField = String(fromField);
    }
    if (fromByteOffset > 0) {
      actionPayload.fromByteOffset = Number(fromByteOffset);
    }
    const sent = sendDiscussionAction(actionPayload);
    if (sent !== true) {
      mobileDecisionsLoading = false;
      pendingMobileDecisionsRequest = null;
      renderMobileDiscussionView();
    }
  }

  function requestMobileTranscriptPage(
    fromIndex,
    fromProseByteOffset = 0,
    fromAuxContinuation = false,
    fromAuxByteOffset = 0,
  ) {
    if (!selectedDiscussionId || discussionTranscriptLoading) {
      return;
    }
    const requestId = `mtr-${MOBILE_CLIENT_TAB_ID}-${++mobileTranscriptRequestCounter}`;
    pendingMobileTranscriptRequest = {
      requestId,
      discussionId: selectedDiscussionId,
      fromIndex,
      fromProseByteOffset,
      fromAuxContinuation: Boolean(fromAuxContinuation),
      fromAuxByteOffset: Number(fromAuxByteOffset || 0),
    };
    discussionTranscriptLoading = true;
    mobileTranscriptRetryOnOpen = false;
    renderMobileDiscussionView();
    const actionPayload = {
      action: "loadTranscript",
      discussionId: selectedDiscussionId,
      fromIndex,
      fromProseByteOffset,
      maxTurns: 10,
      requestId,
    };
    if (fromAuxContinuation) {
      actionPayload.fromAuxContinuation = true;
      actionPayload.fromAuxByteOffset = Number(fromAuxByteOffset || 0);
    }
    const sent = sendDiscussionAction(actionPayload);
    if (sent !== true) {
      discussionTranscriptLoading = false;
      mobileTranscriptRetryOnOpen = true;
      pendingMobileTranscriptRequest = null;
      renderMobileDiscussionView();
    }
  }

  function jumpToMobileTurn(turnNumber) {
    if (!selectedDiscussionId || !Number.isInteger(turnNumber) || turnNumber <= 0) {
      return;
    }
    discussionTranscriptExpanded = true;
    pendingDiscussionScrollTurn = turnNumber;
    highlightedDiscussionTurn = turnNumber;
    const loaded = discussionTranscriptState.discussionId === selectedDiscussionId &&
      discussionTranscriptState.turns.some((t) => Number(t.turnNumber) === turnNumber);
    if (loaded) {
      renderMobileDiscussionView();
      requestAnimationFrame(() => {
        const el = discussionBodyEl?.querySelector(`[data-turn-number="${turnNumber}"]`);
        el?.scrollIntoView({ behavior: "smooth", block: "center" });
      });
      return;
    }
    const sameDisc = discussionTranscriptState.discussionId === selectedDiscussionId;
    requestMobileTranscriptPage(
      sameDisc ? discussionTranscriptState.nextIndex : 0,
      sameDisc ? discussionTranscriptState.nextProseByteOffset : 0,
      sameDisc ? discussionTranscriptState.nextAuxContinuation : false,
      sameDisc ? discussionTranscriptState.nextAuxByteOffset : 0,
    );
  }

  function renderMobileHandoffProviders() {
    if (!handoffProvidersEl || !mobileHandoffTarget) {
      return;
    }
    handoffProvidersEl.replaceChildren();
    for (const p of mobileHandoffTarget.participants) {
      const btn = document.createElement("button");
      btn.type = "button";
      btn.className = "seg-btn";
      if (p.wire === mobileHandoffProvider) {
        btn.classList.add("active");
      }
      btn.textContent = p.label || p.wire;
      btn.addEventListener("click", () => {
        mobileHandoffProvider = p.wire;
        renderMobileHandoffProviders();
      });
      handoffProvidersEl.append(btn);
    }
  }

  function syncMobileHandoffSheetState() {
    if (!mobileHandoffTarget) {
      return;
    }
    if (handoffTopicEl) {
      handoffTopicEl.textContent =
        `${mobileHandoffTarget.topic} (rev ${mobileHandoffTarget.summaryRevision})`;
    }
    if (handoffWorkspaceEl) {
      handoffWorkspaceEl.textContent =
        `Frozen workspace: ${mobileHandoffTarget.workspacePath} (${mobileHandoffTarget.isGitRepository ? "Git" : "Non-Git"})`;
    }
    if (handoffStaleEl) {
      handoffStaleEl.hidden = !mobileHandoffTarget.stale;
    }
    if (handoffStaleTextEl && mobileHandoffTarget.stale) {
      const latestRev = Number(mobileHandoffTarget.latestDetail?.summaryRevision || 0);
      handoffStaleTextEl.textContent = latestRev > 0
        ? `Updated to rev ${latestRev} since preview opened (rev ${mobileHandoffTarget.summaryRevision}).`
        : "Summary updated since preview opened.";
    }
    if (handoffReplaceWrapEl) {
      handoffReplaceWrapEl.hidden = !mobileHandoffTarget.hasLiveImplementer;
    }
    if (handoffReplaceTextEl && mobileHandoffTarget.hasLiveImplementer) {
      const bound = mobileHandoffTarget.boundImplementerSessionId || "existing session";
      handoffReplaceTextEl.textContent = `Replace existing live implementer (${bound})`;
    }
    if (handoffSubmitBtn) {
      const submitting = pendingMobileHandoff !== null;
      const loadingPrompt = Boolean(mobileHandoffTarget.promptLoading);
      const incompletePrompt = Boolean(mobileHandoffTarget.promptIncomplete);
      handoffSubmitBtn.disabled = mobileHandoffTarget.stale || loadingPrompt || incompletePrompt || submitting;
      handoffSubmitBtn.textContent = loadingPrompt
        ? "Loading full prompt..."
        : (submitting ? "Launching..." : "Launch Implementer");
    }
    if (handoffPromptInput) {
      handoffPromptInput.disabled = Boolean(mobileHandoffTarget.promptLoading);
    }
  }

  function requestMobileHandoffPromptPage(
    discussionId,
    summaryRevision,
    field,
    byteOffset = 0,
    existingChunks = [],
    expectedTotalBytes = null,
  ) {
    const requestId = `mhp-${MOBILE_CLIENT_TAB_ID}-${++mobileHandoffPromptRequestCounter}`;
    pendingMobileHandoffPromptLoad = {
      requestId,
      discussionId,
      summaryRevision: Number(summaryRevision || 0),
      field,
      chunks: existingChunks,
      nextByteOffset: Number(byteOffset || 0),
      expectedTotalBytes: expectedTotalBytes === null ? null : Number(expectedTotalBytes),
    };
    const sent = sendDiscussionAction({
      action: "loadHandoffPrompt",
      discussionId,
      summaryRevision: Number(summaryRevision || 0),
      fromField: field,
      fromByteOffset: Number(byteOffset || 0),
      requestId,
    });
    if (sent !== true) {
      pendingMobileHandoffPromptLoad = null;
      if (mobileHandoffTarget && mobileHandoffTarget.discussionId === discussionId) {
        mobileHandoffTarget.promptLoading = false;
        mobileHandoffTarget.promptIncomplete = true;
        showNotice("Disconnected while loading complete prompt; tap Refresh Preview once reconnected.");
        syncMobileHandoffSheetState();
      }
    }
  }

  function bindMobileHandoffTargetFromDetail(detail, preferFreshPreview = false) {
    pendingMobileHandoffPromptLoad = null;
    const participants = [];
    const seenProviders = new Set();
    if (detail.managerProvider) {
      seenProviders.add(detail.managerProvider);
      participants.push({
        wire: detail.managerProvider,
        label: detail.managerProviderLabel || detail.managerProvider,
      });
    }
    if (Array.isArray(detail.participants)) {
      for (const p of detail.participants) {
        if (p && p.wire && !seenProviders.has(p.wire)) {
          seenProviders.add(p.wire);
          participants.push({ wire: p.wire, label: p.label || p.wire });
        }
      }
    }
    const sameHandoffRev = Number(detail.handoffSummaryRevision || 0) > 0 &&
      Number(detail.handoffSummaryRevision || 0) === Number(detail.summaryRevision || 0) &&
      (Boolean(detail.approvedHandoffPrompt) || Boolean(detail.approvedHandoffPromptTruncated));
    const useApproved = !preferFreshPreview && sameHandoffRev;
    const needsFullLoad = useApproved
      ? Boolean(detail.approvedHandoffPromptTruncated)
      : Boolean(detail.handoffPromptPreviewTruncated);
    mobileHandoffTarget = {
      discussionId: detail.id,
      topic: detail.topic || detail.id,
      summaryRevision: Number(detail.summaryRevision || 0),
      workspacePath: detail.workspacePath || "",
      isGitRepository: Boolean(detail.isGitRepository),
      participants,
      hasLiveImplementer: Boolean(detail.hasLiveImplementer),
      boundImplementerSessionId: detail.boundImplementerSessionId || null,
      stale: false,
      promptLoading: needsFullLoad,
      promptIncomplete: needsFullLoad,
      exactLoadedPrompt: null,
      initialTextareaValue: "",
      promptEdited: false,
      latestDetail: detail,
    };
    mobileHandoffProvider = detail.boundImplementerProvider &&
        participants.some((p) => p.wire === detail.boundImplementerProvider)
      ? detail.boundImplementerProvider
      : ((detail.mode === "synthesis" && detail.managerProvider &&
          participants.some((p) => p.wire === detail.managerProvider))
          ? detail.managerProvider
          : (participants.length > 0 ? participants[participants.length - 1].wire : ""));
    if (handoffReplaceCheckbox) {
      handoffReplaceCheckbox.checked = false;
    }
    const initialPromptText = needsFullLoad
      ? ""
      : (useApproved ? (detail.approvedHandoffPrompt || "") : (detail.handoffPromptPreview || ""));
    mobileHandoffTarget.exactLoadedPrompt = needsFullLoad ? null : initialPromptText;
    if (handoffPromptInput) {
      handoffPromptInput.value = initialPromptText;
      mobileHandoffTarget.initialTextareaValue = handoffPromptInput.value;
    } else {
      mobileHandoffTarget.initialTextareaValue = initialPromptText;
    }
    renderMobileHandoffProviders();
    syncMobileHandoffSheetState();
    if (needsFullLoad) {
      showNotice("Complete handoff prompt was compacted in summary; loading full prompt...");
      requestMobileHandoffPromptPage(
        detail.id,
        Number(detail.summaryRevision || 0),
        useApproved ? "approved" : "preview",
        0,
        [],
      );
    }
  }

  function openMobileHandoffSheet(detail) {
    if (!handoffSheet || !detail || !isMobileDetailHandoffEligible(detail)) {
      return;
    }
    pendingMobileHandoff = null;
    bindMobileHandoffTargetFromDetail(detail, false);
    queueSheet.hidden = true;
    newSheet.hidden = true;
    notifySheet.hidden = true;
    handoffSheet.hidden = false;
    reportVisibility();
  }

  function refreshMobileHandoffPreview() {
    if (!mobileHandoffTarget || !mobileHandoffTarget.latestDetail) {
      return;
    }
    if (!isMobileDetailHandoffEligible(mobileHandoffTarget.latestDetail)) {
      showNotice(
        mobileHandoffTarget.latestDetail.handoffIneligibleReason ||
          "Discussion is no longer eligible for handoff.",
      );
      return;
    }
    pendingMobileHandoff = null;
    bindMobileHandoffTargetFromDetail(mobileHandoffTarget.latestDetail, true);
  }

  function stopMobileDiscussionElapsedTimer() {
    if (mobileDiscussionElapsedTimer !== null) {
      clearInterval(mobileDiscussionElapsedTimer);
      mobileDiscussionElapsedTimer = null;
    }
  }

  function renderMobileDiscussionBanner(detailObj) {
    if (!discussionBannerEl) {
      return;
    }
    if (!detailObj) {
      stopMobileDiscussionElapsedTimer();
      discussionBannerEl.hidden = true;
      return;
    }
    const formatMobileElapsed = (startedAtMs) => {
      const started = Number(startedAtMs || 0);
      if (!Number.isFinite(started) || started <= 0) {
        return "";
      }
      const totalSeconds = Math.max(0, Math.floor((Date.now() - started) / 1000));
      const minutes = Math.floor(totalSeconds / 60);
      const seconds = totalSeconds % 60;
      return minutes <= 0 ? `${seconds}s` : `${minutes}m ${String(seconds).padStart(2, "0")}s`;
    };

    const earliestMobileStartMs = (obj) => {
      let best = Number(obj?.activeTurnStartedAtMs || 0);
      if (!Number.isFinite(best) || best < 0) {
        best = 0;
      }
      if (Array.isArray(obj?.activeTurns)) {
        for (const t of obj.activeTurns) {
          const v = Number(t?.startedAtMs || 0);
          if (Number.isFinite(v) && v > 0 && (best === 0 || v < best)) {
            best = v;
          }
        }
      }
      return best;
    };

    const bannerParts = [];
    let bannerCls = "mobile-discussion-banner";
    const isWorking = detailObj.state === "working";
    const activeStartMs = earliestMobileStartMs(detailObj);
    if (isWorking) {
      const activeTurns = Array.isArray(detailObj.activeTurns) ? detailObj.activeTurns : [];
      const parts = [];
      if (activeTurns.length > 1) {
        const labels = activeTurns.map((t) => {
          const name = t.providerLabel || t.provider || "Agent";
          return t.role ? `${name} (${t.role})` : name;
        });
        parts.push(`Running in parallel: ${labels.join(", ")}`);
      } else {
        const single = activeTurns.length === 1 ? activeTurns[0] : null;
        const provLabel = (single && (single.providerLabel || single.provider)) ||
          detailObj.activeTurnProviderLabel ||
          detailObj.activeTurnProvider || "Agent";
        const roleLabel = (single && single.role) || detailObj.activeTurnRole || "turn";
        parts.push(`Running: ${provLabel} (${roleLabel})`);
      }
      const elapsed = formatMobileElapsed(activeStartMs);
      if (elapsed) {
        parts.push(elapsed);
      }
      const stepCount = Number(detailObj.liveStepCount || 0);
      if (stepCount > 0) {
        parts.push(`${stepCount} ${stepCount === 1 ? "step" : "steps"}`);
      }
      bannerParts.push(parts.join(" \u00b7 "));
    }
    if (detailObj.paused) {
      bannerParts.push("Paused");
      bannerCls += " banner-warn";
    }
    if (detailObj.needsActionReason) {
      bannerParts.push(detailObj.needsActionReason);
      bannerCls += " banner-alert";
    }
    if (detailObj.statusDetail) {
      bannerParts.push(detailObj.statusDetail);
    }
    if (detailObj.autopilotEnabled && !detailObj.paused && !isWorking) {
      if (!detailObj.boundImplementerSessionId &&
          (detailObj.resolutionStatus === "recommendationWithDissent" ||
           detailObj.resolutionStatus === "needsUserDecision" ||
           detailObj.resolutionStatus === "unverifiedPending")) {
        bannerParts.push(
          "Autopilot paused: resolve contention or open decisions to auto-implement.",
        );
        if (!bannerCls.includes("banner-alert")) {
          bannerCls += " banner-warn";
        }
      } else if (detailObj.activeReviewCheckpoint &&
                 detailObj.activeReviewCheckpoint.status === "findingsReady") {
        if (Number(detailObj.activeReviewCheckpoint.passNumber || 0) >= 4) {
          bannerParts.push("Autopilot reached 4-pass review cap — review findings manually.");
          if (!bannerCls.includes("banner-alert")) {
            bannerCls += " banner-warn";
          }
        } else if (detailObj.resolutionStatus === "recommendationWithDissent") {
          bannerParts.push("Autopilot paused on controversial review finding — arbitrate or nudge.");
          if (!bannerCls.includes("banner-alert")) {
            bannerCls += " banner-warn";
          }
        }
      }
    }
    const savedDiscNotice = mobileDiscussionNoticeById.get(detailObj.id) || "";
    if (savedDiscNotice) {
      bannerParts.push(savedDiscNotice);
      bannerCls += " banner-alert";
    }
    if (detailObj.summaryTruncated) {
      bannerParts.push("Summary compacted for transport; open transcript for full detail");
    }
    const liveActivity = isWorking && typeof detailObj.liveActivity === "string"
      ? detailObj.liveActivity.trim()
      : "";
    const liveRecent = isWorking && Array.isArray(detailObj.liveRecentActivities)
      ? detailObj.liveRecentActivities.filter((entry) => typeof entry === "string" && entry.trim().length > 0)
      : [];

    const shouldTick = Boolean(
      selectedDiscussionId && detailObj.id === selectedDiscussionId &&
      isWorking && activeStartMs > 0,
    );
    if (!shouldTick) {
      stopMobileDiscussionElapsedTimer();
    } else if (mobileDiscussionElapsedTimer === null) {
      mobileDiscussionElapsedTimer = setInterval(() => {
        if (!selectedDiscussionId || !activeDiscussionDetail ||
            activeDiscussionDetail.id !== selectedDiscussionId ||
            activeDiscussionDetail.state !== "working") {
          stopMobileDiscussionElapsedTimer();
          return;
        }
        renderMobileDiscussionBanner(activeDiscussionDetail);
      }, 1000);
    }

    discussionBannerEl.replaceChildren();
    if (bannerParts.length > 0 || liveActivity) {
      discussionBannerEl.className = bannerCls;
      if (bannerParts.length > 0) {
        const line = document.createElement("div");
        if (isWorking) {
          const dot = document.createElement("span");
          dot.className = "m-disc-live-dot";
          dot.setAttribute("aria-hidden", "true");
          line.append(dot);
        }
        const span = document.createElement("span");
        span.textContent = bannerParts.join(" \u00b7 ");
        line.append(span);
        discussionBannerEl.append(line);
      }
      if (liveActivity) {
        const act = document.createElement("div");
        act.className = "m-disc-live-activity";
        act.textContent = `\u25b8 ${liveActivity}`;
        discussionBannerEl.append(act);
      }
      if (liveRecent.length > 1) {
        const trail = document.createElement("div");
        trail.className = "m-disc-live-trail";
        for (const item of liveRecent.slice(0, -1).slice(-3)) {
          const row = document.createElement("div");
          row.textContent = `\u00b7 ${item}`;
          trail.append(row);
        }
        discussionBannerEl.append(trail);
      }
      discussionBannerEl.hidden = false;
    } else {
      discussionBannerEl.hidden = true;
    }
  }

  function renderMobileDiscussionView() {
    if (!discussionViewEl || !discussionBarEl || !discussionBannerEl || !discussionBodyEl) {
      return;
    }
    discussionBarEl.replaceChildren();
    discussionBodyEl.replaceChildren();
    const detail = activeDiscussionDetail && activeDiscussionDetail.id === selectedDiscussionId
      ? activeDiscussionDetail
      : null;
    if (!detail) {
      renderMobileDiscussionBanner(null);
      const loading = document.createElement("p");
      loading.className = "notify-status";
      loading.textContent = selectedDiscussionId
        ? `Loading discussion ${selectedDiscussionId}...`
        : "No discussion selected.";
      discussionBodyEl.append(loading);
      return;
    }

    const addBarBtn = (label, onClick, cls = "btn-secondary btn-sm", disabled = false, title = "") => {
      const b = document.createElement("button");
      b.type = "button";
      b.className = cls;
      b.textContent = label;
      b.disabled = Boolean(disabled);
      if (title) {
        b.title = title;
      }
      b.addEventListener("click", onClick);
      discussionBarEl.append(b);
    };
    if (detail.paused) {
      addBarBtn("Resume", () => {
        sendDiscussionAction({ action: "resume", discussionId: detail.id });
      }, "btn-primary btn-sm");
    } else if (detail.burstInProgress || detail.state === "working") {
      addBarBtn("Pause", () => {
        sendDiscussionAction({ action: "pause", discussionId: detail.id });
      });
    }
    if (detail.state === "working") {
      addBarBtn("Cancel", () => {
        sendDiscussionAction({ action: "cancel", discussionId: detail.id });
      }, "btn-danger-ghost btn-sm");
    }
    if (detail.state === "action" ||
        detail.resolutionStatus === "interrupted" ||
        detail.resolutionStatus === "operationalFailure") {
      addBarBtn("Retry", () => {
        sendDiscussionAction({ action: "retry", discussionId: detail.id });
      });
    }
    if (detail.state !== "archived") {
      const autopilotOn = Boolean(detail.autopilotEnabled);
      const autopilotImplLabel = detail.autopilotEffectiveImplementerProviderLabel ||
        detail.autopilotEffectiveImplementerProvider ||
        detail.managerProviderLabel || "default";
      addBarBtn(
        autopilotOn ? "Autopilot: ON" : "Autopilot: OFF",
        () => {
          sendDiscussionAction({
            action: "setAutopilot",
            discussionId: detail.id,
            autopilot: !autopilotOn,
          });
        },
        autopilotOn ? "btn-primary btn-sm m-autopilot-on" : "btn-secondary btn-sm m-autopilot-off",
        false,
        autopilotOn
          ? `Autopilot ON (implementer: ${autopilotImplLabel}) — tap to turn OFF`
          : "Autopilot OFF — tap to auto-implement uncontested briefs and auto-review diffs",
      );
      if (detail.boundImplementerSessionId && detail.isGitRepository) {
        const canReview = Boolean(detail.canReviewDiff);
        addBarBtn(
          "Review diff",
          () => {
            if (detail.canReviewDiff) {
              sendDiscussionAction({ action: "reviewDiff", discussionId: detail.id });
            }
          },
          "btn-secondary btn-sm m-review-diff-btn",
          !canReview,
          canReview
            ? "Capture current git diff and run reviewer pass"
            : "Coding diff review unavailable while a turn or review pass is running",
        );
      }
      const canHandoff = isMobileDetailHandoffEligible(detail);
      addBarBtn(
        "Hand off",
        () => {
          if (isMobileDetailHandoffEligible(detail)) {
            openMobileHandoffSheet(detail);
          }
        },
        "btn-primary btn-sm",
        !canHandoff,
        canHandoff ? "" : (detail.handoffIneligibleReason || "Discussion must settle before handoff"),
      );
      addBarBtn("Archive", () => {
        sendDiscussionAction({ action: "archive", discussionId: detail.id });
      }, "btn-ghost btn-sm");
    } else {
      addBarBtn("Reopen", () => {
        sendDiscussionAction({ action: "reopen", discussionId: detail.id });
      }, "btn-primary btn-sm");
    }
    if (detail.boundImplementerSessionId && findSession(detail.boundImplementerSessionId)) {
      addBarBtn(
        `Jump ${detail.boundImplementerProviderLabel || "Impl"}`,
        () => selectSession(detail.boundImplementerSessionId, true),
        "btn-secondary btn-sm",
      );
    }

    renderMobileDiscussionBanner(detail);

    // 1. Brief card
    const briefCard = document.createElement("div");
    briefCard.className = "m-disc-card";
    const metaBadges = document.createElement("div");
    metaBadges.className = "queue-card-badges";
    const resPill = document.createElement("span");
    const resClass = detail.resolutionStatus === "verified"
      ? "pill pill-agreed"
      : (detail.resolutionStatus === "synthesized"
          ? "pill pill-synthesized"
          : ((detail.resolutionStatus === "recommendationWithDissent" ||
              detail.resolutionStatus === "operationalFailure")
              ? "pill pill-controversial"
              : "pill pill-pending"));
    resPill.className = resClass;
    resPill.textContent = detail.resolutionLabel || detail.resolutionStatus || "Active";
    metaBadges.append(resPill);
    if (detail.mode === "synthesis") {
      const modePill = document.createElement("span");
      modePill.className = "pill pill-synthesized";
      const mgr = detail.managerProviderLabel || detail.managerProvider || "Manager";
      const contribs = Array.isArray(detail.participants)
        ? detail.participants.map((p) => p.label || p.wire).join(" + ")
        : "";
      modePill.textContent = contribs ? `Synth \u00b7 ${mgr} \u2190 ${contribs}` : `Synth \u00b7 ${mgr}`;
      metaBadges.append(modePill);
    }
    const wsPill = document.createElement("span");
    wsPill.className = "pill pill-shell";
    wsPill.textContent = `${detail.isGitRepository ? "Git" : "Non-Git"} \u00b7 T${detail.turnCount || 0}`;
    metaBadges.append(wsPill);
    briefCard.append(metaBadges);

    const wsPath = document.createElement("div");
    wsPath.className = "queue-card-sub";
    wsPath.textContent = detail.workspacePath || "";
    briefCard.append(wsPath);

    const hBrief = document.createElement("h3");
    hBrief.className = "m-disc-heading";
    hBrief.textContent = "Executive Brief";
    const pBrief = document.createElement("div");
    pBrief.className = "m-disc-brief";
    pBrief.textContent = detail.currentBrief ||
      (detail.state === "working" ? "First proposal is being generated..." : "No brief yet.");
    briefCard.append(hBrief, pBrief);
    const assumptions = Array.isArray(detail.workingAssumptions) ? detail.workingAssumptions : [];
    if (assumptions.length > 0) {
      const sub = document.createElement("div");
      sub.className = "queue-card-meta";
      sub.textContent = "Working Assumptions";
      const ul = document.createElement("ul");
      ul.className = "m-disc-list";
      for (const item of assumptions) {
        const li = document.createElement("li");
        li.textContent = item;
        ul.append(li);
      }
      briefCard.append(sub, ul);
    }
    const refs = Array.isArray(detail.currentRefs) ? detail.currentRefs : [];
    if (refs.length > 0) {
      const sub = document.createElement("div");
      sub.className = "queue-card-meta";
      sub.textContent = "Key References";
      const refRow = document.createElement("div");
      refRow.className = "m-disc-options";
      for (const ref of refs) {
        const chip = document.createElement("code");
        chip.className = "pill pill-shell";
        chip.textContent = ref;
        refRow.append(chip);
      }
      briefCard.append(sub, refRow);
    }
    discussionBodyEl.append(briefCard);

    // 1b. Coding Review Checkpoint (Slice 3)
    if (detail.activeReviewCheckpoint) {
      const chk = detail.activeReviewCheckpoint;
      const revCard = document.createElement("div");
      revCard.className = "m-disc-card m-disc-review-card";

      const revBadges = document.createElement("div");
      revBadges.className = "queue-card-badges";
      const statusPill = document.createElement("span");
      const statusCls = chk.status === "verified"
        ? "pill pill-agreed"
        : ((chk.status === "failed" || chk.status === "needsUserAction" || chk.status === "stale")
            ? "pill pill-controversial"
            : "pill pill-pending");
      statusPill.className = statusCls;
      statusPill.textContent = chk.statusLabel || chk.status || "Review";
      const passPill = document.createElement("span");
      passPill.className = "pill pill-shell";
      passPill.textContent =
        `${chk.id || "chk"} \u00b7 P${chk.passNumber || 1} (${chk.burstTurnsCompleted || 0}/6)`;
      revBadges.append(statusPill, passPill);
      revCard.append(revBadges);

      const hRev = document.createElement("h3");
      hRev.className = "m-disc-heading";
      hRev.textContent = "Coding Review Checkpoint";
      revCard.append(hRev);

      const metaLine = document.createElement("div");
      metaLine.className = "queue-card-sub";
      const baseShort = String(chk.baseCommit || "").slice(0, 8);
      const headShort = String(chk.headCommit || "").slice(0, 8);
      const rangePart = (baseShort || headShort) ? ` \u00b7 ${baseShort || "base"}..${headShort || "HEAD"}` : "";
      metaLine.textContent =
        `Reviewer: ${chk.reviewerProviderLabel || chk.reviewerProvider || ""} \u00b7 Implementer: ${chk.implementerProviderLabel || chk.implementerProvider || ""} (${chk.implementerSessionId || ""})${rangePart}`;
      revCard.append(metaLine);

      if (chk.snapshotIncomplete) {
        const warn = document.createElement("div");
        warn.className = "m-disc-review-warn";
        const reasons = Array.isArray(chk.incompleteReasons) && chk.incompleteReasons.length > 0
          ? chk.incompleteReasons.join("; ")
          : "Snapshot truncated or omitted files";
        warn.textContent = `Incomplete snapshot (cannot mark Verified): ${reasons}`;
        revCard.append(warn);
      }
      if (chk.statusNotice) {
        const notice = document.createElement("div");
        notice.className = chk.status === "stale" || chk.status === "failed"
          ? "m-disc-review-warn"
          : "m-disc-review-notice";
        notice.textContent = chk.statusNotice;
        revCard.append(notice);
      }
      if (chk.reviewerSummary) {
        const sum = document.createElement("div");
        sum.className = "m-disc-brief";
        sum.textContent = chk.reviewerSummary;
        revCard.append(sum);
      }

      const findings = Array.isArray(chk.findings) ? chk.findings : [];
      for (const f of findings) {
        const c = f.consensus || "pending";
        const box = document.createElement("div");
        box.className = `m-disc-point m-disc-review-finding consensus-${c}`;
        const top = document.createElement("div");
        top.className = "queue-card-badges";
        const badge = document.createElement("span");
        badge.className = `pill pill-${c}`;
        badge.textContent = f.consensusLabel || c;
        const title = document.createElement("strong");
        title.textContent = `${f.title || f.findingId} (${f.findingId}@r${f.resolutionRevision || 1})`;
        top.append(badge, title);
        box.append(top);
        if (f.proposedResolution) {
          const prop = document.createElement("div");
          prop.className = "queue-card-prompt";
          prop.textContent = `Fix: ${f.proposedResolution}`;
          box.append(prop);
        }
        for (const st of (Array.isArray(f.stances) ? f.stances : [])) {
          const row = document.createElement("div");
          row.className = "m-disc-stance";
          const stPill = document.createElement("span");
          stPill.className = st.stance === "dissent" ? "pill pill-controversial" : "pill pill-agreed";
          stPill.textContent = `${st.providerLabel || st.provider}: ${st.stanceLabel || st.stance}`;
          const rat = document.createElement("span");
          rat.textContent = st.rationale || "";
          row.append(stPill, rat);
          box.append(row);
        }
        if (Array.isArray(f.pendingProviders) && f.pendingProviders.length > 0) {
          const pend = document.createElement("div");
          pend.className = "queue-card-sub";
          pend.textContent = `Pending: ${f.pendingProviders.map((p) => p.label || p.wire).join(", ")}`;
          box.append(pend);
        }
        revCard.append(box);
      }

      const replies = Array.isArray(chk.implementerReplies) ? chk.implementerReplies : [];
      if (replies.length > 0) {
        const repSub = document.createElement("div");
        repSub.className = "queue-card-meta";
        repSub.textContent = `Implementer Replies (${replies.length})`;
        revCard.append(repSub);
        for (const rep of replies) {
          const line = document.createElement("div");
          line.className = "queue-card-sub";
          const tests = Array.isArray(rep.testsRun) && rep.testsRun.length > 0
            ? ` \u00b7 Tests: ${rep.testsRun.join("; ")}`
            : "";
          line.textContent = `P${rep.passNumber || 1} [${rep.kind || "reply"}]: ${rep.summary || ""}${tests}`;
          revCard.append(line);
        }
      }

      const revActions = document.createElement("div");
      revActions.className = "m-disc-options";
      if (chk.canSendToImplementer) {
        const sendBtn = document.createElement("button");
        sendBtn.type = "button";
        sendBtn.className = "btn-primary btn-sm m-review-send-btn";
        sendBtn.textContent = "Send to implementer";
        sendBtn.addEventListener("click", () => {
          sendDiscussionAction({
            action: "sendReviewFindings",
            discussionId: detail.id,
            checkpointId: chk.id,
            passNumber: Number(chk.passNumber || 1),
          });
        });
        revActions.append(sendBtn);
      }
      if (detail.canReviewDiff && chk.status !== "reviewing") {
        const recheckBtn = document.createElement("button");
        recheckBtn.type = "button";
        recheckBtn.className = "btn-secondary btn-sm m-review-recheck-btn";
        recheckBtn.textContent = "Recheck diff";
        recheckBtn.addEventListener("click", () => {
          sendDiscussionAction({ action: "reviewDiff", discussionId: detail.id });
        });
        revActions.append(recheckBtn);
      }
      if (revActions.children.length > 0) {
        revCard.append(revActions);
      }
      discussionBodyEl.append(revCard);
    }

    // 2. Decision points & stances (Red Controversial -> Neutral Pending -> Green Agreed)
    const points = Array.isArray(detail.points) ? detail.points : [];
    const ptsCard = document.createElement("div");
    ptsCard.className = "m-disc-card";
    const hPts = document.createElement("h3");
    hPts.className = "m-disc-heading";
    hPts.textContent = `Decision Points (${points.length})`;
    ptsCard.append(hPts);
    if (points.length === 0) {
      const none = document.createElement("div");
      none.className = "queue-card-sub";
      none.textContent = "No structured decision points yet.";
      ptsCard.append(none);
    } else {
      for (const pt of points) {
        const c = pt.consensus || "pending";
        const box = document.createElement("div");
        box.className = `m-disc-point consensus-${c}`;
        const top = document.createElement("div");
        top.className = "queue-card-badges";
        const badge = document.createElement("span");
        badge.className = `pill pill-${c}`;
        badge.textContent = pt.consensusLabel || c;
        const title = document.createElement("strong");
        title.textContent = `${pt.title || pt.pointId} (${pt.pointId})`;
        top.append(badge, title);
        box.append(top);
        if (pt.recommendation) {
          const rec = document.createElement("div");
          rec.className = "queue-card-prompt";
          rec.textContent = `Rec: ${pt.recommendation}`;
          box.append(rec);
        }
        for (const st of (Array.isArray(pt.stances) ? pt.stances : [])) {
          const row = document.createElement("div");
          row.className = "m-disc-stance";
          const stPill = document.createElement("span");
          stPill.className = st.stance === "dissent" ? "pill pill-controversial" : "pill pill-agreed";
          stPill.textContent = `${st.providerLabel || st.provider}: ${st.stanceLabel || st.stance}`;
          const rat = document.createElement("span");
          rat.textContent = st.rationale || "";
          row.append(stPill, rat);
          box.append(row);
          if (st.alternative) {
            const alt = document.createElement("div");
            alt.className = "queue-card-sub";
            alt.textContent = `Alternative: ${st.alternative}`;
            const altPending = Array.isArray(st.alternativePendingProviders)
              ? st.alternativePendingProviders
              : (Array.isArray(pt.stances)
                  ? pt.stances
                      .filter((o) => o && o.provider !== st.provider &&
                        Number(o.turnNumber || 0) < Number(st.turnNumber || 0))
                      .map((o) => ({ wire: o.provider, label: o.providerLabel || o.provider }))
                  : []);
            if (altPending.length > 0) {
              const pendBadge = document.createElement("span");
              pendBadge.className = "pill pill-pending";
              pendBadge.textContent =
                `${altPending.map((p) => p.label || p.wire).join(", ")}: Pending`;
              alt.append(" ", pendBadge);
            }
            box.append(alt);
          }
        }
        if (Array.isArray(pt.pendingProviders) && pt.pendingProviders.length > 0) {
          const pend = document.createElement("div");
          pend.className = "queue-card-sub";
          pend.textContent = `Pending: ${pt.pendingProviders.map((p) => p.label || p.wire).join(", ")}`;
          box.append(pend);
        }
        ptsCard.append(box);
      }
    }
    discussionBodyEl.append(ptsCard);

    // 3. Batched User Decisions
    const decisions = Array.isArray(detail.batchedUserDecisions) ? detail.batchedUserDecisions : [];
    const totalDecisions = Number(detail.totalBatchedUserDecisions || decisions.length);
    const hasIncompleteDecision = decisions.some(
      (d) => Boolean(d.optionsElided) || Boolean(d.optionsTruncated) || Boolean(d.textTruncated),
    );
    const decCursor = mobileDecisionsPagination.discussionId === detail.id
      ? computeMobileDecisionsCursor(totalDecisions)
      : {
          fromIndex: hasIncompleteDecision ? 0 : decisions.length,
          fromOptionIndex: 0,
          fromField: "",
          fromByteOffset: 0,
          hasMore: false,
        };
    const needsFullDecisions = Boolean(mobileDecisionsPagination.hasMore) ||
      decCursor.hasMore ||
      Boolean(detail.decisionsTruncated) ||
      hasIncompleteDecision ||
      totalDecisions > decisions.length;
    if (decisions.length > 0 || totalDecisions > 0) {
      const selectedDecisions = activeMobileDecisions;
      const decCard = document.createElement("div");
      decCard.className = "m-disc-card";
      const hDec = document.createElement("h3");
      hDec.className = "m-disc-heading";
      hDec.textContent = totalDecisions > decisions.length
        ? `User Decisions (${decisions.length}/${totalDecisions})`
        : `User Decisions (${decisions.length})`;
      decCard.append(hDec);
      for (const dec of decisions) {
        const curSel = selectedDecisions.get(dec.id) || null;
        const q = document.createElement("div");
        q.className = "queue-card-meta";
        q.textContent = `${dec.id}: ${dec.question}`;
        decCard.append(q);
        if (dec.recommendation) {
          const rec = document.createElement("div");
          rec.className = "queue-card-sub";
          rec.textContent = `Recommended: ${dec.recommendation}`;
          decCard.append(rec);
        }
        const opts = document.createElement("div");
        opts.className = "m-disc-options";
        const optionList = Array.isArray(dec.options) ? dec.options : [];
        const optionTokens = Array.isArray(dec.optionTokens) ? dec.optionTokens : [];
        const partialSet = new Set(Array.isArray(dec.partialOptionIndices) ? dec.partialOptionIndices : []);
        const decisionTextIncomplete = Boolean(dec.textTruncated);
        const previewOptionsIncomplete = Boolean(dec.optionsElided) ||
          (Boolean(dec.optionsTruncated) && !dec.loadedFromDecisionsPage);
        for (let optIdx = 0; optIdx < optionList.length; ++optIdx) {
          const opt = optionList[optIdx];
          const optToken = typeof optionTokens[optIdx] === "string" ? optionTokens[optIdx] : "";
          const isPartialOption = partialSet.has(optIdx);
          const optionDisabled = isPartialOption || previewOptionsIncomplete || decisionTextIncomplete;
          const btn = document.createElement("button");
          btn.type = "button";
          btn.className = "m-disc-opt-btn";
          btn.disabled = optionDisabled;
          if (optionDisabled) {
            btn.title = isPartialOption
              ? "Option text is still loading"
              : "Load full decisions before selecting an option";
          }
          if (curSel && curSel.optionIndex === optIdx) {
            btn.classList.add("active");
          }
          btn.textContent = isPartialOption ? `${opt} (loading more text...)` : opt;
          btn.addEventListener("click", () => {
            if (optionDisabled) {
              return;
            }
            mobileDraftRestoredForCurrentTarget = true;
            const existing = activeMobileDecisions.get(dec.id);
            if (existing && existing.optionIndex === optIdx) {
              activeMobileDecisions.delete(dec.id);
            } else {
              activeMobileDecisions.set(dec.id, {
                optionIndex: optIdx,
                optionToken: optToken,
                label: opt,
                wasTruncated: Boolean(dec.optionsTruncated),
              });
            }
            saveCurrentMobileDraft();
            mobileDiscussionNoticeById.delete(detail.id);
            renderMobileDiscussionChips();
            renderMobileDiscussionView();
          });
          opts.append(btn);
        }
        const customBtn = document.createElement("button");
        customBtn.type = "button";
        customBtn.className = "m-disc-opt-btn";
        const customDisabled = decisionTextIncomplete && !selectedDecisions.has(dec.id);
        customBtn.disabled = customDisabled;
        if (customDisabled) {
          customBtn.title = "Load full decisions to read the complete question before answering";
        }
        if (curSel !== null && curSel.optionIndex === null) {
          customBtn.classList.add("active");
        }
        customBtn.textContent = curSel !== null
          ? "Marked answered"
          : "Answer in nudge";
        customBtn.addEventListener("click", () => {
          if (customDisabled) {
            return;
          }
          mobileDraftRestoredForCurrentTarget = true;
          if (activeMobileDecisions.has(dec.id)) {
            activeMobileDecisions.delete(dec.id);
          } else {
            activeMobileDecisions.set(dec.id, { optionIndex: null, label: "" });
            applyKeyboardMode(false, { focus: true });
          }
          saveCurrentMobileDraft();
          mobileDiscussionNoticeById.delete(detail.id);
          renderMobileDiscussionChips();
          renderMobileDiscussionView();
        });
        opts.append(customBtn);
        decCard.append(opts);
      }
      if (needsFullDecisions) {
        const loadDecBtn = document.createElement("button");
        loadDecBtn.type = "button";
        loadDecBtn.className = "btn-secondary btn-sm";
        loadDecBtn.disabled = mobileDecisionsLoading;
        const nextIdx = decCursor.fromIndex;
        const nextOptIdx = decCursor.fromOptionIndex;
        const nextField = decCursor.fromField || "";
        const nextByteOffset = decCursor.fromByteOffset || 0;
        loadDecBtn.textContent = mobileDecisionsLoading
          ? "Loading decisions..."
          : (nextByteOffset > 0 || nextField
              ? `Load remaining decision text (${nextField || "option"})`
              : (nextOptIdx > 0
                  ? `Load more options (from #${nextOptIdx + 1})`
                  : (hasIncompleteDecision && mobileDecisionsPagination.coveredIndices.size === 0
                      ? "Load full decisions"
                      : `Load more decisions (${mobileDecisionsPagination.coveredIndices.size}/${totalDecisions})`)));
        loadDecBtn.addEventListener("click", () => {
          requestMobileDecisionsPage(nextIdx, nextOptIdx, nextField, nextByteOffset);
        });
        decCard.append(loadDecBtn);
      }
      discussionBodyEl.append(decCard);
    }

    // 4. Curated Trail
    const trail = Array.isArray(detail.curatedTrail) ? detail.curatedTrail : [];
    if (trail.length > 0) {
      const trailCard = document.createElement("div");
      trailCard.className = "m-disc-card";
      const hTrail = document.createElement("h3");
      hTrail.className = "m-disc-heading";
      hTrail.textContent = `Curated Trail (${trail.length})`;
      trailCard.append(hTrail);
      for (const item of trail) {
        const line = document.createElement("div");
        line.className = "queue-card-meta";
        line.textContent = `${item.title} (${item.attribution || ""})`;
        const sum = document.createElement("div");
        sum.className = "queue-card-sub";
        sum.textContent = item.summary || "";
        trailCard.append(line, sum);
        if (Array.isArray(item.sourceTurns) && item.sourceTurns.length > 0) {
          const links = document.createElement("div");
          links.className = "m-disc-options";
          for (const tn of item.sourceTurns) {
            const btn = document.createElement("button");
            btn.type = "button";
            btn.className = "m-disc-opt-btn";
            btn.textContent = `Turn ${tn}`;
            btn.addEventListener("click", () => jumpToMobileTurn(Number(tn)));
            links.append(btn);
          }
          trailCard.append(links);
        }
      }
      discussionBodyEl.append(trailCard);
    }

    // 5. Collapsed On-Demand Transcript
    const totalTurns = Number(detail.turnCount || 0);
    const transCard = document.createElement("div");
    transCard.className = "m-disc-card";
    const toggleBtn = document.createElement("button");
    toggleBtn.type = "button";
    toggleBtn.className = "btn-secondary btn-sm";
    toggleBtn.textContent = discussionTranscriptExpanded
      ? `Hide Full Transcript (${totalTurns} turns)`
      : `Show Full Transcript (${totalTurns} turns)`;
    toggleBtn.addEventListener("click", () => {
      discussionTranscriptExpanded = !discussionTranscriptExpanded;
      const sameDisc = discussionTranscriptState.discussionId === detail.id;
      const needsFetch = !sameDisc ||
        discussionTranscriptState.turns.length === 0 ||
        totalTurns > mobileTranscriptLoadedTurnCount ||
        discussionTranscriptState.nextProseByteOffset > 0 ||
        discussionTranscriptState.nextAuxContinuation;
      if (discussionTranscriptExpanded && totalTurns > 0 && needsFetch) {
        requestMobileTranscriptPage(
          sameDisc ? discussionTranscriptState.nextIndex : 0,
          sameDisc ? discussionTranscriptState.nextProseByteOffset : 0,
          sameDisc ? discussionTranscriptState.nextAuxContinuation : false,
          sameDisc ? discussionTranscriptState.nextAuxByteOffset : 0,
        );
        return;
      }
      renderMobileDiscussionView();
    });
    transCard.append(toggleBtn);
    if (discussionTranscriptExpanded) {
      const turns = discussionTranscriptState.discussionId === detail.id
        ? discussionTranscriptState.turns
        : [];
      for (const t of turns) {
        const tc = document.createElement("div");
        tc.className = "m-disc-turn-card";
        tc.dataset.turnNumber = String(t.turnNumber);
        if (highlightedDiscussionTurn === Number(t.turnNumber)) {
          tc.classList.add("highlighted");
        }
        const th = document.createElement("div");
        th.className = "queue-card-meta";
        th.textContent = `T${t.turnNumber} \u00b7 ${t.providerLabel || t.provider} (${t.role}) \u00b7 ${t.verdict}`;
        const tp = document.createElement("div");
        tp.className = "m-disc-brief";
        tp.textContent = t.prose || "";
        tc.append(th, tp);
        if (t.proseTruncated) {
          const trunc = document.createElement("div");
          trunc.className = "queue-card-sub";
          trunc.textContent = "(turn prose continues on next page)";
          tc.append(trunc);
        }
        if (t.brief) {
          const b = document.createElement("div");
          b.className = "queue-card-sub";
          b.textContent = `Brief: ${t.brief}`;
          tc.append(b);
        }
        if (t.hardBlockReason) {
          const hb = document.createElement("div");
          hb.className = "queue-card-sub";
          hb.textContent = `Hard block: ${t.hardBlockReason}`;
          tc.append(hb);
        }
        if (t.disputedDecision) {
          const d = document.createElement("div");
          d.className = "queue-card-sub";
          d.textContent = `Disputed: ${t.disputedDecision}`;
          tc.append(d);
        }
        if (t.evidence) {
          const e = document.createElement("div");
          e.className = "queue-card-sub";
          e.textContent = `Evidence: ${t.evidence}`;
          tc.append(e);
        }
        if (t.resolutionCondition) {
          const r = document.createElement("div");
          r.className = "queue-card-sub";
          r.textContent = `Resolution condition: ${t.resolutionCondition}`;
          tc.append(r);
        }
        if (Array.isArray(t.workingAssumptions) && t.workingAssumptions.length > 0) {
          const wa = document.createElement("div");
          wa.className = "queue-card-sub";
          wa.textContent = `Assumptions: ${t.workingAssumptions.join("; ")}`;
          tc.append(wa);
        }
        if (Array.isArray(t.refs) && t.refs.length > 0) {
          const rf = document.createElement("div");
          rf.className = "queue-card-sub";
          rf.textContent = `Refs: ${t.refs.join(", ")}`;
          tc.append(rf);
        }
        if (t.stderrDiagnostics) {
          const diag = document.createElement("details");
          const sum = document.createElement("summary");
          sum.textContent = t.toolDenialDetected
            ? "Diagnostics (tool denial)"
            : (t.diagnosticsTruncated ? "Diagnostics (compacted)" : "Diagnostics");
          const pre = document.createElement("pre");
          pre.textContent = t.stderrDiagnostics;
          diag.append(sum, pre);
          tc.append(diag);
        }
        if (t.auxContinuation) {
          const auxDetails = document.createElement("details");
          const sum = document.createElement("summary");
          sum.textContent = t.diagnosticsTruncated
            ? "Full turn metadata & diagnostics (more pages)"
            : "Full turn metadata & diagnostics";
          const pre = document.createElement("pre");
          pre.textContent = t.auxContinuation;
          auxDetails.append(sum, pre);
          tc.append(auxDetails);
        }
        transCard.append(tc);
      }
      if (discussionTranscriptState.hasMore) {
        const more = document.createElement("button");
        more.type = "button";
        more.className = "btn-secondary btn-sm";
        more.disabled = discussionTranscriptLoading;
        more.textContent = discussionTranscriptLoading
          ? "Loading..."
          : (discussionTranscriptState.nextAuxContinuation
              ? "Load remaining metadata & diagnostics"
              : (discussionTranscriptState.nextProseByteOffset > 0
                  ? "Load remaining prose"
                  : "Load more turns"));
        more.addEventListener("click", () => {
          requestMobileTranscriptPage(
            discussionTranscriptState.nextIndex,
            discussionTranscriptState.nextProseByteOffset,
            discussionTranscriptState.nextAuxContinuation,
            discussionTranscriptState.nextAuxByteOffset,
          );
        });
        transCard.append(more);
      }
    }
    discussionBodyEl.append(transCard);
  }

  function selectDiscussion(discussionId, openServer = true, options = {}) {
    const { skipSaveDraft = false, fromAutoInitialSelection = false } = options;
    clearKeybarPress();
    if (discussionId) {
      mobileInitialSelectionDone = true;
    }
    const changed = selectedDiscussionId !== discussionId;
    const destinationChanged = changed || openServer || destinationInvalidated !== null ||
      !mobileDraftRestoredForCurrentTarget || fromAutoInitialSelection;
    if (openServer) {
      ++mobileExplicitNavigationEpoch;
      pendingDeepLinkSession = null;
      pendingConfirmedMobileHandoffSessionId = null;
      mobileReconnectSyncPending = false;
      unboundPreAuthorityInputCleared = false;
    }
    // R9-M1: Always bump navigation epoch on local OR broadcast openDiscussion (including
    // reopening the same discussion after an authoritative close).
    ++mobileNavigationEpoch;
    // R14-H1 + R14-M3: Bump destination epoch and cancel pending Send ownership whenever the
    // local input destination changes or explicitly re-selects; never erase an active gesture's
    // cancellation before its remaining release/click/submit events finish.
    if (destinationChanged) {
      ++mobileDestinationEpoch;
      authorizedClickSubmit = null;
      if (hasAnyPendingSendActivation()) {
        cancelPendingSendGesture();
      } else if (openServer) {
        suppressedSubmitEpoch = null;
        lastRejectedClickEpoch = null;
      }
    }
    if (changed) {
      pendingConfirmedMobileHandoffSessionId = null;
    }
    if (!skipSaveDraft) {
      saveCurrentMobileDraft();
    }
    if (openServer) {
      destinationInvalidated = null;
    }
    selectedDiscussionId = discussionId;
    selectedDiscussionSeenInStatus = Boolean(discussionId && findDiscussion(discussionId));
    selectedSessionId = null;
    selectedPaneRef = null;
    if (changed) {
      activeDiscussionDetail = null;
      discussionTranscriptExpanded = false;
      discussionTranscriptLoading = false;
      mobileTranscriptRetryOnOpen = false;
      mobileTranscriptLoadedTurnCount = 0;
      pendingMobileTranscriptRequest = null;
      mobileDecisionsLoading = false;
      pendingMobileDecisionsRequest = null;
      resetMobileDecisionsPagination(discussionId, 0);
      pendingDiscussionScrollTurn = null;
      highlightedDiscussionTurn = null;
      discussionTranscriptState = {
        discussionId,
        totalTurns: 0,
        nextIndex: 0,
        nextProseByteOffset: 0,
        nextAuxContinuation: false,
        nextAuxByteOffset: 0,
        hasMore: false,
        turns: [],
      };
    }
    // R9-H1 + R10-H2: Only explicit local selection restores another destination's parked text and
    // decision selections; server-driven broadcasts and reconnect reconciliation keep text, option
    // selections, and custom-answer markers inactive until explicit reselection or new input.
    if (openServer) {
      restoreMobileDraftForCurrentTarget();
    } else if (changed || destinationInvalidated !== null || !mobileDraftRestoredForCurrentTarget ||
               fromAutoInitialSelection) {
      deactivateCurrentMobileDraftAndDecisions({ fromAutoInitialSelection });
    }
    const savedDiscNotice = discussionId ? mobileDiscussionNoticeById.get(discussionId) : "";
    if (savedDiscNotice) {
      showNotice(savedDiscNotice);
    }
    queueSheet.hidden = true;
    newSheet.hidden = true;
    notifySheet.hidden = true;
    if (openServer && handoffSheet) {
      pendingMobileHandoff = null;
      mobileHandoffTarget = null;
      handoffSheet.hidden = true;
    }
    if (openServer && discussionId) {
      sendDiscussionAction({ action: "open", discussionId });
    }
    if (discussionId) {
      sendDiscussionAction({ action: "refreshDetail", discussionId });
    }
    renderHeader();
    mountSelectedPane();
    renderMobileDiscussionChips();
  }

  function mountSelectedPane() {
    if (selectedDiscussionId !== null) {
      for (const record of paneTerminals.values()) {
        if (terminalSlotEl.contains(record.element)) {
          paneStagingEl.append(record.element);
        }
      }
      activeMountedKey = null;
      clearMobileSelection(true);
      emptyStageEl.hidden = true;
      updateScrollBottomButton(null);
      syncComposeInputAttributes(null);
      applyKeyboardMode(false, { focus: false });
      if (keybarEl) {
        keybarEl.hidden = true;
      }
      if (discussionViewEl) {
        discussionViewEl.hidden = false;
        renderMobileDiscussionView();
      }
      reportVisibility();
      maybeMarkMobileDiscussionSeen();
      return;
    }
    if (discussionViewEl) {
      discussionViewEl.hidden = true;
    }
    if (keybarEl) {
      keybarEl.hidden = false;
    }
    const target = activePaneTarget();
    syncComposeInputAttributes(target);
    applyKeyboardMode(desiredRawModeForTarget(target), { focus: false });
    if (!target) {
      for (const record of paneTerminals.values()) {
        if (terminalSlotEl.contains(record.element)) {
          paneStagingEl.append(record.element);
        }
      }
      activeMountedKey = null;
      clearMobileSelection(true);
      emptyStageEl.hidden = false;
      updateScrollBottomButton(null);
      reportVisibility();
      return;
    }
    emptyStageEl.hidden = true;
    const record = ensurePaneRecord(target.trayKey, target.paneId);
    syncTerminalInputMode(record);
    if (activeMountedKey !== record.key) {
      clearMobileSelection(true);
      for (const existing of paneTerminals.values()) {
        if (terminalSlotEl.contains(existing.element)) {
          paneStagingEl.append(existing.element);
        }
      }
      terminalSlotEl.append(record.element);
      activeMountedKey = record.key;
      requestAnimationFrame(() => {
        if (document.visibilityState === "visible") {
          fitActiveTerminal(true);
        }
        record.terminal.scrollToBottom();
        updateScrollBottomButton(record);
      });
    } else {
      updateScrollBottomButton(record);
    }
    reportVisibility();
  }

  function selectSession(sessionId, focusParent = true, options = {}) {
    const {
      skipSaveDraft = false,
      notifyParentFocus = false,
      fromAutoInitialSelection = false,
    } = options;
    clearKeybarPress();
    if (sessionId) {
      mobileInitialSelectionDone = true;
    }
    ++mobileNavigationEpoch;
    ++mobileDestinationEpoch;
    pendingConfirmedMobileHandoffSessionId = null;
    if (focusParent) {
      ++mobileExplicitNavigationEpoch;
      pendingDeepLinkSession = null;
      mobileReconnectSyncPending = false;
      unboundPreAuthorityInputCleared = false;
    }
    // R14-H1 + R15-H1: Preserve cancellation ownership on BOTH explicit and automatic destination
    // switches so an already-pressed Send button cannot submit the newly selected destination's
    // draft or "\r".
    authorizedClickSubmit = null;
    if (hasAnyPendingSendActivation()) {
      cancelPendingSendGesture();
    } else if (focusParent) {
      suppressedSubmitEpoch = null;
      lastRejectedClickEpoch = null;
    }
    if (!skipSaveDraft) {
      saveCurrentMobileDraft();
    }
    if (focusParent) {
      destinationInvalidated = null;
    }
    selectedDiscussionId = null;
    selectedDiscussionSeenInStatus = false;
    activeDiscussionDetail = null;
    activeMobileDecisions = new Map();
    renderMobileDiscussionChips();
    selectedSessionId = sessionId;
    const session = findSession(sessionId);
    selectedPaneRef = session
      ? { trayKey: session.trayKey, paneId: String(session.paneId) }
      : null;
    if (focusParent) {
      restoreMobileDraftForCurrentTarget();
    } else {
      deactivateCurrentMobileDraftAndDecisions({ fromAutoInitialSelection });
    }
    queueSheet.hidden = true;
    newSheet.hidden = true;
    notifySheet.hidden = true;
    if (handoffSheet) {
      handoffSheet.hidden = true;
    }
    if ((focusParent || notifyParentFocus) && sessionId) {
      sendAgentAction({ action: "focus", sessionId });
    }
    renderHeader();
    mountSelectedPane();
    claimActivePaneSize();
    if (rawKeyboardMode) {
      const target = activePaneTarget();
      if (target) {
        ensurePaneRecord(target.trayKey, target.paneId).terminal.focus();
      }
    }
  }

  function selectPane(trayKey, paneId, focusParent = true, options = {}) {
    const { skipSaveDraft = false, fromAutoInitialSelection = false } = options;
    const pane = findPane(trayKey, paneId);
    if (pane && pane.agentSessionId && findSession(pane.agentSessionId)) {
      selectSession(pane.agentSessionId, focusParent, {
        skipSaveDraft,
        fromAutoInitialSelection,
      });
      return;
    }
    clearKeybarPress();
    if (trayKey && paneId) {
      mobileInitialSelectionDone = true;
    }
    pendingConfirmedMobileHandoffSessionId = null;
    ++mobileNavigationEpoch;
    ++mobileDestinationEpoch;
    if (focusParent) {
      ++mobileExplicitNavigationEpoch;
      pendingDeepLinkSession = null;
      mobileReconnectSyncPending = false;
      unboundPreAuthorityInputCleared = false;
    }
    // R14-H1 + R15-H1: Preserve cancellation ownership across explicit and automatic pane switches.
    authorizedClickSubmit = null;
    if (hasAnyPendingSendActivation()) {
      cancelPendingSendGesture();
    } else if (focusParent) {
      suppressedSubmitEpoch = null;
      lastRejectedClickEpoch = null;
    }
    if (!skipSaveDraft) {
      saveCurrentMobileDraft();
    }
    if (focusParent) {
      destinationInvalidated = null;
    }
    selectedDiscussionId = null;
    selectedDiscussionSeenInStatus = false;
    activeDiscussionDetail = null;
    activeMobileDecisions = new Map();
    renderMobileDiscussionChips();
    selectedSessionId = pane && pane.agentSessionId ? pane.agentSessionId : null;
    selectedPaneRef = { trayKey, paneId: String(paneId) };
    if (focusParent) {
      restoreMobileDraftForCurrentTarget();
    } else {
      deactivateCurrentMobileDraftAndDecisions({ fromAutoInitialSelection });
    }
    queueSheet.hidden = true;
    newSheet.hidden = true;
    notifySheet.hidden = true;
    if (handoffSheet) {
      handoffSheet.hidden = true;
    }
    if (focusParent && trayKey && paneId) {
      sendAgentAction({ action: "focusPane", trayKey, panes: [Number(paneId)] });
    }
    renderHeader();
    mountSelectedPane();
    claimActivePaneSize();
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
    syncMobileInputAvailability();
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
    if (fitBtn) {
      fitBtn.disabled = !target || selectedDiscussionId !== null;
    }
    if (selectedDiscussionId !== null) {
      const discRow = findDiscussion(selectedDiscussionId);
      const topic = activeDiscussionDetail?.topic || discRow?.topic || selectedDiscussionId;
      activeTitleEl.textContent = `Discuss \u00b7 ${topic}`;
      const subParts = [
        activeDiscussionDetail?.stateLabel || discRow?.stateLabel || "Discussion",
      ];
      const resLabel = activeDiscussionDetail?.resolutionLabel || discRow?.resolutionLabel;
      if (resLabel) {
        subParts.push(resLabel);
      }
      if (connectionState !== "connected") {
        subParts.push(connectionState);
      }
      activeSubEl.textContent = subParts.join(" \u00b7 ");
      composeInput.placeholder = "Nudge discussion...";
      return;
    }
    const session = target?.session || null;
    if (destinationInvalidated !== null) {
      activeTitleEl.textContent =
        `${destinationInvalidated.reason || "Session ended"} \u00b7 ${destinationInvalidated.nextOwnerLabel || "Destination changed"}`;
      const subParts = ["Tap Agents or Panes to select destination"];
      if (connectionState !== "connected") {
        subParts.push(connectionState);
      }
      activeSubEl.textContent = subParts.join(" \u00b7 ");
      composeInput.placeholder = "Destination changed \u2014 select target before sending...";
    } else if (session) {
      if (isInactiveAgentTarget(target)) {
        activeTitleEl.textContent =
          `${session.providerLabel || session.provider} (${session.stateLabel || session.state}) \u00b7 ${session.trayLabel}`;
      } else {
        activeTitleEl.textContent = `${session.providerLabel || session.provider} \u00b7 ${session.trayLabel}`;
      }
      const subParts = [session.stateLabel || session.state];
      if (session.reason) {
        subParts.push(session.reason);
      }
      if (connectionState !== "connected") {
        subParts.push(connectionState);
      }
      activeSubEl.textContent = subParts.join(" \u00b7 ");
      composeInput.placeholder = isInactiveAgentTarget(target)
        ? "Session inactive \u2014 resume to send..."
        : "Message agent...";
    } else if (isSyncingAgentPaneTarget(target)) {
      const pane = target.pane;
      activeTitleEl.textContent = `Agent syncing \u00b7 ${pane.trayLabel}`;
      const subParts = ["Syncing agent session..."];
      if (connectionState !== "connected") {
        subParts.push(connectionState);
      }
      activeSubEl.textContent = subParts.join(" \u00b7 ");
      composeInput.placeholder = "Agent session syncing...";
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
      } else if (pane.agentSessionId) {
        const syncPill = document.createElement("span");
        syncPill.className = "pill pill-working";
        syncPill.textContent = "Agent syncing";
        badges.append(syncPill);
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

  function renderTrayProgress() {
    const op = activeTrayOperation();
    const running = op && op.state === "running";
    trayProgressEl.hidden = !running;
    if (running) {
      trayProgressTextEl.textContent = op.branch
        ? `Creating worktree ${op.branch}...`
        : "Creating worktree...";
    }
  }

  function renderTrayConfirm() {
    if (!pendingTrayConfirm || queueSheetTab !== "trays") {
      trayConfirmEl.hidden = true;
      return;
    }
    const exists = traysList().some((t) => t.key === pendingTrayConfirm.trayKey);
    if (!exists) {
      pendingTrayConfirm = null;
      trayConfirmEl.hidden = true;
      return;
    }
    if (pendingTrayConfirm.kind === "clear") {
      trayConfirmTextEl.textContent = `Clear ${pendingTrayConfirm.label}? Closes all panes in this tray.`;
      trayConfirmYesBtn.textContent = "Clear Tray";
    } else {
      trayConfirmTextEl.textContent = `Delete worktree ${pendingTrayConfirm.label}? Permanently removes its directory, branch, and panes.`;
      trayConfirmYesBtn.textContent = "Delete Worktree";
    }
    trayConfirmEl.hidden = false;
  }

  function syncTrayCreateForm() {
    const repos = repositoriesList();
    const op = activeTrayOperation();
    const running = Boolean(op && op.state === "running");
    lastTrayCreateReposSig = syncRepoSelect(trayCreateRepoSelect, lastTrayCreateReposSig);
    trayCreatePanelEl.hidden = !trayCreatePanelOpen;
    trayCreateToggleBtn.textContent = trayCreatePanelOpen ? "Hide Form" : "+ New Tray";
    const hasRepos = repos.length > 0;
    trayCreateRepoSelect.disabled = !hasRepos || running;
    trayCreateBranchInput.disabled = !hasRepos || running;
    trayCreateEmptyEl.hidden = hasRepos;
    trayCreateSubmitBtn.disabled = !hasRepos || running;
    trayCreateSubmitBtn.textContent = running ? "Creating..." : "Create Worktree";
    updateBranchPreview(trayCreateRepoSelect, trayCreateBranchInput, trayCreatePreviewEl);
  }

  function syncRepoNicknamesPanel() {
    if (!repoNicknamesPanelEl || !repoNicknamesToggleBtn) {
      return;
    }
    repoNicknamesPanelEl.hidden = !repoNicknamesPanelOpen;
    repoNicknamesToggleBtn.textContent = repoNicknamesPanelOpen ? "Hide" : "Nicknames";
    if (!repoNicknamesPanelOpen) {
      return;
    }
    const repos = repositoriesList();
    const nicknames = repositoryNicknamesMap();
    const sig = repoNicknamesSig(repos);
    if (repoNicknamesEmptyEl) {
      repoNicknamesEmptyEl.hidden = repos.length > 0;
    }
    if (sig === lastRepoNicknamesPanelSig) {
      return;
    }
    lastRepoNicknamesPanelSig = sig;
    if (!repoNicknamesListEl) {
      return;
    }
    repoNicknamesListEl.replaceChildren();
    for (const repo of repos) {
      const currentNick = typeof nicknames[repo] === "string" ? nicknames[repo] : "";
      const row = document.createElement("div");
      row.className = "repo-nickname-row";

      const pathEl = document.createElement("div");
      pathEl.className = "repo-nickname-path";
      pathEl.textContent = repo;
      row.append(pathEl);

      const controls = document.createElement("div");
      controls.className = "repo-nickname-controls";

      const input = document.createElement("input");
      input.type = "text";
      input.className = "text-input";
      input.value = currentNick;
      input.placeholder = repoBaseName(repo);
      input.autocomplete = "off";
      input.autocapitalize = "off";
      input.spellcheck = false;

      const saveNickname = () => {
        const trimmed = (input.value || "").trim();
        sendAgentAction({
          action: "setRepositoryNickname",
          repositoryRoot: repo,
          nickname: trimmed,
        });
      };

      input.addEventListener("keydown", (event) => {
        if (event.key === "Enter") {
          event.preventDefault();
          saveNickname();
        }
      });

      const saveBtn = document.createElement("button");
      saveBtn.type = "button";
      saveBtn.className = "btn-primary btn-sm";
      saveBtn.textContent = "Save";
      saveBtn.addEventListener("click", saveNickname);

      controls.append(input, saveBtn);
      if (currentNick) {
        const clearBtn = document.createElement("button");
        clearBtn.type = "button";
        clearBtn.className = "btn-ghost btn-sm";
        clearBtn.textContent = "Clear";
        clearBtn.addEventListener("click", () => {
          sendAgentAction({
            action: "setRepositoryNickname",
            repositoryRoot: repo,
            nickname: "",
          });
        });
        controls.append(clearBtn);
      }
      row.append(controls);
      repoNicknamesListEl.append(row);
    }
  }

  function openTrayFromList(tray) {
    if (!tray || tray.available === false) {
      showNotice("Tray is unavailable; delete it to clean up.");
      return;
    }
    const trayPanes = panesList().filter((p) => p.trayKey === tray.key);
    if (tray.live && trayPanes.length > 0) {
      const preferred = trayPanes.find((p) => p.focused) || trayPanes[0];
      selectPane(preferred.trayKey, preferred.paneId, true);
      return;
    }
    pendingLaunchBaselineIds = null;
    pendingLaunchProvider = null;
    pendingShellLaunch = {
      targetTrayKey: tray.key,
      baselineKeys: new Set(panesList().map((p) => paneMapKey(p.trayKey, p.paneId))),
    };
    sendAgentAction({ action: "openTray", trayKey: tray.key });
    queueSheet.hidden = true;
    pendingTrayConfirm = null;
    showNotice(`Opening ${trayShortLabel(tray)}...`);
    reportVisibility();
  }

  function renderTraysTab() {
    const trays = traysList();
    const panes = panesList();
    const query = (traysFilterInput.value || "").trim().toLowerCase();
    const paneCounts = new Map();
    for (const pane of panes) {
      paneCounts.set(pane.trayKey, (paneCounts.get(pane.trayKey) || 0) + 1);
    }

    syncTrayCreateForm();
    syncRepoNicknamesPanel();
    renderTrayConfirm();

    queueListEl.replaceChildren();
    const filtered = trays.filter((tray) => {
      if (!query) {
        return true;
      }
      return tray.label.toLowerCase().includes(query) ||
        tray.key.toLowerCase().includes(query) ||
        trayShortLabel(tray).toLowerCase().includes(query);
    });
    if (filtered.length === 0) {
      const empty = document.createElement("p");
      empty.className = "notify-status";
      empty.textContent = "No matching trays.";
      queueListEl.append(empty);
      return;
    }

    for (const tray of filtered) {
      const card = document.createElement("div");
      card.className = "queue-card";
      if (tray.active) {
        card.classList.add("selected");
      }
      card.setAttribute("role", "listitem");

      const top = document.createElement("div");
      top.className = "queue-card-top";
      const badges = document.createElement("div");
      badges.className = "queue-card-badges";

      if (tray.active) {
        const activePill = document.createElement("span");
        activePill.className = "pill pill-desktop";
        activePill.textContent = "Active";
        badges.append(activePill);
      } else if (tray.live) {
        const livePill = document.createElement("span");
        livePill.className = "pill pill-working";
        livePill.textContent = "Live";
        badges.append(livePill);
      } else if (tray.available === false) {
        const unavailPill = document.createElement("span");
        unavailPill.className = "pill pill-closed";
        unavailPill.textContent = "Unavailable";
        badges.append(unavailPill);
      } else {
        const idlePill = document.createElement("span");
        idlePill.className = "pill pill-idle";
        idlePill.textContent = "Idle";
        badges.append(idlePill);
      }

      const kindPill = document.createElement("span");
      kindPill.className = tray.kind === "worktree" ? "pill pill-shell" : "pill";
      kindPill.textContent = tray.kind === "worktree" ? "Worktree" : "Anonymous";
      badges.append(kindPill);

      if (tray.protected) {
        const protPill = document.createElement("span");
        protPill.className = "pill pill-priority";
        protPill.textContent = "Protected";
        badges.append(protPill);
      }

      const count = paneCounts.get(tray.key) || 0;
      if (count > 0) {
        const countEl = document.createElement("span");
        countEl.className = "queue-card-age";
        countEl.textContent = `${count} pane${count === 1 ? "" : "s"}`;
        top.append(badges, countEl);
      } else {
        top.append(badges);
      }
      card.append(top);

      const meta = document.createElement("div");
      meta.className = "queue-card-meta";
      meta.textContent = trayShortLabel(tray);
      card.append(meta);

      const fullPath = trayWorktreePath(tray);
      if (fullPath) {
        const sub = document.createElement("div");
        sub.className = "queue-card-sub";
        sub.textContent = fullPath;
        card.append(sub);
      }

      const actions = document.createElement("div");
      actions.className = "queue-card-actions";
      if (tray.available !== false) {
        const openBtn = document.createElement("button");
        openBtn.type = "button";
        openBtn.className = "btn-secondary btn-sm";
        openBtn.textContent = tray.live ? "Open" : "Start";
        openBtn.addEventListener("click", (event) => {
          event.stopPropagation();
          openTrayFromList(tray);
        });
        actions.append(openBtn);
      }
      if (tray.live) {
        const clearBtn = document.createElement("button");
        clearBtn.type = "button";
        clearBtn.className = "btn-ghost btn-sm";
        clearBtn.textContent = "Clear";
        clearBtn.addEventListener("click", (event) => {
          event.stopPropagation();
          pendingTrayConfirm = {
            kind: "clear",
            trayKey: tray.key,
            label: trayShortLabel(tray),
          };
          renderTrayConfirm();
        });
        actions.append(clearBtn);
      }
      if (tray.kind === "worktree" && !tray.protected) {
        const deleteBtn = document.createElement("button");
        deleteBtn.type = "button";
        deleteBtn.className = "btn-danger-ghost btn-sm";
        deleteBtn.textContent = "Delete";
        deleteBtn.addEventListener("click", (event) => {
          event.stopPropagation();
          pendingTrayConfirm = {
            kind: "remove",
            trayKey: tray.key,
            label: trayShortLabel(tray),
          };
          renderTrayConfirm();
        });
        actions.append(deleteBtn);
      }
      if (actions.childElementCount > 0) {
        card.append(actions);
      }

      if (tray.available !== false) {
        card.addEventListener("click", () => {
          openTrayFromList(tray);
        });
      }
      queueListEl.append(card);
    }
  }

  function syncLedgerAddForm() {
    if (!ledgerAddPanelEl) {
      return;
    }
    const repos = repositoriesList();
    const sig = repoNicknamesSig(repos);
    if (sig !== lastLedgerAddReposSig) {
      lastLedgerAddReposSig = sig;
      const previous = ledgerAddRepoSelect.value;
      ledgerAddRepoSelect.replaceChildren();
      const globalOpt = document.createElement("option");
      globalOpt.value = "";
      globalOpt.textContent = "Global (any repository)";
      ledgerAddRepoSelect.append(globalOpt);
      for (const repo of repos) {
        const opt = document.createElement("option");
        opt.value = repo;
        opt.textContent = `${repoDisplayName(repo)} (${repo})`;
        ledgerAddRepoSelect.append(opt);
      }
      if (previous && repos.includes(previous)) {
        ledgerAddRepoSelect.value = previous;
      } else {
        ledgerAddRepoSelect.value = preferredDefaultRepo(repos) || "";
      }
    }
    ledgerAddPanelEl.hidden = !ledgerAddPanelOpen;
    if (ledgerAddToggleBtn) {
      ledgerAddToggleBtn.textContent = ledgerAddPanelOpen ? "Hide" : "+ Idea";
    }
  }

  function syncNewLedgerBanner() {
    if (!newLedgerBannerEl || !newLedgerTextEl) {
      return;
    }
    if (pendingDispatchLedgerItem) {
      newLedgerTextEl.textContent =
        `Ledger ${pendingDispatchLedgerItem.id}: ${pendingDispatchLedgerItem.title}`;
      newLedgerBannerEl.hidden = false;
    } else {
      newLedgerTextEl.textContent = "";
      newLedgerBannerEl.hidden = true;
    }
  }

  function openNewSheetForLedgerItem(item) {
    if (!item) {
      return;
    }
    pendingDispatchLedgerItem = item;
    clearMobileSelection(true);
    queueSheet.hidden = true;
    notifySheet.hidden = true;
    newSheet.hidden = false;
    const repos = repositoriesList();
    const preferredRepo = item.repositoryRoot || preferredDefaultRepo(repos);
    if (repos.length > 0 && preferredRepo) {
      newSheetTrayMode = "new";
      lastNewTrayReposSig = syncRepoSelect(newTrayRepoSelect, lastNewTrayReposSig);
      if (repos.includes(preferredRepo)) {
        newTrayRepoSelect.value = preferredRepo;
      }
      newTrayBranchInput.value = item.autoBranch || item.suggestedBranch || "";
    } else {
      newSheetTrayMode = "existing";
      if (!selectedTrayKey && latestStatus?.trayKey) {
        selectedTrayKey = latestStatus.trayKey;
      }
    }
    initialPromptInput.value = item.dispatchPrompt || item.title || "";
    syncNewLedgerBanner();
    selectedDiscussionMode = "synthesis";
    selectedDiscussionManager = "antigravity";
    selectedDiscussionContributors = new Set(["antigravity", "codex"]);
    selectedDiscussionAutopilot = true;
    selectedDiscussionImplementer = "";
    renderTrayList();
    syncNewTrayModeUi();
    syncNewSheetLabels();
    reportVisibility();
  }

  function parseOptionalMobileScore(raw) {
    const trimmed = String(raw ?? "").trim();
    if (!trimmed) {
      return { empty: true, valid: true, value: null };
    }
    if (!/^\d+$/.test(trimmed)) {
      return { empty: false, valid: false, value: null };
    }
    const parsed = Number.parseInt(trimmed, 10);
    if (!Number.isInteger(parsed) || parsed < 0 || parsed > 100) {
      return { empty: false, valid: false, value: null };
    }
    return { empty: false, valid: true, value: parsed };
  }

  function summarizeMobileLedgerPriority(item) {
    const entries = Array.isArray(item?.priorityScores) ? item.priorityScores : [];
    let sum = 0;
    let count = 0;
    for (const entry of entries) {
      if (entry && typeof entry.score === "number" && entry.score >= 0 && entry.score <= 100) {
        sum += entry.score;
        count += 1;
      }
    }
    if (count > 0) {
      const tenths = Math.floor((sum * 10 + Math.floor(count / 2)) / count);
      const whole = Math.floor(tenths / 10);
      const frac = tenths % 10;
      return {
        hasScore: true,
        value: sum / count,
        label: frac === 0 ? String(whole) : `${whole}.${frac}`,
      };
    }
    if (typeof item?.priorityScore === "number" && Number.isFinite(item.priorityScore)) {
      return {
        hasScore: true,
        value: item.priorityScore,
        label: String(Math.round(item.priorityScore * 10) / 10),
      };
    }
    return { hasScore: false, value: null, label: "" };
  }

  function findMobileLedgerHumanScore(item) {
    const entries = Array.isArray(item?.priorityScores) ? item.priorityScores : [];
    for (const entry of entries) {
      if (entry && entry.scorer === "human" && typeof entry.score === "number") {
        return entry.score;
      }
    }
    return null;
  }

  function renderLedgerTab() {
    syncLedgerAddForm();
    if (ledgerStatusTabsEl) {
      for (const btn of ledgerStatusTabsEl.querySelectorAll("button[data-ledger-status]")) {
        btn.classList.toggle("active", btn.dataset.ledgerStatus === ledgerStatusFilter);
      }
    }
    const visible = ledgerItems.filter((item) => {
      if (ledgerStatusFilter === "all") {
        return true;
      }
      return item.status === ledgerStatusFilter;
    });
    queueListEl.replaceChildren();
    if (visible.length === 0) {
      const empty = document.createElement("p");
      empty.className = "notify-status";
      empty.textContent = ledgerItems.length === 0
        ? "No ideas logged yet. Tap + Idea to capture work for later or dispatch straight to an agent."
        : "No ledger items match this filter.";
      queueListEl.append(empty);
      return;
    }

    for (const item of visible) {
      const card = document.createElement("div");
      card.className = item.status === "in_progress"
        ? "queue-card state-working"
        : "queue-card";
      card.setAttribute("role", "listitem");

      const top = document.createElement("div");
      top.className = "queue-card-top";
      const badges = document.createElement("div");
      badges.className = "queue-card-badges";

      const idPill = document.createElement("span");
      idPill.className = "pill pill-ledger";
      idPill.textContent = item.id;
      badges.append(idPill);

      const statusPill = document.createElement("span");
      statusPill.className = item.status === "in_progress"
        ? "pill pill-working"
        : (item.status === "done" ? "pill pill-desktop" : "pill pill-idle");
      statusPill.textContent = item.statusLabel || item.status;
      badges.append(statusPill);

      if (item.createdBy) {
        const byPill = document.createElement("span");
        byPill.className = "pill";
        byPill.textContent = item.createdBy;
        badges.append(byPill);
      }

      if (item.repositoryRoot) {
        const repoPill = document.createElement("span");
        repoPill.className = "pill pill-shell";
        repoPill.textContent = repoDisplayName(item.repositoryRoot);
        badges.append(repoPill);
      }

      const priority = summarizeMobileLedgerPriority(item);
      if (priority.hasScore) {
        const scorePill = document.createElement("span");
        let tierClass = "pill pill-priority";
        if (priority.value >= 75) {
          tierClass = "pill pill-priority pill-priority-high";
        } else if (priority.value < 40) {
          tierClass = "pill pill-priority pill-priority-low";
        }
        scorePill.className = tierClass;
        scorePill.textContent = `P ${priority.label}`;
        badges.append(scorePill);
      }

      top.append(badges);
      card.append(top);

      const meta = document.createElement("div");
      meta.className = "queue-card-meta";
      meta.textContent = item.title;
      card.append(meta);

      if (item.details) {
        const details = document.createElement("div");
        details.className = "queue-card-prompt";
        details.textContent = item.details;
        card.append(details);
      }

      if (Array.isArray(item.tags) && item.tags.length > 0) {
        const tags = document.createElement("div");
        tags.className = "ledger-card-tags";
        for (const tag of item.tags) {
          const pill = document.createElement("span");
          pill.className = "pill";
          pill.textContent = `#${tag}`;
          tags.append(pill);
        }
        card.append(tags);
      }

      const scoreEntries = Array.isArray(item.priorityScores) ? item.priorityScores : [];
      if (scoreEntries.length > 0) {
        const scoresEl = document.createElement("div");
        scoresEl.className = "ledger-card-scores";
        for (const entry of scoreEntries) {
          const pill = document.createElement("span");
          pill.className = entry.scorer === "human" ? "pill pill-score-human" : "pill";
          const label = entry.scorer === "human" ? "Human" : entry.scorer;
          pill.textContent = `${label}: ${entry.score}`;
          scoresEl.append(pill);
        }
        card.append(scoresEl);
      }

      const humanScore = findMobileLedgerHumanScore(item);
      if (mobileScoringLedgerId === item.id) {
        const scoreRow = document.createElement("div");
        scoreRow.className = "ledger-mobile-score-row";
        const scoreInput = document.createElement("input");
        scoreInput.type = "number";
        scoreInput.min = "0";
        scoreInput.max = "100";
        scoreInput.step = "1";
        scoreInput.inputMode = "numeric";
        scoreInput.className = "text-input ledger-mobile-score-input";
        scoreInput.placeholder = "0-100";
        scoreInput.value = humanScore !== null ? String(humanScore) : "";
        scoreRow.append(scoreInput);

        const saveBtn = document.createElement("button");
        saveBtn.type = "button";
        saveBtn.className = "btn-primary btn-sm";
        saveBtn.textContent = "Save";
        saveBtn.addEventListener("click", (event) => {
          event.stopPropagation();
          const parsed = parseOptionalMobileScore(scoreInput.value);
          if (parsed.empty) {
            if (humanScore !== null) {
              sendLedgerAction({ action: "clearScore", itemId: item.id, scorer: "human" });
            }
            mobileScoringLedgerId = null;
            renderLedgerTab();
            return;
          }
          if (!parsed.valid) {
            showNotice("Priority score must be 0 to 100");
            return;
          }
          mobileScoringLedgerId = null;
          sendLedgerAction({
            action: "setScore",
            itemId: item.id,
            scorer: "human",
            score: parsed.value,
          });
        });
        scoreRow.append(saveBtn);

        if (humanScore !== null) {
          const clearBtn = document.createElement("button");
          clearBtn.type = "button";
          clearBtn.className = "btn-ghost btn-sm";
          clearBtn.textContent = "Clear";
          clearBtn.addEventListener("click", (event) => {
            event.stopPropagation();
            mobileScoringLedgerId = null;
            sendLedgerAction({ action: "clearScore", itemId: item.id, scorer: "human" });
          });
          scoreRow.append(clearBtn);
        }

        const cancelBtn = document.createElement("button");
        cancelBtn.type = "button";
        cancelBtn.className = "btn-ghost btn-sm";
        cancelBtn.textContent = "Cancel";
        cancelBtn.addEventListener("click", (event) => {
          event.stopPropagation();
          mobileScoringLedgerId = null;
          renderLedgerTab();
        });
        scoreRow.append(cancelBtn);
        card.append(scoreRow);
      }

      const actions = document.createElement("div");
      actions.className = "queue-card-actions";

      if (item.linkedDiscussionId) {
        const jumpBtn = document.createElement("button");
        jumpBtn.type = "button";
        jumpBtn.className = "btn-secondary btn-sm";
        jumpBtn.textContent = "Discuss";
        jumpBtn.addEventListener("click", (event) => {
          event.stopPropagation();
          selectDiscussion(item.linkedDiscussionId, true);
        });
        actions.append(jumpBtn);
      } else if (item.linkedSessionId && findSession(item.linkedSessionId)) {
        const jumpBtn = document.createElement("button");
        jumpBtn.type = "button";
        jumpBtn.className = "btn-secondary btn-sm";
        jumpBtn.textContent = "Jump";
        jumpBtn.addEventListener("click", (event) => {
          event.stopPropagation();
          selectSession(item.linkedSessionId, true);
        });
        actions.append(jumpBtn);
      } else if (item.linkedTrayKey) {
        const linkedTray = traysList().find((t) => t.key === item.linkedTrayKey);
        if (linkedTray) {
          const jumpBtn = document.createElement("button");
          jumpBtn.type = "button";
          jumpBtn.className = "btn-secondary btn-sm";
          jumpBtn.textContent = "Jump";
          jumpBtn.addEventListener("click", (event) => {
            event.stopPropagation();
            openTrayFromList(linkedTray);
          });
          actions.append(jumpBtn);
        }
      }

      const launchItemBtn = document.createElement("button");
      launchItemBtn.type = "button";
      launchItemBtn.className = "btn-primary btn-sm";
      launchItemBtn.textContent = "Launch";
      launchItemBtn.addEventListener("click", (event) => {
        event.stopPropagation();
        openNewSheetForLedgerItem(item);
      });
      actions.append(launchItemBtn);

      const scoreBtn = document.createElement("button");
      scoreBtn.type = "button";
      scoreBtn.className = "btn-ghost btn-sm";
      scoreBtn.textContent = "Score";
      scoreBtn.addEventListener("click", (event) => {
        event.stopPropagation();
        mobileScoringLedgerId = mobileScoringLedgerId === item.id ? null : item.id;
        renderLedgerTab();
      });
      actions.append(scoreBtn);

      const nextStatus = (item.status === "done" || item.status === "archived") ? "open" : "done";
      const statusBtn = document.createElement("button");
      statusBtn.type = "button";
      statusBtn.className = "btn-ghost btn-sm";
      statusBtn.textContent = nextStatus === "done" ? "Done" : "Reopen";
      statusBtn.addEventListener("click", (event) => {
        event.stopPropagation();
        sendLedgerAction({ action: "setStatus", itemId: item.id, status: nextStatus });
      });
      actions.append(statusBtn);

      if (item.status !== "archived") {
        const archBtn = document.createElement("button");
        archBtn.type = "button";
        archBtn.className = "btn-ghost btn-sm";
        archBtn.textContent = "Archive";
        archBtn.addEventListener("click", (event) => {
          event.stopPropagation();
          sendLedgerAction({ action: "setStatus", itemId: item.id, status: "archived" });
        });
        actions.append(archBtn);
      }

      card.append(actions);
      queueListEl.append(card);
    }
  }

  function renderQueue() {
    const sessions = sessionsList();
    const panes = panesList();
    const trays = traysList();
    const liveTrays = trays.filter((t) => t.live).length;
    const worktreeTrays = trays.filter((t) => t.kind === "worktree").length;
    const counts = latestStatus?.agentQueue?.counts || { agents: 0, working: 0, action: 0, unread: 0 };
    const ledgerCounts = latestStatus?.ledger?.counts || { open: 0, inProgress: 0, done: 0, archived: 0 };
    const ledgerPending = (ledgerCounts.open || 0) + (ledgerCounts.inProgress || 0);
    tabAgentsBtn.textContent = `Agents (${sessions.length})`;
    tabPanesBtn.textContent = `Panes (${panes.length})`;
    tabTraysBtn.textContent = `Trays (${liveTrays})`;
    if (tabLedgerBtn) {
      tabLedgerBtn.textContent = `Ledger (${ledgerPending})`;
      tabLedgerBtn.classList.toggle("active", queueSheetTab === "ledger");
      tabLedgerBtn.setAttribute("aria-selected", String(queueSheetTab === "ledger"));
    }
    tabAgentsBtn.classList.toggle("active", queueSheetTab === "agents");
    tabPanesBtn.classList.toggle("active", queueSheetTab === "panes");
    tabTraysBtn.classList.toggle("active", queueSheetTab === "trays");
    tabAgentsBtn.setAttribute("aria-selected", String(queueSheetTab === "agents"));
    tabPanesBtn.setAttribute("aria-selected", String(queueSheetTab === "panes"));
    tabTraysBtn.setAttribute("aria-selected", String(queueSheetTab === "trays"));

    renderTrayProgress();
    traysControlsEl.hidden = queueSheetTab !== "trays";
    if (ledgerControlsEl) {
      ledgerControlsEl.hidden = queueSheetTab !== "ledger";
    }

    if (queueSheetTab === "ledger") {
      queueSummaryEl.textContent =
        `${ledgerCounts.open || 0} open \u00b7 ${ledgerCounts.inProgress || 0} active \u00b7 ${ledgerCounts.done || 0} done`;
      archiveConfirmEl.hidden = true;
      trayConfirmEl.hidden = true;
      renderLedgerTab();
      return;
    }

    if (queueSheetTab === "trays") {
      queueSummaryEl.textContent = `${liveTrays} live \u00b7 ${worktreeTrays} worktree${worktreeTrays === 1 ? "" : "s"}`;
      archiveConfirmEl.hidden = true;
      renderTraysTab();
      return;
    }

    trayConfirmEl.hidden = true;

    if (queueSheetTab === "panes") {
      queueSummaryEl.textContent = `${panes.length} live pane${panes.length === 1 ? "" : "s"} across workspace`;
      archiveConfirmEl.hidden = true;
      renderPanesTab();
      return;
    }

    queueSummaryEl.textContent =
      `${counts.agents} active \u00b7 ${counts.action} action \u00b7 ${counts.unread} unread \u00b7 ${counts.working} working`;
    syncArmedMobileArchive(latestStatus);
    archiveConfirmEl.hidden = armedMobileArchive === null;
    if (archiveConfirmTextEl) {
      if (armedMobileArchive && armedMobileArchive.kind === "discussion") {
        const label = armedMobileArchive.topic
          ? `"${armedMobileArchive.topic}" (${armedMobileArchive.discussionId})`
          : armedMobileArchive.discussionId;
        archiveConfirmTextEl.textContent = armedMobileArchive.replaced
          ? `Archive target changed to ${label} \u2014 tap again to confirm`
          : `Stop working discussion ${label} and archive?`;
      } else if (armedMobileArchive && armedMobileArchive.kind === "agent") {
        const label = armedMobileArchive.sessionId || "working agent";
        archiveConfirmTextEl.textContent = armedMobileArchive.replaced
          ? `Archive target changed to agent ${label} \u2014 tap again to confirm`
          : `Stop working agent ${label} and archive?`;
      } else {
        archiveConfirmTextEl.textContent = "Stop working agent and archive?";
      }
    }

    queueListEl.replaceChildren();
    if (sessions.length === 0) {
      const empty = document.createElement("p");
      empty.className = "notify-status";
      empty.textContent = "No active agents or discussions yet. Switch to Panes to view desktop panes, or tap + New to start a discussion or agent.";
      queueListEl.append(empty);
      return;
    }

    for (const session of sessions) {
      if (session.kind === "discussion") {
        const card = document.createElement("div");
        card.className = `queue-card state-${session.state}`;
        if (session.id === selectedDiscussionId) {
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

        const kindPill = document.createElement("span");
        kindPill.className = "pill pill-desktop";
        const parts = Array.isArray(session.participantLabels) && session.participantLabels.length > 0
          ? session.participantLabels.join(" + ")
          : "Discuss";
        if (session.mode === "synthesis" && (session.managerProviderLabel || session.managerProvider)) {
          const mgrLabel = session.managerProviderLabel || session.managerProvider;
          kindPill.textContent = `Synth \u00b7 ${mgrLabel} \u2190 ${parts}`;
        } else {
          kindPill.textContent = `Discuss \u00b7 ${parts}`;
        }
        badges.append(kindPill);

        if (session.resolutionLabel) {
          const resPill = document.createElement("span");
          const tone = session.resolutionStatus === "verified"
            ? "pill-agreed"
            : (session.resolutionStatus === "synthesized"
                ? "pill-synthesized"
                : ((session.resolutionStatus === "recommendationWithDissent" ||
                    session.resolutionStatus === "operationalFailure")
                    ? "pill-controversial"
                    : "pill-pending"));
          resPill.className = `pill ${tone}`;
          resPill.textContent = session.resolutionLabel;
          badges.append(resPill);
        }

        if (session.ledgerItemId) {
          const ledgerPill = document.createElement("span");
          ledgerPill.className = "pill pill-ledger";
          ledgerPill.textContent = session.ledgerItemId;
          badges.append(ledgerPill);
        }

        const age = document.createElement("span");
        age.className = "queue-card-age";
        age.textContent = session.age || "";
        top.append(badges, age);
        card.append(top);

        const meta = document.createElement("div");
        meta.className = "queue-card-meta";
        meta.textContent = session.topic || session.id;
        card.append(meta);

        const sub = document.createElement("div");
        sub.className = "queue-card-sub";
        sub.textContent =
          `${session.workspacePath || session.trayLabel} \u00b7 ${session.isGitRepository ? "Git" : "Non-Git"} \u00b7 T${session.turnCount || 0}`;
        card.append(sub);

        if (session.reason) {
          const reason = document.createElement("div");
          reason.className = "queue-card-reason";
          reason.textContent = session.reason;
          card.append(reason);
        }

        const actions = document.createElement("div");
        actions.className = "queue-card-actions";
        const archiveBtn = document.createElement("button");
        archiveBtn.type = "button";
        archiveBtn.className = "btn-ghost btn-sm";
        archiveBtn.textContent = "Archive";
        archiveBtn.addEventListener("click", (event) => {
          event.stopPropagation();
          sendDiscussionAction({ action: "archive", discussionId: session.id });
        });
        actions.append(archiveBtn);
        card.append(actions);

        card.addEventListener("click", () => {
          selectDiscussion(session.id, true);
        });
        queueListEl.append(card);
        continue;
      }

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

      if (session.spawnedBy) {
        const spawnedPill = document.createElement("span");
        spawnedPill.className = "pill pill-provenance";
        spawnedPill.textContent = `via ${session.spawnedBy}`;
        badges.append(spawnedPill);
      }

      if (session.ledgerItemId) {
        const ledgerPill = document.createElement("span");
        ledgerPill.className = "pill pill-ledger";
        ledgerPill.textContent = session.ledgerItemId;
        badges.append(ledgerPill);
      }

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
    const trays = traysList().filter((tray) => tray.available !== false);
    const query = (trayFilterInput.value || "").trim().toLowerCase();
    if (!selectedTrayKey || !trays.some((t) => t.key === selectedTrayKey)) {
      if (latestStatus?.trayKey && trays.some((t) => t.key === latestStatus.trayKey)) {
        selectedTrayKey = latestStatus.trayKey;
      } else if (trays.length > 0) {
        selectedTrayKey = trays[0].key;
      } else {
        selectedTrayKey = "";
      }
    }
    trayListEl.replaceChildren();
    const filtered = trays.filter((tray) => {
      if (!query) {
        return true;
      }
      return tray.label.toLowerCase().includes(query) ||
        tray.key.toLowerCase().includes(query) ||
        trayShortLabel(tray).toLowerCase().includes(query);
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
      const textWrap = document.createElement("span");
      textWrap.className = "tray-option-text";
      const label = document.createElement("span");
      label.className = "tray-option-label";
      label.textContent = trayShortLabel(tray);
      textWrap.append(label);
      const fullPath = trayWorktreePath(tray);
      if (fullPath) {
        const sub = document.createElement("span");
        sub.className = "tray-option-sub";
        sub.textContent = fullPath;
        textWrap.append(sub);
      }
      const tag = document.createElement("span");
      tag.className = "tray-option-tag";
      tag.textContent = tray.active ? "Active" : (tray.live ? "Live" : (tray.kind === "worktree" ? "Worktree" : "Idle"));
      btn.append(textWrap, tag);
      btn.addEventListener("click", () => {
        selectedTrayKey = tray.key;
        renderTrayList();
      });
      trayListEl.append(btn);
    }
  }

  function syncNewTrayModeUi() {
    const isNew = newSheetTrayMode === "new";
    for (const btn of trayModePickerEl.querySelectorAll("button[data-tray-mode]")) {
      btn.classList.toggle("active", btn.dataset.trayMode === newSheetTrayMode);
    }
    existingTrayFieldsEl.hidden = isNew;
    newTrayFieldsEl.hidden = !isNew;
    if (isNew) {
      const repos = repositoriesList();
      const op = activeTrayOperation();
      const running = Boolean(op && op.state === "running");
      lastNewTrayReposSig = syncRepoSelect(newTrayRepoSelect, lastNewTrayReposSig);
      const hasRepos = repos.length > 0;
      newTrayRepoSelect.disabled = !hasRepos || running;
      newTrayBranchInput.disabled = !hasRepos || running;
      newTrayEmptyEl.hidden = hasRepos;
      updateBranchPreview(newTrayRepoSelect, newTrayBranchInput, newTrayPreviewEl);
    }
    syncNewSheetLabels();
  }

  function mobileArchiveTargetKey(target) {
    if (!target) {
      return null;
    }
    if (target.kind === "discussion") {
      return `discussion:${target.discussionId}:${target.generation}`;
    }
    return `agent:${target.sessionId}:${target.generation}`;
  }

  function syncArmedMobileArchive(status) {
    const q = status?.agentQueue || null;
    const pendingDiscId = q?.pendingArchiveDiscussionId || "";
    const pendingDiscGen = Number(q?.pendingArchiveDiscussionGeneration || 0);
    const pendingDiscTopic = q?.pendingArchiveDiscussionTopic || "";
    const pendingAgentId = q?.pendingArchiveSessionId || "";
    const pendingAgentGen = Number(q?.pendingArchiveSessionGeneration || 0);
    if (!pendingDiscId && !pendingAgentId) {
      if (armedMobileArchive !== null && !armedMobileArchive.submitted) {
        lastUnresolvedMobileArchiveKey = mobileArchiveTargetKey(armedMobileArchive);
      }
      armedMobileArchive = null;
      return;
    }
    if (pendingDiscId) {
      const nextKey = `discussion:${pendingDiscId}:${pendingDiscGen}`;
      const sameTarget = armedMobileArchive !== null &&
        mobileArchiveTargetKey(armedMobileArchive) === nextKey;
      if (!sameTarget) {
        const replaced = (armedMobileArchive !== null &&
            mobileArchiveTargetKey(armedMobileArchive) !== nextKey) ||
          (armedMobileArchive === null && lastUnresolvedMobileArchiveKey !== null &&
            lastUnresolvedMobileArchiveKey !== nextKey);
        armedMobileArchive = {
          kind: "discussion",
          discussionId: pendingDiscId,
          generation: pendingDiscGen,
          topic: pendingDiscTopic,
          replaced,
          submitted: false,
        };
      } else if (pendingDiscTopic && !armedMobileArchive.topic) {
        armedMobileArchive.topic = pendingDiscTopic;
      }
      return;
    }
    const nextKey = `agent:${pendingAgentId}:${pendingAgentGen}`;
    const sameTarget = armedMobileArchive !== null &&
      mobileArchiveTargetKey(armedMobileArchive) === nextKey;
    if (!sameTarget) {
      const replaced = (armedMobileArchive !== null &&
          mobileArchiveTargetKey(armedMobileArchive) !== nextKey) ||
        (armedMobileArchive === null && lastUnresolvedMobileArchiveKey !== null &&
          lastUnresolvedMobileArchiveKey !== nextKey);
      armedMobileArchive = {
        kind: "agent",
        sessionId: pendingAgentId,
        generation: pendingAgentGen,
        replaced,
        submitted: false,
      };
    }
  }

  function applyParentStatus(status) {
    saveCurrentMobileDraft();
    const statusIncomplete = Boolean(status?.statusTruncated || !status?.agentQueue);
    const queueIncomplete = isIncompleteQueueStatus(status);
    const partialQueueOmittedOpenDisc = Boolean(
      status?.agentQueue?.sessionsTruncated &&
      typeof status.agentQueue.openDiscussionId !== "string" &&
      latestStatus?.agentQueue?.openDiscussionId,
    );
    if (statusIncomplete && latestStatus) {
      latestStatus = {
        ...latestStatus,
        ...status,
        agentQueue: status.agentQueue || latestStatus.agentQueue,
        panes: Array.isArray(status.panes) ? status.panes : latestStatus.panes,
        trays: Array.isArray(status.trays) ? status.trays : latestStatus.trays,
        repositories: Array.isArray(status.repositories)
          ? status.repositories
          : latestStatus.repositories,
        trayOperation: status.trayOperation !== undefined
          ? status.trayOperation
          : latestStatus.trayOperation,
      };
    } else if (partialQueueOmittedOpenDisc) {
      latestStatus = {
        ...status,
        agentQueue: {
          ...status.agentQueue,
          openDiscussionId: latestStatus.agentQueue.openDiscussionId,
        },
      };
    } else {
      latestStatus = status;
    }
    if (!statusIncomplete) {
      mobileAuthorityPending = false;
      syncArmedMobileArchive(status);
    }
    if (status.hostResources) {
      applyHostResources(status.hostResources);
    }
    const sessions = sessionsList();
    const panes = panesList();

    if (pendingDeepLinkSession !== null) {
      // R12-H2 + R13-M3: Bind delayed session deep links to the EXPLICIT navigation epoch so
      // automatic initial fallback selection does not cancel a legitimate delayed URL target,
      // while intervening explicit local navigation cancels it immediately and automatic resolution
      // still blurs composer focus and clears visible drafts.
      if (pendingDeepLinkSession.explicitNavigationEpoch !== mobileExplicitNavigationEpoch) {
        pendingDeepLinkSession = null;
      } else {
        const target = findSession(pendingDeepLinkSession.sessionId);
        if (target) {
          const id = pendingDeepLinkSession.sessionId;
          const fromInitial = !hasBoundMobileDestination();
          pendingDeepLinkSession = null;
          selectSession(id, false, {
            skipSaveDraft: false,
            notifyParentFocus: true,
            fromAutoInitialSelection: fromInitial,
          });
        }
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
        selectSession(newcomer.id, false, { skipSaveDraft: true });
      }
    }

    if (pendingShellLaunch !== null) {
      let created = null;
      if (pendingShellLaunch.targetTrayKey) {
        created = panes.find(
          (p) => !pendingShellLaunch.baselineKeys.has(paneMapKey(p.trayKey, p.paneId)) &&
            p.trayKey === pendingShellLaunch.targetTrayKey,
        ) || panes.find(
          (p) => !pendingShellLaunch.baselineKeys.has(paneMapKey(p.trayKey, p.paneId)),
        );
      } else {
        created = panes.find(
          (p) => !pendingShellLaunch.baselineKeys.has(paneMapKey(p.trayKey, p.paneId)) &&
            p.trayKey.startsWith("worktree:"),
        ) || panes.find(
          (p) => !pendingShellLaunch.baselineKeys.has(paneMapKey(p.trayKey, p.paneId)),
        );
      }
      if (created) {
        pendingShellLaunch = null;
        selectPane(created.trayKey, created.paneId, false, { skipSaveDraft: true });
      }
    }

    const trayOp = activeTrayOperation();
    const trayOpRunning = Boolean(trayOp && trayOp.state === "running");
    if (wasTrayOpRunning && !trayOpRunning) {
      if (pendingLaunchBaselineIds !== null) {
        pendingLaunchBaselineIds = null;
        pendingLaunchProvider = null;
      }
      if (pendingShellLaunch !== null && !pendingShellLaunch.targetTrayKey) {
        pendingShellLaunch = null;
      }
    }
    wasTrayOpRunning = trayOpRunning;

    // R10-M1 + R11-M3: Use the shared conflict/epoch check BEFORE consuming pending handoff
    // redirection so immediate and deferred handoff completions behave identically.
    const incomingAuthoritativeOpenDisc =
      (!statusIncomplete && typeof status.agentQueue?.openDiscussionId === "string")
        ? status.agentQueue.openDiscussionId
        : lastAuthoritativeOpenDiscussionId;
    if (pendingConfirmedMobileHandoffSessionId !== null && !statusIncomplete &&
        typeof status.agentQueue?.openDiscussionId === "string" &&
        status.agentQueue.openDiscussionId.length > 0 &&
        status.agentQueue.openDiscussionId !== pendingConfirmedMobileHandoffSessionId.fromDiscussionId) {
      pendingConfirmedMobileHandoffSessionId = null;
      ++mobileNavigationEpoch;
    }

    if (pendingConfirmedMobileHandoffSessionId !== null) {
      const pendingHandoffTarget = pendingConfirmedMobileHandoffSessionId;
      if (!canFollowConfirmedMobileHandoff(
            pendingHandoffTarget.fromDiscussionId,
            pendingHandoffTarget.navigationEpoch,
            incomingAuthoritativeOpenDisc,
          )) {
        pendingConfirmedMobileHandoffSessionId = null;
      } else if (findSession(pendingHandoffTarget.sessionId)) {
        pendingConfirmedMobileHandoffSessionId = null;
        selectSession(pendingHandoffTarget.sessionId, false, { skipSaveDraft: true });
      }
    }

    // R9-M1: Track authoritative openDiscussionId transitions (e.g. "d1" -> "") AFTER checking
    // whether this status frame delivered our own confirmed handoff session row, so an intervening
    // close/reopen invalidates pending mobile handoff redirection!
    if (!statusIncomplete && typeof status.agentQueue?.openDiscussionId === "string") {
      const nextAuthoritativeOpenDisc = status.agentQueue.openDiscussionId;
      if (lastAuthoritativeOpenDiscussionId !== null &&
          nextAuthoritativeOpenDisc !== lastAuthoritativeOpenDiscussionId) {
        ++mobileNavigationEpoch;
        if (pendingConfirmedMobileHandoffSessionId !== null &&
            mobileNavigationEpoch !== pendingConfirmedMobileHandoffSessionId.navigationEpoch) {
          pendingConfirmedMobileHandoffSessionId = null;
        }
      }
      lastAuthoritativeOpenDiscussionId = nextAuthoritativeOpenDisc;
    }

    // R9-H1: Check involuntary disappearance of the currently selected discussion BEFORE post-
    // reconnect reconciliation can switch to another discussion and activate its saved draft!
    if (selectedDiscussionId !== null && !statusIncomplete) {
      const discRow = findDiscussion(selectedDiscussionId);
      if (discRow) {
        selectedDiscussionSeenInStatus = true;
        if (activeDiscussionDetail && activeDiscussionDetail.id === selectedDiscussionId &&
            (Number(discRow.summaryRevision || 0) !== Number(activeDiscussionDetail.summaryRevision || 0) ||
             Number(discRow.turnCount || 0) !== Number(activeDiscussionDetail.turnCount || 0) ||
             discRow.state !== activeDiscussionDetail.state)) {
          sendDiscussionAction({ action: "refreshDetail", discussionId: selectedDiscussionId });
        }
      } else if ((!queueIncomplete && selectedDiscussionSeenInStatus) ||
                 (activeDiscussionDetail && activeDiscussionDetail.id === selectedDiscussionId &&
                  activeDiscussionDetail.state === "archived")) {
        const removedDiscId = selectedDiscussionId;
        selectedDecisionsByDiscussionId.delete(removedDiscId);
        mobileDiscussionNoticeById.delete(removedDiscId);
        // R8-H1 + R9-H1: Involuntary discussion disappearance invalidates submission and clears
        // the composer before clearing selection so neither startup auto-selection nor post-
        // reconnect reconciliation can activate another destination's saved draft.
        destinationInvalidated = {
          previousSessionId: null,
          reason: "Discussion closed",
          nextOwnerLabel: "Select a destination from Queue",
        };
        mobileReconnectSyncPending = false;
        ++mobileNavigationEpoch;
        ++mobileDestinationEpoch;
        selectedDiscussionId = null;
        selectedDiscussionSeenInStatus = false;
        activeDiscussionDetail = null;
        deactivateCurrentMobileDraftAndDecisions();
        renderMobileDiscussionChips();
      }
    }

    if (mobileReconnectSyncPending && !statusIncomplete) {
      if (destinationInvalidated !== null) {
        mobileReconnectSyncPending = false;
      } else {
        const serverOpenDisc = typeof status.agentQueue?.openDiscussionId === "string" &&
            status.agentQueue.openDiscussionId.length > 0
          ? status.agentQueue.openDiscussionId
          : null;
        if (selectedDiscussionId !== null && serverOpenDisc &&
            serverOpenDisc !== selectedDiscussionId) {
          if (findDiscussion(serverOpenDisc)) {
            mobileReconnectSyncPending = false;
            selectDiscussion(serverOpenDisc, false, { skipSaveDraft: true });
          } else if (!queueIncomplete) {
            mobileReconnectSyncPending = false;
          }
        } else if (!queueIncomplete) {
          mobileReconnectSyncPending = false;
        }
      }
    }

    if (!statusIncomplete) {
      if (selectedSessionId) {
        const curSession = findSession(selectedSessionId);
        const curPane = curSession
          ? findPane(curSession.trayKey, curSession.paneId)
          : (selectedPaneRef ? findPane(selectedPaneRef.trayKey, selectedPaneRef.paneId) : null);
        const sessionDeadOrDetached =
          (curSession && (curSession.state === "closed" || curSession.state === "archived")) ||
          (curPane && curPane.agentSessionId !== selectedSessionId) ||
          (!curSession && !(curPane && curPane.agentSessionId === selectedSessionId));
        if (sessionDeadOrDetached) {
          // R6-H1: Involuntary agent exit or pane ownership change MUST invalidate submission and
          // clear the composer until the user explicitly selects the new destination, preserving
          // both the old agent's draft and any saved draft on the replacement destination!
          let nextOwnerLabel = "Pane closed";
          if (curPane && curPane.agentSessionId && curPane.agentSessionId !== selectedSessionId) {
            const rep = findSession(curPane.agentSessionId);
            nextOwnerLabel = rep
              ? `${rep.providerLabel || rep.provider} \u00b7 ${rep.trayLabel}`
              : `Agent on pane ${curPane.paneId} \u00b7 ${curPane.trayLabel}`;
          } else if (curPane) {
            nextOwnerLabel = `${curPane.busy ? "Pane" : "Zsh"} ${curPane.paneId} \u00b7 ${curPane.trayLabel}`;
          }
          destinationInvalidated = {
            previousSessionId: selectedSessionId,
            reason: "Session ended",
            nextOwnerLabel,
          };
          ++mobileNavigationEpoch;
          ++mobileDestinationEpoch;
          cancelPendingSendGesture();
          blurActiveComposerOrKeybarControl();
          selectedSessionId = null;
          selectedPaneRef = curPane
            ? { trayKey: curPane.trayKey, paneId: String(curPane.paneId) }
            : null;
          if (composeInput) {
            composeInput.value = "";
          }
        }
      }
      if (selectedPaneRef && !findPane(selectedPaneRef.trayKey, selectedPaneRef.paneId)) {
        // R8-H1: Involuntary shell/pane disappearance invalidates submission and clears the
        // composer BEFORE clearing selectedPaneRef so neither startup auto-selection nor another
        // destination's saved draft can be activated without explicit user reselection.
        if (!destinationInvalidated) {
          saveCurrentMobileDraft();
          destinationInvalidated = {
            previousSessionId: null,
            reason: "Pane closed",
            nextOwnerLabel: "Select a destination from Queue",
          };
          ++mobileNavigationEpoch;
          ++mobileDestinationEpoch;
          cancelPendingSendGesture();
          blurActiveComposerOrKeybarControl();
        }
        selectedPaneRef = null;
        if (composeInput) {
          composeInput.value = "";
        }
      }
      if (!destinationInvalidated && !selectedSessionId && !selectedDiscussionId && selectedPaneRef) {
        const pane = findPane(selectedPaneRef.trayKey, selectedPaneRef.paneId);
        if (pane && pane.agentSessionId) {
          const rep = findSession(pane.agentSessionId);
          const nextOwnerLabel = rep
            ? `${rep.providerLabel || rep.provider} \u00b7 ${rep.trayLabel}`
            : `Agent on pane ${pane.paneId} \u00b7 ${pane.trayLabel}`;
          destinationInvalidated = {
            previousSessionId: null,
            reason: "Pane ownership changed",
            nextOwnerLabel,
          };
          ++mobileNavigationEpoch;
          ++mobileDestinationEpoch;
          cancelPendingSendGesture();
          blurActiveComposerOrKeybarControl();
          if (composeInput) {
            composeInput.value = "";
          }
        }
      }

      if (!mobileInitialSelectionDone && !destinationInvalidated && !selectedSessionId &&
          !selectedDiscussionId && !selectedPaneRef && queueSheet.hidden && newSheet.hidden) {
        const serverOpenDisc = typeof status.agentQueue?.openDiscussionId === "string" &&
            status.agentQueue.openDiscussionId.length > 0
          ? status.agentQueue.openDiscussionId
          : null;
        const agentSessions = sessions.filter(
          (s) => s.kind !== "discussion" && s.state !== "closed" && s.state !== "archived",
        );
        if (serverOpenDisc && findDiscussion(serverOpenDisc)) {
          selectDiscussion(serverOpenDisc, false, {
            skipSaveDraft: true,
            fromAutoInitialSelection: true,
          });
        } else if (agentSessions.length > 0) {
          // R11-H1: Automatic initial agent selection must deactivate/clear any unbound
          // pre-authority composer text/focus and cancel any pending keybar press!
          const focused = agentSessions.find(
            (s) => s.trayKey === status.trayKey && String(s.paneId) === String(status.paneView?.focusedPane),
          );
          const chosen = focused || agentSessions[0];
          ++mobileNavigationEpoch;
          ++mobileDestinationEpoch;
          deactivateCurrentMobileDraftAndDecisions({ fromAutoInitialSelection: true });
          selectedSessionId = chosen.id;
          selectedPaneRef = { trayKey: chosen.trayKey, paneId: String(chosen.paneId) };
          mobileInitialSelectionDone = true;
        } else if (sessions.length > 0 && sessions[0].kind === "discussion") {
          selectDiscussion(sessions[0].id, false, {
            skipSaveDraft: true,
            fromAutoInitialSelection: true,
          });
        } else if (panes.length > 0) {
          // R11-H1: Automatic initial shell selection must deactivate/clear any unbound
          // pre-authority composer text/focus and cancel any pending keybar press!
          const focusedPane = panes.find((p) => p.focused) || panes[0];
          ++mobileNavigationEpoch;
          ++mobileDestinationEpoch;
          deactivateCurrentMobileDraftAndDecisions({ fromAutoInitialSelection: true });
          selectedPaneRef = { trayKey: focusedPane.trayKey, paneId: String(focusedPane.paneId) };
          if (focusedPane.agentSessionId && queueIncomplete) {
            selectedSessionId = focusedPane.agentSessionId;
          }
          mobileInitialSelectionDone = true;
        }
      }
    }

    if (status.agentQueue?.notice) {
      showNotice(status.agentQueue.notice);
    }
    const nextLedgerNotice = status.ledger?.notice || "";
    if (nextLedgerNotice && nextLedgerNotice !== lastLedgerNotice) {
      lastLedgerNotice = nextLedgerNotice;
      showNotice(nextLedgerNotice);
    } else if (!nextLedgerNotice) {
      lastLedgerNotice = "";
    }

    renderHeader();
    if (!queueSheet.hidden) {
      renderQueue();
    }
    if (!newSheet.hidden) {
      renderTrayList();
      syncNewTrayModeUi();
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
    if (latestStatus !== null) {
      mobileAuthorityPending = true;
    }
    renderHeader();
    const protocol = window.location.protocol === "https:" ? "wss:" : "ws:";
    const ws = new WebSocket(`${protocol}//${window.location.host}/ws`, "workspace-pty");
    ws.binaryType = "arraybuffer";
    socket = ws;

    ws.addEventListener("open", () => {
      connectionState = "connected";
      reconnectDelayMs = 600;
      renderHeader();
      if (document.visibilityState === "visible") {
        fitActiveTerminal(true);
      }
      reportVisibility(true);
      flushPendingUserActivity();
      sendLedgerAction({ action: "refresh" });
      lastAckedDiscussionRev.clear();
      if (selectedDiscussionId !== null) {
        sendDiscussionAction({ action: "refreshDetail", discussionId: selectedDiscussionId });
        maybeMarkMobileDiscussionSeen();
        const needsTranscriptRetry = discussionTranscriptExpanded &&
          discussionTranscriptState.discussionId === selectedDiscussionId &&
          !discussionTranscriptLoading &&
          (mobileTranscriptRetryOnOpen || discussionTranscriptState.turns.length === 0 ||
           discussionTranscriptState.nextProseByteOffset > 0 ||
           discussionTranscriptState.nextAuxContinuation);
        if (needsTranscriptRetry) {
          mobileTranscriptRetryOnOpen = false;
          requestMobileTranscriptPage(
            discussionTranscriptState.nextIndex,
            discussionTranscriptState.nextProseByteOffset,
            discussionTranscriptState.nextAuxContinuation,
            discussionTranscriptState.nextAuxByteOffset,
          );
        }
      }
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
          } else if (uiEvent && uiEvent.event === "paneResized") {
            recordKnownPaneSize(uiEvent.trayKey, uiEvent.paneId, uiEvent.rows, uiEvent.cols);
          } else if (uiEvent && uiEvent.event === "ledgerSnapshot") {
            ledgerItems = Array.isArray(uiEvent.items) ? uiEvent.items : [];
            if (!queueSheet.hidden && queueSheetTab === "ledger") {
              renderQueue();
            }
          } else if (uiEvent && uiEvent.event === "openDiscussion" && uiEvent.discussionId) {
            selectDiscussion(uiEvent.discussionId, false);
          } else if (uiEvent && uiEvent.event === "discussionHandoffResult") {
            if (pendingMobileHandoff && uiEvent.requestId === pendingMobileHandoff.requestId) {
              const originatingDiscussionId = pendingMobileHandoff.discussionId;
              const originatingNavigationEpoch = pendingMobileHandoff.navigationEpoch;
              pendingMobileHandoff = null;
              if (uiEvent.ok) {
                mobileHandoffTarget = null;
                if (handoffSheet) {
                  handoffSheet.hidden = true;
                }
                const boundSessionId = uiEvent.sessionId || "";
                // R6-H5 + R8-M2 + R11-M3: Use the exact same eligibility check as deferred
                // redirection (including conflicting nonempty authoritative openDiscussionId).
                if (boundSessionId &&
                    canFollowConfirmedMobileHandoff(
                      originatingDiscussionId,
                      originatingNavigationEpoch,
                    )) {
                  if (findSession(boundSessionId)) {
                    pendingConfirmedMobileHandoffSessionId = null;
                    selectSession(boundSessionId, false);
                  } else {
                    pendingConfirmedMobileHandoffSessionId = {
                      sessionId: boundSessionId,
                      fromDiscussionId: originatingDiscussionId,
                      navigationEpoch: originatingNavigationEpoch,
                    };
                  }
                }
              } else {
                syncMobileHandoffSheetState();
                showNotice(uiEvent.error || "Handoff rejected by server.");
              }
            }
          } else if (uiEvent && uiEvent.event === "discussionNudgeResult") {
            if (pendingMobileNudge && uiEvent.requestId === pendingMobileNudge.requestId) {
              const pending = pendingMobileNudge;
              pendingMobileNudge = null;
              if (uiEvent.ok) {
                const targetDecisions = mobileDecisionsMapFor(pending.discussionId);
                for (const decId of pending.answeredDecisionIds) {
                  targetDecisions.delete(decId);
                  if (selectedDiscussionId === pending.discussionId) {
                    activeMobileDecisions.delete(decId);
                  }
                }
                if (targetDecisions.size === 0) {
                  selectedDecisionsByDiscussionId.delete(pending.discussionId);
                }
                // R11-M1: Reconcile accepted nudge against active textarea AND parked draft
                // independently so external return to origin never leaves stale accepted text.
                if (selectedDiscussionId === pending.discussionId && composeInput &&
                    composeInput.value === pending.submittedDraft) {
                  composeInput.value = "";
                  autoSizeComposeInput();
                }
                if (pending.draftKey &&
                    mobileDraftsByTarget.get(pending.draftKey) === pending.submittedDraft) {
                  mobileDraftsByTarget.delete(pending.draftKey);
                }
                if (pending.unansweredCustomIds.length > 0) {
                  const customNotice =
                    `Custom decision(s) ${pending.unansweredCustomIds.join(", ")} stayed open \u2014 type an answer to close them.`;
                  mobileDiscussionNoticeById.set(pending.discussionId, customNotice);
                  if (selectedDiscussionId === pending.discussionId) {
                    showNotice(customNotice);
                  }
                } else {
                  mobileDiscussionNoticeById.delete(pending.discussionId);
                }
                if (selectedDiscussionId === pending.discussionId) {
                  renderMobileDiscussionChips();
                  renderMobileDiscussionView();
                }
              } else {
                const errText = uiEvent.error || "Nudge rejected by server; draft preserved.";
                mobileDiscussionNoticeById.set(pending.discussionId, errText);
                if (selectedDiscussionId === pending.discussionId) {
                  showNotice(errText);
                  renderMobileDiscussionView();
                }
              }
            }
          } else if (uiEvent && uiEvent.event === "discussionProgress" && uiEvent.discussionId) {
            if (selectedDiscussionId === uiEvent.discussionId && activeDiscussionDetail &&
                activeDiscussionDetail.id === uiEvent.discussionId) {
              if (uiEvent.activeTurnStartedAtMs !== undefined &&
                  uiEvent.activeTurnStartedAtMs !== null) {
                activeDiscussionDetail.activeTurnStartedAtMs = uiEvent.activeTurnStartedAtMs;
              }
              activeDiscussionDetail.liveStepCount = Number(uiEvent.liveStepCount || 0);
              activeDiscussionDetail.liveActivity = typeof uiEvent.liveActivity === "string"
                ? uiEvent.liveActivity
                : "";
              activeDiscussionDetail.liveRecentActivities =
                Array.isArray(uiEvent.liveRecentActivities) ? uiEvent.liveRecentActivities : [];
              if (uiEvent.liveUpdatedAtMs !== undefined && uiEvent.liveUpdatedAtMs !== null) {
                activeDiscussionDetail.liveUpdatedAtMs = uiEvent.liveUpdatedAtMs;
              }
              renderMobileDiscussionBanner(activeDiscussionDetail);
            }
          } else if (uiEvent && uiEvent.event === "discussionDetail" && uiEvent.discussion) {
            const next = uiEvent.discussion;
            if (handoffSheet && !handoffSheet.hidden && mobileHandoffTarget &&
                mobileHandoffTarget.discussionId === next.id) {
              mobileHandoffTarget.latestDetail = next;
              if (Number(next.summaryRevision || 0) !== mobileHandoffTarget.summaryRevision) {
                mobileHandoffTarget.stale = true;
                syncMobileHandoffSheetState();
              }
            }
            if (!mobileInitialSelectionDone && !destinationInvalidated &&
                selectedDiscussionId === null && !selectedSessionId &&
                !selectedPaneRef && queueSheet.hidden && newSheet.hidden &&
                next.state !== "archived") {
              mobileInitialSelectionDone = true;
              selectedDiscussionId = next.id;
              selectedDiscussionSeenInStatus = Boolean(findDiscussion(next.id));
              activeDiscussionDetail = next;
              resetMobileDecisionsPagination(next.id, next.summaryRevision);
              const initDecisions = Array.isArray(next.batchedUserDecisions)
                ? next.batchedUserDecisions
                : [];
              const initTotal = Number(next.totalBatchedUserDecisions ?? initDecisions.length);
              mobileDecisionsPagination.totalDecisions = initTotal;
              for (let i = 0; i < initDecisions.length; ++i) {
                const dec = initDecisions[i];
                recordMobileDecisionPreviewBaseline(dec);
                if (dec && dec.id && !dec.optionsElided && !dec.optionsTruncated && !dec.textTruncated) {
                  const norm = mergeMobileDecisionOptions(null, dec, false);
                  mobileDecisionsPagination.fullById.set(dec.id, norm);
                  mobileDecisionsPagination.orderByIndex.set(i, dec.id);
                  if (!norm.optionsElided && !norm.optionsTruncated && !norm.textTruncated) {
                    mobileDecisionsPagination.coveredIndices.add(i);
                  }
                }
              }
              const initCursor = computeMobileDecisionsCursor(initTotal);
              mobileDecisionsPagination.nextIndex = initCursor.fromIndex;
              mobileDecisionsPagination.nextOptionIndex = initCursor.fromOptionIndex;
              mobileDecisionsPagination.nextField = initCursor.fromField;
              mobileDecisionsPagination.nextByteOffset = initCursor.fromByteOffset;
              mobileDecisionsPagination.hasMore = Boolean(next.decisionsTruncated) || initCursor.hasMore;
              ++mobileNavigationEpoch;
              ++mobileDestinationEpoch;
              deactivateCurrentMobileDraftAndDecisions({ fromAutoInitialSelection: true });
              renderHeader();
              mountSelectedPane();
              renderMobileDiscussionChips();
            } else if (selectedDiscussionId === next.id) {
              const prevTurns = activeDiscussionDetail
                ? Number(activeDiscussionDetail.turnCount || 0)
                : 0;
              const nextRev = Number(next.summaryRevision || 0);
              const sameDecisionRev = mobileDecisionsPagination.discussionId === next.id &&
                mobileDecisionsPagination.summaryRevision === nextRev;
              const incomingDecisions = Array.isArray(next.batchedUserDecisions)
                ? next.batchedUserDecisions
                : [];
              const totalDecisions = Number(next.totalBatchedUserDecisions ?? incomingDecisions.length);
              if (!sameDecisionRev) {
                resetMobileDecisionsPagination(next.id, nextRev);
                if (pendingMobileDecisionsRequest &&
                    (pendingMobileDecisionsRequest.discussionId !== next.id ||
                     pendingMobileDecisionsRequest.summaryRevision !== nextRev)) {
                  pendingMobileDecisionsRequest = null;
                  mobileDecisionsLoading = false;
                }
                mobileDecisionsPagination.totalDecisions = totalDecisions;
                for (let i = 0; i < incomingDecisions.length; ++i) {
                  const dec = incomingDecisions[i];
                  recordMobileDecisionPreviewBaseline(dec);
                  if (dec && dec.id && !dec.optionsElided && !dec.optionsTruncated && !dec.textTruncated) {
                    const norm = mergeMobileDecisionOptions(null, dec, false);
                    mobileDecisionsPagination.fullById.set(dec.id, norm);
                    mobileDecisionsPagination.orderByIndex.set(i, dec.id);
                    if (!norm.optionsElided && !norm.optionsTruncated && !norm.textTruncated) {
                      mobileDecisionsPagination.coveredIndices.add(i);
                    }
                  }
                }
                const cursor = computeMobileDecisionsCursor(totalDecisions);
                mobileDecisionsPagination.nextIndex = cursor.fromIndex;
                mobileDecisionsPagination.nextOptionIndex = cursor.fromOptionIndex;
                mobileDecisionsPagination.nextField = cursor.fromField;
                mobileDecisionsPagination.nextByteOffset = cursor.fromByteOffset;
                mobileDecisionsPagination.hasMore = Boolean(next.decisionsTruncated) || cursor.hasMore;
                activeDiscussionDetail = next;
              } else {
                // R6-H3: Preserve paginated decision coverage & in-flight page requests across
                // concurrent same-revision detail refreshes!
                mobileDecisionsPagination.totalDecisions = Math.max(
                  mobileDecisionsPagination.totalDecisions,
                  totalDecisions,
                );
                for (let i = 0; i < incomingDecisions.length; ++i) {
                  const dec = incomingDecisions[i];
                  recordMobileDecisionPreviewBaseline(dec);
                  if (dec && dec.id && !dec.optionsElided && !dec.optionsTruncated && !dec.textTruncated &&
                      !mobileDecisionsPagination.fullById.has(dec.id)) {
                    const norm = mergeMobileDecisionOptions(null, dec, false);
                    mobileDecisionsPagination.fullById.set(dec.id, norm);
                    mobileDecisionsPagination.orderByIndex.set(i, dec.id);
                    if (!norm.optionsElided && !norm.optionsTruncated && !norm.textTruncated) {
                      mobileDecisionsPagination.coveredIndices.add(i);
                    }
                  }
                }
                const mergedDecisions = rebuildMobilePaginatedDecisions(incomingDecisions);
                const cursor = computeMobileDecisionsCursor(mobileDecisionsPagination.totalDecisions);
                mobileDecisionsPagination.nextIndex = cursor.fromIndex;
                mobileDecisionsPagination.nextOptionIndex = cursor.fromOptionIndex;
                mobileDecisionsPagination.nextField = cursor.fromField;
                mobileDecisionsPagination.nextByteOffset = cursor.fromByteOffset;
                mobileDecisionsPagination.hasMore = cursor.hasMore;
                activeDiscussionDetail = {
                  ...next,
                  batchedUserDecisions: mergedDecisions,
                  totalBatchedUserDecisions: mobileDecisionsPagination.totalDecisions,
                  decisionsTruncated: mobileDecisionsPagination.hasMore,
                };
              }
              const effectiveDecisions = Array.isArray(activeDiscussionDetail.batchedUserDecisions)
                ? activeDiscussionDetail.batchedUserDecisions
                : [];
              const byId = new Map(effectiveDecisions.map((d) => [d.id, d]));
              const changedIds = [];
              const reconcileMobileMap = (map, recordChanges) => {
                if (!map) {
                  return;
                }
                for (const [id, entry] of Array.from(map.entries())) {
                  const matched = byId.get(id);
                  if (matched) {
                    if (reconcileMobileSelectedDecisionOption(map, id, entry, matched) && recordChanges) {
                      changedIds.push(id);
                    }
                  } else if (!activeDiscussionDetail.decisionsTruncated) {
                    map.delete(id);
                  }
                }
              };
              reconcileMobileMap(activeMobileDecisions, true);
              if (mobileDraftRestoredForCurrentTarget) {
                saveCurrentMobileDraft();
              } else {
                reconcileMobileMap(selectedDecisionsByDiscussionId.get(next.id), false);
              }
              if (changedIds.length > 0) {
                const changeMsg =
                  `Options changed for ${changedIds.join(", ")} \u2014 please reselect your answer.`;
                mobileDiscussionNoticeById.set(next.id, changeMsg);
                showNotice(changeMsg);
              }
              if (discussionTranscriptExpanded && Number(next.turnCount || 0) > prevTurns &&
                  discussionTranscriptState.discussionId === next.id &&
                  !discussionTranscriptLoading) {
                requestMobileTranscriptPage(
                  discussionTranscriptState.nextIndex,
                  discussionTranscriptState.nextProseByteOffset,
                  discussionTranscriptState.nextAuxContinuation,
                  discussionTranscriptState.nextAuxByteOffset,
                );
              }
              renderHeader();
              renderMobileDiscussionView();
              renderMobileDiscussionChips();
              maybeMarkMobileDiscussionSeen();
            }
          } else if (uiEvent && uiEvent.event === "discussionHandoffPromptPage" &&
                     uiEvent.discussionId) {
            if (pendingMobileHandoffPromptLoad &&
                uiEvent.discussionId === pendingMobileHandoffPromptLoad.discussionId &&
                uiEvent.requestId === pendingMobileHandoffPromptLoad.requestId) {
              const pendingLoad = pendingMobileHandoffPromptLoad;
              const hasPageRev = uiEvent.summaryRevision !== undefined &&
                Number.isInteger(Number(uiEvent.summaryRevision)) &&
                Number(uiEvent.summaryRevision) >= 0;
              const pageRev = hasPageRev ? Number(uiEvent.summaryRevision) : -1;
              const revMatches = pendingLoad.summaryRevision > 0
                ? (hasPageRev && pageRev === pendingLoad.summaryRevision)
                : (!hasPageRev || pageRev === 0);
              const pageOffset = uiEvent.byteOffset === undefined ? 0 : Number(uiEvent.byteOffset);
              const pageField = String(uiEvent.field || "");
              const rawTotalBytes = uiEvent.totalBytes === undefined ? 0 : Number(uiEvent.totalBytes);
              const totalBytesValid = Number.isInteger(rawTotalBytes) && rawTotalBytes >= 0;
              const expectedTotalBytes = pendingLoad.expectedTotalBytes === null
                ? rawTotalBytes
                : pendingLoad.expectedTotalBytes;
              const chunkText = typeof uiEvent.chunk === "string" ? uiEvent.chunk : "";
              const expectedNextOffset = pageOffset + utf8ByteLength(chunkText);
              const reportedNextOffset = uiEvent.nextByteOffset === undefined
                ? 0
                : Number(uiEvent.nextByteOffset);
              const offsetValid = Number.isInteger(pageOffset) &&
                pageOffset === pendingLoad.nextByteOffset &&
                Number.isInteger(reportedNextOffset) &&
                reportedNextOffset === expectedNextOffset;
              const failMobilePromptLoad = (errMsg, markStale) => {
                pendingMobileHandoffPromptLoad = null;
                if (mobileHandoffTarget && mobileHandoffTarget.discussionId === pendingLoad.discussionId) {
                  mobileHandoffTarget.promptLoading = false;
                  mobileHandoffTarget.promptIncomplete = true;
                  if (markStale) {
                    mobileHandoffTarget.stale = true;
                  }
                  syncMobileHandoffSheetState();
                }
                showNotice(errMsg);
                sendDiscussionAction({ action: "refreshDetail", discussionId: pendingLoad.discussionId });
              };
              if (uiEvent.staleRevision || !revMatches || pageField !== pendingLoad.field ||
                  !totalBytesValid || rawTotalBytes !== expectedTotalBytes || !offsetValid) {
                failMobilePromptLoad("Discussion changed while loading full prompt; tap Refresh Preview.", true);
              } else {
                const nextChunks = pendingLoad.chunks.concat([chunkText]);
                if (uiEvent.hasMore) {
                  if (expectedNextOffset <= pageOffset || expectedNextOffset >= expectedTotalBytes) {
                    failMobilePromptLoad("Unable to load complete handoff prompt; tap Refresh Preview.", true);
                  } else {
                    requestMobileHandoffPromptPage(
                      pendingLoad.discussionId,
                      pendingLoad.summaryRevision,
                      pendingLoad.field,
                      expectedNextOffset,
                      nextChunks,
                      expectedTotalBytes,
                    );
                  }
                } else {
                  const fullPrompt = nextChunks.join("");
                  if (expectedNextOffset !== expectedTotalBytes ||
                      utf8ByteLength(fullPrompt) !== expectedTotalBytes) {
                    failMobilePromptLoad("Received incomplete handoff prompt; tap Refresh Preview.", true);
                  } else {
                    pendingMobileHandoffPromptLoad = null;
                    if (mobileHandoffTarget &&
                        mobileHandoffTarget.discussionId === pendingLoad.discussionId &&
                        mobileHandoffTarget.summaryRevision === pendingLoad.summaryRevision) {
                      mobileHandoffTarget.promptLoading = false;
                      mobileHandoffTarget.promptIncomplete = false;
                      mobileHandoffTarget.exactLoadedPrompt = fullPrompt;
                      mobileHandoffTarget.promptEdited = false;
                      if (handoffPromptInput) {
                        handoffPromptInput.value = fullPrompt;
                        mobileHandoffTarget.initialTextareaValue = handoffPromptInput.value;
                      } else {
                        mobileHandoffTarget.initialTextareaValue = fullPrompt;
                      }
                      syncMobileHandoffSheetState();
                    }
                  }
                }
              }
            }
          } else if (uiEvent && uiEvent.event === "discussionDecisionsPage" &&
                     uiEvent.discussionId) {
            const fromIdx = Number(uiEvent.fromIndex ?? 0);
            const fromOptIdx = Number(uiEvent.fromOptionIndex ?? 0);
            const fromField = String(uiEvent.fromField ?? "");
            const fromByteOffset = Number(uiEvent.fromByteOffset ?? 0);
            if (pendingMobileDecisionsRequest &&
                selectedDiscussionId === uiEvent.discussionId &&
                uiEvent.requestId === pendingMobileDecisionsRequest.requestId) {
              const expectedReq = pendingMobileDecisionsRequest;
              const hasPageRev = uiEvent.summaryRevision !== undefined &&
                Number.isInteger(Number(uiEvent.summaryRevision)) &&
                Number(uiEvent.summaryRevision) >= 0;
              const pageRev = hasPageRev ? Number(uiEvent.summaryRevision) : -1;
              const cursorMismatch = fromIdx !== expectedReq.fromIndex ||
                fromOptIdx !== expectedReq.fromOptionIndex ||
                fromField !== String(expectedReq.fromField || "") ||
                fromByteOffset !== Number(expectedReq.fromByteOffset || 0);
              const revMatches = expectedReq.summaryRevision > 0
                ? (hasPageRev && pageRev === expectedReq.summaryRevision)
                : (!hasPageRev || pageRev === 0);
              const revisionMismatch = Boolean(uiEvent.staleRevision) ||
                cursorMismatch ||
                !revMatches ||
                (activeDiscussionDetail &&
                 Number(activeDiscussionDetail.summaryRevision || 0) !== expectedReq.summaryRevision);
              pendingMobileDecisionsRequest = null;
              mobileDecisionsLoading = false;
              if (revisionMismatch) {
                resetMobileDecisionsPagination(uiEvent.discussionId, 0);
                if (activeDiscussionDetail && activeDiscussionDetail.id === uiEvent.discussionId) {
                  activeDiscussionDetail = {
                    ...activeDiscussionDetail,
                    decisionsTruncated: true,
                    batchedUserDecisions: (Array.isArray(activeDiscussionDetail.batchedUserDecisions)
                      ? activeDiscussionDetail.batchedUserDecisions
                      : []).map((d) => ({
                        ...d,
                        optionsElided: true,
                        optionsTruncated: true,
                        textTruncated: true,
                        loadedFromDecisionsPage: false,
                      })),
                  };
                }
                const refreshMsg = "Decision options changed while loading \u2014 refreshing...";
                mobileDiscussionNoticeById.set(uiEvent.discussionId, refreshMsg);
                showNotice(refreshMsg);
                sendDiscussionAction({ action: "refreshDetail", discussionId: uiEvent.discussionId });
                renderMobileDiscussionView();
              } else if (activeDiscussionDetail && activeDiscussionDetail.id === uiEvent.discussionId) {
                const incoming = Array.isArray(uiEvent.decisions) ? uiEvent.decisions : [];
                const serverNextIdx = Number(uiEvent.nextIndex ?? (fromIdx + incoming.length));
                const serverNextOptIdx = Number(uiEvent.nextOptionIndex ?? 0);
                const serverNextField = String(uiEvent.nextField ?? "");
                const serverNextByteOffset = Number(uiEvent.nextByteOffset ?? 0);
                const totalDecisions = Number(
                  uiEvent.totalDecisions ?? activeDiscussionDetail.totalBatchedUserDecisions ?? incoming.length,
                );
                const serverHasMore = Boolean(uiEvent.hasMore);
                const mergedEntries = [];
                let anyInconsistent = false;

                // R12-H1 + R12-M1: Validate cursor range, field ownership, and legal field-start
                // vs mid-field continuation transitions BEFORE committing any merged decisions.
                if (!Number.isInteger(totalDecisions) || totalDecisions < 0 ||
                    !Number.isInteger(serverNextIdx) || serverNextIdx < 0 ||
                    !Number.isInteger(serverNextOptIdx) || serverNextOptIdx < 0 ||
                    !Number.isInteger(serverNextByteOffset) || serverNextByteOffset < 0) {
                  anyInconsistent = true;
                }
                if (serverNextField &&
                    serverNextField !== "option" &&
                    serverNextField !== "question" &&
                    serverNextField !== "recommendation") {
                  anyInconsistent = true;
                }
                if (serverNextByteOffset > 0 && !serverNextField) {
                  anyInconsistent = true;
                }
                if (!anyInconsistent && incoming.length === 0) {
                  if (expectedReq.fromByteOffset > 0 || expectedReq.fromField ||
                      fromIdx < totalDecisions || serverNextField || serverNextOptIdx > 0 ||
                      serverNextByteOffset > 0 || serverNextIdx !== totalDecisions || serverHasMore) {
                    anyInconsistent = true;
                  }
                }
                if (!anyInconsistent && incoming.length > 0 && (fromIdx + incoming.length) > totalDecisions) {
                  anyInconsistent = true;
                }
                if (!anyInconsistent && expectedReq.fromByteOffset > 0 && incoming.length !== 1) {
                  anyInconsistent = true;
                }

                for (let offset = 0; !anyInconsistent && offset < incoming.length; ++offset) {
                  const dec = incoming[offset];
                  if (!dec || !dec.id) {
                    anyInconsistent = true;
                    break;
                  }
                  if (offset === 0) {
                    const incomingOpts0 = Array.isArray(dec.options) ? dec.options : [];
                    if (expectedReq.fromByteOffset > 0) {
                      if ((expectedReq.fromField === "option" &&
                           (Number(dec.optionByteOffset || 0) !== expectedReq.fromByteOffset ||
                            incomingOpts0.length !== 1 ||
                            utf8ByteLength(incomingOpts0[0] || "") <= 0 ||
                            Number(dec.optionTotalBytes || 0) <= expectedReq.fromByteOffset)) ||
                          (expectedReq.fromField === "question" &&
                           (Number(dec.questionByteOffset || 0) !== expectedReq.fromByteOffset ||
                            utf8ByteLength(dec.question || "") <= 0 ||
                            Number(dec.questionTotalBytes || 0) <= expectedReq.fromByteOffset)) ||
                          (expectedReq.fromField === "recommendation" &&
                           (Number(dec.recommendationByteOffset || 0) !== expectedReq.fromByteOffset ||
                            utf8ByteLength(dec.recommendation || "") <= 0 ||
                            Number(dec.recommendationTotalBytes || 0) <= expectedReq.fromByteOffset))) {
                        anyInconsistent = true;
                        break;
                      }
                    } else if (expectedReq.fromField === "recommendation") {
                      if (Number(dec.recommendationByteOffset || 0) !== 0 ||
                          utf8ByteLength(dec.recommendation || "") <= 0) {
                        anyInconsistent = true;
                        break;
                      }
                    } else if (expectedReq.fromField === "option" || expectedReq.fromOptionIndex > 0) {
                      const expectedTotalOpts = Number(dec.totalOptions || 0);
                      if (Number(dec.optionByteOffset || 0) !== 0 ||
                          Number(dec.optionStartIndex || 0) !== expectedReq.fromOptionIndex ||
                          (expectedReq.fromOptionIndex < expectedTotalOpts && incomingOpts0.length === 0)) {
                        anyInconsistent = true;
                        break;
                      }
                    }
                  }
                  const serverIdx = fromIdx + offset;
                  const prevDec = mobileDecisionsPagination.fullById.get(dec.id) || null;
                  const previewBaseline = mobileDecisionsPagination.previewBaselineById.get(dec.id) || null;
                  const merged = mergeMobileDecisionOptions(
                    prevDec,
                    dec,
                    true,
                    offset === 0 ? expectedReq : null,
                    previewBaseline,
                  );
                  if (merged._inconsistent) {
                    anyInconsistent = true;
                    break;
                  }
                  if (merged.optionsTruncated && !merged.optionsElided &&
                      merged.options.length >= merged.totalOptions &&
                      merged.partialOptionIndices.length === 0) {
                    anyInconsistent = true;
                    break;
                  }
                  mergedEntries.push({ serverIdx, decId: dec.id, merged });
                }

                if (!anyInconsistent && mergedEntries.length > 0) {
                  const lastEntry = mergedEntries[mergedEntries.length - 1];
                  const lastIdx = lastEntry.serverIdx;
                  const lastMerged = lastEntry.merged;
                  const isMidDecisionCursor = Boolean(serverNextField) ||
                    serverNextOptIdx > 0 || serverNextByteOffset > 0;
                  const isDecisionComplete = (m) => (
                    !m.optionsElided && !m.optionsTruncated && !m.textTruncated &&
                    m.partialOptionIndices.length === 0
                  );
                  if (!isMidDecisionCursor) {
                    if (serverNextIdx !== fromIdx + mergedEntries.length ||
                        serverNextIdx > totalDecisions ||
                        (serverNextIdx === totalDecisions && serverHasMore)) {
                      anyInconsistent = true;
                    } else {
                      for (const entry of mergedEntries) {
                        if (!isDecisionComplete(entry.merged)) {
                          anyInconsistent = true;
                          break;
                        }
                      }
                    }
                  } else {
                    if (serverNextIdx !== lastIdx || serverNextIdx >= totalDecisions || !serverHasMore) {
                      anyInconsistent = true;
                    }
                    for (let i = 0; !anyInconsistent && i < mergedEntries.length - 1; ++i) {
                      if (!isDecisionComplete(mergedEntries[i].merged)) {
                        anyInconsistent = true;
                        break;
                      }
                    }
                    if (!anyInconsistent && !serverNextField) {
                      const madeOptionProgress = !(
                        expectedReq.fromIndex === serverNextIdx &&
                        !expectedReq.fromField &&
                        expectedReq.fromByteOffset === 0 &&
                        serverNextOptIdx <= expectedReq.fromOptionIndex
                      );
                      if (!madeOptionProgress ||
                          serverNextOptIdx >= lastMerged.totalOptions ||
                          serverNextOptIdx !== lastMerged.options.length ||
                          lastMerged.partialOptionIndices.length > 0 ||
                          lastMerged.textTruncated ||
                          !lastMerged.optionsTruncated) {
                        anyInconsistent = true;
                      }
                    } else if (!anyInconsistent && serverNextByteOffset === 0) {
                      // R12-H1: Valid zero-offset field-start transition onto recommendation@0 or option@0.
                      const qTotal = Number(lastMerged._qTotalBytes || 0);
                      const rTotal = Number(lastMerged._rTotalBytes || 0);
                      const qComplete = qTotal === 0 || utf8ByteLength(lastMerged.question || "") === qTotal;
                      const rComplete = rTotal === 0 || utf8ByteLength(lastMerged.recommendation || "") === rTotal;
                      if (serverNextField === "recommendation") {
                        const repeatedStart = expectedReq.fromIndex === serverNextIdx &&
                          expectedReq.fromField === "recommendation" &&
                          expectedReq.fromByteOffset === 0;
                        if (repeatedStart || serverNextOptIdx !== 0 || !qComplete ||
                            !lastMerged.textTruncated ||
                            utf8ByteLength(lastMerged.recommendation || "") !== 0 ||
                            rTotal !== 0 ||
                            lastMerged.options.length !== 0 ||
                            lastMerged.partialOptionIndices.length !== 0) {
                          anyInconsistent = true;
                        }
                      } else if (serverNextField === "option") {
                        const repeatedStart = expectedReq.fromIndex === serverNextIdx &&
                          expectedReq.fromField === "option" &&
                          expectedReq.fromOptionIndex === serverNextOptIdx &&
                          expectedReq.fromByteOffset === 0;
                        if (repeatedStart || !qComplete || !rComplete ||
                            lastMerged.textTruncated ||
                            !lastMerged.optionsTruncated ||
                            lastMerged.partialOptionIndices.length !== 0 ||
                            serverNextOptIdx >= lastMerged.totalOptions ||
                            serverNextOptIdx !== lastMerged.options.length) {
                          anyInconsistent = true;
                        }
                      } else {
                        anyInconsistent = true;
                      }
                    } else if (!anyInconsistent) {
                      const repeatedOrRegressed = expectedReq.fromIndex === serverNextIdx &&
                        expectedReq.fromField === serverNextField &&
                        expectedReq.fromOptionIndex === serverNextOptIdx &&
                        serverNextByteOffset <= expectedReq.fromByteOffset;
                      if (repeatedOrRegressed) {
                        anyInconsistent = true;
                      } else if (serverNextField === "option") {
                        const targetOpt = lastMerged.options[serverNextOptIdx];
                        const targetTok = typeof lastMerged.optionTokens[serverNextOptIdx] === "string"
                          ? lastMerged.optionTokens[serverNextOptIdx]
                          : "";
                        const trackedOptTotal = Number(
                          (lastMerged._optionTotalBytesByIndex &&
                           lastMerged._optionTotalBytesByIndex[serverNextOptIdx]) || 0,
                        );
                        if (serverNextOptIdx >= lastMerged.totalOptions ||
                            serverNextOptIdx !== lastMerged.options.length - 1 ||
                            typeof targetOpt !== "string" || !targetTok ||
                            utf8ByteLength(targetOpt) !== serverNextByteOffset ||
                            trackedOptTotal <= serverNextByteOffset ||
                            lastMerged.partialOptionIndices.length !== 1 ||
                            lastMerged.partialOptionIndices[0] !== serverNextOptIdx ||
                            !lastMerged.optionsTruncated) {
                          anyInconsistent = true;
                        }
                      } else if (serverNextField === "question") {
                        if (serverNextOptIdx !== 0 ||
                            utf8ByteLength(lastMerged.question || "") !== serverNextByteOffset ||
                            Number(lastMerged._qTotalBytes || 0) <= serverNextByteOffset ||
                            !lastMerged.textTruncated) {
                          anyInconsistent = true;
                        }
                      } else if (serverNextField === "recommendation") {
                        if (serverNextOptIdx !== 0 ||
                            utf8ByteLength(lastMerged.recommendation || "") !== serverNextByteOffset ||
                            Number(lastMerged._rTotalBytes || 0) <= serverNextByteOffset ||
                            !lastMerged.textTruncated) {
                          anyInconsistent = true;
                        }
                      } else {
                        anyInconsistent = true;
                      }
                    }
                  }
                }

                if (anyInconsistent) {
                  resetMobileDecisionsPagination(activeDiscussionDetail.id, 0);
                  activeDiscussionDetail = {
                    ...activeDiscussionDetail,
                    decisionsTruncated: true,
                    batchedUserDecisions: (Array.isArray(activeDiscussionDetail.batchedUserDecisions)
                      ? activeDiscussionDetail.batchedUserDecisions
                      : []).map((d) => ({
                        ...d,
                        optionsElided: true,
                        optionsTruncated: true,
                        textTruncated: true,
                        loadedFromDecisionsPage: false,
                      })),
                  };
                  const refreshMsg = "Decision options changed while loading \u2014 refreshing...";
                  mobileDiscussionNoticeById.set(activeDiscussionDetail.id, refreshMsg);
                  showNotice(refreshMsg);
                  sendDiscussionAction({ action: "refreshDetail", discussionId: activeDiscussionDetail.id });
                  renderMobileDiscussionChips();
                  renderMobileDiscussionView();
                } else {
                  const mergedIncoming = [];
                  for (const { serverIdx, decId, merged } of mergedEntries) {
                    mobileDecisionsPagination.fullById.set(decId, merged);
                    mobileDecisionsPagination.orderByIndex.set(serverIdx, decId);
                    const decisionComplete = !merged.optionsElided && !merged.optionsTruncated && !merged.textTruncated &&
                      (serverIdx < serverNextIdx ||
                       (serverIdx === serverNextIdx && serverNextOptIdx === 0 &&
                        !serverNextField && serverNextByteOffset === 0));
                    if (decisionComplete) {
                      mobileDecisionsPagination.coveredIndices.add(serverIdx);
                    }
                    mergedIncoming.push(merged);
                  }
                  mobileDecisionsPagination.discussionId = activeDiscussionDetail.id;
                  mobileDecisionsPagination.summaryRevision = Number(activeDiscussionDetail.summaryRevision || 0);
                  mobileDecisionsPagination.totalDecisions = totalDecisions;
                  if (serverNextOptIdx > 0 || serverNextField || serverNextByteOffset > 0) {
                    mobileDecisionsPagination.nextIndex = serverNextIdx;
                    mobileDecisionsPagination.nextOptionIndex = serverNextOptIdx;
                    mobileDecisionsPagination.nextField = serverNextField;
                    mobileDecisionsPagination.nextByteOffset = serverNextByteOffset;
                    mobileDecisionsPagination.hasMore = true;
                  } else {
                    mobileDecisionsPagination.nextOptionIndex = 0;
                    mobileDecisionsPagination.nextField = "";
                    mobileDecisionsPagination.nextByteOffset = 0;
                    const cursor = computeMobileDecisionsCursor(totalDecisions);
                    mobileDecisionsPagination.nextIndex = cursor.fromIndex;
                    mobileDecisionsPagination.hasMore = Boolean(uiEvent.hasMore) || cursor.hasMore;
                  }
                  const combined = rebuildMobilePaginatedDecisions(activeDiscussionDetail.batchedUserDecisions);
                  activeDiscussionDetail = {
                    ...activeDiscussionDetail,
                    batchedUserDecisions: combined,
                    totalBatchedUserDecisions: totalDecisions,
                    decisionsTruncated: mobileDecisionsPagination.hasMore,
                  };
                  const changedIds = [];
                  const reconcileMobilePageMap = (map, recordChanges) => {
                    if (!map) {
                      return;
                    }
                    for (const dec of mergedIncoming) {
                      const sel = map.get(dec.id);
                      if (sel && reconcileMobileSelectedDecisionOption(map, dec.id, sel, dec) && recordChanges) {
                        changedIds.push(dec.id);
                      }
                    }
                  };
                  reconcileMobilePageMap(activeMobileDecisions, true);
                  if (mobileDraftRestoredForCurrentTarget) {
                    saveCurrentMobileDraft();
                  } else {
                    reconcileMobilePageMap(selectedDecisionsByDiscussionId.get(activeDiscussionDetail.id), false);
                  }
                  if (changedIds.length > 0) {
                    const changeMsg =
                      `Options changed for ${changedIds.join(", ")} \u2014 please reselect your answer.`;
                    mobileDiscussionNoticeById.set(activeDiscussionDetail.id, changeMsg);
                    showNotice(changeMsg);
                  }
                  renderMobileDiscussionChips();
                  renderMobileDiscussionView();
                }
              }
            }
          } else if (uiEvent && uiEvent.event === "discussionTranscriptPage" &&
                     uiEvent.discussionId) {
            const fromIdx = Number(uiEvent.fromIndex ?? 0);
            const fromOff = Number(uiEvent.fromProseByteOffset ?? 0);
            const fromAux = Boolean(uiEvent.fromAuxContinuation);
            const fromAuxOff = Number(uiEvent.fromAuxByteOffset ?? 0);
            if (pendingMobileTranscriptRequest &&
                selectedDiscussionId === uiEvent.discussionId &&
                uiEvent.requestId === pendingMobileTranscriptRequest.requestId &&
                fromIdx === pendingMobileTranscriptRequest.fromIndex &&
                fromOff === pendingMobileTranscriptRequest.fromProseByteOffset &&
                fromAux === Boolean(pendingMobileTranscriptRequest.fromAuxContinuation) &&
                fromAuxOff === Number(pendingMobileTranscriptRequest.fromAuxByteOffset || 0)) {
              pendingMobileTranscriptRequest = null;
              discussionTranscriptLoading = false;
              mobileTranscriptRetryOnOpen = false;
              const incoming = Array.isArray(uiEvent.turns) ? uiEvent.turns : [];
              if (discussionTranscriptState.discussionId !== uiEvent.discussionId ||
                  (fromIdx === 0 && fromOff === 0 && !fromAux && fromAuxOff === 0)) {
                discussionTranscriptState = {
                  discussionId: uiEvent.discussionId,
                  totalTurns: Number(uiEvent.totalTurns ?? 0),
                  nextIndex: Number(uiEvent.nextIndex ?? incoming.length),
                  nextProseByteOffset: Number(uiEvent.nextProseByteOffset ?? 0),
                  nextAuxContinuation: Boolean(uiEvent.nextAuxContinuation),
                  nextAuxByteOffset: Number(uiEvent.nextAuxByteOffset ?? 0),
                  hasMore: Boolean(uiEvent.hasMore),
                  turns: incoming.map((t) => ({ ...t })),
                };
              } else {
                for (const t of incoming) {
                  const turnNum = Number(t.turnNumber);
                  const existing = discussionTranscriptState.turns.find(
                    (cur) => Number(cur.turnNumber) === turnNum,
                  );
                  if (existing) {
                    if (fromAux || (typeof t.auxContinuation === "string" && t.auxContinuation.length > 0)) {
                      existing.auxContinuation = `${existing.auxContinuation || ""}${t.auxContinuation || ""}`;
                      existing.diagnosticsTruncated = Boolean(t.diagnosticsTruncated);
                      existing.stderrTruncated = Boolean(t.stderrTruncated);
                    } else if (Number(t.proseByteOffset || 0) > 0) {
                      existing.prose = `${existing.prose || ""}${t.prose || ""}`;
                      existing.proseTruncated = Boolean(t.proseTruncated);
                    }
                  } else {
                    discussionTranscriptState.turns.push({ ...t });
                  }
                }
                discussionTranscriptState.totalTurns =
                  Number(uiEvent.totalTurns ?? discussionTranscriptState.turns.length);
                discussionTranscriptState.nextIndex =
                  Number(uiEvent.nextIndex ?? discussionTranscriptState.turns.length);
                discussionTranscriptState.nextProseByteOffset =
                  Number(uiEvent.nextProseByteOffset ?? 0);
                discussionTranscriptState.nextAuxContinuation = Boolean(uiEvent.nextAuxContinuation);
                discussionTranscriptState.nextAuxByteOffset = Number(uiEvent.nextAuxByteOffset ?? 0);
                discussionTranscriptState.hasMore = Boolean(uiEvent.hasMore);
              }
              mobileTranscriptLoadedTurnCount = Math.max(
                mobileTranscriptLoadedTurnCount,
                discussionTranscriptState.turns.length,
              );
              renderMobileDiscussionView();
              if (pendingDiscussionScrollTurn !== null) {
                const found = discussionTranscriptState.turns.some(
                  (t) => Number(t.turnNumber) === pendingDiscussionScrollTurn,
                );
                if (found) {
                  const targetTurn = pendingDiscussionScrollTurn;
                  pendingDiscussionScrollTurn = null;
                  requestAnimationFrame(() => {
                    const el = discussionBodyEl?.querySelector(`[data-turn-number="${targetTurn}"]`);
                    el?.scrollIntoView({ behavior: "smooth", block: "center" });
                  });
                } else if (discussionTranscriptState.hasMore) {
                  requestMobileTranscriptPage(
                    discussionTranscriptState.nextIndex,
                    discussionTranscriptState.nextProseByteOffset,
                    discussionTranscriptState.nextAuxContinuation,
                    discussionTranscriptState.nextAuxByteOffset,
                  );
                } else {
                  pendingDiscussionScrollTurn = null;
                }
              }
            }
          }
        } catch (_) {}
      }
    });

    ws.addEventListener("close", () => {
      if (socket !== ws) {
        return;
      }
      socket = null;
      mobileReconnectSyncPending = true;
      mobileAuthorityPending = true;
      if (pendingMobileTranscriptRequest !== null || discussionTranscriptLoading) {
        mobileTranscriptRetryOnOpen = true;
      }
      discussionTranscriptLoading = false;
      pendingMobileTranscriptRequest = null;
      mobileDecisionsLoading = false;
      pendingMobileDecisionsRequest = null;
      if (pendingMobileHandoffPromptLoad !== null) {
        pendingMobileHandoffPromptLoad = null;
        if (mobileHandoffTarget && mobileHandoffTarget.promptLoading) {
          mobileHandoffTarget.promptLoading = false;
          mobileHandoffTarget.promptIncomplete = true;
          syncMobileHandoffSheetState();
          showNotice("Disconnected while loading complete prompt; tap Refresh Preview once reconnected.");
        }
      }
      lastAckedDiscussionRev.clear();
      if (pendingMobileHandoff) {
        pendingMobileHandoff = null;
        syncMobileHandoffSheetState();
        showNotice("Disconnected before handoff confirmation; retry once reconnected.");
      }
      if (pendingMobileNudge) {
        const pendingDiscId = pendingMobileNudge.discussionId;
        const disconnectMsg = "Disconnected before nudge confirmation; draft preserved.";
        pendingMobileNudge = null;
        mobileDiscussionNoticeById.set(pendingDiscId, disconnectMsg);
        if (selectedDiscussionId === pendingDiscId) {
          showNotice(disconnectMsg);
          renderMobileDiscussionView();
        }
      }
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

  composeInput.addEventListener("input", () => {
    if (hasBoundMobileDestination() && !mobileAuthorityPending && destinationInvalidated === null) {
      unboundPreAuthorityInputCleared = false;
    }
    saveCurrentMobileDraft();
    autoSizeComposeInput();
  });
  composeInput.addEventListener("focus", () => {
    if (hasBoundMobileDestination() && !mobileAuthorityPending && destinationInvalidated === null) {
      unboundPreAuthorityInputCleared = false;
    }
    claimActivePaneSize();
  });

  function submitComposeInput() {
    const text = composeInput.value;
    if (mobileAuthorityPending) {
      showNotice("Reconnecting \u2014 waiting for authoritative workspace status; draft preserved.");
      return;
    }
    if (destinationInvalidated !== null) {
      showNotice(
        `${destinationInvalidated.reason || "Previous destination ended"} \u2014 select a destination in Queue or Panes before sending.`,
      );
      return;
    }
    if (unboundPreAuthorityInputCleared && !text.trim()) {
      showNotice(
        "Input typed before a destination was active was cleared \u2014 confirm destination before sending.",
      );
      return;
    }
    if (text.trim()) {
      unboundPreAuthorityInputCleared = false;
    }
    if (selectedDiscussionId !== null) {
      if (pendingMobileNudge !== null) {
        return;
      }
      if (!activeDiscussionDetail || activeDiscussionDetail.id !== selectedDiscussionId) {
        showNotice("Loading discussion \u2014 wait a moment before sending your nudge.");
        return;
      }
      const selectedDecisions = activeMobileDecisions;
      const { message, answeredDecisionIds, selectedOptions, unansweredCustomIds } =
        composeMobileNudgePayload(text, selectedDecisions);
      if (!message && selectedOptions.length === 0) {
        if (unansweredCustomIds.length > 0) {
          showNotice("Type your answer in the nudge box before sending.");
          composeInput.focus();
        }
        return;
      }
      const requestId = `mnu-${MOBILE_CLIENT_TAB_ID}-${++mobileNudgeRequestCounter}`;
      const actionPayload = {
        action: "nudge",
        discussionId: selectedDiscussionId,
        message,
        answeredDecisionIds,
        requestId,
      };
      if (selectedOptions.length > 0) {
        actionPayload.selectedOptions = selectedOptions;
      }
      const sent = sendDiscussionAction(actionPayload);
      if (sent !== true) {
        showNotice("Disconnected \u2014 nudge not sent; draft preserved.");
        return;
      }
      mobileDiscussionNoticeById.delete(selectedDiscussionId);
      pendingMobileNudge = {
        requestId,
        discussionId: selectedDiscussionId,
        draftKey: currentMobileDraftKey(),
        submittedDraft: text,
        answeredDecisionIds,
        unansweredCustomIds,
      };
      return;
    }
    const target = activePaneTarget();
    if (!target) {
      showNotice("Select an agent first");
      return;
    }
    if (isSyncingAgentPaneTarget(target)) {
      showNotice("Agent session is still syncing \u2014 draft preserved; wait a moment before sending.");
      return;
    }
    if (isInactiveAgentTarget(target)) {
      showNotice(
        target.destinationInvalidated
          ? "Previous agent session ended \u2014 select the new destination in Agents or Panes before sending."
          : "Agent session is closed or interrupted \u2014 resume or select an active agent first.",
      );
      return;
    }
    claimActivePaneSize();
    if (!text.trim()) {
      sendPaneInput(target.trayKey, target.paneId, "\r");
      if (text.length > 0) {
        composeInput.value = "";
        const draftKey = currentMobileDraftKey();
        if (draftKey) {
          mobileDraftsByTarget.delete(draftKey);
        }
        autoSizeComposeInput();
      }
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
    const draftKey = currentMobileDraftKey();
    if (draftKey) {
      mobileDraftsByTarget.delete(draftKey);
    }
    autoSizeComposeInput();
  }

  function isSendActivationStale(act) {
    if (!act) {
      return false;
    }
    return act.canceled ||
      mobileAuthorityPending ||
      destinationInvalidated !== null ||
      currentMobileDraftKey() !== act.startDestinationKey ||
      mobileDestinationEpoch !== act.startDestinationEpoch;
  }

  function hasAnyPendingSendActivation() {
    return activePointerSendGestures.size > 0 ||
      activeKeyboardSendGestures.size > 0 ||
      releasedSendActivations.length > 0;
  }

  function hasAnyStaleOrCanceledSendActivation() {
    for (const act of activePointerSendGestures.values()) {
      if (isSendActivationStale(act)) {
        return true;
      }
    }
    for (const act of activeKeyboardSendGestures.values()) {
      if (isSendActivationStale(act)) {
        return true;
      }
    }
    for (const act of releasedSendActivations) {
      if (isSendActivationStale(act)) {
        return true;
      }
    }
    return false;
  }

  function pushReleasedSendActivation(act) {
    releasedSendActivations.push(act);
    if (releasedSendActivations.length > 32) {
      releasedSendActivations.splice(0, releasedSendActivations.length - 32);
    }
  }

  function cancelPendingSendGesture() {
    authorizedClickSubmit = null;
    let any = false;
    for (const act of activePointerSendGestures.values()) {
      act.canceled = true;
      any = true;
    }
    for (const act of activeKeyboardSendGestures.values()) {
      act.canceled = true;
      any = true;
    }
    for (const act of releasedSendActivations) {
      act.canceled = true;
      any = true;
    }
    if (any) {
      suppressedSubmitEpoch = mobileDestinationEpoch;
    }
  }

  function beginPointerSendActivation(event) {
    const pointerKey = (event && event.pointerId !== undefined && event.pointerId !== null)
      ? event.pointerId
      : "default";
    const startDestinationKey = currentMobileDraftKey();
    const invalidStart = Boolean(
      (composeSendBtn && composeSendBtn.disabled) ||
      mobileAuthorityPending ||
      destinationInvalidated !== null ||
      !startDestinationKey,
    );
    const act = {
      kind: "pointer",
      pointerId: pointerKey,
      pointerType: (event && typeof event.pointerType === "string") ? event.pointerType : "",
      startDestinationKey,
      startDestinationEpoch: mobileDestinationEpoch,
      released: false,
      canceled: invalidStart,
    };
    activePointerSendGestures.set(pointerKey, act);
    if (invalidStart) {
      suppressedSubmitEpoch = mobileDestinationEpoch;
    }
    return act;
  }

  function beginKeyboardSendActivation(key) {
    const startDestinationKey = currentMobileDraftKey();
    const invalidStart = Boolean(
      (composeSendBtn && composeSendBtn.disabled) ||
      mobileAuthorityPending ||
      destinationInvalidated !== null ||
      !startDestinationKey,
    );
    const act = {
      kind: "keyboard",
      key,
      startDestinationKey,
      startDestinationEpoch: mobileDestinationEpoch,
      released: false,
      canceled: invalidStart,
      clickHandled: false,
    };
    activeKeyboardSendGestures.set(key, act);
    if (invalidStart) {
      suppressedSubmitEpoch = mobileDestinationEpoch;
    }
    return act;
  }

  function releaseKeyboardSendGesture(event) {
    if (event.key !== " " && event.key !== "Enter") {
      return;
    }
    const act = activeKeyboardSendGestures.get(event.key);
    if (!act) {
      return;
    }
    activeKeyboardSendGestures.delete(event.key);
    if (isSendActivationStale(act)) {
      event.preventDefault();
      act.canceled = true;
      suppressedSubmitEpoch = mobileDestinationEpoch;
    }
    act.released = true;
    if (!act.clickHandled) {
      pushReleasedSendActivation(act);
    }
  }

  function consumeSendActivationForClick(event) {
    const hasExplicitPointerId = event && event.pointerId !== undefined && event.pointerId !== null;
    const hasExplicitPointerType = Boolean(
      event && typeof event.pointerType === "string" && event.pointerType.length > 0,
    );

    if (hasExplicitPointerId) {
      const idx = releasedSendActivations.findIndex(
        (a) => a.kind === "pointer" && a.pointerId === event.pointerId,
      );
      if (idx >= 0) {
        return { matched: releasedSendActivations.splice(idx, 1)[0] };
      }
      if (activePointerSendGestures.has(event.pointerId)) {
        return { matched: activePointerSendGestures.get(event.pointerId) };
      }
      if (hasAnyStaleOrCanceledSendActivation() || suppressedSubmitEpoch === mobileDestinationEpoch) {
        return { matched: null, forceReject: true };
      }
      return { matched: null, forceReject: false };
    }

    if (hasExplicitPointerType) {
      const idx = releasedSendActivations.findIndex(
        (a) => a.kind === "pointer" && a.pointerType === event.pointerType,
      );
      if (idx >= 0) {
        return { matched: releasedSendActivations.splice(idx, 1)[0] };
      }
    }

    if (releasedSendActivations.length > 0) {
      return { matched: releasedSendActivations.shift() };
    }

    if (activeKeyboardSendGestures.size > 0) {
      for (const act of activeKeyboardSendGestures.values()) {
        if (isSendActivationStale(act)) {
          return { matched: act };
        }
      }
      if (hasAnyStaleOrCanceledSendActivation()) {
        return { matched: null, forceReject: true };
      }
      const firstKbd = activeKeyboardSendGestures.values().next().value;
      firstKbd.clickHandled = true;
      return { matched: firstKbd };
    }

    if (activePointerSendGestures.size > 0) {
      // Fail closed if ANY currently held pointer is stale while an unattributed click fires.
      for (const act of activePointerSendGestures.values()) {
        if (isSendActivationStale(act)) {
          return { matched: act };
        }
      }
      return { matched: activePointerSendGestures.values().next().value };
    }

    return {
      matched: null,
      forceReject: suppressedSubmitEpoch === mobileDestinationEpoch,
    };
  }

  if (composeSendBtn) {
    // R12-H2 + R13-H1 + R14-H1 + R14-M3 + R15-H1: Bind every pointer and keyboard Send activation
    // independently to its starting destination and local destination epoch so mixed-input overlaps
    // can never overwrite or authorize a stale activation.
    composeSendBtn.addEventListener("pointerdown", (event) => {
      if (event.isPrimary === false || (event.pointerType === "mouse" && event.button !== 0)) {
        return;
      }
      beginPointerSendActivation(event);
    });

    composeSendBtn.addEventListener("keydown", (event) => {
      if (event.key !== " " && event.key !== "Enter") {
        return;
      }
      const existingKbd = activeKeyboardSendGestures.get(event.key);
      if (event.repeat && existingKbd) {
        if (isSendActivationStale(existingKbd)) {
          event.preventDefault();
          existingKbd.canceled = true;
          suppressedSubmitEpoch = mobileDestinationEpoch;
        }
        return;
      }
      const act = beginKeyboardSendActivation(event.key);
      if (act.canceled) {
        event.preventDefault();
      }
    });

    composeSendBtn.addEventListener("keyup", releaseKeyboardSendGesture);

    composeSendBtn.addEventListener("click", (event) => {
      const { matched, forceReject } = consumeSendActivationForClick(event);
      if (forceReject || (matched !== null && isSendActivationStale(matched))) {
        event.preventDefault();
        if (typeof event.stopImmediatePropagation === "function") {
          event.stopImmediatePropagation();
        }
        const rejectedEpoch = mobileDestinationEpoch;
        authorizedClickSubmit = null;
        lastRejectedClickEpoch = rejectedEpoch;
        suppressedSubmitEpoch = rejectedEpoch;
        Promise.resolve().then(() => {
          if (lastRejectedClickEpoch === rejectedEpoch) {
            lastRejectedClickEpoch = null;
          }
          if (suppressedSubmitEpoch === rejectedEpoch && !hasAnyStaleOrCanceledSendActivation()) {
            suppressedSubmitEpoch = null;
          }
        });
        showNotice("Destination changed \u2014 confirm destination before sending.");
        return;
      }
      if (matched !== null) {
        const auth = { activation: matched, epoch: mobileDestinationEpoch };
        authorizedClickSubmit = auth;
        Promise.resolve().then(() => {
          if (authorizedClickSubmit === auth) {
            authorizedClickSubmit = null;
          }
        });
      }
    });
  }

  composeForm.addEventListener("submit", (event) => {
    event.preventDefault();
    if (authorizedClickSubmit !== null &&
        authorizedClickSubmit.epoch === mobileDestinationEpoch &&
        !isSendActivationStale(authorizedClickSubmit.activation)) {
      authorizedClickSubmit = null;
      submitComposeInput();
      return;
    }
    authorizedClickSubmit = null;
    if (lastRejectedClickEpoch === mobileDestinationEpoch ||
        hasAnyStaleOrCanceledSendActivation() ||
        suppressedSubmitEpoch === mobileDestinationEpoch) {
      lastRejectedClickEpoch = null;
      if (releasedSendActivations.length > 0 && isSendActivationStale(releasedSendActivations[0])) {
        releasedSendActivations.shift();
      }
      if (!hasAnyStaleOrCanceledSendActivation()) {
        suppressedSubmitEpoch = null;
      }
      showNotice("Destination changed \u2014 confirm destination before sending.");
      return;
    }
    suppressedSubmitEpoch = null;
    submitComposeInput();
  });

  function sendKeyName(name) {
    if (mobileAuthorityPending) {
      showNotice("Reconnecting \u2014 waiting for authoritative workspace status.");
      return;
    }
    const seq = KEY_SEQUENCES[name];
    const target = activePaneTarget();
    if (!seq || !target) {
      return;
    }
    if (isSyncingAgentPaneTarget(target)) {
      showNotice("Agent session is still syncing \u2014 wait a moment before sending input.");
      return;
    }
    if (isInactiveAgentTarget(target)) {
      showNotice(
        target.destinationInvalidated
          ? "Previous agent session ended \u2014 select the new destination in Agents or Panes before sending."
          : "Agent session is closed or interrupted \u2014 resume or select an active agent first.",
      );
      return;
    }
    claimActivePaneSize();
    if (!rawKeyboardMode && composeInput.value.length > 0) {
      if (name === "tab") {
        const buffered = composeInput.value;
        composeInput.value = "";
        autoSizeComposeInput();
        sendPaneInput(target.trayKey, target.paneId, `${buffered}${seq}`);
        return;
      }
      if (name === "enter") {
        submitComposeInput();
        return;
      }
    }
    sendPaneInput(target.trayKey, target.paneId, seq);
  }

  let composeBackspaceHandled = false;
  composeInput.addEventListener("keydown", (event) => {
    if (rawKeyboardMode || event.isComposing || event.ctrlKey || event.metaKey || event.altKey) {
      return;
    }
    if (event.key === "Tab") {
      event.preventDefault();
      sendKeyName("tab");
      return;
    }
    if (event.key === "Backspace" && composeInput.value.length === 0) {
      const target = activePaneTarget();
      if (target && !isNonWritableAgentTarget(target)) {
        event.preventDefault();
        composeBackspaceHandled = true;
        setTimeout(() => {
          composeBackspaceHandled = false;
        }, 0);
        sendPaneInput(target.trayKey, target.paneId, "\x7f");
      }
    }
  });

  composeInput.addEventListener("beforeinput", (event) => {
    if (composeBackspaceHandled) {
      composeBackspaceHandled = false;
      return;
    }
    if (rawKeyboardMode || event.isComposing) {
      return;
    }
    if (event.inputType === "deleteContentBackward" && composeInput.value.length === 0) {
      const target = activePaneTarget();
      if (target && !isNonWritableAgentTarget(target)) {
        event.preventDefault();
        sendPaneInput(target.trayKey, target.paneId, "\x7f");
      }
    }
  });

  const KEYBAR_DRAG_THRESHOLD_PX = 8;
  const KEYBAR_SCROLL_TOLERANCE_PX = 2;
  const KEY_REPEAT_DELAY_MS = 320;
  const KEY_REPEAT_INTERVAL_MS = 75;

  let repeatDelayTimer = null;
  let repeatIntervalTimer = null;
  let activeKeybarPress = null;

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

  function clearKeybarPress() {
    stopKeyRepeat();
    if (activeKeybarPress !== null) {
      activeKeybarPress.button.classList.remove("is-pressed");
      activeKeybarPress = null;
    }
  }

  function keybarScrollLeft() {
    return keybarEl ? keybarEl.scrollLeft : 0;
  }

  function keybarPressDragged(press, clientX, clientY) {
    if (!press) {
      return true;
    }
    if (Math.hypot(clientX - press.startX, clientY - press.startY) > KEYBAR_DRAG_THRESHOLD_PX) {
      return true;
    }
    if (Math.abs(keybarScrollLeft() - press.startScrollLeft) > KEYBAR_SCROLL_TOLERANCE_PX) {
      return true;
    }
    return false;
  }

  function isPointWithinElement(element, clientX, clientY) {
    const rect = element.getBoundingClientRect();
    return clientX >= rect.left && clientX <= rect.right &&
      clientY >= rect.top && clientY <= rect.bottom;
  }

  function bindKeybarButton(btn, onActivate, options = {}) {
    if (!btn) {
      return;
    }
    const { repeatable = false } = options;

    btn.addEventListener("pointerdown", (event) => {
      if (btn.disabled || event.isPrimary === false ||
          (event.pointerType === "mouse" && event.button !== 0)) {
        return;
      }
      // R11-H1: Never arm a keybar press before authoritative destination selection, while a
      // destination is invalidated, or when no terminal destination is bound.
      const startDestinationKey = currentMobileDraftKey();
      if (mobileAuthorityPending || destinationInvalidated !== null ||
          selectedDiscussionId !== null || !startDestinationKey) {
        clearKeybarPress();
        return;
      }
      // Keep composeInput or the active terminal focused so the soft keyboard stays open.
      event.preventDefault();
      clearKeybarPress();
      const press = {
        button: btn,
        pointerId: event.pointerId,
        pointerType: event.pointerType || "",
        startX: event.clientX,
        startY: event.clientY,
        startScrollLeft: keybarScrollLeft(),
        startDestinationKey,
        startDestinationEpoch: mobileDestinationEpoch,
        onActivate,
        didRepeat: false,
      };
      activeKeybarPress = press;
      btn.classList.add("is-pressed");
      const keybarDestinationChanged = () => (
        mobileAuthorityPending ||
        destinationInvalidated !== null ||
        selectedDiscussionId !== null ||
        currentMobileDraftKey() !== press.startDestinationKey ||
        mobileDestinationEpoch !== press.startDestinationEpoch
      );
      if (repeatable) {
        repeatDelayTimer = setTimeout(() => {
          repeatDelayTimer = null;
          if (activeKeybarPress !== press ||
              keybarDestinationChanged() ||
              Math.abs(keybarScrollLeft() - press.startScrollLeft) > KEYBAR_SCROLL_TOLERANCE_PX) {
            clearKeybarPress();
            return;
          }
          press.didRepeat = true;
          onActivate();
          repeatIntervalTimer = setInterval(() => {
            if (activeKeybarPress !== press ||
                keybarDestinationChanged() ||
                Math.abs(keybarScrollLeft() - press.startScrollLeft) > KEYBAR_SCROLL_TOLERANCE_PX) {
              clearKeybarPress();
              return;
            }
            onActivate();
          }, KEY_REPEAT_INTERVAL_MS);
        }, KEY_REPEAT_DELAY_MS);
      }
    });

    btn.addEventListener("pointerleave", (event) => {
      if (activeKeybarPress !== null && activeKeybarPress.button === btn &&
          activeKeybarPress.pointerId === event.pointerId &&
          activeKeybarPress.pointerType === "mouse") {
        clearKeybarPress();
      }
    });

    btn.addEventListener("mousedown", (event) => {
      event.preventDefault();
    });

    btn.addEventListener("click", (event) => {
      // Allow keyboard / assistive-tech / programmatic clicks without double-firing pointer taps.
      if (btn.disabled || event.detail !== 0 || event.pointerType) {
        return;
      }
      if (mobileAuthorityPending || destinationInvalidated !== null ||
          selectedDiscussionId !== null || !currentMobileDraftKey()) {
        return;
      }
      onActivate();
    });
  }

  if (keybarEl) {
    keybarEl.addEventListener("scroll", () => {
      if (activeKeybarPress !== null &&
          Math.abs(keybarScrollLeft() - activeKeybarPress.startScrollLeft) > KEYBAR_SCROLL_TOLERANCE_PX) {
        clearKeybarPress();
      }
    }, { passive: true });
  }

  window.addEventListener("pointerdown", (event) => {
    if (activeKeybarPress !== null && event.pointerId !== activeKeybarPress.pointerId) {
      clearKeybarPress();
    }
  }, { capture: true, passive: true });

  window.addEventListener("pointermove", (event) => {
    if (activeKeybarPress === null || event.pointerId !== activeKeybarPress.pointerId) {
      return;
    }
    if (keybarPressDragged(activeKeybarPress, event.clientX, event.clientY)) {
      clearKeybarPress();
    }
  }, { passive: true });

  window.addEventListener("pointerup", (event) => {
    const pointerKey = (event && event.pointerId !== undefined && event.pointerId !== null)
      ? event.pointerId
      : "default";
    const sendGesture = activePointerSendGestures.get(pointerKey);
    if (sendGesture) {
      activePointerSendGestures.delete(pointerKey);
      if (isSendActivationStale(sendGesture)) {
        sendGesture.canceled = true;
        suppressedSubmitEpoch = mobileDestinationEpoch;
      }
      // R13-H1A + R15-H1: Keep each released activation in the queue through its pending click/submit
      // so a handoff arriving between release and click — or overlapping mixed-input presses — still
      // rejects stale activations accurately.
      sendGesture.released = true;
      pushReleasedSendActivation(sendGesture);
    }
    if (activeKeybarPress === null || event.pointerId !== activeKeybarPress.pointerId) {
      return;
    }
    const press = activeKeybarPress;
    const dragged = keybarPressDragged(press, event.clientX, event.clientY);
    const leftMouseButton = press.pointerType === "mouse" &&
      !isPointWithinElement(press.button, event.clientX, event.clientY);
    const destinationChanged = mobileAuthorityPending ||
      destinationInvalidated !== null ||
      selectedDiscussionId !== null ||
      currentMobileDraftKey() !== press.startDestinationKey ||
      mobileDestinationEpoch !== press.startDestinationEpoch;
    clearKeybarPress();
    if (!dragged && !leftMouseButton && !destinationChanged &&
        !press.didRepeat && !press.button.disabled) {
      press.onActivate();
    }
  });

  window.addEventListener("pointercancel", (event) => {
    const pointerKey = (event && event.pointerId !== undefined && event.pointerId !== null)
      ? event.pointerId
      : "default";
    const sendGesture = activePointerSendGestures.get(pointerKey);
    if (sendGesture) {
      activePointerSendGestures.delete(pointerKey);
      sendGesture.canceled = true;
      sendGesture.released = true;
      suppressedSubmitEpoch = mobileDestinationEpoch;
      pushReleasedSendActivation(sendGesture);
    }
    if (activeKeybarPress !== null && event.pointerId === activeKeybarPress.pointerId) {
      clearKeybarPress();
    }
  });

  window.addEventListener("keyup", releaseKeyboardSendGesture);

  for (const btn of keybarEl.querySelectorAll("button[data-key]")) {
    const keyName = btn.dataset.key;
    const isRepeatable = keyName === "up" || keyName === "down" || keyName === "left" || keyName === "right";
    bindKeybarButton(btn, () => sendKeyName(keyName), { repeatable: isRepeatable });
  }

  bindKeybarButton(kbdModeBtn, () => {
    if (mobileAuthorityPending) {
      showNotice("Reconnecting \u2014 waiting for authoritative workspace status.");
      return;
    }
    const target = activePaneTarget();
    if (isNonWritableAgentTarget(target)) {
      showNotice(
        isSyncingAgentPaneTarget(target)
          ? "Agent session is still syncing \u2014 wait a moment before switching keyboard mode."
          : "Agent session is closed or interrupted \u2014 resume or select an active agent first.",
      );
      return;
    }
    const nextRawMode = !rawKeyboardMode;
    if (target) {
      paneRawModeOverrides.set(paneMapKey(target.trayKey, target.paneId), nextRawMode);
    }
    applyKeyboardMode(nextRawMode, { focus: true });
  });

  // Touch drag + momentum scrolling + long-press / Select-mode text selection.
  const LONG_PRESS_MS = 340;
  const LONG_PRESS_MOVE_LIMIT_PX = 8;
  const SELECT_AUTO_SCROLL_EDGE_PX = 28;
  const SELECT_AUTO_SCROLL_INTERVAL_MS = 65;
  const MOBILE_WORD_SEPARATOR_RE = /[\s()[\]{}"'`,;<>]/;

  let touchScrollActive = false;
  let touchStartX = 0;
  let touchStartY = 0;
  let touchLastX = 0;
  let touchLastY = 0;
  let touchLastTime = 0;
  let touchPixelRemainder = 0;
  let touchVelocity = 0;
  let touchDidDrag = false;
  let touchMomentumFrame = null;
  let longPressTimer = null;
  let touchSelectDragActive = false;
  let touchSelectMoved = false;
  let selectAutoScrollTimer = null;
  let selectAutoScrollDirection = 0;
  let activeHandleDrag = null;

  function cancelTouchMomentum() {
    if (touchMomentumFrame !== null) {
      cancelAnimationFrame(touchMomentumFrame);
      touchMomentumFrame = null;
    }
  }

  function cancelLongPressTimer() {
    if (longPressTimer !== null) {
      clearTimeout(longPressTimer);
      longPressTimer = null;
    }
  }

  function stopSelectAutoScroll() {
    if (selectAutoScrollTimer !== null) {
      clearInterval(selectAutoScrollTimer);
      selectAutoScrollTimer = null;
    }
    selectAutoScrollDirection = 0;
  }

  function setSelectMode(enabled) {
    selectMode = Boolean(enabled);
    if (selectModeBtn) {
      selectModeBtn.setAttribute("aria-pressed", String(selectMode));
    }
    terminalSlotEl.classList.toggle("select-mode-active", selectMode);
    if (selectMode) {
      composeInput.blur();
      showNotice("Drag to select text, then tap Copy");
    }
  }

  function clearMobileSelection(exitSelectMode = false) {
    cancelLongPressTimer();
    stopSelectAutoScroll();
    touchSelectDragActive = false;
    activeHandleDrag = null;
    if (mobileSelectionState) {
      const prevRecord = paneTerminals.get(mobileSelectionState.recordKey);
      if (prevRecord && prevRecord.terminal) {
        prevRecord.terminal.clearSelection();
      }
      mobileSelectionState = null;
    } else if (activeMountedKey) {
      const current = paneTerminals.get(activeMountedKey);
      if (current && current.terminal && current.terminal.hasSelection()) {
        current.terminal.clearSelection();
      }
    }
    if (selectionHandlesEl) {
      selectionHandlesEl.hidden = true;
    }
    if (selectionBarEl) {
      selectionBarEl.hidden = true;
    }
    if (exitSelectMode && selectMode) {
      setSelectMode(false);
    }
  }

  function compareBoundary(a, b) {
    if (a.line !== b.line) {
      return a.line - b.line;
    }
    return a.boundary - b.boundary;
  }

  function orderedMobileSelectionBounds() {
    if (!mobileSelectionState) {
      return null;
    }
    const { anchor, focus } = mobileSelectionState;
    if (compareBoundary(anchor, focus) <= 0) {
      return { start: anchor, end: focus };
    }
    return { start: focus, end: anchor };
  }

  function mobileScreenMetrics(record) {
    if (!record || !record.terminal) {
      return null;
    }
    const screen = record.element.querySelector(".xterm-screen") || record.element;
    const rect = screen.getBoundingClientRect();
    const cols = Math.max(1, record.terminal.cols || 80);
    const rows = Math.max(1, record.terminal.rows || 24);
    if (rect.width <= 0 || rect.height <= 0) {
      return null;
    }
    return {
      rect,
      cols,
      rows,
      cellWidth: rect.width / cols,
      cellHeight: rect.height / rows,
    };
  }

  function mobileClientPointToBoundary(record, clientX, clientY) {
    const metrics = mobileScreenMetrics(record);
    if (!metrics) {
      return null;
    }
    const { rect, cols, rows, cellWidth, cellHeight } = metrics;
    const rawRow = Math.floor((clientY - rect.top) / cellHeight);
    const clampedRow = Math.max(0, Math.min(rows - 1, rawRow));
    const buf = record.terminal.buffer.active;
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

  function mobileCellCharAt(lineObj, col) {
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

  function mobileWordBoundsAtPoint(record, clientX, clientY) {
    const metrics = mobileScreenMetrics(record);
    if (!metrics) {
      return null;
    }
    const { rect, cols, rows, cellWidth, cellHeight } = metrics;
    const col = Math.max(0, Math.min(cols - 1, Math.floor((clientX - rect.left) / cellWidth)));
    const row = Math.max(0, Math.min(rows - 1, Math.floor((clientY - rect.top) / cellHeight)));
    const buf = record.terminal.buffer.active;
    const maxLine = Math.max(0, buf.length - 1);
    const lineIndex = Math.max(0, Math.min(maxLine, buf.viewportY + row));
    const lineObj = buf.getLine(lineIndex);
    if (!lineObj) {
      return null;
    }
    let startCol = col;
    if (typeof lineObj.getCell === "function") {
      const clicked = lineObj.getCell(startCol);
      if (clicked && clicked.getWidth() === 0 && startCol > 0) {
        startCol -= 1;
      }
    }
    const clickedChar = mobileCellCharAt(lineObj, startCol);
    if (MOBILE_WORD_SEPARATOR_RE.test(clickedChar)) {
      return {
        start: { line: lineIndex, boundary: startCol },
        end: { line: lineIndex, boundary: Math.min(cols, startCol + 1) },
      };
    }
    let left = startCol;
    while (left > 0 && !MOBILE_WORD_SEPARATOR_RE.test(mobileCellCharAt(lineObj, left - 1))) {
      left -= 1;
    }
    let right = startCol;
    while (right + 1 < cols && !MOBILE_WORD_SEPARATOR_RE.test(mobileCellCharAt(lineObj, right + 1))) {
      right += 1;
    }
    return {
      start: { line: lineIndex, boundary: left },
      end: { line: lineIndex, boundary: Math.min(cols, right + 1) },
    };
  }

  function applyMobileSelection(record) {
    if (!record || !record.terminal || !mobileSelectionState) {
      return false;
    }
    const bounds = orderedMobileSelectionBounds();
    if (!bounds) {
      record.terminal.clearSelection();
      return false;
    }
    const cols = Math.max(1, record.terminal.cols);
    let startLine = bounds.start.line;
    let startCol = bounds.start.boundary;
    if (startCol >= cols) {
      startLine += 1;
      startCol = 0;
    }
    const length = (bounds.end.line - startLine) * cols + (bounds.end.boundary - startCol);
    if (length <= 0) {
      record.terminal.clearSelection();
      return false;
    }
    record.terminal.select(startCol, startLine, length);
    return record.terminal.hasSelection();
  }

  function renderMobileSelectionUi(record, showBar = true) {
    if (!record || !record.terminal || !mobileSelectionState ||
        mobileSelectionState.recordKey !== record.key || !record.terminal.hasSelection()) {
      if (selectionHandlesEl) {
        selectionHandlesEl.hidden = true;
      }
      if (selectionBarEl) {
        selectionBarEl.hidden = true;
      }
      return;
    }
    const metrics = mobileScreenMetrics(record);
    const bounds = orderedMobileSelectionBounds();
    if (!metrics || !bounds || !stageEl) {
      return;
    }
    const stageRect = stageEl.getBoundingClientRect();
    const { rect, cols, rows, cellWidth, cellHeight } = metrics;
    const offsetLeft = rect.left - stageRect.left;
    const offsetTop = rect.top - stageRect.top;
    const viewportY = record.terminal.buffer.active.viewportY;

    const placeHandle = (el, point, isEnd) => {
      if (!el) {
        return null;
      }
      let line = point.line;
      let col = point.boundary;
      if (isEnd && col === 0 && line > bounds.start.line) {
        line -= 1;
        col = cols;
      }
      const rowInView = line - viewportY;
      if (rowInView < 0 || rowInView >= rows) {
        el.hidden = true;
        return null;
      }
      const x = Math.max(8, Math.min(stageRect.width - 8, offsetLeft + col * cellWidth));
      const y = Math.max(0, Math.min(stageRect.height - 20, offsetTop + (rowInView + 1) * cellHeight));
      el.style.left = `${Math.round(x)}px`;
      el.style.top = `${Math.round(y)}px`;
      el.hidden = false;
      return { x, topY: offsetTop + rowInView * cellHeight, bottomY: y };
    };

    if (selectionHandlesEl) {
      selectionHandlesEl.hidden = false;
    }
    const startPos = placeHandle(selectionStartHandleEl, bounds.start, false);
    const endPos = placeHandle(selectionEndHandleEl, bounds.end, true);

    if (!selectionBarEl) {
      return;
    }
    if (!showBar) {
      selectionBarEl.hidden = true;
      return;
    }
    selectionBarEl.style.left = "0px";
    selectionBarEl.style.top = "0px";
    selectionBarEl.hidden = false;
    const barRect = selectionBarEl.getBoundingClientRect();
    const margin = 8;
    const topAnchorY = startPos ? startPos.topY : (endPos ? endPos.topY : 44);
    const bottomAnchorY = endPos ? endPos.bottomY : (startPos ? startPos.bottomY : 80);
    let centerX = stageRect.width / 2;
    if (startPos && endPos && bounds.start.line === bounds.end.line) {
      centerX = (startPos.x + endPos.x) / 2;
    } else if (startPos) {
      centerX = startPos.x + 60;
    }
    let barTop = topAnchorY - barRect.height - 10;
    if (barTop < margin) {
      barTop = bottomAnchorY + 28;
    }
    const barLeft = Math.max(
      margin,
      Math.min(stageRect.width - barRect.width - margin, Math.round(centerX - barRect.width / 2)),
    );
    barTop = Math.max(
      margin,
      Math.min(stageRect.height - barRect.height - margin, Math.round(barTop)),
    );
    selectionBarEl.style.left = `${barLeft}px`;
    selectionBarEl.style.top = `${barTop}px`;
  }

  function updateMobileSelectAutoScroll(record, clientY) {
    if (!record || !record.terminal || record.terminal.buffer.active.type !== "normal") {
      stopSelectAutoScroll();
      return;
    }
    const rect = terminalSlotEl.getBoundingClientRect();
    let dir = 0;
    if (clientY < rect.top + SELECT_AUTO_SCROLL_EDGE_PX) {
      dir = -1;
    } else if (clientY > rect.bottom - SELECT_AUTO_SCROLL_EDGE_PX) {
      dir = 1;
    }
    if (dir === 0) {
      stopSelectAutoScroll();
      return;
    }
    selectAutoScrollDirection = dir;
    if (selectAutoScrollTimer === null) {
      selectAutoScrollTimer = setInterval(() => {
        if ((!touchSelectDragActive && !activeHandleDrag) || !mobileSelectionState) {
          stopSelectAutoScroll();
          return;
        }
        record.terminal.scrollLines(selectAutoScrollDirection);
        updateScrollBottomButton(record);
        const point = mobileClientPointToBoundary(record, touchLastX, touchLastY);
        if (point) {
          if (activeHandleDrag === "start") {
            mobileSelectionState.anchor = point;
          } else {
            mobileSelectionState.focus = point;
          }
          applyMobileSelection(record);
          renderMobileSelectionUi(record, false);
        }
      }, SELECT_AUTO_SCROLL_INTERVAL_MS);
    }
  }

  function writeMobileClipboard(text) {
    if (typeof text !== "string" || text.length === 0) {
      return;
    }
    const fallbackCopy = () => {
      const helper = document.createElement("textarea");
      helper.value = text;
      helper.contentEditable = "true";
      helper.readOnly = false;
      helper.style.position = "fixed";
      helper.style.top = "-9999px";
      helper.style.left = "-9999px";
      helper.style.opacity = "0";
      document.body.append(helper);
      helper.focus({ preventScroll: true });
      helper.setSelectionRange(0, text.length);
      try {
        document.execCommand("copy");
      } catch (error) {
        // Ignore if browser blocks execCommand.
      } finally {
        helper.remove();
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

  bindKeybarButton(selectModeBtn, () => {
    if (selectMode) {
      clearMobileSelection(true);
    } else {
      setSelectMode(true);
    }
  });

  if (selCopyBtn) {
    selCopyBtn.addEventListener("click", (event) => {
      event.preventDefault();
      event.stopPropagation();
      const record = activeMountedKey ? paneTerminals.get(activeMountedKey) : null;
      const text = record && record.terminal ? (record.terminal.getSelection() || "") : "";
      if (text.length > 0) {
        writeMobileClipboard(text);
        sendClipboardAction({ action: "copy", text, source: "paneSelection" });
        clearMobileSelection(true);
        showNotice("Copied to clipboard");
      } else {
        clearMobileSelection(true);
      }
    });
  }

  if (selLineBtn) {
    selLineBtn.addEventListener("click", (event) => {
      event.preventDefault();
      event.stopPropagation();
      const record = activeMountedKey ? paneTerminals.get(activeMountedKey) : null;
      const bounds = orderedMobileSelectionBounds();
      if (!record || !record.terminal || !bounds) {
        return;
      }
      const buf = record.terminal.buffer.active;
      let first = bounds.start.line;
      while (first > 0 && buf.getLine(first)?.isWrapped) {
        first -= 1;
      }
      let last = bounds.end.line;
      while (last + 1 < buf.length && buf.getLine(last + 1)?.isWrapped) {
        last += 1;
      }
      mobileSelectionState = {
        recordKey: record.key,
        anchor: { line: first, boundary: 0 },
        focus: { line: last, boundary: Math.max(1, record.terminal.cols) },
        initialWord: null,
      };
      applyMobileSelection(record);
      renderMobileSelectionUi(record, true);
    });
  }

  if (selClearBtn) {
    selClearBtn.addEventListener("click", (event) => {
      event.preventDefault();
      event.stopPropagation();
      clearMobileSelection(true);
    });
  }

  function attachHandleTouch(handleEl, which) {
    if (!handleEl) {
      return;
    }
    handleEl.addEventListener("touchstart", (event) => {
      if (event.touches.length !== 1 || !mobileSelectionState || !activeMountedKey) {
        return;
      }
      event.preventDefault();
      event.stopPropagation();
      cancelTouchMomentum();
      cancelLongPressTimer();
      const bounds = orderedMobileSelectionBounds();
      if (bounds) {
        mobileSelectionState.anchor = bounds.start;
        mobileSelectionState.focus = bounds.end;
        mobileSelectionState.initialWord = null;
      }
      activeHandleDrag = which;
      const touch = event.touches[0];
      touchLastX = touch.clientX;
      touchLastY = touch.clientY;
    }, { passive: false });

    handleEl.addEventListener("touchmove", (event) => {
      if (activeHandleDrag !== which || event.touches.length !== 1 || !activeMountedKey) {
        return;
      }
      event.preventDefault();
      event.stopPropagation();
      const record = paneTerminals.get(activeMountedKey);
      if (!record || !mobileSelectionState) {
        return;
      }
      const touch = event.touches[0];
      const metrics = mobileScreenMetrics(record);
      const yOffset = metrics ? metrics.cellHeight * 0.65 : 10;
      touchLastX = touch.clientX;
      touchLastY = touch.clientY - yOffset;
      const point = mobileClientPointToBoundary(record, touchLastX, touchLastY);
      if (!point) {
        return;
      }
      if (which === "start") {
        mobileSelectionState.anchor = point;
      } else {
        mobileSelectionState.focus = point;
      }
      applyMobileSelection(record);
      renderMobileSelectionUi(record, false);
      updateMobileSelectAutoScroll(record, touch.clientY);
    }, { passive: false });

    const endHandleDrag = (event) => {
      if (activeHandleDrag !== which) {
        return;
      }
      event.stopPropagation();
      activeHandleDrag = null;
      stopSelectAutoScroll();
      const record = activeMountedKey ? paneTerminals.get(activeMountedKey) : null;
      if (record) {
        renderMobileSelectionUi(record, true);
      }
    };
    handleEl.addEventListener("touchend", endHandleDrag, { passive: true });
    handleEl.addEventListener("touchcancel", endHandleDrag, { passive: true });
  }

  attachHandleTouch(selectionStartHandleEl, "start");
  attachHandleTouch(selectionEndHandleEl, "end");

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
    cancelLongPressTimer();
    stopSelectAutoScroll();
    if (event.touches.length !== 1 || !activeMountedKey) {
      touchScrollActive = false;
      touchSelectDragActive = false;
      return;
    }
    const record = paneTerminals.get(activeMountedKey);
    if (!record) {
      return;
    }
    claimActivePaneSize();
    const touch = event.touches[0];
    touchStartX = touch.clientX;
    touchStartY = touch.clientY;
    touchLastX = touch.clientX;
    touchLastY = touch.clientY;
    touchLastTime = performance.now();
    touchPixelRemainder = 0;
    touchVelocity = 0;
    touchDidDrag = false;
    touchSelectMoved = false;

    if (selectMode) {
      touchScrollActive = false;
      touchSelectDragActive = true;
      const anchor = mobileClientPointToBoundary(record, touch.clientX, touch.clientY);
      if (anchor) {
        mobileSelectionState = {
          recordKey: record.key,
          anchor,
          focus: anchor,
          initialWord: null,
        };
        record.terminal.clearSelection();
        if (selectionHandlesEl) {
          selectionHandlesEl.hidden = true;
        }
        if (selectionBarEl) {
          selectionBarEl.hidden = true;
        }
      }
      return;
    }

    touchSelectDragActive = false;
    touchScrollActive = true;
    longPressTimer = setTimeout(() => {
      longPressTimer = null;
      if (!touchScrollActive || touchDidDrag || activeMountedKey !== record.key) {
        return;
      }
      const wordBounds = mobileWordBoundsAtPoint(record, touchStartX, touchStartY);
      if (!wordBounds) {
        return;
      }
      touchScrollActive = false;
      touchSelectDragActive = true;
      touchSelectMoved = false;
      if (navigator.vibrate) {
        navigator.vibrate(12);
      }
      mobileSelectionState = {
        recordKey: record.key,
        anchor: wordBounds.start,
        focus: wordBounds.end,
        initialWord: wordBounds,
      };
      applyMobileSelection(record);
      renderMobileSelectionUi(record, false);
    }, LONG_PRESS_MS);
  }, { passive: true });

  terminalSlotEl.addEventListener("touchmove", (event) => {
    if (event.touches.length !== 1 || !activeMountedKey) {
      return;
    }
    const record = paneTerminals.get(activeMountedKey);
    if (!record) {
      return;
    }
    const touch = event.touches[0];
    touchLastX = touch.clientX;

    if (touchSelectDragActive && mobileSelectionState) {
      event.preventDefault();
      if (!touchSelectMoved && Math.hypot(touch.clientX - touchStartX, touch.clientY - touchStartY) > 4) {
        touchSelectMoved = true;
      }
      touchLastY = touch.clientY;
      const point = mobileClientPointToBoundary(record, touch.clientX, touch.clientY);
      if (point) {
        if (mobileSelectionState.initialWord) {
          const word = mobileSelectionState.initialWord;
          if (compareBoundary(point, word.start) < 0) {
            mobileSelectionState.anchor = word.end;
            mobileSelectionState.focus = point;
          } else if (compareBoundary(point, word.end) > 0) {
            mobileSelectionState.anchor = word.start;
            mobileSelectionState.focus = point;
          } else {
            mobileSelectionState.anchor = word.start;
            mobileSelectionState.focus = word.end;
          }
        } else {
          mobileSelectionState.focus = point;
        }
        applyMobileSelection(record);
        renderMobileSelectionUi(record, false);
      }
      updateMobileSelectAutoScroll(record, touch.clientY);
      return;
    }

    if (!touchScrollActive) {
      return;
    }
    if (longPressTimer !== null &&
        Math.hypot(touch.clientX - touchStartX, touch.clientY - touchStartY) > LONG_PRESS_MOVE_LIMIT_PX) {
      cancelLongPressTimer();
    }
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
    cancelLongPressTimer();
    stopSelectAutoScroll();
    if (touchSelectDragActive) {
      touchSelectDragActive = false;
      const record = activeMountedKey ? paneTerminals.get(activeMountedKey) : null;
      if (!record) {
        return;
      }
      if (selectMode && !touchSelectMoved) {
        const wordBounds = mobileWordBoundsAtPoint(record, touchStartX, touchStartY);
        if (wordBounds) {
          mobileSelectionState = {
            recordKey: record.key,
            anchor: wordBounds.start,
            focus: wordBounds.end,
            initialWord: wordBounds,
          };
          applyMobileSelection(record);
        }
      }
      if (record.terminal.hasSelection() && (record.terminal.getSelection() || "").length > 0) {
        renderMobileSelectionUi(record, true);
      } else {
        clearMobileSelection(false);
      }
      return;
    }
    if (!touchScrollActive) {
      return;
    }
    touchScrollActive = false;
    const record = activeMountedKey ? paneTerminals.get(activeMountedKey) : null;
    if (!record) {
      return;
    }
    if (!touchDidDrag) {
      if (mobileSelectionState) {
        clearMobileSelection(false);
        return;
      }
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
    cancelLongPressTimer();
    stopSelectAutoScroll();
    touchScrollActive = false;
    touchSelectDragActive = false;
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
    clearMobileSelection(true);
    newSheet.hidden = true;
    notifySheet.hidden = true;
    queueSheet.hidden = false;
    renderQueue();
    reportVisibility();
  }

  function isUsableActiveWorkspacePath(path) {
    // R12-M2: Never treat compacted/ellipsis-abbreviated paths as authoritative creation inputs.
    return typeof path === "string" && path.length > 0 && !path.endsWith("...");
  }

  function openNewSheet() {
    pendingDispatchLedgerItem = null;
    syncNewLedgerBanner();
    clearMobileSelection(true);
    queueSheet.hidden = true;
    notifySheet.hidden = true;
    if (handoffSheet) {
      handoffSheet.hidden = true;
    }
    newSheet.hidden = false;
    if (!selectedTrayKey && latestStatus?.trayKey) {
      selectedTrayKey = latestStatus.trayKey;
    }
    if (discussionWorkspaceInput) {
      const candidatePath = latestStatus?.agentQueue?.activeWorkspacePath;
      discussionWorkspaceInput.value = isUsableActiveWorkspacePath(candidatePath)
        ? candidatePath
        : "";
    }
    selectedDiscussionMode = "synthesis";
    selectedDiscussionManager = "antigravity";
    selectedDiscussionContributors = new Set(["antigravity", "codex"]);
    selectedDiscussionAutopilot = true;
    selectedDiscussionImplementer = "";
    renderTrayList();
    syncNewTrayModeUi();
    syncNewSheetLabels();
    reportVisibility();
  }

  if (fitBtn) {
    fitBtn.addEventListener("click", fitActiveTerminalForDisplay);
  }
  queueBtn.addEventListener("click", openQueueSheet);
  activeBtn.addEventListener("click", openQueueSheet);
  emptyQueueBtn.addEventListener("click", openQueueSheet);
  queueCloseBtn.addEventListener("click", () => {
    queueSheet.hidden = true;
    pendingTrayConfirm = null;
    reportVisibility();
    claimActivePaneSize();
    scheduleFit(60);
  });

  newBtn.addEventListener("click", openNewSheet);
  emptyNewBtn.addEventListener("click", openNewSheet);
  queueNewBtn.addEventListener("click", openNewSheet);
  reloadBtn.addEventListener("click", () => {
    window.location.reload();
  });
  newCloseBtn.addEventListener("click", () => {
    pendingDispatchLedgerItem = null;
    syncNewLedgerBanner();
    newSheet.hidden = true;
    reportVisibility();
    claimActivePaneSize();
    scheduleFit(60);
  });

  if (newLedgerClearBtn) {
    newLedgerClearBtn.addEventListener("click", () => {
      pendingDispatchLedgerItem = null;
      syncNewLedgerBanner();
    });
  }

  if (ledgerStatusTabsEl) {
    for (const btn of ledgerStatusTabsEl.querySelectorAll("button[data-ledger-status]")) {
      btn.addEventListener("click", () => {
        ledgerStatusFilter = btn.dataset.ledgerStatus || "open";
        if (queueSheetTab === "ledger") {
          renderLedgerTab();
        }
      });
    }
  }
  if (ledgerAddToggleBtn) {
    ledgerAddToggleBtn.addEventListener("click", () => {
      ledgerAddPanelOpen = !ledgerAddPanelOpen;
      syncLedgerAddForm();
      if (ledgerAddPanelOpen && ledgerAddTitleInput) {
        ledgerAddTitleInput.focus();
      }
    });
  }
  if (ledgerAddCancelBtn) {
    ledgerAddCancelBtn.addEventListener("click", () => {
      ledgerAddPanelOpen = false;
      syncLedgerAddForm();
    });
  }
  function submitMobileLedgerAdd() {
    const title = (ledgerAddTitleInput?.value || "").trim();
    if (!title) {
      showNotice("Enter a title for the idea");
      ledgerAddTitleInput?.focus();
      return;
    }
    const parsedScore = parseOptionalMobileScore(ledgerAddScoreInput?.value || "");
    if (!parsedScore.valid) {
      showNotice("Priority score must be 0 to 100");
      ledgerAddScoreInput?.focus();
      return;
    }
    const payload = {
      action: "add",
      title,
      details: (ledgerAddDetailsInput?.value || "").trim(),
      repositoryRoot: (ledgerAddRepoSelect?.value || "").trim(),
      suggestedBranch: (ledgerAddBranchInput?.value || "").trim(),
      createdBy: "user",
    };
    if (!parsedScore.empty) {
      payload.priorityScores = [{ scorer: "human", score: parsedScore.value }];
    }
    sendLedgerAction(payload);
    ledgerAddTitleInput.value = "";
    ledgerAddDetailsInput.value = "";
    ledgerAddBranchInput.value = "";
    if (ledgerAddScoreInput) {
      ledgerAddScoreInput.value = "";
    }
    ledgerAddPanelOpen = false;
    syncLedgerAddForm();
    showNotice("Saved idea to ledger");
  }
  if (ledgerAddSubmitBtn) {
    ledgerAddSubmitBtn.addEventListener("click", submitMobileLedgerAdd);
  }
  if (ledgerAddTitleInput) {
    ledgerAddTitleInput.addEventListener("keydown", (event) => {
      if (event.key === "Enter") {
        event.preventDefault();
        submitMobileLedgerAdd();
      }
    });
  }

  function submitArmedMobileArchive(confirmed) {
    if (!armedMobileArchive) {
      return;
    }
    if (confirmed && armedMobileArchive.replaced) {
      armedMobileArchive.replaced = false;
      lastUnresolvedMobileArchiveKey = mobileArchiveTargetKey(armedMobileArchive);
      if (archiveConfirmTextEl && armedMobileArchive.kind === "discussion") {
        const label = armedMobileArchive.topic
          ? `"${armedMobileArchive.topic}" (${armedMobileArchive.discussionId})`
          : armedMobileArchive.discussionId;
        archiveConfirmTextEl.textContent =
          `Confirm archive of ${label}? Tap Stop & Archive again.`;
      } else if (archiveConfirmTextEl) {
        const label = armedMobileArchive.sessionId || "working agent";
        archiveConfirmTextEl.textContent =
          `Confirm archive of agent ${label}? Tap Stop & Archive again.`;
      }
      showNotice("Archive target changed \u2014 tap Stop & Archive again to confirm.");
      return;
    }
    const target = armedMobileArchive;
    target.submitted = true;
    lastUnresolvedMobileArchiveKey = null;
    if (target.kind === "discussion") {
      sendDiscussionAction({
        action: "confirmArchive",
        discussionId: target.discussionId,
        confirmationGeneration: target.generation,
        confirmed,
      });
    } else {
      sendAgentAction({
        action: "confirmArchive",
        sessionId: target.sessionId,
        confirmationGeneration: target.generation,
        confirmed,
      });
    }
  }
  archiveYesBtn.addEventListener("click", () => submitArmedMobileArchive(true));
  archiveNoBtn.addEventListener("click", () => submitArmedMobileArchive(false));
  if (handoffPromptInput) {
    handoffPromptInput.addEventListener("input", () => {
      if (mobileHandoffTarget) {
        mobileHandoffTarget.promptEdited = true;
      }
    });
  }
  if (handoffRefreshBtn) {
    handoffRefreshBtn.addEventListener("click", refreshMobileHandoffPreview);
  }
  if (handoffCloseBtn) {
    handoffCloseBtn.addEventListener("click", () => {
      pendingMobileHandoff = null;
      pendingMobileHandoffPromptLoad = null;
      mobileHandoffTarget = null;
      handoffSheet.hidden = true;
      reportVisibility();
      maybeMarkMobileDiscussionSeen();
    });
  }
  if (handoffSubmitBtn) {
    handoffSubmitBtn.addEventListener("click", () => {
      if (!mobileHandoffTarget || pendingMobileHandoff) {
        return;
      }
      if (mobileHandoffTarget.stale) {
        showNotice("Summary updated since preview opened; tap Refresh Preview first.");
        return;
      }
      if (mobileHandoffTarget.promptLoading || mobileHandoffTarget.promptIncomplete) {
        showNotice("Full handoff prompt is still loading or incomplete; wait or tap Refresh Preview.");
        return;
      }
      if (!mobileHandoffTarget.participants.some((p) => p.wire === mobileHandoffProvider)) {
        showNotice("Select one of the discussion providers as implementer.");
        return;
      }
      const rawTextareaValue = handoffPromptInput ? handoffPromptInput.value : "";
      // R11-M4: Preserve exact loaded prompt verbatim while unmodified so native HTML <textarea>
      // CRLF/CR -> LF normalization cannot mutate previously approved prompts on resubmit.
      const promptValue = (!mobileHandoffTarget.promptEdited &&
          typeof mobileHandoffTarget.exactLoadedPrompt === "string" &&
          rawTextareaValue === mobileHandoffTarget.initialTextareaValue)
        ? mobileHandoffTarget.exactLoadedPrompt
        : rawTextareaValue;
      if (promptValue.includes("\0")) {
        showNotice("Handoff prompt must not contain embedded NUL characters.");
        return;
      }
      const promptBytes = utf8ByteLength(promptValue);
      if (promptBytes > MAX_HANDOFF_PROMPT_BYTES) {
        showNotice(
          `Handoff prompt exceeds the 120 KiB exact direct-delivery limit (${promptBytes} bytes; maximum ${MAX_HANDOFF_PROMPT_BYTES} bytes).`,
        );
        return;
      }
      if (!promptValue.trim()) {
        showNotice("Handoff prompt must not be empty.");
        return;
      }
      const allowReplace = Boolean(handoffReplaceCheckbox && handoffReplaceCheckbox.checked);
      if (mobileHandoffTarget.hasLiveImplementer && !allowReplace) {
        showNotice("Confirm replacing the existing live implementer first.");
        return;
      }
      const requestId = `mho-${MOBILE_CLIENT_TAB_ID}-${++mobileHandoffRequestCounter}`;
      const sent = sendDiscussionAction({
        action: "handoff",
        discussionId: mobileHandoffTarget.discussionId,
        summaryRevision: mobileHandoffTarget.summaryRevision,
        provider: mobileHandoffProvider,
        prompt: promptValue,
        allowReplaceLiveImplementer: allowReplace,
        requestId,
      });
      if (sent !== true) {
        showNotice("Disconnected \u2014 handoff not sent.");
        return;
      }
      pendingMobileHandoff = {
        requestId,
        discussionId: mobileHandoffTarget.discussionId,
        navigationEpoch: mobileNavigationEpoch,
      };
      syncMobileHandoffSheetState();
      showNotice(`Handing off to ${mobileHandoffProvider}...`);
    });
  }

  trayConfirmYesBtn.addEventListener("click", () => {
    if (!pendingTrayConfirm) {
      return;
    }
    const action = pendingTrayConfirm.kind === "clear" ? "clearTray" : "removeTray";
    const trayKey = pendingTrayConfirm.trayKey;
    pendingTrayConfirm = null;
    renderTrayConfirm();
    sendAgentAction({ action, trayKey });
  });
  trayConfirmNoBtn.addEventListener("click", () => {
    pendingTrayConfirm = null;
    renderTrayConfirm();
  });

  traysFilterInput.addEventListener("input", () => {
    if (queueSheetTab === "trays") {
      renderTraysTab();
    }
  });
  if (repoNicknamesToggleBtn) {
    repoNicknamesToggleBtn.addEventListener("click", () => {
      repoNicknamesPanelOpen = !repoNicknamesPanelOpen;
      if (repoNicknamesPanelOpen) {
        trayCreatePanelOpen = false;
        lastRepoNicknamesPanelSig = null;
      }
      syncTrayCreateForm();
      syncRepoNicknamesPanel();
    });
  }
  trayCreateToggleBtn.addEventListener("click", () => {
    trayCreatePanelOpen = !trayCreatePanelOpen;
    if (trayCreatePanelOpen) {
      repoNicknamesPanelOpen = false;
    }
    syncTrayCreateForm();
    syncRepoNicknamesPanel();
    if (trayCreatePanelOpen && repositoriesList().length > 0) {
      trayCreateBranchInput.focus();
    }
  });
  trayCreateCancelBtn.addEventListener("click", () => {
    trayCreatePanelOpen = false;
    syncTrayCreateForm();
  });
  trayCreateRepoSelect.addEventListener("change", () => {
    updateBranchPreview(trayCreateRepoSelect, trayCreateBranchInput, trayCreatePreviewEl);
  });
  trayCreateBranchInput.addEventListener("input", () => {
    updateBranchPreview(trayCreateRepoSelect, trayCreateBranchInput, trayCreatePreviewEl);
  });

  function submitStandaloneTrayCreate() {
    const repositoryRoot = (trayCreateRepoSelect.value || "").trim();
    const branch = (trayCreateBranchInput.value || "").trim();
    if (!repositoryRoot) {
      showNotice("Select a repository first");
      return;
    }
    if (!branch) {
      showNotice("Enter a branch name");
      trayCreateBranchInput.focus();
      return;
    }
    sendAgentAction({ action: "createTray", repositoryRoot, branch });
    trayCreateBranchInput.value = "";
    trayCreatePanelOpen = false;
    syncTrayCreateForm();
    showNotice(`Creating worktree ${branch}...`);
  }

  trayCreateSubmitBtn.addEventListener("click", submitStandaloneTrayCreate);
  trayCreateBranchInput.addEventListener("keydown", (event) => {
    if (event.key === "Enter") {
      event.preventDefault();
      submitStandaloneTrayCreate();
    }
  });

  for (const tabBtn of queueTabsEl.querySelectorAll("button[data-tab]")) {
    tabBtn.addEventListener("click", () => {
      queueSheetTab = tabBtn.dataset.tab;
      pendingTrayConfirm = null;
      renderQueue();
    });
  }

  function mobileOrderedContributors() {
    return MOBILE_PROVIDER_ORDER.filter((wire) => selectedDiscussionContributors.has(wire));
  }

  function validateMobileSynthesisSelection() {
    const contributors = mobileOrderedContributors();
    if (contributors.length === 0) {
      return "Select at least one contributor.";
    }
    if (!contributors.some((wire) => wire !== selectedDiscussionManager)) {
      return "Select at least one contributor distinct from the Manager.";
    }
    return "";
  }

  function mobileProviderLabel(wire) {
    if (wire === "antigravity") {
      return "Agy";
    }
    if (wire === "codex") {
      return "Codex";
    }
    if (wire === "claude") {
      return "Claude";
    }
    return wire;
  }

  function mobileEligibleDiscussionImplementers() {
    const list = [];
    if (selectedDiscussionMode === "synthesis") {
      if (selectedDiscussionManager) {
        list.push(selectedDiscussionManager);
      }
      for (const wire of mobileOrderedContributors()) {
        if (!list.includes(wire)) {
          list.push(wire);
        }
      }
    } else {
      for (const wire of selectedDiscussionParticipants.split(",").filter(Boolean)) {
        if (!list.includes(wire)) {
          list.push(wire);
        }
      }
    }
    return list;
  }

  function renderMobileDiscussionAutopilotControls() {
    if (discussionAutopilotInput) {
      discussionAutopilotInput.checked = Boolean(selectedDiscussionAutopilot);
    }
    if (discussionImplementerWrapEl) {
      discussionImplementerWrapEl.hidden = !selectedDiscussionAutopilot;
    }
    if (!discussionImplementerEl) {
      return;
    }
    const eligible = mobileEligibleDiscussionImplementers();
    if (selectedDiscussionImplementer && !eligible.includes(selectedDiscussionImplementer)) {
      selectedDiscussionImplementer = "";
    }
    const defaultWire = eligible[0] || "antigravity";
    const options = [
      { wire: "", label: `Auto (${mobileProviderLabel(defaultWire)})` },
      ...eligible.map((wire) => ({ wire, label: mobileProviderLabel(wire) })),
    ];
    discussionImplementerEl.replaceChildren();
    for (const opt of options) {
      const btn = document.createElement("button");
      btn.type = "button";
      btn.className = "seg-btn";
      btn.dataset.discImplementer = opt.wire;
      const active = opt.wire === selectedDiscussionImplementer;
      if (active) {
        btn.classList.add("active");
      }
      btn.setAttribute("role", "radio");
      btn.setAttribute("aria-checked", active ? "true" : "false");
      btn.textContent = opt.label;
      btn.addEventListener("click", () => {
        selectedDiscussionImplementer = opt.wire;
        renderMobileDiscussionAutopilotControls();
      });
      discussionImplementerEl.append(btn);
    }
  }

  function syncMobileDiscussionConfigUi() {
    const isSynthesis = selectedDiscussionMode === "synthesis";
    if (discussionModeEl) {
      for (const seg of discussionModeEl.querySelectorAll("button[data-disc-mode]")) {
        seg.classList.toggle("active", seg.dataset.discMode === selectedDiscussionMode);
      }
    }
    if (discussionSynthesisFieldsEl) {
      discussionSynthesisFieldsEl.hidden = !isSynthesis;
    }
    if (discussionIterativeFieldsEl) {
      discussionIterativeFieldsEl.hidden = isSynthesis;
    }
    if (discussionManagerEl) {
      for (const seg of discussionManagerEl.querySelectorAll("button[data-disc-manager]")) {
        seg.classList.toggle("active", seg.dataset.discManager === selectedDiscussionManager);
      }
    }
    if (discussionContributorsEl) {
      for (const seg of discussionContributorsEl.querySelectorAll("button[data-disc-contributor]")) {
        const active = selectedDiscussionContributors.has(seg.dataset.discContributor);
        seg.classList.toggle("active", active);
        seg.setAttribute("aria-pressed", active ? "true" : "false");
      }
    }
    renderMobileDiscussionAutopilotControls();
    const err = isSynthesis ? validateMobileSynthesisSelection() : "";
    if (discussionContributorsErrorEl) {
      discussionContributorsErrorEl.textContent = err;
      discussionContributorsErrorEl.hidden = !err;
    }
    return err;
  }

  function syncNewSheetLabels() {
    const isDiscussion = selectedProvider === "discussion";
    const isShell = selectedProvider === "zsh";
    const isNewTray = newSheetTrayMode === "new";
    const op = activeTrayOperation();
    const running = Boolean(op && op.state === "running");
    const hasLinkedLedger = Boolean(pendingDispatchLedgerItem);
    if (discussionFieldsEl) {
      discussionFieldsEl.hidden = !isDiscussion || hasLinkedLedger;
    }
    if (trayFieldGroupEl) {
      trayFieldGroupEl.hidden = isDiscussion && !hasLinkedLedger;
    }
    const synthesisErr = syncMobileDiscussionConfigUi();
    if (isDiscussion && discussionWorkspaceHintEl && discussionWorkspaceInput) {
      const q = latestStatus?.agentQueue;
      const rawVal = discussionWorkspaceInput.value || "";
      const val = rawVal.trim().length === 0 ? "" : rawVal;
      const activePath = q && isUsableActiveWorkspacePath(q.activeWorkspacePath)
        ? q.activeWorkspacePath
        : "";
      if (activePath && val === activePath) {
        discussionWorkspaceHintEl.textContent = q.activeWorkspaceIsGit
          ? "Detected Git repository (frozen for all turns and handoff)."
          : "Detected non-Git directory (frozen for all turns and handoff).";
      } else if (!val && !activePath) {
        discussionWorkspaceHintEl.textContent =
          "Leave blank to use the active workspace directory (or enter an absolute path). Frozen for all turns and handoff.";
      } else {
        discussionWorkspaceHintEl.textContent =
          "Absolute project directory (Git repo or non-Git folder). Frozen for all turns and handoff.";
      }
    }
    if (isDiscussion) {
      initialPromptLabelEl.textContent = "Discussion topic";
      initialPromptInput.placeholder = selectedDiscussionMode === "synthesis"
        ? "What should contributors draft and the Manager synthesize?"
        : "What should the providers debate and design?";
      launchBtn.textContent = "Start Discussion";
      launchBtn.disabled = hasLinkedLedger
        ? (isNewTray && (repositoriesList().length === 0 || running))
        : Boolean(synthesisErr);
      return;
    }
    initialPromptLabelEl.textContent = isShell
      ? "Initial command (optional)"
      : "Initial prompt (optional)";
    initialPromptInput.placeholder = isShell
      ? "Optional command to run in zsh..."
      : "Optional first instruction...";
    if (isNewTray) {
      launchBtn.textContent = isShell ? "Create Tray & Start Zsh" : "Create Tray & Start Agent";
      launchBtn.disabled = repositoriesList().length === 0 || running;
    } else {
      launchBtn.textContent = isShell ? "Start Zsh Pane" : "Start Agent";
      launchBtn.disabled = false;
    }
  }

  if (discussionModeEl) {
    for (const seg of discussionModeEl.querySelectorAll("button[data-disc-mode]")) {
      seg.addEventListener("click", () => {
        selectedDiscussionMode = seg.dataset.discMode || "synthesis";
        syncNewSheetLabels();
      });
    }
  }
  if (discussionManagerEl) {
    for (const seg of discussionManagerEl.querySelectorAll("button[data-disc-manager]")) {
      seg.addEventListener("click", () => {
        selectedDiscussionManager = seg.dataset.discManager || "antigravity";
        syncNewSheetLabels();
      });
    }
  }
  if (discussionContributorsEl) {
    for (const seg of discussionContributorsEl.querySelectorAll("button[data-disc-contributor]")) {
      seg.addEventListener("click", () => {
        const wire = seg.dataset.discContributor;
        if (!wire) {
          return;
        }
        if (selectedDiscussionContributors.has(wire)) {
          selectedDiscussionContributors.delete(wire);
        } else {
          selectedDiscussionContributors.add(wire);
        }
        syncNewSheetLabels();
      });
    }
  }
  if (discussionParticipantsEl) {
    for (const seg of discussionParticipantsEl.querySelectorAll("button[data-participants]")) {
      seg.addEventListener("click", () => {
        selectedDiscussionParticipants = seg.dataset.participants || "antigravity,codex";
        for (const other of discussionParticipantsEl.querySelectorAll("button[data-participants]")) {
          other.classList.toggle("active", other === seg);
        }
        renderMobileDiscussionAutopilotControls();
      });
    }
  }
  if (discussionAutopilotInput) {
    discussionAutopilotInput.addEventListener("change", () => {
      selectedDiscussionAutopilot = Boolean(discussionAutopilotInput.checked);
      renderMobileDiscussionAutopilotControls();
    });
  }
  if (discussionWorkspaceInput) {
    discussionWorkspaceInput.addEventListener("input", syncNewSheetLabels);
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
  for (const modeBtn of trayModePickerEl.querySelectorAll("button[data-tray-mode]")) {
    modeBtn.addEventListener("click", () => {
      newSheetTrayMode = modeBtn.dataset.trayMode;
      syncNewTrayModeUi();
      if (newSheetTrayMode === "new" && repositoriesList().length > 0) {
        newTrayBranchInput.focus();
      }
    });
  }
  newTrayRepoSelect.addEventListener("change", () => {
    updateBranchPreview(newTrayRepoSelect, newTrayBranchInput, newTrayPreviewEl);
  });
  newTrayBranchInput.addEventListener("input", () => {
    updateBranchPreview(newTrayRepoSelect, newTrayBranchInput, newTrayPreviewEl);
  });
  syncNewSheetLabels();

  trayFilterInput.addEventListener("input", renderTrayList);

  launchBtn.addEventListener("click", () => {
    const initialPrompt = initialPromptInput.value.trim();
    const linkedLedgerId = pendingDispatchLedgerItem ? pendingDispatchLedgerItem.id : "";
    if (selectedProvider === "discussion") {
      if (!initialPrompt) {
        showNotice("Enter a discussion topic");
        initialPromptInput.focus();
        return;
      }
      if (linkedLedgerId) {
        if (newSheetTrayMode === "new") {
          const repositoryRoot = (newTrayRepoSelect.value || "").trim();
          const branch = (newTrayBranchInput.value || "").trim();
          if (!repositoryRoot || !branch) {
            showNotice("Select a repository and branch");
            return;
          }
          sendLedgerAction({
            action: "dispatch",
            itemId: linkedLedgerId,
            dispatchMode: "discussion",
            trayMode: "new",
            repositoryRoot,
            branch,
            initialPrompt,
            focus: true,
          });
        } else {
          const targetTrayKey = selectedTrayKey || latestStatus?.trayKey || "anonymous:1";
          sendLedgerAction({
            action: "dispatch",
            itemId: linkedLedgerId,
            dispatchMode: "discussion",
            trayMode: "existing",
            targetTrayKey,
            initialPrompt,
            focus: true,
          });
        }
        pendingDispatchLedgerItem = null;
        syncNewLedgerBanner();
      } else {
        const rawWorkspacePath = discussionWorkspaceInput?.value || "";
        const workspacePath = rawWorkspacePath.trim().length === 0 ? "" : rawWorkspacePath;
        if (selectedDiscussionMode === "synthesis") {
          const synthesisErr = validateMobileSynthesisSelection();
          if (synthesisErr) {
            syncNewSheetLabels();
            showNotice(synthesisErr);
            return;
          }
          const payload = {
            action: "create",
            topic: initialPrompt,
            workspacePath,
            mode: "synthesis",
            managerProvider: selectedDiscussionManager,
            participants: mobileOrderedContributors(),
            autopilot: Boolean(selectedDiscussionAutopilot),
          };
          if (selectedDiscussionAutopilot && selectedDiscussionImplementer) {
            payload.autopilotImplementer = selectedDiscussionImplementer;
          }
          sendDiscussionAction(payload);
        } else {
          const payload = {
            action: "create",
            topic: initialPrompt,
            workspacePath,
            mode: "iterative",
            participants: selectedDiscussionParticipants.split(",").filter(Boolean),
            autopilot: Boolean(selectedDiscussionAutopilot),
          };
          if (selectedDiscussionAutopilot && selectedDiscussionImplementer) {
            payload.autopilotImplementer = selectedDiscussionImplementer;
          }
          sendDiscussionAction(payload);
        }
      }
      initialPromptInput.value = "";
      newSheet.hidden = true;
      showNotice("Starting multi-provider discussion...");
      reportVisibility();
      return;
    }
    if (newSheetTrayMode === "new") {
      const repositoryRoot = (newTrayRepoSelect.value || "").trim();
      const branch = (newTrayBranchInput.value || "").trim();
      if (!repositoryRoot) {
        showNotice("Select a repository first");
        return;
      }
      if (!branch) {
        showNotice("Enter a branch name");
        newTrayBranchInput.focus();
        return;
      }
      if (selectedProvider === "zsh") {
        pendingLaunchBaselineIds = null;
        pendingLaunchProvider = null;
        pendingShellLaunch = {
          targetTrayKey: null,
          baselineKeys: new Set(panesList().map((p) => paneMapKey(p.trayKey, p.paneId))),
        };
      } else {
        pendingShellLaunch = null;
        pendingLaunchBaselineIds = new Set(sessionsList().map((s) => s.id));
        pendingLaunchProvider = selectedProvider;
      }
      if (linkedLedgerId) {
        sendLedgerAction({
          action: "dispatch",
          itemId: linkedLedgerId,
          dispatchMode: "single",
          provider: selectedProvider,
          trayMode: "new",
          repositoryRoot,
          branch,
          initialPrompt,
          focus: true,
        });
        pendingDispatchLedgerItem = null;
        syncNewLedgerBanner();
      } else {
        const payload = {
          action: "createTray",
          repositoryRoot,
          branch,
          provider: selectedProvider,
        };
        if (initialPrompt) {
          payload.initialPrompt = initialPrompt;
        }
        sendAgentAction(payload);
      }
      initialPromptInput.value = "";
      newTrayBranchInput.value = "";
      newSheetTrayMode = "existing";
      syncNewTrayModeUi();
      newSheet.hidden = true;
      showNotice(`Creating worktree ${branch} and starting ${selectedProvider}...`);
      reportVisibility();
      return;
    }

    const targetTrayKey = selectedTrayKey || latestStatus?.trayKey || "anonymous:1";
    const targetTray = traysList().find((t) => t.key === targetTrayKey);
    const targetTrayDisplay = targetTray ? trayShortLabel(targetTray) : targetTrayKey;
    if (selectedProvider === "zsh") {
      pendingLaunchBaselineIds = null;
      pendingLaunchProvider = null;
      pendingShellLaunch = {
        targetTrayKey,
        baselineKeys: new Set(panesList().map((p) => paneMapKey(p.trayKey, p.paneId))),
      };
      if (linkedLedgerId) {
        sendLedgerAction({
          action: "dispatch",
          itemId: linkedLedgerId,
          dispatchMode: "single",
          provider: "zsh",
          trayMode: "existing",
          targetTrayKey,
          initialPrompt,
          focus: true,
        });
        pendingDispatchLedgerItem = null;
        syncNewLedgerBanner();
      } else {
        const payload = {
          action: "launchShell",
          targetTrayKey,
        };
        if (initialPrompt) {
          payload.initialPrompt = initialPrompt;
        }
        sendAgentAction(payload);
      }
      initialPromptInput.value = "";
      newSheet.hidden = true;
      showNotice(`Starting Zsh in ${targetTrayDisplay}...`);
      reportVisibility();
      return;
    }
    pendingShellLaunch = null;
    pendingLaunchBaselineIds = new Set(sessionsList().map((s) => s.id));
    pendingLaunchProvider = selectedProvider;
    if (linkedLedgerId) {
      sendLedgerAction({
        action: "dispatch",
        itemId: linkedLedgerId,
        dispatchMode: "single",
        provider: selectedProvider,
        trayMode: "existing",
        targetTrayKey,
        initialPrompt,
        focus: true,
      });
      pendingDispatchLedgerItem = null;
      syncNewLedgerBanner();
    } else {
      const payload = {
        action: "launch",
        provider: selectedProvider,
        targetTrayKey,
      };
      if (initialPrompt) {
        payload.initialPrompt = initialPrompt;
      }
      sendAgentAction(payload);
    }
    initialPromptInput.value = "";
    newSheet.hidden = true;
    showNotice(`Starting ${selectedProvider} in ${targetTrayDisplay}...`);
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
        notifyStatusEl.textContent =
          "Push notifications are enabled for this device. Alerts pause for 5 min after activity on desktop or mobile.";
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
    claimActivePaneSize();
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
          pendingDeepLinkSession = null;
          selectSession(event.data.sessionId, false, {
            skipSaveDraft: false,
            notifyParentFocus: true,
            fromAutoInitialSelection: !hasBoundMobileDestination(),
          });
        } else {
          pendingDeepLinkSession = {
            sessionId: event.data.sessionId,
            explicitNavigationEpoch: mobileExplicitNavigationEpoch,
          };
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
      claimActivePaneSize();
      scheduleFit(120);
      maybeMarkMobileDiscussionSeen();
    } else {
      clearKeybarPress();
      cancelPendingSendGesture();
    }
    reportVisibility(true);
  });

  window.addEventListener("focus", () => {
    windowFocused = true;
    connectSocket();
    claimActivePaneSize();
    maybeMarkMobileDiscussionSeen();
    reportVisibility(true);
  });
  window.addEventListener("blur", () => {
    windowFocused = false;
    clearKeybarPress();
    cancelPendingSendGesture();
    reportVisibility(true);
  });
  window.addEventListener("pageshow", () => {
    windowFocused = document.visibilityState === "visible";
    connectSocket();
    if (document.visibilityState === "visible") {
      claimActivePaneSize();
    }
    reportVisibility(true);
  });
  window.addEventListener("pagehide", () => {
    windowFocused = false;
    clearKeybarPress();
    cancelPendingSendGesture();
    reportVisibility(true);
  });

  syncMobileInputAvailability();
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
      if (document.visibilityState === "visible") {
        fitActiveTerminal(true);
      }
    });
  }
})();
)JS";
}

}  // namespace moe::bridge
