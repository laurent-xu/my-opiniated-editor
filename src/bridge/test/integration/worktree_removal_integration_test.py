import os
from pathlib import Path
import stat
import sys
import time
import unittest

sys.path.append(os.path.dirname(__file__))

from bridge_test_support import (
    WebSocketClient,
    free_loopback_port,
    register_worktree_repository,
    runfile_path,
    start_bridge,
    stop_bridge,
    wait_for_health,
)


def write_executable_script(path: Path, content: str) -> str:
    path.write_text(content, encoding="utf-8")
    path.chmod(path.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
    return str(path)


class WorktreeRemovalIntegrationTest(unittest.TestCase):
    def test_remove_of_bridge_startup_worktree_is_blocked(self):
        port = free_loopback_port()
        repository = Path(os.environ["TEST_TMPDIR"]) / f"protected-repository-{port}"
        worktree = repository / "main"
        (repository / ".bare").mkdir(parents=True)
        (repository / ".git").write_text("gitdir: ./.bare\n", encoding="utf-8")
        worktree.mkdir()
        (worktree / ".git").touch()
        repository = repository.resolve()
        worktree = worktree.resolve()
        porcelain = (
            f"worktree {repository / '.bare'}\n"
            "HEAD 111\n"
            "bare\n\n"
            f"worktree {worktree}\n"
            "HEAD 222\n"
            "branch refs/heads/main\n\n"
        )
        register_worktree_repository(port, repository, porcelain)
        process = start_bridge(
            port,
            extra_environment={
                "MOE_GIT_EXECUTABLE": runfile_path("test/fixtures/fake_git"),
                "MOE_FAKE_GIT_WORKTREE_LIST": porcelain,
            },
            cwd=worktree,
        )

        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            client.read_parent_status_until({"trayKey": "anonymous:1"})

            client.toggle_command_mode()
            client.read_parent_status_until({"commandMode": True})
            client.open_worktree_manager()
            client.read_parent_status_until({"commandMode": False})
            client.read_terminal_output_until("Worktree> ")
            client.send_worktree_overlay_navigation("down")
            client.read_parent_status_where(
                lambda status: (
                    status.get("overlay") == "worktreeManagement"
                    and bool((status.get("worktreeControls") or {}).get("canRemove"))
                ),
                "worktree highlighted in picker",
            )
            client.toggle_command_mode()
            client.read_parent_status_until({"commandMode": True})

            client.send_worktree_picker_command("r")

            blocked = client.read_terminal_output_until(
                "Remove blocked: this worktree runs my-opiniated-editor"
            )
            self.assertNotIn("[y/N]", blocked)
            self.assertTrue(worktree.exists())
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_confirmed_remove_purges_worktree_and_broadcasts_fallback(self):
        port = free_loopback_port()
        repository = Path(os.environ["TEST_TMPDIR"]) / f"remove-repository-{port}"
        worktree = repository / "topic"
        (repository / ".bare").mkdir(parents=True)
        (repository / ".git").write_text("gitdir: ./.bare\n", encoding="utf-8")
        worktree.mkdir()
        (worktree / ".git").touch()
        repository = repository.resolve()
        worktree = worktree.resolve()
        git_log = repository / "git.log"
        porcelain = (
            f"worktree {repository / '.bare'}\n"
            "HEAD 111\n"
            "bare\n\n"
            f"worktree {worktree}\n"
            "HEAD 222\n"
            "branch refs/heads/topic\n\n"
        )
        register_worktree_repository(port, repository, porcelain)
        process = start_bridge(
            port,
            extra_environment={
                "MOE_GIT_EXECUTABLE": runfile_path("test/fixtures/fake_git"),
                "MOE_FAKE_GIT_WORKTREE_LIST": porcelain,
                "MOE_FAKE_GIT_LOG": str(git_log),
            },
        )

        first_client = None
        second_client = None
        try:
            wait_for_health(port, process)
            first_client = WebSocketClient(port)
            second_client = WebSocketClient(port)
            first_client.read_parent_status_until({"trayKey": "anonymous:1"})
            second_client.read_parent_status_until({"trayKey": "anonymous:1"})

            first_client.toggle_command_mode()
            first_client.read_parent_status_until({"commandMode": True})
            first_client.open_worktree_manager()
            first_client.read_parent_status_until({"commandMode": False})
            first_client.read_terminal_output_until("Worktree> ")
            first_client.send_terminal_input(b"\x1b[B\r")
            worktree_status = {
                "commandMode": False,
                "trayKey": f"worktree:{worktree}",
            }
            first_client.read_parent_status_until(worktree_status)
            second_client.read_parent_status_until(worktree_status)

            first_client.toggle_command_mode()
            first_client.read_parent_status_until({"commandMode": True})
            first_client.open_worktree_manager()
            first_client.read_parent_status_until({"commandMode": False})
            first_client.read_terminal_output_until("Worktree> ")
            first_client.toggle_command_mode()
            first_client.read_parent_status_until({"commandMode": True})
            first_client.send_worktree_picker_command("c")
            clear_confirmation = first_client.read_terminal_output_until("[y/N]")
            self.assertIn("Clear ", clear_confirmation)
            first_client.send_worktree_picker_command("y")
            clear_fallback = {
                "commandMode": True,
                "trayKey": "anonymous:1",
                "overlay": "none",
            }
            first_client.read_parent_status_until(clear_fallback)
            second_client.read_parent_status_until(clear_fallback)
            self.assertTrue(worktree.exists())

            first_client.open_worktree_manager()
            first_client.read_parent_status_until({"commandMode": False})
            retained_picker = first_client.read_terminal_output_until("Worktree> ")
            self.assertIn("topic", retained_picker)
            first_client.send_terminal_input(b"\x1b[B\r")
            first_client.read_parent_status_until(worktree_status)
            second_client.read_parent_status_until(worktree_status)

            first_client.toggle_command_mode()
            first_client.read_parent_status_until({"commandMode": True})
            first_client.open_worktree_manager()
            first_client.read_parent_status_until({"commandMode": False})
            first_client.read_terminal_output_until("Worktree> ")
            first_client.toggle_command_mode()
            first_client.read_parent_status_until({"commandMode": True})
            first_client.send_worktree_picker_command("r")
            confirmation = first_client.read_terminal_output_until("[y/N]")
            self.assertIn("Remove ", confirmation)
            self.assertIn("topic? [y/N]", confirmation)

            first_client.send_worktree_picker_command("n")
            first_client.read_terminal_output_until("Worktree> ")
            self.assertTrue(worktree.exists())

            first_client.send_worktree_picker_command("r")
            first_client.read_terminal_output_until("[y/N]")
            first_client.send_worktree_picker_command("y")
            fallback = {
                "commandMode": True,
                "trayKey": "anonymous:1",
                "trayLabel": "tray 1",
                "overlay": "none",
            }
            first_client.read_parent_status_until(fallback)
            second_client.read_parent_status_until(fallback)
            self.assertFalse(worktree.exists())
            invocations = git_log.read_text(encoding="utf-8")
            remove_position = invocations.find('"worktree", "remove"')
            branch_position = invocations.find(
                '"branch", "--delete", "--force", "--", "topic"'
            )
            self.assertGreaterEqual(remove_position, 0)
            self.assertGreater(branch_position, remove_position)

            first_client.open_worktree_manager()
            first_client.read_parent_status_until(
                {"commandMode": False, "overlay": "worktreeManagement"}
            )
            picker = first_client.read_terminal_output_until("Esc+1  /anonymous/1")
            self.assertNotIn(str(worktree), picker)
        finally:
            if first_client is not None:
                first_client.close()
            if second_client is not None:
                second_client.close()
            stop_bridge(process)

    def test_removing_live_and_non_live_worktree_trays_removes_associated_agents_from_queue(
        self,
    ):
        port = free_loopback_port()
        tmp_dir = Path(os.environ["TEST_TMPDIR"]) / f"remove-agents-{port}"
        repository = tmp_dir / "repo"
        live_worktree = repository / "topic-live"
        non_live_worktree = repository / "topic-non-live"
        (repository / ".bare").mkdir(parents=True)
        (repository / ".git").write_text("gitdir: ./.bare\n", encoding="utf-8")
        live_worktree.mkdir()
        (live_worktree / ".git").touch()
        non_live_worktree.mkdir()
        (non_live_worktree / ".git").touch()
        repository = repository.resolve()
        live_worktree = live_worktree.resolve()
        non_live_worktree = non_live_worktree.resolve()
        porcelain = (
            f"worktree {repository / '.bare'}\n"
            "HEAD 111\n"
            "bare\n\n"
            f"worktree {live_worktree}\n"
            "HEAD 222\n"
            "branch refs/heads/topic-live\n\n"
            f"worktree {non_live_worktree}\n"
            "HEAD 333\n"
            "branch refs/heads/topic-non-live\n\n"
        )
        register_worktree_repository(port, repository, porcelain)

        # Fake Claude emits a unique session_id per tray (using basename of cwd) and traps
        # HUP/TERM to emit a late SessionEnd hook without MOE_AGENT_LAUNCH_ID on shutdown.
        fake_claude = write_executable_script(
            tmp_dir / "fake-claude-remove.sh",
            """#!/bin/sh
sid="claude-$(basename "$PWD")-$$"
on_exit() {
  unset MOE_AGENT_LAUNCH_ID
  printf '{"session_id":"%s","hook_event_name":"SessionEnd"}' "$sid" | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null 2>&1 || true
  exit 0
}
trap on_exit HUP TERM
printf '{"session_id":"%s","hook_event_name":"Stop"}' "$sid" | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
while true; do
  sleep 1
done
""",
        )

        env = {
            "HOME": str(tmp_dir),
            "MOE_GIT_EXECUTABLE": runfile_path("test/fixtures/fake_git"),
            "MOE_FAKE_GIT_WORKTREE_LIST": porcelain,
            "MOE_CLAUDE_COMMAND": fake_claude,
        }

        def launch_claude_on_tray(client: WebSocketClient, expected_tray_key: str):
            deadline = time.monotonic() + 10.0
            while time.monotonic() < deadline:
                client.send_agent_action({"action": "launch", "provider": "claude"})
                status = client.read_parent_status_where(
                    lambda s: any(
                        item.get("trayKey") == expected_tray_key
                        for item in s.get("agentQueue", {}).get("sessions", [])
                    )
                    or s.get("agentQueue", {}).get("notice") is None
                    or s.get("agentQueue", {}).get("notice")
                    == "Pane is busy or shell prompt is not ready",
                    f"launch claude on {expected_tray_key}",
                    timeout_seconds=min(3.0, max(0.5, deadline - time.monotonic())),
                )
                if any(
                    item.get("trayKey") == expected_tray_key
                    and item.get("resumable") is True
                    for item in status.get("agentQueue", {}).get("sessions", [])
                ):
                    return status
                if status.get("agentQueue", {}).get("notice") is None:
                    return client.read_parent_status_where(
                        lambda s: any(
                            item.get("trayKey") == expected_tray_key
                            and item.get("resumable") is True
                            for item in s.get("agentQueue", {}).get("sessions", [])
                        ),
                        f"claude identified on {expected_tray_key}",
                        timeout_seconds=max(0.5, deadline - time.monotonic()),
                    )
                time.sleep(0.15)
            raise AssertionError(f"timed out launching claude on {expected_tray_key}")

        live_key = f"worktree:{live_worktree}"
        non_live_key = f"worktree:{non_live_worktree}"

        process = start_bridge(port, extra_environment=env)
        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            client.read_parent_status_until({"trayKey": "anonymous:1"})

            # Start an agent on anonymous:1 (must survive worktree deletions).
            launch_claude_on_tray(client, "anonymous:1")

            # Open topic-live and launch an agent in it.
            client.send_agent_action(
                {
                    "action": "launch",
                    "provider": "claude",
                    "targetTrayKey": live_key,
                }
            )
            client.read_parent_status_where(
                lambda s: any(
                    item.get("trayKey") == live_key and item.get("resumable") is True
                    for item in s.get("agentQueue", {}).get("sessions", [])
                ),
                "claude launches on live worktree tray",
            )

            # Open topic-non-live and launch an agent in it.
            client.send_agent_action(
                {
                    "action": "launch",
                    "provider": "claude",
                    "targetTrayKey": non_live_key,
                }
            )
            client.read_parent_status_where(
                lambda s: any(
                    item.get("trayKey") == non_live_key
                    and item.get("resumable") is True
                    for item in s.get("agentQueue", {}).get("sessions", [])
                ),
                "claude launches on second worktree tray",
            )

            # Switch back to topic-live, then delete it via Worktrees overlay (Esc+W -> Esc+D -> y).
            client.toggle_command_mode()
            client.read_parent_status_until({"commandMode": True})
            client.open_worktree_manager()
            client.read_parent_status_until({"commandMode": False})
            client.read_terminal_output_until("Worktree> ")
            # Highlight topic-live (second item since topic-non-live is currently active).
            client.send_worktree_overlay_navigation("down")
            client.read_parent_status_where(
                lambda s: s.get("overlay") == "worktreeManagement"
                and s.get("paneView", {}).get("trayKey") == live_key,
                "topic-live highlighted in worktree picker",
            )
            client.toggle_command_mode()
            client.read_parent_status_until({"commandMode": True})
            client.send_worktree_picker_command("r")
            client.read_terminal_output_until("topic-live? [y/N]")
            client.send_worktree_picker_command("y")

            after_live_remove = client.read_parent_status_where(
                lambda s: all(
                    item.get("trayKey") != live_key
                    for item in s.get("agentQueue", {}).get("sessions", [])
                ),
                "agents on deleted live worktree tray leave agent queue",
            )
            remaining_keys = {
                item["trayKey"] for item in after_live_remove["agentQueue"]["sessions"]
            }
            self.assertEqual(remaining_keys, {"anonymous:1", non_live_key})
            self.assertFalse(live_worktree.exists())

            # Give any late shutdown SessionEnd hook time to arrive and confirm it does NOT
            # revive the deleted tray's agent.
            time.sleep(0.4)
            client.send_agent_action({"action": "toggleSidePane"})
            after_late_hook = client.read_parent_status_where(
                lambda s: s.get("agentQueue", {}).get("sidePaneOpen") is False,
                "poll status after late shutdown hook window",
            )
            self.assertTrue(
                all(
                    item.get("trayKey") != live_key
                    for item in after_late_hook["agentQueue"]["sessions"]
                )
            )
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)

        # Restart the bridge against the same state directory: topic-non-live is now NOT live in
        # TrayManager, yet its persisted agent is still in the queue. Removing topic-non-live must
        # still remove its agent from the agent queue.
        remaining_porcelain = (
            f"worktree {repository / '.bare'}\n"
            "HEAD 111\n"
            "bare\n\n"
            f"worktree {non_live_worktree}\n"
            "HEAD 333\n"
            "branch refs/heads/topic-non-live\n\n"
        )
        restart_env = {**env, "MOE_FAKE_GIT_WORKTREE_LIST": remaining_porcelain}
        restarted = start_bridge(port, extra_environment=restart_env)
        client = None
        try:
            wait_for_health(port, restarted)
            client = WebSocketClient(port)
            initial_after_restart = client.read_parent_status_where(
                lambda s: s.get("trayKey") == "anonymous:1"
                and any(
                    item.get("trayKey") == non_live_key
                    for item in s.get("agentQueue", {}).get("sessions", [])
                ),
                "persisted non-live worktree agent present in queue after restart",
            )
            # Confirm topic-non-live is not live.
            non_live_tray = next(
                t
                for t in initial_after_restart.get("trays", [])
                if t["key"] == non_live_key
            )
            self.assertFalse(non_live_tray["live"])

            client.toggle_command_mode()
            client.read_parent_status_until({"commandMode": True})
            client.open_worktree_manager()
            client.read_parent_status_until({"commandMode": False})
            client.read_terminal_output_until("Worktree> ")
            client.send_worktree_overlay_navigation("down")
            client.read_parent_status_where(
                lambda s: s.get("overlay") == "worktreeManagement"
                and bool((s.get("worktreeControls") or {}).get("canRemove")),
                "non-live worktree highlighted in picker",
            )
            client.toggle_command_mode()
            client.read_parent_status_until({"commandMode": True})
            client.send_worktree_picker_command("r")
            client.read_terminal_output_until("topic-non-live? [y/N]")
            client.send_worktree_picker_command("y")

            after_non_live_remove = client.read_parent_status_where(
                lambda s: all(
                    item.get("trayKey") != non_live_key
                    for item in s.get("agentQueue", {}).get("sessions", [])
                ),
                "agents on deleted non-live worktree tray leave agent queue",
            )
            self.assertFalse(non_live_worktree.exists())
            self.assertEqual(
                {
                    item["trayKey"]
                    for item in after_non_live_remove["agentQueue"]["sessions"]
                },
                {"anonymous:1"},
            )
        finally:
            if client is not None:
                client.close()
            stop_bridge(restarted)


if __name__ == "__main__":
    unittest.main()
