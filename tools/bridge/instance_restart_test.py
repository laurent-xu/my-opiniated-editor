import fcntl
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

sys.path.append(os.path.dirname(__file__))

import instance_restart


def _run_git(cwd: Path, *args: str, check: bool = True) -> subprocess.CompletedProcess:
    env = {
        **os.environ,
        "GIT_AUTHOR_NAME": "Test User",
        "GIT_AUTHOR_EMAIL": "test@example.com",
        "GIT_COMMITTER_NAME": "Test User",
        "GIT_COMMITTER_EMAIL": "test@example.com",
        "GIT_TERMINAL_PROMPT": "0",
    }
    return subprocess.run(
        ["git", "-C", str(cwd), *args],
        env=env,
        stdin=subprocess.DEVNULL,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        check=check,
    )


class InstanceRestartTest(unittest.TestCase):
    def _create_bare_origin_and_worktrees(
        self, root: Path
    ) -> tuple[Path, Path, Path, Path]:
        origin = root / "origin.git"
        _run_git(root, "init", "--bare", "-b", "master", str(origin))

        seed = root / "seed"
        _run_git(root, "clone", str(origin), str(seed))
        restart_script = seed / "tools" / "bridge" / "restart_bridge.sh"
        restart_script.parent.mkdir(parents=True)
        restart_script.write_text("#!/usr/bin/env bash\nexit 0\n", encoding="utf-8")
        restart_script.chmod(0o755)
        (seed / "README.txt").write_text("v1\n", encoding="utf-8")
        _run_git(seed, "add", ".")
        _run_git(seed, "commit", "-m", "initial")
        _run_git(seed, "push", "-u", "origin", "master")

        local_bare = root / "repo" / ".bare"
        local_bare.parent.mkdir(parents=True)
        _run_git(root, "clone", "--bare", str(origin), str(local_bare))
        _run_git(
            local_bare,
            "config",
            "remote.origin.fetch",
            "+refs/heads/*:refs/remotes/origin/*",
        )
        _run_git(local_bare, "config", "user.name", "Test User")
        _run_git(local_bare, "config", "user.email", "test@example.com")
        _run_git(local_bare, "fetch", "origin")

        master_worktree = root / "repo" / "master"
        feature_worktree = root / "repo" / "feature"
        _run_git(local_bare, "worktree", "add", str(master_worktree), "master")
        _run_git(
            local_bare,
            "worktree",
            "add",
            "-b",
            "feat/test",
            str(feature_worktree),
            "master",
        )
        return origin, seed, master_worktree, feature_worktree

    def test_parse_worktree_list_porcelain(self):
        output = (
            "worktree /tmp/moe/.bare\n"
            "bare\n"
            "\n"
            "worktree /tmp/moe/master\n"
            "HEAD 1111111\n"
            "branch refs/heads/master\n"
            "\n"
            "worktree /tmp/moe/restart\n"
            "HEAD 2222222\n"
            "branch refs/heads/restart\n"
        )
        self.assertEqual(
            instance_restart.parse_worktree_list_porcelain(output),
            [
                (Path("/tmp/moe/.bare"), None, True),
                (Path("/tmp/moe/master"), "refs/heads/master", False),
                (Path("/tmp/moe/restart"), "refs/heads/restart", False),
            ],
        )

    def test_resolve_master_worktree_from_feature_worktree_and_override(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            _origin, _seed, master_worktree, feature_worktree = (
                self._create_bare_origin_and_worktrees(root)
            )
            env = {
                k: v for k, v in os.environ.items() if k != "MOE_BRIDGE_MASTER_WORKTREE"
            }
            resolved = instance_restart.resolve_master_worktree(
                feature_worktree, env=env, home=root / "empty-home"
            )
            self.assertEqual(resolved, master_worktree.resolve())

            override = root / "override-master"
            override.mkdir()
            overridden = instance_restart.resolve_master_worktree(
                feature_worktree,
                env={**env, "MOE_BRIDGE_MASTER_WORKTREE": str(override)},
                home=root / "empty-home",
            )
            self.assertEqual(overridden, override.resolve())

    def test_verify_master_worktree_rejects_non_master_branch(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            _origin, _seed, _master_worktree, feature_worktree = (
                self._create_bare_origin_and_worktrees(root)
            )
            with self.assertRaisesRegex(RuntimeError, "expected 'master'"):
                instance_restart.verify_master_worktree(feature_worktree)

    def test_execute_restart_master_pulls_origin_master_with_rebase_and_runs_restart_script(
        self,
    ):
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            _origin, seed, master_worktree, _feature = (
                self._create_bare_origin_and_worktrees(root)
            )
            # Push a new commit to origin/master.
            (seed / "upstream.txt").write_text("from-origin\n", encoding="utf-8")
            _run_git(seed, "add", "upstream.txt")
            _run_git(seed, "commit", "-m", "upstream change")
            _run_git(seed, "push", "origin", "master")

            # Add a non-conflicting local commit on master to prove --rebase is used.
            (master_worktree / "local.txt").write_text("from-local\n", encoding="utf-8")
            _run_git(master_worktree, "add", "local.txt")
            _run_git(master_worktree, "commit", "-m", "local commit")

            restart_log = root / "restart.log"
            restart_script = root / "fake_restart_bridge.sh"
            restart_script.write_text(
                "#!/usr/bin/env bash\n"
                'printf "port=%s worktree=%s\\n" "$1" "$2" > "$MOE_TEST_RESTART_LOG"\n',
                encoding="utf-8",
            )
            restart_script.chmod(0o755)
            state_dir = root / "state" / "port-7683"
            env = {
                **os.environ,
                "MOE_BRIDGE_RESTART_SCRIPT": str(restart_script),
                "MOE_TEST_RESTART_LOG": str(restart_log),
            }

            rc = instance_restart.execute_restart_master(
                7683, master_worktree, state_dir, "req-1", env=env
            )

            self.assertEqual(rc, 0)
            self.assertTrue((master_worktree / "upstream.txt").is_file())
            self.assertTrue((master_worktree / "local.txt").is_file())
            # Rebase produces a linear history with 1 parent on HEAD (no merge commit).
            parents = _run_git(
                master_worktree, "rev-list", "--parents", "-n", "1", "HEAD"
            ).stdout.split()
            self.assertEqual(len(parents), 2)
            self.assertEqual(
                restart_log.read_text(encoding="utf-8").strip(),
                f"port=7683 worktree={master_worktree}",
            )
            status = instance_restart.read_restart_status(
                instance_restart.status_file_path(state_dir)
            )
            self.assertIsNotNone(status)
            assert status is not None
            self.assertEqual(status["state"], "succeeded")
            self.assertEqual(status["phase"], "restarted")
            self.assertEqual(status["requestId"], "req-1")

    def test_execute_restart_master_aborts_rebase_on_conflict_and_skips_restart(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            _origin, seed, master_worktree, _feature = (
                self._create_bare_origin_and_worktrees(root)
            )
            (seed / "README.txt").write_text("origin-conflict\n", encoding="utf-8")
            _run_git(seed, "add", "README.txt")
            _run_git(seed, "commit", "-m", "origin edit")
            _run_git(seed, "push", "origin", "master")

            (master_worktree / "README.txt").write_text(
                "local-conflict\n", encoding="utf-8"
            )
            _run_git(master_worktree, "add", "README.txt")
            _run_git(master_worktree, "commit", "-m", "local edit")

            restart_marker = root / "restart_ran"
            restart_script = root / "fake_restart_bridge.sh"
            restart_script.write_text(
                "#!/usr/bin/env bash\n" f'touch "{restart_marker}"\n',
                encoding="utf-8",
            )
            restart_script.chmod(0o755)
            state_dir = root / "state" / "port-7683"
            env = {
                **os.environ,
                "MOE_BRIDGE_RESTART_SCRIPT": str(restart_script),
            }

            rc = instance_restart.execute_restart_master(
                7683, master_worktree, state_dir, "req-conflict", env=env
            )

            self.assertNotEqual(rc, 0)
            self.assertFalse(restart_marker.exists())
            # Master worktree must be cleanly restored to branch master, not wedged mid-rebase.
            branch = _run_git(
                master_worktree, "symbolic-ref", "--short", "HEAD"
            ).stdout.strip()
            self.assertEqual(branch, "master")
            status = instance_restart.read_restart_status(
                instance_restart.status_file_path(state_dir)
            )
            self.assertIsNotNone(status)
            assert status is not None
            self.assertEqual(status["state"], "failed")
            self.assertEqual(status["phase"], "pulling")
            self.assertTrue(status.get("error"))

    def test_execute_restart_master_reports_restart_script_failure(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            _origin, _seed, master_worktree, _feature = (
                self._create_bare_origin_and_worktrees(root)
            )
            restart_script = root / "failing_restart_bridge.sh"
            restart_script.write_text(
                "#!/usr/bin/env bash\n"
                'echo "ERROR: bazel build failed for target" >&2\n'
                "exit 1\n",
                encoding="utf-8",
            )
            restart_script.chmod(0o755)
            state_dir = root / "state" / "port-7683"
            env = {
                **os.environ,
                "MOE_BRIDGE_RESTART_SCRIPT": str(restart_script),
            }

            rc = instance_restart.execute_restart_master(
                7683, master_worktree, state_dir, "req-build-fail", env=env
            )

            self.assertNotEqual(rc, 0)
            status = instance_restart.read_restart_status(
                instance_restart.status_file_path(state_dir)
            )
            self.assertIsNotNone(status)
            assert status is not None
            self.assertEqual(status["state"], "failed")
            self.assertEqual(status["phase"], "building")
            self.assertIn("bazel build failed", str(status.get("error")))

    def test_launch_detached_restart_invokes_systemd_run_user(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            bin_dir = root / "bin"
            bin_dir.mkdir()
            log_path = root / "systemd-run.log"
            fake_systemd_run = bin_dir / "systemd-run"
            fake_systemd_run.write_text(
                "#!/usr/bin/env bash\n" f'printf "%s\\n" "$@" > "{log_path}"\n',
                encoding="utf-8",
            )
            fake_systemd_run.chmod(0o755)
            master_worktree = root / "master"
            master_worktree.mkdir()
            state_dir = root / "state"
            proxy_script = root / "https_proxy.py"
            proxy_script.touch()

            unit_name = instance_restart.launch_detached_restart(
                7682,
                master_worktree,
                state_dir,
                "abc123",
                proxy_script=proxy_script,
                python_executable="/usr/bin/python3",
                env={
                    "PATH": str(bin_dir),
                    "HOME": str(root),
                    "XDG_STATE_HOME": str(root / "xdg"),
                },
            )

            self.assertEqual(unit_name, "moe-restart-master-7682-abc123")
            args = log_path.read_text(encoding="utf-8").splitlines()
            self.assertIn("--user", args)
            self.assertIn("--collect", args)
            self.assertIn("--no-block", args)
            self.assertIn("--service-type=simple", args)
            self.assertIn("--unit=moe-restart-master-7682-abc123", args)
            self.assertIn(f"--working-directory={master_worktree}", args)
            self.assertIn("--setenv=GIT_TERMINAL_PROMPT=0", args)
            self.assertIn("--setenv=PYTHONDONTWRITEBYTECODE=1", args)
            sep = args.index("--")
            self.assertEqual(
                args[sep + 1 :],
                [
                    "/usr/bin/python3",
                    str(proxy_script),
                    "restart-master",
                    "--https-port",
                    "7682",
                    "--master-worktree",
                    str(master_worktree),
                    "--state-directory",
                    str(state_dir),
                    "--request-id",
                    "abc123",
                ],
            )

    def test_is_restart_in_progress_checks_lock_and_grace_window(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            status_file = instance_restart.status_file_path(root)
            lock_file = instance_restart.lock_file_path(root)
            instance_restart.write_restart_status(
                status_file,
                {
                    "requestId": "r1",
                    "state": "running",
                    "phase": "pulling",
                    "startedAt": 1000,
                },
            )
            # Within startup grace window, treated as running even before lock acquired.
            self.assertIsNotNone(
                instance_restart.is_restart_in_progress(
                    status_file, lock_file, now=1003.0
                )
            )
            # Past startup grace window without lock -> stale / not running.
            self.assertIsNone(
                instance_restart.is_restart_in_progress(
                    status_file, lock_file, now=1010.0
                )
            )
            # While lock is held, treated as running regardless of age.
            fd = os.open(lock_file, os.O_CREAT | os.O_RDWR, 0o600)
            try:
                fcntl.flock(fd, fcntl.LOCK_EX)
                # Note: flock is per-open-file-description on Linux; verify lock detection
                # through a separate process or open handle.
                self.assertIsNotNone(
                    instance_restart.is_restart_in_progress(
                        status_file, lock_file, now=2000.0
                    )
                )
            finally:
                fcntl.flock(fd, fcntl.LOCK_UN)
                os.close(fd)


if __name__ == "__main__":
    unittest.main()
