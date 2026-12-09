#!/usr/bin/env bash
set -euo pipefail

hook_path="$(git rev-parse --git-path hooks/pre-commit)"
mkdir -p "$(dirname "$hook_path")"

printf '%s\n' \
  '#!/usr/bin/env bash' \
  'set -euo pipefail' \
  'repo_root="$(git rev-parse --show-toplevel)"' \
  'exec "$repo_root/tools/git-hooks/pre-commit" "$@"' \
  >"$hook_path"

chmod 755 "$hook_path"
