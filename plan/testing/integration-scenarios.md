# Integration Scenarios

These scenarios should become automated tests or documented manual checks. They
represent the workflows that matter most.

## Parent PTY Attach

Scenario:

1. Start bridge.
2. Start or attach parent C++ workspace app under one PTY.
3. Connect browser/client.
4. Verify initial screen renders.
5. Send keyboard input.
6. Verify parent app receives input.

Assertions:

- Only one parent PTY is exposed by the bridge.
- Parent process survives browser disconnect.
- Reconnect attaches to the same parent process.

Current automated coverage:

- `//test/integration:workspace_parent_pty_test` starts the C++ parent under a
  real PTY, sends keyboard input to the configured shell, observes shell output,
  and exits cleanly.
- `//src/bridge:parent_pty_session_test` verifies the owned C++ PTY session
  keeps one parent PID alive while clients come and go in the future bridge.
- `//src/bridge:parent_ws_bridge_integration_test` verifies the owned C++ bridge
  keeps the same parent PID across WebSocket reconnect.
- `//src/bridge:parent_ws_bridge_integration_test` verifies the bridge can serve
  HTTP assets while a WebSocket is open, matching browser refresh behavior.
- `//src/bridge:parent_ws_bridge_integration_test` verifies two simultaneous
  WebSocket clients can attach to one parent PTY and receive the same output.
- `//src/bridge:parent_ws_bridge_integration_test` verifies the bridge serves
  the thin browser client assets.
- `//src/bridge:parent_ws_bridge_integration_test` verifies token-free browser
  and WebSocket URLs, rejects non-loopback binds, and rejects the removed unsafe
  override.
- `//tools/bridge:https_proxy_test` verifies authenticated HTTP forwarding,
  exact WebSocket origin enforcement, and WebSocket tunneling through the
  HTTPS proxy boundary.
- `//src/bridge:http_protocol_test` covers case-insensitive HTTP header lookup,
  including the WebSocket key spelling received through Tailscale Funnel.
- Manual browser check on 2026-07-07 confirmed the network page loads, status
  reaches connected, two tabs show the same parent content, and refresh works.
- Clipboard is intentionally parked until the HTTPS path has a focused live
  smoke check.

Deferred focused coverage:

- Verify resize propagation against the shell-backed parent PTY.
- Verify process identity with a dedicated PID check rather than temporary
  parent-app commands.

## Full-Screen Terminal Compatibility

Scenario:

1. Open a parent-owned terminal pane.
2. Start `vim` in a child PTY.
3. Enter insert mode.
4. Type text.
5. Save and quit.
6. Verify file contents.

Assertions:

- Alternate screen mode works.
- Resize works while `vim` is open.
- Escape/meta keys reach the child PTY correctly.
- Parent pane focus and layout survive child process exit.

This is an early compatibility milestone only. The built-in editor should
replace `vim` for normal editing quickly.

## Multiple CLI Agents

Scenario:

1. Start two fake agent CLIs in separate parent-owned child PTYs.
2. Each fake agent emits a different plan.
3. Parent app captures both transcripts.
4. User switches between agent panes with keyboard commands.
5. User sends targeted feedback to one agent.

Assertions:

- Agent sessions have separate IDs and transcripts.
- Agent sessions can be filtered by status.
- Agent sessions can be opened through the finder.
- Feedback goes to the selected agent only.
- Killing one agent does not disturb the other.
- Plans remain discoverable after pane focus changes.

Real Codex/Claude CLI tests should be manual or opt-in at first.

## Multi-Provider Design Discussion

Scenario:

1. Open a generic temporary git repository (non-MOE, no Bazel) in a tray.
2. Start a multi-provider discussion with two fake read-only provider CLIs.
3. Provider 1 proposes a design with a working assumption; Provider 2 pushes
   back with concrete file:line evidence; Provider 1 revises; Provider 2 signs
   off (`AGREED`) and verifies the curated trail.
4. User submits a nudge; providers loop (non-last speaker first) until they
   reach agreement again.
5. User triggers Handoff, edits the brief preview, and launches one interactive
   fake implementer pane.

Assertions:

- Discussion creation freezes the resolved absolute workspace directory
  (including when started from an anonymous tray rather than silently using
  `$HOME`) and persists outside the repository working tree (`git status`
  remains clean).
- Pure technical splits that hit the 6-turn cap or diminishing returns land in
  `B (Unread)` as `Recommendation with dissent`, not `A (Needs action)`, and
  display per-point provider stances ordered `Controversial` (red) ->
  `Pending` -> `Agreed` (green) with visible labels keyed by
  `(brief_revision, point_id, revision)` (including Turn-6 new
  alternatives/points staying unverified/pending without exceeding the 6-turn
  cap, and immediate verification invalidation when a user nudge arrives).
- Batched product decisions trigger `A (Needs action)` only after unblocked
  work completes and close only via user-owned `answered_decision_ids`.
- Discussion appears in the unified Agent Queue (`Hold Esc + Q`, `Hold Esc + A`,
  priority, `Hold Esc + J`) via tagged destination without mutating
  `PaneLayout`, tracks seen state via versioned `summary_revision`, refreshes
  thread details on browser reconnect, and survives parent restart
  reconciliation (`C -> A Interrupted` with invalidated `attempt_id`).

## Coding-Phase Cross-Provider Review

Scenario:

1. In a temporary git repository, bind a live fake implementer pane to a
   discussion and modify tracked and untracked files.
2. Trigger `Review diff`; the fake reviewer inspects the captured snapshot
   material (using the reconciled diff base) and returns actionable findings.
3. Findings are queued in the Discussion and delivered into the live
   implementer pane via the deliberate **Send to implementer** action (which
   revalidates session identity, checkpoint, pass number, and snapshot
   freshness at delivery and before any delayed `Enter`).
4. Test all three reply/fallback paths:
   - Live implementer posts a `(session_id, checkpoint_id, pass_number)`-bound
     `rebuttal` with per-finding `finding_stances` keyed by `(finding_id,
     resolution_revision)` through `WorkspaceIpcChannel` (`review_reply` via
     `MOE_WORKSPACE_SOCKET`) and the reviewer re-evaluates (either accepting the
     resolution as `Agreed` or leaving the finding `Controversial` [red]).
   - Live implementer edits code and sends `fixed` with `finding_stances`,
     leaving snapshot verification `Pending` until the reviewer completes a
     fresh review pass on the new snapshot and marks it `Verified` (and if
     `fixed` arrives on Turn 6, stopping at the cap in `Pending verification`).
   - Live implementer edits code and finishes via `Stop` without an explicit
     IPC reply; MOE marks the checkpoint ready for manual recheck rather than
     auto-launching a review in v1.
5. Mutate a workspace file while a review pass is in flight (both on a clean
   pass and on a findings pass), and replay a duplicate/stale-pass IPC reply.

Assertions:

- Both `Verified` verdicts and findings delivery apply only to the exact
  reviewed snapshot fingerprint; concurrent working-tree edits mark the review
  stale and block delivery until rechecked.
- Per-finding resolution agreement (`Agreed` vs `Controversial` vs `Pending`,
  from explicit stances on `(finding_id, resolution_revision)`) is tracked
  distinctly from snapshot verification (`Verified`, earned only when the
  reviewer signs off on the updated snapshot).
- Automatic findings paste is disabled by default in v1; deliberate delivery
  revalidates bound session, checkpoint, pass, and snapshot freshness at send
  and before delayed `Enter`.
- Duplicate replies for the same pass and delayed replies from older passes are
  ignored; `Stop` and IPC replies arriving in either order reconcile cleanly.
- Coding review bursts respect the 6-turn ceiling and diminishing-returns
  early stop (with Turn-6 `fixed` landing in `Pending verification`), surfacing
  findings with recorded dissent in red (`Controversial`) and findings with
  missing stances in neutral (`Pending`), without marking the snapshot
  `Verified`.
- An unchanged diff with no structured reply on `Stop` surfaces a clear notice
  instead of scraping terminal output.
- No fresh headless clone is spawned to speak for the live implementer.

## Agent Plan Views And Diffs

Scenario:

1. Fake agent emits an initial plan.
2. User opens the agent in plan-only view.
3. User annotates one plan section.
4. Fake agent emits a revised plan.
5. User opens a diff between latest and previous plan.
6. User sends feedback about only the changed section.

Assertions:

- Full UI view and plan-only view refer to the same agent session.
- Plan versions are stored separately.
- Section-level annotations survive plan revisions.
- Plan diff can identify changed sections or falls back to text diff.
- Feedback is sent to the selected agent session.

## Git Workspace Review

Scenario:

1. Create a temp git workspace with several commits.
2. Start one fake primary agent for that workspace.
3. Fake agent modifies, adds, and deletes files.
4. User opens latest updated files view.
5. User interactively selects a base commit.
6. User opens workspace diff from that base.

Assertions:

- Latest updated files match git status.
- File activity is associated with the agent session when known.
- Base commit selection updates workspace diff.
- Selected base commit persists for the workspace.
- Changed files are navigable from keyboard.

## Sub-Agent For Current File

Scenario:

1. Open a file in the built-in editor.
2. Put cursor on a function or select a range.
3. Trigger spawn-sub-agent shortcut.
4. Fake sub-agent receives file path, selection/range, workspace ID, and selected
   diff base.

Assertions:

- Sub-agent is linked to the current workspace.
- Sub-agent is marked as a sub-agent, not the primary workspace agent.
- Launch context includes current file and available diagnostics.
- Primary agent remains unchanged.

## Future Clipboard From Server To Browser

Status: parked until HTTPS/reverse-proxy support exists.

Do not add clipboard integration tests during Phase 1. Once the browser path
runs in a secure context, add tests around the concrete protocol chosen at that
time.

## Bazel Self-Build

Scenario:

1. Open this repo in the parent app.
2. Run `bazel test //...` from inside the workspace.
3. Parse build/test status.
4. Open first failure if present.

Assertions:

- Bazel command uses the current project environment.
- Output is captured and searchable.
- Failures can be linked back to files or targets.
- The same command can run from the command palette.

## Built-In Editor Self-Edit

Scenario:

1. Open a source file in the built-in editor.
2. Make a small edit.
3. Save.
4. Run the relevant Bazel test.
5. Revert or make a second edit.

Assertions:

- File bytes on disk match expected output.
- Dirty state clears only after a successful save.
- Undo/redo works before save.
- Build/test command sees saved contents.

## Browser Reload

Scenario:

1. Open workspace in browser.
2. Start shell, fake agent, and editor panes.
3. Reload browser.
4. Reattach to parent app.

Assertions:

- Parent app survives reload.
- Child sessions remain listed.
- The bridge does not spawn a duplicate parent process.
- Clipboard/status sideband reconnects cleanly.

## LSP Diagnostics

Scenario:

1. Open a tiny C++ Bazel fixture.
2. Start clangd.
3. Introduce a compile error.
4. Observe diagnostic.
5. Fix error and observe diagnostic clearing.

Assertions:

- Diagnostic ranges are stable.
- Diagnostics link to files and Bazel targets when known.
- Diagnostics can be copied or attached to agent feedback.
