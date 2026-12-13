#!/usr/bin/env bash
set -euo pipefail

usage() {
  cat <<'EOF'
Usage: tools/skills/install.sh [--current | --worktree <path>]

Installs global Codex and Antigravity skill symlinks pointing into the MOE
repository so skills stay tracked in git without duplicating files.

Options:
  --current           Link to the current git worktree instead of master.
  --worktree <path>   Link to an explicit MOE worktree path.
  -h, --help          Show this help text.
EOF
}

resolve_master_worktree() {
  local current_wt=""
  local fallback_main=""
  while IFS= read -r line; do
    case "$line" in
      "worktree "*)
        current_wt="${line#worktree }"
        ;;
      "branch refs/heads/master")
        printf '%s\n' "$current_wt"
        return 0
        ;;
      "branch refs/heads/main")
        fallback_main="$current_wt"
        ;;
    esac
  done < <(git worktree list --porcelain)

  if [ -n "$fallback_main" ]; then
    printf '%s\n' "$fallback_main"
    return 0
  fi
  git rev-parse --show-toplevel
}

install_symlink() {
  local link_path="$1"
  local target_path="$2"

  mkdir -p "$(dirname "$link_path")"
  if [ -L "$link_path" ] || [ -f "$link_path" ]; then
    rm -f "$link_path"
  elif [ -d "$link_path" ]; then
    rm -rf "$link_path"
  fi
  ln -s "$target_path" "$link_path"

  if [ -e "$target_path" ]; then
    printf 'Linked %s -> %s\n' "$link_path" "$target_path"
  else
    printf 'Linked %s -> %s (target will resolve once branch merges)\n' "$link_path" "$target_path"
  fi
}

mode="master"
explicit_worktree=""

while [ "$#" -gt 0 ]; do
  case "$1" in
    --current)
      mode="current"
      shift
      ;;
    --worktree)
      if [ "$#" -lt 2 ]; then
        printf 'error: --worktree requires a path\n' >&2
        exit 2
      fi
      mode="explicit"
      explicit_worktree="$2"
      shift 2
      ;;
    -h|--help)
      usage
      exit 0
      ;;
    *)
      printf 'error: unknown argument: %s\n' "$1" >&2
      usage >&2
      exit 2
      ;;
  esac
done

case "$mode" in
  master)
    target_worktree="$(resolve_master_worktree)"
    ;;
  current)
    target_worktree="$(git rev-parse --show-toplevel)"
    ;;
  explicit)
    target_worktree="$explicit_worktree"
    ;;
esac

codex_home="${CODEX_HOME:-$HOME/.codex}"
gemini_config_dir="${GEMINI_CONFIG_DIR:-$HOME/.gemini/config}"

install_symlink \
  "$codex_home/skills/moe-ledger-and-trays" \
  "$target_worktree/.codex/skills/moe-ledger-and-trays"

install_symlink \
  "$gemini_config_dir/skills/moe-ledger-and-trays" \
  "$target_worktree/.agents/skills/moe-ledger-and-trays"
