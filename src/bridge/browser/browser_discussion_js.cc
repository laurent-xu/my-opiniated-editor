#include "src/bridge/browser/browser_assets.h"

namespace moe::bridge {

std::string browser_discussion_js() {
  return R"JS(
  function createDiscussionController({
    getActiveOverlay,
    getAgentQueue,
    sendDiscussionAction,
    sendAgentAction,
    revealLedgerItem,
    armPendingDesktopClaim,
    focusActiveTerminal,
    onPanelStateChange,
  }) {
    const panelEl = document.getElementById("discussion-panel");
    const headerTopicEl = document.getElementById("discussion-header-topic");
    const headerMetaEl = document.getElementById("discussion-header-meta");
    const headerActionsEl = document.getElementById("discussion-header-actions");
    const bannerEl = document.getElementById("discussion-status-banner");
    const bodyEl = document.getElementById("discussion-body");
    const composerNoticeEl = document.getElementById("discussion-composer-notice");
    const composerChipsEl = document.getElementById("discussion-composer-chips");
    const composerForm = document.getElementById("discussion-composer-form");
    const nudgeInput = document.getElementById("discussion-nudge-input");
    const nudgeSendBtn = document.getElementById("discussion-nudge-send");

    const createDialog = document.getElementById("discussion-create-dialog");
    const createTopicInput = document.getElementById("discussion-create-topic");
    const createWorkspaceInput = document.getElementById("discussion-create-workspace");
    const createWorkspaceHint = document.getElementById("discussion-create-workspace-hint");
    const createModeEl = document.getElementById("discussion-create-mode");
    const createModeHintEl = document.getElementById("discussion-create-mode-hint");
    const createSynthesisFieldsEl = document.getElementById("discussion-create-synthesis-fields");
    const createManagerEl = document.getElementById("discussion-create-manager");
    const createContributorsEl = document.getElementById("discussion-create-contributors");
    const createContributorsErrorEl = document.getElementById("discussion-create-contributors-error");
    const createIterativeFieldsEl = document.getElementById("discussion-create-iterative-fields");
    const createParticipantsEl = document.getElementById("discussion-create-participants");
    const createAutopilotInput = document.getElementById("discussion-create-autopilot");
    const createImplementerWrapEl = document.getElementById("discussion-create-implementer-wrap");
    const createImplementerEl = document.getElementById("discussion-create-implementer");
    const createCancelBtn = document.getElementById("discussion-create-cancel");
    const createSubmitBtn = document.getElementById("discussion-create-submit");

    const handoffDialog = document.getElementById("discussion-handoff-dialog");
    const handoffTopicEl = document.getElementById("discussion-handoff-topic");
    const handoffWorkspaceEl = document.getElementById("discussion-handoff-workspace");
    const handoffStaleEl = document.getElementById("discussion-handoff-stale");
    const handoffStaleTextEl = document.getElementById("discussion-handoff-stale-text");
    const handoffRefreshBtn = document.getElementById("discussion-handoff-refresh");
    const handoffProvidersEl = document.getElementById("discussion-handoff-providers");
    const handoffReplaceWrapEl = document.getElementById("discussion-handoff-replace-wrap");
    const handoffReplaceCheckbox = document.getElementById("discussion-handoff-replace");
    const handoffReplaceTextEl = document.getElementById("discussion-handoff-replace-text");
    const handoffPromptInput = document.getElementById("discussion-handoff-prompt");
    const handoffErrorEl = document.getElementById("discussion-handoff-error");
    const handoffCancelBtn = document.getElementById("discussion-handoff-cancel");
    const handoffSubmitBtn = document.getElementById("discussion-handoff-submit");

    const DISCUSSION_MODES = [
      {
        wire: "synthesis",
        label: "Synthesis (Default)",
        hint: "Contributors answer the initial prompt in parallel, then the Manager synthesizes one brief without back-and-forth.",
      },
      {
        wire: "iterative",
        label: "Back-and-forth",
        hint: "Two providers critique and revise each other across turns until they verify agreement.",
      },
    ];

    const PROVIDER_CHOICES = [
      { wire: "antigravity", label: "Agy" },
      { wire: "codex", label: "Codex" },
      { wire: "claude", label: "Claude" },
    ];

    const PARTICIPANT_PRESETS = [
      { key: "antigravity,codex", label: "Agy + Codex", list: ["antigravity", "codex"] },
      { key: "codex,antigravity", label: "Codex + Agy", list: ["codex", "antigravity"] },
      { key: "antigravity,claude", label: "Agy + Claude", list: ["antigravity", "claude"] },
      { key: "codex,claude", label: "Codex + Claude", list: ["codex", "claude"] },
    ];

    const CLIENT_TAB_ID = Math.random().toString(36).slice(2, 10);
    const defaultNudgeSendLabel = nudgeSendBtn ? nudgeSendBtn.textContent : "Send";
    let openId = null;
    let activeDetail = null;
    let selectedMode = "synthesis";
    let selectedManagerProvider = "antigravity";
    let selectedContributors = new Set(["antigravity", "codex"]);
    let selectedParticipantKey = PARTICIPANT_PRESETS[0].key;
    let selectedAutopilot = true;
    let selectedAutopilotImplementer = "";
    let handoffSelectedProvider = "";
    let handoffTarget = null;
    let handoffRequestCounter = 0;
    let pendingHandoffSubmission = null;
    let handoffPromptRequestCounter = 0;
    let pendingHandoffPromptLoad = null;
    let nudgeRequestCounter = 0;
    let pendingNudgeSubmission = null;
    let transcriptExpanded = false;
    let transcriptLoading = false;
    let transcriptRetryOnOpen = false;
    let transcriptLoadedTurnCount = 0;
    let transcriptRequestCounter = 0;
    let pendingTranscriptRequest = null;
    let transcriptState = {
      discussionId: null,
      totalTurns: 0,
      nextIndex: 0,
      nextProseByteOffset: 0,
      nextAuxContinuation: false,
      nextAuxByteOffset: 0,
      hasMore: false,
      turns: [],
    };
    let pendingScrollTurnNumber = null;
    let highlightedTurnNumber = null;
    let decisionsLoading = false;
    let decisionsRequestCounter = 0;
    let pendingDecisionsRequest = null;
    let decisionsPagination = {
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
    const selectedDecisionsByDiscussionId = new Map();
    let activeDecisions = new Map();
    let draftActiveForCurrentTarget = true;
    const composerNoticeByDiscussionId = new Map();
    const draftsByDiscussionId = new Map();
    const lastAckedRevisionById = new Map();
    let liveElapsedTimer = null;

    function formatElapsedDuration(startedAtMs) {
      const started = Number(startedAtMs || 0);
      if (!Number.isFinite(started) || started <= 0) {
        return "";
      }
      const totalSeconds = Math.max(0, Math.floor((Date.now() - started) / 1000));
      const minutes = Math.floor(totalSeconds / 60);
      const seconds = totalSeconds % 60;
      if (minutes <= 0) {
        return `${seconds}s`;
      }
      return `${minutes}m ${String(seconds).padStart(2, "0")}s`;
    }

    function stopLiveElapsedTimer() {
      if (liveElapsedTimer !== null) {
        clearInterval(liveElapsedTimer);
        liveElapsedTimer = null;
      }
    }

    function earliestActiveTurnStartMs(detail) {
      if (!detail) {
        return 0;
      }
      let best = Number(detail.activeTurnStartedAtMs || 0);
      if (!Number.isFinite(best) || best < 0) {
        best = 0;
      }
      if (Array.isArray(detail.activeTurns)) {
        for (const t of detail.activeTurns) {
          const v = Number(t?.startedAtMs || 0);
          if (Number.isFinite(v) && v > 0 && (best === 0 || v < best)) {
            best = v;
          }
        }
      }
      return best;
    }

    function syncLiveElapsedTimer() {
      const shouldRun = isOpen() && activeDetail && activeDetail.id === openId &&
        activeDetail.state === "working" && earliestActiveTurnStartMs(activeDetail) > 0;
      if (!shouldRun) {
        stopLiveElapsedTimer();
        return;
      }
      if (liveElapsedTimer === null) {
        liveElapsedTimer = setInterval(() => {
          if (!isOpen() || !activeDetail || activeDetail.id !== openId ||
              activeDetail.state !== "working") {
            stopLiveElapsedTimer();
            return;
          }
          renderBanner();
        }, 1000);
      }
    }

    function resetDecisionsPagination(discussionId, summaryRevision = 0) {
      decisionsPagination = {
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

    function recordDecisionPreviewBaseline(dec) {
      if (!dec || !dec.id || decisionsPagination.previewBaselineById.has(dec.id)) {
        return;
      }
      const hasPreviewTotal = dec.totalOptions !== undefined && dec.totalOptions !== null &&
        Number.isInteger(Number(dec.totalOptions)) && Number(dec.totalOptions) >= 0;
      const previewTotal = hasPreviewTotal
        ? Number(dec.totalOptions)
        : ((!dec.optionsTruncated && !dec.optionsElided && Array.isArray(dec.options))
            ? dec.options.length
            : null);
      decisionsPagination.previewBaselineById.set(dec.id, {
        knownTotalOptions: previewTotal,
        exactQuestion: !dec.textTruncated && typeof dec.question === "string" ? dec.question : null,
        exactRecommendation: !dec.textTruncated && typeof dec.recommendation === "string"
          ? dec.recommendation
          : null,
      });
    }

    const MAX_HANDOFF_PROMPT_BYTES = 120 * 1024;
    const utf8Encoder = new TextEncoder();
    function utf8ByteLength(value) {
      return utf8Encoder.encode(String(value || "")).length;
    }

    function mergeDecisionOptions(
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

    function rebuildPaginatedDecisions(previewDecisions) {
      const out = [];
      const seen = new Set();
      const orderedEntries = Array.from(decisionsPagination.orderByIndex.entries()).sort(
        (a, b) => a[0] - b[0],
      );
      for (const [, decId] of orderedEntries) {
        const full = decisionsPagination.fullById.get(decId);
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
        out.push(decisionsPagination.fullById.get(dec.id) || dec);
      }
      return out;
    }

    function computeDecisionsCursor(totalDecisions) {
      const total = Math.max(0, Number(totalDecisions || 0));
      if (decisionsPagination.nextOptionIndex > 0 || decisionsPagination.nextField ||
          decisionsPagination.nextByteOffset > 0) {
        return {
          fromIndex: decisionsPagination.nextIndex,
          fromOptionIndex: decisionsPagination.nextOptionIndex,
          fromField: decisionsPagination.nextField || "",
          fromByteOffset: decisionsPagination.nextByteOffset || 0,
          hasMore: true,
        };
      }
      let firstUncovered = 0;
      while (firstUncovered < total && decisionsPagination.coveredIndices.has(firstUncovered)) {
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

    function reconcileSelectedDecisionOption(selectedDecisions, id, entry, matched) {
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

    function decisionsMapFor(discussionId) {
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

    function renderComposerNoticeFor(discussionId) {
      if (!composerNoticeEl) {
        return;
      }
      const text = (discussionId && composerNoticeByDiscussionId.get(discussionId)) || "";
      if (!text) {
        composerNoticeEl.textContent = "";
        composerNoticeEl.hidden = true;
      } else {
        composerNoticeEl.textContent = text;
        composerNoticeEl.hidden = false;
      }
    }

    function setComposerNotice(text, targetDiscussionId = openId) {
      if (targetDiscussionId) {
        if (text) {
          composerNoticeByDiscussionId.set(targetDiscussionId, text);
        } else {
          composerNoticeByDiscussionId.delete(targetDiscussionId);
        }
      }
      if (targetDiscussionId === openId) {
        renderComposerNoticeFor(openId);
      }
    }

    function setHandoffError(text) {
      if (!handoffErrorEl) {
        return;
      }
      if (!text) {
        handoffErrorEl.textContent = "";
        handoffErrorEl.hidden = true;
      } else {
        handoffErrorEl.textContent = text;
        handoffErrorEl.hidden = false;
      }
    }

    function composeNudgePayload(freeText, decisionMap) {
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

    function isDetailHandoffEligible(detail) {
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

    function isDialogOpen() {
      return Boolean((createDialog && createDialog.open) || (handoffDialog && handoffDialog.open));
    }

    function isOpen() {
      return openId !== null && getActiveOverlay() === "none";
    }

    function openDiscussionId() {
      return openId;
    }

    function focusInPanel() {
      const active = document.activeElement;
      return active !== null && panelEl !== null && !panelEl.hidden && panelEl.contains(active);
    }

    function resetTranscript(discussionId) {
      transcriptExpanded = false;
      transcriptLoading = false;
      transcriptRetryOnOpen = false;
      transcriptLoadedTurnCount = 0;
      pendingTranscriptRequest = null;
      pendingScrollTurnNumber = null;
      highlightedTurnNumber = null;
      transcriptState = {
        discussionId: discussionId || null,
        totalTurns: 0,
        nextIndex: 0,
        nextProseByteOffset: 0,
        nextAuxContinuation: false,
        nextAuxByteOffset: 0,
        hasMore: false,
        turns: [],
      };
    }

    function saveCurrentDraft() {
      if (!openId) {
        return;
      }
      const hasText = Boolean(nudgeInput && nudgeInput.value);
      const hasDecisions = activeDecisions.size > 0;
      if (!draftActiveForCurrentTarget && !hasText && !hasDecisions) {
        return;
      }
      if (hasText || hasDecisions) {
        draftActiveForCurrentTarget = true;
      }
      if (nudgeInput) {
        if (nudgeInput.value) {
          draftsByDiscussionId.set(openId, nudgeInput.value);
        } else if (draftActiveForCurrentTarget) {
          draftsByDiscussionId.delete(openId);
        }
      }
      if (activeDecisions.size > 0) {
        selectedDecisionsByDiscussionId.set(openId, new Map(activeDecisions));
      } else if (draftActiveForCurrentTarget) {
        selectedDecisionsByDiscussionId.delete(openId);
      }
    }

    function restoreDraftFor(discussionId) {
      draftActiveForCurrentTarget = true;
      if (nudgeInput) {
        nudgeInput.value = (discussionId && draftsByDiscussionId.get(discussionId)) || "";
      }
      const parked = discussionId ? selectedDecisionsByDiscussionId.get(discussionId) : null;
      activeDecisions = parked ? new Map(parked) : new Map();
    }

    function deactivateCurrentDraftAndBlur() {
      // R10-H1: External/server-driven switches must never auto-activate a parked draft or leave
      // focus on the composer textarea where an in-flight Enter could submit an unintended nudge.
      draftActiveForCurrentTarget = false;
      activeDecisions = new Map();
      if (nudgeInput) {
        if (document.activeElement === nudgeInput && typeof nudgeInput.blur === "function") {
          nudgeInput.blur();
        }
        nudgeInput.value = "";
      }
    }

    function moveFocusIntoPanel() {
      if (!panelEl || panelEl.hidden || isDialogOpen() || focusInPanel()) {
        return;
      }
      if (document.activeElement && typeof document.activeElement.blur === "function" &&
          document.activeElement !== document.body) {
        document.activeElement.blur();
      }
      if (typeof panelEl.focus === "function") {
        try {
          panelEl.focus({ preventScroll: true });
        } catch (_) {
          panelEl.focus();
        }
      }
    }

    function syncPanelVisibility() {
      if (!panelEl) {
        return;
      }
      const visible = openId !== null && getActiveOverlay() === "none";
      const wasHidden = panelEl.hidden;
      panelEl.hidden = !visible;
      panelEl.setAttribute("aria-hidden", String(!visible));
      if (wasHidden && visible) {
        moveFocusIntoPanel();
        maybeMarkSeen();
      }
      if (wasHidden !== panelEl.hidden && typeof onPanelStateChange === "function") {
        onPanelStateChange(visible);
      }
    }

    function maybeMarkSeen() {
      if (!activeDetail || !openId || activeDetail.id !== openId) {
        return;
      }
      if (getActiveOverlay() !== "none" || !panelEl || panelEl.hidden) {
        return;
      }
      if (document.visibilityState !== "visible" || !document.hasFocus()) {
        return;
      }
      if (activeDetail.state !== "unread") {
        return;
      }
      const rev = Number(activeDetail.summaryRevision || 0);
      if (!Number.isFinite(rev) || rev <= 0) {
        return;
      }
      const lastAcked = Number(lastAckedRevisionById.get(activeDetail.id) || 0);
      if (rev <= lastAcked) {
        return;
      }
      const sent = sendDiscussionAction({
        action: "markSeen",
        discussionId: activeDetail.id,
        summaryRevision: rev,
      });
      if (sent === true) {
        lastAckedRevisionById.set(activeDetail.id, rev);
      }
    }

    function requestDecisionsPage(
      fromIndex,
      fromOptionIndex = 0,
      fromField = "",
      fromByteOffset = 0,
    ) {
      if (!openId || decisionsLoading) {
        return;
      }
      const requestId = `ddc-${CLIENT_TAB_ID}-${++decisionsRequestCounter}`;
      pendingDecisionsRequest = {
        requestId,
        discussionId: openId,
        summaryRevision: Number(activeDetail?.summaryRevision || 0),
        fromIndex,
        fromOptionIndex,
        fromField: String(fromField || ""),
        fromByteOffset: Number(fromByteOffset || 0),
      };
      decisionsLoading = true;
      renderBody();
      const actionPayload = {
        action: "loadDecisions",
        discussionId: openId,
        summaryRevision: pendingDecisionsRequest.summaryRevision,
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
        decisionsLoading = false;
        pendingDecisionsRequest = null;
        renderBody();
      }
    }

    function requestTranscriptPage(
      fromIndex,
      fromProseByteOffset = 0,
      fromAuxContinuation = false,
      fromAuxByteOffset = 0,
    ) {
      if (!openId || transcriptLoading) {
        return;
      }
      const requestId = `dtr-${CLIENT_TAB_ID}-${++transcriptRequestCounter}`;
      pendingTranscriptRequest = {
        requestId,
        discussionId: openId,
        fromIndex,
        fromProseByteOffset,
        fromAuxContinuation: Boolean(fromAuxContinuation),
        fromAuxByteOffset: Number(fromAuxByteOffset || 0),
      };
      transcriptLoading = true;
      transcriptRetryOnOpen = false;
      renderBody();
      const actionPayload = {
        action: "loadTranscript",
        discussionId: openId,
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
        transcriptLoading = false;
        transcriptRetryOnOpen = true;
        pendingTranscriptRequest = null;
        renderBody();
      }
    }

    function jumpToTurn(turnNumber) {
      if (!openId || !Number.isInteger(turnNumber) || turnNumber <= 0) {
        return;
      }
      transcriptExpanded = true;
      pendingScrollTurnNumber = turnNumber;
      highlightedTurnNumber = turnNumber;
      const loaded = transcriptState.discussionId === openId &&
        transcriptState.turns.some((t) => Number(t.turnNumber) === turnNumber);
      if (loaded) {
        renderBody();
        scrollToTurnElement(turnNumber);
        return;
      }
      const sameDisc = transcriptState.discussionId === openId;
      requestTranscriptPage(
        sameDisc ? transcriptState.nextIndex : 0,
        sameDisc ? transcriptState.nextProseByteOffset : 0,
        sameDisc ? transcriptState.nextAuxContinuation : false,
        sameDisc ? transcriptState.nextAuxByteOffset : 0,
      );
    }

    function scrollToTurnElement(turnNumber) {
      if (!bodyEl) {
        return;
      }
      requestAnimationFrame(() => {
        const el = bodyEl.querySelector(`[data-turn-number="${turnNumber}"]`);
        if (el) {
          el.scrollIntoView({ behavior: "smooth", block: "center" });
        }
      });
    }

    function resolutionBadgeClass(status) {
      if (status === "verified") {
        return "disc-res-verified";
      }
      if (status === "synthesized") {
        return "disc-res-synthesized";
      }
      if (status === "recommendationWithDissent" || status === "operationalFailure") {
        return "disc-res-controversial";
      }
      if (status === "unverifiedPending" || status === "needsUserDecision" || status === "interrupted") {
        return "disc-res-pending";
      }
      return "disc-res-working";
    }

    function reviewCheckpointBadgeClass(status) {
      if (status === "verified") {
        return "disc-res-verified";
      }
      if (status === "failed" || status === "needsUserAction" || status === "stale") {
        return "disc-res-controversial";
      }
      if (status === "reviewing") {
        return "disc-res-working";
      }
      return "disc-res-pending";
    }

    function shortCommitSha(sha) {
      const s = String(sha || "").trim();
      return s.length > 8 ? s.slice(0, 8) : s;
    }

    function renderComposerChips() {
      if (!composerChipsEl) {
        return;
      }
      composerChipsEl.replaceChildren();
      const selectedDecisions = activeDecisions;
      if (selectedDecisions.size === 0) {
        composerChipsEl.hidden = true;
        return;
      }
      composerChipsEl.hidden = false;
      const label = document.createElement("span");
      label.className = "disc-composer-chips-label";
      label.textContent = "Answering:";
      composerChipsEl.append(label);
      for (const [decId, entry] of selectedDecisions.entries()) {
        const chip = document.createElement("button");
        chip.type = "button";
        chip.className = "disc-decision-chip";
        const chosenLabel = entry && entry.label ? entry.label : "";
        chip.textContent = chosenLabel ? `${decId}: ${chosenLabel} \u00d7` : `${decId} \u00d7`;
        chip.title = "Click to remove decision answer";
        chip.addEventListener("click", () => {
          draftActiveForCurrentTarget = true;
          activeDecisions.delete(decId);
          saveCurrentDraft();
          renderComposerChips();
          renderBody();
        });
        composerChipsEl.append(chip);
      }
    }

    function renderHeader() {
      if (!headerTopicEl || !headerMetaEl || !headerActionsEl) {
        return;
      }
      headerMetaEl.replaceChildren();
      headerActionsEl.replaceChildren();
      if (!activeDetail) {
        headerTopicEl.textContent = openId ? `Loading ${openId}...` : "Discussion";
        const closeBtn = document.createElement("button");
        closeBtn.type = "button";
        closeBtn.className = "disc-action-btn";
        closeBtn.textContent = "\u00d7";
        closeBtn.title = "Close discussion (Esc)";
        closeBtn.addEventListener("click", closePanel);
        headerActionsEl.append(closeBtn);
        return;
      }

      headerTopicEl.textContent = activeDetail.topic || activeDetail.id;

      const makePill = (text, extraClass = "") => {
        const span = document.createElement("span");
        span.className = extraClass ? `disc-pill ${extraClass}` : "disc-pill";
        span.textContent = text;
        return span;
      };

      headerMetaEl.append(
        makePill(activeDetail.stateLabel || activeDetail.state, `disc-state-${activeDetail.state}`),
      );
      if (activeDetail.resolutionLabel) {
        headerMetaEl.append(
          makePill(
            activeDetail.resolutionLabel,
            resolutionBadgeClass(activeDetail.resolutionStatus),
          ),
        );
      }
      if (Number.isInteger(activeDetail.priorityRank) && activeDetail.priorityRank > 0) {
        headerMetaEl.append(makePill(`P${activeDetail.priorityRank}`, "disc-pill-priority"));
      }
      const participants = Array.isArray(activeDetail.participants)
        ? activeDetail.participants.map((p) => p.label || p.wire).join(" + ")
        : "";
      if (activeDetail.mode === "synthesis") {
        headerMetaEl.append(makePill(activeDetail.modeLabel || "Synthesis", "disc-pill-mode"));
        const managerLabel = activeDetail.managerProviderLabel || activeDetail.managerProvider;
        if (managerLabel) {
          headerMetaEl.append(makePill(`Manager: ${managerLabel}`));
        }
        if (participants) {
          headerMetaEl.append(makePill(`Contributors: ${participants}`));
        }
      } else if (participants) {
        headerMetaEl.append(makePill(participants));
      }
      headerMetaEl.append(
        makePill(
          `Burst ${activeDetail.burstNumber || 1} \u00b7 ${activeDetail.turnCount || 0} turns`,
        ),
      );
      if (activeDetail.workspacePath) {
        const ws = makePill(
          `${activeDetail.workspacePath} (${activeDetail.isGitRepository ? "Git" : "Non-Git"})`,
          "disc-pill-workspace",
        );
        ws.title = activeDetail.workspacePath;
        headerMetaEl.append(ws);
      }
      if (activeDetail.ledgerItemId) {
        const ledgerBtn = document.createElement("button");
        ledgerBtn.type = "button";
        ledgerBtn.className = "disc-link-pill";
        ledgerBtn.textContent = `Ledger ${activeDetail.ledgerItemId}`;
        ledgerBtn.addEventListener("click", () => revealLedgerItem(activeDetail.ledgerItemId));
        headerMetaEl.append(ledgerBtn);
      }
      if (activeDetail.boundImplementerSessionId) {
        const implBtn = document.createElement("button");
        implBtn.type = "button";
        implBtn.className = "disc-link-pill disc-link-impl";
        const provLabel = activeDetail.boundImplementerProviderLabel ||
          activeDetail.boundImplementerProvider || "Implementer";
        implBtn.textContent = `Jump to ${provLabel} (${activeDetail.boundImplementerSessionId})`;
        implBtn.addEventListener("click", () => {
          armPendingDesktopClaim();
          sendDiscussionAction({ action: "close", discussionId: activeDetail.id });
          sendAgentAction({ action: "focus", sessionId: activeDetail.boundImplementerSessionId });
          openId = null;
          syncPanelVisibility();
          focusActiveTerminal();
        });
        headerMetaEl.append(implBtn);
      }

      const addBtn = (label, title, onClick, extraClass = "", disabled = false) => {
        const btn = document.createElement("button");
        btn.type = "button";
        btn.className = extraClass ? `disc-action-btn ${extraClass}` : "disc-action-btn";
        btn.textContent = label;
        btn.title = title;
        btn.disabled = Boolean(disabled);
        btn.addEventListener("click", onClick);
        headerActionsEl.append(btn);
      };

      if (activeDetail.paused) {
        addBtn("Resume", "Resume discussion burst", () => {
          sendDiscussionAction({ action: "resume", discussionId: activeDetail.id });
        }, "disc-action-primary");
      } else if (activeDetail.burstInProgress || activeDetail.state === "working") {
        addBtn("Pause", "Pause after current turn", () => {
          sendDiscussionAction({ action: "pause", discussionId: activeDetail.id });
        });
      }
      if (activeDetail.state === "working") {
        addBtn("Cancel", "Cancel running turn", () => {
          sendDiscussionAction({ action: "cancel", discussionId: activeDetail.id });
        }, "disc-action-danger");
      }
      if (activeDetail.state === "action" ||
          activeDetail.resolutionStatus === "interrupted" ||
          activeDetail.resolutionStatus === "operationalFailure") {
        addBtn("Retry", "Retry failed or interrupted turn", () => {
          sendDiscussionAction({ action: "retry", discussionId: activeDetail.id });
        });
      }
      if (activeDetail.state !== "archived") {
        const autopilotOn = Boolean(activeDetail.autopilotEnabled);
        const autopilotImplLabel = activeDetail.autopilotEffectiveImplementerProviderLabel ||
          activeDetail.autopilotEffectiveImplementerProvider ||
          activeDetail.managerProviderLabel || "default";
        addBtn(
          autopilotOn ? "Autopilot: ON" : "Autopilot: OFF",
          autopilotOn
            ? `Autopilot ON (implementer: ${autopilotImplLabel}) — click to turn OFF`
            : "Autopilot OFF — click to auto-implement uncontested briefs and auto-review diffs",
          () => {
            sendDiscussionAction({
              action: "setAutopilot",
              discussionId: activeDetail.id,
              autopilot: !autopilotOn,
            });
          },
          autopilotOn ? "disc-autopilot-on" : "disc-autopilot-off",
        );
        if (activeDetail.boundImplementerSessionId && activeDetail.isGitRepository) {
          const canReview = Boolean(activeDetail.canReviewDiff);
          addBtn(
            "Review diff",
            canReview
              ? "Capture current git diff and run reviewer pass"
              : "Coding diff review unavailable while a turn or review pass is running",
            () => {
              if (activeDetail.canReviewDiff) {
                sendDiscussionAction({ action: "reviewDiff", discussionId: activeDetail.id });
              }
            },
            "disc-review-diff-btn",
            !canReview,
          );
        }
        const canHandoff = isDetailHandoffEligible(activeDetail);
        const handoffTitle = canHandoff
          ? "Preview and edit prompt, then launch implementer"
          : (activeDetail.handoffIneligibleReason || "Discussion must settle before handoff");
        addBtn("Hand off", handoffTitle, () => {
          if (isDetailHandoffEligible(activeDetail)) {
            openHandoffDialog(activeDetail);
          }
        }, "disc-action-primary", !canHandoff);
        addBtn("Archive", "Archive discussion", () => {
          sendDiscussionAction({ action: "archive", discussionId: activeDetail.id });
        });
      } else {
        addBtn("Reopen", "Reopen archived discussion", () => {
          sendDiscussionAction({ action: "reopen", discussionId: activeDetail.id });
        }, "disc-action-primary");
      }
      addBtn("\u00d7", "Close discussion panel (Esc)", closePanel);
    }

    function renderBanner() {
      if (!bannerEl) {
        return;
      }
      bannerEl.replaceChildren();
      if (!activeDetail) {
        stopLiveElapsedTimer();
        bannerEl.hidden = true;
        return;
      }
      const messages = [];
      let tone = "info";
      const isWorking = activeDetail.state === "working";
      if (isWorking) {
        const activeTurns = Array.isArray(activeDetail.activeTurns) ? activeDetail.activeTurns : [];
        const elapsed = formatElapsedDuration(earliestActiveTurnStartMs(activeDetail));
        const stepCount = Number(activeDetail.liveStepCount || 0);
        const parts = [];
        if (activeTurns.length > 1) {
          const labels = activeTurns.map((turn) => {
            const name = turn.providerLabel || turn.provider || "Agent";
            return turn.role ? `${name} (${turn.role})` : name;
          });
          parts.push(`Running in parallel: ${labels.join(", ")}`);
        } else {
          const single = activeTurns.length === 1 ? activeTurns[0] : null;
          const provLabel = (single && (single.providerLabel || single.provider)) ||
            activeDetail.activeTurnProviderLabel ||
            activeDetail.activeTurnProvider || "Agent";
          const roleVal = (single && single.role) || activeDetail.activeTurnRole || "";
          const role = roleVal ? ` (${roleVal})` : "";
          parts.push(`Running turn: ${provLabel}${role}`);
        }
        if (elapsed) {
          parts.push(elapsed);
        }
        if (stepCount > 0) {
          parts.push(`${stepCount} ${stepCount === 1 ? "step" : "steps"}`);
        }
        messages.push(parts.join(" \u00b7 "));
        tone = "working";
      }
      if (activeDetail.paused) {
        messages.push("Paused — click Resume or send a nudge to continue.");
        tone = "warn";
      }
      if (activeDetail.needsActionReason) {
        messages.push(activeDetail.needsActionReason);
        tone = "alert";
      }
      if (activeDetail.statusDetail) {
        messages.push(activeDetail.statusDetail);
      }
      if (activeDetail.autopilotEnabled && !activeDetail.paused && !isWorking) {
        if (!activeDetail.boundImplementerSessionId &&
            (activeDetail.resolutionStatus === "recommendationWithDissent" ||
             activeDetail.resolutionStatus === "needsUserDecision" ||
             activeDetail.resolutionStatus === "unverifiedPending")) {
          messages.push(
            "Autopilot paused: resolve contention or open decisions to auto-implement.",
          );
          if (tone === "info") {
            tone = "warn";
          }
        } else if (activeDetail.activeReviewCheckpoint &&
                   activeDetail.activeReviewCheckpoint.status === "findingsReady") {
          if (Number(activeDetail.activeReviewCheckpoint.passNumber || 0) >= 4) {
            messages.push("Autopilot reached 4-pass review cap — review findings manually.");
            if (tone === "info") {
              tone = "warn";
            }
          } else if (activeDetail.resolutionStatus === "recommendationWithDissent") {
            messages.push("Autopilot paused on controversial review finding — arbitrate or nudge.");
            if (tone === "info") {
              tone = "warn";
            }
          }
        }
      }
      if (activeDetail.summaryTruncated) {
        messages.push("Summary compacted for transport; open transcript for full detail");
      }
      const hasDiag = Boolean(activeDetail.lastFailureDiagnostics);
      const liveActivity = isWorking && typeof activeDetail.liveActivity === "string"
        ? activeDetail.liveActivity.trim()
        : "";
      const liveRecent = isWorking && Array.isArray(activeDetail.liveRecentActivities)
        ? activeDetail.liveRecentActivities.filter((entry) => typeof entry === "string" && entry.trim().length > 0)
        : [];
      syncLiveElapsedTimer();
      if (messages.length === 0 && !hasDiag && !liveActivity) {
        bannerEl.hidden = true;
        return;
      }
      bannerEl.hidden = false;
      bannerEl.className = `disc-banner disc-banner-${tone}`;
      if (messages.length > 0) {
        const line = document.createElement("div");
        line.className = "disc-banner-text";
        if (isWorking && tone === "working") {
          const dot = document.createElement("span");
          dot.className = "disc-live-dot";
          dot.setAttribute("aria-hidden", "true");
          line.append(dot);
        }
        const textSpan = document.createElement("span");
        textSpan.textContent = messages.join(" \u00b7 ");
        line.append(textSpan);
        bannerEl.append(line);
      }
      if (liveActivity) {
        const act = document.createElement("div");
        act.className = "disc-live-activity";
        act.textContent = `\u25b8 ${liveActivity}`;
        act.title = liveActivity;
        bannerEl.append(act);
      }
      if (liveRecent.length > 1) {
        const trail = document.createElement("div");
        trail.className = "disc-live-trail";
        const previous = liveRecent.slice(0, -1).slice(-4);
        for (const item of previous) {
          const row = document.createElement("div");
          row.className = "disc-live-trail-item";
          row.textContent = `\u00b7 ${item}`;
          row.title = item;
          trail.append(row);
        }
        bannerEl.append(trail);
      }
      if (hasDiag) {
        const details = document.createElement("details");
        details.className = "disc-diag-details";
        const summary = document.createElement("summary");
        summary.textContent = "Diagnostics";
        const pre = document.createElement("pre");
        pre.textContent = activeDetail.lastFailureDiagnostics;
        details.append(summary, pre);
        bannerEl.append(details);
      }
    }

    function renderBody() {
      if (!bodyEl) {
        return;
      }
      bodyEl.replaceChildren();
      if (!activeDetail) {
        const empty = document.createElement("div");
        empty.className = "disc-empty";
        empty.textContent = "Loading discussion summary...";
        bodyEl.append(empty);
        return;
      }

      // 1. Executive Brief
      const briefCard = document.createElement("section");
      briefCard.className = "disc-section";
      briefCard.setAttribute("aria-label", "Executive brief");
      const briefHeading = document.createElement("h3");
      briefHeading.className = "disc-section-title";
      briefHeading.textContent = "Executive Brief";
      briefCard.append(briefHeading);

      const briefText = document.createElement("div");
      briefText.className = "disc-brief-body";
      briefText.textContent = activeDetail.currentBrief ||
        (activeDetail.state === "working"
          ? "First proposal is being generated..."
          : "No brief produced yet.");
      briefCard.append(briefText);

      const assumptions = Array.isArray(activeDetail.workingAssumptions)
        ? activeDetail.workingAssumptions
        : [];
      if (assumptions.length > 0) {
        const sub = document.createElement("div");
        sub.className = "disc-subhead";
        sub.textContent = "Working Assumptions";
        const ul = document.createElement("ul");
        ul.className = "disc-list";
        for (const item of assumptions) {
          const li = document.createElement("li");
          li.textContent = item;
          ul.append(li);
        }
        briefCard.append(sub, ul);
      }

      const refs = Array.isArray(activeDetail.currentRefs) ? activeDetail.currentRefs : [];
      if (refs.length > 0) {
        const sub = document.createElement("div");
        sub.className = "disc-subhead";
        sub.textContent = "Key References";
        const refRow = document.createElement("div");
        refRow.className = "disc-ref-chips";
        for (const ref of refs) {
          const chip = document.createElement("code");
          chip.className = "disc-ref-chip";
          chip.textContent = ref;
          refRow.append(chip);
        }
        briefCard.append(sub, refRow);
      }
      bodyEl.append(briefCard);

      // 1b. Coding Review Checkpoint (Slice 3)
      if (activeDetail.activeReviewCheckpoint) {
        const chk = activeDetail.activeReviewCheckpoint;
        const revSection = document.createElement("section");
        revSection.className = "disc-section disc-review-section";
        revSection.setAttribute("aria-label", "Coding review checkpoint");

        const revHead = document.createElement("div");
        revHead.className = "disc-review-head";
        const revTitle = document.createElement("h3");
        revTitle.className = "disc-section-title";
        revTitle.textContent =
          `Coding Review Checkpoint \u00b7 ${chk.id || "chk"} \u00b7 Pass ${chk.passNumber || 1} (${chk.burstTurnsCompleted || 0}/6)`;
        const revStatus = document.createElement("span");
        revStatus.className = `disc-pill ${reviewCheckpointBadgeClass(chk.status)}`;
        revStatus.textContent = chk.statusLabel || chk.status || "Review";
        revHead.append(revTitle, revStatus);
        revSection.append(revHead);

        const revMeta = document.createElement("div");
        revMeta.className = "disc-review-meta";
        const reviewerPill = document.createElement("span");
        reviewerPill.className = "disc-pill";
        reviewerPill.textContent = `Reviewer: ${chk.reviewerProviderLabel || chk.reviewerProvider || ""}`;
        const implPill = document.createElement("span");
        implPill.className = "disc-pill";
        implPill.textContent =
          `Implementer: ${chk.implementerProviderLabel || chk.implementerProvider || ""} (${chk.implementerSessionId || ""})`;
        revMeta.append(reviewerPill, implPill);
        if (chk.baseCommit || chk.headCommit) {
          const shaPill = document.createElement("span");
          shaPill.className = "disc-pill";
          shaPill.textContent =
            `${shortCommitSha(chk.baseCommit || "base")}..${shortCommitSha(chk.headCommit || "HEAD")}`;
          revMeta.append(shaPill);
        }
        revSection.append(revMeta);

        if (chk.snapshotIncomplete) {
          const incWarn = document.createElement("div");
          incWarn.className = "disc-review-warning";
          const reasons = Array.isArray(chk.incompleteReasons) && chk.incompleteReasons.length > 0
            ? chk.incompleteReasons.join("; ")
            : "Snapshot was truncated or omitted files";
          incWarn.textContent = `Incomplete snapshot (cannot mark Verified): ${reasons}`;
          revSection.append(incWarn);
        }
        if (chk.statusNotice) {
          const noticeBox = document.createElement("div");
          noticeBox.className = chk.status === "stale" || chk.status === "failed"
            ? "disc-review-warning"
            : "disc-review-notice";
          noticeBox.textContent = chk.statusNotice;
          revSection.append(noticeBox);
        }

        if (chk.reviewerSummary) {
          const sumEl = document.createElement("div");
          sumEl.className = "disc-brief-body";
          sumEl.textContent = chk.reviewerSummary;
          revSection.append(sumEl);
        }
        const chkRefs = Array.isArray(chk.reviewerRefs) ? chk.reviewerRefs : [];
        if (chkRefs.length > 0) {
          const refRow = document.createElement("div");
          refRow.className = "disc-ref-chips";
          for (const ref of chkRefs) {
            const chip = document.createElement("code");
            chip.className = "disc-ref-chip";
            chip.textContent = ref;
            refRow.append(chip);
          }
          revSection.append(refRow);
        }

        const findings = Array.isArray(chk.findings) ? chk.findings : [];
        if (findings.length > 0) {
          const fList = document.createElement("div");
          fList.className = "disc-points-list";
          for (const f of findings) {
            const consensus = f.consensus || "pending";
            const card = document.createElement("article");
            card.className = `disc-point disc-review-finding disc-consensus-${consensus}`;

            const top = document.createElement("div");
            top.className = "disc-point-top";
            const titleWrap = document.createElement("div");
            titleWrap.className = "disc-point-title-wrap";
            const cBadge = document.createElement("span");
            cBadge.className = `disc-consensus-badge disc-consensus-badge-${consensus}`;
            cBadge.textContent = f.consensusLabel || consensus;
            const titleEl = document.createElement("span");
            titleEl.className = "disc-point-title";
            titleEl.textContent = f.title || f.findingId;
            titleWrap.append(cBadge, titleEl);

            const idEl = document.createElement("span");
            idEl.className = "disc-point-id";
            idEl.textContent = `${f.findingId}@r${f.resolutionRevision || 1}`;
            top.append(titleWrap, idEl);
            card.append(top);

            if (f.proposedResolution) {
              const prop = document.createElement("div");
              prop.className = "disc-point-rec";
              prop.textContent = `Proposed fix: ${f.proposedResolution}`;
              card.append(prop);
            }
            const fRefs = Array.isArray(f.refs) ? f.refs : [];
            if (fRefs.length > 0) {
              const refRow = document.createElement("div");
              refRow.className = "disc-ref-chips";
              for (const ref of fRefs) {
                const chip = document.createElement("code");
                chip.className = "disc-ref-chip";
                chip.textContent = ref;
                refRow.append(chip);
              }
              card.append(refRow);
            }
            const fStances = Array.isArray(f.stances) ? f.stances : [];
            if (fStances.length > 0) {
              const stanceList = document.createElement("div");
              stanceList.className = "disc-stances-list";
              for (const st of fStances) {
                const row = document.createElement("div");
                row.className = `disc-stance-row disc-stance-${st.stance || "support"}`;
                const prov = document.createElement("span");
                prov.className = "disc-stance-provider";
                prov.textContent = st.providerLabel || st.provider;
                const badge = document.createElement("span");
                badge.className = `disc-stance-badge disc-stance-badge-${st.stance || "support"}`;
                badge.textContent = st.stanceLabel || st.stance;
                const rationale = document.createElement("span");
                rationale.className = "disc-stance-rationale";
                rationale.textContent = st.rationale || "";
                row.append(prov, badge, rationale);
                if (Number.isInteger(st.passNumber) && st.passNumber > 0) {
                  const passTag = document.createElement("span");
                  passTag.className = "disc-mini-badge";
                  passTag.textContent = `Pass ${st.passNumber}`;
                  row.append(passTag);
                }
                stanceList.append(row);
              }
              card.append(stanceList);
            }
            const fPending = Array.isArray(f.pendingProviders) ? f.pendingProviders : [];
            if (fPending.length > 0) {
              const pend = document.createElement("div");
              pend.className = "disc-pending-line";
              pend.textContent =
                `Pending stance from: ${fPending.map((p) => p.label || p.wire).join(", ")}`;
              card.append(pend);
            }
            fList.append(card);
          }
          revSection.append(fList);
        }

        const replies = Array.isArray(chk.implementerReplies) ? chk.implementerReplies : [];
        if (replies.length > 0) {
          const sub = document.createElement("div");
          sub.className = "disc-subhead";
          sub.textContent = `Implementer Replies (${replies.length})`;
          revSection.append(sub);
          for (const rep of replies) {
            const row = document.createElement("div");
            row.className = "disc-nudge-item";
            const meta = document.createElement("div");
            meta.className = "disc-nudge-meta";
            meta.textContent = `Pass ${rep.passNumber || 1} \u00b7 ${rep.kind || "reply"}`;
            const msg = document.createElement("div");
            msg.className = "disc-nudge-msg";
            msg.textContent = rep.summary || "";
            row.append(meta, msg);
            if (Array.isArray(rep.testsRun) && rep.testsRun.length > 0) {
              const tests = document.createElement("div");
              tests.className = "disc-muted";
              tests.textContent = `Tests: ${rep.testsRun.join("; ")}`;
              row.append(tests);
            }
            revSection.append(row);
          }
        }

        const actionRow = document.createElement("div");
        actionRow.className = "disc-review-actions";
        if (chk.canSendToImplementer) {
          const sendBtn = document.createElement("button");
          sendBtn.type = "button";
          sendBtn.className = "disc-action-btn disc-action-primary disc-review-send-btn";
          sendBtn.textContent = "Send to implementer";
          sendBtn.title = "Deliver review findings to the live bound implementer pane";
          sendBtn.addEventListener("click", () => {
            sendDiscussionAction({
              action: "sendReviewFindings",
              discussionId: activeDetail.id,
              checkpointId: chk.id,
              passNumber: Number(chk.passNumber || 1),
            });
          });
          actionRow.append(sendBtn);
        }
        if (activeDetail.canReviewDiff && chk.status !== "reviewing") {
          const recheckBtn = document.createElement("button");
          recheckBtn.type = "button";
          recheckBtn.className = "disc-action-btn disc-review-recheck-btn";
          recheckBtn.textContent = "Recheck diff";
          recheckBtn.title = "Capture current git diff and run a fresh review pass";
          recheckBtn.addEventListener("click", () => {
            sendDiscussionAction({ action: "reviewDiff", discussionId: activeDetail.id });
          });
          actionRow.append(recheckBtn);
        }
        if (actionRow.children.length > 0) {
          revSection.append(actionRow);
        }
        bodyEl.append(revSection);
      }

      // 2. Decision Points & Per-Point Stances (Controversial Red -> Pending Neutral -> Agreed Green)
      const points = Array.isArray(activeDetail.points) ? activeDetail.points : [];
      const pointsSection = document.createElement("section");
      pointsSection.className = "disc-section";
      pointsSection.setAttribute("aria-label", "Decision points and stances");
      const pointsTitle = document.createElement("h3");
      pointsTitle.className = "disc-section-title";
      pointsTitle.textContent = `Decision Points (${points.length})`;
      pointsSection.append(pointsTitle);

      if (points.length === 0) {
        const none = document.createElement("div");
        none.className = "disc-muted";
        none.textContent = activeDetail.state === "working"
          ? "Waiting for structured decision points and stances..."
          : "No structured decision points recorded yet.";
        pointsSection.append(none);
      } else {
        const grid = document.createElement("div");
        grid.className = "disc-points-list";
        for (const pt of points) {
          const consensus = pt.consensus || "pending";
          const card = document.createElement("article");
          card.className = `disc-point disc-consensus-${consensus}`;

          const top = document.createElement("div");
          top.className = "disc-point-top";
          const titleWrap = document.createElement("div");
          titleWrap.className = "disc-point-title-wrap";
          const consensusBadge = document.createElement("span");
          consensusBadge.className = `disc-consensus-badge disc-consensus-badge-${consensus}`;
          consensusBadge.textContent = pt.consensusLabel || consensus;
          titleWrap.append(consensusBadge);

          const titleEl = document.createElement("span");
          titleEl.className = "disc-point-title";
          titleEl.textContent = pt.title || pt.pointId;
          titleWrap.append(titleEl);

          const metaRight = document.createElement("span");
          metaRight.className = "disc-point-id";
          metaRight.textContent = `${pt.pointId} r${pt.revision || 1}`;
          top.append(titleWrap, metaRight);
          card.append(top);

          if (pt.outsideSignedOffBrief || pt.raisedByLabel) {
            const flags = document.createElement("div");
            flags.className = "disc-point-flags";
            if (pt.raisedByLabel) {
              const raised = document.createElement("span");
              raised.className = "disc-mini-badge";
              raised.textContent = `Raised by ${pt.raisedByLabel}`;
              flags.append(raised);
            }
            if (pt.outsideSignedOffBrief) {
              const outside = document.createElement("span");
              outside.className = "disc-mini-badge disc-mini-warn";
              outside.textContent = "Outside signed-off brief";
              flags.append(outside);
            }
            card.append(flags);
          }

          if (pt.recommendation) {
            const rec = document.createElement("div");
            rec.className = "disc-point-rec";
            rec.textContent = `Recommendation: ${pt.recommendation}`;
            card.append(rec);
          }

          const stances = Array.isArray(pt.stances) ? pt.stances : [];
          if (stances.length > 0) {
            const stanceList = document.createElement("div");
            stanceList.className = "disc-stances-list";
            for (const st of stances) {
              const row = document.createElement("div");
              row.className = `disc-stance-row disc-stance-${st.stance || "support"}`;
              const prov = document.createElement("span");
              prov.className = "disc-stance-provider";
              prov.textContent = st.providerLabel || st.provider;
              const badge = document.createElement("span");
              badge.className = `disc-stance-badge disc-stance-badge-${st.stance || "support"}`;
              badge.textContent = st.stanceLabel || st.stance;
              const rationale = document.createElement("span");
              rationale.className = "disc-stance-rationale";
              rationale.textContent = st.rationale || "";
              row.append(prov, badge, rationale);

              if (Number.isInteger(st.turnNumber) && st.turnNumber > 0) {
                const turnBtn = document.createElement("button");
                turnBtn.type = "button";
                turnBtn.className = "disc-turn-link";
                turnBtn.textContent = `T${st.turnNumber}`;
                turnBtn.title = `Open Turn ${st.turnNumber} in transcript`;
                turnBtn.addEventListener("click", () => jumpToTurn(st.turnNumber));
                row.append(turnBtn);
              }
              stanceList.append(row);

              if (st.alternative) {
                const alt = document.createElement("div");
                alt.className = "disc-stance-alt";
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
                  pendBadge.className = "disc-stance-badge disc-stance-pending";
                  pendBadge.textContent =
                    ` ${altPending.map((p) => p.label || p.wire).join(", ")}: Pending`;
                  alt.append(pendBadge);
                }
                stanceList.append(alt);
              }
            }
            card.append(stanceList);
          }

          const pendingProviders = Array.isArray(pt.pendingProviders) ? pt.pendingProviders : [];
          if (pendingProviders.length > 0) {
            const pend = document.createElement("div");
            pend.className = "disc-pending-line";
            pend.textContent = `Pending stance from: ${pendingProviders.map((p) => p.label || p.wire).join(", ")}`;
            card.append(pend);
          }
          grid.append(card);
        }
        pointsSection.append(grid);
      }
      bodyEl.append(pointsSection);

      // 3. Batched User Decisions
      const decisions = Array.isArray(activeDetail.batchedUserDecisions)
        ? activeDetail.batchedUserDecisions
        : [];
      const totalDecisions = Number(activeDetail.totalBatchedUserDecisions || decisions.length);
      const hasIncompleteDecision = decisions.some(
        (d) => Boolean(d.optionsElided) || Boolean(d.optionsTruncated) || Boolean(d.textTruncated),
      );
      const decCursor = decisionsPagination.discussionId === activeDetail.id
        ? computeDecisionsCursor(totalDecisions)
        : {
            fromIndex: hasIncompleteDecision ? 0 : decisions.length,
            fromOptionIndex: 0,
            fromField: "",
            fromByteOffset: 0,
            hasMore: false,
          };
      const needsFullDecisions = Boolean(decisionsPagination.hasMore) ||
        decCursor.hasMore ||
        Boolean(activeDetail.decisionsTruncated) ||
        hasIncompleteDecision ||
        totalDecisions > decisions.length;
      if (decisions.length > 0 || totalDecisions > 0) {
        const selectedDecisions = activeDecisions;
        const decSection = document.createElement("section");
        decSection.className = "disc-section";
        decSection.setAttribute("aria-label", "Batched user decisions");
        const decTitle = document.createElement("h3");
        decTitle.className = "disc-section-title";
        decTitle.textContent = totalDecisions > decisions.length
          ? `Batched User Decisions (${decisions.length}/${totalDecisions})`
          : `Batched User Decisions (${decisions.length})`;
        decSection.append(decTitle);

        for (const dec of decisions) {
          const curSel = selectedDecisions.get(dec.id) || null;
          const card = document.createElement("div");
          card.className = "disc-decision-card";
          if (curSel !== null) {
            card.classList.add("selected");
          }

          const head = document.createElement("div");
          head.className = "disc-decision-head";
          const idTag = document.createElement("span");
          idTag.className = "disc-mini-badge";
          idTag.textContent = dec.id;
          const q = document.createElement("span");
          q.className = "disc-decision-q";
          q.textContent = dec.question;
          head.append(idTag, q);
          card.append(head);

          if (dec.recommendation) {
            const rec = document.createElement("div");
            rec.className = "disc-muted";
            rec.textContent = `Recommended: ${dec.recommendation}`;
            card.append(rec);
          }

          const optRow = document.createElement("div");
          optRow.className = "disc-decision-options";
          const options = Array.isArray(dec.options) ? dec.options : [];
          const optionTokens = Array.isArray(dec.optionTokens) ? dec.optionTokens : [];
          const partialSet = new Set(Array.isArray(dec.partialOptionIndices) ? dec.partialOptionIndices : []);
          const decisionTextIncomplete = Boolean(dec.textTruncated);
          const previewOptionsIncomplete = Boolean(dec.optionsElided) ||
            (Boolean(dec.optionsTruncated) && !dec.loadedFromDecisionsPage);
          for (let optIdx = 0; optIdx < options.length; ++optIdx) {
            const opt = options[optIdx];
            const optToken = typeof optionTokens[optIdx] === "string" ? optionTokens[optIdx] : "";
            const isPartialOption = partialSet.has(optIdx);
            const optionDisabled = isPartialOption || previewOptionsIncomplete || decisionTextIncomplete;
            const btn = document.createElement("button");
            btn.type = "button";
            btn.className = "disc-option-pill";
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
              draftActiveForCurrentTarget = true;
              const existing = activeDecisions.get(dec.id);
              if (existing && existing.optionIndex === optIdx) {
                activeDecisions.delete(dec.id);
              } else {
                activeDecisions.set(dec.id, {
                  optionIndex: optIdx,
                  optionToken: optToken,
                  label: opt,
                  wasTruncated: Boolean(dec.optionsTruncated),
                });
              }
              saveCurrentDraft();
              setComposerNotice("");
              renderComposerChips();
              renderBody();
            });
            optRow.append(btn);
          }
          const customBtn = document.createElement("button");
          customBtn.type = "button";
          customBtn.className = "disc-option-pill";
          const customDisabled = decisionTextIncomplete && !selectedDecisions.has(dec.id);
          customBtn.disabled = customDisabled;
          if (customDisabled) {
            customBtn.title = "Load full decisions to read the complete question before answering";
          }
          if (curSel !== null && curSel.optionIndex === null) {
            customBtn.classList.add("active");
          }
          customBtn.textContent = curSel !== null ? "Marked answered" : "Answer in nudge";
          customBtn.addEventListener("click", () => {
            if (customDisabled) {
              return;
            }
            draftActiveForCurrentTarget = true;
            if (activeDecisions.has(dec.id)) {
              activeDecisions.delete(dec.id);
            } else {
              activeDecisions.set(dec.id, { optionIndex: null, label: "" });
              nudgeInput?.focus();
            }
            saveCurrentDraft();
            setComposerNotice("");
            renderComposerChips();
            renderBody();
          });
          optRow.append(customBtn);
          card.append(optRow);
          decSection.append(card);
        }
        if (needsFullDecisions) {
          const loadDecBtn = document.createElement("button");
          loadDecBtn.type = "button";
          loadDecBtn.className = "disc-action-btn";
          loadDecBtn.disabled = decisionsLoading;
          const nextIdx = decCursor.fromIndex;
          const nextOptIdx = decCursor.fromOptionIndex;
          const nextField = decCursor.fromField || "";
          const nextByteOffset = decCursor.fromByteOffset || 0;
          loadDecBtn.textContent = decisionsLoading
            ? "Loading decisions..."
            : (nextByteOffset > 0 || nextField
                ? `Load remaining decision text (${nextField || "option"})`
                : (nextOptIdx > 0
                    ? `Load more options (from #${nextOptIdx + 1})`
                    : (hasIncompleteDecision && decisionsPagination.coveredIndices.size === 0
                        ? "Load full decisions"
                        : `Load more decisions (${decisionsPagination.coveredIndices.size}/${totalDecisions})`)));
          loadDecBtn.addEventListener("click", () => {
            requestDecisionsPage(nextIdx, nextOptIdx, nextField, nextByteOffset);
          });
          decSection.append(loadDecBtn);
        }
        bodyEl.append(decSection);
      }

      // 4. Curated Trail
      const trail = Array.isArray(activeDetail.curatedTrail) ? activeDetail.curatedTrail : [];
      if (trail.length > 0) {
        const trailSection = document.createElement("section");
        trailSection.className = "disc-section";
        trailSection.setAttribute("aria-label", "Curated decision trail");
        const trailTitle = document.createElement("h3");
        trailTitle.className = "disc-section-title";
        trailTitle.textContent = `Curated Trail (${trail.length})`;
        trailSection.append(trailTitle);

        for (const item of trail) {
          const card = document.createElement("div");
          card.className = "disc-trail-card";
          const top = document.createElement("div");
          top.className = "disc-trail-top";
          const title = document.createElement("span");
          title.className = "disc-trail-title";
          title.textContent = item.title;
          const attr = document.createElement("span");
          attr.className = "disc-trail-attr";
          attr.textContent = item.attribution || "";
          top.append(title, attr);
          card.append(top);

          if (item.summary) {
            const sum = document.createElement("div");
            sum.className = "disc-trail-summary";
            sum.textContent = item.summary;
            card.append(sum);
          }

          const sourceTurns = Array.isArray(item.sourceTurns) ? item.sourceTurns : [];
          if (sourceTurns.length > 0) {
            const links = document.createElement("div");
            links.className = "disc-trail-links";
            for (const tn of sourceTurns) {
              const turnNum = Number(tn);
              const btn = document.createElement("button");
              btn.type = "button";
              btn.className = "disc-turn-link";
              btn.textContent = `Turn ${turnNum}`;
              btn.addEventListener("click", () => jumpToTurn(turnNum));
              links.append(btn);
            }
            card.append(links);
          }
          trailSection.append(card);
        }
        bodyEl.append(trailSection);
      }

      // 5. Recent User Nudges
      const nudges = Array.isArray(activeDetail.nudges) ? activeDetail.nudges : [];
      if (nudges.length > 0) {
        const nudgeSection = document.createElement("section");
        nudgeSection.className = "disc-section";
        const nudgeTitle = document.createElement("h3");
        nudgeTitle.className = "disc-section-title";
        const totalNudges = Number(activeDetail.totalNudges || nudges.length);
        nudgeTitle.textContent = totalNudges > nudges.length
          ? `User Nudges (latest ${nudges.length} of ${totalNudges})`
          : `User Nudges (${nudges.length})`;
        nudgeSection.append(nudgeTitle);
        for (const n of nudges) {
          const row = document.createElement("div");
          row.className = "disc-nudge-item";
          const meta = document.createElement("div");
          meta.className = "disc-nudge-meta";
          const ids = Array.isArray(n.answeredDecisionIds) && n.answeredDecisionIds.length > 0
            ? ` \u00b7 answered ${n.answeredDecisionIds.join(", ")}`
            : "";
          meta.textContent = `Nudge #${n.sequence}${n.addressed ? " (addressed)" : " (pending)"}${ids}`;
          const msg = document.createElement("div");
          msg.className = "disc-nudge-msg";
          msg.textContent = n.message;
          row.append(meta, msg);
          nudgeSection.append(row);
        }
        bodyEl.append(nudgeSection);
      }

      // 6. Collapsed On-Demand Paginated Full Transcript
      const totalTurns = Number(activeDetail.turnCount || 0);
      const transSection = document.createElement("section");
      transSection.className = "disc-section disc-transcript-section";
      const transHeader = document.createElement("div");
      transHeader.className = "disc-transcript-header";
      const toggleBtn = document.createElement("button");
      toggleBtn.type = "button";
      toggleBtn.id = "discussion-transcript-toggle";
      toggleBtn.className = "disc-action-btn";
      toggleBtn.textContent = transcriptExpanded
        ? `Hide Full Transcript (${totalTurns} turns)`
        : `Show Full Transcript (${totalTurns} turns)`;
      toggleBtn.addEventListener("click", () => {
        transcriptExpanded = !transcriptExpanded;
        const sameDisc = transcriptState.discussionId === activeDetail.id;
        const needsFetch = !sameDisc ||
          transcriptState.turns.length === 0 ||
          totalTurns > transcriptLoadedTurnCount ||
          transcriptState.nextProseByteOffset > 0 ||
          transcriptState.nextAuxContinuation;
        if (transcriptExpanded && totalTurns > 0 && needsFetch) {
          requestTranscriptPage(
            sameDisc ? transcriptState.nextIndex : 0,
            sameDisc ? transcriptState.nextProseByteOffset : 0,
            sameDisc ? transcriptState.nextAuxContinuation : false,
            sameDisc ? transcriptState.nextAuxByteOffset : 0,
          );
          return;
        }
        renderBody();
      });
      transHeader.append(toggleBtn);
      transSection.append(transHeader);

      if (transcriptExpanded) {
        const turns = transcriptState.discussionId === activeDetail.id ? transcriptState.turns : [];
        if (turns.length === 0) {
          const empty = document.createElement("div");
          empty.className = "disc-muted";
          empty.textContent = transcriptLoading
            ? "Loading transcript..."
            : (totalTurns === 0 ? "No turns recorded yet." : "No turns loaded yet.");
          transSection.append(empty);
        } else {
          const list = document.createElement("div");
          list.className = "disc-transcript-list";
          for (const turn of turns) {
            const card = document.createElement("article");
            card.className = "disc-turn-card";
            card.dataset.turnNumber = String(turn.turnNumber);
            if (highlightedTurnNumber === Number(turn.turnNumber)) {
              card.classList.add("disc-turn-highlighted");
            }
            const head = document.createElement("div");
            head.className = "disc-turn-head";
            head.textContent =
              `Turn ${turn.turnNumber} \u00b7 Burst ${turn.burstNumber} \u00b7 ${turn.providerLabel || turn.provider} (${turn.role}) \u00b7 ${turn.verdict}`;
            card.append(head);

            const prose = document.createElement("div");
            prose.className = "disc-turn-prose";
            prose.textContent = turn.prose || "";
            card.append(prose);

            if (turn.proseTruncated) {
              const trunc = document.createElement("div");
              trunc.className = "disc-muted";
              trunc.textContent = "(turn prose continues on next page)";
              card.append(trunc);
            }
            if (turn.brief) {
              const b = document.createElement("div");
              b.className = "disc-turn-extra";
              b.textContent = `Brief: ${turn.brief}`;
              card.append(b);
            }
            if (turn.hardBlockReason) {
              const hb = document.createElement("div");
              hb.className = "disc-turn-extra";
              hb.textContent = `Hard block: ${turn.hardBlockReason}`;
              card.append(hb);
            }
            if (turn.disputedDecision) {
              const d = document.createElement("div");
              d.className = "disc-turn-extra";
              d.textContent = `Disputed: ${turn.disputedDecision}`;
              card.append(d);
            }
            if (turn.evidence) {
              const e = document.createElement("div");
              e.className = "disc-turn-extra";
              e.textContent = `Evidence: ${turn.evidence}`;
              card.append(e);
            }
            if (turn.resolutionCondition) {
              const r = document.createElement("div");
              r.className = "disc-turn-extra";
              r.textContent = `Resolution condition: ${turn.resolutionCondition}`;
              card.append(r);
            }
            if (Array.isArray(turn.workingAssumptions) && turn.workingAssumptions.length > 0) {
              const wa = document.createElement("div");
              wa.className = "disc-turn-extra";
              wa.textContent = `Assumptions: ${turn.workingAssumptions.join("; ")}`;
              card.append(wa);
            }
            if (Array.isArray(turn.refs) && turn.refs.length > 0) {
              const rf = document.createElement("div");
              rf.className = "disc-turn-extra";
              rf.textContent = `Refs: ${turn.refs.join(", ")}`;
              card.append(rf);
            }
            if (turn.stderrDiagnostics) {
              const diag = document.createElement("details");
              diag.className = "disc-diag-details";
              const sum = document.createElement("summary");
              sum.textContent = turn.toolDenialDetected
                ? "Diagnostics (tool denial)"
                : (turn.diagnosticsTruncated ? "Diagnostics (compacted)" : "Diagnostics");
              const pre = document.createElement("pre");
              pre.textContent = turn.stderrDiagnostics;
              diag.append(sum, pre);
              card.append(diag);
            }
            if (turn.auxContinuation) {
              const auxDetails = document.createElement("details");
              auxDetails.className = "disc-diag-details";
              const sum = document.createElement("summary");
              sum.textContent = turn.diagnosticsTruncated
                ? "Full turn metadata & diagnostics (more pages available)"
                : "Full turn metadata & diagnostics";
              const pre = document.createElement("pre");
              pre.textContent = turn.auxContinuation;
              auxDetails.append(sum, pre);
              card.append(auxDetails);
            }
            list.append(card);
          }
          transSection.append(list);
          if (transcriptState.hasMore) {
            const moreBtn = document.createElement("button");
            moreBtn.type = "button";
            moreBtn.className = "disc-action-btn";
            moreBtn.disabled = transcriptLoading;
            moreBtn.textContent = transcriptLoading
              ? "Loading..."
              : (transcriptState.nextAuxContinuation
                  ? `Load remaining metadata & diagnostics (Turn ${transcriptState.nextIndex + 1}/${transcriptState.totalTurns})`
                  : (transcriptState.nextProseByteOffset > 0
                      ? `Load remaining prose (Turn ${transcriptState.nextIndex + 1}/${transcriptState.totalTurns})`
                      : `Load more turns (${turns.length}/${transcriptState.totalTurns})`));
            moreBtn.addEventListener("click", () => {
              requestTranscriptPage(
                transcriptState.nextIndex,
                transcriptState.nextProseByteOffset,
                transcriptState.nextAuxContinuation,
                transcriptState.nextAuxByteOffset,
              );
            });
            transSection.append(moreBtn);
          }
        }
      }
      bodyEl.append(transSection);
    }

    function renderAll() {
      syncPanelVisibility();
      renderHeader();
      renderBanner();
      renderBody();
      renderComposerChips();
      maybeMarkSeen();
    }

    function formatQuotedSnippet(text, language = "", sourceLabel = "") {
      const body = String(text || "").replace(/\r\n/g, "\n").replace(/\n$/, "");
      if (!body) {
        return "";
      }
      if (sourceLabel === "File path") {
        return `${body}\n\n`;
      }
      let maxRun = 2;
      const matches = body.match(/`+/g) || [];
      for (const run of matches) {
        if (run.length > maxRun) {
          maxRun = run.length;
        }
      }
      const fence = "`".repeat(maxRun + 1);
      const header = sourceLabel && sourceLabel.includes(":") ? `${sourceLabel}\n` : "";
      return `${header}${fence}${language || ""}\n${body}\n${fence}\n\n`;
    }

    function insertQuoteIntoComposer(quoted) {
      if (!openId || !nudgeInput || !quoted || !quoted.text) {
        return false;
      }
      const snippet = formatQuotedSnippet(quoted.text, quoted.language, quoted.sourceLabel);
      if (!snippet) {
        return false;
      }
      if (!draftActiveForCurrentTarget) {
        restoreDraftFor(openId);
      }
      const existing = nudgeInput.value || "";
      const sep = existing.length === 0 ? "" : (existing.endsWith("\n") ? "\n" : "\n\n");
      const nextValue = `${existing}${sep}${snippet}`;
      nudgeInput.value = nextValue;
      draftActiveForCurrentTarget = true;
      saveCurrentDraft();
      if (quoted.sourceLabel) {
        setComposerNotice(`Quoted from ${quoted.sourceLabel} into discussion composer.`);
      }
      if (typeof nudgeInput.focus === "function") {
        nudgeInput.focus();
      }
      if (typeof nudgeInput.setSelectionRange === "function") {
        nudgeInput.setSelectionRange(nextValue.length, nextValue.length);
      }
      return true;
    }

    function openDiscussion(discussionId, options = {}) {
      if (!discussionId) {
        return;
      }
      const quoted = options?.quoted && options.quoted.text ? options.quoted : null;
      const localInitiated = options?.localInitiated !== false;
      const changed = openId !== discussionId;
      if (changed) {
        saveCurrentDraft();
      }
      openId = discussionId;
      if (changed) {
        activeDetail = null;
        decisionsLoading = false;
        pendingDecisionsRequest = null;
        resetDecisionsPagination(discussionId, 0);
        resetTranscript(discussionId);
        if (localInitiated || quoted) {
          restoreDraftFor(discussionId);
        } else {
          deactivateCurrentDraftAndBlur();
        }
        renderComposerNoticeFor(discussionId);
      } else if ((localInitiated || quoted) && !draftActiveForCurrentTarget) {
        restoreDraftFor(discussionId);
      }
      renderAll();
      if (quoted) {
        insertQuoteIntoComposer(quoted);
      } else if (localInitiated || changed) {
        moveFocusIntoPanel();
      }
      sendDiscussionAction({ action: "refreshDetail", discussionId });
    }

    function closePanel() {
      const prev = openId;
      stopLiveElapsedTimer();
      saveCurrentDraft();
      openId = null;
      deactivateCurrentDraftAndBlur();
      syncPanelVisibility();
      if (prev) {
        sendDiscussionAction({ action: "close", discussionId: prev });
      }
      focusActiveTerminal();
    }

    function syncNudgeSubmitState() {
      if (!nudgeSendBtn) {
        return;
      }
      const sending = pendingNudgeSubmission !== null;
      nudgeSendBtn.disabled = sending;
      nudgeSendBtn.textContent = sending ? "Sending..." : defaultNudgeSendLabel;
    }

    function submitNudge() {
      if (!openId || !nudgeInput || pendingNudgeSubmission !== null) {
        return;
      }
      if (!activeDetail || activeDetail.id !== openId) {
        setComposerNotice("Loading discussion \u2014 wait a moment before sending your nudge.");
        return;
      }
      const selectedDecisions = activeDecisions;
      const { message, answeredDecisionIds, selectedOptions, unansweredCustomIds } =
        composeNudgePayload(nudgeInput.value, selectedDecisions);
      if (!message && selectedOptions.length === 0) {
        if (unansweredCustomIds.length > 0) {
          setComposerNotice("Type your answer in the nudge box before sending.");
          nudgeInput.focus();
        }
        return;
      }
      const requestId = `dnu-${CLIENT_TAB_ID}-${++nudgeRequestCounter}`;
      const actionPayload = {
        action: "nudge",
        discussionId: openId,
        message,
        answeredDecisionIds,
        requestId,
      };
      if (selectedOptions.length > 0) {
        actionPayload.selectedOptions = selectedOptions;
      }
      const sent = sendDiscussionAction(actionPayload);
      if (sent !== true) {
        setComposerNotice("Disconnected \u2014 nudge not sent; your draft has been preserved.");
        return;
      }
      pendingNudgeSubmission = {
        requestId,
        discussionId: openId,
        answeredDecisionIds,
        unansweredCustomIds,
        submittedDraft: nudgeInput.value,
      };
      setComposerNotice("");
      syncNudgeSubmitState();
    }

    function orderedSelectedContributors() {
      return PROVIDER_CHOICES
        .filter((choice) => selectedContributors.has(choice.wire))
        .map((choice) => choice.wire);
    }

    function validateSynthesisSelection() {
      const contributors = orderedSelectedContributors();
      if (contributors.length === 0) {
        return "Select at least one contributor.";
      }
      if (!contributors.some((wire) => wire !== selectedManagerProvider)) {
        return "Select at least one contributor distinct from the Manager.";
      }
      return "";
    }

    function syncCreateValidationUi() {
      const synthesisError = selectedMode === "synthesis" ? validateSynthesisSelection() : "";
      if (createContributorsErrorEl) {
        createContributorsErrorEl.textContent = synthesisError;
        createContributorsErrorEl.hidden = !synthesisError;
      }
      if (createSubmitBtn) {
        createSubmitBtn.disabled = Boolean(synthesisError);
      }
    }

    function renderSynthesisControls() {
      if (createManagerEl) {
        createManagerEl.replaceChildren();
        for (const choice of PROVIDER_CHOICES) {
          const btn = document.createElement("button");
          btn.type = "button";
          btn.className = "disc-preset-pill";
          btn.dataset.manager = choice.wire;
          const active = choice.wire === selectedManagerProvider;
          btn.setAttribute("role", "radio");
          btn.setAttribute("aria-checked", active ? "true" : "false");
          if (active) {
            btn.classList.add("active");
          }
          btn.textContent = choice.label;
          btn.addEventListener("click", () => {
            selectedManagerProvider = choice.wire;
            renderSynthesisControls();
          });
          createManagerEl.append(btn);
        }
      }
      if (createContributorsEl) {
        createContributorsEl.replaceChildren();
        for (const choice of PROVIDER_CHOICES) {
          const btn = document.createElement("button");
          btn.type = "button";
          btn.className = "disc-preset-pill";
          btn.dataset.contributor = choice.wire;
          const active = selectedContributors.has(choice.wire);
          btn.setAttribute("aria-pressed", active ? "true" : "false");
          if (active) {
            btn.classList.add("active");
          }
          btn.textContent = choice.label;
          btn.addEventListener("click", () => {
            if (selectedContributors.has(choice.wire)) {
              selectedContributors.delete(choice.wire);
            } else {
              selectedContributors.add(choice.wire);
            }
            renderSynthesisControls();
          });
          createContributorsEl.append(btn);
        }
      }
      syncCreateValidationUi();
      renderCreateAutopilotControls();
    }

    function providerLabelForWire(wire) {
      const found = PROVIDER_CHOICES.find((c) => c.wire === wire);
      return found ? found.label : wire;
    }

    function eligibleCreateImplementers() {
      const list = [];
      if (selectedMode === "synthesis") {
        if (selectedManagerProvider) {
          list.push(selectedManagerProvider);
        }
        for (const wire of orderedSelectedContributors()) {
          if (!list.includes(wire)) {
            list.push(wire);
          }
        }
      } else {
        const preset = PARTICIPANT_PRESETS.find((p) => p.key === selectedParticipantKey) ||
          PARTICIPANT_PRESETS[0];
        for (const wire of preset.list) {
          if (!list.includes(wire)) {
            list.push(wire);
          }
        }
      }
      return list;
    }

    function renderCreateAutopilotControls() {
      if (createAutopilotInput) {
        createAutopilotInput.checked = Boolean(selectedAutopilot);
      }
      if (createImplementerWrapEl) {
        createImplementerWrapEl.hidden = !selectedAutopilot;
      }
      if (!createImplementerEl) {
        return;
      }
      const eligible = eligibleCreateImplementers();
      if (selectedAutopilotImplementer && !eligible.includes(selectedAutopilotImplementer)) {
        selectedAutopilotImplementer = "";
      }
      const defaultWire = eligible[0] || "antigravity";
      const defaultLabel = providerLabelForWire(defaultWire);
      const options = [
        { wire: "", label: `Auto (${defaultLabel})` },
        ...eligible.map((wire) => ({ wire, label: providerLabelForWire(wire) })),
      ];
      createImplementerEl.replaceChildren();
      for (const opt of options) {
        const btn = document.createElement("button");
        btn.type = "button";
        btn.className = "disc-preset-pill";
        btn.dataset.implementer = opt.wire;
        const active = opt.wire === selectedAutopilotImplementer;
        btn.setAttribute("role", "radio");
        btn.setAttribute("aria-checked", active ? "true" : "false");
        if (active) {
          btn.classList.add("active");
        }
        btn.textContent = opt.label;
        btn.addEventListener("click", () => {
          selectedAutopilotImplementer = opt.wire;
          renderCreateAutopilotControls();
        });
        createImplementerEl.append(btn);
      }
    }

    function renderCreateModeControls() {
      if (createModeEl) {
        createModeEl.replaceChildren();
        for (const modeChoice of DISCUSSION_MODES) {
          const btn = document.createElement("button");
          btn.type = "button";
          btn.className = "disc-preset-pill";
          btn.dataset.mode = modeChoice.wire;
          const active = modeChoice.wire === selectedMode;
          btn.setAttribute("role", "radio");
          btn.setAttribute("aria-checked", active ? "true" : "false");
          if (active) {
            btn.classList.add("active");
          }
          btn.textContent = modeChoice.label;
          btn.addEventListener("click", () => {
            selectedMode = modeChoice.wire;
            renderCreateModeControls();
          });
          createModeEl.append(btn);
        }
      }
      if (createModeHintEl) {
        const current = DISCUSSION_MODES.find((m) => m.wire === selectedMode) || DISCUSSION_MODES[0];
        createModeHintEl.textContent = current.hint;
      }
      const isSynthesis = selectedMode === "synthesis";
      if (createSynthesisFieldsEl) {
        createSynthesisFieldsEl.hidden = !isSynthesis;
      }
      if (createIterativeFieldsEl) {
        createIterativeFieldsEl.hidden = isSynthesis;
      }
      renderSynthesisControls();
      renderParticipantButtons();
      syncCreateValidationUi();
      renderCreateAutopilotControls();
    }

    function renderParticipantButtons() {
      if (!createParticipantsEl) {
        return;
      }
      createParticipantsEl.replaceChildren();
      for (const preset of PARTICIPANT_PRESETS) {
        const btn = document.createElement("button");
        btn.type = "button";
        btn.className = "disc-preset-pill";
        btn.dataset.participants = preset.key;
        const active = preset.key === selectedParticipantKey;
        btn.setAttribute("role", "radio");
        btn.setAttribute("aria-checked", active ? "true" : "false");
        if (active) {
          btn.classList.add("active");
        }
        btn.textContent = preset.label;
        btn.addEventListener("click", () => {
          selectedParticipantKey = preset.key;
          renderParticipantButtons();
          renderCreateAutopilotControls();
        });
        createParticipantsEl.append(btn);
      }
      renderCreateAutopilotControls();
    }

    function isUsableActiveWorkspacePath(path) {
      // R12-M2: Never treat compacted/ellipsis-abbreviated paths as authoritative creation inputs.
      return typeof path === "string" && path.length > 0 && !path.endsWith("...");
    }

    function updateCreateWorkspaceHint() {
      if (!createWorkspaceHint || !createWorkspaceInput) {
        return;
      }
      const q = getAgentQueue();
      const rawVal = createWorkspaceInput.value || "";
      const val = rawVal.trim().length === 0 ? "" : rawVal;
      const activePath = q && isUsableActiveWorkspacePath(q.activeWorkspacePath)
        ? q.activeWorkspacePath
        : "";
      if (activePath && val === activePath) {
        createWorkspaceHint.textContent = q.activeWorkspaceIsGit
          ? "Detected Git repository (frozen for all turns and handoff)."
          : "Detected non-Git directory (frozen for all turns and handoff).";
      } else if (!val && !activePath) {
        createWorkspaceHint.textContent =
          "Leave blank to use the active workspace directory (or enter an absolute path). Frozen for all turns and handoff.";
      } else {
        createWorkspaceHint.textContent =
          "Absolute project directory (Git repo or non-Git folder). Frozen for all turns and handoff.";
      }
    }

    function openCreateDialog(quoted = null) {
      if (!createDialog) {
        return;
      }
      const q = getAgentQueue();
      const initialTopic = quoted && quoted.text
        ? formatQuotedSnippet(quoted.text, quoted.language, quoted.sourceLabel)
        : "";
      if (createTopicInput) {
        createTopicInput.value = initialTopic;
      }
      if (createWorkspaceInput) {
        createWorkspaceInput.value = (q && isUsableActiveWorkspacePath(q.activeWorkspacePath))
          ? q.activeWorkspacePath
          : "";
      }
      selectedMode = "synthesis";
      selectedManagerProvider = "antigravity";
      selectedContributors = new Set(["antigravity", "codex"]);
      selectedParticipantKey = PARTICIPANT_PRESETS[0].key;
      selectedAutopilot = true;
      selectedAutopilotImplementer = "";
      renderCreateModeControls();
      updateCreateWorkspaceHint();
      if (!createDialog.open) {
        createDialog.showModal();
      }
      createTopicInput?.focus();
      if (createTopicInput && initialTopic.length > 0 &&
          typeof createTopicInput.setSelectionRange === "function") {
        createTopicInput.setSelectionRange(initialTopic.length, initialTopic.length);
      }
    }

    function quoteIntoDiscussion(quoted) {
      if (!quoted || !quoted.text) {
        return;
      }
      if (isOpen()) {
        insertQuoteIntoComposer(quoted);
      } else {
        openCreateDialog(quoted);
      }
    }

    function submitCreateDialog() {
      if (!createDialog || !createDialog.open) {
        return;
      }
      const topic = (createTopicInput?.value || "").trim();
      const rawWorkspacePath = createWorkspaceInput?.value || "";
      const workspacePath = rawWorkspacePath.trim().length === 0 ? "" : rawWorkspacePath;
      if (!topic) {
        createTopicInput?.focus();
        return;
      }
      if (selectedMode === "synthesis") {
        const synthesisError = validateSynthesisSelection();
        if (synthesisError) {
          syncCreateValidationUi();
          return;
        }
        const payload = {
          action: "create",
          topic,
          workspacePath,
          mode: "synthesis",
          managerProvider: selectedManagerProvider,
          participants: orderedSelectedContributors(),
          autopilot: Boolean(selectedAutopilot),
        };
        if (selectedAutopilot && selectedAutopilotImplementer) {
          payload.autopilotImplementer = selectedAutopilotImplementer;
        }
        sendDiscussionAction(payload);
      } else {
        const preset = PARTICIPANT_PRESETS.find((p) => p.key === selectedParticipantKey) ||
          PARTICIPANT_PRESETS[0];
        const payload = {
          action: "create",
          topic,
          workspacePath,
          mode: "iterative",
          participants: preset.list,
          autopilot: Boolean(selectedAutopilot),
        };
        if (selectedAutopilot && selectedAutopilotImplementer) {
          payload.autopilotImplementer = selectedAutopilotImplementer;
        }
        sendDiscussionAction(payload);
      }
      createDialog.close();
    }

    function renderHandoffProviders() {
      if (!handoffProvidersEl || !handoffTarget) {
        return;
      }
      handoffProvidersEl.replaceChildren();
      for (const p of handoffTarget.participants) {
        const btn = document.createElement("button");
        btn.type = "button";
        btn.className = "disc-preset-pill";
        if (p.wire === handoffSelectedProvider) {
          btn.classList.add("active");
        }
        btn.textContent = p.label || p.wire;
        btn.addEventListener("click", () => {
          handoffSelectedProvider = p.wire;
          setHandoffError("");
          renderHandoffProviders();
        });
        handoffProvidersEl.append(btn);
      }
    }

    function syncHandoffDialogState() {
      if (!handoffTarget) {
        return;
      }
      if (handoffTopicEl) {
        handoffTopicEl.textContent = `${handoffTarget.topic} (rev ${handoffTarget.summaryRevision})`;
      }
      if (handoffWorkspaceEl) {
        handoffWorkspaceEl.textContent =
          `Frozen workspace: ${handoffTarget.workspacePath} (${handoffTarget.isGitRepository ? "Git" : "Non-Git"})`;
      }
      if (handoffStaleEl) {
        handoffStaleEl.hidden = !handoffTarget.stale;
      }
      if (handoffStaleTextEl && handoffTarget.stale) {
        const latestRev = Number(handoffTarget.latestDetail?.summaryRevision || 0);
        handoffStaleTextEl.textContent = latestRev > 0
          ? `Discussion updated to rev ${latestRev} since this preview opened (rev ${handoffTarget.summaryRevision}).`
          : "Discussion updated since this preview opened.";
      }
      if (handoffReplaceWrapEl) {
        handoffReplaceWrapEl.hidden = !handoffTarget.hasLiveImplementer;
      }
      if (handoffReplaceTextEl && handoffTarget.hasLiveImplementer) {
        const bound = handoffTarget.boundImplementerSessionId || "existing session";
        handoffReplaceTextEl.textContent = `Replace existing live implementer (${bound})`;
      }
      if (handoffSubmitBtn) {
        const submitting = pendingHandoffSubmission !== null;
        const loadingPrompt = Boolean(handoffTarget.promptLoading);
        const incompletePrompt = Boolean(handoffTarget.promptIncomplete);
        handoffSubmitBtn.disabled = handoffTarget.stale || loadingPrompt || incompletePrompt || submitting;
        handoffSubmitBtn.textContent = loadingPrompt
          ? "Loading full prompt..."
          : (submitting ? "Launching..." : "Launch Implementer");
      }
      if (handoffPromptInput) {
        handoffPromptInput.disabled = Boolean(handoffTarget.promptLoading);
      }
    }

    function requestHandoffPromptPage(
      discussionId,
      summaryRevision,
      field,
      byteOffset = 0,
      existingChunks = [],
      expectedTotalBytes = null,
    ) {
      const requestId = `dhp-${CLIENT_TAB_ID}-${++handoffPromptRequestCounter}`;
      pendingHandoffPromptLoad = {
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
        pendingHandoffPromptLoad = null;
        if (handoffTarget && handoffTarget.discussionId === discussionId) {
          handoffTarget.promptLoading = false;
          handoffTarget.promptIncomplete = true;
          setHandoffError("Disconnected while loading complete prompt; click Refresh Preview once reconnected.");
          syncHandoffDialogState();
        }
      }
    }

    function bindHandoffTargetFromDetail(detail, preferFreshPreview = false) {
      pendingHandoffPromptLoad = null;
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
      handoffTarget = {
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
      const defaultProvider = detail.boundImplementerProvider &&
          participants.some((p) => p.wire === detail.boundImplementerProvider)
        ? detail.boundImplementerProvider
        : ((detail.mode === "synthesis" && detail.managerProvider &&
            participants.some((p) => p.wire === detail.managerProvider))
            ? detail.managerProvider
            : (participants.length > 0 ? participants[participants.length - 1].wire : ""));
      handoffSelectedProvider = defaultProvider;
      if (handoffReplaceCheckbox) {
        handoffReplaceCheckbox.checked = false;
      }
      const initialPromptText = needsFullLoad
        ? ""
        : (useApproved ? (detail.approvedHandoffPrompt || "") : (detail.handoffPromptPreview || ""));
      handoffTarget.exactLoadedPrompt = needsFullLoad ? null : initialPromptText;
      if (handoffPromptInput) {
        handoffPromptInput.value = initialPromptText;
        handoffTarget.initialTextareaValue = handoffPromptInput.value;
      } else {
        handoffTarget.initialTextareaValue = initialPromptText;
      }
      setHandoffError(
        needsFullLoad
          ? "Complete handoff prompt was compacted in summary; loading full prompt..."
          : "",
      );
      renderHandoffProviders();
      syncHandoffDialogState();
      if (needsFullLoad) {
        requestHandoffPromptPage(
          detail.id,
          Number(detail.summaryRevision || 0),
          useApproved ? "approved" : "preview",
          0,
          [],
        );
      }
    }

    function openHandoffDialog(detail) {
      if (!handoffDialog || !detail || !isDetailHandoffEligible(detail)) {
        return;
      }
      pendingHandoffSubmission = null;
      bindHandoffTargetFromDetail(detail, false);
      if (!handoffDialog.open) {
        handoffDialog.showModal();
      }
      handoffPromptInput?.focus();
    }

    function refreshHandoffPreview() {
      if (!handoffTarget || !handoffTarget.latestDetail) {
        return;
      }
      if (!isDetailHandoffEligible(handoffTarget.latestDetail)) {
        setHandoffError(
          handoffTarget.latestDetail.handoffIneligibleReason ||
            "Discussion is no longer eligible for handoff.",
        );
        return;
      }
      pendingHandoffSubmission = null;
      bindHandoffTargetFromDetail(handoffTarget.latestDetail, true);
    }

    function submitHandoffDialog() {
      if (!handoffDialog || !handoffDialog.open || !handoffTarget || pendingHandoffSubmission) {
        return;
      }
      if (handoffTarget.stale) {
        setHandoffError("Summary changed since preview opened; click Refresh Preview first.");
        return;
      }
      if (handoffTarget.promptLoading || handoffTarget.promptIncomplete) {
        setHandoffError("Full handoff prompt is still loading or incomplete; wait or click Refresh Preview.");
        return;
      }
      if (!handoffTarget.participants.some((p) => p.wire === handoffSelectedProvider)) {
        setHandoffError("Select one of the discussion providers as implementer.");
        return;
      }
      const rawTextareaValue = handoffPromptInput ? handoffPromptInput.value : "";
      // R11-M4: Native HTML <textarea> normalizes CRLF/CR line endings to LF on `.value`.
      // Preserve the exact loaded prompt verbatim while unmodified, and use `.value` once edited.
      const promptValue = (!handoffTarget.promptEdited &&
          typeof handoffTarget.exactLoadedPrompt === "string" &&
          rawTextareaValue === handoffTarget.initialTextareaValue)
        ? handoffTarget.exactLoadedPrompt
        : rawTextareaValue;
      if (promptValue.includes("\0")) {
        setHandoffError("Handoff prompt must not contain embedded NUL characters.");
        handoffPromptInput?.focus();
        return;
      }
      const promptBytes = utf8ByteLength(promptValue);
      if (promptBytes > MAX_HANDOFF_PROMPT_BYTES) {
        setHandoffError(
          `Handoff prompt exceeds the 120 KiB exact direct-delivery limit (${promptBytes} bytes; maximum ${MAX_HANDOFF_PROMPT_BYTES} bytes).`,
        );
        handoffPromptInput?.focus();
        return;
      }
      if (!promptValue.trim()) {
        setHandoffError("Handoff prompt must not be empty.");
        handoffPromptInput?.focus();
        return;
      }
      const allowReplace = Boolean(handoffReplaceCheckbox && handoffReplaceCheckbox.checked);
      if (handoffTarget.hasLiveImplementer && !allowReplace) {
        setHandoffError("Check 'Replace existing live implementer' to replace the active session.");
        return;
      }
      setHandoffError("");
      armPendingDesktopClaim();
      const requestId = `dho-${CLIENT_TAB_ID}-${++handoffRequestCounter}`;
      const sent = sendDiscussionAction({
        action: "handoff",
        discussionId: handoffTarget.discussionId,
        summaryRevision: handoffTarget.summaryRevision,
        provider: handoffSelectedProvider,
        prompt: promptValue,
        allowReplaceLiveImplementer: allowReplace,
        requestId,
      });
      if (sent !== true) {
        setHandoffError("Disconnected \u2014 handoff not sent.");
        return;
      }
      pendingHandoffSubmission = {
        requestId,
        discussionId: handoffTarget.discussionId,
        previousBoundSessionId: handoffTarget.boundImplementerSessionId || null,
      };
      syncHandoffDialogState();
    }

    if (composerForm) {
      composerForm.addEventListener("submit", (event) => {
        event.preventDefault();
        submitNudge();
      });
    }
    if (nudgeInput) {
      nudgeInput.addEventListener("input", () => {
        if (!draftActiveForCurrentTarget) {
          draftActiveForCurrentTarget = true;
        }
        saveCurrentDraft();
      });
      nudgeInput.addEventListener("keydown", (event) => {
        if ((event.ctrlKey || event.metaKey) && event.key === "Enter") {
          event.preventDefault();
          submitNudge();
          return;
        }
        if (event.key === "Enter" && !event.shiftKey && !event.isComposing) {
          event.preventDefault();
          submitNudge();
        }
      });
    }
    if (nudgeSendBtn) {
      nudgeSendBtn.addEventListener("click", (event) => {
        event.preventDefault();
        submitNudge();
      });
    }

    if (createWorkspaceInput) {
      createWorkspaceInput.addEventListener("input", updateCreateWorkspaceHint);
    }
    if (createAutopilotInput) {
      createAutopilotInput.addEventListener("change", () => {
        selectedAutopilot = Boolean(createAutopilotInput.checked);
        renderCreateAutopilotControls();
      });
    }
    if (createCancelBtn) {
      createCancelBtn.addEventListener("click", () => createDialog?.close());
    }
    if (createSubmitBtn) {
      createSubmitBtn.addEventListener("click", submitCreateDialog);
    }
    if (createDialog) {
      createDialog.addEventListener("keydown", (event) => {
        if ((event.ctrlKey || event.metaKey) && event.key === "Enter") {
          event.preventDefault();
          submitCreateDialog();
        }
      });
      createDialog.addEventListener("close", () => {
        if (!isOpen()) {
          focusActiveTerminal();
        }
      });
    }

    if (handoffPromptInput) {
      handoffPromptInput.addEventListener("input", () => {
        if (handoffTarget) {
          handoffTarget.promptEdited = true;
        }
      });
    }
    if (handoffRefreshBtn) {
      handoffRefreshBtn.addEventListener("click", refreshHandoffPreview);
    }
    if (handoffCancelBtn) {
      handoffCancelBtn.addEventListener("click", () => {
        pendingHandoffSubmission = null;
        pendingHandoffPromptLoad = null;
        handoffTarget = null;
        handoffDialog?.close();
      });
    }
    if (handoffSubmitBtn) {
      handoffSubmitBtn.addEventListener("click", submitHandoffDialog);
    }
    if (handoffDialog) {
      handoffDialog.addEventListener("keydown", (event) => {
        if ((event.ctrlKey || event.metaKey) && event.key === "Enter") {
          event.preventDefault();
          submitHandoffDialog();
        }
      });
      handoffDialog.addEventListener("close", () => {
        pendingHandoffSubmission = null;
        pendingHandoffPromptLoad = null;
        handoffTarget = null;
        if (!isOpen()) {
          focusActiveTerminal();
        }
      });
    }

    function handleEscapeKey() {
      if (isDialogOpen() || !isOpen()) {
        return false;
      }
      if (document.activeElement === nudgeInput) {
        nudgeInput.blur();
        return true;
      }
      closePanel();
      return true;
    }

    window.addEventListener("moe-ui-event", (event) => {
      const detail = event.detail;
      if (!detail || typeof detail !== "object") {
        return;
      }
      if (detail.event === "openDiscussion" && detail.discussionId) {
        const quoted = (typeof detail.quotedText === "string" && detail.quotedText.length > 0)
          ? {
              text: detail.quotedText,
              sourceLabel: typeof detail.quotedSource === "string" ? detail.quotedSource : "",
              language: typeof detail.quotedLanguage === "string" ? detail.quotedLanguage : "",
            }
          : null;
        openDiscussion(detail.discussionId, { localInitiated: false, quoted });
        return;
      }
      if (detail.event === "discussionProgress" && detail.discussionId) {
        if (openId === detail.discussionId && activeDetail &&
            activeDetail.id === detail.discussionId) {
          if (detail.activeTurnStartedAtMs !== undefined && detail.activeTurnStartedAtMs !== null) {
            activeDetail.activeTurnStartedAtMs = detail.activeTurnStartedAtMs;
          }
          activeDetail.liveStepCount = Number(detail.liveStepCount || 0);
          activeDetail.liveActivity = typeof detail.liveActivity === "string"
            ? detail.liveActivity
            : "";
          activeDetail.liveRecentActivities = Array.isArray(detail.liveRecentActivities)
            ? detail.liveRecentActivities
            : [];
          if (detail.liveUpdatedAtMs !== undefined && detail.liveUpdatedAtMs !== null) {
            activeDetail.liveUpdatedAtMs = detail.liveUpdatedAtMs;
          }
          renderBanner();
        }
        return;
      }
      if (detail.event === "discussionHandoffResult") {
        if (!pendingHandoffSubmission || detail.requestId !== pendingHandoffSubmission.requestId) {
          return;
        }
        pendingHandoffSubmission = null;
        if (detail.ok) {
          handoffTarget = null;
          if (handoffDialog && handoffDialog.open) {
            handoffDialog.close();
          }
        } else {
          setHandoffError(detail.error || "Handoff rejected by server.");
          syncHandoffDialogState();
        }
        return;
      }
      if (detail.event === "discussionNudgeResult") {
        if (!pendingNudgeSubmission || detail.requestId !== pendingNudgeSubmission.requestId) {
          return;
        }
        const pending = pendingNudgeSubmission;
        pendingNudgeSubmission = null;
        syncNudgeSubmitState();
        if (detail.ok) {
          const targetDecisions = decisionsMapFor(pending.discussionId);
          for (const decId of pending.answeredDecisionIds) {
            targetDecisions.delete(decId);
            if (openId === pending.discussionId) {
              activeDecisions.delete(decId);
            }
          }
          if (targetDecisions.size === 0) {
            selectedDecisionsByDiscussionId.delete(pending.discussionId);
          }
          // R11-M1: Reconcile accepted nudge against active textarea AND parked draft
          // independently so an external return to the originating discussion never leaves a
          // stale already-accepted draft behind to be restored on explicit reselection.
          if (openId === pending.discussionId && nudgeInput &&
              nudgeInput.value === pending.submittedDraft) {
            nudgeInput.value = "";
          }
          if (draftsByDiscussionId.get(pending.discussionId) === pending.submittedDraft) {
            draftsByDiscussionId.delete(pending.discussionId);
          }
          if (pending.unansweredCustomIds.length > 0) {
            setComposerNotice(
              `Custom decision(s) ${pending.unansweredCustomIds.join(", ")} stayed open \u2014 type an answer to close them.`,
              pending.discussionId,
            );
          } else {
            setComposerNotice("", pending.discussionId);
          }
          if (openId === pending.discussionId) {
            renderComposerChips();
            renderBody();
          }
        } else {
          setComposerNotice(
            detail.error || "Nudge rejected by server; your draft has been preserved.",
            pending.discussionId,
          );
        }
        return;
      }
      if (detail.event === "discussionDetail" && detail.discussion) {
        const next = detail.discussion;
        if (handoffDialog && handoffDialog.open && handoffTarget &&
            handoffTarget.discussionId === next.id) {
          handoffTarget.latestDetail = next;
          if (Number(next.summaryRevision || 0) !== handoffTarget.summaryRevision) {
            handoffTarget.stale = true;
            syncHandoffDialogState();
          }
        }
        if (openId !== next.id) {
          return;
        }
        const prevTurns = activeDetail ? Number(activeDetail.turnCount || 0) : 0;
        const nextRev = Number(next.summaryRevision || 0);
        const sameDecisionRev = decisionsPagination.discussionId === next.id &&
          decisionsPagination.summaryRevision === nextRev;
        const incomingDecisions = Array.isArray(next.batchedUserDecisions)
          ? next.batchedUserDecisions
          : [];
        const totalDecisions = Number(next.totalBatchedUserDecisions ?? incomingDecisions.length);
        if (!sameDecisionRev) {
          resetDecisionsPagination(next.id, nextRev);
          if (pendingDecisionsRequest &&
              (pendingDecisionsRequest.discussionId !== next.id ||
               pendingDecisionsRequest.summaryRevision !== nextRev)) {
            pendingDecisionsRequest = null;
            decisionsLoading = false;
          }
          decisionsPagination.totalDecisions = totalDecisions;
          for (let i = 0; i < incomingDecisions.length; ++i) {
            const dec = incomingDecisions[i];
            recordDecisionPreviewBaseline(dec);
            if (dec && dec.id && !dec.optionsElided && !dec.optionsTruncated && !dec.textTruncated) {
              const norm = mergeDecisionOptions(null, dec, false);
              decisionsPagination.fullById.set(dec.id, norm);
              decisionsPagination.orderByIndex.set(i, dec.id);
              if (!norm.optionsElided && !norm.optionsTruncated && !norm.textTruncated) {
                decisionsPagination.coveredIndices.add(i);
              }
            }
          }
          const cursor = computeDecisionsCursor(totalDecisions);
          decisionsPagination.nextIndex = cursor.fromIndex;
          decisionsPagination.nextOptionIndex = cursor.fromOptionIndex;
          decisionsPagination.nextField = cursor.fromField || "";
          decisionsPagination.nextByteOffset = cursor.fromByteOffset || 0;
          decisionsPagination.hasMore = Boolean(next.decisionsTruncated) || cursor.hasMore;
          activeDetail = next;
        } else {
          // R6-H3: Preserve already-loaded decision coverage and in-flight page requests across
          // concurrent same-revision detail refreshes!
          decisionsPagination.totalDecisions = Math.max(
            decisionsPagination.totalDecisions,
            totalDecisions,
          );
          for (let i = 0; i < incomingDecisions.length; ++i) {
            const dec = incomingDecisions[i];
            recordDecisionPreviewBaseline(dec);
            if (dec && dec.id && !dec.optionsElided && !dec.optionsTruncated && !dec.textTruncated &&
                !decisionsPagination.fullById.has(dec.id)) {
              const norm = mergeDecisionOptions(null, dec, false);
              decisionsPagination.fullById.set(dec.id, norm);
              decisionsPagination.orderByIndex.set(i, dec.id);
              if (!norm.optionsElided && !norm.optionsTruncated && !norm.textTruncated) {
                decisionsPagination.coveredIndices.add(i);
              }
            }
          }
          const mergedDecisions = rebuildPaginatedDecisions(incomingDecisions);
          const cursor = computeDecisionsCursor(decisionsPagination.totalDecisions);
          decisionsPagination.nextIndex = cursor.fromIndex;
          decisionsPagination.nextOptionIndex = cursor.fromOptionIndex;
          decisionsPagination.nextField = cursor.fromField || "";
          decisionsPagination.nextByteOffset = cursor.fromByteOffset || 0;
          decisionsPagination.hasMore = cursor.hasMore;
          activeDetail = {
            ...next,
            batchedUserDecisions: mergedDecisions,
            totalBatchedUserDecisions: decisionsPagination.totalDecisions,
            decisionsTruncated: decisionsPagination.hasMore,
          };
        }
        const effectiveDecisions = Array.isArray(activeDetail.batchedUserDecisions)
          ? activeDetail.batchedUserDecisions
          : [];
        const byId = new Map(effectiveDecisions.map((d) => [d.id, d]));
        const changedIds = [];
        const reconcileMap = (map, recordChanges) => {
          if (!map) {
            return;
          }
          for (const [id, entry] of Array.from(map.entries())) {
            const matched = byId.get(id);
            if (matched) {
              if (reconcileSelectedDecisionOption(map, id, entry, matched) && recordChanges) {
                changedIds.push(id);
              }
            } else if (!activeDetail.decisionsTruncated) {
              // Only prune missing decision IDs when the detail contains the full decision list.
              map.delete(id);
            }
          }
        };
        reconcileMap(activeDecisions, true);
        if (draftActiveForCurrentTarget) {
          saveCurrentDraft();
        } else {
          reconcileMap(selectedDecisionsByDiscussionId.get(next.id), false);
        }
        if (changedIds.length > 0) {
          setComposerNotice(
            `Options changed for ${changedIds.join(", ")} \u2014 please reselect your answer.`,
            next.id,
          );
        }
        if (transcriptExpanded && Number(next.turnCount || 0) > prevTurns &&
            transcriptState.discussionId === next.id && !transcriptLoading) {
          requestTranscriptPage(
            transcriptState.nextIndex,
            transcriptState.nextProseByteOffset,
            transcriptState.nextAuxContinuation,
            transcriptState.nextAuxByteOffset,
          );
        }
        renderAll();
        return;
      }
      if (detail.event === "discussionHandoffPromptPage" && detail.discussionId) {
        if (!pendingHandoffPromptLoad ||
            detail.discussionId !== pendingHandoffPromptLoad.discussionId ||
            detail.requestId !== pendingHandoffPromptLoad.requestId) {
          return;
        }
        const pendingLoad = pendingHandoffPromptLoad;
        const hasPageRev = detail.summaryRevision !== undefined &&
          Number.isInteger(Number(detail.summaryRevision)) &&
          Number(detail.summaryRevision) >= 0;
        const pageRev = hasPageRev ? Number(detail.summaryRevision) : -1;
        const revMatches = pendingLoad.summaryRevision > 0
          ? (hasPageRev && pageRev === pendingLoad.summaryRevision)
          : (!hasPageRev || pageRev === 0);
        const pageOffset = detail.byteOffset === undefined ? 0 : Number(detail.byteOffset);
        const pageField = String(detail.field || "");
        const rawTotalBytes = detail.totalBytes === undefined ? 0 : Number(detail.totalBytes);
        const totalBytesValid = Number.isInteger(rawTotalBytes) && rawTotalBytes >= 0;
        const expectedTotalBytes = pendingLoad.expectedTotalBytes === null
          ? rawTotalBytes
          : pendingLoad.expectedTotalBytes;
        const chunkText = typeof detail.chunk === "string" ? detail.chunk : "";
        const expectedNextOffset = pageOffset + utf8ByteLength(chunkText);
        const reportedNextOffset = detail.nextByteOffset === undefined
          ? 0
          : Number(detail.nextByteOffset);
        const offsetValid = Number.isInteger(pageOffset) &&
          pageOffset === pendingLoad.nextByteOffset &&
          Number.isInteger(reportedNextOffset) &&
          reportedNextOffset === expectedNextOffset;
        const failPromptLoad = (errMsg, markStale) => {
          pendingHandoffPromptLoad = null;
          if (handoffTarget && handoffTarget.discussionId === pendingLoad.discussionId) {
            handoffTarget.promptLoading = false;
            handoffTarget.promptIncomplete = true;
            if (markStale) {
              handoffTarget.stale = true;
            }
            setHandoffError(errMsg);
            syncHandoffDialogState();
          }
          sendDiscussionAction({ action: "refreshDetail", discussionId: pendingLoad.discussionId });
        };
        if (detail.staleRevision || !revMatches || pageField !== pendingLoad.field ||
            !totalBytesValid || rawTotalBytes !== expectedTotalBytes || !offsetValid) {
          failPromptLoad("Discussion changed while loading full prompt; click Refresh Preview.", true);
          return;
        }
        const nextChunks = pendingLoad.chunks.concat([chunkText]);
        if (detail.hasMore) {
          if (expectedNextOffset <= pageOffset || expectedNextOffset >= expectedTotalBytes) {
            failPromptLoad("Unable to load complete handoff prompt; click Refresh Preview.", true);
            return;
          }
          requestHandoffPromptPage(
            pendingLoad.discussionId,
            pendingLoad.summaryRevision,
            pendingLoad.field,
            expectedNextOffset,
            nextChunks,
            expectedTotalBytes,
          );
          return;
        }
        const fullPrompt = nextChunks.join("");
        if (expectedNextOffset !== expectedTotalBytes ||
            utf8ByteLength(fullPrompt) !== expectedTotalBytes) {
          failPromptLoad("Received incomplete handoff prompt; click Refresh Preview.", true);
          return;
        }
        pendingHandoffPromptLoad = null;
        if (handoffTarget &&
            handoffTarget.discussionId === pendingLoad.discussionId &&
            handoffTarget.summaryRevision === pendingLoad.summaryRevision) {
          handoffTarget.promptLoading = false;
          handoffTarget.promptIncomplete = false;
          handoffTarget.exactLoadedPrompt = fullPrompt;
          handoffTarget.promptEdited = false;
          if (handoffPromptInput) {
            handoffPromptInput.value = fullPrompt;
            handoffTarget.initialTextareaValue = handoffPromptInput.value;
          } else {
            handoffTarget.initialTextareaValue = fullPrompt;
          }
          setHandoffError("");
          syncHandoffDialogState();
        }
        return;
      }
      if (detail.event === "discussionDecisionsPage" && detail.discussionId) {
        const fromIdx = Number(detail.fromIndex ?? 0);
        const fromOptIdx = Number(detail.fromOptionIndex ?? 0);
        const fromField = String(detail.fromField ?? "");
        const fromByteOffset = Number(detail.fromByteOffset ?? 0);
        if (!pendingDecisionsRequest || detail.discussionId !== openId ||
            detail.requestId !== pendingDecisionsRequest.requestId) {
          return;
        }
        const expectedReq = pendingDecisionsRequest;
        const hasPageRev = detail.summaryRevision !== undefined &&
          Number.isInteger(Number(detail.summaryRevision)) &&
          Number(detail.summaryRevision) >= 0;
        const pageRev = hasPageRev ? Number(detail.summaryRevision) : -1;
        const cursorMismatch = fromIdx !== expectedReq.fromIndex ||
          fromOptIdx !== expectedReq.fromOptionIndex ||
          fromField !== String(expectedReq.fromField || "") ||
          fromByteOffset !== Number(expectedReq.fromByteOffset || 0);
        const revMatches = expectedReq.summaryRevision > 0
          ? (hasPageRev && pageRev === expectedReq.summaryRevision)
          : (!hasPageRev || pageRev === 0);
        const revisionMismatch = Boolean(detail.staleRevision) ||
          cursorMismatch ||
          !revMatches ||
          (activeDetail && Number(activeDetail.summaryRevision || 0) !== expectedReq.summaryRevision);
        if (revisionMismatch) {
          pendingDecisionsRequest = null;
          decisionsLoading = false;
          resetDecisionsPagination(openId, 0);
          if (activeDetail && activeDetail.id === detail.discussionId) {
            activeDetail = {
              ...activeDetail,
              decisionsTruncated: true,
              batchedUserDecisions: (Array.isArray(activeDetail.batchedUserDecisions)
                ? activeDetail.batchedUserDecisions
                : []).map((d) => ({
                  ...d,
                  optionsElided: true,
                  optionsTruncated: true,
                  textTruncated: true,
                  loadedFromDecisionsPage: false,
                })),
            };
          }
          setComposerNotice("Decision options changed while loading \u2014 refreshing...", openId);
          sendDiscussionAction({ action: "refreshDetail", discussionId: openId });
          renderBody();
          return;
        }
        pendingDecisionsRequest = null;
        decisionsLoading = false;
        if (activeDetail && activeDetail.id === detail.discussionId) {
          const incoming = Array.isArray(detail.decisions) ? detail.decisions : [];
          const serverNextIdx = Number(detail.nextIndex ?? (fromIdx + incoming.length));
          const serverNextOptIdx = Number(detail.nextOptionIndex ?? 0);
          const serverNextField = String(detail.nextField ?? "");
          const serverNextByteOffset = Number(detail.nextByteOffset ?? 0);
          const totalDecisions = Number(detail.totalDecisions ?? activeDetail.totalBatchedUserDecisions ?? incoming.length);
          const serverHasMore = Boolean(detail.hasMore);
          const mergedEntries = [];
          let anyInconsistent = false;

          // R12-H1 + R12-M1: Validate cursor range, field ownership, and legal field-start vs
          // mid-field continuation transitions BEFORE committing any merged decisions.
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
            const prevDec = decisionsPagination.fullById.get(dec.id) || null;
            const previewBaseline = decisionsPagination.previewBaselineById.get(dec.id) || null;
            const merged = mergeDecisionOptions(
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
                // Advancing to the next whole option index on lastMerged.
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
                // Mid-field positive-offset byte continuation on lastMerged.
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
            resetDecisionsPagination(activeDetail.id, 0);
            activeDetail = {
              ...activeDetail,
              decisionsTruncated: true,
              batchedUserDecisions: (Array.isArray(activeDetail.batchedUserDecisions)
                ? activeDetail.batchedUserDecisions
                : []).map((d) => ({
                  ...d,
                  optionsElided: true,
                  optionsTruncated: true,
                  textTruncated: true,
                  loadedFromDecisionsPage: false,
                })),
            };
            setComposerNotice("Decision options changed while loading \u2014 refreshing...", activeDetail.id);
            sendDiscussionAction({ action: "refreshDetail", discussionId: activeDetail.id });
            renderComposerChips();
            renderBody();
            return;
          }
          const mergedIncoming = [];
          for (const { serverIdx, decId, merged } of mergedEntries) {
            decisionsPagination.fullById.set(decId, merged);
            decisionsPagination.orderByIndex.set(serverIdx, decId);
            const decisionComplete = !merged.optionsElided && !merged.optionsTruncated && !merged.textTruncated &&
              (serverIdx < serverNextIdx ||
               (serverIdx === serverNextIdx && serverNextOptIdx === 0 &&
                !serverNextField && serverNextByteOffset === 0));
            if (decisionComplete) {
              decisionsPagination.coveredIndices.add(serverIdx);
            }
            mergedIncoming.push(merged);
          }
          decisionsPagination.discussionId = activeDetail.id;
          decisionsPagination.summaryRevision = Number(activeDetail.summaryRevision || 0);
          decisionsPagination.totalDecisions = totalDecisions;
          if (serverNextOptIdx > 0 || serverNextField || serverNextByteOffset > 0) {
            decisionsPagination.nextIndex = serverNextIdx;
            decisionsPagination.nextOptionIndex = serverNextOptIdx;
            decisionsPagination.nextField = serverNextField;
            decisionsPagination.nextByteOffset = serverNextByteOffset;
            decisionsPagination.hasMore = true;
          } else {
            decisionsPagination.nextOptionIndex = 0;
            decisionsPagination.nextField = "";
            decisionsPagination.nextByteOffset = 0;
            const cursor = computeDecisionsCursor(totalDecisions);
            decisionsPagination.nextIndex = cursor.fromIndex;
            decisionsPagination.hasMore = Boolean(detail.hasMore) || cursor.hasMore;
          }
          const combined = rebuildPaginatedDecisions(activeDetail.batchedUserDecisions);
          activeDetail = {
            ...activeDetail,
            batchedUserDecisions: combined,
            totalBatchedUserDecisions: totalDecisions,
            decisionsTruncated: decisionsPagination.hasMore,
          };
          const changedIds = [];
          const reconcilePageMap = (map, recordChanges) => {
            if (!map) {
              return;
            }
            for (const dec of mergedIncoming) {
              const sel = map.get(dec.id);
              if (sel && reconcileSelectedDecisionOption(map, dec.id, sel, dec) && recordChanges) {
                changedIds.push(dec.id);
              }
            }
          };
          reconcilePageMap(activeDecisions, true);
          if (draftActiveForCurrentTarget) {
            saveCurrentDraft();
          } else {
            reconcilePageMap(selectedDecisionsByDiscussionId.get(activeDetail.id), false);
          }
          if (changedIds.length > 0) {
            setComposerNotice(
              `Options changed for ${changedIds.join(", ")} \u2014 please reselect your answer.`,
              activeDetail.id,
            );
          }
          renderComposerChips();
          renderBody();
        }
        return;
      }
      if (detail.event === "discussionTranscriptPage" && detail.discussionId) {
        const fromIdx = Number(detail.fromIndex ?? 0);
        const fromOff = Number(detail.fromProseByteOffset ?? 0);
        const fromAux = Boolean(detail.fromAuxContinuation);
        const fromAuxOff = Number(detail.fromAuxByteOffset ?? 0);
        if (!pendingTranscriptRequest || detail.discussionId !== openId ||
            detail.requestId !== pendingTranscriptRequest.requestId ||
            fromIdx !== pendingTranscriptRequest.fromIndex ||
            fromOff !== pendingTranscriptRequest.fromProseByteOffset ||
            fromAux !== Boolean(pendingTranscriptRequest.fromAuxContinuation) ||
            fromAuxOff !== Number(pendingTranscriptRequest.fromAuxByteOffset || 0)) {
          return;
        }
        pendingTranscriptRequest = null;
        transcriptLoading = false;
        transcriptRetryOnOpen = false;
        const incoming = Array.isArray(detail.turns) ? detail.turns : [];
        if (transcriptState.discussionId !== detail.discussionId ||
            (fromIdx === 0 && fromOff === 0 && !fromAux && fromAuxOff === 0)) {
          transcriptState = {
            discussionId: detail.discussionId,
            totalTurns: Number(detail.totalTurns ?? 0),
            nextIndex: Number(detail.nextIndex ?? incoming.length),
            nextProseByteOffset: Number(detail.nextProseByteOffset ?? 0),
            nextAuxContinuation: Boolean(detail.nextAuxContinuation),
            nextAuxByteOffset: Number(detail.nextAuxByteOffset ?? 0),
            hasMore: Boolean(detail.hasMore),
            turns: incoming.map((t) => ({ ...t })),
          };
        } else {
          for (const t of incoming) {
            const turnNum = Number(t.turnNumber);
            const existing = transcriptState.turns.find((cur) => Number(cur.turnNumber) === turnNum);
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
              transcriptState.turns.push({ ...t });
            }
          }
          transcriptState.totalTurns = Number(detail.totalTurns ?? transcriptState.turns.length);
          transcriptState.nextIndex = Number(detail.nextIndex ?? transcriptState.turns.length);
          transcriptState.nextProseByteOffset = Number(detail.nextProseByteOffset ?? 0);
          transcriptState.nextAuxContinuation = Boolean(detail.nextAuxContinuation);
          transcriptState.nextAuxByteOffset = Number(detail.nextAuxByteOffset ?? 0);
          transcriptState.hasMore = Boolean(detail.hasMore);
        }
        transcriptLoadedTurnCount = Math.max(
          transcriptLoadedTurnCount,
          transcriptState.turns.length,
        );
        renderBody();
        if (pendingScrollTurnNumber !== null) {
          const found = transcriptState.turns.some(
            (t) => Number(t.turnNumber) === pendingScrollTurnNumber,
          );
          if (found) {
            const targetTurn = pendingScrollTurnNumber;
            pendingScrollTurnNumber = null;
            scrollToTurnElement(targetTurn);
          } else if (transcriptState.hasMore) {
            requestTranscriptPage(
              transcriptState.nextIndex,
              transcriptState.nextProseByteOffset,
              transcriptState.nextAuxContinuation,
              transcriptState.nextAuxByteOffset,
            );
          } else {
            pendingScrollTurnNumber = null;
          }
        }
      }
    });

    document.addEventListener("visibilitychange", () => {
      if (document.visibilityState === "visible") {
        maybeMarkSeen();
      }
    });
    window.addEventListener("focus", maybeMarkSeen);

    function applyAgentQueueStatus(queue) {
      if (!queue || typeof queue !== "object") {
        return;
      }
      if (queue.sessionsTruncated && typeof queue.openDiscussionId !== "string") {
        return;
      }
      const serverOpenId = typeof queue?.openDiscussionId === "string" &&
          queue.openDiscussionId.length > 0
        ? queue.openDiscussionId
        : null;

      if (serverOpenId !== null && serverOpenId !== openId) {
        openDiscussion(serverOpenId, { localInitiated: false });
        return;
      }
      if (serverOpenId === null && openId !== null) {
        saveCurrentDraft();
        openId = null;
        activeDetail = null;
        deactivateCurrentDraftAndBlur();
        syncPanelVisibility();
        focusActiveTerminal();
        return;
      }
      if (openId !== null && Array.isArray(queue?.sessions)) {
        const row = queue.sessions.find((s) => s.kind === "discussion" && s.id === openId);
        if (row && activeDetail &&
            (Number(row.summaryRevision || 0) !== Number(activeDetail.summaryRevision || 0) ||
             Number(row.turnCount || 0) !== Number(activeDetail.turnCount || 0) ||
             row.state !== activeDetail.state)) {
          sendDiscussionAction({ action: "refreshDetail", discussionId: openId });
        }
      }
      syncPanelVisibility();
    }

    function onSocketClose() {
      if (pendingTranscriptRequest !== null || transcriptLoading) {
        transcriptRetryOnOpen = true;
      }
      transcriptLoading = false;
      pendingTranscriptRequest = null;
      decisionsLoading = false;
      pendingDecisionsRequest = null;
      if (pendingHandoffPromptLoad !== null) {
        pendingHandoffPromptLoad = null;
        if (handoffTarget && handoffTarget.promptLoading) {
          handoffTarget.promptLoading = false;
          handoffTarget.promptIncomplete = true;
          setHandoffError("Disconnected while loading complete prompt; click Refresh Preview once reconnected.");
          syncHandoffDialogState();
        }
      }
      lastAckedRevisionById.clear();
      if (pendingHandoffSubmission) {
        pendingHandoffSubmission = null;
        setHandoffError("Disconnected before handoff confirmation; retry once reconnected.");
        syncHandoffDialogState();
      }
      if (pendingNudgeSubmission) {
        const pendingDiscId = pendingNudgeSubmission.discussionId;
        pendingNudgeSubmission = null;
        syncNudgeSubmitState();
        setComposerNotice(
          "Disconnected before nudge confirmation; your draft has been preserved.",
          pendingDiscId,
        );
      }
    }

    function onSocketOpen() {
      lastAckedRevisionById.clear();
      if (openId !== null) {
        sendDiscussionAction({ action: "refreshDetail", discussionId: openId });
        maybeMarkSeen();
        const needsTranscriptRetry = transcriptExpanded &&
          transcriptState.discussionId === openId && !transcriptLoading &&
          (transcriptRetryOnOpen || transcriptState.turns.length === 0 ||
           transcriptState.nextProseByteOffset > 0 || transcriptState.nextAuxContinuation);
        if (needsTranscriptRetry) {
          transcriptRetryOnOpen = false;
          requestTranscriptPage(
            transcriptState.nextIndex,
            transcriptState.nextProseByteOffset,
            transcriptState.nextAuxContinuation,
            transcriptState.nextAuxByteOffset,
          );
        }
      }
    }

    return {
      isOpen,
      isDialogOpen,
      focusInPanel,
      openDiscussionId,
      openCreateDialog,
      openDiscussion,
      quoteIntoDiscussion,
      closePanel,
      handleEscapeKey,
      applyAgentQueueStatus,
      onSocketOpen,
      onSocketClose,
      syncPanelVisibility,
    };
  }
)JS";
}

}  // namespace moe::bridge
