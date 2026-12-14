"""Pull origin/master (--rebase) and restart a bridge instance from master."""

from __future__ import annotations

from collections.abc import Mapping
import fcntl
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time


DEFAULT_STARTUP_GRACE_SECONDS = 5.0
NIXOS_FALLBACK_BIN_DIRS = (
    "/run/wrappers/bin",
    "/run/current-system/sw/bin",
)
FORWARDED_ENV_KEYS = (
    "PATH",
    "HOME",
    "USER",
    "XDG_STATE_HOME",
    "XDG_CACHE_HOME",
    "XDG_CONFIG_HOME",
    "XDG_RUNTIME_DIR",
    "DBUS_SESSION_BUS_ADDRESS",
    "SSH_AUTH_SOCK",
    "GIT_TERMINAL_PROMPT",
    "PYTHONDONTWRITEBYTECODE",
    "NIX_SSL_CERT_FILE",
    "SSL_CERT_FILE",
    "MOE_BRIDGE_MASTER_WORKTREE",
    "MOE_BRIDGE_RESTART_SCRIPT",
)


def default_instance_state_directory(
    public_port: int, *, env: Mapping[str, str] | None = None
) -> Path:
    source = os.environ if env is None else env
    configured_state_home = source.get("XDG_STATE_HOME")
    if configured_state_home:
        state_root = Path(configured_state_home)
    else:
        home_value = source.get("HOME")
        home_path = Path(home_value) if home_value else Path.home()
        state_root = home_path / ".local" / "state"
    return state_root / "my-opiniated-editor" / "instances" / f"port-{public_port}"


def status_file_path(state_directory: Path) -> Path:
    return state_directory / "restart-master-status.json"


def lock_file_path(state_directory: Path) -> Path:
    return state_directory / "restart-master.lock"


def log_file_path(state_directory: Path) -> Path:
    return state_directory / "restart-master.log"


def build_command_environment(
    base_env: Mapping[str, str] | None = None,
) -> dict[str, str]:
    env = dict(os.environ if base_env is None else base_env)
    path_entries = [entry for entry in env.get("PATH", "").split(os.pathsep) if entry]
    for fallback_dir in NIXOS_FALLBACK_BIN_DIRS:
        if fallback_dir not in path_entries and os.path.isdir(fallback_dir):
            path_entries.append(fallback_dir)
    if path_entries:
        env["PATH"] = os.pathsep.join(path_entries)
    env["GIT_TERMINAL_PROMPT"] = "0"
    env["PYTHONDONTWRITEBYTECODE"] = "1"
    return env


def parse_worktree_list_porcelain(output: str) -> list[tuple[Path, str | None, bool]]:
    worktrees: list[tuple[Path, str | None, bool]] = []
    current_path: Path | None = None
    current_branch: str | None = None
    current_bare = False

    def flush() -> None:
        nonlocal current_path, current_branch, current_bare
        if current_path is not None:
            worktrees.append((current_path, current_branch, current_bare))
        current_path = None
        current_branch = None
        current_bare = False

    for raw_line in output.splitlines():
        line = raw_line.strip()
        if not line:
            flush()
            continue
        if line.startswith("worktree "):
            flush()
            current_path = Path(line[len("worktree ") :])
        elif line.startswith("branch "):
            current_branch = line[len("branch ") :]
        elif line == "bare":
            current_bare = True
    flush()
    return worktrees


def _resolve_git_executable(env: Mapping[str, str]) -> str:
    git = shutil.which("git", path=env.get("PATH"))
    if git is None:
        raise RuntimeError("git is required to locate and update the master worktree")
    return git


def resolve_master_worktree(
    current_worktree: Path,
    *,
    env: Mapping[str, str] | None = None,
    home: Path | None = None,
) -> Path:
    cmd_env = build_command_environment(env)
    configured = cmd_env.get("MOE_BRIDGE_MASTER_WORKTREE", "").strip()
    if configured:
        candidate = Path(configured).expanduser()
        if not candidate.is_dir():
            raise RuntimeError(
                f"configured master worktree does not exist: {candidate}"
            )
        return candidate.resolve()

    git = shutil.which("git", path=cmd_env.get("PATH"))
    if git is not None and current_worktree.is_dir():
        result = subprocess.run(
            [git, "-C", str(current_worktree), "worktree", "list", "--porcelain"],
            env=cmd_env,
            stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            check=False,
        )
        if result.returncode == 0:
            parsed = parse_worktree_list_porcelain(result.stdout)
            for path, branch, is_bare in parsed:
                if not is_bare and branch == "refs/heads/master" and path.is_dir():
                    return path.resolve()
            for path, _branch, is_bare in parsed:
                if not is_bare and path.name == "master" and path.is_dir():
                    return path.resolve()

    if home is not None:
        home_dir = home
    else:
        home_value = cmd_env.get("HOME")
        home_dir = Path(home_value) if home_value else Path.home()
    default_master = home_dir / "my-opiniated-editor" / "master"
    if default_master.is_dir():
        return default_master.resolve()

    raise RuntimeError("could not locate master worktree")


def _restart_script_path(master_worktree: Path, env: Mapping[str, str]) -> Path:
    configured = env.get("MOE_BRIDGE_RESTART_SCRIPT", "").strip()
    if configured:
        return Path(configured)
    return master_worktree / "tools" / "bridge" / "restart_bridge.sh"


def verify_master_worktree(
    master_worktree: Path, *, env: Mapping[str, str] | None = None
) -> None:
    cmd_env = build_command_environment(env)
    if not master_worktree.is_dir():
        raise RuntimeError(f"master worktree does not exist: {master_worktree}")

    restart_script = _restart_script_path(master_worktree, cmd_env)
    if not restart_script.is_file():
        raise RuntimeError(
            f"restart script missing in master worktree: {restart_script}"
        )

    git = _resolve_git_executable(cmd_env)
    branch_result = subprocess.run(
        [git, "-C", str(master_worktree), "symbolic-ref", "--short", "HEAD"],
        env=cmd_env,
        stdin=subprocess.DEVNULL,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        check=False,
    )
    if branch_result.returncode != 0:
        detail = _summarize_output(branch_result.stderr or branch_result.stdout)
        reason = detail or "detached HEAD"
        raise RuntimeError(
            f"master worktree {master_worktree} is not on branch master ({reason})"
        )
    branch_name = branch_result.stdout.strip()
    if branch_name != "master":
        raise RuntimeError(
            f"master worktree {master_worktree} is checked out on '{branch_name}', expected 'master'"
        )


def write_restart_status(status_file: Path, payload: dict[str, object]) -> None:
    status_file.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
    status_file.parent.chmod(0o700)
    serialized = json.dumps(payload, separators=(",", ":"), sort_keys=True) + "\n"
    descriptor, temporary_name = tempfile.mkstemp(dir=status_file.parent)
    temporary_path = Path(temporary_name)
    try:
        os.fchmod(descriptor, 0o600)
        with os.fdopen(descriptor, "w", encoding="utf-8") as output:
            output.write(serialized)
            output.flush()
            os.fsync(output.fileno())
        temporary_path.replace(status_file)
        status_file.chmod(0o600)
    except BaseException:
        temporary_path.unlink(missing_ok=True)
        raise


def read_restart_status(status_file: Path) -> dict[str, object] | None:
    try:
        parsed = json.loads(status_file.read_text(encoding="utf-8"))
    except (OSError, UnicodeDecodeError, json.JSONDecodeError):
        return None
    return parsed if isinstance(parsed, dict) else None


def is_restart_lock_held(lock_file: Path) -> bool:
    if not lock_file.exists():
        return False
    try:
        descriptor = os.open(lock_file, os.O_RDWR)
    except OSError:
        return False
    try:
        try:
            fcntl.flock(descriptor, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            return True
        else:
            fcntl.flock(descriptor, fcntl.LOCK_UN)
            return False
    finally:
        os.close(descriptor)


def is_restart_in_progress(
    status_file: Path,
    lock_file: Path,
    *,
    now: float | None = None,
    startup_grace_seconds: float = DEFAULT_STARTUP_GRACE_SECONDS,
) -> dict[str, object] | None:
    status = read_restart_status(status_file)
    if status is None or status.get("state") != "running":
        return None
    if is_restart_lock_held(lock_file):
        return status
    started_at = status.get("startedAt")
    current_time = time.time() if now is None else now
    if (
        isinstance(started_at, (int, float))
        and not isinstance(started_at, bool)
        and current_time - float(started_at) <= startup_grace_seconds
    ):
        return status
    return None


def launch_detached_restart(
    public_port: int,
    master_worktree: Path,
    state_directory: Path,
    request_id: str,
    *,
    proxy_script: Path,
    python_executable: str = sys.executable,
    env: Mapping[str, str] | None = None,
) -> str:
    cmd_env = build_command_environment(env)
    systemd_run = shutil.which("systemd-run", path=cmd_env.get("PATH"))
    if systemd_run is None:
        raise RuntimeError(
            "systemd-run is required to restart the instance outside its service cgroup"
        )
    unit_name = f"moe-restart-master-{public_port}-{request_id}"
    command = [
        systemd_run,
        "--user",
        "--collect",
        "--no-block",
        "--service-type=simple",
        f"--unit={unit_name}",
        f"--description=Pull origin/master (--rebase) and restart MOE port {public_port}",
        f"--working-directory={master_worktree}",
    ]
    for key in FORWARDED_ENV_KEYS:
        value = cmd_env.get(key)
        if value is not None:
            command.append(f"--setenv={key}={value}")
    command.extend(
        [
            "--",
            python_executable,
            str(proxy_script),
            "restart-master",
            "--https-port",
            str(public_port),
            "--master-worktree",
            str(master_worktree),
            "--state-directory",
            str(state_directory),
            "--request-id",
            request_id,
        ]
    )
    result = subprocess.run(
        command,
        env=cmd_env,
        stdin=subprocess.DEVNULL,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        check=False,
    )
    if result.returncode != 0:
        detail = _summarize_output(result.stderr or result.stdout)
        raise RuntimeError(
            f"failed to start restart job via systemd-run: {detail or f'exit {result.returncode}'}"
        )
    return unit_name


def _summarize_output(text: str, *, max_length: int = 240) -> str:
    lines = [line.strip() for line in text.splitlines() if line.strip()]
    if not lines:
        return ""
    for line in reversed(lines):
        if line.lower().startswith(("error:", "fatal:", "conflict")):
            return line[:max_length]
    summary = " | ".join(lines[-2:])
    return summary[:max_length]


def _read_log_tail(log_path: Path, *, max_bytes: int = 16_384) -> str:
    try:
        with log_path.open("rb") as handle:
            handle.seek(0, os.SEEK_END)
            size = handle.tell()
            handle.seek(max(0, size - max_bytes))
            return handle.read().decode("utf-8", errors="replace")
    except OSError:
        return ""


def _abort_rebase_if_active(
    git: str, master_worktree: Path, cmd_env: Mapping[str, str]
) -> None:
    check = subprocess.run(
        [git, "-C", str(master_worktree), "rev-parse", "--verify", "-q", "REBASE_HEAD"],
        env=cmd_env,
        stdin=subprocess.DEVNULL,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
        check=False,
    )
    if check.returncode == 0:
        subprocess.run(
            [git, "-C", str(master_worktree), "rebase", "--abort"],
            env=cmd_env,
            stdin=subprocess.DEVNULL,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            check=False,
        )


def execute_restart_master(
    public_port: int,
    master_worktree: Path,
    state_directory: Path,
    request_id: str,
    *,
    env: Mapping[str, str] | None = None,
) -> int:
    cmd_env = build_command_environment(env)
    state_directory.mkdir(mode=0o700, parents=True, exist_ok=True)
    state_directory.chmod(0o700)
    lock_path = lock_file_path(state_directory)
    status_path = status_file_path(state_directory)
    log_path = log_file_path(state_directory)
    started_at = int(time.time())

    def update_status(
        state: str, phase: str, message: str, *, error: str | None = None
    ) -> None:
        payload: dict[str, object] = {
            "requestId": request_id,
            "state": state,
            "phase": phase,
            "message": message,
            "masterWorktree": str(master_worktree),
            "startedAt": started_at,
            "updatedAt": int(time.time()),
            "pid": os.getpid(),
        }
        if error:
            payload["error"] = error
        write_restart_status(status_path, payload)

    lock_fd = os.open(lock_path, os.O_CREAT | os.O_RDWR, 0o600)
    os.fchmod(lock_fd, 0o600)
    try:
        fcntl.flock(lock_fd, fcntl.LOCK_EX)
        log_fd = os.open(log_path, os.O_CREAT | os.O_TRUNC | os.O_WRONLY, 0o600)
        os.fchmod(log_fd, 0o600)
        with os.fdopen(log_fd, "w", encoding="utf-8") as log_handle:
            update_status("running", "pulling", "Pulling origin/master (--rebase)...")
            try:
                verify_master_worktree(master_worktree, env=cmd_env)
                git = _resolve_git_executable(cmd_env)
            except Exception as error:
                log_handle.write(f"master worktree check failed: {error}\n")
                log_handle.flush()
                update_status(
                    "failed",
                    "pulling",
                    "Master worktree verification failed",
                    error=str(error),
                )
                return 1

            log_handle.write(
                f"=== git -C {master_worktree} pull --rebase origin master ===\n"
            )
            log_handle.flush()
            pull_result = subprocess.run(
                [
                    git,
                    "-C",
                    str(master_worktree),
                    "pull",
                    "--rebase",
                    "origin",
                    "master",
                ],
                env=cmd_env,
                stdin=subprocess.DEVNULL,
                stdout=log_handle,
                stderr=subprocess.STDOUT,
                check=False,
            )
            log_handle.flush()
            if pull_result.returncode != 0:
                _abort_rebase_if_active(git, master_worktree, cmd_env)
                detail = (
                    _summarize_output(_read_log_tail(log_path))
                    or f"git pull --rebase exited with status {pull_result.returncode}"
                )
                update_status(
                    "failed",
                    "pulling",
                    "Git pull --rebase failed",
                    error=detail,
                )
                return 1

            update_status(
                "running", "building", "Building and restarting from master..."
            )
            bash = shutil.which("bash", path=cmd_env.get("PATH"))
            if bash is None:
                detail = "bash is required to run restart_bridge.sh"
                log_handle.write(detail + "\n")
                log_handle.flush()
                update_status(
                    "failed",
                    "building",
                    "Build or service restart failed",
                    error=detail,
                )
                return 1

            restart_script = _restart_script_path(master_worktree, cmd_env)
            log_handle.write(
                f"\n=== {bash} {restart_script} {public_port} {master_worktree} ===\n"
            )
            log_handle.flush()
            restart_result = subprocess.run(
                [bash, str(restart_script), str(public_port), str(master_worktree)],
                env=cmd_env,
                stdin=subprocess.DEVNULL,
                stdout=log_handle,
                stderr=subprocess.STDOUT,
                check=False,
            )
            log_handle.flush()
            if restart_result.returncode != 0:
                detail = (
                    _summarize_output(_read_log_tail(log_path))
                    or f"restart_bridge.sh exited with status {restart_result.returncode}"
                )
                update_status(
                    "failed",
                    "building",
                    "Build or service restart failed",
                    error=detail,
                )
                return 1

            update_status("succeeded", "restarted", "Restarted from master")
            return 0
    finally:
        try:
            fcntl.flock(lock_fd, fcntl.LOCK_UN)
        finally:
            os.close(lock_fd)
