# Agent Session Queue Brainstorming Record

## Purpose

This document consolidates the full product discussion that led to the agent
session queue. It records the initial idea, alternatives considered, points of
confusion, pushback, decisions, rationale, and the implementation outcome.

This is the design history, not the normative specification. The current
product contract is [Agent Session Queue Product Plan](agent-session-queue.md).

The discussion began with a tmux-like idea inspired by
[Firetower](https://github.com/firetower-cloud/firetower) and
[cmux](https://github.com/manaflow-ai/cmux): make many coding-agent sessions
visible and easy to revisit without manually hunting through terminal panes.
It evolved into a provider-neutral attention queue owned by the parent editor.

## Initial Idea

The first concept was a bar containing every Codex session. A user could click
a session and see when one needed an update. That raised several immediate
questions:

- Should the list be permanent or appear only on demand?
- Is the tracked object a tray, a terminal pane, or a provider conversation?
- Should the feature be Codex-specific or support other coding agents?
- What exactly counts as needing attention?
- How should finished, working, and old sessions be ordered?
- Should the editor own conversation history or defer to the provider?
- What survives a browser disconnect, editor restart, or machine restart?

The eventual answer was not a permanent clickable bar. It is a keyboard-first
attention queue with a compact passive status summary and an on-demand fuzzy
picker.

## Core Product Shape

The solution is not Codex-specific. Codex and Claude Code are the first direct
adapters behind one provider-neutral session model. A general plugin system is
not needed for the first version.

The parent editor owns:

- Which sessions exist in its queue.
- The association between session, tray, and pane.
- Normalized lifecycle and attention state.
- Ordering and priority.
- Recent/archive membership.
- Provider session references needed for resume.

Codex and Claude Code continue to own:

- Conversation transcripts.
- Provider-specific persistence and archival behavior.
- The final authority on whether a provider session can still be resumed.

The parent must not copy provider transcripts merely to implement the queue.

## The Three Objects

The discussion initially blurred trays and sessions. The resolved model has
three distinct objects:

1. A **tray** is the named workspace or worktree container.
2. A **pane** is a terminal destination inside a tray.
3. An **agent session** is a Codex or Claude conversation associated with an
   exact tray and pane.

A tray can contain multiple agents. Each live interactive top-level agent gets
its own pane and child PTY. A pane can host at most one live agent at a time.
Historical sessions can remain associated with the pane where they last ran.

Provider-created internal subagents are not automatically separate queue
items. They become independently tracked only if they are explicitly detached
as top-level work with their own pane.

This avoids both extremes considered during the discussion:

- One session per tray is too restrictive for parallel work.
- Treating every provider-internal worker as a session would flood the queue
  with objects the user cannot directly visit.

## Attention States

The queue has four active categories in a fixed order:

| Order | Label | Meaning |
| --- | --- | --- |
| A | Action | Work cannot advance without user action, or recovery is required. |
| B | Unread | Work completed, but the result has not been viewed in its pane. |
| C | Working | Work is running or waiting in a way that will resume automatically. |
| D | Seen idle | Work is finished and its result has already been viewed. |

Archived sessions sit outside A/B/C/D and outside the status counts.

The order expresses attention value rather than recency alone:

1. A needs an intervention now.
2. B has new information to review.
3. C is still progressing without help.
4. D is available but already handled.

### What Belongs In A

The first answer to this question was intentionally revisited because
"approval" alone was too narrow and natural-language questions were too vague.
The final recommendation is to put a session in A only when a structured
provider signal says the current turn cannot advance without the user, or when
the parent knows recovery is required.

Examples include:

- Permission or tool approval.
- A structured clarification, form, or MCP elicitation.
- Authentication or account action.
- A recoverable failure that requires a choice.
- A turn interrupted by a parent or machine restart.
- An integration that claimed to be working but became implausibly stale.

A final message ending in a conversational question is not enough to enter A.
That is a completed turn and therefore B or D. The parent should not parse
model prose to guess whether input is required.

Automatic quota waits, background tasks, and other waits that will resume by
themselves stay in C. A quiet process also stays in C. Output silence is not a
lifecycle transition.

Viewing an A session does not resolve it. It returns to C only after the
provider reports that the blocking condition was resolved and work resumed.

### What Belongs In B

The requested high-level rule was: any time a session goes from doing work to
not doing work anymore, the completion should be noticed.

That becomes B when the turn completes normally and its exact pane is not
currently visible. If the pane is already visible at completion, it goes
directly to D because the result is already seen.

### Seen Semantics

Simply seeing the completed result is enough to acknowledge B. There is no
separate acknowledge command.

"Seeing" means that the exact pane is rendered in the active tray while the
browser document is visible. The following do not mark it seen:

- Highlighting it in the picker.
- Previewing it while its pane is covered by the picker.
- Having it in another tray.
- Having the page in a hidden browser tab.
- Disconnecting and reconnecting a browser.

If a split layout displays several B panes, all of those visible panes may move
to D. The browser reports visibility, but the parent owns the state change.

## Ordering Inside Categories

Category is always the primary ordering key: A, then B, then C, then D.

Within each category:

1. Explicitly prioritized sessions come first.
2. Prioritized sessions use their global relative priority order.
3. Unprioritized A, B, and C use FIFO order based on entry into the state.
4. Unprioritized D uses stack order: most recently seen completion first.
5. Stable session ID breaks any remaining tie.

D changed from FIFO to a stack during the discussion. For already reviewed
work, the most recently completed context is generally the most useful one to
revisit. Merely focusing an existing D session does not push it to the top; a
newly seen completion does.

## Priority Interaction

The original idea used Space to prioritize a highlighted picker row. That
would prevent typing spaces into the fzf query, so the binding became
`Ctrl+Space`.

The priority UI is an ordered list rather than a numeric text field:

- `Ctrl+Space` prioritizes or unprioritizes the highlighted recent session.
- A newly prioritized session is appended to the priority list.
- `Ctrl+Up` and `Ctrl+Down` move it relative to the other prioritized sessions.
- The UI derives labels such as `P1`, `P2`, and `P3`.

This lets the user express relative priority directly without calculating or
editing numbers. Priority persists as a session moves among A/B/C/D, but it
only reorders sessions inside the same category. A prioritized C never jumps
ahead of an unprioritized A or B.

Priority is cleared when a session is archived. An old archived rank should
not unexpectedly reclaim the front of the active queue months later.

## Keyboard Workflow

### Quick Jump

`Alt+Esc` jumps to the next session that is not doing work:

- Included: A, B, and D.
- Excluded: C and Archived.
- The traversal follows the queue order and wraps.

The parent keeps a cycle snapshot so that visiting a B session and thereby
moving it to D does not make the cycle bounce immediately back to the same
session. A real queue change, such as a new A event or priority edit, rebuilds
the cycle.

If there is no other eligible session, the command is a no-op with a short
status indication.

### Session Picker

There is no permanent session bar. `Ctrl+Esc` toggles an fzf-backed overlay,
and pressing `Ctrl+Esc` again closes it.

It has two views:

- **Recent** contains active sessions plus relevant recent records.
- **Archive** contains explicitly archived sessions, sessions from removed
  trays, and eligible idle sessions older than two weeks.

`Tab` and `Shift+Tab` switch views. Normal typing, including spaces, filters
the current view.

A representative row is:

```text
P1  Action  Claude  payments  pane 2  12m
    Unread  Codex   payments  pane 3   1h
```

Rows use existing data rather than asking the user to invent another name.
Searchable data can include tray name, provider, pane, workspace path, action
reason, and provider session ID.

Picker controls are:

- `Enter`: focus or resume the selected session.
- `Ctrl+Space`: toggle priority in Recent.
- `Ctrl+Up` / `Ctrl+Down`: adjust relative priority.
- `Ctrl+X`: explicitly archive the selection.
- `Ctrl+Esc`: close the picker.

Archiving an idle session is immediate and recoverable. Archiving a working
session asks for confirmation because it must stop the live turn.

### Starting Agents

A provider chooser was rejected in favor of one shortcut per provider. The
bindings follow the existing pane command grammar:

```text
Esc, Shift+V   create and focus a pane to the right
Esc, Shift+H   create and focus a pane below
Esc, Shift+A   start Claude Code in the focused pane (Anthropic)
Esc, Shift+O   start Codex in the focused pane (OpenAI)
```

Every pane starts with a shell. A shell waiting at its prompt is not ongoing
work and does not make the pane busy. The parent may launch an agent there.
The launch is refused when another agent or foreground command already owns the
pane.

Prompt readiness must be explicit, using shell integration and process state.
An output-idle timeout is not a reliable indication that the shell is ready.

Parent-launched agents are the reliable path because the parent knows the
provider, process, tray, pane, and launch lifecycle from the start. Manually
started Codex or Claude processes can be adopted on a best-effort basis when
provider events expose enough identity.

### Shortcut Capture Risk

Desktop environments, browsers, and input methods may intercept `Alt+Esc`,
`Ctrl+Esc`, or `Ctrl+Space`. The actual deployment needs a focused capture
test. If a binding cannot be captured, preserve the command through a
command-mode fallback rather than silently changing the behavior.

## Status Line

The existing status line shows only a passive summary:

```text
Agents 7 | Working 3 | Action 1 | Unread 2
```

- Agents is the number of active, non-archived sessions, including D.
- Working is C.
- Action is A.
- Unread is B.
- D is implied by the total and has no separate counter.

Action and Unread are deliberately separate. A blocked session needs a
different response from a finished result that merely needs review.

The status line is not clickable. The keyboard picker is the interaction
surface. Labels remain visible so color is supplemental rather than the only
carrier of state.

## Names And Labels

The user does not provide an extra name for every agent session. The explicit
name discussed in early UI ideas is the tray name, not a second session name.

For this phase, provider plus tray plus pane is enough to distinguish sessions.
A rename feature can be considered later only if real use shows that those
identifiers are insufficient.

## Recent, Archive, And Retention

The picker should make sessions with meaningful activity in the last two weeks
easy to find. It should not try to keep every historical session in the active
queue forever.

A session is archived when:

- Its tray is removed.
- The user explicitly archives it.
- It is an idle, seen session with no meaningful activity for more than 14
  days.

Only safe idle records age out automatically:

- A does not expire while it still needs action.
- B does not expire before it is read.
- C does not expire while supposedly working; implausibly stale C becomes A
  for recovery instead.
- D can age into Archive.

Meaningful activity includes provider lifecycle events, provider output, and
user input sent to the agent. Merely focusing or previewing a session does not
refresh its age.

The Archive view is the pane for bringing old sessions back to life. The
editor relies on Codex or Claude's own persisted history. It records the
provider session reference and queue metadata, not an independent transcript.

## Resume Semantics

A session is resumable when its provider still has the referenced history and
supports resuming it. The parent should not invent another definition.

Resume prefers the original tray and pane. If the pane is gone but the tray
still exists, the parent creates or selects a suitable pane. If the tray is
gone but the saved workspace still exists, it recreates or selects a tray. If
the workspace no longer exists, the user must choose a valid destination.

Missing provider history or a failed provider resume leaves a visible archived
record with an unavailable/error reason. It should not pretend that the
conversation was restored.

A resumed session starts as D. It becomes C only when new input actually
starts work.

## Tray Removal And Process Lifetime

Closing a tray closes its panes. Closing each pane closes its wrapping shell
and terminates the agent process group it hosts. The queue then archives the
provider session references with a tray-removed reason.

This does not delete the provider's conversation history. The user can later
resume it through Archive if the provider still retains it.

The explicit archive command differs from tray removal because it targets one
session. For a live working session it must confirm and stop that turn without
implicitly destroying unrelated panes or agents in the tray.

## Browser Disconnect And Restart

### Browser Disconnect

Closing, reloading, or losing the browser connection must not interrupt
anything:

- The parent continues running.
- Shells and agents continue running.
- Child PTYs continue to be drained.
- Lifecycle events continue updating the queue.
- Work completed while disconnected becomes B.
- Reconnect receives current parent-owned state.

The browser is a view onto the parent, not the owner of the processes.

### Parent Or Machine Restart

Live process survival is not promised across a parent-process or machine
restart. Persisted session metadata and provider references do survive.

On recovery:

- A and C become A with `Interrupted - resume required`.
- B and D remain B and D when provider history is still available.
- Selecting the record invokes the provider's native resume mechanism.

A separate tmux-like daemon that preserves live process trees was considered
out of scope. The first version offers resumability, not transparent process
survival.

## Provider Event Boundary

The normalized provider model needs events equivalent to:

```text
SessionStarted
TurnStarted
InputRequired(reason)
InputResolved
TurnCompleted(outcome)
SessionEnded
```

The key design rule is to use structured provider lifecycle events rather than
screen scraping, output silence, or model-text heuristics.

For Codex, the implemented direction is to inject session-scoped lifecycle
hooks while preserving the native terminal UI. The app-server adapter remains
available for clients that already own an app-server connection. A simple
completion notification alone would not report immediate approval state.

For Claude Code, provider hooks such as `UserPromptSubmit`,
`PermissionRequest`, `Elicitation`, `Stop`, `StopFailure`, and `SessionEnd`
feed the same normalized model.

Hook forwarding is observational. A queue integration failure must not block a
provider prompt, permission decision, or normal stop.

## Ideas Rejected Or Deferred

### Permanent Session Bar

Rejected. It consumes persistent screen space and duplicates the fuzzy picker.
Only compact counts remain visible in the status line.

### Clickable Status Counts

Rejected. The status line is informational. `Ctrl+Esc` is the consistent
keyboard interaction.

### Codex-Only Model

Rejected. Core state uses provider-neutral terms and direct Codex/Claude
adapters.

### One Agent Per Tray

Rejected. A tray can host multiple agents, with one live agent per pane.

### Tracking Every Provider Subagent

Rejected for now. Track visitable top-level pane sessions, not invisible
provider internals.

### User-Assigned Session Names

Deferred. Tray name, provider, and pane identity are sufficient until usage
demonstrates otherwise.

### Editable Numeric Priority

Rejected. Toggle priority and reorder it directly; derive the numbers.

### Space As The Priority Shortcut

Rejected because it prevents spaces in the fzf query. Use `Ctrl+Space`.

### Natural-Language Detection Of Action Requests

Rejected as brittle. Use provider events and known recovery conditions.

### Silence As Completion

Rejected. Quiet work and long-running commands are valid. Lifecycle events
must drive transitions.

### Parent-Owned Transcript Store

Rejected. Providers remain responsible for their history and resumability.

### Process Survival Daemon

Deferred. Browser disconnect already preserves work through the parent. Parent
or machine restart uses provider resume rather than adding another daemon.

### General Agent Plugin System

Deferred. Two direct adapters behind a small normalized boundary are simpler
and sufficient for the first phase.

## Implementation Outcome

The resulting feature was implemented incrementally in the C++ parent. The
work covers:

- Persistent A/B/C/D session state and deterministic ordering.
- Provider-neutral Codex and Claude lifecycle adapters.
- Passive status counts.
- Prompt-ready launch shortcuts and foreground-process refusal.
- Exact-pane seen handling.
- `Alt+Esc` navigation with stable cycle behavior.
- Fourteen-day D retention and tray-removal archival.
- Provider-native resume commands and missing-history handling.
- An fzf Recent/Archive picker with stable session IDs.
- Priority toggle and relative reordering.
- Safe explicit archive, including confirmation for working agents.
- Structured event forwarding and native provider hooks.
- Browser disconnect behavior and persisted restart reconciliation.

The provider hook integration landed in commit `541cbb6`, and the final audit
fixes landed in `ee3bf6d`. At completion, `bazel --batch test //...` passed all
104 tests. Real-provider tests remain manual or opt-in; deterministic fake
providers cover the default test suite without credentials.

## Deferred Validation And Follow-Up

The first phase is complete, but these remain useful real-world follow-ups:

- Confirm all chosen shortcuts are captured in the actual desktop/browser
  deployment and add command-mode fallbacks where necessary.
- Run credentialed smoke tests with installed Codex and Claude Code CLIs.
- Tune the threshold and presentation for a stale C integration becoming A.
- Decide when unavailable archived metadata should be pruned.
- Revisit custom session names only if tray/provider/pane labels prove
  insufficient in daily use.
- Evaluate richer provider-owned previews without persisting transcripts.

These are follow-ups, not reasons to weaken the first-phase contract.
