# Idea Ledger and Agent-Initiated Tray Spawning

## Purpose

The Idea Ledger gives the user, Antigravity (`agy`), and Codex (`codex`) one
shared, global backlog of features, refactors, bugs, and future work managed by
`my-opiniated-editor` (`moe`).

Two workflows build on the same parent-owned engine:

1. **Pick and Dispatch from the Ledger**: The user (from desktop or mobile)
   selects any ledger item and sends it directly to a new worktree tray + agent,
   an existing tray, or (once merged) a Multi-Provider Discussion.
2. **Direct Agent-Initiated Tray Spawning**: Running `agy` or `codex` agents
   can call the exact same tray+agent spawner (`moe spawn`) to spin up
   background worktree trays with child agents on their own, without stealing
   the user's active focus.

## Architecture and Persistence

- **Global MOE-Managed Store**: Persisted as a protobuf index under
  `$MOE_STATE_DIRECTORY/ledger/ledger.pb` (default
  `~/.local/state/my-opiniated-editor/ledger/ledger.pb`), with a sibling
  `.lock` file. MOE never writes untracked ledger files into project git
  worktrees.
- **Concurrency Safety**: `LedgerStore` uses `flock` shared/exclusive locking
  plus atomic temp-file write + rename. `LedgerManager` reloads on change before
  every mutation, so concurrent edits from the browser UI, multiple running
  agents, and external CLI invocations never clobber one another.
- **Scoped Filtering**: Items carry an optional canonical `repository_root`
  (auto-detected from the caller's cwd when using the CLI, or selectable in the
  UI) and can be filtered globally (`All Repos`) or per repository.
- **Optional Priority Scores (0-100, Per Model + Human)**: Each item can record
  at most one integer priority score (`0` to `100`) per scorer: `"human"` (with
  `"user"` normalized to `"human"`) plus any model identifier (case-normalized,
  for example `gpt-5.4`, `claude-opus-4-6`, `gemini-2.5-pro`). Within each
  status group (`In Progress`, `Open`, `Done`, `Archived`), items sort by the
  average of their recorded priority scores descending (`NULLS LAST`), with
  unscored items falling back to `updated_at_ms` descending. Both the desktop
  side pane and `moe ledger list --sort` also allow sorting by a specific
  scorer (`human` or any model) or `recent`.

## Unified Tray + Agent Spawning (`execute_tray_agent_spawn`)

Both browser dispatches (`LEDGER_ACTION` / `AGENT_ACTION`) and agent CLI calls
(`moe spawn` over `WorkspaceIpcChannel`) funnel through
`execute_tray_agent_spawn(...)` in `src/parent/workspace_parent_ledger.cc`:

- **New Worktree Tray**: When `--branch` (or `trayMode: "new"`) is supplied,
  the parent runs `--provision-worktree` asynchronously (up to
  `MAX_CONCURRENT_TRAY_PROVISIONS = 4`), opens the resulting worktree tray,
  launches the requested provider (`codex`, `antigravity`/`agy`, `claude`, or
  `zsh`) with the prompt, and links the tray + session back onto the ledger
  item (if `--ledger-id` / `itemId` was supplied).
- **Existing Tray**: When `--tray` (or `trayMode: "existing"`) is supplied, the
  parent opens/locates that tray and launches the agent (splitting a pane if
  the tray already has active work).
- **Background by Default for Agent Spawns**: User-initiated dispatches focus
  the newly created tray (`focus = true`). Agent-initiated spawns default to
  `focus = false`, using `TrayManager::open_worktree_in_background` /
  `open_in_background` and `split_tray_focused_pane` so the user's active tray
  is never interrupted.
- **Visible Provenance**: Spawned `AgentSession` records persist optional
  `spawned_by`, `ledger_item_id`, and `spawn_depth` fields. Desktop and mobile
  Agent Queues render provenance chips (`via Agy (main)`, `Ledger ldg-3`) so
  background-spawned agents are immediately identifiable.
- **Spawn-Depth Guardrail**: Every launched agent receives `MOE_SPAWN_DEPTH`
  (and `MOE_LEDGER_ITEM_ID` when dispatched from a ledger item) in its
  environment. The default maximum agent spawn depth is `1` (configurable via
  `MOE_MAX_AGENT_SPAWN_DEPTH`, hard-capped at `4`). Attempts at or above the
  limit are refused with an explicit error directing the agent to log follow-up
  ideas to the ledger instead.

## CLI and Shell Integration

Every MOE-managed pane prepends a materialized `bin/moe` wrapper to `PATH` (in
addition to interactive `moe()` shell functions in `pane_init.sh` and
`pane_init.fish`), so both interactive shells and non-interactive agent tool
calls (`sh -c`, `bash -c`, `zsh -c`) can invoke `moe` directly:

- `moe ledger add "<title>" [--details <text> | --details-file <path>] [--repo <path> | --global] [--branch <name>] [--tag <tag>]... [--by <author>] [--score <0-100|scorer=0-100>]... [--model <name> | --scorer <name> | --human] [--json]`
- `moe ledger list [--status open|in_progress|done|archived|all] [--repo <path>] [--sort priority|recent|human|<model>] [--json]`
- `moe ledger show <id> [--json]`
- `moe ledger score <id> (<0-100> | --clear) [--model <name> | --scorer <name> | --human] [--json]`
- `moe ledger update <id> ... [--score <0-100|scorer=0-100>]... [--clear-score <scorer>]...`
- `moe ledger done|archive|reopen|delete <id> [--json]`
- `moe trays [--json]`
- `moe spawn [--branch <name> [--repo <path>] | --tray <key-or-path>] [--provider codex|agy|claude|zsh] [--mode agent|discussion] [--prompt <text> | --prompt-file <path> | --prompt-stdin] [--ledger-id <id>] [--focus] [--json]`

`moe ledger` uses **dual transport**: it prefers the live parent Unix socket
(`MOE_WORKSPACE_SOCKET`) for immediate UI snapshots, and transparently falls
back to `flock`-locked direct `LedgerStore` access when invoked from outside a
live MOE session (for example, an external `agy` or `codex` session).

`moe spawn` and `moe trays` require a live `MOE_WORKSPACE_SOCKET`.

## UI Surfaces

- **Desktop Side Pane**: Collapsible `#ledger-side-pane` toggled via
  `Hold Esc + B` or the `Ledger` footer button, plus `#ledger-dispatch-dialog`
  for editing the prompt, picking `Single Agent` vs `Multi-Agent Discussion`,
  selecting a provider, and targeting a new worktree tray or existing tray.
- **Desktop Fuzzy Ledger Picker (`LedgerOverlay`)**: Keyboard-first `fzf`
  bottom-half overlay opened via `Hold Esc + Shift + B` or the `Picker` button
  in the Ledger side pane header, with a live `--ledger-preview` pane showing
  full metadata, details, tags, and linked tray/session.
  - `Tab`: switch between `Active` (Open + In Progress) and `All` views.
  - `Enter`: close the picker and open `#ledger-dispatch-dialog` prefilled for
    the selected item (`openLedgerDispatch` UI event).
  - `Hold Esc + O / G / L`: quick-dispatch the highlighted item straight to
    Codex / Agy / Claude (creating a new worktree tray when the item carries a
    registered repository, or launching in the active tray otherwise).
  - `Hold Esc + J`: jump to the highlighted item's linked session or tray.
  - `Hold Esc + D`: toggle the highlighted item between Done and Open.
  - `Hold Esc + X`: archive the highlighted item.
- **Mobile PWA**: `Ledger` tab in the sheet tab bar (`Agents | Panes | Trays |
  Ledger`) with quick idea capture, status filters, linked-session Jump, and
  one-tap Launch pre-populating the New Agent sheet.
- **Wire Protocol**: Browser-to-bridge discriminator `'G'` (`LEDGER_ACTION`)
  carries JSON `BrowserLedgerAction` payloads; parent pushes `ledgerSnapshot`
  and `openLedgerDispatch` over `UI_EVENT` (`'4'`), and lightweight
  counts/open/pickerView/notice state inside `parent.status`.

## Agent Skills Installation

Canonical skill instructions live inside the MOE repository:

- `.agents/skills/moe-ledger-and-trays/SKILL.md` (canonical, loaded by
  Antigravity)
- `.codex/skills/moe-ledger-and-trays/` (Codex test-enforced mirror of
  `SKILL.md`, plus `agents/openai.yaml`)
- `.claude/skills/moe-ledger-and-trays/` (Claude Code test-enforced mirror of
  `SKILL.md`)

Run `tools/skills/install.sh` to install global symlinks in
`~/.codex/skills/moe-ledger-and-trays` and
`~/.gemini/config/skills/moe-ledger-and-trays` pointing to the MOE `master`
worktree (or pass `--current` / `--worktree <path>` to link another worktree).

## Integration Seam with Multi-Provider Discussions

The `multi-agent` branch defines first-class Multi-Provider Discussions
(`plan/product/multi-provider-discussions.md`). This branch prepares the exact
seam so integration is localized to one function:

- `LedgerDispatchMode::MULTI_AGENT_DISCUSSION` (`"discussion"`) is already
  persisted on `LedgerItem` (along with `linked_discussion_id`), accepted by
  both `BrowserLedgerAction` and `moe spawn --mode discussion`, and exposed in
  `#ledger-dispatch-dialog`.
- `dispatch_to_multi_provider_discussion(TrayAgentSpawnRequest const&)` in
  `src/parent/workspace_parent_ledger.cc` currently returns a clean,
  non-destructive error explaining that Multi-Provider Discussions requires the
  `multi-agent` engine.
- Once `multi-agent` merges `DiscussionManager` into `parent_lib`, wiring it in
  requires only replacing `dispatch_to_multi_provider_discussion(...)` to start
  a discussion with `request.initial_prompt` / target tray and pass the
  resulting `discussion_id` to `LedgerManager::record_dispatch(...)`.
