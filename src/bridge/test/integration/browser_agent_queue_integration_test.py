import os
from pathlib import Path
import select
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


def drain_buffered_statuses(client: WebSocketClient) -> dict | None:
    latest = None
    while True:
        ready, _, _ = select.select([client.sock], [], [], 0.0)
        if not ready and not client.pending:
            break
        try:
            latest = client.read_parent_status_where(
                lambda _: True, "drain buffered status", timeout_seconds=0.05
            )
        except Exception:
            break
    return latest


def launch_when_prompt_ready(
    client: WebSocketClient,
    provider: str,
    predicate,
    description: str,
    timeout_seconds: float = 10.0,
) -> dict:
    deadline = time.monotonic() + timeout_seconds
    while time.monotonic() < deadline:
        drained = drain_buffered_statuses(client)
        if drained is not None and predicate(drained):
            return drained
        client.send_agent_action({"action": "launch", "provider": provider})
        status = client.read_parent_status_where(
            lambda s: predicate(s)
            or s.get("agentQueue", {}).get("notice") is None
            or s.get("agentQueue", {}).get("notice")
            == "Pane is busy or shell prompt is not ready",
            f"{description} or prompt-not-ready",
            timeout_seconds=min(3.0, max(0.5, deadline - time.monotonic())),
        )
        if predicate(status):
            return status
        # Once our launch succeeded (notice cleared), wait for the target predicate without
        # sending a duplicate launch (which would auto-split a second pane).
        if status.get("agentQueue", {}).get("notice") is None:
            return client.read_parent_status_where(
                predicate,
                description,
                timeout_seconds=max(0.5, deadline - time.monotonic()),
            )
        time.sleep(0.15)
    raise AssertionError(f"timed out launching {provider} ({description})")


class BrowserAgentQueueIntegrationTest(unittest.TestCase):
    def test_side_pane_persistence_three_providers_visibility_jump_and_picker(self):
        port = free_loopback_port()
        tmp_dir = Path(os.environ["TEST_TMPDIR"]) / f"agent-e2e-{port}"
        tmp_dir.mkdir(parents=True, exist_ok=True)

        # Fake Codex emits PermissionRequest (A), then stays alive until SIGINT.
        fake_codex = write_executable_script(
            tmp_dir / "fake-codex.sh",
            """#!/bin/sh
printf '{"session_id":"codex-1","hook_event_name":"PermissionRequest"}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
sleep 30
""",
        )

        # Fake Claude emits Stop immediately (becomes B when hidden), then stays open like an
        # interactive CLI session.
        fake_claude = write_executable_script(
            tmp_dir / "fake-claude.sh",
            """#!/bin/sh
printf '{"session_id":"claude-1","hook_event_name":"Stop"}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
sleep 30
""",
        )

        # Fake Antigravity (agy) emits PreInvocation (C), then Stop with fullyIdle=false (stays C),
        # then stays running so archiving requires confirmation.
        fake_agy = write_executable_script(
            tmp_dir / "fake-agy.sh",
            """#!/bin/sh
printf '{"conversationId":"agy-1","hookEventName":"PreInvocation","invocationNum":1,"lastUserInput":"  Audit\\n  auth hooks  "}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
printf '{"conversationId":"agy-1","hookEventName":"Stop","terminationReason":"NO_TOOL_CALL","fullyIdle":false}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
sleep 30
""",
        )

        process = start_bridge(
            port,
            extra_environment={
                "HOME": str(tmp_dir),
                "MOE_CODEX_COMMAND": fake_codex,
                "MOE_CLAUDE_COMMAND": fake_claude,
                "MOE_AGY_COMMAND": fake_agy,
            },
        )
        client = None
        reconnected = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            initial_status = client.read_parent_status_until({"trayKey": "anonymous:1"})
            self.assertTrue(initial_status["agentQueue"]["sidePaneOpen"])
            self.assertEqual(initial_status["agentQueue"]["counts"]["agents"], 0)
            tray_keys = [tray["key"] for tray in initial_status.get("trays", [])]
            self.assertIn("anonymous:1", tray_keys)
            self.assertIn("anonymous:3", tray_keys)

            # Toggle side pane closed, verify state persists across browser reconnect,
            # then toggle it back open.
            client.send_agent_action({"action": "toggleSidePane"})
            status = client.read_parent_status_where(
                lambda s: s.get("agentQueue", {}).get("sidePaneOpen") is False,
                "sidePaneOpen=False",
            )
            self.assertEqual(status["agentQueue"]["counts"]["agents"], 0)

            reconnected = WebSocketClient(port)
            reconnected.read_parent_status_where(
                lambda s: s.get("agentQueue", {}).get("sidePaneOpen") is False,
                "reconnected sidePaneOpen=False",
            )
            reconnected.close()
            reconnected = None

            client.send_agent_action({"action": "toggleSidePane"})
            client.read_parent_status_where(
                lambda s: s.get("agentQueue", {}).get("sidePaneOpen") is True,
                "sidePaneOpen=True",
            )

            # Launch Codex once tray 1's shell reaches its prompt.
            status = launch_when_prompt_ready(
                client,
                "codex",
                lambda s: any(
                    item["provider"] == "codex" and item["state"] == "action"
                    for item in s.get("agentQueue", {}).get("sessions", [])
                ),
                "codex enters Action state",
            )
            codex_item = next(
                item
                for item in status["agentQueue"]["sessions"]
                if item["provider"] == "codex"
            )
            self.assertEqual(codex_item["reason"], "Approval required")

            # Switch to tray 2 and launch Claude (while visibility is false -> becomes Unread B).
            client.send_tray_switch(2)
            client.read_parent_status_until({"trayKey": "anonymous:2"})
            status = launch_when_prompt_ready(
                client,
                "claude",
                lambda s: any(
                    item["provider"] == "claude" and item["state"] == "unread"
                    for item in s.get("agentQueue", {}).get("sessions", [])
                ),
                "claude enters Unread state while hidden",
            )
            claude_item = next(
                item
                for item in status["agentQueue"]["sessions"]
                if item["provider"] == "claude"
            )

            # Split right on tray 2 and launch Antigravity (agy) -> stays Working (fullyIdle=false).
            client.send_pane_action("splitLeftToRight")
            split_status = client.read_parent_status_where(
                lambda s: s.get("paneView", {}).get("focusedPane")
                != claude_item["paneId"],
                "split right focuses new pane",
            )
            agy_pane_id = split_status["paneView"]["focusedPane"]
            status = launch_when_prompt_ready(
                client,
                "antigravity",
                lambda s: any(
                    item["provider"] == "antigravity"
                    and item["state"] == "working"
                    and item["paneId"] == agy_pane_id
                    for item in s.get("agentQueue", {}).get("sessions", [])
                ),
                "antigravity stays Working",
            )
            agy_item = next(
                item
                for item in status["agentQueue"]["sessions"]
                if item["provider"] == "antigravity"
            )
            self.assertEqual(agy_item.get("prompt"), "Audit auth hooks")
            self.assertEqual(
                status["agentQueue"]["counts"],
                {"agents": 3, "working": 1, "action": 1, "unread": 1},
            )
            # Queue order is strictly A (codex), B (claude), C (antigravity).
            self.assertEqual(
                [item["provider"] for item in status["agentQueue"]["sessions"]],
                ["codex", "claude", "antigravity"],
            )

            # Merely reporting tray 2 panes as visible while focused on Agy must NOT clear
            # Claude's Unread state.
            client.send_agent_action(
                {
                    "action": "visibility",
                    "visible": True,
                    "trayKey": "anonymous:2",
                    "panes": [int(claude_item["paneId"]), int(agy_pane_id)],
                }
            )
            # Quick-jump visits Action (codex on tray 1), then focuses onto Unread (claude on
            # tray 2), which acknowledges Claude B -> D (Idle).
            client.send_agent_action({"action": "quickJump"})
            tray_one_status = client.read_parent_status_until(
                {"trayKey": "anonymous:1"}
            )
            self.assertEqual(tray_one_status["agentQueue"]["counts"]["unread"], 1)
            client.send_agent_action({"action": "quickJump"})
            status = client.read_parent_status_where(
                lambda s: s.get("trayKey") == "anonymous:2"
                and s.get("paneView", {}).get("focusedPane") == claude_item["paneId"]
                and any(
                    item["id"] == claude_item["id"] and item["state"] == "idle"
                    for item in s.get("agentQueue", {}).get("sessions", [])
                ),
                "quickJump focuses claude pane on tray 2 and acknowledges B -> D",
            )
            self.assertEqual(status["trayKey"], "anonymous:2")
            self.assertEqual(status["agentQueue"]["counts"]["unread"], 0)

            # A third quick-jump visits Working (antigravity on tray 2) last in the cycle.
            client.send_agent_action({"action": "quickJump"})
            status = client.read_parent_status_where(
                lambda s: s.get("trayKey") == "anonymous:2"
                and s.get("paneView", {}).get("focusedPane") == agy_pane_id,
                "quickJump visits working antigravity pane last",
            )
            self.assertEqual(status["agentQueue"]["counts"]["working"], 1)

            # Toggle priority on Claude and verify P1 is assigned.
            client.send_agent_action(
                {"action": "togglePriority", "sessionId": claude_item["id"]}
            )
            status = client.read_parent_status_where(
                lambda s: any(
                    item["id"] == claude_item["id"] and item.get("priorityRank") == 1
                    for item in s.get("agentQueue", {}).get("sessions", [])
                ),
                "claude gets priorityRank=1",
            )

            # Archiving Working Antigravity requires confirmation, rejects unbound boolean-only
            # confirmArchive payloads, and succeeds only with matching sessionId + generation.
            client.send_agent_action({"action": "archive", "sessionId": agy_item["id"]})
            pending_status = client.read_parent_status_where(
                lambda s: s.get("agentQueue", {}).get("pendingArchiveSessionId")
                == agy_item["id"]
                and int(
                    s.get("agentQueue", {}).get("pendingArchiveSessionGeneration", 0)
                )
                > 0,
                "working archive prompts for confirmation",
            )
            pending_gen = int(
                pending_status["agentQueue"]["pendingArchiveSessionGeneration"]
            )
            client.send_agent_action({"action": "confirmArchive", "confirmed": True})
            rejected_status = client.read_parent_status_where(
                lambda s: "matching agent target"
                in (s.get("agentQueue", {}).get("notice") or "").lower(),
                "boolean-only confirmArchive is rejected by server",
            )
            self.assertEqual(
                rejected_status["agentQueue"].get("pendingArchiveSessionId"),
                agy_item["id"],
            )
            client.send_agent_action(
                {
                    "action": "confirmArchive",
                    "sessionId": agy_item["id"],
                    "confirmationGeneration": pending_gen,
                    "confirmed": True,
                }
            )
            status = client.read_parent_status_where(
                lambda s: s.get("agentQueue", {}).get("archivedCount") == 1
                and s.get("agentQueue", {}).get("pendingArchiveSessionId") is None,
                "confirmed archive moves working session to archive and closes split pane",
            )
            self.assertEqual(status["agentQueue"]["counts"]["agents"], 2)
            self.assertEqual(
                status["paneView"]["layout"].get("pane"), claude_item["paneId"]
            )
            self.assertEqual(status["paneView"]["focusedPane"], claude_item["paneId"])

            # Open fzf Recent/Archive picker, Tab to Archive, then Esc to close.
            client.send_agent_action({"action": "togglePicker"})
            picker_status = client.read_parent_status_where(
                lambda s: s.get("overlay") == "agentPicker"
                and s.get("agentQueue", {}).get("pickerView") == "recent"
                and isinstance(s.get("worktreeOverlayStartRow"), int)
                and s["worktreeOverlayStartRow"] > 0,
                "agentPicker opens at bottom over live panes in recent view",
            )
            self.assertNotIn("panePreview", picker_status)
            client.send_worktree_overlay_navigation("tab")
            client.read_parent_status_where(
                lambda s: s.get("overlay") == "agentPicker"
                and s.get("agentQueue", {}).get("pickerView") == "archive"
                and isinstance(s.get("worktreeOverlayStartRow"), int)
                and s["worktreeOverlayStartRow"] > 0,
                "Tab switches agentPicker to archive view",
            )
            client.send_worktree_overlay_navigation("backtab")
            client.send_agent_action({"action": "toggleSidePane"})
            after_backtab = client.read_parent_status_where(
                lambda s: s.get("agentQueue", {}).get("sidePaneOpen") is False,
                "sync status after Shift+Tab in agentPicker",
            )
            self.assertEqual(after_backtab.get("overlay"), "agentPicker")
            self.assertEqual(
                after_backtab.get("agentQueue", {}).get("pickerView"), "archive"
            )
            client.send_agent_action({"action": "toggleSidePane"})
            client.read_parent_status_where(
                lambda s: s.get("agentQueue", {}).get("sidePaneOpen") is True,
                "restore sidePaneOpen=True",
            )
            client.send_escape()
            client.read_parent_status_until({"overlay": "none"})
        finally:
            if reconnected is not None:
                reconnected.close()
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_two_instances_on_same_host_isolate_agent_processes_and_events(self):
        port_one = free_loopback_port()
        port_two = free_loopback_port()
        tmp_dir = Path(os.environ["TEST_TMPDIR"]) / f"agent-multi-{port_one}-{port_two}"
        tmp_dir.mkdir(parents=True, exist_ok=True)

        fake_codex = write_executable_script(
            tmp_dir / "fake-codex-multi.sh",
            """#!/bin/sh
for arg in "$@"; do
  if [ "$arg" = "--dangerously-bypass-hook-trust" ] || [ "$arg" = "-c" ]; then
    exit 42
  fi
done
printf '{"session_id":"codex-inst-1","hook_event_name":"PermissionRequest"}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
sleep 30
""",
        )
        fake_claude = write_executable_script(
            tmp_dir / "fake-claude-multi.sh",
            """#!/bin/sh
printf '{"session_id":"claude-inst-2","hook_event_name":"Stop"}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
sleep 30
""",
        )

        process_one = start_bridge(
            port_one,
            extra_environment={
                "HOME": str(tmp_dir),
                "MOE_CODEX_COMMAND": fake_codex,
                "MOE_CODEX_USE_EXTERNAL_HOOKS": "1",
            },
        )
        process_two = start_bridge(
            port_two,
            extra_environment={"HOME": str(tmp_dir), "MOE_CLAUDE_COMMAND": fake_claude},
        )
        client_one = None
        client_two = None
        try:
            wait_for_health(port_one, process_one)
            wait_for_health(port_two, process_two)
            client_one = WebSocketClient(port_one)
            client_two = WebSocketClient(port_two)
            client_one.read_parent_status_until({"trayKey": "anonymous:1"})
            client_two.read_parent_status_until({"trayKey": "anonymous:1"})

            status_one = launch_when_prompt_ready(
                client_one,
                "codex",
                lambda s: any(
                    item["provider"] == "codex" and item["state"] == "action"
                    for item in s.get("agentQueue", {}).get("sessions", [])
                ),
                "instance 1 codex enters Action",
            )
            status_two = launch_when_prompt_ready(
                client_two,
                "claude",
                lambda s: any(
                    item["provider"] == "claude" and item["state"] == "unread"
                    for item in s.get("agentQueue", {}).get("sessions", [])
                ),
                "instance 2 claude enters Unread",
            )

            self.assertEqual(
                [item["provider"] for item in status_one["agentQueue"]["sessions"]],
                ["codex"],
            )
            self.assertEqual(
                [item["provider"] for item in status_two["agentQueue"]["sessions"]],
                ["claude"],
            )
        finally:
            if client_one is not None:
                client_one.close()
            if client_two is not None:
                client_two.close()
            stop_bridge(process_one)
            stop_bridge(process_two)

    def test_disconnect_clears_visibility_and_crashed_agent_reconciles(self):
        port = free_loopback_port()
        tmp_dir = Path(os.environ["TEST_TMPDIR"]) / f"agent-disconnect-{port}"
        tmp_dir.mkdir(parents=True, exist_ok=True)
        trigger_file = tmp_dir / "finish.trigger"

        # Fake Claude reports SessionStart + UserPromptSubmit, waits for trigger_file, then emits Stop.
        fake_claude = write_executable_script(
            tmp_dir / "fake-claude-gated.sh",
            f"""#!/bin/sh
printf '{{"session_id":"claude-disc-1","hook_event_name":"SessionStart"}}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
printf '{{"session_id":"claude-disc-1","hook_event_name":"UserPromptSubmit"}}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
while [ ! -f "{trigger_file}" ]; do
  sleep 0.05
done
printf '{{"session_id":"claude-disc-1","hook_event_name":"Stop"}}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
sleep 30
""",
        )

        # Fake Antigravity emits PreInvocation (enters Working) then crashes without Stop/SessionEnd.
        fake_agy_crash = write_executable_script(
            tmp_dir / "fake-agy-crash.sh",
            """#!/bin/sh
printf '{"conversationId":"agy-crash-1","hookEventName":"PreInvocation"}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
exit 1
""",
        )

        # Fake Codex exits immediately before emitting any hook (simulating missing binary).
        fake_codex_fail = write_executable_script(
            tmp_dir / "fake-codex-fail.sh",
            """#!/bin/sh
exit 127
""",
        )

        process = start_bridge(
            port,
            extra_environment={
                "HOME": str(tmp_dir),
                "MOE_CLAUDE_COMMAND": fake_claude,
                "MOE_AGY_COMMAND": fake_agy_crash,
                "MOE_CODEX_COMMAND": fake_codex_fail,
            },
        )
        client = None
        reconnected = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            initial = client.read_parent_status_until({"trayKey": "anonymous:1"})
            pane_id = int(initial["paneView"]["focusedPane"])

            # Report tray 1 pane visible BEFORE launching Claude.
            client.send_agent_action(
                {
                    "action": "visibility",
                    "visible": True,
                    "trayKey": "anonymous:1",
                    "panes": [pane_id],
                }
            )
            launch_when_prompt_ready(
                client,
                "claude",
                lambda s: any(
                    item["provider"] == "claude"
                    and item["state"] == "working"
                    and item["resumable"] is True
                    for item in s.get("agentQueue", {}).get("sessions", [])
                ),
                "claude starts working and binds session id",
            )

            # Disconnect the only browser client; bridge must notify parent that no browser is visible.
            client.close()
            client = None
            time.sleep(0.25)

            # Complete the turn while disconnected -> must become Unread (B), not Idle (D).
            trigger_file.write_text("go\n", encoding="utf-8")

            reconnected = WebSocketClient(port)
            status = reconnected.read_parent_status_where(
                lambda s: any(
                    item["provider"] == "claude" and item["state"] == "unread"
                    for item in s.get("agentQueue", {}).get("sessions", [])
                ),
                "completion while disconnected becomes Unread (B)",
            )
            self.assertEqual(status["agentQueue"]["counts"]["unread"], 1)

            # Split right and launch crashing Antigravity -> must reconcile to Interrupted (A).
            reconnected.send_pane_action("splitLeftToRight")
            split_status = reconnected.read_parent_status_where(
                lambda s: int(s.get("paneView", {}).get("focusedPane", "0")) != pane_id,
                "split right creates second pane",
            )
            second_pane = int(split_status["paneView"]["focusedPane"])
            status = launch_when_prompt_ready(
                reconnected,
                "antigravity",
                lambda s: any(
                    item["provider"] == "antigravity"
                    and item["state"] == "action"
                    and item.get("reason") == "Interrupted - resume required"
                    for item in s.get("agentQueue", {}).get("sessions", [])
                ),
                "crashed agent reconciles to Interrupted",
            )
            self.assertEqual(status["agentQueue"]["counts"]["action"], 1)

            # Split right and launch immediately-failing Codex -> unidentified launch is discarded.
            reconnected.send_pane_action("splitLeftToRight")
            reconnected.read_parent_status_where(
                lambda s: int(s.get("paneView", {}).get("focusedPane", "0"))
                not in (pane_id, second_pane),
                "split right creates third pane",
            )
            status = launch_when_prompt_ready(
                reconnected,
                "codex",
                lambda s: s.get("agentQueue", {}).get("notice")
                == "Codex exited before starting a session"
                and not any(
                    item["provider"] == "codex"
                    for item in s.get("agentQueue", {}).get("sessions", [])
                ),
                "failed unidentified launch is discarded with notice",
            )
            self.assertEqual(status["agentQueue"]["counts"]["working"], 0)
        finally:
            if reconnected is not None:
                reconnected.close()
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_antigravity_osc7501_transitions_approval_and_resolution(self):
        port = free_loopback_port()
        tmp_dir = Path(os.environ["TEST_TMPDIR"]) / f"agent-osc7501-{port}"
        tmp_dir.mkdir(parents=True, exist_ok=True)
        approve_gate = tmp_dir / "approve.gate"

        fake_agy = write_executable_script(
            tmp_dir / "fake-agy-osc7501.sh",
            f"""#!/bin/sh
if [ "${{AGY_CLI_OSC7501:-}}" != "on" ]; then
  exit 42
fi
printf '{{"conversationId":"agy-osc-1","hookEventName":"PreInvocation","invocationNum":1,"lastUserInput":"Check approval flow"}}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
printf '\\033]7501;state=blocked:kind=permission:app=antigravity:msg=QWxsb3c/\\033\\\\'
while [ ! -f "{approve_gate}" ]; do
  sleep 0.05
done
printf '\\033]7501;state=working:app=antigravity\\033\\\\'
sleep 0.1
printf '\\033]7501;state=done:app=antigravity\\033\\\\'
sleep 30
""",
        )

        process = start_bridge(
            port,
            extra_environment={"HOME": str(tmp_dir), "MOE_AGY_COMMAND": fake_agy},
        )
        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            client.read_parent_status_until({"trayKey": "anonymous:1"})

            status = launch_when_prompt_ready(
                client,
                "antigravity",
                lambda s: any(
                    item["provider"] == "antigravity"
                    and item["state"] == "action"
                    and item.get("reason") == "Approval required"
                    for item in s.get("agentQueue", {}).get("sessions", [])
                ),
                "antigravity OSC 7501 blocked(permission) enters Action state",
            )
            self.assertEqual(status["agentQueue"]["counts"]["action"], 1)

            approve_gate.write_text("go\n", encoding="utf-8")
            status = client.read_parent_status_where(
                lambda s: any(
                    item["provider"] == "antigravity" and item["state"] == "unread"
                    for item in s.get("agentQueue", {}).get("sessions", [])
                ),
                "antigravity OSC 7501 working -> done transitions to Unread",
            )
            self.assertEqual(status["agentQueue"]["counts"]["action"], 0)
            self.assertEqual(status["agentQueue"]["counts"]["unread"], 1)
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_launch_on_foreground_process_auto_splits_along_balanced_axis(self):
        port = free_loopback_port()
        tmp_dir = Path(os.environ["TEST_TMPDIR"]) / f"agent-autosplit-{port}"
        tmp_dir.mkdir(parents=True, exist_ok=True)

        fake_codex = write_executable_script(
            tmp_dir / "fake-codex-split.sh",
            """#!/bin/sh
printf '{"session_id":"codex-split-1","hook_event_name":"UserPromptSubmit","prompt":"First"}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
sleep 30
""",
        )
        fake_agy = write_executable_script(
            tmp_dir / "fake-agy-split.sh",
            """#!/bin/sh
printf '{"conversationId":"agy-split-1","hookEventName":"PreInvocation","lastUserInput":"Second"}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
sleep 30
""",
        )
        claude_exit_gate = tmp_dir / "claude-split-exit.gate"
        fake_claude = write_executable_script(
            tmp_dir / "fake-claude-split.sh",
            f"""#!/bin/sh
printf '{{"session_id":"claude-split-1","hook_event_name":"Stop"}}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
while [ ! -f "{claude_exit_gate}" ]; do
  sleep 0.05
done
""",
        )

        process = start_bridge(
            port,
            extra_environment={
                "HOME": str(tmp_dir),
                "MOE_CODEX_COMMAND": fake_codex,
                "MOE_AGY_COMMAND": fake_agy,
                "MOE_CLAUDE_COMMAND": fake_claude,
            },
        )
        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            initial = client.read_parent_status_until({"trayKey": "anonymous:1"})
            first_pane = int(initial["paneView"]["focusedPane"])

            # Make pane 1 wide (160x40) and launch Codex there.
            client.send_pane_resize("anonymous:1", first_pane, 40, 160)
            status = launch_when_prompt_ready(
                client,
                "codex",
                lambda s: any(
                    item["provider"] == "codex" and item["state"] == "working"
                    for item in s.get("agentQueue", {}).get("sessions", [])
                ),
                "codex launches on wide pane 1",
            )
            self.assertEqual(int(status["paneView"]["focusedPane"]), first_pane)

            # Launching Antigravity while Codex is running on wide pane 1 auto-splits leftToRight.
            client.send_agent_action({"action": "launch", "provider": "antigravity"})
            status = client.read_parent_status_where(
                lambda s: any(
                    item["provider"] == "antigravity" and item["state"] == "working"
                    for item in s.get("agentQueue", {}).get("sessions", [])
                ),
                "antigravity auto-splits wide pane and launches in new pane",
            )
            second_pane = int(status["paneView"]["focusedPane"])
            self.assertNotEqual(second_pane, first_pane)
            self.assertEqual(status["paneView"]["layout"].get("axis"), "leftToRight")

            # Make pane 2 tall/narrow (60x40) and launch Claude -> auto-splits topToBottom.
            client.send_pane_resize("anonymous:1", second_pane, 40, 60)
            time.sleep(0.1)
            client.send_agent_action({"action": "launch", "provider": "claude"})
            status = client.read_parent_status_where(
                lambda s: any(
                    item["provider"] == "claude" and item["state"] == "unread"
                    for item in s.get("agentQueue", {}).get("sessions", [])
                ),
                "claude auto-splits tall pane topToBottom and launches",
            )
            third_pane = int(status["paneView"]["focusedPane"])
            self.assertNotIn(third_pane, (first_pane, second_pane))
            children = status["paneView"]["layout"]["children"]
            self.assertEqual(children[1]["axis"], "topToBottom")

            # Let fake-claude exit back to shell prompt so pane 3 is an idle shell.
            claude_exit_gate.write_text("exit\n", encoding="utf-8")
            client.read_parent_status_where(
                lambda s: any(
                    item["provider"] == "claude" and item["state"] == "closed"
                    for item in s.get("agentQueue", {}).get("sessions", [])
                ),
                "claude exits back to idle shell prompt and marks closed",
            )

            # Typing without pressing Enter on an idle shell (no foreground process) still refuses
            # without creating a 4th pane.
            client.send_pane_input("anonymous:1", third_pane, b"echo partial")
            time.sleep(0.1)
            client.send_agent_action({"action": "launch", "provider": "codex"})
            refused = client.read_parent_status_where(
                lambda s: s.get("agentQueue", {}).get("notice")
                == "Pane is busy or shell prompt is not ready",
                "half-typed shell prompt without foreground process refuses without splitting",
            )
            self.assertEqual(int(refused["paneView"]["focusedPane"]), third_pane)
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_unread_on_already_focused_pane_clears_via_quick_jump_or_refocus(self):
        port = free_loopback_port()
        tmp_dir = Path(os.environ["TEST_TMPDIR"]) / f"agent-unread-focus-{port}"
        tmp_dir.mkdir(parents=True, exist_ok=True)
        second_turn_gate = tmp_dir / "second-turn.gate"

        fake_claude = write_executable_script(
            tmp_dir / "fake-claude-two-turns.sh",
            f"""#!/bin/sh
printf '{{"session_id":"claude-focus-1","hook_event_name":"UserPromptSubmit","prompt":"Turn one"}}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
printf '{{"session_id":"claude-focus-1","hook_event_name":"Stop"}}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
while [ ! -f "{second_turn_gate}" ]; do
  sleep 0.05
done
printf '{{"session_id":"claude-focus-1","hook_event_name":"UserPromptSubmit","prompt":"Turn two"}}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
printf '{{"session_id":"claude-focus-1","hook_event_name":"Stop"}}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
sleep 30
""",
        )

        process = start_bridge(
            port,
            extra_environment={"HOME": str(tmp_dir), "MOE_CLAUDE_COMMAND": fake_claude},
        )
        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            initial = client.read_parent_status_until({"trayKey": "anonymous:1"})
            first_pane = int(initial["paneView"]["focusedPane"])

            # Report pane visible BEFORE launching Claude -> turn completion on already-focused
            # pane must still enter Unread.
            client.send_agent_action(
                {
                    "action": "visibility",
                    "visible": True,
                    "trayKey": "anonymous:1",
                    "panes": [first_pane],
                }
            )
            status = launch_when_prompt_ready(
                client,
                "claude",
                lambda s: any(
                    item["provider"] == "claude" and item["state"] == "unread"
                    for item in s.get("agentQueue", {}).get("sessions", [])
                ),
                "claude finishes into Unread even on already-focused visible pane",
            )
            self.assertEqual(int(status["paneView"]["focusedPane"]), first_pane)
            self.assertEqual(status["agentQueue"]["counts"]["unread"], 1)

            # Hold Esc + J while still focused on the Unread pane clears Unread -> Idle in place.
            client.send_agent_action({"action": "quickJump"})
            status = client.read_parent_status_where(
                lambda s: any(
                    item["provider"] == "claude" and item["state"] == "idle"
                    for item in s.get("agentQueue", {}).get("sessions", [])
                ),
                "Hold Esc + J acknowledges already-focused Unread pane in place",
            )
            self.assertEqual(int(status["paneView"]["focusedPane"]), first_pane)
            self.assertEqual(status["agentQueue"]["counts"]["unread"], 0)
            self.assertIsNone(status["agentQueue"].get("notice"))

            # Second turn completes on the same focused pane -> enters Unread again.
            second_turn_gate.write_text("go\n", encoding="utf-8")
            status = client.read_parent_status_where(
                lambda s: any(
                    item["provider"] == "claude"
                    and item["state"] == "unread"
                    and item.get("prompt") == "Turn two"
                    for item in s.get("agentQueue", {}).get("sessions", [])
                ),
                "second turn enters Unread on already-focused pane",
            )
            self.assertEqual(status["agentQueue"]["counts"]["unread"], 1)

            # Split right (focuses out to pane 2) -> pane 1 stays Unread; focus back onto pane 1
            # -> clears Unread -> Idle.
            client.send_pane_action("splitLeftToRight")
            split_status = client.read_parent_status_where(
                lambda s: int(s.get("paneView", {}).get("focusedPane", "0"))
                != first_pane,
                "split focuses out to second pane",
            )
            self.assertEqual(split_status["agentQueue"]["counts"]["unread"], 1)

            client.send_pane_focus("anonymous:1", first_pane)
            refocused = client.read_parent_status_where(
                lambda s: int(s.get("paneView", {}).get("focusedPane", "0"))
                == first_pane
                and any(
                    item["provider"] == "claude" and item["state"] == "idle"
                    for item in s.get("agentQueue", {}).get("sessions", [])
                ),
                "focusing back onto pane 1 clears Unread -> Idle",
            )
            self.assertEqual(refocused["agentQueue"]["counts"]["unread"], 0)
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_archive_closes_split_pane_and_terminates_last_pane_agent(self):
        port = free_loopback_port()
        tmp_dir = Path(os.environ["TEST_TMPDIR"]) / f"agent-archive-close-{port}"
        tmp_dir.mkdir(parents=True, exist_ok=True)

        # Fake Codex ignores SIGINT (like a TUI that stays open on Ctrl+C) but exits on SIGTERM.
        fake_codex = write_executable_script(
            tmp_dir / "fake-codex-sigterm.sh",
            """#!/bin/sh
trap '' INT
printf '{"session_id":"codex-term-1","hook_event_name":"UserPromptSubmit","prompt":"Keep open on INT"}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
sleep 30
""",
        )
        fake_claude = write_executable_script(
            tmp_dir / "fake-claude-after-term.sh",
            """#!/bin/sh
printf '{"session_id":"claude-after-1","hook_event_name":"Stop"}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
sleep 30
""",
        )

        process = start_bridge(
            port,
            extra_environment={
                "HOME": str(tmp_dir),
                "MOE_CODEX_COMMAND": fake_codex,
                "MOE_CLAUDE_COMMAND": fake_claude,
            },
        )
        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            initial = client.read_parent_status_until({"trayKey": "anonymous:1"})
            first_pane = int(initial["paneView"]["focusedPane"])

            # Launch Codex on tray 1's only pane.
            status = launch_when_prompt_ready(
                client,
                "codex",
                lambda s: any(
                    item["provider"] == "codex" and item["state"] == "working"
                    for item in s.get("agentQueue", {}).get("sessions", [])
                ),
                "codex starts working on tray 1 last pane",
            )
            codex_id = next(
                item["id"]
                for item in status["agentQueue"]["sessions"]
                if item["provider"] == "codex"
            )

            # Confirm archive on tray 1's ONLY pane -> keeps pane 1 alive, sends SIGTERM to stop
            # fake-codex so pane 1 returns to a clean shell prompt.
            client.send_agent_action({"action": "archive", "sessionId": codex_id})
            pending_codex = client.read_parent_status_where(
                lambda s: s.get("agentQueue", {}).get("pendingArchiveSessionId")
                == codex_id
                and int(
                    s.get("agentQueue", {}).get("pendingArchiveSessionGeneration", 0)
                )
                > 0,
                "working archive prompts for confirmation",
            )
            codex_gen = int(
                pending_codex["agentQueue"]["pendingArchiveSessionGeneration"]
            )
            client.send_agent_action(
                {
                    "action": "confirmArchive",
                    "sessionId": codex_id,
                    "confirmationGeneration": codex_gen,
                    "confirmed": True,
                }
            )
            archived = client.read_parent_status_where(
                lambda s: s.get("agentQueue", {}).get("archivedCount") == 1
                and s.get("agentQueue", {}).get("counts", {}).get("agents") == 0,
                "codex archived on last pane",
            )
            self.assertEqual(
                int(archived["paneView"]["layout"].get("pane", "0")), first_pane
            )
            self.assertEqual(int(archived["paneView"]["focusedPane"]), first_pane)

            # Because SIGTERM exited fake-codex back to the shell prompt, launching Claude now
            # reuses pane 1 directly without needing to auto-split.
            reused = launch_when_prompt_ready(
                client,
                "claude",
                lambda s: any(
                    item["provider"] == "claude" and item["state"] == "unread"
                    for item in s.get("agentQueue", {}).get("sessions", [])
                ),
                "claude reuses cleaned pane 1 after SIGTERM teardown",
            )
            self.assertEqual(
                int(reused["paneView"]["layout"].get("pane", "0")), first_pane
            )
            self.assertEqual(int(reused["paneView"]["focusedPane"]), first_pane)
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_cli_launched_agents_are_wired_by_pane_init_script(self):
        port = free_loopback_port()
        tmp_dir = Path(os.environ["TEST_TMPDIR"]) / f"agent-cli-wiring-{port}"
        tmp_dir.mkdir(parents=True, exist_ok=True)
        arg_log = tmp_dir / "args.log"

        fake_claude = write_executable_script(
            tmp_dir / "fake-cli-claude.sh",
            f"""#!/bin/sh
printf 'claude|provider=%s|tray=%s|pane=%s|args=%s\\n' "$MOE_AGENT_PROVIDER" "$MOE_TRAY_KEY" "$MOE_PANE_ID" "$*" >> "{arg_log}"
printf '{{"session_id":"cli-claude-1","hook_event_name":"Stop","prompt":"Manual claude"}}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
""",
        )
        fake_codex = write_executable_script(
            tmp_dir / "fake-cli-codex.sh",
            f"""#!/bin/sh
printf 'codex|provider=%s|tray=%s|pane=%s|args=%s\\n' "$MOE_AGENT_PROVIDER" "$MOE_TRAY_KEY" "$MOE_PANE_ID" "$*" >> "{arg_log}"
printf '{{"session_id":"cli-codex-1","hook_event_name":"Stop","prompt":"Manual codex"}}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
""",
        )
        fake_agy = write_executable_script(
            tmp_dir / "fake-cli-agy.sh",
            f"""#!/bin/sh
printf 'agy|provider=%s|launch=%s|osc=%s|tray=%s|pane=%s|args=%s\\n' "$MOE_AGENT_PROVIDER" "$MOE_AGENT_LAUNCH_ID" "$AGY_CLI_OSC7501" "$MOE_TRAY_KEY" "$MOE_PANE_ID" "$*" >> "{arg_log}"
printf '{{"conversationId":"cli-agy-1","hookEventName":"Stop","terminationReason":"NO_TOOL_CALL","fullyIdle":true,"lastUserInput":"Manual agy"}}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
""",
        )

        # Simulate launching moe from inside an outer moe agent pane with stale env vars.
        process = start_bridge(
            port,
            extra_environment={
                "HOME": str(tmp_dir),
                "MOE_AGENT_LAUNCH_ID": "stale-outer-agent-99",
                "MOE_AGENT_PROVIDER": "antigravity",
                "MOE_CLAUDE_COMMAND": fake_claude,
                "MOE_CODEX_COMMAND": fake_codex,
                "MOE_AGY_COMMAND": fake_agy,
            },
        )
        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            initial = client.read_parent_status_until({"trayKey": "anonymous:1"})
            first_pane = int(initial["paneView"]["focusedPane"])

            # Wait for the pane shell to finish loading its per-pane init script.
            client.send_pane_input(
                "anonymous:1",
                first_pane,
                b'test -r "$MOE_PANE_INIT_SCRIPT" && echo MOE_CLI_READY\n',
            )
            client.read_pane_output_until("MOE_CLI_READY")

            # Invoke claude, codex, and agy directly from the command line (no Esc+A/O/G).
            client.send_pane_input("anonymous:1", first_pane, b"claude\n")
            client.read_parent_status_where(
                lambda s: any(
                    item["provider"] == "claude"
                    and item["paneId"] == str(first_pane)
                    and item["state"] in ("unread", "closed")
                    for item in s.get("agentQueue", {}).get("sessions", [])
                ),
                "CLI claude adopted into agent queue",
            )

            client.send_pane_input("anonymous:1", first_pane, b"codex\n")
            client.read_parent_status_where(
                lambda s: any(
                    item["provider"] == "codex"
                    and item["paneId"] == str(first_pane)
                    and item["state"] in ("unread", "closed")
                    for item in s.get("agentQueue", {}).get("sessions", [])
                ),
                "CLI codex adopted into agent queue",
            )

            client.send_pane_input("anonymous:1", first_pane, b"agy\n")
            client.read_parent_status_where(
                lambda s: any(
                    item["provider"] == "antigravity"
                    and item["paneId"] == str(first_pane)
                    and item["state"] in ("unread", "closed")
                    for item in s.get("agentQueue", {}).get("sessions", [])
                ),
                "CLI agy adopted into agent queue",
            )

            logged = arg_log.read_text(encoding="utf-8")
            self.assertIn(
                f"claude|provider=claude|tray=anonymous:1|pane={first_pane}|args=--settings",
                logged,
            )
            self.assertIn(
                f"codex|provider=codex|tray=anonymous:1|pane={first_pane}|args=--dangerously-bypass-hook-trust",
                logged,
            )
            self.assertIn(
                f"agy|provider=antigravity|launch=agent-",
                logged,
            )
            self.assertNotIn("stale-outer-agent-99", logged)
            self.assertIn(
                f"|osc=on|tray=anonymous:1|pane={first_pane}|args=\n",
                logged,
            )
            self.assertNotIn("--remote-control", logged)

            # Starting a CLI agent that has not emitted any hook yet still appears immediately in
            # the Agent Queue via register_cli_agent IPC.
            silent_agy = write_executable_script(
                tmp_dir / "fake-silent-agy.sh",
                """#!/bin/sh
sleep 30
""",
            )
            client.send_pane_input(
                "anonymous:1",
                first_pane,
                f'MOE_AGY_COMMAND="{silent_agy}" agy\n'.encode("utf-8"),
            )
            client.read_parent_status_where(
                lambda s: any(
                    item["provider"] == "antigravity"
                    and item["paneId"] == str(first_pane)
                    and item["state"] == "idle"
                    for item in s.get("agentQueue", {}).get("sessions", [])
                ),
                "CLI agy appears immediately in Agent Queue before any hook fires",
            )
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_exited_agent_marks_closed_and_click_reopens_exact_session(self):
        port = free_loopback_port()
        tmp_dir = Path(os.environ["TEST_TMPDIR"]) / f"agent-closed-reopen-{port}"
        tmp_dir.mkdir(parents=True, exist_ok=True)
        exit_gate = tmp_dir / "exit.gate"
        arg_log = tmp_dir / "reopen-args.log"

        fake_claude = write_executable_script(
            tmp_dir / "fake-claude-reopen.sh",
            f"""#!/bin/sh
printf 'launch|%s\\n' "$*" >> "{arg_log}"
printf '{{"session_id":"claude-reopen-42","hook_event_name":"SessionStart"}}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
printf '{{"session_id":"claude-reopen-42","hook_event_name":"Stop","prompt":"Investigate auth bug"}}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
while [ ! -f "{exit_gate}" ]; do
  sleep 0.05
done
""",
        )

        process = start_bridge(
            port,
            extra_environment={
                "HOME": str(tmp_dir),
                "MOE_CLAUDE_COMMAND": fake_claude,
            },
        )
        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            initial = client.read_parent_status_until({"trayKey": "anonymous:1"})
            first_pane = int(initial["paneView"]["focusedPane"])

            status = launch_when_prompt_ready(
                client,
                "claude",
                lambda s: any(
                    item["provider"] == "claude"
                    and item["state"] == "unread"
                    and item["resumable"] is True
                    for item in s.get("agentQueue", {}).get("sessions", [])
                ),
                "claude enters Unread state with provider session id",
            )
            claude_item = next(
                item
                for item in status["agentQueue"]["sessions"]
                if item["provider"] == "claude"
            )
            claude_id = claude_item["id"]

            # Acknowledge via quickJump so it is Seen Idle before exiting.
            client.send_agent_action({"action": "quickJump"})
            client.read_parent_status_where(
                lambda s: any(
                    item["id"] == claude_id and item["state"] == "idle"
                    for item in s.get("agentQueue", {}).get("sessions", [])
                ),
                "claude moves to Idle",
            )

            # Exit fake-claude cleanly without emitting SessionEnd -> must be detected as Closed.
            exit_gate.write_text("exit\n", encoding="utf-8")
            closed_status = client.read_parent_status_where(
                lambda s: any(
                    item["id"] == claude_id
                    and item["state"] == "closed"
                    and item["stateLabel"] == "Closed"
                    for item in s.get("agentQueue", {}).get("sessions", [])
                ),
                "exited idle claude transitions to Closed",
            )
            self.assertEqual(closed_status["agentQueue"]["counts"]["agents"], 0)

            # Remove exit gate so the resumed instance stays alive, then click the Closed row.
            exit_gate.unlink()
            client.send_agent_action({"action": "focus", "sessionId": claude_id})
            reopened_status = client.read_parent_status_where(
                lambda s: any(
                    item["id"] == claude_id and item["state"] in ("idle", "unread")
                    for item in s.get("agentQueue", {}).get("sessions", [])
                )
                and arg_log.exists()
                and "--resume claude-reopen-42" in arg_log.read_text(encoding="utf-8"),
                "clicking Closed agent reopens exact session via --resume",
            )
            self.assertEqual(reopened_status["agentQueue"]["counts"]["agents"], 1)
            self.assertEqual(
                int(reopened_status["paneView"]["focusedPane"]), first_pane
            )

            # Split right, switch focus back to pane 1, close pane 1 (Esc+X) -> marks Closed,
            # and clicking the Closed row reopens it in the remaining pane.
            client.send_pane_action("splitLeftToRight")
            split_status = client.read_parent_status_where(
                lambda s: int(s.get("paneView", {}).get("focusedPane", "0"))
                != first_pane,
                "split creates second pane",
            )
            second_pane = int(split_status["paneView"]["focusedPane"])
            client.send_pane_focus("anonymous:1", first_pane)
            client.read_parent_status_where(
                lambda s: int(s.get("paneView", {}).get("focusedPane", "0"))
                == first_pane,
                "focus returns to pane 1",
            )
            client.send_pane_action("close")
            client.read_parent_status_where(
                lambda s: any(
                    item["id"] == claude_id and item["state"] == "closed"
                    for item in s.get("agentQueue", {}).get("sessions", [])
                ),
                "closing pane marks its idle agent Closed",
            )

            # Clicking the Closed agent now reopens it in the remaining idle pane.
            before_lines = len(arg_log.read_text(encoding="utf-8").splitlines())
            client.send_agent_action({"action": "focus", "sessionId": claude_id})
            reopened_after_close = client.read_parent_status_where(
                lambda s: any(
                    item["id"] == claude_id
                    and item["state"] in ("idle", "unread")
                    and item["paneId"] == str(second_pane)
                    for item in s.get("agentQueue", {}).get("sessions", [])
                )
                and len(arg_log.read_text(encoding="utf-8").splitlines())
                > before_lines,
                "clicking Closed agent after pane close reopens it in remaining pane",
            )
            self.assertEqual(reopened_after_close["agentQueue"]["counts"]["agents"], 1)
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_mobile_visibility_clears_unread_only_for_focused_conversation(self):
        port = free_loopback_port()
        tmp_dir = Path(os.environ["TEST_TMPDIR"]) / f"mobile-unread-{port}"
        tmp_dir.mkdir(parents=True, exist_ok=True)
        trigger_two = tmp_dir / "trigger-two"
        trigger_three = tmp_dir / "trigger-three"

        fake_claude = write_executable_script(
            tmp_dir / "fake-claude-mobile-unread.sh",
            f"""#!/bin/sh
printf '{{"session_id":"claude-mobile-1","hook_event_name":"Stop"}}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
while [ ! -f "{trigger_two}" ]; do sleep 0.05; done
printf '{{"session_id":"claude-mobile-1","hook_event_name":"UserPromptSubmit","prompt":"Turn 2"}}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
sleep 0.1
printf '{{"session_id":"claude-mobile-1","hook_event_name":"Stop"}}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
while [ ! -f "{trigger_three}" ]; do sleep 0.05; done
printf '{{"session_id":"claude-mobile-1","hook_event_name":"UserPromptSubmit","prompt":"Turn 3"}}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
sleep 0.1
printf '{{"session_id":"claude-mobile-1","hook_event_name":"Stop"}}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
sleep 30
""",
        )

        process = start_bridge(
            port,
            extra_environment={"HOME": str(tmp_dir), "MOE_CLAUDE_COMMAND": fake_claude},
        )
        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            client.read_parent_status_until({"trayKey": "anonymous:1"})

            unread_status = launch_when_prompt_ready(
                client,
                "claude",
                lambda s: any(
                    item["provider"] == "claude" and item["state"] == "unread"
                    for item in s.get("agentQueue", {}).get("sessions", [])
                ),
                "claude enters unread when mobile app is not focused on it",
            )
            claude_item = next(
                item
                for item in unread_status["agentQueue"]["sessions"]
                if item["provider"] == "claude"
            )
            claude_id = claude_item["id"]
            claude_pane = int(claude_item["paneId"])

            # Focusing a different pane on mobile does not clear unread.
            client.send_agent_action(
                {
                    "action": "mobileVisibility",
                    "visible": True,
                    "trayKey": "anonymous:2",
                    "panes": [999],
                }
            )
            # Focusing the actual conversation on mobile clears unread immediately.
            client.send_agent_action(
                {
                    "action": "mobileVisibility",
                    "visible": True,
                    "trayKey": claude_item["trayKey"],
                    "panes": [claude_pane],
                }
            )
            client.read_parent_status_where(
                lambda s: any(
                    item["id"] == claude_id and item["state"] == "idle"
                    for item in s.get("agentQueue", {}).get("sessions", [])
                ),
                "mobileVisibility on the unread pane clears unread to idle",
            )

            # While mobile remains focused on that pane, the next completion stays idle.
            trigger_two.write_text("go", encoding="utf-8")
            turn_two = client.read_parent_status_where(
                lambda s: any(
                    item["id"] == claude_id
                    and item.get("prompt") == "Turn 2"
                    and item["state"] == "idle"
                    for item in s.get("agentQueue", {}).get("sessions", [])
                ),
                "completion while mobile app is focused on pane stays idle",
            )
            self.assertEqual(turn_two["agentQueue"]["counts"]["unread"], 0)

            # Once mobile loses focus, the next completion enters unread again.
            client.send_agent_action(
                {
                    "action": "mobileVisibility",
                    "visible": False,
                    "trayKey": "",
                    "panes": [],
                }
            )
            trigger_three.write_text("go", encoding="utf-8")
            client.read_parent_status_where(
                lambda s: any(
                    item["id"] == claude_id
                    and item.get("prompt") == "Turn 3"
                    and item["state"] == "unread"
                    for item in s.get("agentQueue", {}).get("sessions", [])
                ),
                "completion after mobile loses focus enters unread",
            )
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_mobile_launch_agent_on_unused_tray_and_vanilla_shell_panes(self):
        port = free_loopback_port()
        tmp_dir = Path(os.environ["TEST_TMPDIR"]) / f"mobile-unused-tray-{port}"
        tmp_dir.mkdir(parents=True, exist_ok=True)
        marker_file = tmp_dir / "zsh-ran.txt"

        fake_claude = write_executable_script(
            tmp_dir / "fake-claude-unused-tray.sh",
            """#!/bin/sh
printf '{"session_id":"claude-unused-tray","hook_event_name":"Stop"}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
sleep 30
""",
        )

        process = start_bridge(
            port,
            extra_environment={"HOME": str(tmp_dir), "MOE_CLAUDE_COMMAND": fake_claude},
        )
        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            initial = client.read_parent_status_until({"trayKey": "anonymous:1"})
            self.assertEqual(len(initial.get("panes", [])), 1)
            self.assertEqual(initial["panes"][0]["trayKey"], "anonymous:1")

            # Launch an agent directly onto unused tray anonymous:3 without opening it first.
            client.send_agent_action(
                {
                    "action": "launch",
                    "provider": "claude",
                    "targetTrayKey": "anonymous:3",
                }
            )
            launched = client.read_parent_status_where(
                lambda s: any(
                    item["provider"] == "claude"
                    and item["trayKey"] == "anonymous:3"
                    and item["state"] == "unread"
                    for item in s.get("agentQueue", {}).get("sessions", [])
                ),
                "claude launches on previously unused anonymous:3 tray",
            )
            self.assertTrue(
                any(
                    p["trayKey"] == "anonymous:3" and p.get("agentSessionId")
                    for p in launched.get("panes", [])
                )
            )

            # Start a vanilla zsh pane on unused tray anonymous:4 with an initial command.
            client.send_agent_action(
                {
                    "action": "launchShell",
                    "targetTrayKey": "anonymous:4",
                    "initialPrompt": f"printf ok > {marker_file}",
                }
            )
            with_shell = client.read_parent_status_where(
                lambda s: any(
                    p["trayKey"] == "anonymous:4" and not p.get("agentSessionId")
                    for p in s.get("panes", [])
                ),
                "launchShell opens unused tray anonymous:4 as vanilla zsh",
            )
            deadline = time.monotonic() + 5.0
            while not marker_file.exists() and time.monotonic() < deadline:
                time.sleep(0.05)
            self.assertTrue(marker_file.exists(), "launchShell initial command ran")
            self.assertEqual(marker_file.read_text(encoding="utf-8"), "ok")
            tray4_panes = [
                p for p in with_shell["panes"] if p["trayKey"] == "anonymous:4"
            ]
            self.assertEqual(len(tray4_panes), 1)

            # Starting another vanilla zsh pane on already-live anonymous:4 splits to a second pane.
            client.send_agent_action(
                {"action": "launchShell", "targetTrayKey": "anonymous:4"}
            )
            split_shell = client.read_parent_status_where(
                lambda s: len(
                    [p for p in s.get("panes", []) if p["trayKey"] == "anonymous:4"]
                )
                == 2,
                "second launchShell on live tray creates a second vanilla zsh pane",
            )

            # All live panes across trays 1, 3, and 4 are visible, and focusPane jumps back to tray 1.
            tray_keys = {p["trayKey"] for p in split_shell["panes"]}
            self.assertTrue({"anonymous:1", "anonymous:3", "anonymous:4"} <= tray_keys)
            tray1_pane = next(
                p for p in split_shell["panes"] if p["trayKey"] == "anonymous:1"
            )
            client.send_agent_action(
                {
                    "action": "focusPane",
                    "trayKey": "anonymous:1",
                    "panes": [int(tray1_pane["paneId"])],
                }
            )
            focused_back = client.read_parent_status_where(
                lambda s: s.get("trayKey") == "anonymous:1"
                and any(
                    p["trayKey"] == "anonymous:1" and p["focused"] is True
                    for p in s.get("panes", [])
                ),
                "focusPane switches focus back to desktop pane on anonymous:1",
            )
            self.assertEqual(focused_back["trayKey"], "anonymous:1")
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_mobile_tray_create_delete_clear_and_launch_agent_in_new_tray(self):
        port = free_loopback_port()
        tmp_dir = Path(os.environ["TEST_TMPDIR"]) / f"mobile-trays-{port}"
        tmp_dir.mkdir(parents=True, exist_ok=True)

        repository = tmp_dir / "repo"
        main_worktree = repository / "main"
        (repository / ".bare").mkdir(parents=True)
        (repository / ".git").write_text("gitdir: ./.bare\n", encoding="utf-8")
        main_worktree.mkdir()
        (main_worktree / ".git").touch()
        repository = repository.resolve()
        main_worktree = main_worktree.resolve()
        standalone_worktree = repository / "feat-mobile-standalone"
        agent_worktree = repository / "feat-mobile-agent"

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
            initial_porcelain + f"worktree {standalone_worktree}\n"
            "HEAD 333\n"
            "branch refs/heads/feat/mobile-standalone\n\n"
            f"worktree {agent_worktree}\n"
            "HEAD 444\n"
            "branch refs/heads/feat/mobile-agent\n\n"
        )

        prompt_log = tmp_dir / "claude-args.log"
        fake_claude = write_executable_script(
            tmp_dir / "fake-claude-new-tray.sh",
            f"""#!/bin/sh
printf '%s\\n' "$*" >> "{prompt_log}"
printf '{{"session_id":"claude-new-tray-1","hook_event_name":"Stop","prompt":"Build tray flow"}}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
sleep 30
""",
        )

        process = start_bridge(
            port,
            cwd=main_worktree,
            extra_environment={
                "HOME": str(tmp_dir),
                "MOE_CLAUDE_COMMAND": fake_claude,
                "MOE_GIT_EXECUTABLE": runfile_path("test/fixtures/fake_git"),
                "MOE_FAKE_GIT_WORKTREE_LIST": runtime_porcelain,
            },
        )
        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            initial = client.read_parent_status_until({"trayKey": "anonymous:1"})
            self.assertIn(str(repository), initial.get("repositories", []))
            main_tray = next(
                (
                    t
                    for t in initial.get("trays", [])
                    if t["key"] == f"worktree:{main_worktree}"
                ),
                None,
            )
            self.assertIsNotNone(main_tray)
            self.assertTrue(main_tray.get("protected"))

            # 1. Standalone createTray creates a new worktree tray and opens it.
            client.send_agent_action(
                {
                    "action": "createTray",
                    "repositoryRoot": str(repository),
                    "branch": "feat/mobile-standalone",
                }
            )
            standalone_key = f"worktree:{standalone_worktree}"
            created_standalone = client.read_parent_status_where(
                lambda s: s.get("trayKey") == standalone_key
                and s.get("trayOperation") is None
                and any(
                    t["key"] == standalone_key and t["live"] is True
                    for t in s.get("trays", [])
                ),
                "standalone createTray creates and opens worktree tray",
            )
            self.assertTrue(standalone_worktree.is_dir())
            standalone_panes = [
                p
                for p in created_standalone.get("panes", [])
                if p["trayKey"] == standalone_key
            ]
            self.assertEqual(len(standalone_panes), 1)

            # 2. openTray opens an idle anonymous tray and does not split when already live.
            client.send_agent_action({"action": "openTray", "trayKey": "anonymous:2"})
            opened_anon2 = client.read_parent_status_where(
                lambda s: s.get("trayKey") == "anonymous:2"
                and any(p["trayKey"] == "anonymous:2" for p in s.get("panes", [])),
                "openTray opens idle anonymous:2 tray",
            )
            self.assertEqual(
                len(
                    [p for p in opened_anon2["panes"] if p["trayKey"] == "anonymous:2"]
                ),
                1,
            )
            client.send_agent_action({"action": "openTray", "trayKey": "anonymous:2"})
            reopened_anon2 = client.read_parent_status_where(
                lambda s: s.get("trayKey") == "anonymous:2",
                "openTray on live tray keeps single pane",
            )
            self.assertEqual(
                len(
                    [
                        p
                        for p in reopened_anon2["panes"]
                        if p["trayKey"] == "anonymous:2"
                    ]
                ),
                1,
            )

            # 3. clearTray destroys live session for anonymous:2 while leaving it idle.
            client.send_agent_action({"action": "clearTray", "trayKey": "anonymous:2"})
            cleared_anon2 = client.read_parent_status_where(
                lambda s: not any(
                    p["trayKey"] == "anonymous:2" for p in s.get("panes", [])
                )
                and any(
                    t["key"] == "anonymous:2" and t["live"] is False
                    for t in s.get("trays", [])
                ),
                "clearTray closes anonymous:2 session",
            )
            self.assertEqual(cleared_anon2["trayKey"], "anonymous:1")

            # 4. createTray with provider + initialPrompt creates a new worktree and starts agent.
            client.send_agent_action(
                {
                    "action": "createTray",
                    "repositoryRoot": str(repository),
                    "branch": "feat/mobile-agent",
                    "provider": "claude",
                    "initialPrompt": "Build tray flow",
                }
            )
            agent_key = f"worktree:{agent_worktree}"
            launched_in_new_tray = client.read_parent_status_where(
                lambda s: s.get("trayOperation") is None
                and any(
                    item["provider"] == "claude"
                    and item["trayKey"] == agent_key
                    and item["state"] == "unread"
                    for item in s.get("agentQueue", {}).get("sessions", [])
                ),
                "createTray with provider launches Claude inside newly created worktree tray",
            )
            self.assertTrue(agent_worktree.is_dir())
            self.assertEqual(launched_in_new_tray["trayKey"], agent_key)
            self.assertTrue(prompt_log.exists())
            self.assertIn("Build tray flow", prompt_log.read_text(encoding="utf-8"))

            # 5. removeTray deletes the worktree from disk, removes it from trays, and archives agent.
            client.send_agent_action({"action": "removeTray", "trayKey": agent_key})
            removed = client.read_parent_status_where(
                lambda s: not any(t["key"] == agent_key for t in s.get("trays", []))
                and not any(
                    item["trayKey"] == agent_key
                    for item in s.get("agentQueue", {}).get("sessions", [])
                ),
                "removeTray deletes worktree tray and archives its agent",
            )
            self.assertFalse(agent_worktree.exists())
            self.assertEqual(removed["trayKey"], "anonymous:1")

            # 6. removeTray rejects anonymous trays and protected worktrees safely.
            client.send_agent_action({"action": "removeTray", "trayKey": "anonymous:1"})
            client.read_parent_status_where(
                lambda s: s.get("agentQueue", {}).get("notice")
                == "Only worktree trays can be deleted; use Clear for anonymous trays",
                "removeTray rejects anonymous tray",
            )

            client.send_agent_action(
                {"action": "removeTray", "trayKey": f"worktree:{main_worktree}"}
            )
            client.read_parent_status_where(
                lambda s: s.get("agentQueue", {}).get("notice")
                == "Remove blocked: this worktree runs my-opiniated-editor",
                "removeTray blocks protected worktree",
            )
            self.assertTrue(main_worktree.is_dir())
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)


if __name__ == "__main__":
    unittest.main()
