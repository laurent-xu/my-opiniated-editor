# Agent Session Queue Product Plan

## Status

This document records the agreed product direction as of 2026-12-08. It is a
product contract, not an implementation design. The queue must work for Codex,
Claude Code, and Antigravity (`agy`) without making any provider's terminology
part of the core model.

## Goal

Make parallel coding-agent sessions easy to supervise from the keyboard and the
browser workspace:

- See which sessions are working, blocked, newly finished, or already seen in a
  toggleable browser side pane and compact footer status counts.
- Jump directly to the next active session by priority, visiting working
  sessions last.
- Open one searchable `fzf` switcher for Recent and Archived sessions.
- Prioritize important sessions without manually maintaining rank numbers.
- Run multiple top-level agents in one tray while keeping every live agent in
  its own pane and PTY.

## Non-Goals

- Do not build a single-provider queue.
- Do not mirror or own Codex, Claude Code, or Antigravity conversation
  transcripts.
- Do not infer lifecycle state from output silence or model prose.
- Do not expose provider subagents as independent sessions unless they own a
  separate pane and are explicitly detached as top-level work.
- Do not add per-session user names. Tray names plus provider and pane identity
  are sufficient for this phase.
- Do not build a general agent plugin system. Add direct Codex, Claude Code,
  and Antigravity adapters behind one provider-neutral event model.
- Do not promise that live turns survive a parent-process or machine restart.

## Workspace Objects

The queue distinguishes four objects:

- **Tray**: the workspace or worktree container and the name shown to the user.
- **Pane**: the exact terminal destination inside a tray (globally unique
  monotonic `PaneId`).
- **Agent session**: a provider conversation attached to a pane, identified by
  a provider kind and provider session ID.
- **Discussion**: a parent-owned multi-provider discussion thread tied to a
  tray (without owning a terminal `PaneId`), opened in a desktop side/overlay
  panel or mobile thread view. See
  [Multi-Provider Discussions](multi-provider-discussions.md).

One tray may own multiple agent sessions and discussions. One pane may own at
most one live, interactive, top-level agent at a time. Historical sessions may
remain associated with the tray and pane where they last ran.

Each queue item carries a tagged destination (`PaneTarget | DiscussionTarget`)
identifying either an exact tray/pane or a tray-bound discussion panel. It is
not merely a tray tab.

## State Model

The user-visible order is fixed:

| Order | State | Meaning | Status-line group |
| --- | --- | --- | --- |
| A | Needs action | The current turn is open but cannot advance without the user, or recovery is required | Action |
| B | Unread finished | The turn ended normally and its completion has not yet been acknowledged | Unread |
| C | Working | The agent is actively working or waiting on work that will resume automatically | Working |
| D | Seen idle | The agent is idle and its latest completion has been acknowledged | Active total only |
| - | Archived | The session is outside the active queue but may be resumed through its provider | Not counted |

`Action + Unread` is the conceptual attention total, but the status line shows
the two counts separately because A is more urgent than B.

### Needs-Action Reasons

A is a provider-neutral state with a visible reason:

- Permission or tool approval.
- Structured clarification, form, or MCP elicitation.
- Authentication or account action required to continue.
- Recoverable failure that requires a user decision.
- Interruption caused by a parent-process or machine restart.
- A stale integration that claimed to be working but stopped responding.

A normal final message that happens to end with a casual question remains B.
Only a structured request that leaves the turn open becomes A. This avoids
classifying natural-language output with fragile heuristics.

An automatic quota wait, background task, or other wait that will resume
without the user remains C. A quiet command also remains C; silence is not a
lifecycle event.

### State Transitions

```text
launch interactive agent                       -> D Seen idle
send input / turn starts                       -> C Working
C + provider requests required input           -> A Needs action
A + required input is resolved                 -> C Working
C + successful completion (desktop or unseen)  -> B Unread finished
C + successful completion while active mobile  -> D Seen idle
B + explicit desktop acknowledge or focus shift -> D Seen idle
B + active mobile pane visible                 -> D Seen idle
C + actionable failure or interrupted restart  -> A Needs action
explicit archive, tray removal, or idle expiry -> Archived
resume archived session                        -> D Seen idle
```

Resolving A requires the provider to report that work resumed or the blocking
condition ended. Merely viewing A does not resolve it.

### Seen Semantics

Desktop and mobile intentionally differ slightly on completion visibility so a
desktop user who is reading another split pane or window does not silently miss
a finished turn:

- **Desktop:** a turn completion enters `B Unread finished` even if its pane is
  already rendered on screen, so the badge and queue stay visible until the
  user explicitly acknowledges it by switching focus onto the pane, typing into
  it, or pressing `Hold Esc + J` in place (which acknowledges an already-focused
  `B` pane to `D Seen idle` before cycling to the next item).
- **Mobile:** a `B` session becomes `D Seen idle` immediately when its exact
  pane is actively mounted and visible on a focused, unobscured mobile screen.

These never count as seen:

- Appearing in the Agent Queue side pane.
- Highlighting the row in the session switcher.
- Having the pane hidden behind the switcher or Worktrees overlay.
- Having the browser tab or page hidden.
- Disconnecting or reconnecting a browser.

The parent owns all seen transitions; the browser reports visibility and
renders parent-owned state.

## Ordering

The parent computes one deterministic order:

1. Category A, B, C, then D.
2. Within a category, prioritized sessions before unprioritized sessions.
3. Prioritized sessions by their global active priority rank, lowest number
   first.
4. Remaining A, B, and C sessions by the time they entered that state, oldest
   first (FIFO).
5. Remaining D sessions by the time they entered D, newest first (a stack).
6. Stable session ID as the final tie breaker.

Viewing an existing D session does not push it to the top again. D is pushed
only when a completion becomes seen. This prevents repeated navigation from
bouncing between the same two sessions.

### Priority

Priority is an ordered active-queue list covering both agent sessions and
discussions (projected into common queue rows with `PaneTarget |
DiscussionTarget`), not a manually edited number:

- Prioritize or unprioritize any active session or discussion (from the side
  pane or Recent picker).
- A newly prioritized item is appended to the prioritized list.
- Move a prioritized item up or down within that list.
- The UI derives compact labels `P1`, `P2`, and so on after every change.
- The rank persists while an item changes between A, B, C, and D.
- Category remains the primary sort key; priority reorders only within a
  category.
- Priority is cleared when an item is archived so an old rank cannot
  unexpectedly reclaim the top position after a much later resume/reopen.

## Keyboard Interaction (Hold Esc Grammar)

All global agent commands follow the browser's `Hold Esc + <key>` grammar so
ordinary terminal input is never hijacked and OS/window-manager capture of
`Alt+Esc` or `Ctrl+Esc` is avoided:

```text
Hold Esc + V   create and focus a pane to the right
Hold Esc + H   create and focus a pane below
Hold Esc + L   start Claude Code in the focused pane (Anthropic)
Hold Esc + O   start Codex in the focused pane (OpenAI)
Hold Esc + G   start Antigravity (agy) in the focused pane (Google)
Hold Esc + Q   toggle the Agent Queue side pane
Hold Esc + A   toggle the fzf Recent/Archive agent switcher
Hold Esc + J   quick-jump to the next active session, working last
```

### Start Agents

Every pane starts with a shell. The shell at its prompt is an allowed launch
host, not an agent and not ongoing work. The launch command refuses safely if
the pane has another agent or foreground command. Prompt readiness must come
from an explicit shell marker plus process state, never an output-idle timeout.

Parent-launched agents are the reliable path: the parent knows the tray, pane,
provider, process, and provider session ID from the beginning. Manually running
`codex`, `claude`, or `agy` remains supported through best-effort adoption when
provider hooks forward the inherited tray/pane identity over the parent event
socket.

### Quick Jump

`Hold Esc + J` jumps among active sessions:

- Eligible: A, B, D, then C (Working sessions are visited last).
- Skipped: Archived.
- Ordering follows queue priority within each group (A, B, D, then C) and wraps.
- Switching to B marks it seen once the pane is focused; pressing `Hold Esc + J`
  while already focused on a desktop B pane acknowledges that pane to D in
  place.
- Switching to A does not resolve it.
- If no other eligible session exists, the command is a no-op with a short
  status indication.

The parent keeps a cycle cursor so each eligible session is visited once before
wrapping. A cycle snapshot is rebuilt when an external lifecycle event,
priority change, or membership change materially alters the queue. The B-to-D
transition caused by visiting a session does not make that session immediately
eligible again in the same cycle.

### Agent Queue Side Pane

`Hold Esc + Q` toggles a collapsible browser side pane alongside the terminal
surface. It is open by default when the parent starts, and its open/closed
state is parent-owned and preserved across browser reconnect.

The side pane renders the live active queue in exact parent-computed order:

- Shows state label + reason (`Action`, `Unread`, `Working`, `Idle`), optional
  priority label (`P1`, `P2`, ...), provider (`Codex`, `Claude`, `Agy`), tray
  label, pane ID, and relative age.
- Highlights the session belonging to the currently focused pane.
- Allows clicking a row to focus or resume that exact tray/pane, toggling or
  reordering priority, archiving a session (with inline confirmation if
  Working), and opening the Recent/Archive `fzf` switcher.
- Refits terminal panes cleanly whenever toggled open or closed.

### Session Switcher (`fzf` Overlay)

`Hold Esc + A` toggles one `fzf`-backed overlay for fuzzy search and archive
management across both agent sessions and discussions. It has two views:

- **Recent**: active sessions and discussions in queue order.
- **Archive**: explicitly archived sessions and discussions, items whose tray
  was removed, and eligible idle items older than 14 days.

`Tab` moves between Recent and Archive. Typing filters the
current view. `Esc` closes the overlay from either view.

Controls:

- `Enter` in Recent focuses the exact live pane (or opens the discussion panel,
  or relaunches if resumable).
- `Enter` in Archive resumes the provider session (recreating or selecting a
  tray/pane as needed), or reopens an archived discussion directly from parent
  persistence without requiring native provider history.
- `Hold Esc + S` toggles priority in Recent.
- `Hold Esc + Up` and `Hold Esc + Down` adjust relative priority.
- `Hold Esc + X` explicitly archives the selected item (immediate for idle;
  confirmation required for Working).

## Status Line

The existing footer status line includes a compact summary alongside connection
and tray info:

```text
Agents 7 | Working 3 | Action 1 | Unread 2
```

- `Agents`: all active, non-archived agent sessions and discussions, including
  D. A discussion and its bound live implementer session are counted as separate
  rows because they can hold independent attention states.
- `Working`: C.
- `Action`: A.
- `Unread`: B.
- D has no separate count and is implied by the total.

Labels remain visible; color alone must not carry meaning. Action should be
more visually urgent than Unread.

## Active And Archive Lifecycle

Meaningful activity is a provider lifecycle event, provider output, or user
input sent to the agent. Merely focusing or previewing a session does not
refresh its activity timestamp.

A session leaves the active set when:

- Its tray is removed.
- The user explicitly archives it.
- It is idle with no meaningful activity for more than 14 days.

Safety exceptions:

- A and B do not silently age out while they still need attention.
- C does not silently age out. A C session with implausibly stale integration
  state becomes A with a stale/interrupted reason.

Removing a tray archives its sessions; it does not delete provider history.
Resuming prefers the original tray and pane when they still exist, otherwise
creates a pane in the saved tray or recreates the worktree tray if the path
still exists. Missing provider history or missing workspace leaves a visible
archived record with an unavailable reason. A resumed session enters D and
moves to C only after new input starts work.

## Provider Ownership And Adapters

The parent owns queue metadata and normalized lifecycle state. Codex, Claude
Code, and Antigravity remain the source of truth for conversation content and
resumability.

The provider-neutral event boundary covers:

```text
SessionStarted
TurnStarted
InputRequired(reason)
InputResolved
TurnCompleted(outcome)
SessionEnded
ActivityObserved
```

Event transport uses a parent-owned Unix domain socket (`MOE_AGENT_EVENT_SOCKET`)
and an observational hook forwarder (`workspace_parent --forward-agent-hook-event`).
The forwarder never blocks a provider hook: if the socket is unset or
unreachable it immediately outputs `{}` and exits 0.

Direct adapters:

- **Codex**: injects session-scoped lifecycle hooks via
  `--dangerously-bypass-hook-trust` and `-c hooks.<Event>=...`, plus
  `codex resume <id>`. Keeps app-server JSON-RPC adapter for structured events.
- **Claude Code**: injects session-scoped hooks via `--settings '{"hooks":...}'`
  covering `SessionStart`, `UserPromptSubmit`, `PermissionRequest`,
  `Elicitation`, `ElicitationResult`, `PermissionDenied`, `PostToolUse`,
  `PostToolUseFailure`, `Stop`, `StopFailure`, and `SessionEnd`, plus
  `claude --resume <id>`.
- **Antigravity (`agy`)**: handles camelCase hook payloads (`conversationId`,
  `hookEventName`: `SessionStart`, `PreInvocation`, `PostInvocation`,
  `PostToolUse`, `Stop` with `terminationReason`, `error`, and `fullyIdle`),
  plus `agy` on launch and `agy --resume <id>` on resume.

## Reconnect And Restart Contract

### Browser Disconnect Or Reload

- Parent, shell, agent, and helper processes continue without interruption.
- Child PTYs continue to be drained.
- Agent lifecycle events continue updating parent state.
- A completion that occurs while disconnected becomes B; it is not marked seen.
- Reconnect receives the current parent-owned queue, side-pane visibility,
  pane layout, and status snapshot.

### Parent Process Or Machine Restart

- Live process survival is not promised.
- Queue metadata and provider session IDs survive through parent persistence.
- A session that was A or C becomes A with `Interrupted - resume required`.
- Existing B and D state remains intact when provider history still exists.
- Selecting the session uses the provider's native resume mechanism.

## Required Validation

Use fake agents and fake provider adapters for default Bazel coverage. Do not
require real Codex, Claude Code, or Antigravity credentials.

At minimum, cover:

- Pure C++ state transitions, timestamps, attention counts, and deterministic
  sorting, including priority and D stack behavior.
- Quick-jump cycle behavior while B transitions to D and while a new A event
  arrives.
- Multiple sessions in one tray and exact pane targeting.
- Seen behavior for visible, hidden, previewed, disconnected, and split panes.
- Shell-ready launch acceptance and foreground-process refusal.
- Unix-socket event channel and observational hook forwarder.
- Fake Codex, Claude Code, and Antigravity adapters producing identical
  normalized transitions.
- Side pane toggle, ordering, actions, and footer summary over WebSocket.
- `fzf` Recent/Archive stable-ID selection, mode switching, priority, archive,
  and confirmation.
- Browser disconnect/reconnect and persisted restart reconciliation.
- Missing provider history, missing workspace, and failed resume behavior.
