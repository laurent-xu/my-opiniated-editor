# Multi-Provider Discussions And Coding Review

## Status

This document records the agreed product and technical direction as of
2026-12-13, developed through a live Antigravity (`agy`) + Codex design
ping-pong with user steering. It is concrete enough for `/goal` sessions to
implement in incremental, tested slices.

## Goal

Make multi-provider collaboration (`Agy + Codex` today, `Claude Code` next) a
first-class MOE workflow for developing MOE **and any other project**:

- Let two providers ping-pong on architecture, simplicity, and tradeoffs before
  coding, converging on a crisp, actionable brief.
- Keep the human user out of the bottleneck: defer and batch product decisions
  while providers keep working through all unblocked design and review topics.
- Surface an executive-first summary (settled brief, batched decisions, and a
  short curated trail attributing who proposed what and the key compromises)
  instead of forcing the user to read raw multi-turn transcripts.
- Loop naturally after every user nudge: providers keep discussing until they
  reach agreement again before reporting back.
- Carry the same pushback-and-nudge workflow into coding: one live interactive
  implementer edits code and runs tests in the tray's workspace, while the
  other provider reviews diff snapshots, challenges complexity/bugs, and
  exchanges structured replies with the live implementer.
- Stay project-agnostic: work in any git repository or worktree tray (and in
  non-git directories for design-only discussions), with zero MOE-specific or
  Bazel-specific assumptions and zero untracked files dropped into project
  working trees.

## Non-Goals (v1)

- Do not maintain native persistent headless sessions across discussion turns
  (`codex exec resume`, `agy --resume`) or rely on headless-to-interactive
  resume in v1. Revisit only if profiling shows duplicate repo exploration
  dominates latency despite `path:line` reference replay.
- Do not add heterogeneous non-PTY leaves to `PaneLayout`. Keep `Pane`,
  `Tray`, `PaneLayout`, and `PaneViewProtocol` pure PTY terminals.
- Do not scrape interactive agent terminals to read implementer prose or infer
  convergence.
- Do not add `@provider` routing, 3-way simultaneous scheduling, or configurable
  round-budget knobs before the 2-provider default feels limiting.
- Do not auto-trigger coding reviews on every `Stop` event in v1; start with a
  manual checkpoint trigger and add opt-in auto-review only after verifying
  real CLI reply permissions.
- Do not build a general plugin system. Add direct Codex, Antigravity (`agy`),
  and Claude Code adapters behind one provider-neutral turn interface.

## Workspace Objects And Queue Integration

A **Discussion** is a parent-owned workspace object tied to a tray:

- **Tray**: any worktree tray or anonymous directory tray (MOE or any external
  project).
- **Discussion**: identified by a strong `DiscussionId`, storing the topic,
  ordered participants (v1: proposer + reviewer from `{Codex, Agy, Claude}`),
  canonical turn log, current brief, curated trail, batched user decisions,
  optional bound live implementer `AgentSessionId`, and latest coding review
  checkpoint.
- **Queue Destination**: `AgentSessionLocation` currently requires a `PaneId`
  (`src/parent/agent/agent_session.h`). Extend the queue navigation boundary
  with a tagged destination (`PaneTarget | DiscussionTarget`) rather than
  inventing fake `PaneId` values.

Discussions appear as rows in the existing Agent Queue (`Hold Esc + Q`),
footer attention counts (`Agents | Working | Action | Unread`), mobile queue
list, and `Hold Esc + J` quick-jump cycle, using the same A/B/C/D state model:

| State | Meaning for a Discussion |
| --- | --- |
| A (`Action`) | Batched product/scope decisions remain after unblocked work is exhausted, or an operational failure/interruption prevents further useful work |
| B (`Unread`) | Burst or coding review finished (`Verified` or `Recommendation with dissent`) and the latest summary has not been rendered in a visible thread |
| C (`Working`) | One headless turn or coding review pass is currently in flight |
| D (`Idle`) | Latest summary has been seen and no turn is running |
| Archived | Explicitly archived, tray removed, or idle-expired per queue policy |

Seen semantics match `plan/product/agent-session-queue.md`: a `B` discussion
transitions to `D` only when its latest reply/summary is rendered in a visible
discussion view (not when listed in the queue side pane or while the browser
tab is hidden). Opening an `A` discussion leaves it in `A` until the user
responds, retries, or dismisses the blocker.

## Execution Model (One-Shot Headless Turns + Replay)

The C++ parent owns the discussion thread and executes at most **one**
subprocess at a time per discussion inside the tray's workspace directory.

Each turn is a one-shot, read-only headless invocation that receives:

1. The original topic and workspace context (repo root / directory).
2. Explicit user decisions and nudges so far.
3. The current brief (if any), previous turn summary, and cited `path:line`
   evidence references so the next one-shot turn jumps directly to relevant
   files instead of repeating broad repo sweeps.
4. Role instructions (proposer vs. reviewer) and the required structured
   response block.

### Verified Provider Adapter Contracts

All adapters run read-only during design and coding review, capture both
`stdout` and `stderr`, enforce a configurable turn timeout, and normalize
results into one provider-neutral `DiscussionTurnResult`.

- **Codex (`codex`)** (verified against `codex-cli 0.177.3`):
  - Command:
    `codex exec --sandbox read-only --ephemeral -C <workspace_dir> --json -c 'approval_policy="never"' -o <last_message_file> -`
  - When the tray workspace is **not** a Git repository (design-only
    discussions in non-Git directories), pass `--skip-git-repo-check` so
    `codex exec` does not reject the workspace.
  - Prompt is supplied on `stdin` (`-`), avoiding `MAX_ARG_STRLEN` limits.
  - `--ephemeral` avoids polluting the user's `codex resume` history with
    internal discussion turns.
  - `-c 'approval_policy="never"'` is required because `codex exec` rejects
    approval requests immediately if user config defaults to human approval.
  - Note for future profiling: if native resume is ever tested later,
    `--sandbox read-only` must precede the `resume` subcommand.
- **Antigravity (`agy`)** (verified against `agy 1.5.21`):
  - Command:
    `agy --mode plan --output-format stream-json --print-timeout <duration> -p <prompt>`
    (with session-scoped `--settings` read-only permission rules verified before
    shipping).
  - Do **not** pass `--disable-slash-commands`: `--mode plan` depends on system
    slash-command expansion and prints a warning + becomes a no-op if disabled.
  - `-p` takes a non-empty prompt value as its flag argument (it rejects empty
    prompts). When a replayed prompt exceeds `MAX_EXECVE_AGENT_PROMPT_BYTES`,
    use MOE's private `0600` prompt-file pattern (`agent_resume_command.cc`) or
    verified `stream-json` stdin framing.
  - Do **not** rely on `--json-schema` with `--mode plan` in v1 (live probe
    observed >60s hang when combined).
  - `agy` headless mode can soft-deny an unapproved tool, emit a notice to
    `stderr`, and still exit `0`. Capture `stderr` on every turn: surface
    incidental denials in turn details, and escalate to `A (Needs action)` when
    a denial blocks completing the turn.
- **Claude Code (`claude`)** (drop-in adapter when subscription is added):
  - Command:
    `claude -p --output-format json --permission-mode plan`
  - Uses the exact same stdin/prompt-file delivery and structured response
    parser; no core discussion engine changes required.

### Structured Turn Output (Provider-Neutral)

Rather than relying on provider-specific `--output-schema` / `--json-schema`
flags, every turn ends with one compact fenced JSON block parsed by the C++
parent (with one automatic format-repair retry on parse failure before marking
an operational error):

- `verdict`: `"PROPOSAL"` (initial turn), `"AGREED"`, or `"PUSHBACK"`.
- `hard_blocked`: boolean (`true` only when no further useful work can proceed
  without user input or operational recovery).
- `brief`: concise current design brief / recommendation (present on proposal
  and revision turns).
- `points`: list of key decision points in the current brief, each with a
  stable `point_id`, monotonic `revision` (incremented on any material change
  to that recommendation), `title`, and `recommendation`. Listing a point in
  the brief does not by itself count as provider support.
- `point_stances`: explicit per-provider stances keyed by `(point_id,
  revision)` with `stance` (`"support"` or `"dissent"`), a one-line
  `rationale` (for `"dissent"`, stating what the provider prefers and why),
  and optional `alternative` when proposing a different option for an existing
  point. A provider may also raise a new point (`new_points`) on a critique
  turn. No separate `supports_other` boolean is used (redundant with two
  providers and ambiguous with three).
- `disputed_decision`, `evidence`, `resolution_condition`: required on
  `PUSHBACK` turns so critique stays concrete and anti-sycophantic.
- `refs`: list of `path:line` workspace files inspected.
- `working_assumptions`: explicit assumptions carried forward so unblocked work
  keeps moving.
- `deferred_user_decisions`: batched product/UX/scope questions with `options`
  and `recommendation` (kept empty for pure technical choices).
- `trail`: up to 5 curated bullets (each with `title`, `attribution`, `summary`,
  and source turn numbers) drafted by the brief author and fact-checked/pruned
  by the reviewer before returning `AGREED`.

## Convergence Loop And Anti-Sycophancy Rules

Both the initial topic and every user nudge run through **one unified bounded
convergence loop**:

1. **Initial burst**:
   - Turn 1 (**Proposer**): propose the smallest viable, simplest design, state
     its **most fragile assumption**, cite `path:line` evidence, and list any
     working assumptions.
   - Turn 2 (**Reviewer**): inspect the cited code and return either `AGREED`
     or `PUSHBACK` with a concrete counterexample, a simpler alternative, or
     supporting evidence.
   - If `PUSHBACK`, Proposer revises or counters with evidence -> Reviewer
     re-checks.
2. **Sign-off invariant**:
   - `AGREED` means the reviewer explicitly signs off on the **exact current
     brief** and verifies the curated trail for accuracy and fair attribution.
   - Marking a brief **`Verified`** requires both reviewer `AGREED` **and**
     explicit `support` from every participating provider on every current
     decision point `(point_id, revision)` inside the brief (no red
     `Controversial` or neutral `Pending` brief points). Any newly raised
     questions remain `Pending` outside the signed-off brief for a follow-up
     burst.
   - Any material change to the brief or a decision recommendation increments
     its `revision`, invalidating prior stances and requiring fresh sign-off
     before earning **`Verified`**.
3. **Bounds (no runaway loops)**:
   - Hard ceiling: **6 turns per burst**.
   - Diminishing-returns early stop: stop before the ceiling when a full
     proposer/reviewer exchange introduces no new codebase evidence and no new
     viable alternative.
4. **User nudge loop**:
   - On an idle thread (`B` or `D`), submitting a nudge appends the user's
     message and starts the exact same convergence loop until agreement or
     bound. The provider who **did not speak last** responds first so the user
     immediately gets the other perspective before the brief is updated and
     re-verified.
   - During an active burst (`C`), a user nudge is appended immediately and
     included in the next undispatched turn. If the running turn ends the
     burst while queued nudges have not yet been addressed, MOE automatically
     starts one bounded follow-up burst for those queued nudges unless the
     discussion is paused.
   - **Pause** lets the currently running subprocess finish cleanly and holds
     dispatch of the next turn. **Cancel** terminates the in-flight subprocess
     safely and leaves the prior committed turns intact.

## Keeping The User Out Of The Bottleneck

The user is the most expensive resource in the loop. Every discussion follows a
strict **defer-and-batch** policy:

- **Finish unblocked work first**: never pause after Turn 2 critique or stall
  on Question #1 while other parts of the architecture or review can still be
  designed. Record explicit working assumptions, finish the rest of the burst,
  and batch only the product/scope questions that still matter at the end.
- **Exact escalation bar**:
  - **`Verified` -> `B (Unread)`**: Full sign-off invariant is met (reviewer
    returned `AGREED` on the exact current brief **and** every participant
    emitted explicit `support` on every current decision point `(point_id,
    revision)` in the brief), and no batched user decisions block proceeding.
  - **`Recommendation with dissent` / unverified checkpoint -> `B (Unread)`**:
    A pure technical split (no change to user-facing UX, scope, security, or
    irreversible external contracts) hit the 6-turn cap or diminishing returns.
    Providers select the **simpler, more reversible** option as the default
    recommendation, record any dissenting concern in a curated trail bullet,
    and land in `B` without nagging the user with `Action required`. Any point
    with recorded dissent is shown in **Red (`Controversial`)**; if a capped
    burst ends with missing stances and no dissent, it still lands in `B` with
    those points shown as neutral **`Pending`** and the brief left unverified.
  - **`Needs action` -> `A (Action)`**: Reserved strictly for:
    1. Batched product/UX/scope/risk-tolerance decisions that code inspection
       alone cannot settle (emitted only once remaining unblocked work is done).
    2. Operational failures (auth error, blocking tool denial, malformed output
       after retry, or interrupted turn across parent restart) that prevent
       further useful work. Non-blocking incidental warnings are recorded in
       turn diagnostics while work continues.

## Executive-First UX And Curated Decision Trail

### Surface

- **Desktop**: a collapsible parent-owned browser side/overlay panel tied to
  the active tray (same architectural pattern as the existing File Search side
  pane and Agent Prompt Composer in `src/bridge/browser/browser_side_panels_js.cc`),
  leaving terminal panes untouched underneath.
- **Mobile PWA**: a dedicated thread view opened by tapping the discussion row
  in the mobile Agent Queue.
- **Entry**: start from **New discussion** in the Agent Queue side pane or the
  existing Agent Prompt Composer (choosing topic and participants, default
  `Agy + Codex`). Do **not** bind `Hold Esc + D` because `Hold Esc + D` removes
  a worktree in the Worktrees overlay (`src/bridge/browser/browser_client_js.cc`).

### Default View (Summary First)

The user sees the highest-signal view first, with raw turns collapsed behind a
toggle (`Show full transcript (N turns)`):

1. **Header**: status badge (`Working`, `Verified`, `Recommendation with dissent`,
   `Needs action`), participants, tray/project label, and actions (`Reply`,
   `Pause`/`Cancel`, `Hand off`, `Review diff`, `Archive`).
2. **Current Brief And Per-Point Stance Breakdown**: the settled
   recommendation, explicit working assumptions, `path:line` references, and a
   scannable per-point stance list computed deterministically by the C++ parent
   from each provider's explicit stances on the current `(point_id, revision)`
   (requiring zero extra voting turns after the 6-turn ceiling):
   - **Ordering**: **Controversial** first, then **Pending**, then **Agreed**,
     so contentious items jump out immediately.
   - **Red (`Controversial`)**: any participant recorded `dissent` on the
     current `(point_id, revision)` (stays red even if another participant's
     stance is pending). Shows each provider's name, stance, and one-line
     rationale; if the reviewer proposed a new alternative on the final turn,
     the original point is red (`Controversial`), the alternative is shown
     alongside it, and the proposer's stance on that alternative is labeled
     `Pending`.
   - **Neutral (`Pending`)**: no dissent is recorded on the current revision,
     but at least one participant has not yet emitted an explicit stance on
     that `(point_id, revision)` (for example, a material revision invalidated
     an earlier stance, the burst was paused/interrupted, or a brand-new
     decision was raised on turn 6 showing who raised it for the next burst).
   - **Green (`Agreed`)**: every participating provider emitted explicit
     `support` on the exact current `(point_id, revision)`.
   - **Accessibility**: visible text labels (`Controversial`, `Pending`,
     `Agreed`, plus provider name and stance) always accompany color; color
     alone never carries meaning. Scales naturally to 3+ providers when Claude
     joins.
3. **Batched Decisions Needed** (shown only when non-empty): each unresolved
   product choice with concrete options and a recommendation.
4. **Curated Decision Trail ("Key shifts & compromises")**: up to 5 bullets
   showing whose idea shifted the plan (including user nudges) and major
   disagreements before compromise, each linked to its source turn(s). Minor
   wording tweaks, implementation trivia, and non-material clarifications are
   deliberately omitted; the reviewer explicitly checks attribution and prunes
   noise before signing off.
5. **Composer**: single input box at the bottom to nudge or answer batched
   decisions.

## Coding Phase: One Implementer + Cross-Provider Review Loop

The same pushback-and-nudge discipline continues once coding starts, in MOE or
any other git repository.

### Handoff To Coding

1. From a settled discussion, the user clicks/selects **Hand off** and chooses
   the implementer (`Agy`, `Codex`, or later `Claude`).
2. MOE opens an **editable brief preview** containing the exact handoff prompt;
   pressing `Enter` launches a normal interactive agent pane in the discussion's
   tray seeded via `attach_agent_initial_prompt` (`src/parent/agent/agent_resume_command.cc`).
3. The Discussion records the bound live implementer `AgentSessionId` and
   designates the other participant as the **Reviewer**.

### Snapshot-Bound Diff Review

1. **Trigger**: In v1, the user triggers **Review diff** manually at any
   checkpoint (opt-in auto-review on `Stop` is deferred until live CLI reply
   permissions are verified).
2. **Repo-agnostic snapshot**: MOE computes a `DiscussionSnapshot` in the
   tray's git workspace (no Bazel hardcoding):
   - Selected base commit (reusing workspace diff base / `HEAD` / merge-base).
   - Fingerprint and captured diff contents covering staged changes, unstaged
     changes, and relevant untracked (non-ignored) files.
   - Available recent test/build output if provided or captured, without
     assuming any specific build tool.
3. **Reviewer pass and staleness guard**: MOE runs the Reviewer provider
   read-only against the captured snapshot diff, settled brief, and prior
   review context.
   - Both `Verified` verdicts **and** actionable findings apply **only** to
     that exact snapshot fingerprint. Before applying a `Verified` verdict or
     auto-pasting findings into the live implementer pane, MOE re-checks the
     working-tree fingerprint; if files changed while the review ran, MOE
     suppresses automatic paste, marks the review result stale, and requires a
     recheck.
4. **Actionable findings and user nudges -> Live Implementer pane**:
   - Never spawn a fresh stateless clone to "speak for" the live implementer.
   - Delivery into the live implementer's interactive pane via
     `enqueue_pane_paste` (`src/parent/workspace_parent_agent.cc`, which may
     submit `Enter`) MUST be gated on pane readiness in addition to snapshot
     freshness: auto-deliver only when the bound session is idle (`B` or `D`,
     not `Working` and not `Needs action` / approval prompt) and at a known
     clean input state. If the implementer is busy, waiting on approval, or
     prompt readiness is unknown (for example, holding an unsent user draft),
     keep the findings or nudge pending in the Discussion thread for explicit
     delivery rather than risking an accidental `Enter`.
   - Delivered payloads are stamped with the `checkpoint_id` and instructions
     on how to reply if pushing back. User nudges are also appended to the
     Discussion thread so the next reviewer pass sees the same steering.
5. **Structured Implementer Reply (`WorkspaceIpcChannel`) and loop bounds**:
   - Add one `review_reply` op on `WorkspaceIpcChannel`
     (`src/parent/ipc/workspace_ipc_wire.proto`) invoked through the inherited
     `"$MOE_WORKSPACE_HELPER" --review-reply` binary and `MOE_WORKSPACE_SOCKET`
     (`src/parent/workspace_parent.cc`), plus inherited `MOE_TRAY_KEY` and
     `MOE_PANE_ID`, so it works in external projects without assuming
     `workspace_parent` is on `PATH`.
   - Each reply is bound to `(session_id, checkpoint_id)` and carries:
     `kind` (`fixed | rebuttal | need_user`), concise `summary`, per-finding
     `finding_stances` keyed by `(finding_id, resolution_revision)` (each with
     `stance: support | dissent` and a one-line `rationale`), and optional
     `refs` / `tests_run`.
   - `rebuttal`: Reviewer evaluates the live implementer's reasoning and
     `finding_stances` against the current snapshot and either accepts the
     resolution or counters.
   - `fixed`: MOE records that the implementer reported a change, verifies the
     snapshot fingerprint changed, and runs a fresh review pass on the new
     snapshot.
   - `need_user`: enters the same defer-and-batch policy -- if independent
     unblocked coding or review work remains, record the question/assumption
     and keep moving; transition the Discussion to `A (Needs action)` once
     unblocked work is exhausted or the blocker prevents further progress.
   - **Review loop bounds, per-finding stances, and `Agreed` vs `Verified`**:
     apply the same **6-turn ceiling**, **diminishing-returns early stop**,
     and per-item stance rules to each coding review burst (counting reviewer
     passes plus structured implementer replies/rechecks) keyed by
     `(finding_id, resolution_revision)`. Keep two statuses distinct:
     - **Resolution agreement (`Agreed` vs `Controversial` vs `Pending`)**:
       whether both the reviewer and the live implementer explicitly `support`
       the finding's proposed resolution (for example, an accepted rebuttal or
       an agreed fix plan).
     - **Snapshot verification (`Verified`)**: whether the reviewer has
       actually inspected the current workspace snapshot after any code edit
       and confirmed the fix is cleanly applied. A `fixed` reply alone leaves
       verification `Pending` until the reviewer signs off on the new snapshot.
     At the burst limit, stop looping and surface unresolved findings in
     `B (Unread)` ordered **Red (`Controversial`)** for recorded dissent, then
     neutral **`Pending`** for missing stances or unverified fixes, then
     **Green (`Agreed`)**, without marking the snapshot `Verified`; reserve
     `A (Needs action)` for blockers that actually require user input.
6. **Sandbox-safe fallback behavior**:
   - Because `MOE_WORKSPACE_SOCKET` lives in `$XDG_RUNTIME_DIR` or `/tmp`, both
     Codex and Agy live panes must be tested under their normal sandbox
     permissions before assuming zero-friction IPC.
   - If the implementer's `Stop` hook fires with a **changed diff fingerprint**
     and no explicit IPC reply, MOE marks the checkpoint **Ready for manual
     recheck** (in v1, `Stop` does not auto-launch a review pass).
   - If `Stop` fires with an **unchanged diff fingerprint** and no structured
     reply, MOE displays a clear notice ("Implementer finished without diff
     change or structured reply -- inspect pane or recheck") rather than
     scraping terminal output.
   - If a provider hook later exposes the final message, use it as a reply
     **only** when it carries the exact same explicit, checkpoint-bound
     structured payload as IPC.

## Persistence, Reconnect, And Restart Contract

- Persist discussion metadata, turns, briefs, curated trails, and checkpoints
  in MOE's parent state directory (alongside `agent_session_registry_store`),
  never inside the project's git repository.
- **Browser disconnect / reload**: in-flight turns continue uninterrupted;
  reconnecting clients receive the latest parent-owned discussion summary and
  queue state.
- **Parent restart**: live headless turns are not promised to survive restart.
  Any discussion that was `C (Working)` on restart reconciles to
  `A (Needs action: Interrupted -- retry turn)`, preserving all committed prior
  turns and retrying only the interrupted turn on user recovery.

## Implementation Slices

These feature slices are internal to Multi-Provider Discussions and do not
alter MOE's repo-wide roadmap phases in `plan/testing/stage-test-plan.md`.

### Slice 1: Pure Core Engine And Provider Runner
- Strong types (`DiscussionId`, `CheckpointId`, `SnapshotFingerprint`),
  discussion reducer/state machine (`AGREED`/`PUSHBACK`, cap=6,
  diminishing-returns stop, per-point `(point_id, revision)` stance reduction,
  escalation bar `Verified` vs `Recommendation with dissent` vs
  `Needs action`, defer-and-batch policy).
- Provider-neutral headless turn runner + Codex (including
  `--skip-git-repo-check` for non-Git directories), Agy, and Claude command
  builders, structured JSON trailer parser + single repair retry, stderr
  capture, timeout, and cancellation.
- Persistence store outside project worktrees + restart reconciliation.
- **Exit gate**: unit + fake-CLI subprocess tests pass under `bazel test //...`
  with deterministic multi-round convergence, late-nudge auto-follow-up,
  technical-cap dissent with per-point `Controversial`/`Pending`/`Agreed`
  ordering, batched product escalation, non-Git adapter handling, and restart
  recovery.

### Slice 2: Queue Integration, WebSocket Protocol, UI, And Handoff
- Extend queue navigation (`PaneTarget | DiscussionTarget`) so `Hold Esc + Q`,
  `Hold Esc + J`, footer attention counts, and mobile queue include
  discussions.
- Add parent-to-browser discussion state/thread messages and browser-to-parent
  discussion actions (new, open, reply/nudge, pause, cancel, retry, handoff,
  archive) over the existing WebSocket sideband.
- Build executive-first desktop panel + mobile thread view (Brief, color +
  label per-point stance list ordered `Controversial` [red] -> `Pending` ->
  `Agreed` [green], Batched Decisions, Curated Trail with turn links,
  collapsed full transcript) and editable brief preview handoff via
  `attach_agent_initial_prompt`.
- **Exit gate**: WebSocket integration tests + browser/mobile state sync tests
  pass; a fake `Agy + Codex` discussion can be started, nudged, summarized,
  survived across reconnect, and handed off to an interactive pane.

### Slice 3: Coding-Phase Diff Review And Live Implementer IPC
- Repo-agnostic git snapshot fingerprinter + diff capture (base rev + staged +
  unstaged + relevant untracked files + optional test output) and stale
  verdict/paste suppression guard.
- `review_reply` op on `WorkspaceIpcChannel` + `"$MOE_WORKSPACE_HELPER"
  --review-reply` CLI over `MOE_WORKSPACE_SOCKET`, bound to
  `(session_id, checkpoint_id)`.
- Manual **Review diff** checkpoint flow delivering findings and user nudges
  via `enqueue_pane_paste`, handling `rebuttal` / `fixed` / `need_user` /
  `Stop`-fallback transitions cleanly.
- **Exit gate**: integration tests with fake reviewer + fake live implementer
  in a disposable temp git repo (not MOE-specific) verify pass, stale-snapshot
  verdict/paste suppression, rebuttal acceptance, fix-and-reverify,
  changed-diff manual-recheck readiness, and unchanged-diff notice.

### Slice 4: Real-CLI Verification And Follow-On Ergonomics
- Manual verification harness (opt-in, not in default `bazel test //...`)
  checking:
  - `agy -p --mode plan` session-scoped `--settings` read-only enforcement.
  - Live `codex` and `agy` pane permissions calling
    `"$MOE_WORKSPACE_HELPER" --review-reply` over `MOE_WORKSPACE_SOCKET`.
  - Latency comparison of one-shot replay with `path:line` refs vs. native
    session resume on real complex repos.
- Follow-on additions once v1 feels solid: quoting editor/file-search
  selections into discussions, Claude Code live verification, and opt-in
  auto-review on `Stop`.

## Required Validation

Default `bazel test //...` coverage must use deterministic fake CLIs and fake
git workspaces with zero live provider credentials:

- Pure state transitions: `PROPOSAL -> PUSHBACK -> AGREED` (`Verified`),
  material-edit re-review requirement, cap=6 / diminishing-returns technical
  split (`Recommendation with dissent` -> `B`), batched product decision
  escalation (`A`), operational failure recovery, and post-nudge alternate
  speaker ordering.
- Per-point stance computation keyed by `(point_id, revision)`: explicit
  `support` required from all participants for green `Agreed`, material
  recommendation revision invalidating earlier stances to `Pending`, recorded
  `dissent` staying red `Controversial` even with another provider `Pending`,
  Turn-6 new alternative (`Controversial` + `Pending` proposer stance) and
  Turn-6 new point (`Pending`), summary ordering (`Controversial` -> `Pending`
  -> `Agreed`), and visible labels alongside colors.
- Mid-burst nudge queuing, automatic follow-up for late nudges unless paused,
  pause, and subprocess cancellation without corrupting prior turns.
- Provider command builders, including Codex `--skip-git-repo-check` for
  non-Git workspaces and Agy `--mode plan` without `--disable-slash-commands`.
- Structured response parser + single repair retry + stderr soft-denial
  diagnostics (both incidental warning and blocking denial).
- Persistence round-trip outside the workspace + parent restart reconciliation
  from `C` to `A (Interrupted)` with single-turn retry.
- Tagged queue destination (`PaneTarget | DiscussionTarget`), attention counts,
  `Hold Esc + J` cycling, seen semantics, and browser reconnect.
- Handoff editable brief -> `attach_agent_initial_prompt` launch in an
  interactive pane.
- Coding review snapshot fingerprinting and diff capture (staged, unstaged,
  untracked), stale verdict and automatic-paste suppression on concurrent edit,
  pane-readiness gating before `enqueue_pane_paste` delivery (holding pending
  when busy, awaiting approval, or readiness unknown), bounded coding review
  loop (6-turn cap + diminishing-returns stop without marking `Verified`),
  `WorkspaceIpcChannel` `review_reply` (`fixed | rebuttal | need_user`)
  session/checkpoint binding via `MOE_WORKSPACE_SOCKET`, and `Stop` fallback
  behavior (changed diff -> ready for manual recheck; unchanged diff -> notice).
- Non-MOE / generic project verification: temp git repo without Bazel (and
  non-git directory for design-only discussion).
