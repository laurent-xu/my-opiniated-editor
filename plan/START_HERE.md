# Start Here

Evergreen current-state index for MOE (`my-opiniated-editor`). Use the linked
docs as deep references rather than required pre-reading.

## Architecture And Invariants

- Owned C++23 parent process (`src/parent`) manages trays, panes, child PTYs,
  agent sessions, idea ledger, discussions, clipboard, and file search.
- Thin C++ WebSocket bridge (`src/bridge`) serves one primary parent PTY plus
  tagged raw pane view streams (`src/parent/view`) on loopback only.
- Loopback Python HTTPS/auth proxy (`tools/bridge/https_proxy.py`) provides TLS,
  scrypt auth, SQLite sessions, and Web Push behind Tailscale Funnel
  (`:443 -> 127.0.0.1:7682 -> 17682` prod;
  `:10000 -> 127.0.0.1:7683 -> 17683` manual test).
- Own the productivity model in C++; keep browser/proxy plumbing thin.
- Bazel (`bazel --batch test //...`) and deterministic fake-CLI/process tests
  are the primary confidence gate; NixOS is the dev environment, not a feature.

## Shipped Capabilities

- **Panes and Terminal Views**: Per-tray N-ary pane layout (`src/parent/pane`),
  independent child PTY and libvterm screen per leaf (`src/parent/terminal`),
  held-Escape layout/navigation controls, xterm.js leaves, reconnect-safe state.
- **Worktree Trays**: Bare/worktree repo registry, async provisioning/removal,
  and `fzf` worktree overlay (`src/parent/tray`, `src/parent/worktree`).
- **Agent Session Queue**: Provider-neutral queue (`src/parent/agent`) for
  Codex, Claude Code, and Antigravity (`agy`) via direct adapters/hooks,
  A/B/C/D attention model, side pane, fuzzy picker, and resume/archive.
- **Idea Ledger and Tray Spawning**: Global `flock`-locked protobuf ledger
  (`src/parent/ledger`), `moe ledger|trays|spawn` CLI (IPC or direct fallback),
  priority scoring, background spawning with provenance and depth guardrails,
  desktop side pane, and fuzzy picker.
- **Multi-Provider Discussions**: Parallel Synthesis and ping-pong turns
  (`src/parent/discussion`), Discussion Autopilot zero-click handoff and
  coding-phase diff review, and real-CLI verification (`tools/discussion`).
- **Clipboard, Search, and Mobile**: Persistent clipboard history + overlay
  (`src/parent/clipboard`) with optional Chrome MV3 two-way sync extension
  (`tools/chrome_extension`); async fuzzy/regex file search side pane + preview
  (`src/parent/search`) with Neovim/`TextEditorOverlay` handoff; Mobile PWA
  (`src/bridge/browser/mobile_*`) with Agents/Panes/Trays/Ledger sheets and
  Web Push (`tools/bridge/web_push.py`).

## Open Gaps And Non-Goals

- **Open gaps**: Built-in C++ text editor (currently Neovim /
  `TextEditorOverlay`); integrated LSP/diagnostics and self-hosting build UI;
  vendoring xterm.js instead of loading from CDN; TypeScript or headless-browser
  E2E automation beyond Node UI behavior tests.
- **Non-goals for now**: VS Code extension compatibility, browser-owned process
  topology, multiple bridge-owned PTYs, rich Nix UI/workflows, general plugin
  systems, and browser-native editor architecture before the parent needs it.

## Core Workflows And Skills

- Default test gate: `bazel --batch test //...` (Python format check:
  `bazel --batch run //tools/python:pyformat -- --check .`).
- Refresh compile database: `tools/bazel/refresh_compile_commands.sh`.
- Commits: use `tools/git/commit` (pass `--amend` explicitly when amending so
  the pre-commit hook checks the complete proposed commit).
- Checked-in skills live canonically at `.agents/skills/<name>/SKILL.md` and
  are mirrored into `.codex/skills/` and `.claude/skills/` (enforced by
  `//tools/skills:skill_paths_test`):
  - `$run-bazel-tests`: Bazel test selection, triage, and NixOS constraints.
  - `$manual-test`: Rebase onto `origin/master` and restart port-7683 services
    (Tailscale Funnel `:10000` / loopback `https://127.0.0.1:7683/`).
  - `$moe-ledger-and-trays`: Global Idea Ledger and tray/agent spawning
    (installed globally via `tools/skills/install.sh`).

## Doc Map

- Product: [Agent Session Queue](product/agent-session-queue.md),
  [Idea Ledger & Spawning](product/ledger-and-agent-spawning.md),
  [Multi-Provider Discussions](product/multi-provider-discussions.md),
  [Keyboard UX](product/keyboard-first-ux.md).
- Architecture: [System Architecture](architecture/system-architecture.md),
  [Bridge Protocol](architecture/browser-bridge-protocol.md),
  [Git Workspace Model](architecture/git-workspace-model.md),
  [Bridge Services](../tools/bridge/README.md).
- Index & Decisions: [Full Plan Index](README.md),
  [Testing Plan](testing/README.md),
  [Decision 0001](decisions/0001-own-parent-cpp-workspace.md),
  [Decision 0002](decisions/0002-bridge-technology.md),
  [Decision 0003](decisions/0003-lsp-bazel-project-environment.md).
