# My Opiniated Editor

Browser-served, keyboard-first development workspace.

## Setup

Required tools on NixOS:

```bash
nix shell nixpkgs#bazelisk nixpkgs#clang-tools
```

Install the local hook (delegates to the current worktree's tracked
`tools/git-hooks/pre-commit` without touching other hooks such as
`commit-msg`):

```bash
tools/git-hooks/install.sh
```

## Commands

```bash
bazel --batch test //...
tools/bazel/refresh_compile_commands.sh
bazel run //tools/python:pyformat -- --check .
```

## Bazel Cache

The checked-in `.bazelrc` stores compiled actions in
`~/.cache/my-opiniated-editor/bazel/disk`. Bazel shares this content-addressed
cache across all worktrees while keeping each worktree's output base separate,
so concurrent builds remain independent. Bazel garbage-collects the cache in
the background when it grows beyond 10 GiB.

## Browser Bridge

After deploying a runtime for the public port, run the bridge from a shell
with that port's service stopped:

```bash
tools/bridge/run_bridge.sh 17682 7682
tools/bridge/run_bridge.sh 17683 7683 /path/to/worktree
```

For boot startup and manual restart, see [tools/bridge/README.md](tools/bridge/README.md).
