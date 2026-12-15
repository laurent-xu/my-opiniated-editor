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

- **Tray and frozen workspace**: a discussion can be created from any worktree
  tray or anonymous directory tray (MOE or any external project). Because
  anonymous trays start in `$HOME` and do not track interactive shell `cd`,
  discussion creation resolves and visibly displays the actual target project
  directory, freezes its absolute `workspace_path` on the `Discussion`, and
  derives Git capability from that frozen directory (never silently falling back
  to `$HOME` on handoff, retry, review, or restart).
- **Discussion**: identified by a strong `DiscussionId`, storing the topic,
  frozen absolute workspace path, exactly two distinct participants in v1
  (proposer + reviewer from `{Codex, Agy, Claude}`), canonical turn log,
  monotonic `brief_revision` and `summary_revision`, current brief, curated
  trail, batched user decisions, optional exact user-approved handoff prompt,
  optional bound live implementer `AgentSessionId`, and latest coding review
  checkpoint.
- **Queue Destination**: `AgentSessionLocation` currently requires a `PaneId`
  (`src/parent/agent/agent_session.h`). Keep `AgentSessionId` and `DiscussionId`
  storage independent and project them into a common ordered queue row carrying
  a tagged destination (`PaneTarget | DiscussionTarget`) rather than inventing
  fake `PaneId` values.

Discussions appear as rows in the existing Agent Queue (`Hold Esc + Q`),
footer attention counts (`Agents | Working | Action | Unread`, where a
discussion and its bound implementer session are counted as separate rows),
Recent/Archive `fzf` switcher (`Hold Esc + A`), priority list (`P1`, `P2`, ...),
mobile queue list, and `Hold Esc + J` quick-jump cycle, using the same A/B/C/D
state model:

| State | Meaning for a Discussion |
| --- | --- |
| A (`Action`) | Batched product/scope decisions remain after unblocked work is exhausted, or an operational failure/interruption prevents further useful work |
| B (`Unread`) | Burst or coding review finished (`Verified` or `Recommendation with dissent`) and the latest `summary_revision` has not been rendered in a visible thread |
| C (`Working`) | One headless turn or coding review pass is currently in flight |
| D (`Idle`) | Latest `summary_revision` has been seen (or discussion is paused between turns) and no turn is running |
| Archived | Explicitly archived, tray removed, or idle-expired per queue policy; reopening an archived discussion restores the parent-persisted thread directly without requiring native provider history |

Seen semantics match `plan/product/agent-session-queue.md`: a `B` discussion
transitions to `D` only when the browser acknowledges rendering the exact
current `(discussion_id, summary_revision)` in a visible discussion view (stale
acknowledgements are ignored; toggling raw transcript expand/collapse does not
invalidate a matching acknowledgement; listing in the queue side pane or
rendering while the browser tab is hidden does not mark it seen). Opening an
`A` discussion leaves it in `A` until the user responds, retries, or dismisses
the blocker.

## Execution Model (One-Shot Headless Turns + Replay)

The C++ parent owns the discussion thread and executes at most **one**
subprocess at a time per discussion inside the discussion's frozen absolute
workspace directory.

In the parent event loop (Slice 2+), execution follows MOE's existing
single-operation nonblocking worker pattern (`AsyncFileSearchRunner` in
`src/parent/search/file_search_runner.cc`): the event loop reduces an action,
assigns a monotonic parent-issued `attempt_id`, persists the dispatch boundary,
and hands ONE immutable turn request to a background worker. The parent event
loop remains responsive to PTY draining, browser input, nudges, pause, cancel,
and archive. When the worker finishes, it posts the result with its `attempt_id`
back to the parent loop, which accepts the result ONLY if `attempt_id` matches
the active attempt (ignoring stale completions after cancel, archive, or
restart), persists the turn boundary, and dispatches the next turn if needed.

Each turn is a one-shot, read-only headless invocation that receives:

1. The original topic and frozen workspace context (repo root / directory).
2. Explicit user decisions (open and answered) and nudges so far.
3. The current brief (if any), current decision points with per-provider
   stances/rationales/alternatives, current curated trail, previous turn
   summary, and cited `path:line` evidence references so the next one-shot turn
   jumps directly to relevant files instead of repeating broad repo sweeps.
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
- **Antigravity (`agy`)** (verified live against installed `agy`):
  - Command:
    `agy --disable-slash-commands --sandbox --output-format stream-json --print-timeout <duration> --settings '<session_readonly_json>' -p <prompt>`
    where `<session_readonly_json>` is an inline session-scoped `--settings`
    policy:
    `{"toolPermission":"proceed-in-sandbox","permissions":{"deny":["write_file(*)","write_file(<workspace_path>)","read_url(*)","execute_url(*)","download_url(*)","mcp(*)"]}}`.
  - Do **not** rely on bare `--mode plan` for read-only enforcement: live probes
    confirmed `--mode plan` only performs prompt-level `/plan` expansion (and
    writes `implementation_plan.md` artifacts) while leaving `write_file` and
    `run_command` callable. Likewise, denying `command(*)` outright breaks
    read-only directory listing and search because `agy` uses `run_command`
    for `ls`/`rg`/`find`. Instead, combining `--sandbox`,
    `"toolPermission":"proceed-in-sandbox"`, `"write_file(*)"`, and literal
    `"write_file(<workspace_path>)"` was live-verified to allow fast read-only
    commands (`ls`, `rg`, `git status`/`log`/`diff`) while mounting the
    workspace read-only in the kernel sandbox (`Read-only file system` on
    shell writes), hard-denying `write_file`/`edit_file`/URL/MCP tools, and
    blocking unsandboxed commands (with conservative fallback to
    `request-review` + `command(*)` deny if a workspace path contains
    glob/delimiter characters unsupported by the literal sandbox deny parser).
  - Note: read-only enforcement is distinct from strict outside-workspace read
    confinement; do not claim full filesystem read isolation until separately
    verified.
  - `-p` takes a non-empty prompt value as its flag argument (it rejects empty
    prompts). When a replayed prompt exceeds `MAX_EXECVE_AGENT_PROMPT_BYTES`,
    write the prompt to a private `0600` file outside the workspace and add an
    exact JSON-escaped `"allow":["read_file(<prompt_file>)"]` entry to that
    session-only `--settings` object while keeping all write/command/URL/MCP
    `deny` rules intact.
  - Do **not** rely on `--json-schema` in v1 (live probe observed >60s hang
    when combined with `--mode plan`); use the provider-neutral fenced JSON
    trailer.
  - Capture both `stderr` and structured `stream-json` `step_update` tool error
    events (without scraping arbitrary assistant prose). Surface incidental
    denials in turn diagnostics when a valid result completes, and escalate to
    retryable `A (Needs action)` when a denial blocks completing the turn or
    produces no usable result.
- **Claude Code (`claude`)** (drop-in adapter when subscription is added):
  - Command:
    `claude -p --output-format json --permission-mode plan`
  - Uses the exact same stdin/prompt-file delivery and structured response
    parser; no core discussion engine changes required.

### Structured Turn Output (Provider-Neutral)

Rather than relying on provider-specific `--output-schema` / `--json-schema`
flags, every turn ends with one compact terminal fenced JSON block parsed from
the end of the response by the C++ parent (never falling back to an earlier
illustrative code block if the final trailer is malformed). Parse or contract
violations trigger one automatic format-repair retry sharing the same logical
turn timeout budget (providing the required schema/context and preserving the
original attempt's prose) before marking an operational error:

- `verdict`: `"PROPOSAL"` (initial turn), `"AGREED"`, or `"PUSHBACK"`.
- `hard_blocked`: boolean (`true` only when no further useful work can proceed
  without user input or operational recovery), with optional `hard_block_kind`
  (`"user_decision"` vs `"operational"`) so operational/permission blocks stay
  retryable rather than appearing as zero-question user decisions.
- `brief`: concise current design brief / recommendation. **Exclusively owned
  by the Proposer**: reviewer turns never overwrite canonical `brief`, `points`,
  or `working_assumptions`; conflicting reviewer rewrites are rejected through
  the repair path (identical echoes are harmless).
- `points`: complete current list of in-brief decision points (proposer-owned),
  each with a unique `point_id`, monotonic `revision` (incremented on any
  material change to that recommendation), `title`, and `recommendation`.
  Duplicate IDs within `points`, within `new_points`, or across both are
  rejected. Listing a point in the brief does not by itself count as provider
  support.
- `point_stances`: explicit per-provider stances keyed by unique `(point_id,
  revision)` per turn with `stance` (`"support"` or `"dissent"`), a one-line
  `rationale` (for `"dissent"`, stating what the provider prefers and why),
  and optional `alternative` when proposing a different option for an existing
  point. A provider may also raise a new point (`new_points`, stored outside the
  signed-off brief until the proposer adopts it). The parent stamps each
  committed stance with the parent-owned `brief_revision` (zero extra wire
  fields for providers). No separate `supports_other` boolean is used.
- `disputed_decision`, `evidence`, `resolution_condition`: required on
  `PUSHBACK` turns so critique stays concrete and anti-sycophantic.
- `refs`: list of `path:line` workspace files inspected.
- `working_assumptions`: proposer-owned explicit assumptions carried forward so
  unblocked work keeps moving (explicit empty array clears prior assumptions).
- `deferred_user_decisions`: batched product/UX/scope questions with `options`
  and `recommendation` (kept empty for pure technical choices). Closing a
  deferred user decision is **strictly user-owned**: a decision closes only via
  explicit parent-recorded `answered_decision_ids` on a subsequent user
  response (no silent provider-side resolution or withdrawal in v1).
- `trail`: up to 5 curated bullets (each with non-empty `title`, `attribution`,
  `summary`, and valid `source_turns` within `1..current_turn_number`), drafted
  by the brief author and fact-checked/pruned by the reviewer before returning
  `AGREED` (explicit empty array clears stale trail items).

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
     brief** and verifies the replayed curated trail for accuracy and fair
     attribution.
   - Marking a brief **`Verified`** requires ALL of:
     - Non-empty canonical `brief` and at least one **in-brief** decision point
       (points marked `outside_signed_off_brief` do not satisfy this).
     - All user steering incorporated (`brief_nudge_sequence ==
       latest_nudge_sequence`; submitting a nudge immediately invalidates
       current verification eligibility until a fresh proposer/reviewer cycle
       completes).
     - Reviewer returned `AGREED` against the exact current `brief_revision`
       without mutating the canonical proposal.
     - Explicit `support` from every participating provider stamped with the
       current `brief_revision` on every in-brief `(point_id, revision)` (no
       red `Controversial` or neutral `Pending` in-brief points).
     - Zero unresolved blocking user decisions.
   - Any newly raised questions (`new_points`) remain `Pending` outside the
     signed-off brief for a follow-up burst.
   - Material changes are defined deterministically: changing trimmed `brief`
     text, normalized `working_assumptions`, or incorporating new user steering
     increments `brief_revision` and invalidates prior stances across all
     points; revising only a single point's `title` or `recommendation`
     increments that point's `revision` and preserves valid stances on
     unaffected points; trail-only attribution edits do not invalidate point
     stances.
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
     dispatch of the next turn (if paused between turns with no active
     subprocess, state moves immediately to `D (Idle)` while preserving
     `burst_in_progress`). **Resume** continues only a paused unfinished burst
     or starts a new burst if unaddressed user nudges are queued; resuming an
     already-completed burst waiting on user decisions does not reopen it.
     **Cancel** terminates the in-flight subprocess group safely, invalidates
     its `attempt_id`, and leaves prior committed turns intact.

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
   `Needs action`), participants, tray/project label (showing the frozen
   project path), and actions (`Reply`, `Pause`/`Resume`/`Cancel`, `Retry`,
   `Hand off`, `Review diff`, `Archive`).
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
   the implementer from the discussion's two participants (keeping "the other
   participant reviews" unambiguous in v1).
2. MOE opens an **editable brief preview** containing the exact handoff prompt;
   pressing `Enter` launches a normal interactive agent pane in the discussion's
   frozen workspace directory seeded via `attach_agent_initial_prompt`
   (`src/parent/agent/agent_resume_command.cc`), with `AgentLaunchResult`
   returning the exact launched `AgentSessionId` directly (no focused-pane
   rediscovery).
3. The Discussion preserves three distinct records: the agreed design brief,
   the exact user-approved handoff prompt, and the bound live implementer
   `AgentSessionId` (with the other participant designated as **Reviewer**).

### Snapshot-Bound Diff Review

1. **Trigger**: In v1, the user triggers **Review diff** manually at any
   checkpoint (opt-in auto-review on `Stop` is deferred until live CLI reply
   permissions are verified).
2. **Repo-agnostic snapshot**: MOE computes a `DiscussionSnapshot` in the
   discussion's frozen git workspace (no Bazel hardcoding):
   - Resolved base commit reconciled with `plan/architecture/git-workspace-model.md`
     (honoring an explicitly selected workspace diff base when set; otherwise
     defaulting to the implementer session start commit when known, else
     merge-base with main, else previous commit, plus reviewed `HEAD` identity).
   - Captured **base-to-HEAD patch** (so already-committed implementation
     changes are always included in the review) plus staged and unstaged
     working-tree changes (including deletions, renames, and file-mode changes)
     plus explicit, safe inclusion rules for non-ignored untracked files
     (bounded and excluding binary/oversized/unreadable/symlink hazards or
     requiring explicit selection so private credentials or datasets in external
     repos are never silently uploaded).
   - Fingerprint computed over the exact captured review material; if important
     changes cannot be captured (oversized/binary/unreadable), mark the review
     explicitly incomplete rather than awarding `Verified`.
   - Available recent test/build output if provided or captured, without
     assuming any specific build tool.
3. **Reviewer pass and staleness guard**: MOE runs the Reviewer provider
   read-only against the captured snapshot material, settled brief, user-approved
   handoff prompt, and prior review context, grounding the verdict in the
   captured material.
   - Both `Verified` verdicts **and** findings delivery apply **only** to that
     exact snapshot fingerprint. Before applying a `Verified` verdict or
     delivering findings into the live implementer pane, MOE re-checks the
     working-tree fingerprint; if files changed while the review ran, MOE marks
     the review result stale and requires a recheck.
4. **Actionable findings and user nudges -> Live Implementer pane**:
   - Never spawn a fresh stateless clone to "speak for" the live implementer.
   - **Deliberate delivery by default in v1**: `Pane::is_prompt_ready()` only
     detects an idle shell prompt (not a running interactive agent TUI), and
     delayed `Enter` submission in `workspace_parent_agent.cc` can race with
     approval prompts, user drafts, or workspace edits. In v1, actionable
     findings are queued in the Discussion thread and sent via an explicit
     **Send to implementer** action that revalidates bound `AgentSessionId`,
     checkpoint ID, pass number, and snapshot freshness at the delivery
     boundary (and before any delayed `Enter`). Automatic paste/submission
     stays disabled until reliable provider-specific TUI input readiness exists.
   - Delivered payloads are stamped with `(checkpoint_id, pass_number)` and
     instructions on how to reply if pushing back. User nudges are also
     appended to the Discussion thread so the next reviewer pass sees the same
     steering.
5. **Structured Implementer Reply (`WorkspaceIpcChannel`) and loop bounds**:
   - Add one `review_reply` op on `WorkspaceIpcChannel`
     (`src/parent/ipc/workspace_ipc_wire.proto`) invoked through the inherited
     `"$MOE_WORKSPACE_HELPER" --review-reply` binary and `MOE_WORKSPACE_SOCKET`
     (`src/parent/workspace_parent.cc`), plus inherited `MOE_TRAY_KEY` and
     `MOE_PANE_ID`, so it works in external projects without assuming
     `workspace_parent` is on `PATH`.
   - Each reply is bound to `(session_id, checkpoint_id, pass_number)` and
     carries: `kind` (`fixed | rebuttal | need_user`), concise `summary`,
     per-finding `finding_stances` keyed by `(finding_id, resolution_revision)`
     (each with `stance: support | dissent` and a one-line `rationale`), and
     optional `refs` / `tests_run`.
   - **Stale and duplicate IPC rules**: accept a reply only for the active
     `(session_id, checkpoint_id, pass_number)`; ignore duplicate replies for
     the same pass and reject delayed replies from older passes; reconcile
     `Stop` and explicit IPC replies arriving in either order without double
     triggering.
   - `rebuttal`: Reviewer evaluates the live implementer's reasoning and
     `finding_stances` against the current snapshot and either accepts the
     resolution or counters.
   - `fixed`: MOE records that the implementer reported a change, verifies the
     snapshot fingerprint changed, and runs a fresh review pass on the new
     snapshot if burst budget remains; if Turn 6 is an implementer `fixed`
     reply, stop at the budget and leave status **Pending verification** for a
     subsequent manual review checkpoint (never exceed 6 turns or award
     `Verified` solely because the implementer reported a fix).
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
  in MOE's parent state directory (alongside `agent_session_registry_store`,
  requiring absolute state and workspace paths and validating structural
  invariants on load), never inside the project's git repository. Persist at
  every turn boundary and on user steering.
- **Browser disconnect / reload**: in-flight turns continue uninterrupted;
  `parent.status` carries compact queue summaries while reconnecting clients
  request an explicit thread-detail refresh (because bridge `ui_event` frames
  are broadcast without replay). Full raw transcripts load on demand via
  **bounded, paginated** retrieval (for example by turn range / byte budget well
  below the 20 MiB frame cap in `src/parent/view/pane_view_protocol.h`) so
  oversized UI events are never dropped by `workspace_parent_surface.cc`.
- **Parent restart**: live headless turns are not promised to survive restart.
  Any discussion that was `C (Working)` on restart reconciles to
  `A (Needs action: Interrupted -- retry turn)`, invalidating its prior
  `attempt_id`, preserving all committed prior turns, and retrying only the
  interrupted turn on user recovery.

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
- Single-turn nonblocking worker boundary in the parent event loop
  (`AsyncFileSearchRunner` pattern) with monotonic `attempt_id` matching and
  turn-boundary persistence.
- Resolve and freeze the actual absolute workspace directory when creating a
  discussion (including from anonymous trays rather than silently defaulting to
  `$HOME`) and derive Git capability from that directory.
- Extend queue projection/navigation (`PaneTarget | DiscussionTarget`) while
  keeping `AgentSessionRegistry` and `DiscussionStore` independent, integrating
  `Hold Esc + Q`, `Hold Esc + A` (Recent/Archive), priority, `Hold Esc + J`,
  footer attention counts, and mobile queue.
- Add parent-to-browser discussion state/thread messages and browser-to-parent
  discussion actions (new, open, refresh detail, load transcript on demand,
  versioned `summary_revision` seen ack, reply/nudge with explicit
  `answered_decision_ids`, pause, resume, cancel, retry, handoff, archive) over
  the existing `/ws` sideband.
- Build executive-first desktop panel + mobile thread view (Brief, color +
  label per-point stance list ordered `Controversial` [red] -> `Pending` ->
  `Agreed` [green], Batched Decisions with explicit answer selection, Curated
  Trail with turn links, collapsed on-demand full transcript) and editable brief
  preview handoff via `attach_agent_initial_prompt` returning the bound
  `AgentSessionId` directly from `AgentLaunchResult`.
- **Exit gate**: WebSocket integration tests + browser/mobile state sync tests
  pass; a fake `Agy + Codex` discussion can be started in an explicit external
  directory (including from an anonymous tray), nudged without blocking the
  parent loop, summarized, refreshed across reconnect, and handed off with exact
  `AgentSessionId` binding.

### Slice 3: Coding-Phase Diff Review And Live Implementer IPC
- Repo-agnostic git snapshot fingerprinter + diff capture (reconciled diff base
  + staged + unstaged + deletions/renames/modes + bounded safe untracked-file
  rules + incomplete-capture guard + optional test output) and stale verdict /
  delivery suppression guard.
- `review_reply` op on `WorkspaceIpcChannel` + `"$MOE_WORKSPACE_HELPER"
  --review-reply` CLI over `MOE_WORKSPACE_SOCKET`, bound to
  `(session_id, checkpoint_id, pass_number)` with stale/duplicate suppression
  and Turn-6 `Pending verification` handling.
- Manual **Review diff** checkpoint flow queuing findings in the Discussion for
  deliberate **Send to implementer** delivery (revalidating session, checkpoint,
  pass, and snapshot freshness at delivery and before any delayed `Enter`; auto-
  paste disabled until reliable TUI readiness exists), handling `rebuttal` /
  `fixed` / `need_user` / `Stop`-fallback transitions cleanly.
- **Exit gate**: integration tests with fake reviewer + fake live implementer
  in a disposable temp git repo (not MOE-specific) verify pass, stale-snapshot
  suppression, deliberate delivery revalidation, stale/duplicate IPC rejection,
  rebuttal acceptance, fix-and-reverify, Turn-6 `Pending verification`,
  changed-diff manual-recheck readiness, and unchanged-diff notice.

### Slice 4: Real-CLI Verification And Follow-On Ergonomics
- Manual verification harness (`//tools/discussion:verify_live_cli`, tagged
  `manual`, excluded from default `bazel test //...`) checking:
  - Live `codex` and `agy` pane permissions calling `moe review-reply` over
    `MOE_WORKSPACE_SOCKET`.
  - Latency comparison of one-shot replay with `path:line` refs vs. native
    session resume on real complex repos.
  - Outside-workspace read confinement and reliable provider-specific TUI input
    readiness (prerequisite for any opt-in automatic findings paste).
- Verified empirical findings (2026-12-15, `codex-cli 0.177.3` / GPT-6.3-Astra
  and `agy 1.5.21` / Gemini 4 Neon):
  - **Confinement**: both `agy --sandbox` (`proceed-in-sandbox` + workspace
    `write_file` deny) and `codex exec --sandbox read-only` block writes inside
    the workspace, while neither blocks reading host-readable files outside the
    workspace. Keep MOE's defense-in-depth snapshot exclusions (`.env`, keys,
    symlinks, binary, oversized files) active before building prompts.
  - **Latency (on this repo)**: both one-shot replay with `path:line` refs and
    native resume produce valid fenced JSON trailers. Native resume is faster
    (`agy`: ~20.5s vs ~60.8s one-shot; `codex`: ~13.4s vs ~17.5s one-shot).
  - **Live IPC & delivery**: in trusted workspaces, both `codex` and `agy`
    receive deliberate `Send to implementer` paste, edit code, and invoke
    `moe review-reply` over `MOE_WORKSPACE_SOCKET` after a 1-click command
    permission approval (which triggers automatic Pass 2 re-review). Using the
    stable `moe review-reply` command prefix lets provider "always allow" rules
    persist across MOE restarts. Unrecognized/untrusted folders pause at
    provider trust prompts, confirming deliberate paste must stay manual until
    explicit provider TUI readiness exists. OSC 7501 turn-completion events
    also trigger the idempotent `Stop`-hook fallback.
- Follow-on ergonomics delivered in Slice 4: quoting editor, file-search, pane,
  and clipboard selections into Discussions (`Hold Esc + I` unified picker +
  File Search `Discuss` button). Future follow-ons: Claude Code live
  verification, opt-in native resume latency optimization, and opt-in
  auto-review on `Stop`.

## Required Validation

Default `bazel test //...` coverage must use deterministic fake CLIs and fake
git workspaces with zero live provider credentials:

- Pure state transitions: proposer-only canonical ownership of `brief`,
  `points`, and `working_assumptions`; `PROPOSAL -> PUSHBACK -> AGREED`
  (`Verified`) requiring non-empty brief, >= 1 in-brief point, and
  `brief_nudge_sequence == latest_nudge_sequence`; immediate invalidation upon
  nudge; duplicate point/stance rejection; cap=6 / diminishing-returns
  (symmetric across proposer and reviewer) technical split (`Recommendation
  with dissent` -> `B`); user-owned `answered_decision_ids` closing batched
  decisions; hard-block late-nudge priority and retryable operational/denial
  classification; active `attempt_id` matching ignoring late/stale completions
  after cancel or archive; pause/resume preserving completed vs unfinished
  bursts; and post-nudge alternate speaker ordering.
- Per-point stance computation keyed by `(brief_revision, point_id, revision)`:
  explicit `support` required from all participants for green `Agreed`,
  material brief/assumption edits invalidating all points while isolated point
  revisions preserve unaffected points, recorded `dissent` staying red
  `Controversial` even with another provider `Pending`, Turn-6 new alternative
  (`Controversial` + `Pending` proposer stance) and Turn-6 new point
  (`Pending`), summary ordering (`Controversial` -> `Pending` -> `Agreed`),
  and visible labels alongside colors.
- Prompt replay completeness (current brief, points, stances/alternatives,
  curated trail, open/answered user decisions, nudges) and terminal-only fenced
  JSON trailer parsing (ignoring earlier code blocks and never falling back on
  a malformed final trailer).
- Provider command builders, including Codex `--skip-git-repo-check` for
  non-Git workspaces and Agy `--disable-slash-commands` + inline read-only
  `--settings` deny rules (plus escaped prompt-file read allowlist when
  oversized), single logical turn timeout across attempt + repair, repair
  context/prose preservation, bounded stream capture preserving complete
  terminal JSONL events, Codex `turn.failed` precedence, pre-fork argv prep,
  and process-group cleanup including pipe-closing descendants.
- Persistence round-trip outside the workspace (including bounded failure
  diagnostics, structural load validation, and absolute path enforcement) +
  parent restart reconciliation from `C` to `A (Interrupted)` invalidating
  `attempt_id` with single-turn retry.
- Tagged queue destination (`PaneTarget | DiscussionTarget`), attention counts,
  `Hold Esc + A` Recent/Archive, priority, `Hold Esc + J` cycling, versioned
  `summary_revision` seen semantics, reconnect thread-detail refresh, and
  explicit anonymous-tray workspace freezing.
- Handoff editable brief -> `attach_agent_initial_prompt` launch in the frozen
  workspace returning exact `AgentSessionId` while preserving agreed brief and
  approved handoff prompt separately.
- Coding review snapshot fingerprinting and diff capture (reconciled base,
  staged, unstaged, deletions/renames/modes, safe untracked-file bounds,
  incomplete-capture guard), stale verdict/delivery suppression on concurrent
  edit, deliberate delivery revalidation at send and delayed-Enter boundaries,
  bounded coding review loop (6-turn cap + diminishing-returns stop + Turn-6
  `fixed` -> `Pending verification`), `WorkspaceIpcChannel` `review_reply`
  (`fixed | rebuttal | need_user`) `(session_id, checkpoint_id, pass_number)`
  stale/duplicate suppression via `MOE_WORKSPACE_SOCKET`, and `Stop` fallback
  behavior (changed diff -> ready for manual recheck; unchanged diff -> notice).
- Non-MOE / generic project verification: temp git repo without Bazel (and
  non-git directory for design-only discussion).
