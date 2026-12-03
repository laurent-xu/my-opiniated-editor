#!/usr/bin/env bash
set -euo pipefail

# Build first, persist the selected worktree, then restart one port-keyed
# systemd user service pair.
if [[ "$#" -lt 1 || "$#" -gt 2 || ! "$1" =~ ^[0-9]{1,5}$ ]]; then
  echo "usage: $0 <port> [worktree]" >&2
  exit 2
fi
port="$((10#$1))"
if ((port < 1 || port > 65535)); then
  echo "HTTPS port must be between 1 and 65535" >&2
  exit 2
fi

script_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
repo_root="$(cd -- "${script_dir}/../.." && pwd)"
worktree_argument="${2:-${repo_root}}"
if [[ ! -d "${worktree_argument}" ]]; then
  echo "worktree must be an existing directory: ${worktree_argument}" >&2
  exit 2
fi
worktree="$(cd -- "${worktree_argument}" && pwd -P)"

cd "${worktree}"

state_root="${XDG_STATE_HOME:-${HOME:?HOME is required when XDG_STATE_HOME is unset}/.local/state}"
state_directory="${state_root}/my-opiniated-editor/instances/port-${port}"
mkdir -p -- "${state_directory}"
state_directory="$(cd -- "${state_directory}" && pwd -P)"
exec 9>"${state_directory}/deploy.lock"
flock 9

bazel --batch build \
  //src/bridge:parent_ws_bridge \
  //src/parent:workspace_parent

# Copy the runtime before changing either service. The parent locates its
# shared libraries through an executable-relative Bazel runfiles path.
runtime="$(mktemp -d -- "${state_directory}/runtime.XXXXXXXX")"
trap 'rm -rf -- "${runtime}"' EXIT
install -- bazel-bin/src/bridge/parent_ws_bridge bazel-bin/src/parent/workspace_parent "${runtime}"
parent_runfiles="workspace_parent.runfiles/_main"
mkdir -p -- "${runtime}/${parent_runfiles}"
cp -RL -- bazel-bin/src/parent/"${parent_runfiles}"/_solib_* "${runtime}/${parent_runfiles}/"

previous_runtime="$(readlink -- "${state_directory}/runtime" || true)"
bridge_service="my-opiniated-editor-bridge@${port}.service"
https_service="my-opiniated-editor-bridge-https@${port}.service"
systemd_worktree="${worktree//\\/\\\\}"
systemd_worktree="${systemd_worktree//\"/\\\"}"
systemd_runtime="${runtime//\\/\\\\}"
systemd_runtime="${systemd_runtime//\"/\\\"}"
trap - EXIT
printf \
  '[Service]\nEnvironment="MOE_BRIDGE_WORKTREE=%s"\nEnvironment="MOE_BRIDGE_RUNTIME=%s"\nExecStart=\nExecStart="%s/tools/bridge/run_bridge.sh" ${MOE_BRIDGE_HTTP_PORT} %%i\n' \
  "${systemd_worktree}" "${systemd_runtime}" "${systemd_worktree}" |
  systemctl --user edit --stdin --drop-in=50-worktree.conf \
    "${bridge_service}"
printf \
  '[Service]\nEnvironment="MOE_BRIDGE_WORKTREE=%s"\nExecStart=\nExecStart="%s/tools/bridge/run_https_proxy.sh" ${MOE_BRIDGE_HTTP_PORT} %%i\n' \
  "${systemd_worktree}" "${systemd_worktree}" |
  systemctl --user edit --stdin --drop-in=50-worktree.conf \
    "${https_service}"
systemctl --user restart "${bridge_service}"
systemctl --user restart "${https_service}"

ln -s -- "${runtime##*/}" "${runtime}/current"
mv -Tf -- "${runtime}/current" "${state_directory}/runtime"
if [[ "${previous_runtime}" =~ ^runtime\.[[:alnum:]]{8}$ ]]; then
  rm -rf -- "${state_directory}/${previous_runtime}"
fi
