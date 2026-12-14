import json
import os
from pathlib import Path
import stat
import subprocess
import sys
import time
import unittest

sys.path.append(os.path.dirname(__file__))

from bridge_test_support import (
    WebSocketClient,
    bridge_state_directory,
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


def wait_for_file(path: Path, timeout_seconds: float = 10.0) -> str:
    deadline = time.monotonic() + timeout_seconds
    while time.monotonic() < deadline:
        if path.exists():
            text = path.read_text(encoding="utf-8")
            if text.strip():
                return text
        time.sleep(0.05)
    raise AssertionError(f"timed out waiting for non-empty file {path}")


class BrowserLedgerAndSpawnIntegrationTest(unittest.TestCase):
    def test_ledger_crud_cli_fallback_dispatch_to_new_tray_and_discussion_seam(self):
        port = free_loopback_port()
        tmp_dir = Path(os.environ["TEST_TMPDIR"]) / f"ledger-e2e-{port}"
        tmp_dir.mkdir(parents=True, exist_ok=True)

        repository = tmp_dir / "repo"
        main_worktree = repository / "main"
        (repository / ".bare").mkdir(parents=True)
        (repository / ".git").write_text("gitdir: ./.bare\n", encoding="utf-8")
        main_worktree.mkdir()
        (main_worktree / ".git").touch()
        repository = repository.resolve()
        main_worktree = main_worktree.resolve()
        ledger_worktree = repository / "feat-ledger-one"

        initial_porcelain = (
            f"worktree {repository / '.bare'}\n"
            "HEAD 111\n"
            "bare\n\n"
            f"worktree {main_worktree}\n"
            "HEAD 222\n"
            "branch refs/heads/main\n\n"
        )
        register_worktree_repository(port, repository, initial_porcelain)

        runtime_porcelain = (
            initial_porcelain + f"worktree {ledger_worktree}\n"
            "HEAD 333\n"
            "branch refs/heads/feat/ledger-one\n\n"
        )

        env_log = tmp_dir / "codex-ledger-env.log"
        fake_codex = write_executable_script(
            tmp_dir / "fake-codex-ledger.sh",
            f"""#!/bin/sh
{{
  printf 'ARGS=%s\\n' "$*"
  printf 'LEDGER_ID=%s\\n' "$MOE_LEDGER_ITEM_ID"
  printf 'SPAWN_DEPTH=%s\\n' "$MOE_SPAWN_DEPTH"
  printf 'HAS_MOE=%s\\n' "$(command -v moe || echo missing)"
}} > "{env_log}"
printf '{{"session_id":"codex-ledger-1","hook_event_name":"Stop","prompt":"Work on ledger item"}}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
sleep 30
""",
        )

        process = start_bridge(
            port,
            cwd=main_worktree,
            extra_environment={
                "HOME": str(tmp_dir),
                "MOE_CODEX_COMMAND": fake_codex,
                "MOE_GIT_EXECUTABLE": runfile_path("test/fixtures/fake_git"),
                "MOE_FAKE_GIT_WORKTREE_LIST": runtime_porcelain,
            },
        )
        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            initial = client.read_parent_status_until({"trayKey": "anonymous:1"})
            self.assertIn("ledger", initial)
            self.assertFalse(initial["ledger"]["open"])
            self.assertEqual(initial["ledger"]["counts"]["open"], 0)

            # 1. Open ledger pane and add an idea over WebSocket LEDGER_ACTION.
            client.send_ledger_action({"action": "open"})
            opened = client.read_parent_status_where(
                lambda s: s.get("ledger", {}).get("open") is True,
                "ledger side pane opened",
            )
            self.assertTrue(opened["ledger"]["open"])

            client.send_ledger_action(
                {
                    "action": "add",
                    "title": "Build command palette",
                    "details": "Fuzzy search commands across panes and trays",
                    "repositoryRoot": str(repository),
                    "tags": ["ui", "ux"],
                    "createdBy": "user",
                }
            )
            snapshot = client.read_ui_event_where(
                lambda e: e.get("event") == "ledgerSnapshot"
                and any(
                    item.get("title") == "Build command palette"
                    for item in e.get("items", [])
                ),
                "ledgerSnapshot includes added item",
            )
            item_one = next(
                item
                for item in snapshot["items"]
                if item["title"] == "Build command palette"
            )
            self.assertEqual(item_one["id"], "ldg-1")
            self.assertEqual(item_one["status"], "open")
            self.assertEqual(item_one["autoBranch"], "feat/build-command-palette")
            self.assertIn("moe ledger done ldg-1", item_one["dispatchPrompt"])

            # 2. Add a second item via CLI direct-store fallback (no MOE_WORKSPACE_SOCKET).
            cli_env = dict(os.environ)
            cli_env.pop("MOE_WORKSPACE_SOCKET", None)
            cli_env["MOE_STATE_DIRECTORY"] = bridge_state_directory(port)
            cli_result = subprocess.run(
                [
                    runfile_path("src/parent/workspace_parent"),
                    "--moe",
                    "ledger",
                    "add",
                    "--title",
                    "Add dark theme switcher",
                    "--details",
                    "Logged offline by codex",
                    "--by",
                    "codex",
                    "--repo",
                    str(repository),
                    "--json",
                ],
                env=cli_env,
                check=True,
                capture_output=True,
                text=True,
            )
            cli_item = json.loads(cli_result.stdout)
            self.assertEqual(cli_item["id"], "ldg-2")
            self.assertEqual(cli_item["createdBy"], "codex")

            # Refresh via WebSocket and verify parent reloads the external store mutation.
            client.send_ledger_action({"action": "refresh"})
            reloaded = client.read_ui_event_where(
                lambda e: e.get("event") == "ledgerSnapshot"
                and any(item.get("id") == "ldg-2" for item in e.get("items", [])),
                "ledgerSnapshot reloads direct-store CLI addition",
            )
            self.assertEqual(reloaded["counts"]["open"], 2)

            # 3. Verify multi-provider discussion dispatch seam fails cleanly without corruption.
            client.send_ledger_action(
                {
                    "action": "dispatch",
                    "itemId": "ldg-2",
                    "dispatchMode": "discussion",
                    "trayMode": "existing",
                    "targetTrayKey": "anonymous:1",
                }
            )
            seam_status = client.read_parent_status_where(
                lambda s: "multi-agent" in (s.get("ledger", {}).get("notice") or ""),
                "discussion dispatch seam surfaces clean notice",
            )
            self.assertEqual(seam_status["ledger"]["counts"]["open"], 2)

            # 4. Dispatch ldg-1 to a new worktree tray with Codex.
            client.send_ledger_action(
                {
                    "action": "dispatch",
                    "itemId": "ldg-1",
                    "dispatchMode": "single",
                    "provider": "codex",
                    "trayMode": "new",
                    "repositoryRoot": str(repository),
                    "branch": "feat/ledger-one",
                }
            )
            ledger_tray_key = f"worktree:{ledger_worktree}"
            dispatched_status = client.read_parent_status_where(
                lambda s: s.get("trayOperation") is None
                and any(
                    session.get("provider") == "codex"
                    and session.get("trayKey") == ledger_tray_key
                    and session.get("ledgerItemId") == "ldg-1"
                    for session in s.get("agentQueue", {}).get("sessions", [])
                ),
                "ledger dispatch creates worktree tray and launches linked codex agent",
                timeout_seconds=12.0,
            )
            self.assertTrue(ledger_worktree.is_dir())
            self.assertEqual(dispatched_status["trayKey"], ledger_tray_key)
            codex_session = next(
                session
                for session in dispatched_status["agentQueue"]["sessions"]
                if session.get("ledgerItemId") == "ldg-1"
            )
            self.assertEqual(codex_session.get("spawnedBy"), "Ledger ldg-1")

            log_text = wait_for_file(env_log)
            self.assertIn("LEDGER_ID=ldg-1", log_text)
            self.assertIn("SPAWN_DEPTH=0", log_text)
            self.assertIn("Work on ledger item ldg-1: Build command palette", log_text)
            self.assertNotIn("HAS_MOE=missing", log_text)

            # Verify ldg-1 transitioned to in_progress with linked tray + session ID.
            client.send_ledger_action({"action": "refresh"})
            linked_snapshot = client.read_ui_event_where(
                lambda e: e.get("event") == "ledgerSnapshot"
                and any(
                    item.get("id") == "ldg-1"
                    and item.get("status") == "in_progress"
                    and item.get("linkedTrayKey") == ledger_tray_key
                    and item.get("linkedSessionId") == codex_session["id"]
                    for item in e.get("items", [])
                ),
                "ldg-1 linked to spawned tray and agent session",
            )
            self.assertEqual(linked_snapshot["counts"]["inProgress"], 1)

            # 5. Mark ldg-1 done.
            client.send_ledger_action(
                {"action": "setStatus", "itemId": "ldg-1", "status": "done"}
            )
            done_status = client.read_parent_status_where(
                lambda s: s.get("ledger", {}).get("counts", {}).get("done") == 1,
                "ldg-1 marked done",
            )
            self.assertEqual(done_status["ledger"]["counts"]["inProgress"], 0)
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_agent_spawns_background_worktree_tray_and_enforces_spawn_depth(self):
        port = free_loopback_port()
        tmp_dir = Path(os.environ["TEST_TMPDIR"]) / f"agent-spawn-{port}"
        tmp_dir.mkdir(parents=True, exist_ok=True)

        repository = tmp_dir / "repo"
        main_worktree = repository / "main"
        (repository / ".bare").mkdir(parents=True)
        (repository / ".git").write_text("gitdir: ./.bare\n", encoding="utf-8")
        main_worktree.mkdir()
        (main_worktree / ".git").touch()
        repository = repository.resolve()
        main_worktree = main_worktree.resolve()
        child_worktree = repository / "feat-agy-child"
        grandchild_worktree = repository / "feat-grandchild"

        initial_porcelain = (
            f"worktree {repository / '.bare'}\n"
            "HEAD 111\n"
            "bare\n\n"
            f"worktree {main_worktree}\n"
            "HEAD 222\n"
            "branch refs/heads/main\n\n"
        )
        register_worktree_repository(port, repository, initial_porcelain)

        runtime_porcelain = (
            initial_porcelain + f"worktree {child_worktree}\n"
            "HEAD 333\n"
            "branch refs/heads/feat/agy-child\n\n"
            f"worktree {grandchild_worktree}\n"
            "HEAD 444\n"
            "branch refs/heads/feat/grandchild\n\n"
        )

        agy_ledger_out = tmp_dir / "agy-ledger.json"
        agy_trays_out = tmp_dir / "agy-trays.json"
        agy_spawn_out = tmp_dir / "agy-spawn.json"
        child_env_log = tmp_dir / "child-codex-env.log"
        grandchild_err_log = tmp_dir / "grandchild-spawn.err"

        # Fake Agy uses `moe` directly from PATH (non-interactive /bin/sh wrapper) to log a
        # ledger item, inspect trays, and spawn a background Codex worktree tray.
        fake_agy = write_executable_script(
            tmp_dir / "fake-agy-spawner.sh",
            f"""#!/bin/sh
printf '{{"conversationId":"agy-parent-1","hookEventName":"PreInvocation","invocationNum":1,"lastUserInput":"Orchestrate child work"}}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
moe ledger add "Idea discovered by agy" --details "Follow up later" --repo "{repository}" --json > "{agy_ledger_out}"
moe trays --json > "{agy_trays_out}"
moe spawn --repo "{repository}" --branch feat/agy-child --provider codex --prompt "Implement child task" --json > "{agy_spawn_out}"
sleep 30
""",
        )

        # Fake Codex runs as the spawned child at depth 1 and attempts a recursive spawn
        # (which must be refused by the default depth limit of 1).
        fake_codex = write_executable_script(
            tmp_dir / "fake-codex-child.sh",
            f"""#!/bin/sh
{{
  printf 'ARGS=%s\\n' "$*"
  printf 'SPAWN_DEPTH=%s\\n' "$MOE_SPAWN_DEPTH"
}} > "{child_env_log}"
if moe spawn --repo "{repository}" --branch feat/grandchild --provider claude --prompt "Too deep" --json >"{grandchild_err_log}.out" 2>"{grandchild_err_log}"; then
  printf 'RECURSIVE_SPAWN=allowed\\n' >> "{child_env_log}"
else
  printf 'RECURSIVE_SPAWN=blocked\\n' >> "{child_env_log}"
fi
printf '{{"session_id":"codex-child-1","hook_event_name":"Stop","prompt":"Implement child task"}}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
sleep 30
""",
        )

        process = start_bridge(
            port,
            cwd=main_worktree,
            extra_environment={
                "HOME": str(tmp_dir),
                "MOE_AGY_COMMAND": fake_agy,
                "MOE_CODEX_COMMAND": fake_codex,
                "MOE_GIT_EXECUTABLE": runfile_path("test/fixtures/fake_git"),
                "MOE_FAKE_GIT_WORKTREE_LIST": runtime_porcelain,
            },
        )
        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            client.read_parent_status_until({"trayKey": "anonymous:1"})

            # Launch parent Agy in anonymous:1 once shell prompt is ready.
            deadline = time.monotonic() + 10.0
            while time.monotonic() < deadline:
                client.send_agent_action(
                    {"action": "launch", "provider": "antigravity"}
                )
                status = client.read_parent_status_where(
                    lambda s: any(
                        item.get("provider") == "antigravity"
                        for item in s.get("agentQueue", {}).get("sessions", [])
                    )
                    or s.get("agentQueue", {}).get("notice")
                    == "Pane is busy or shell prompt is not ready",
                    "launch parent agy or retry prompt ready",
                    timeout_seconds=3.0,
                )
                if any(
                    item.get("provider") == "antigravity"
                    for item in status.get("agentQueue", {}).get("sessions", [])
                ):
                    break
                time.sleep(0.15)

            child_tray_key = f"worktree:{child_worktree}"
            spawned_status = client.read_parent_status_where(
                lambda s: s.get("trayOperation") is None
                and any(
                    item.get("provider") == "codex"
                    and item.get("trayKey") == child_tray_key
                    and item.get("state") == "unread"
                    for item in s.get("agentQueue", {}).get("sessions", [])
                ),
                "agent-spawned codex runs in background worktree tray",
                timeout_seconds=15.0,
            )

            # Active tray MUST stay on anonymous:1 (background spawn does not steal focus).
            self.assertEqual(spawned_status["trayKey"], "anonymous:1")
            self.assertTrue(child_worktree.is_dir())
            self.assertFalse(grandchild_worktree.exists())

            # Provenance is surfaced in Agent Queue.
            child_session = next(
                item
                for item in spawned_status["agentQueue"]["sessions"]
                if item.get("trayKey") == child_tray_key
            )
            self.assertIn("Agy", child_session.get("spawnedBy", ""))

            # Verify IPC responses from parent Agy's `moe` CLI calls.
            ledger_json = json.loads(wait_for_file(agy_ledger_out))
            self.assertEqual(ledger_json["id"], "ldg-1")
            self.assertEqual(ledger_json["createdBy"], "Agy")
            self.assertEqual(ledger_json["title"], "Idea discovered by agy")

            trays_json = json.loads(wait_for_file(agy_trays_out))
            self.assertIn(str(repository), trays_json.get("repositories", []))

            spawn_json = json.loads(wait_for_file(agy_spawn_out))
            self.assertTrue(spawn_json["ok"])
            self.assertEqual(spawn_json["status"], "provisioning")
            self.assertEqual(spawn_json["trayKey"], child_tray_key)

            # Verify child inherited MOE_SPAWN_DEPTH=1 and recursive spawn was blocked.
            child_log = wait_for_file(child_env_log)
            self.assertIn("SPAWN_DEPTH=1", child_log)
            self.assertIn("RECURSIVE_SPAWN=blocked", child_log)
            self.assertIn("Implement child task", child_log)
            err_text = wait_for_file(grandchild_err_log)
            self.assertIn("depth limit reached", err_text.lower())
            self.assertIn("ledger", err_text.lower())
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_ledger_fzf_picker_overlay_actions_and_dispatch_event(self):
        port = free_loopback_port()
        tmp_dir = Path(os.environ["TEST_TMPDIR"]) / f"ledger-picker-{port}"
        tmp_dir.mkdir(parents=True, exist_ok=True)

        fake_codex = write_executable_script(
            tmp_dir / "fake-codex-picker.sh",
            """#!/bin/sh
printf '{"session_id":"codex-picker-1","hook_event_name":"Stop","prompt":"Picker quick dispatch"}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
sleep 30
""",
        )

        process = start_bridge(
            port,
            extra_environment={
                "HOME": str(tmp_dir),
                "MOE_CODEX_COMMAND": fake_codex,
            },
        )
        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            client.read_parent_status_until({"trayKey": "anonymous:1"})

            # Add two global ledger items; ldg-2 is newest and appears first in picker.
            client.send_ledger_action(
                {
                    "action": "add",
                    "title": "Older backlog item",
                    "details": "First logged item",
                    "createdBy": "user",
                }
            )
            client.read_ui_event_where(
                lambda e: e.get("event") == "ledgerSnapshot"
                and any(item.get("id") == "ldg-1" for item in e.get("items", [])),
                "ldg-1 added",
            )
            client.send_ledger_action(
                {
                    "action": "add",
                    "title": "Top priority picker item",
                    "details": "Second logged item for fzf picker",
                    "tags": ["picker"],
                    "createdBy": "codex",
                }
            )
            client.read_ui_event_where(
                lambda e: e.get("event") == "ledgerSnapshot"
                and any(item.get("id") == "ldg-2" for item in e.get("items", [])),
                "ldg-2 added",
            )

            # Verify --ledger-preview command renders item details for fzf preview pane.
            preview_result = subprocess.run(
                [
                    runfile_path("src/parent/workspace_parent"),
                    "--ledger-preview",
                    os.path.join(bridge_state_directory(port), "ledger"),
                    "ldg-2",
                ],
                check=True,
                capture_output=True,
                text=True,
            )
            self.assertIn("ldg-2", preview_result.stdout)
            self.assertIn("Top priority picker item", preview_result.stdout)
            self.assertIn("Second logged item for fzf picker", preview_result.stdout)

            # 1. Open fuzzy ledger picker overlay (starts in Active view).
            client.send_ledger_action({"action": "togglePicker"})
            picker_open = client.read_parent_status_where(
                lambda s: s.get("overlay") == "ledgerPicker"
                and s.get("ledger", {}).get("pickerView") == "active",
                "ledger picker opened in active view",
            )
            self.assertIsNotNone(picker_open.get("worktreeOverlayStartRow"))

            # 2. Tab switches Active -> All view.
            client.send_worktree_overlay_navigation("tab")
            picker_all = client.read_parent_status_where(
                lambda s: s.get("overlay") == "ledgerPicker"
                and s.get("ledger", {}).get("pickerView") == "all",
                "ledger picker switched to all view",
            )
            self.assertEqual(picker_all["ledger"]["pickerView"], "all")

            # 3. pickerToggleDone marks highlighted item Done, then toggles it back to Open.
            client.send_ledger_action({"action": "pickerToggleDone"})
            toggled_done = client.read_parent_status_where(
                lambda s: s.get("overlay") == "ledgerPicker"
                and s.get("ledger", {}).get("counts", {}).get("done") == 1,
                "highlighted picker item marked done",
            )
            self.assertEqual(toggled_done["ledger"]["counts"]["open"], 1)

            client.send_ledger_action({"action": "pickerToggleDone"})
            toggled_open = client.read_parent_status_where(
                lambda s: s.get("overlay") == "ledgerPicker"
                and s.get("ledger", {}).get("counts", {}).get("open") == 2,
                "highlighted picker item reopened",
            )
            self.assertEqual(toggled_open["ledger"]["counts"]["done"], 0)

            # 4. Enter closes picker and emits openLedgerDispatch UI event for the selected item.
            client.read_terminal_output_until("Ledger (All)> ")
            client.send_worktree_overlay_navigation("enter")
            dispatch_event = client.read_ui_event_where(
                lambda e: e.get("event") == "openLedgerDispatch",
                "openLedgerDispatch event emitted after Enter in picker",
            )
            self.assertEqual(dispatch_event.get("itemId"), "ldg-2")
            closed = client.read_parent_status_where(
                lambda s: s.get("overlay") == "none",
                "ledger picker closed after Enter",
            )
            self.assertNotIn("pickerView", closed.get("ledger", {}))

            # 5. Re-open picker and quick-dispatch highlighted item to Codex in active tray.
            # Ensure anonymous:1 shell prompt is ready first.
            client.send_shell_marker("PICKER_PROMPT_READY")
            client.read_pane_output_until("PICKER_PROMPT_READY")

            client.send_ledger_action({"action": "togglePicker"})
            client.read_parent_status_where(
                lambda s: s.get("overlay") == "ledgerPicker",
                "ledger picker reopened for quick dispatch",
            )
            client.send_ledger_action(
                {"action": "pickerQuickDispatch", "provider": "codex"}
            )
            dispatched = client.read_parent_status_where(
                lambda s: s.get("overlay") == "none"
                and any(
                    session.get("provider") == "codex"
                    and session.get("ledgerItemId") == "ldg-2"
                    for session in s.get("agentQueue", {}).get("sessions", [])
                ),
                "picker quick dispatch launches codex linked to ldg-2",
                timeout_seconds=10.0,
            )
            self.assertEqual(dispatched["trayKey"], "anonymous:1")

            # 6. Switch to tray 2, open picker, and pickerJump jumps back to linked session on tray 1.
            client.send_tray_switch(2)
            client.read_parent_status_until({"trayKey": "anonymous:2"})
            client.send_ledger_action({"action": "togglePicker"})
            client.read_parent_status_where(
                lambda s: s.get("overlay") == "ledgerPicker",
                "ledger picker opened on tray 2",
            )
            client.send_ledger_action({"action": "pickerJump"})
            jumped = client.read_parent_status_where(
                lambda s: s.get("overlay") == "none"
                and s.get("trayKey") == "anonymous:1",
                "pickerJump returns focus to tray 1",
            )
            self.assertEqual(jumped["trayKey"], "anonymous:1")

            # 7. Open picker and archive highlighted item (ldg-2).
            client.send_ledger_action({"action": "togglePicker"})
            client.read_parent_status_where(
                lambda s: s.get("overlay") == "ledgerPicker",
                "ledger picker opened for archive",
            )
            client.send_ledger_action({"action": "pickerArchive"})
            archived = client.read_parent_status_where(
                lambda s: s.get("overlay") == "ledgerPicker"
                and s.get("ledger", {}).get("counts", {}).get("archived") == 1,
                "pickerArchive archives highlighted item",
            )
            self.assertEqual(archived["ledger"]["counts"]["open"], 1)
            client.send_escape()
            client.read_parent_status_where(
                lambda s: s.get("overlay") == "none",
                "escape closes ledger picker",
            )
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)


if __name__ == "__main__":
    unittest.main()
