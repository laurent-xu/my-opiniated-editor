import json
import os
from pathlib import Path
import sys
import unittest

sys.path.append(os.path.dirname(__file__))

from bridge_test_support import (
    WebSocketClient,
    fetch_text,
    free_loopback_port,
    register_worktree_repository,
    runfile_path,
    start_bridge,
    stop_bridge,
    wait_for_health,
)


class TrayWorkflowsIntegrationTest(unittest.TestCase):
    def test_tray_switch_control_message_changes_active_parent_tray(self):
        port = free_loopback_port()
        process = start_bridge(port)

        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            client.send_terminal_input(b"export MOE_TRAY_MARKER=tray_one\n")
            client.send_shell_marker("__moe_export_done__")
            client.read_pane_output_until("__moe_export_done__")

            client.send_tray_switch(2)
            client.read_parent_status_until({"trayKey": "anonymous:2"})
            client.send_terminal_input(
                b"printf '__moe_tray2_%s__\\n' \"${MOE_TRAY_MARKER:-empty}\"\n"
            )
            tray_key, _, tray_two_output = client.read_pane_output_until(
                "__moe_tray2_empty__"
            )
            self.assertEqual(tray_key, "anonymous:2")
            self.assertIn(b"__moe_tray2_empty__", tray_two_output)

            client.send_tray_switch(1)
            client.read_parent_status_until({"trayKey": "anonymous:1"})

            client.send_terminal_input(
                b"printf '__moe_tray1_%s__\\n' \"$MOE_TRAY_MARKER\"\n"
            )
            tray_key, _, tray_one_output = client.read_pane_output_until(
                "__moe_tray1_tray_one__"
            )
            self.assertEqual(tray_key, "anonymous:1")
            self.assertIn(b"__moe_tray1_tray_one__", tray_one_output)
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_selected_worktree_status_is_shared_with_other_clients(self):
        port = free_loopback_port()
        repository = Path(os.environ["TEST_TMPDIR"]) / f"repository-{port}"
        worktree = repository / "feature-status"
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
        )

        first_client = None
        second_client = None
        try:
            wait_for_health(port, process)
            first_client = WebSocketClient(port)
            second_client = WebSocketClient(port)
            first_client.read_parent_status_until({"trayKey": "anonymous:1"})
            second_client.read_parent_status_until({"trayKey": "anonymous:1"})
            first_client.open_worktree_manager()
            first_client.read_parent_status_until(
                {"commandMode": False, "overlay": "worktreeManagement"}
            )
            first_client.read_terminal_output_until("Worktree> ")
            first_client.toggle_command_mode()
            first_client.read_parent_status_until({"commandMode": True})
            first_client.send_worktree_overlay_navigation("down")
            first_client.send_worktree_overlay_navigation("enter")

            expected = {
                "commandMode": True,
                "trayKey": f"worktree:{worktree}",
                "trayLabel": f"{repository.name}:main",
            }
            first_client.read_parent_status_until(expected)
            second_client.read_parent_status_until(expected)
        finally:
            if first_client is not None:
                first_client.close()
            if second_client is not None:
                second_client.close()
            stop_bridge(process)

    def test_clear_picker_command_requires_command_mode_and_recreates_tray_one(self):
        port = free_loopback_port()
        process = start_bridge(port)

        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            client.read_parent_status_until({"commandMode": False})
            client.send_terminal_input(b"export MOE_CLEAR_MARKER=preserved\n")
            client.send_shell_marker("__moe_clear_exported__")
            client.read_pane_output_until("__moe_clear_exported__")

            client.toggle_command_mode()
            client.read_parent_status_until({"commandMode": True})
            client.open_worktree_manager()
            client.read_parent_status_until(
                {"commandMode": False, "overlay": "worktreeManagement"}
            )
            client.read_terminal_output_until("/anonymous/1")

            client.send_worktree_picker_command("c")
            client.toggle_command_mode()
            client.read_parent_status_until({"commandMode": True})
            client.open_worktree_manager()
            client.read_parent_status_until({"commandMode": True, "overlay": "none"})
            client.toggle_command_mode()
            client.read_parent_status_until({"commandMode": False})
            client.send_terminal_input(
                b"printf '__moe_before_clear_%s__\\n' \"$MOE_CLEAR_MARKER\"\n"
            )
            client.read_pane_output_until("__moe_before_clear_preserved__")

            client.toggle_command_mode()
            client.read_parent_status_until({"commandMode": True})
            client.open_worktree_manager()
            client.read_parent_status_until({"commandMode": False})
            client.read_terminal_output_until("/anonymous/1")
            client.toggle_command_mode()
            client.read_parent_status_until({"commandMode": True})
            client.send_worktree_picker_command("c")
            client.read_terminal_output_until("Clear /anonymous/1? [y/N]")
            client.send_worktree_overlay_navigation("enter")
            client.read_terminal_output_until("Worktree> ")
            client.send_worktree_picker_command("c")
            client.read_terminal_output_until("Clear /anonymous/1? [y/N]")
            client.send_worktree_picker_command("y")
            client.read_parent_status_until(
                {
                    "commandMode": True,
                    "trayKey": "anonymous:1",
                    "overlay": "none",
                }
            )

            client.toggle_command_mode()
            client.read_parent_status_until({"commandMode": False})
            client.send_terminal_input(
                b"printf '__moe_after_clear_%s__\\n' " b'"${MOE_CLEAR_MARKER:-empty}"\n'
            )
            client.read_pane_output_until("__moe_after_clear_empty__")
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_clearing_inactive_tray_one_defers_recreation_until_active_tray_dies(
        self,
    ):
        port = free_loopback_port()
        process = start_bridge(port)

        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            client.read_parent_status_until({"trayKey": "anonymous:1"})
            client.send_tray_switch(2)
            client.read_parent_status_until({"trayKey": "anonymous:2"})
            client.toggle_command_mode()
            client.read_parent_status_until({"commandMode": True})
            client.open_worktree_manager()
            client.read_parent_status_until(
                {"commandMode": False, "overlay": "worktreeManagement"}
            )
            initial_picker = client.read_terminal_output_until("Esc+2  /anonymous/2")
            self.assertNotIn("Preview: /anonymous/2", initial_picker)
            client.send_worktree_overlay_navigation("down")
            client.read_parent_status_where(
                lambda status: status.get("overlay") == "worktreeManagement"
                and status.get("paneView", {}).get("trayKey") == "anonymous:1",
                "highlighting tray 1 updates paneView trayKey to anonymous:1",
            )
            client.toggle_command_mode()
            client.read_parent_status_until({"commandMode": True})

            client.send_worktree_picker_command("c")
            client.read_terminal_output_until("Clear /anonymous/1? [y/N]")
            client.send_worktree_picker_command("y")
            client.read_parent_status_until(
                {
                    "commandMode": True,
                    "trayKey": "anonymous:2",
                    "overlay": "worktreeManagement",
                    "worktreeControls": {
                        "canClear": True,
                        "canRemove": False,
                        "confirming": False,
                        "editing": False,
                        "running": False,
                    },
                }
            )
            refreshed_picker = client.read_terminal_output_until("Esc+2  /anonymous/2")
            self.assertNotIn("/anonymous/1", refreshed_picker)

            client.send_worktree_picker_command("c")
            client.read_terminal_output_until("Clear /anonymous/2? [y/N]")
            client.send_worktree_picker_command("y")
            client.read_parent_status_until(
                {
                    "commandMode": True,
                    "trayKey": "anonymous:1",
                    "overlay": "none",
                }
            )
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_worktree_picker_orders_trays_from_most_to_least_recently_accessed(self):
        port = free_loopback_port()
        repository = Path(os.environ["TEST_TMPDIR"]) / f"mru-repository-{port}"
        first_worktree = repository / "alpha"
        second_worktree = repository / "beta"
        (repository / ".bare").mkdir(parents=True)
        (repository / ".git").write_text("gitdir: ./.bare\n", encoding="utf-8")
        first_worktree.mkdir()
        (first_worktree / ".git").touch()
        second_worktree.mkdir()
        (second_worktree / ".git").touch()
        repository = repository.resolve()
        first_worktree = first_worktree.resolve()
        second_worktree = second_worktree.resolve()
        candidates_log = repository / "fzf-candidates.log"

        porcelain = (
            f"worktree {repository / '.bare'}\n"
            "HEAD 111\n"
            "bare\n\n"
            f"worktree {first_worktree}\n"
            "HEAD 222\n"
            "branch refs/heads/alpha\n\n"
            f"worktree {second_worktree}\n"
            "HEAD 333\n"
            "branch refs/heads/beta\n\n"
        )
        register_worktree_repository(port, repository, porcelain)
        process = start_bridge(
            port,
            extra_environment={
                "MOE_GIT_EXECUTABLE": runfile_path("test/fixtures/fake_git"),
                "MOE_FAKE_GIT_WORKTREE_LIST": porcelain,
                "MOE_FAKE_FZF_CANDIDATES_LOG": str(candidates_log),
            },
        )

        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            client.read_parent_status_until({"trayKey": "anonymous:1"})

            client.open_worktree_manager()
            client.read_parent_status_until(
                {"commandMode": False, "overlay": "worktreeManagement"}
            )
            client.read_terminal_output_until("Worktree> ")
            # Initial order: active anonymous:1, then unaccessed alpha, beta.
            client.send_worktree_overlay_navigation("down")
            client.send_worktree_overlay_navigation("down")
            client.send_worktree_overlay_navigation("enter")
            client.read_parent_status_until(
                {"trayKey": f"worktree:{second_worktree}", "overlay": "none"}
            )

            client.send_tray_switch(2)
            client.read_parent_status_until({"trayKey": "anonymous:2"})

            client.send_tray_switch(1)
            client.read_parent_status_until({"trayKey": "anonymous:1"})

            client.open_worktree_manager()
            client.read_parent_status_until(
                {"commandMode": False, "overlay": "worktreeManagement"}
            )
            client.read_terminal_output_until("Worktree> ")

            logged = [
                json.loads(line)
                for line in candidates_log.read_text(encoding="utf-8").splitlines()
                if line.strip()
            ]
            self.assertEqual(
                logged[0],
                [
                    "Esc+1  /anonymous/1",
                    f"{repository.name}:alpha",
                    f"{repository.name}:beta",
                ],
            )
            self.assertEqual(
                logged[-1],
                [
                    "Esc+1  /anonymous/1",
                    "Esc+2  /anonymous/2",
                    f"{repository.name}:beta",
                    f"{repository.name}:alpha",
                ],
            )
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_repository_nickname_updates_tray_labels_via_browser_and_cli(self):
        port = free_loopback_port()
        tmp_dir = Path(os.environ["TEST_TMPDIR"]) / f"nickname-e2e-{port}"
        repository = tmp_dir / "my-opiniated-editor"
        worktree = repository / "feat-tray-name"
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
            "branch refs/heads/feat/tray-name\n\n"
        )
        register_worktree_repository(port, repository, porcelain)
        process = start_bridge(
            port,
            extra_environment={
                "MOE_GIT_EXECUTABLE": runfile_path("test/fixtures/fake_git"),
                "MOE_FAKE_GIT_WORKTREE_LIST": porcelain,
            },
        )

        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            client.read_parent_status_until({"trayKey": "anonymous:1"})

            worktree_key = f"worktree:{worktree}"
            client.send_agent_action({"action": "openTray", "trayKey": worktree_key})
            initial = client.read_parent_status_until(
                {
                    "trayKey": worktree_key,
                    "trayLabel": "my-opiniated-editor:feat/tray-name",
                }
            )
            self.assertNotIn("repositoryNicknames", initial)

            client.send_agent_action(
                {
                    "action": "setRepositoryNickname",
                    "repositoryRoot": str(repository),
                    "nickname": "moe",
                }
            )
            nicknamed = client.read_parent_status_where(
                lambda status: status.get("trayLabel") == "moe:feat/tray-name"
                and (status.get("repositoryNicknames") or {}).get(str(repository))
                == "moe",
                "setRepositoryNickname updates trayLabel and repositoryNicknames",
            )
            self.assertTrue(
                any(
                    tray.get("key") == worktree_key
                    and tray.get("label") == "moe:feat/tray-name"
                    for tray in nicknamed.get("trays", [])
                )
            )
            self.assertTrue(
                any(
                    pane.get("trayKey") == worktree_key
                    and pane.get("trayLabel") == "moe:feat/tray-name"
                    for pane in nicknamed.get("panes", [])
                )
            )

            client.open_worktree_manager()
            client.read_parent_status_until({"overlay": "worktreeManagement"})
            picker_output = client.read_terminal_output_until("moe:feat/tray-name")
            self.assertIn("moe:feat/tray-name", picker_output)
            client.send_escape()
            client.read_parent_status_until({"overlay": "none"})

            # Verify live IPC via `moe repo` and `moe trays` inside the tray shell.
            repo_list_path = tmp_dir / "repo-list.json"
            trays_list_path = tmp_dir / "trays-list.json"
            client.send_terminal_input(
                (
                    f'moe repo list --json > "{repo_list_path}" && '
                    f"moe repo nickname moe editor && "
                    f'moe trays --json > "{trays_list_path}"\n'
                ).encode()
            )
            client.send_shell_marker("__moe_repo_cli_done__")
            client.read_pane_output_until("__moe_repo_cli_done__")

            live_status = json.loads(fetch_text(port, "/api/status"))
            self.assertEqual(live_status.get("trayLabel"), "editor:feat/tray-name")
            self.assertEqual(
                live_status.get("repositoryNicknames"), {str(repository): "editor"}
            )

            repos_json = json.loads(repo_list_path.read_text(encoding="utf-8"))
            self.assertEqual(
                repos_json,
                {
                    "repositories": [
                        {
                            "rootPath": str(repository),
                            "nickname": "moe",
                            "worktreeCount": 1,
                        }
                    ]
                },
            )
            trays_json = json.loads(trays_list_path.read_text(encoding="utf-8"))
            self.assertTrue(
                any(
                    tray.get("key") == worktree_key
                    and tray.get("label") == "editor:feat/tray-name"
                    for tray in trays_json.get("trays", [])
                )
            )

            client.send_terminal_input(b"moe repo nickname editor --clear\n")
            cleared = client.read_parent_status_where(
                lambda status: status.get("trayLabel")
                == "my-opiniated-editor:feat/tray-name"
                and not status.get("repositoryNicknames"),
                "moe repo nickname --clear broadcasts reverted trayLabel",
            )
            self.assertEqual(cleared["trayLabel"], "my-opiniated-editor:feat/tray-name")
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)


if __name__ == "__main__":
    unittest.main()
