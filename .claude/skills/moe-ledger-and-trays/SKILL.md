---
name: moe-ledger-and-trays
description: Log future feature ideas or follow-up work to MOE's shared global Idea Ledger, inspect ledger items and workspace trays, and spawn new MOE worktree trays with Codex, Agy, Claude, or Zsh agents. Use whenever the user asks to record an idea for later, check the ledger, mark a ledger item done, or start another agent in a new or existing MOE tray.
---

# MOE Idea Ledger and Tray Spawning

Use `moe` to interact with `my-opiniated-editor`'s global Idea Ledger and
parent-owned tray/agent spawner.

## Command Invocation

Inside any MOE-managed pane or agent session, `moe` is on `PATH`:

```bash
moe ledger ...
moe spawn ...
moe trays
```

If a subshell stripped `PATH`, call the helper binary directly:

```bash
"$MOE_WORKSPACE_HELPER" --moe ...
```

- `moe ledger ...` works both inside a live MOE session (over
  `MOE_WORKSPACE_SOCKET` with instant UI refresh) and outside MOE (using
  `flock`-locked direct persistence in `$MOE_STATE_DIRECTORY/ledger/`).
- `moe trays` and `moe spawn` require a live `MOE_WORKSPACE_SOCKET`.

## Logging and Managing Ideas (`moe ledger`)

Log a new feature idea, bug, or follow-up task:

```bash
moe ledger add "Short descriptive title" \
  --details "Context, files, acceptance notes" \
  --branch feat/optional-branch-slug \
  --tag area \
  --json
```

Useful flags:

- `--repo <path>`: Associate the item with a specific repository root. By
  default, `moe` auto-detects the repository root from your current working
  directory.
- `--global`: Record a cross-repository idea with no repo filter.
- `--details-file <path>` / `--details-stdin`: Supply longer multi-line notes.
- `--by <author>`: Defaults automatically from `MOE_AGENT_PROVIDER` (`Agy`,
  `Codex`, `Claude`, or `user`).
- `--score <0-100|scorer=0-100>` (repeatable) with optional
  `--model <name> | --scorer <name> | --human`: Record optional priority scores
  from `0` to `100` (one score per model plus `"human"`). Ledger items sort
  within each status by average priority score descending (unscored last).

Inspect, score, and update items:

```bash
moe ledger list [--status open|in_progress|done|archived|all] [--repo <path>] [--sort priority|recent|human|<model>] [--json]
moe ledger show <ldg-id> [--json]
moe ledger score <ldg-id> <0-100> [--model <name> | --scorer <name> | --human] [--json]
moe ledger score <ldg-id> --clear [--model <name> | --scorer <name> | --human] [--json]
moe ledger update <ldg-id> [--title ...] [--details ...] [--branch ...] [--tag ...] [--status ...] [--score ...] [--clear-score <scorer>] [--json]
moe ledger done <ldg-id>
moe ledger reopen <ldg-id>
moe ledger archive <ldg-id>
```

When scoring an idea as an AI model, pass `--model <your-model-name>` (for
example `--model gpt-5.4` or `--model claude-opus-4-6`) so each model records
its own distinct score alongside the human score.

When you were dispatched from a ledger item, `$MOE_LEDGER_ITEM_ID` is set in
your environment. Once your work is complete and verified, mark it done:

```bash
moe ledger done "$MOE_LEDGER_ITEM_ID"
```

## Inspecting Trays and Spawning Agents (`moe trays` / `moe spawn`)

Inspect registered repositories and live trays first if needed:

```bash
moe trays --json
```

Start a new worktree tray with an agent (runs in the background by default so
it does not steal the user's active focus):

```bash
moe spawn \
  --branch feat/my-parallel-task \
  --provider codex \
  --prompt "Clear, self-contained task brief" \
  --json
```

Other options:

- `--repo <path>`: Repository root (auto-detected from cwd or active tray when
  omitted).
- `--tray <tray-key-or-path>`: Launch into an existing tray instead of creating
  a new worktree tray (splits a pane if the tray is already busy).
- `--provider codex|agy|claude|zsh`: Agent provider or shell (defaults to
  `codex`).
- `--prompt-file <path>` / `--prompt-stdin`: Pass multi-line instructions safely.
- `--ledger-id <ldg-id>`: Link the spawned tray and agent to an existing ledger
  item (transitions the item to `in_progress` and uses its prompt if `--prompt`
  is omitted).
- `--mode agent|discussion`: Single-agent launch (`agent`, default) or
  Multi-Provider Discussion (`discussion`, active once the `multi-agent` engine
  is enabled).
- `--focus`: Switch the user's active desktop tray to the spawned tray. Omit by
  default unless the user explicitly asked to jump to it.

## Guardrails

- **No focus stealing**: Leave `--focus` unset for agent-initiated spawns so
  the user's current tray stays undisturbed; the new session appears in the
  Agent Queue with visible provenance (`spawnedBy`, `ledgerItemId`).
- **Spawn-depth limit**: MOE tracks `MOE_SPAWN_DEPTH` across spawned agents
  (default max depth `1`, configurable via `MOE_MAX_AGENT_SPAWN_DEPTH`). If
  `moe spawn` returns a depth-limit error, do not try to bypass it -- log the
  follow-up work to the ledger with `moe ledger add` so the user can review and
  dispatch it.
- **Keep repo trees clean**: Never create ad hoc `TODO.md` or ledger files in
  project git working trees; always use `moe ledger`.
