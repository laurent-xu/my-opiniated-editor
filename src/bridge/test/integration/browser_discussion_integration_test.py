import fcntl
import os
from pathlib import Path
import shlex
import shutil
import signal
import socket
import stat
import subprocess
import sys
import tempfile
import threading
import time
import unittest

sys.path.append(os.path.dirname(__file__))

from bridge_test_support import (
    WebSocketClient,
    bridge_state_directory,
    free_loopback_port,
    runfile_path,
    start_bridge,
    stop_bridge,
    wait_for_health,
)
from websocket_client import shell_marker_command


def write_executable_script(path: Path, content: str) -> str:
    path.write_text(content, encoding="utf-8")
    path.chmod(path.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
    return str(path)


class LocalEventSocketServer:
    """Minimal AF_UNIX listener mimicking parent's MOE_AGENT_EVENT_SOCKET in standalone tests."""

    def __init__(self) -> None:
        self._dir = Path(tempfile.mkdtemp(prefix="moe-ev-", dir="/tmp"))
        self.socket_path = self._dir / "e.sock"
        self.received_lines: list[str] = []
        self._stop = threading.Event()
        self._sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self._sock.bind(str(self.socket_path))
        self._sock.listen(16)
        self._sock.settimeout(0.05)
        self._thread = threading.Thread(target=self._serve, daemon=True)
        self._thread.start()

    def _serve(self) -> None:
        while not self._stop.is_set():
            try:
                conn, _ = self._sock.accept()
            except TimeoutError:
                continue
            except OSError:
                break
            with conn:
                conn.settimeout(0.5)
                chunks: list[bytes] = []
                while True:
                    try:
                        data = conn.recv(4096)
                    except OSError:
                        break
                    if not data:
                        break
                    chunks.append(data)
                if chunks:
                    self.received_lines.append(
                        b"".join(chunks).decode("utf-8", errors="replace")
                    )

    def env_for(
        self,
        parent_bin: str,
        provider: str = "codex",
        launch_id: str = "agent-test-1",
    ) -> dict[str, str]:
        return {
            "MOE_AGENT_HOOK_FORWARDER": parent_bin,
            "MOE_AGENT_EVENT_SOCKET": str(self.socket_path),
            "MOE_AGENT_PROVIDER": provider,
            "MOE_AGENT_LAUNCH_ID": launch_id,
        }

    def close(self) -> None:
        self._stop.set()
        try:
            self._sock.close()
        except OSError:
            pass
        self._thread.join(timeout=2.0)
        shutil.rmtree(self._dir, ignore_errors=True)

    def __enter__(self) -> "LocalEventSocketServer":
        return self

    def __exit__(self, *_exc) -> None:
        self.close()


def wait_for_file(path: Path, timeout_seconds: float = 10.0) -> str:
    deadline = time.monotonic() + timeout_seconds
    while time.monotonic() < deadline:
        if path.exists():
            text = path.read_text(encoding="utf-8")
            if text.strip():
                return text
        time.sleep(0.03)
    raise AssertionError(f"timed out waiting for non-empty file {path}")


def wait_for_process_exit(pid: int, timeout_seconds: float = 3.0) -> None:
    deadline = time.monotonic() + timeout_seconds
    while time.monotonic() < deadline:
        try:
            os.kill(pid, 0)
        except ProcessLookupError:
            return
        except PermissionError:
            return
        time.sleep(0.05)
    raise AssertionError(f"process {pid} is still alive after {timeout_seconds}s")


def start_claimed_handoff(
    client: WebSocketClient,
    base_payload: dict,
    verified_dir: Path,
    timeout_seconds: float = 10.0,
) -> str:
    """Send a held handoff, retrying if the shell hasn't emitted its precmd prompt yet."""
    deadline = time.monotonic() + timeout_seconds
    base_req_id = str(base_payload["requestId"])
    attempt = 0
    while time.monotonic() < deadline:
        attempt += 1
        req_id = base_req_id if attempt == 1 else f"{base_req_id}-try-{attempt}"
        payload = dict(base_payload)
        payload["requestId"] = req_id
        client.send_discussion_action(payload)
        attempt_deadline = min(deadline, time.monotonic() + 2.5)
        retry_needed = False
        while time.monotonic() < attempt_deadline:
            if verified_dir.exists() and list(verified_dir.glob("*.claimed")):
                return req_id
            try:
                evt = client.read_ui_event_where(
                    lambda e, rid=req_id: e.get("event") == "discussionHandoffResult"
                    and e.get("requestId") == rid,
                    "check transient prompt-not-ready rejection",
                    timeout_seconds=0.05,
                )
            except AssertionError:
                continue
            if evt.get("error") == "Pane is busy or shell prompt is not ready":
                retry_needed = True
                break
            raise AssertionError(f"held handoff failed before claiming ticket: {evt!r}")
        if retry_needed:
            time.sleep(0.1)
            continue
    raise AssertionError(
        f"timed out waiting for live *.claimed launch ticket ({base_req_id})"
    )


def launch_codex_when_prompt_ready(
    client: WebSocketClient,
    predicate,
    description: str,
    timeout_seconds: float = 14.0,
) -> dict:
    """Launch Codex, retrying cleanly if the shell precmd prompt isn't ready yet."""
    deadline = time.monotonic() + timeout_seconds
    while time.monotonic() < deadline:
        client.send_agent_action({"action": "launch", "provider": "codex"})
        status = client.read_parent_status_where(
            lambda s: predicate(s)
            or s.get("agentQueue", {}).get("notice")
            == "Pane is busy or shell prompt is not ready"
            or (
                s.get("agentQueue", {}).get("notice") is None
                and any(
                    r.get("kind") != "discussion" and r.get("provider") == "codex"
                    for r in s.get("agentQueue", {}).get("sessions", [])
                )
            ),
            f"{description} or transient prompt-not-ready",
            timeout_seconds=min(4.0, max(0.5, deadline - time.monotonic())),
        )
        if predicate(status):
            return status
        if (
            status.get("agentQueue", {}).get("notice")
            == "Pane is busy or shell prompt is not ready"
        ):
            time.sleep(0.15)
            continue
        return client.read_parent_status_where(
            predicate,
            description,
            timeout_seconds=max(0.5, deadline - time.monotonic()),
        )
    raise AssertionError(f"timed out waiting for {description}")


class BrowserDiscussionIntegrationTest(unittest.TestCase):
    def test_external_nongit_discussion_nonblocking_stances_nudge_reconnect_queue_and_handoff(
        self,
    ):
        port = free_loopback_port()
        tmp_dir = Path(os.environ["TEST_TMPDIR"]) / f"discussion-e2e-{port}"
        home_dir = tmp_dir / "fake-home"
        external_project = tmp_dir / "external-nongit-project"
        home_dir.mkdir(parents=True, exist_ok=True)
        external_project.mkdir(parents=True, exist_ok=True)
        (external_project / "README.txt").write_text(
            "non-git project\n", encoding="utf-8"
        )
        home_dir = home_dir.resolve()
        external_project = external_project.resolve()

        agy_count_file = tmp_dir / "agy-count.txt"
        codex_count_file = tmp_dir / "codex-count.txt"
        agy_pwd_log = tmp_dir / "agy-pwd.log"
        codex_pwd_log = tmp_dir / "codex-pwd.log"
        handoff_log = tmp_dir / "codex-handoff.log"
        handoff_prompt_file = tmp_dir / "codex-handoff-prompt.bin"
        agy_turn1_started = tmp_dir / "agy-turn1.started"
        agy_turn1_release = tmp_dir / "agy-turn1.release"

        fake_agy = write_executable_script(
            tmp_dir / "fake-agy.sh",
            f"""#!/bin/sh
count=0
if [ -f "{agy_count_file}" ]; then
  count=$(cat "{agy_count_file}")
fi
count=$((count + 1))
printf '%s' "$count" > "{agy_count_file}"
printf '%s\\n' "$(pwd)" >> "{agy_pwd_log}"
if [ "$count" -eq 1 ]; then
  printf '%s\\n' "$$" > "{agy_turn1_started}"
  while [ ! -f "{agy_turn1_release}" ]; do
    sleep 0.02
  done
  printf '%s\\n' '{{"event":"result","result":{{"conversation_id":"agy-conv-1","status":"SUCCESS","response":"Initial proposal from Agy.\\n```json\\n{{\\"verdict\\":\\"PROPOSAL\\",\\"brief\\":\\"Build a lightweight external service using SQLite storage.\\",\\"working_assumptions\\":[\\"Runs in a non-Git workspace\\"],\\"refs\\":[\\"README.txt\\"],\\"deferred_user_decisions\\":[{{\\"id\\":\\"u1\\",\\"question\\":\\"Choose storage engine?\\",\\"options\\":[\\"SQLite\\",\\"JSONL\\"],\\"recommendation\\":\\"SQLite\\"}}],\\"points\\":[{{\\"point_id\\":\\"p1\\",\\"revision\\":1,\\"title\\":\\"Service boundary\\",\\"recommendation\\":\\"Single process HTTP service\\"}},{{\\"point_id\\":\\"p2\\",\\"revision\\":1,\\"title\\":\\"Storage engine\\",\\"recommendation\\":\\"Use SQLite\\"}}],\\"point_stances\\":[{{\\"point_id\\":\\"p1\\",\\"revision\\":1,\\"stance\\":\\"support\\",\\"rationale\\":\\"Simple operational model\\"}},{{\\"point_id\\":\\"p2\\",\\"revision\\":1,\\"stance\\":\\"support\\",\\"rationale\\":\\"Transactional queries\\"}}]}}\\n```"}}}}'
elif [ "$count" -le 2 ]; then
  printf '%s\\n' '{{"event":"result","result":{{"conversation_id":"agy-conv-1","status":"SUCCESS","response":"Maintaining SQLite proposal.\\n```json\\n{{\\"verdict\\":\\"PROPOSAL\\",\\"brief\\":\\"Build a lightweight external service using SQLite storage.\\",\\"points\\":[{{\\"point_id\\":\\"p1\\",\\"revision\\":1,\\"title\\":\\"Service boundary\\",\\"recommendation\\":\\"Single process HTTP service\\"}},{{\\"point_id\\":\\"p2\\",\\"revision\\":1,\\"title\\":\\"Storage engine\\",\\"recommendation\\":\\"Use SQLite\\"}}],\\"point_stances\\":[{{\\"point_id\\":\\"p1\\",\\"revision\\":1,\\"stance\\":\\"support\\",\\"rationale\\":\\"Agreed on single process\\"}},{{\\"point_id\\":\\"p2\\",\\"revision\\":1,\\"stance\\":\\"support\\",\\"rationale\\":\\"SQLite fits queries\\"}}]}}\\n```"}}}}'
else
  printf '%s\\n' '{{"event":"result","result":{{"conversation_id":"agy-conv-1","status":"SUCCESS","response":"Incorporating user SQLite decision.\\n```json\\n{{\\"verdict\\":\\"PROPOSAL\\",\\"brief\\":\\"Final agreed SQLite service brief for external project.\\",\\"points\\":[{{\\"point_id\\":\\"p1\\",\\"revision\\":1,\\"title\\":\\"Service boundary\\",\\"recommendation\\":\\"Single process HTTP service\\"}},{{\\"point_id\\":\\"p2\\",\\"revision\\":1,\\"title\\":\\"Storage engine\\",\\"recommendation\\":\\"Use SQLite\\"}}],\\"point_stances\\":[{{\\"point_id\\":\\"p1\\",\\"revision\\":1,\\"stance\\":\\"support\\",\\"rationale\\":\\"Verified single process\\"}},{{\\"point_id\\":\\"p2\\",\\"revision\\":1,\\"stance\\":\\"support\\",\\"rationale\\":\\"User confirmed SQLite\\"}}],\\"trail\\":[{{\\"title\\":\\"Storage engine choice\\",\\"attribution\\":\\"Agy -> Codex -> User\\",\\"summary\\":\\"Codex pushed for JSONL; user confirmed SQLite\\",\\"source_turns\\":[1,2,5]}}]}}\\n```"}}}}'
fi
""",
        )

        fake_codex = write_executable_script(
            tmp_dir / "fake-codex.sh",
            f"""#!/bin/sh
if [ "$1" = "exec" ]; then
  out=''
  while [ $# -gt 0 ]; do
    if [ "$1" = "-o" ] && [ $# -ge 2 ]; then
      out="$2"
      shift 2
      continue
    fi
    shift
  done
  count=0
  if [ -f "{codex_count_file}" ]; then
    count=$(cat "{codex_count_file}")
  fi
  count=$((count + 1))
  printf '%s' "$count" > "{codex_count_file}"
  printf '%s\\n' "$(pwd)" >> "{codex_pwd_log}"
  if [ "$count" -le 2 ]; then
    cat <<'EOF' > "$out"
Codex supports p1 but dissents on p2 in favor of JSONL.
```json
{{"verdict":"PUSHBACK","disputed_decision":"Storage engine","evidence":"JSONL has zero schema migrations","resolution_condition":"User chooses SQLite or JSONL","point_stances":[{{"point_id":"p1","revision":1,"stance":"support","rationale":"Single process is clean"}},{{"point_id":"p2","revision":1,"stance":"dissent","rationale":"JSONL avoids schema overhead","alternative":"JSONL"}}],"trail":[{{"title":"Storage engine debate","attribution":"Agy -> Codex","summary":"Agy proposed SQLite; Codex suggested JSONL","source_turns":[1,2]}}]}}
```
EOF
  else
    cat <<'EOF' > "$out"
Codex agrees with user-confirmed SQLite plan.
```json
{{"verdict":"AGREED","point_stances":[{{"point_id":"p1","revision":1,"stance":"support","rationale":"Agreed on single process"}},{{"point_id":"p2","revision":1,"stance":"support","rationale":"Agreed after user confirmed SQLite"}}],"trail":[{{"title":"Storage engine choice","attribution":"Agy -> Codex -> User","summary":"Codex accepted SQLite after user nudge","source_turns":[1,2,6]}}]}}
```
EOF
  fi
  printf '%s\\n' '{{"type":"turn.completed"}}'
  exit 0
fi

# Interactive handoff mode: record exact last argument (approved prompt) verbatim.
last_arg=""
for a in "$@"; do
  last_arg="$a"
done
printf '%s' "$last_arg" > "{handoff_prompt_file}"
{{
  printf 'PWD=%s\\n' "$(pwd)"
  printf 'ARGS=%s\\n' "$*"
  printf 'SPAWNED_BY=%s\\n' "$MOE_AGENT_SPAWNED_BY"
}} > "{handoff_log}"
printf '{{"session_id":"codex-handoff-1","hook_event_name":"Stop","prompt":"Implemented SQLite handoff"}}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
exec sleep 30
""",
        )

        process = start_bridge(
            port,
            cwd=home_dir,
            extra_environment={
                "HOME": str(home_dir),
                "MOE_AGY_COMMAND": fake_agy,
                "MOE_CODEX_COMMAND": fake_codex,
            },
        )
        client = None
        client2 = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            client.read_parent_status_until({"trayKey": "anonymous:1"})

            # 1. Move anonymous:1 shell into external non-Git directory and confirm live cwd tracking.
            client.send_pane_input(
                "anonymous:1",
                1,
                f"cd '{external_project}' && ".encode()
                + shell_marker_command("__EXT_CD_OK__"),
            )
            client.read_pane_output_until("__EXT_CD_OK__", timeout_seconds=8.0)

            client.send_agent_action({"action": "toggleSidePane"})
            client.send_agent_action({"action": "toggleSidePane"})
            cwd_status = client.read_parent_status_where(
                lambda s: s.get("agentQueue", {}).get("activeWorkspacePath")
                == str(external_project),
                "activeWorkspacePath tracks live anonymous tray cwd",
                timeout_seconds=8.0,
            )
            self.assertFalse(cwd_status["agentQueue"]["activeWorkspaceIsGit"])

            # 2. Start discussion without explicit workspacePath so it freezes live external cwd.
            client.send_discussion_action(
                {
                    "action": "create",
                    "mode": "iterative",
                    "topic": "Design external non-Git service",
                    "participants": ["antigravity", "codex"],
                }
            )

            # Barrier-gated nonblocking proof: wait until Turn 1 is actively executing, then
            # verify BOTH PTY echo AND a live nudge are processed while Turn 1 is still blocked!
            wait_for_file(agy_turn1_started, timeout_seconds=8.0)
            client.send_pane_input(
                "anonymous:1",
                1,
                shell_marker_command("__PTY_NONBLOCKING_OK__"),
            )
            client.read_pane_output_until("__PTY_NONBLOCKING_OK__", timeout_seconds=4.0)

            client.send_discussion_action(
                {
                    "action": "nudge",
                    "discussionId": "disc-1",
                    "message": "Keep runtime dependencies minimal",
                    "answeredDecisionIds": [],
                }
            )
            while_working_detail = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {}).get("id") == "disc-1"
                and any(
                    n.get("message") == "Keep runtime dependencies minimal"
                    for n in e.get("discussion", {}).get("nudges", [])
                ),
                "live nudge accepted while Turn 1 is blocked behind barrier",
                timeout_seconds=6.0,
            )["discussion"]
            self.assertEqual(while_working_detail["state"], "working")
            self.assertFalse(while_working_detail["handoffEligible"])
            self.assertFalse(while_working_detail["nudges"][0]["addressed"])

            # Release Turn 1 barrier only after proving PTY + nudge responsiveness!
            agy_turn1_release.write_text("go\n", encoding="utf-8")

            # 3. Wait for Burst 1 (4 turns with stagnation guard) to settle with Controversial p2, Agreed p1, and u1 decision.
            burst1_status = client.read_parent_status_where(
                lambda s: any(
                    row.get("kind") == "discussion"
                    and row.get("id") == "disc-1"
                    and row.get("state") == "action"
                    and row.get("turnCount") == 4
                    for row in s.get("agentQueue", {}).get("sessions", [])
                ),
                "burst 1 settled in action state after 4 turns",
                timeout_seconds=15.0,
            )
            disc_row = next(
                row
                for row in burst1_status["agentQueue"]["sessions"]
                if row.get("id") == "disc-1"
            )
            self.assertEqual(disc_row["workspacePath"], str(external_project))
            self.assertFalse(disc_row["isGitRepository"])
            self.assertEqual(disc_row["openDecisionCount"], 1)
            self.assertNotIn("paneId", disc_row)

            client.send_discussion_action(
                {"action": "refreshDetail", "discussionId": "disc-1"}
            )
            detail1_event = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {}).get("id") == "disc-1"
                and e.get("discussion", {}).get("turnCount") == 4,
                "burst 1 discussionDetail with 4 turns",
                timeout_seconds=8.0,
            )
            detail1 = detail1_event["discussion"]
            self.assertEqual(detail1["workspacePath"], str(external_project))
            self.assertFalse(detail1["isGitRepository"])
            self.assertEqual(detail1["state"], "action")
            self.assertFalse(detail1["handoffEligible"])
            self.assertEqual(len(detail1["points"]), 2)
            # Controversial (Red) MUST be ordered before Agreed (Green) with explicit labels.
            self.assertEqual(detail1["points"][0]["pointId"], "p2")
            self.assertEqual(detail1["points"][0]["consensus"], "controversial")
            self.assertEqual(detail1["points"][0]["consensusLabel"], "Controversial")
            self.assertEqual(detail1["points"][1]["pointId"], "p1")
            self.assertEqual(detail1["points"][1]["consensus"], "agreed")
            self.assertEqual(detail1["points"][1]["consensusLabel"], "Agreed")
            self.assertEqual(len(detail1["batchedUserDecisions"]), 1)
            self.assertEqual(detail1["batchedUserDecisions"][0]["id"], "u1")
            self.assertEqual(len(detail1["curatedTrail"]), 1)
            self.assertEqual(detail1["curatedTrail"][0]["sourceTurns"], [1, 2])

            # 4. Nudge with explicit answeredDecisionIds=["u1"] -> Burst 2 converges to Verified!
            client.send_discussion_action(
                {
                    "action": "nudge",
                    "discussionId": "disc-1",
                    "message": "Use SQLite for the external service",
                    "answeredDecisionIds": ["u1"],
                }
            )
            burst2_status = client.read_parent_status_where(
                lambda s: any(
                    row.get("kind") == "discussion"
                    and row.get("id") == "disc-1"
                    and row.get("state") == "unread"
                    and row.get("resolutionStatus") == "verified"
                    and row.get("turnCount") == 6
                    for row in s.get("agentQueue", {}).get("sessions", [])
                ),
                "burst 2 converged to verified unread after nudge",
                timeout_seconds=15.0,
            )
            disc_row2 = next(
                row
                for row in burst2_status["agentQueue"]["sessions"]
                if row.get("id") == "disc-1"
            )
            summary_rev = int(disc_row2["summaryRevision"])
            self.assertEqual(disc_row2["resolutionLabel"], "Verified")
            self.assertEqual(disc_row2["openDecisionCount"], 0)

            # Verify both providers executed inside the frozen external non-Git directory.
            agy_pwds = agy_pwd_log.read_text(encoding="utf-8").strip().splitlines()
            codex_pwds = codex_pwd_log.read_text(encoding="utf-8").strip().splitlines()
            self.assertTrue(agy_pwds)
            self.assertTrue(codex_pwds)
            self.assertTrue(all(p == str(external_project) for p in agy_pwds), agy_pwds)
            self.assertTrue(
                all(p == str(external_project) for p in codex_pwds), codex_pwds
            )

            # 5. Versioned markSeen: stale summaryRevision ignored, exact summaryRevision marks idle.
            client.send_discussion_action(
                {
                    "action": "markSeen",
                    "discussionId": "disc-1",
                    "summaryRevision": summary_rev - 1,
                }
            )
            client.send_discussion_action(
                {"action": "refreshDetail", "discussionId": "disc-1"}
            )
            after_stale = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {}).get("id") == "disc-1"
                and e.get("discussion", {}).get("turnCount") == 6,
                "discussionDetail after stale markSeen",
                timeout_seconds=8.0,
            )["discussion"]
            self.assertEqual(after_stale["state"], "unread")
            self.assertTrue(after_stale["handoffEligible"])

            client.send_discussion_action(
                {
                    "action": "markSeen",
                    "discussionId": "disc-1",
                    "summaryRevision": summary_rev,
                }
            )
            client.read_parent_status_where(
                lambda s: any(
                    row.get("id") == "disc-1" and row.get("state") == "idle"
                    for row in s.get("agentQueue", {}).get("sessions", [])
                ),
                "exact markSeen transitions discussion to idle",
                timeout_seconds=8.0,
            )

            # 6. True disconnect + reconnect sync + correlated bounded transcript pagination.
            client.close()
            client = None
            time.sleep(0.1)

            client2 = WebSocketClient(port)
            reconnect_status = client2.read_parent_status_where(
                lambda s: s.get("agentQueue", {}).get("openDiscussionId") == "disc-1",
                "reconnecting client observes openDiscussionId in parent status",
                timeout_seconds=8.0,
            )
            self.assertEqual(
                reconnect_status["agentQueue"]["openDiscussionId"], "disc-1"
            )
            synced_detail = client2.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {}).get("id") == "disc-1",
                "reconnecting client receives open discussionDetail automatically",
                timeout_seconds=8.0,
            )["discussion"]
            self.assertEqual(synced_detail["resolutionStatus"], "verified")
            self.assertEqual(
                synced_detail["currentBrief"],
                "Final agreed SQLite service brief for external project.",
            )
            self.assertEqual(len(synced_detail["batchedUserDecisions"]), 0)
            self.assertTrue(
                all(p["consensus"] == "agreed" for p in synced_detail["points"])
            )

            client2.send_discussion_action(
                {
                    "action": "loadTranscript",
                    "discussionId": "disc-1",
                    "fromIndex": 0,
                    "maxTurns": 3,
                    "requestId": "req-page-1",
                }
            )
            page1 = client2.read_ui_event_where(
                lambda e: e.get("event") == "discussionTranscriptPage"
                and e.get("discussionId") == "disc-1"
                and e.get("requestId") == "req-page-1",
                "first correlated transcript page",
                timeout_seconds=8.0,
            )
            self.assertEqual(page1["totalTurns"], 6)
            self.assertEqual(len(page1["turns"]), 3)
            self.assertEqual(page1["nextIndex"], 3)
            self.assertTrue(page1["hasMore"])

            client2.send_discussion_action(
                {
                    "action": "loadTranscript",
                    "discussionId": "disc-1",
                    "fromIndex": 3,
                    "maxTurns": 10,
                    "requestId": "req-page-2",
                }
            )
            page2 = client2.read_ui_event_where(
                lambda e: e.get("event") == "discussionTranscriptPage"
                and e.get("discussionId") == "disc-1"
                and e.get("requestId") == "req-page-2",
                "second correlated transcript page",
                timeout_seconds=8.0,
            )
            self.assertEqual(len(page2["turns"]), 3)
            self.assertFalse(page2.get("hasMore", False))

            # 7. Move pane 1 back to HOME before handoff to prove handoff uses frozen workspace!
            client2.send_pane_input(
                "anonymous:1",
                1,
                f"cd '{home_dir}' && ".encode()
                + shell_marker_command("__HOME_CD_OK__"),
            )
            client2.read_pane_output_until("__HOME_CD_OK__", timeout_seconds=8.0)

            # Stale summaryRevision handoff MUST be rejected cleanly!
            client2.send_discussion_action(
                {
                    "action": "handoff",
                    "discussionId": "disc-1",
                    "summaryRevision": summary_rev - 1,
                    "provider": "codex",
                    "prompt": "STALE HANDOFF SHOULD NOT LAUNCH",
                }
            )
            client2.read_parent_status_where(
                lambda s: "refresh preview"
                in (s.get("agentQueue", {}).get("notice") or "").lower(),
                "stale summaryRevision handoff rejected with clear notice",
                timeout_seconds=6.0,
            )
            self.assertFalse(handoff_log.exists())

            # Valid handoff preserves exact multiline prompt with trailing newlines verbatim!
            # Wait for the shell prompt after the preceding cd command to finish _moe_prompt_ready.
            custom_prompt = "CUSTOM HANDOFF PROMPT:\nimplement SQLite store\n\n"
            handoff_res = None
            for attempt in range(1, 21):
                req_id = f"req-e2e-handoff-{attempt}"
                client2.send_discussion_action(
                    {
                        "action": "handoff",
                        "discussionId": "disc-1",
                        "summaryRevision": summary_rev,
                        "provider": "codex",
                        "prompt": custom_prompt,
                        "requestId": req_id,
                    }
                )
                interleaved_handoff_statuses: list[dict] = []
                handoff_res = client2.read_ui_event_where(
                    lambda e, rid=req_id: e.get("event") == "discussionHandoffResult"
                    and e.get("requestId") == rid,
                    "e2e handoff result",
                    timeout_seconds=10.0,
                    captured_statuses=interleaved_handoff_statuses,
                )
                if handoff_res.get("ok") is True:
                    break
                if (
                    handoff_res.get("error")
                    != "Pane is busy or shell prompt is not ready"
                ):
                    break
                time.sleep(0.1)
            self.assertIs(
                handoff_res.get("ok"),
                True,
                f"expected valid handoff to succeed, got: {handoff_res!r}",
            )
            handoff_text = wait_for_file(handoff_log, timeout_seconds=12.0)
            self.assertIn(f"PWD={external_project}", handoff_text)
            self.assertEqual(
                handoff_prompt_file.read_text(encoding="utf-8"), custom_prompt
            )

            # Discussion + bound implementer MUST be counted separately in agentQueue.counts!
            post_handoff_pred = lambda s: (
                s.get("agentQueue", {}).get("counts", {}).get("agents") == 2
                and any(
                    r.get("kind") == "discussion"
                    and r.get("id") == "disc-1"
                    and bool(r.get("boundImplementerSessionId"))
                    for r in s.get("agentQueue", {}).get("sessions", [])
                )
            )
            matched_post_handoff = [
                s for s in interleaved_handoff_statuses if post_handoff_pred(s)
            ]
            post_handoff = (
                matched_post_handoff[-1]
                if matched_post_handoff
                else client2.read_parent_status_where(
                    post_handoff_pred,
                    "discussion and bound implementer both present with separate counts",
                    timeout_seconds=10.0,
                )
            )
            disc_after = next(
                r
                for r in post_handoff["agentQueue"]["sessions"]
                if r.get("id") == "disc-1"
            )
            impl_id = disc_after["boundImplementerSessionId"]
            self.assertEqual(disc_after["boundImplementerProvider"], "codex")
            impl_row = next(
                (
                    r
                    for r in post_handoff["agentQueue"]["sessions"]
                    if r.get("kind") == "agent" and r.get("id") == impl_id
                ),
                None,
            )
            self.assertIsNotNone(impl_row)
            self.assertEqual(impl_row.get("spawnedBy"), "Discussion disc-1")

            # Accidental replacement of live implementer MUST be blocked unless confirmed!
            rev_after_handoff = int(disc_after["summaryRevision"])
            client2.send_discussion_action(
                {
                    "action": "handoff",
                    "discussionId": "disc-1",
                    "summaryRevision": rev_after_handoff,
                    "provider": "codex",
                    "prompt": "SECOND HANDOFF WITHOUT CONFIRM",
                }
            )
            client2.read_parent_status_where(
                lambda s: "live implementer"
                in (s.get("agentQueue", {}).get("notice") or "").lower(),
                "duplicate live implementer handoff blocked without allowReplaceLiveImplementer",
                timeout_seconds=6.0,
            )

            # Verify approvedHandoffPrompt is stored separately from unchanged currentBrief.
            client2.send_discussion_action(
                {"action": "refreshDetail", "discussionId": "disc-1"}
            )
            detail_handoff = client2.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {}).get("id") == "disc-1"
                and e.get("discussion", {}).get("boundImplementerSessionId") == impl_id,
                "discussionDetail reflects bound implementer and custom handoff prompt",
                timeout_seconds=8.0,
            )["discussion"]
            self.assertEqual(detail_handoff["approvedHandoffPrompt"], custom_prompt)
            self.assertTrue(detail_handoff["hasLiveImplementer"])
            self.assertEqual(
                detail_handoff["currentBrief"],
                "Final agreed SQLite service brief for external project.",
            )

            # 8. Unified P1/P2 priority across live agent and discussion + quickJump.
            client2.send_agent_action(
                {"action": "togglePriority", "sessionId": impl_id}
            )
            client2.send_discussion_action(
                {"action": "togglePriority", "discussionId": "disc-1"}
            )
            client2.send_discussion_action(
                {"action": "movePriority", "discussionId": "disc-1", "direction": "up"}
            )
            reordered = client2.read_parent_status_where(
                lambda s: any(
                    r.get("id") == "disc-1" and r.get("priorityRank") == 1
                    for r in s.get("agentQueue", {}).get("sessions", [])
                )
                and any(
                    r.get("id") == impl_id and r.get("priorityRank") == 2
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "unified priority order updated across discussion and agent",
                timeout_seconds=8.0,
            )
            self.assertEqual(reordered["agentQueue"]["counts"]["agents"], 2)

            # First quickJump acknowledges focused unread implementer pane (if unread);
            # next quickJump jumps seamlessly to the P1 discussion!
            client2.send_agent_action({"action": "quickJump"})
            client2.read_parent_status_where(
                lambda s: any(
                    r.get("id") == impl_id and r.get("state") == "idle"
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "first quickJump acknowledges focused unread implementer",
                timeout_seconds=8.0,
            )
            client2.send_agent_action({"action": "quickJump"})
            jumped = client2.read_ui_event_where(
                lambda e: e.get("event") == "openDiscussion"
                and e.get("discussionId") == "disc-1",
                "second quickJump opens discussion target",
                timeout_seconds=8.0,
            )
            self.assertEqual(jumped["discussionId"], "disc-1")

            # 9. Archive and reopen restores discussion cleanly without native provider history.
            client2.send_discussion_action(
                {"action": "archive", "discussionId": "disc-1"}
            )
            archived_status = client2.read_parent_status_where(
                lambda s: s.get("agentQueue", {}).get("archivedDiscussionsCount") == 1
                and not any(
                    r.get("id") == "disc-1"
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "discussion archived and removed from active queue",
                timeout_seconds=8.0,
            )
            self.assertEqual(archived_status["agentQueue"]["counts"]["agents"], 1)

            client2.send_discussion_action(
                {"action": "reopen", "discussionId": "disc-1"}
            )
            client2.read_parent_status_where(
                lambda s: any(
                    r.get("id") == "disc-1" and r.get("turnCount") == 6
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "archived discussion reopened with full history",
                timeout_seconds=8.0,
            )
        finally:
            if client2 is not None:
                client2.close()
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_store_overlap_quoted_workspace_multiclient_guards_and_shutdown_cleanup(
        self,
    ):
        port = free_loopback_port()
        tmp_dir = Path(os.environ["TEST_TMPDIR"]) / f"discussion-hardening-{port}"
        home_dir = tmp_dir / "home"
        quoted_project = tmp_dir / "proj 'quoted' dir"
        home_dir.mkdir(parents=True, exist_ok=True)
        quoted_project.mkdir(parents=True, exist_ok=True)
        home_dir = home_dir.resolve()
        quoted_project = quoted_project.resolve()

        provider_pids_file = tmp_dir / "provider-pids.txt"
        provider_pwd_file = tmp_dir / "provider-pwd.txt"
        barrier_release = tmp_dir / "barrier.release"

        # Fake Agy spawns a child sleep descendant and blocks on barrier so we can verify:
        # 1) quoted workspace cwd, 2) ineligible working handoff, 3) multi-client confirmArchive
        # generation safety, and 4) bridge shutdown kills BOTH provider AND descendant cleanly!
        fake_agy = write_executable_script(
            tmp_dir / "fake-agy-barrier.sh",
            f"""#!/bin/sh
printf '%s\\n' "$(pwd)" > "{provider_pwd_file}"
sleep 60 &
child_pid=$!
printf '%s %s\\n' "$$" "$child_pid" >> "{provider_pids_file}"
while [ ! -f "{barrier_release}" ]; do
  sleep 0.05
done
wait "$child_pid"
""",
        )

        process = start_bridge(
            port,
            cwd=home_dir,
            extra_environment={
                "HOME": str(home_dir),
                "MOE_AGY_COMMAND": fake_agy,
                "MOE_CODEX_COMMAND": "/bin/false",
            },
        )
        client1 = None
        client2 = None
        provider_pids: list[int] = []
        try:
            wait_for_health(port, process)
            client1 = WebSocketClient(port)
            client2 = WebSocketClient(port)
            client1.read_parent_status_until({"trayKey": "anonymous:1"})
            client2.read_parent_status_until({"trayKey": "anonymous:1"})

            # 1. C1: Store-overlapping workspace MUST fail with visible error while parent stays alive!
            overlapping_dir = Path(bridge_state_directory(port)).parent.resolve()
            client1.send_discussion_action(
                {
                    "action": "create",
                    "mode": "iterative",
                    "topic": "Should fail safely without terminating parent",
                    "workspacePath": str(overlapping_dir),
                    "participants": ["antigravity", "codex"],
                }
            )
            client1.read_parent_status_where(
                lambda s: "state directory"
                in (s.get("agentQueue", {}).get("notice") or "").lower(),
                "store-overlapping workspace rejected cleanly with notice",
                timeout_seconds=6.0,
            )
            # Parent + existing PTY must still be completely alive!
            client1.send_pane_input(
                "anonymous:1", 1, shell_marker_command("__PARENT_STILL_ALIVE__")
            )
            client1.read_pane_output_until(
                "__PARENT_STILL_ALIVE__", timeout_seconds=5.0
            )

            # 2. Start working discussion in a directory with spaces and single quotes.
            client1.send_discussion_action(
                {
                    "action": "create",
                    "mode": "iterative",
                    "topic": "Quoted workspace safety test",
                    "workspacePath": str(quoted_project),
                    "participants": ["antigravity", "codex"],
                }
            )
            pid_line = wait_for_file(provider_pids_file, timeout_seconds=8.0).strip()
            provider_pids = [int(tok) for tok in pid_line.split()]
            self.assertEqual(len(provider_pids), 2)
            self.assertEqual(
                wait_for_file(provider_pwd_file, timeout_seconds=5.0).strip(),
                str(quoted_project),
            )
            for pid in provider_pids:
                os.kill(pid, 0)

            # 3. H7: Handoff while working MUST be rejected cleanly.
            client1.send_discussion_action(
                {
                    "action": "handoff",
                    "discussionId": "disc-1",
                    "summaryRevision": 1,
                    "provider": "codex",
                    "prompt": "Should be rejected while working",
                }
            )
            client1.read_parent_status_where(
                lambda s: "active burst"
                in (s.get("agentQueue", {}).get("notice") or "").lower(),
                "handoff while working rejected with clear notice",
                timeout_seconds=6.0,
            )

            # 4. H10 + R2-H2 + R3-H8: Multi-client archive confirmation exposes topic, requires
            # exact discussionId + generation, and refuses to overwrite active pending confirmation
            # when another client requests archiving a second live working discussion (disc-2)!
            client2.send_discussion_action(
                {
                    "action": "create",
                    "mode": "iterative",
                    "topic": "Second live working discussion",
                    "workspacePath": str(quoted_project),
                    "participants": ["antigravity", "codex"],
                }
            )
            deadline = time.monotonic() + 8.0
            pid_lines: list[str] = []
            while time.monotonic() < deadline:
                if provider_pids_file.exists():
                    pid_lines = [
                        line.strip()
                        for line in provider_pids_file.read_text(
                            encoding="utf-8"
                        ).splitlines()
                        if line.strip()
                    ]
                    if len(pid_lines) >= 2:
                        break
                time.sleep(0.03)
            self.assertEqual(len(pid_lines), 2, pid_lines)
            provider_pids = [int(tok) for line in pid_lines for tok in line.split()]
            self.assertEqual(len(provider_pids), 4)

            client1.send_discussion_action(
                {"action": "archive", "discussionId": "disc-1"}
            )
            pending_status = client1.read_parent_status_where(
                lambda s: s.get("agentQueue", {}).get("pendingArchiveDiscussionId")
                == "disc-1"
                and s.get("agentQueue", {}).get("pendingArchiveDiscussionTopic")
                == "Quoted workspace safety test"
                and int(
                    s.get("agentQueue", {}).get("pendingArchiveDiscussionGeneration", 0)
                )
                >= 1,
                "working archive sets pendingArchiveDiscussionId, topic, and generation",
                timeout_seconds=6.0,
            )
            gen = int(
                pending_status["agentQueue"]["pendingArchiveDiscussionGeneration"]
            )

            # Attempting to archive second working discussion disc-2 while disc-1 is pending MUST
            # NOT overwrite pendingArchiveDiscussionId or advance generation!
            client2.send_discussion_action(
                {"action": "archive", "discussionId": "disc-2"}
            )
            contended = client2.read_parent_status_where(
                lambda s: s.get("agentQueue", {}).get("pendingArchiveDiscussionId")
                == "disc-1"
                and int(
                    s.get("agentQueue", {}).get("pendingArchiveDiscussionGeneration", 0)
                )
                == gen
                and "disc-1" in (s.get("agentQueue", {}).get("notice") or ""),
                "second working archive refused while disc-1 confirmation is pending",
                timeout_seconds=6.0,
            )
            self.assertEqual(
                contended["agentQueue"]["pendingArchiveDiscussionGeneration"], gen
            )

            # Wrong discussionId from client2 MUST be ignored!
            client2.send_discussion_action(
                {
                    "action": "confirmArchive",
                    "discussionId": "disc-99",
                    "confirmationGeneration": gen,
                    "confirmed": True,
                }
            )
            client2.read_parent_status_where(
                lambda s: s.get("agentQueue", {}).get("pendingArchiveDiscussionId")
                == "disc-1"
                and "ignored" in (s.get("agentQueue", {}).get("notice") or "").lower(),
                "wrong discussionId confirmArchive rejected",
                timeout_seconds=6.0,
            )

            # Stale generation from client2 MUST be ignored!
            client2.send_discussion_action(
                {
                    "action": "confirmArchive",
                    "discussionId": "disc-1",
                    "confirmationGeneration": gen + 42,
                    "confirmed": True,
                }
            )
            client2.read_parent_status_where(
                lambda s: s.get("agentQueue", {}).get("pendingArchiveDiscussionId")
                == "disc-1",
                "stale confirmationGeneration confirmArchive rejected",
                timeout_seconds=6.0,
            )

            # Exact target + generation cancels cleanly.
            client1.send_discussion_action(
                {
                    "action": "confirmArchive",
                    "discussionId": "disc-1",
                    "confirmationGeneration": gen,
                    "confirmed": False,
                }
            )
            client1.read_parent_status_where(
                lambda s: s.get("agentQueue", {}).get("pendingArchiveDiscussionId")
                is None,
                "matching confirmArchive(false) clears pending confirmation",
                timeout_seconds=6.0,
            )
        finally:
            if client2 is not None:
                client2.close()
            if client1 is not None:
                client1.close()
            # 5. H2: Stopping bridge MUST cleanly reap running headless provider AND descendants!
            stop_bridge(process)

        self.assertEqual(len(provider_pids), 4)
        for pid in provider_pids:
            wait_for_process_exit(pid, timeout_seconds=3.0)

    def test_frozen_workspace_resume_fidelity_and_tray_clear_archives_discussions(self):
        port = free_loopback_port()
        tmp_dir = Path(os.environ["TEST_TMPDIR"]) / f"discussion-resume-{port}"
        home_dir = tmp_dir / "home"
        external_project = tmp_dir / "external-resume-proj"
        tray2_project = tmp_dir / "tray2-proj"
        home_dir.mkdir(parents=True, exist_ok=True)
        external_project.mkdir(parents=True, exist_ok=True)
        tray2_project.mkdir(parents=True, exist_ok=True)
        home_dir = home_dir.resolve()
        external_project = external_project.resolve()
        tray2_project = tray2_project.resolve()

        codex_interactive_log = tmp_dir / "codex-interactive.log"
        fake_agy = write_executable_script(
            tmp_dir / "fake-agy-quick.sh",
            """#!/bin/sh
printf '%s\\n' '{"event":"result","result":{"conversation_id":"agy-quick-1","status":"SUCCESS","response":"Quick proposal.\\n```json\\n{\\"verdict\\":\\"PROPOSAL\\",\\"brief\\":\\"Keep service stateless.\\",\\"points\\":[{\\"point_id\\":\\"p1\\",\\"revision\\":1,\\"title\\":\\"State\\",\\"recommendation\\":\\"Stateless\\"}],\\"point_stances\\":[{\\"point_id\\":\\"p1\\",\\"revision\\":1,\\"stance\\":\\"support\\",\\"rationale\\":\\"Simple\\"}]}\\n```"}}'
""",
        )
        fake_codex = write_executable_script(
            tmp_dir / "fake-codex-resume.sh",
            f"""#!/bin/sh
if [ "$1" = "exec" ]; then
  out=''
  while [ $# -gt 0 ]; do
    if [ "$1" = "-o" ] && [ $# -ge 2 ]; then
      out="$2"
      shift 2
      continue
    fi
    shift
  done
  cat <<'EOF' > "$out"
Agreed.
```json
{{"verdict":"AGREED","point_stances":[{{"point_id":"p1","revision":1,"stance":"support","rationale":"Clean"}}]}}
```
EOF
  printf '%s\\n' '{{"type":"turn.completed"}}'
  exit 0
fi

printf 'PWD=%s|ARGS=%s\\n' "$(pwd)" "$*" >> "{codex_interactive_log}"
printf '{{"session_id":"codex-resume-42","hook_event_name":"Stop","prompt":"Done"}}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
""",
        )

        process = start_bridge(
            port,
            cwd=home_dir,
            extra_environment={
                "HOME": str(home_dir),
                "MOE_AGY_COMMAND": fake_agy,
                "MOE_CODEX_COMMAND": fake_codex,
            },
        )
        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            client.read_parent_status_until({"trayKey": "anonymous:1"})

            # Ensure pane 1 shell prompt is ready in home_dir.
            client.send_pane_input(
                "anonymous:1", 1, shell_marker_command("__PANE1_READY__")
            )
            client.read_pane_output_until("__PANE1_READY__", timeout_seconds=8.0)

            # 1. Create and converge discussion in external_project while pane 1 stays in home_dir.
            client.send_discussion_action(
                {
                    "action": "create",
                    "mode": "iterative",
                    "topic": "Resume workspace fidelity check",
                    "workspacePath": str(external_project),
                    "participants": ["antigravity", "codex"],
                }
            )
            settled = client.read_parent_status_where(
                lambda s: any(
                    r.get("kind") == "discussion"
                    and r.get("id") == "disc-1"
                    and r.get("resolutionStatus") == "verified"
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "disc-1 converged to verified",
                timeout_seconds=12.0,
            )
            rev = int(
                next(
                    r
                    for r in settled["agentQueue"]["sessions"]
                    if r.get("id") == "disc-1"
                )["summaryRevision"]
            )

            # 2. Hand off to Codex -> runs in external_project and exits cleanly after Stop hook.
            client.send_discussion_action(
                {
                    "action": "handoff",
                    "discussionId": "disc-1",
                    "summaryRevision": rev,
                    "provider": "codex",
                    "prompt": "Build stateless worker",
                }
            )
            handoff_status = client.read_parent_status_where(
                lambda s: any(
                    r.get("kind") == "discussion"
                    and r.get("id") == "disc-1"
                    and bool(r.get("boundImplementerSessionId"))
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "disc-1 bound implementer",
                timeout_seconds=12.0,
            )
            impl_id = next(
                r
                for r in handoff_status["agentQueue"]["sessions"]
                if r.get("id") == "disc-1"
            )["boundImplementerSessionId"]
            first_log = wait_for_file(codex_interactive_log, timeout_seconds=10.0)
            self.assertIn(f"PWD={external_project}|", first_log)

            # Wait for the short-lived fake implementer to return to shell prompt (closed/resumable),
            # then archive and resume it while pane 1 is still in home_dir!
            client.read_parent_status_where(
                lambda s: any(
                    r.get("id") == impl_id and r.get("resumable") is True
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "implementer recorded provider session id",
                timeout_seconds=8.0,
            )
            client.send_agent_action({"action": "archive", "sessionId": impl_id})
            client.read_parent_status_where(
                lambda s: not any(
                    r.get("id") == impl_id
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "implementer archived",
                timeout_seconds=8.0,
            )

            # Resume implementer -> H8: MUST launch in frozen external_project (NOT home_dir)!
            client.send_agent_action({"action": "focus", "sessionId": impl_id})
            deadline = time.monotonic() + 10.0
            lines = []
            while time.monotonic() < deadline:
                if codex_interactive_log.exists():
                    lines = (
                        codex_interactive_log.read_text(encoding="utf-8")
                        .strip()
                        .splitlines()
                    )
                    if len(lines) >= 2:
                        break
                time.sleep(0.05)
            self.assertGreaterEqual(len(lines), 2, lines)
            self.assertIn(f"PWD={external_project}|", lines[1])
            self.assertIn("resume codex-resume-42", lines[1])

            # 3. M6: clearTray on anonymous:2 MUST archive discussions belonging to anonymous:2!
            client.send_tray_switch(2)
            client.read_parent_status_until({"trayKey": "anonymous:2"})
            client.send_discussion_action(
                {
                    "action": "create",
                    "mode": "iterative",
                    "topic": "Tray 2 discussion to archive on clearTray",
                    "trayKey": "anonymous:2",
                    "workspacePath": str(tray2_project),
                    "participants": ["antigravity", "codex"],
                }
            )
            client.read_parent_status_where(
                lambda s: any(
                    r.get("kind") == "discussion"
                    and r.get("id") == "disc-2"
                    and r.get("resolutionStatus") == "verified"
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "disc-2 created and settled on anonymous:2",
                timeout_seconds=12.0,
            )
            client.send_discussion_action(
                {"action": "togglePriority", "discussionId": "disc-2"}
            )
            client.read_parent_status_where(
                lambda s: any(
                    r.get("id") == "disc-2" and r.get("priorityRank") == 1
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "disc-2 prioritized P1",
                timeout_seconds=6.0,
            )

            client.send_agent_action({"action": "clearTray", "trayKey": "anonymous:2"})
            after_clear = client.read_parent_status_where(
                lambda s: s.get("agentQueue", {}).get("archivedDiscussionsCount") == 1
                and not any(
                    r.get("id") == "disc-2"
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "clearTray archives anonymous:2 discussion and removes it from active queue",
                timeout_seconds=8.0,
            )
            self.assertEqual(after_clear["agentQueue"]["archivedDiscussionsCount"], 1)
            # Reopening disc-2 MUST NOT resurrect stale priorityRank=1!
            client.send_discussion_action(
                {"action": "reopen", "discussionId": "disc-2"}
            )
            reopened = client.read_parent_status_where(
                lambda s: any(
                    r.get("id") == "disc-2"
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "reopened disc-2 appears without stale priority rank",
                timeout_seconds=8.0,
            )
            disc2_row = next(
                r for r in reopened["agentQueue"]["sessions"] if r.get("id") == "disc-2"
            )
            self.assertNotIn("priorityRank", disc2_row)
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_ordinary_agent_cd_resume_failed_handoff_cd_and_unknown_tray_rejection(
        self,
    ):
        port = free_loopback_port()
        tmp_dir = Path(os.environ["TEST_TMPDIR"]) / f"discussion-r2-ws-{port}"
        home_dir = tmp_dir / "home"
        ordinary_subdir = tmp_dir / "ordinary-cd-subdir"
        vanishing_dir = tmp_dir / "vanishing-external-proj"
        valid_dir = tmp_dir / "valid-external-proj"
        for d in (home_dir, ordinary_subdir, vanishing_dir, valid_dir):
            d.mkdir(parents=True, exist_ok=True)
        home_dir = home_dir.resolve()
        ordinary_subdir = ordinary_subdir.resolve()
        vanishing_dir = vanishing_dir.resolve()
        valid_dir = valid_dir.resolve()

        codex_log = tmp_dir / "codex-r2.log"
        fake_agy = write_executable_script(
            tmp_dir / "fake-agy-r2.sh",
            """#!/bin/sh
printf '%s\\n' '{"event":"result","result":{"conversation_id":"agy-r2-1","status":"SUCCESS","response":"Proposal.\\n```json\\n{\\"verdict\\":\\"PROPOSAL\\",\\"brief\\":\\"Keep it minimal.\\",\\"points\\":[{\\"point_id\\":\\"p1\\",\\"revision\\":1,\\"title\\":\\"Scope\\",\\"recommendation\\":\\"Minimal\\"}],\\"point_stances\\":[{\\"point_id\\":\\"p1\\",\\"revision\\":1,\\"stance\\":\\"support\\",\\"rationale\\":\\"Simple\\"}]}\\n```"}}'
""",
        )
        fake_codex = write_executable_script(
            tmp_dir / "fake-codex-r2.sh",
            f"""#!/bin/sh
if [ "$1" = "exec" ]; then
  out=''
  while [ $# -gt 0 ]; do
    if [ "$1" = "-o" ] && [ $# -ge 2 ]; then
      out="$2"
      shift 2
      continue
    fi
    shift
  done
  cat <<'EOF' > "$out"
Agreed.
```json
{{"verdict":"AGREED","point_stances":[{{"point_id":"p1","revision":1,"stance":"support","rationale":"Clean"}}]}}
```
EOF
  printf '%s\\n' '{{"type":"turn.completed"}}'
  exit 0
fi

printf 'PWD=%s|ARGS=%s\\n' "$(pwd)" "$*" >> "{codex_log}"
if [ "$(pwd)" = "{ordinary_subdir}" ]; then
  SID="codex-ord-77"
else
  SID="codex-valid-${{MOE_AGENT_LAUNCH_ID:-handoff}}"
fi
printf '{{"session_id":"%s","hook_event_name":"Stop","prompt":"Done"}}' "$SID" | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
""",
        )

        process = start_bridge(
            port,
            cwd=home_dir,
            extra_environment={
                "HOME": str(home_dir),
                "MOE_AGY_COMMAND": fake_agy,
                "MOE_CODEX_COMMAND": fake_codex,
            },
        )
        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            client.read_parent_status_until({"trayKey": "anonymous:1"})

            # 1. R2-H9: Unknown trayKey on discussion create MUST be rejected at ingress.
            client.send_discussion_action(
                {
                    "action": "create",
                    "mode": "iterative",
                    "topic": "Unknown tray rejection test",
                    "trayKey": "worktree:/nonexistent/" + ("x" * 256),
                    "workspacePath": str(valid_dir),
                    "participants": ["antigravity", "codex"],
                }
            )
            client.read_parent_status_where(
                lambda s: "unknown destination tray"
                in (s.get("agentQueue", {}).get("notice") or "").lower(),
                "unknown trayKey rejected cleanly at create ingress",
                timeout_seconds=6.0,
            )

            # 2. R2-H10 + R14-H2: Ordinary agent launch after cd into a subdir MUST resume in
            # that subdir! Use octal-escaped shell_marker_command() so PTY echo cannot satisfy
            # readiness before cd completes, and verify the recorded workspacePath before archive.
            client.send_pane_input(
                "anonymous:1",
                1,
                f"cd '{ordinary_subdir}' && ".encode("utf-8")
                + shell_marker_command("__IN_SUBDIR__"),
            )
            client.read_pane_output_until("__IN_SUBDIR__", timeout_seconds=8.0)

            client.send_agent_action({"action": "launch", "provider": "codex"})
            ord_status = client.read_parent_status_where(
                lambda s: any(
                    r.get("kind") != "discussion" and r.get("resumable") is True
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "ordinary Codex launched and recorded resumable session id",
                timeout_seconds=12.0,
            )
            ord_row = next(
                r
                for r in ord_status["agentQueue"]["sessions"]
                if r.get("kind") != "discussion" and r.get("resumable") is True
            )
            ord_id = ord_row["id"]
            self.assertEqual(
                ord_status["agentQueue"].get("activeWorkspacePath"),
                str(ordinary_subdir),
            )
            first_log = wait_for_file(codex_log, timeout_seconds=8.0)
            self.assertIn(f"PWD={ordinary_subdir}|", first_log)

            # Archive ordinary agent, cd back to home_dir, then resume -> MUST run in ordinary_subdir!
            client.send_agent_action({"action": "archive", "sessionId": ord_id})
            client.read_parent_status_where(
                lambda s: not any(
                    r.get("id") == ord_id
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "ordinary Codex archived",
                timeout_seconds=8.0,
            )
            client.send_pane_input(
                "anonymous:1",
                1,
                f"cd '{home_dir}' && ".encode("utf-8")
                + shell_marker_command("__BACK_HOME__"),
            )
            client.read_pane_output_until("__BACK_HOME__", timeout_seconds=8.0)

            client.send_agent_action({"action": "focus", "sessionId": ord_id})
            deadline = time.monotonic() + 10.0
            lines: list[str] = []
            while time.monotonic() < deadline:
                if codex_log.exists():
                    lines = codex_log.read_text(encoding="utf-8").strip().splitlines()
                    if len(lines) >= 2:
                        break
                time.sleep(0.05)
            self.assertGreaterEqual(len(lines), 2, lines)
            self.assertIn(f"PWD={ordinary_subdir}|", lines[1])
            self.assertIn("resume codex-ord-77", lines[1])

            # 3. R2-H11 + R2-H4: Failed workspace directory handoff emits correlated
            # discussionHandoffResult(ok=False) and creates ZERO implementer binding or session!
            client.send_discussion_action(
                {
                    "action": "create",
                    "mode": "iterative",
                    "topic": "Vanishing directory handoff guard",
                    "workspacePath": str(vanishing_dir),
                    "participants": ["antigravity", "codex"],
                }
            )
            vanish_settled = client.read_parent_status_where(
                lambda s: any(
                    r.get("kind") == "discussion"
                    and r.get("id") == "disc-1"
                    and r.get("resolutionStatus") == "verified"
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "disc-1 settled in vanishing_dir",
                timeout_seconds=12.0,
            )
            vanish_rev = int(
                next(
                    r
                    for r in vanish_settled["agentQueue"]["sessions"]
                    if r.get("id") == "disc-1"
                )["summaryRevision"]
            )
            vanishing_dir.rmdir()

            client.send_discussion_action(
                {
                    "action": "handoff",
                    "discussionId": "disc-1",
                    "summaryRevision": vanish_rev,
                    "provider": "codex",
                    "prompt": "Should fail because workspace vanished",
                    "requestId": "req-vanished-dir",
                }
            )
            interleaved_statuses: list[dict] = []
            failed_result = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionHandoffResult"
                and e.get("requestId") == "req-vanished-dir",
                "correlated discussionHandoffResult returned for vanished directory",
                timeout_seconds=8.0,
                captured_statuses=interleaved_statuses,
            )
            self.assertIs(failed_result.get("ok"), False)
            self.assertTrue(bool(failed_result.get("error")))
            matching_statuses = [
                s
                for s in interleaved_statuses
                if any(
                    r.get("kind") == "discussion" and r.get("id") == "disc-1"
                    for r in s.get("agentQueue", {}).get("sessions", [])
                )
            ]
            if matching_statuses:
                after_fail = matching_statuses[-1]
            else:
                after_fail = client.read_parent_status_where(
                    lambda s: any(
                        r.get("kind") == "discussion" and r.get("id") == "disc-1"
                        for r in s.get("agentQueue", {}).get("sessions", [])
                    ),
                    "status after failed handoff",
                    timeout_seconds=6.0,
                )
            disc1_after_fail = next(
                r
                for r in after_fail["agentQueue"]["sessions"]
                if r.get("id") == "disc-1"
            )
            self.assertFalse(bool(disc1_after_fail.get("boundImplementerSessionId")))

            # 4. Successful handoff emits correlated discussionHandoffResult(ok=True, sessionId=...).
            client.send_discussion_action(
                {
                    "action": "create",
                    "mode": "iterative",
                    "topic": "Valid correlated handoff",
                    "workspacePath": str(valid_dir),
                    "participants": ["antigravity", "codex"],
                }
            )
            valid_settled = client.read_parent_status_where(
                lambda s: any(
                    r.get("kind") == "discussion"
                    and r.get("id") == "disc-2"
                    and r.get("resolutionStatus") == "verified"
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "disc-2 settled in valid_dir",
                timeout_seconds=12.0,
            )
            valid_rev = int(
                next(
                    r
                    for r in valid_settled["agentQueue"]["sessions"]
                    if r.get("id") == "disc-2"
                )["summaryRevision"]
            )
            client.send_discussion_action(
                {
                    "action": "handoff",
                    "discussionId": "disc-2",
                    "summaryRevision": valid_rev,
                    "provider": "codex",
                    "prompt": "Build valid service",
                    "requestId": "req-valid-handoff",
                }
            )
            ok_result = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionHandoffResult"
                and e.get("requestId") == "req-valid-handoff",
                "correlated discussionHandoffResult(ok=True) emitted",
                timeout_seconds=12.0,
            )
            self.assertIs(ok_result.get("ok"), True)
            self.assertTrue(bool(ok_result.get("sessionId")))
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_shutdown_interrupts_prompt_wait_and_reaps_all_descendants(self):
        port = free_loopback_port()
        tmp_dir = Path(os.environ["TEST_TMPDIR"]) / f"discussion-r2-shutdown-{port}"
        home_dir = tmp_dir / "home"
        project_dir = tmp_dir / "proj"
        home_dir.mkdir(parents=True, exist_ok=True)
        project_dir.mkdir(parents=True, exist_ok=True)
        home_dir = home_dir.resolve()
        project_dir = project_dir.resolve()

        provider_pids_file = tmp_dir / "provider-pids.txt"
        slow_shell_gate = tmp_dir / "slow-shell.gate"
        slow_shell_pids_file = tmp_dir / "slow-shell-pids.txt"

        # When slow_shell_gate exists, newly spawned bash/zsh panes block BEFORE _moe_prompt_ready
        # while holding a sleep 60 descendant so wait_for_pane_prompt_ready() is genuinely active.
        slow_rc = f"""if [ -f "{slow_shell_gate}" ]; then
  sleep 60 &
  slow_child=$!
  printf '%s %s\\n' "$$" "$slow_child" > "{slow_shell_pids_file}"
  wait "$slow_child"
fi
"""
        (home_dir / ".bashrc").write_text(slow_rc, encoding="utf-8")
        (home_dir / ".zshrc").write_text(slow_rc, encoding="utf-8")
        fake_agy = write_executable_script(
            tmp_dir / "fake-agy-shutdown.sh",
            f"""#!/bin/sh
sleep 60 &
child_pid=$!
printf '%s %s\\n' "$$" "$child_pid" > "{provider_pids_file}"
wait "$child_pid"
""",
        )

        extra_env = {
            "HOME": str(home_dir),
            "ZDOTDIR": str(home_dir),
            "MOE_AGY_COMMAND": fake_agy,
            "MOE_CODEX_COMMAND": "/bin/false",
        }

        process = start_bridge(
            port,
            cwd=home_dir,
            extra_environment=extra_env,
        )
        client = None
        provider_pids: list[int] = []
        slow_shell_pids: list[int] = []
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            client.read_parent_status_until({"trayKey": "anonymous:1"})

            # 1. Start a working discussion with a running headless provider + sleep 60 descendant.
            client.send_discussion_action(
                {
                    "action": "create",
                    "mode": "iterative",
                    "topic": "Shutdown during provider + prompt wait",
                    "workspacePath": str(project_dir),
                    "participants": ["antigravity", "codex"],
                }
            )
            provider_pids = [
                int(tok)
                for tok in wait_for_file(provider_pids_file, timeout_seconds=8.0)
                .strip()
                .split()
            ]
            self.assertEqual(len(provider_pids), 2)

            # 2. Gate new shells so anonymous:2 never emits _moe_prompt_ready, then trigger a
            # launch on anonymous:2 so parent enters wait_for_pane_prompt_ready().
            slow_shell_gate.write_text("hold\n", encoding="utf-8")
            client.send_tray_switch(2)
            client.read_parent_status_until({"trayKey": "anonymous:2"})
            slow_shell_pids = [
                int(tok)
                for tok in wait_for_file(slow_shell_pids_file, timeout_seconds=8.0)
                .strip()
                .split()
            ]
            self.assertEqual(len(slow_shell_pids), 2)

            client.send_agent_action({"action": "launch", "provider": "codex"})
            # launch_agent_in_tray publishes a status frame right before wait_for_pane_prompt_ready().
            client.read_parent_status_until({"trayKey": "anonymous:2"})
        finally:
            if client is not None:
                client.close()
            t0 = time.monotonic()
            stop_bridge(process)
            shutdown_elapsed = time.monotonic() - t0

        # R2-H8: Shutdown MUST interrupt wait_for_pane_prompt_ready() well before its 5s timeout
        # and reap BOTH the headless provider tree AND the blocked shell tree cleanly!
        self.assertLess(
            shutdown_elapsed,
            3.5,
            f"bridge shutdown took {shutdown_elapsed:.2f}s (blocked in prompt wait)",
        )
        self.assertEqual(len(provider_pids), 2)
        self.assertEqual(len(slow_shell_pids), 2)
        for pid in provider_pids + slow_shell_pids:
            wait_for_process_exit(pid, timeout_seconds=3.0)

    def test_verified_launch_exec_failure_ticket_revocation_and_correlated_nudge_results(
        self,
    ):
        port = free_loopback_port()
        tmp_dir = Path(os.environ["TEST_TMPDIR"]) / f"discussion-r3-launch-{port}"
        home_dir = tmp_dir / "home"
        project_dir = tmp_dir / "project"
        home_dir.mkdir(parents=True, exist_ok=True)
        project_dir.mkdir(parents=True, exist_ok=True)
        home_dir = home_dir.resolve()
        project_dir = project_dir.resolve()
        parent_bin = runfile_path("src/parent/workspace_parent")

        # 1. R3-H4 / R4-H2 direct --verified-launch verification:
        # (a) Unlinking ticket before execution aborts with 125 and NEVER runs command!
        revoked_ticket = tmp_dir / "revoked.ticket"
        revoked_claimed = tmp_dir / "revoked.claimed"
        revoked_committed = tmp_dir / "revoked.committed"
        revoked_status = tmp_dir / "revoked.status"
        revoked_marker = tmp_dir / "revoked.ran"
        revoked_res = subprocess.run(
            [
                parent_bin,
                "--verified-launch",
                str(revoked_ticket),
                str(revoked_claimed),
                str(revoked_committed),
                str(revoked_status),
                str(project_dir),
                "--",
                "/bin/sh",
                "-c",
                f"touch '{revoked_marker}'",
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(revoked_res.returncode, 125)
        self.assertFalse(revoked_marker.exists())
        self.assertFalse(revoked_status.exists())

        # (b) Nonexistent working directory writes cd_fail:... and exits non-zero.
        cd_ticket = tmp_dir / "cd.ticket"
        cd_claimed = tmp_dir / "cd.claimed"
        cd_committed = tmp_dir / "cd.committed"
        cd_status = tmp_dir / "cd.status"
        cd_ticket.write_text("launch\n", encoding="utf-8")
        cd_res = subprocess.run(
            [
                parent_bin,
                "--verified-launch",
                str(cd_ticket),
                str(cd_claimed),
                str(cd_committed),
                str(cd_status),
                str(tmp_dir / "does-not-exist"),
                "--",
                "/bin/true",
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertNotEqual(cd_res.returncode, 0)
        self.assertTrue(cd_status.read_text(encoding="utf-8").startswith("cd_fail:"))

        # (c) Wrapped env + sh -c prompt loader targeting broken provider writes exec_fail:...
        exec_ticket = tmp_dir / "exec.ticket"
        exec_claimed = tmp_dir / "exec.claimed"
        exec_committed = tmp_dir / "exec.committed"
        exec_status = tmp_dir / "exec.status"
        prompt_file = tmp_dir / "prompt.txt"
        exec_ticket.write_text("launch\n", encoding="utf-8")
        prompt_file.write_text("Hello prompt", encoding="utf-8")
        exec_res = subprocess.run(
            [
                parent_bin,
                "--verified-launch",
                str(exec_ticket),
                str(exec_claimed),
                str(exec_committed),
                str(exec_status),
                str(project_dir),
                "--",
                "sh",
                "-c",
                "ignored",
                "_",
                str(prompt_file),
                "env",
                "MOE_TEST_VAR=1",
                str(tmp_dir / "missing-provider-binary"),
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertNotEqual(exec_res.returncode, 0)
        self.assertTrue(
            wait_for_file(exec_status, timeout_seconds=3.0).startswith("exec_fail:")
        )

        # (d) Valid wrapped command unwraps prompt + env, executes in project_dir, emits a
        # recognized provider hook to MOE_AGENT_EVENT_SOCKET, and writes "ok".
        ok_ticket = tmp_dir / "ok.ticket"
        ok_claimed = tmp_dir / "ok.claimed"
        ok_committed = tmp_dir / "ok.committed"
        ok_status = tmp_dir / "ok.status"
        ok_prompt = tmp_dir / "ok-prompt.txt"
        ok_out = tmp_dir / "ok.out"
        ok_ticket.write_text("launch\n", encoding="utf-8")
        ok_prompt.write_text("Verbatim prompt payload", encoding="utf-8")
        ok_bin = write_executable_script(
            tmp_dir / "fake-ok-bin.sh",
            f"""#!/bin/sh
printf 'PWD=%s|ENV=%s|ARG=%s\\n' "$(pwd)" "$MOE_TEST_VAR" "$1" > "{ok_out}"
printf '{{"hook_event_name":"SessionStart"}}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
""",
        )
        with LocalEventSocketServer() as ev_server:
            ok_res = subprocess.run(
                [
                    parent_bin,
                    "--verified-launch",
                    str(ok_ticket),
                    str(ok_claimed),
                    str(ok_committed),
                    str(ok_status),
                    str(project_dir),
                    "--",
                    "sh",
                    "-c",
                    'p=$(cat "$1"; printf x); rm -f "$1"; p=${p%x}; shift; exec "$@" "$p"',
                    "_",
                    str(ok_prompt),
                    "env",
                    "MOE_TEST_VAR=present",
                    ok_bin,
                ],
                env={**os.environ, **ev_server.env_for(parent_bin)},
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(ok_res.returncode, 0)
            self.assertEqual(
                wait_for_file(ok_status, timeout_seconds=3.0).strip(), "ok"
            )
            self.assertTrue(ev_server.received_lines)
        self.assertEqual(
            wait_for_file(ok_out, timeout_seconds=3.0).strip(),
            f"PWD={project_dir}|ENV=present|ARG=Verbatim prompt payload",
        )

        # 2. Live bridge E2E: post-preflight broken provider executable during handoff rolls back
        # cleanly and emits correlated discussionHandoffResult(ok=False), AND nudges emit
        # correlated discussionNudgeResult(ok=False / ok=True)!
        fake_agy = write_executable_script(
            tmp_dir / "fake-agy-r3.sh",
            """#!/bin/sh
printf '%s\\n' '{"event":"result","result":{"conversation_id":"agy-r3-1","status":"SUCCESS","response":"Proposal.\\n```json\\n{\\"verdict\\":\\"PROPOSAL\\",\\"brief\\":\\"Use verified exec launch.\\",\\"points\\":[{\\"point_id\\":\\"p1\\",\\"revision\\":1,\\"title\\":\\"Launch\\",\\"recommendation\\":\\"Verify exec\\"}],\\"point_stances\\":[{\\"point_id\\":\\"p1\\",\\"revision\\":1,\\"stance\\":\\"support\\",\\"rationale\\":\\"Exact\\"}]}\\n```"}}'
""",
        )
        working_codex_script = """#!/bin/sh
if [ "$1" = "exec" ]; then
  out=''
  while [ $# -gt 0 ]; do
    if [ "$1" = "-o" ] && [ $# -ge 2 ]; then
      out="$2"
      shift 2
      continue
    fi
    shift
  done
  cat <<'EOF' > "$out"
Agreed.
```json
{"verdict":"AGREED","point_stances":[{"point_id":"p1","revision":1,"stance":"support","rationale":"Verified"}]}
```
EOF
  printf '%s\\n' '{"type":"turn.completed"}'
  exit 0
fi
exit 0
"""
        codex_path = tmp_dir / "fake-codex-r3.sh"
        fake_codex = write_executable_script(codex_path, working_codex_script)

        process = start_bridge(
            port,
            cwd=home_dir,
            extra_environment={
                "HOME": str(home_dir),
                "MOE_AGY_COMMAND": fake_agy,
                "MOE_CODEX_COMMAND": fake_codex,
            },
        )
        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            client.read_parent_status_until({"trayKey": "anonymous:1"})

            client.send_discussion_action(
                {
                    "action": "create",
                    "mode": "iterative",
                    "topic": "Post-preflight exec failure test",
                    "workspacePath": str(project_dir),
                    "participants": ["antigravity", "codex"],
                }
            )
            settled = client.read_parent_status_where(
                lambda s: any(
                    r.get("kind") == "discussion"
                    and r.get("id") == "disc-1"
                    and r.get("resolutionStatus") == "verified"
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "disc-1 settled before broken-exec handoff",
                timeout_seconds=12.0,
            )
            rev = int(
                next(
                    r
                    for r in settled["agentQueue"]["sessions"]
                    if r.get("id") == "disc-1"
                )["summaryRevision"]
            )

            # Replace fake_codex with a broken shebang so preflight & chdir pass but kernel execvp fails!
            write_executable_script(
                codex_path, "#!/nonexistent/moe-broken-interpreter\n"
            )
            client.send_discussion_action(
                {
                    "action": "handoff",
                    "discussionId": "disc-1",
                    "summaryRevision": rev,
                    "provider": "codex",
                    "prompt": "Should fail in execvp",
                    "requestId": "req-broken-exec",
                }
            )
            captured_after_exec_fail: list[dict] = []
            exec_fail_event = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionHandoffResult"
                and e.get("requestId") == "req-broken-exec",
                "correlated discussionHandoffResult(ok=False) emitted on execvp failure",
                timeout_seconds=10.0,
                captured_statuses=captured_after_exec_fail,
            )
            self.assertIs(exec_fail_event.get("ok"), False)
            self.assertTrue(bool(exec_fail_event.get("error")))

            # Verify zero bound implementer and zero phantom agent sessions!
            client.send_discussion_action(
                {"action": "refreshDetail", "discussionId": "disc-1"}
            )
            detail_evt = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {}).get("id") == "disc-1",
                "discussionDetail after exec failure",
                timeout_seconds=6.0,
            )
            self.assertFalse(
                bool(detail_evt["discussion"].get("boundImplementerSessionId"))
            )
            before_side_open = bool(
                settled.get("agentQueue", {}).get("sidePaneOpen", False)
            )
            client.send_agent_action({"action": "toggleSidePane"})
            post_fail_status = client.read_parent_status_where(
                lambda s: bool(s.get("agentQueue", {}).get("sidePaneOpen", False))
                != before_side_open,
                "unconditional post-exec-fail parent.status confirms zero phantom agents",
                timeout_seconds=6.0,
            )
            latest_sessions = post_fail_status.get("agentQueue", {}).get("sessions", [])
            self.assertEqual(
                [r for r in latest_sessions if r.get("kind") != "discussion"],
                [],
                "failed execvp launch must leave zero phantom agent sessions",
            )

            # R3-H7: Correlated discussionNudgeResult for rejected AND accepted nudges!
            client.send_discussion_action(
                {
                    "action": "nudge",
                    "discussionId": "disc-999",
                    "message": "Unknown discussion nudge",
                    "requestId": "req-nudge-bad",
                }
            )
            bad_nudge = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionNudgeResult"
                and e.get("requestId") == "req-nudge-bad",
                "rejected nudge emits correlated discussionNudgeResult(ok=False)",
                timeout_seconds=6.0,
            )
            self.assertIs(bad_nudge.get("ok"), False)
            self.assertTrue(bool(bad_nudge.get("error")))

            write_executable_script(codex_path, working_codex_script)
            client.send_discussion_action(
                {
                    "action": "nudge",
                    "discussionId": "disc-1",
                    "message": "Follow-up direction",
                    "requestId": "req-nudge-ok",
                }
            )
            ok_nudge = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionNudgeResult"
                and e.get("requestId") == "req-nudge-ok",
                "accepted nudge emits correlated discussionNudgeResult(ok=True)",
                timeout_seconds=6.0,
            )
            self.assertIs(ok_nudge.get("ok"), True)
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_round4_claimed_revocation_option_identity_and_restart_nonreuse(self):
        port = free_loopback_port()
        tmp_dir = Path(os.environ["TEST_TMPDIR"]) / f"discussion-r4-a-{port}"
        home_dir = (tmp_dir / "fake-home").resolve()
        project_dir = (tmp_dir / "r4-project").resolve()
        home_dir.mkdir(parents=True, exist_ok=True)
        project_dir.mkdir(parents=True, exist_ok=True)
        parent_bin = runfile_path("src/parent/workspace_parent")

        # 1. R4-H2 Direct two-phase claimed-ticket revocation test:
        # Pause helper between Phase 1 (ticket -> claimed) and Phase 2 (claimed -> committed),
        # revoke claimed file while paused, then release pause -> helper MUST exit 125 without
        # writing committed/status or invoking provider!
        rev_ticket = tmp_dir / "rev.ticket"
        rev_claimed = tmp_dir / "rev.claimed"
        rev_committed = tmp_dir / "rev.committed"
        rev_status = tmp_dir / "rev.status"
        rev_pause = tmp_dir / "rev.pause"
        rev_marker = tmp_dir / "rev.provider-ran"
        rev_ticket.write_text("launch\n", encoding="utf-8")
        rev_pause.write_text("hold\n", encoding="utf-8")

        rev_proc = subprocess.Popen(
            [
                parent_bin,
                "--verified-launch",
                str(rev_ticket),
                str(rev_claimed),
                str(rev_committed),
                str(rev_status),
                str(project_dir),
                "--",
                "/bin/sh",
                "-c",
                f'printf ran > "{rev_marker}"',
            ],
            env={
                **os.environ,
                "MOE_TEST_VERIFIED_LAUNCH_PAUSE_FILE": str(rev_pause),
            },
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
        )
        try:
            deadline = time.monotonic() + 5.0
            while time.monotonic() < deadline and not rev_claimed.exists():
                time.sleep(0.02)
            self.assertTrue(
                rev_claimed.exists(),
                "helper must claim launch ticket before pausing at Phase 1/2 boundary",
            )
            self.assertFalse(rev_committed.exists())
            rev_claimed.unlink()
            rev_pause.unlink()
            rev_proc.communicate(timeout=5.0)
            self.assertEqual(rev_proc.returncode, 125)
            self.assertFalse(rev_committed.exists())
            self.assertFalse(rev_status.exists())
            self.assertFalse(
                rev_marker.exists(),
                "revoked claimed launch must NEVER execute provider",
            )
        finally:
            if rev_proc.poll() is None:
                rev_proc.kill()
                rev_proc.communicate(timeout=5.0)

        # 2. Live bridge E2E: R4-H2 claimed-ticket revocation during handoff,
        # R4-H6 authoritative server-side selectedOptions resolution + loadDecisions,
        # and R4-H7 restart non-reuse of bound implementer session IDs!
        shared_prefix = "P" * 160
        full_opt_1 = f"{shared_prefix} -- OPTION_ONE"
        full_opt_2 = f"{shared_prefix} -- OPTION_TWO"
        agy_r4_count = tmp_dir / "agy-r4-count.txt"
        live_pause = tmp_dir / "live-handoff.pause"
        live_marker = tmp_dir / "live-handoff.ran"
        handoff_exit_flag = tmp_dir / "handoff-exit-immediately.flag"

        fake_agy = write_executable_script(
            tmp_dir / "fake-agy-r4.sh",
            f"""#!/bin/sh
count=0
if [ -f "{agy_r4_count}" ]; then
  count=$(cat "{agy_r4_count}")
fi
count=$((count + 1))
printf '%s' "$count" > "{agy_r4_count}"
if [ "$count" -eq 1 ]; then
  printf '%s\\n' '{{"event":"result","result":{{"conversation_id":"agy-r4-1","status":"SUCCESS","response":"Proposal.\\n```json\\n{{\\"verdict\\":\\"PROPOSAL\\",\\"brief\\":\\"Shared-prefix decision test brief.\\",\\"deferred_user_decisions\\":[{{\\"id\\":\\"u1\\",\\"question\\":\\"Choose exact long option?\\",\\"options\\":[\\"{full_opt_1}\\",\\"{full_opt_2}\\"],\\"recommendation\\":\\"{full_opt_1}\\"}}],\\"points\\":[{{\\"point_id\\":\\"p1\\",\\"revision\\":1,\\"title\\":\\"Option identity\\",\\"recommendation\\":\\"Use exact index\\"}}],\\"point_stances\\":[{{\\"point_id\\":\\"p1\\",\\"revision\\":1,\\"stance\\":\\"support\\",\\"rationale\\":\\"Authoritative\\"}}]}}\\n```"}}}}'
else
  printf '%s\\n' '{{"event":"result","result":{{"conversation_id":"agy-r4-1","status":"SUCCESS","response":"User option applied.\\n```json\\n{{\\"verdict\\":\\"PROPOSAL\\",\\"brief\\":\\"Final shared-prefix decision brief.\\",\\"points\\":[{{\\"point_id\\":\\"p1\\",\\"revision\\":1,\\"title\\":\\"Option identity\\",\\"recommendation\\":\\"Use exact index\\"}}],\\"point_stances\\":[{{\\"point_id\\":\\"p1\\",\\"revision\\":1,\\"stance\\":\\"support\\",\\"rationale\\":\\"User picked option 2\\"}}]}}\\n```"}}}}'
fi
""",
        )
        fake_codex = write_executable_script(
            tmp_dir / "fake-codex-r4.sh",
            f"""#!/bin/sh
if [ "$1" = "exec" ]; then
  out=''
  while [ $# -gt 0 ]; do
    if [ "$1" = "-o" ] && [ $# -ge 2 ]; then
      out="$2"
      shift 2
      continue
    fi
    shift
  done
  cat <<'EOF' > "$out"
Agreed.
```json
{{"verdict":"AGREED","point_stances":[{{"point_id":"p1","revision":1,"stance":"support","rationale":"Verified"}}]}}
```
EOF
  printf '%s\\n' '{{"type":"turn.completed"}}'
  exit 0
fi
printf 'ran\\n' > "{live_marker}"
if [ -n "${{MOE_AGENT_HOOK_FORWARDER:-}}" ]; then
  printf '{{"hook_event_name":"SessionStart"}}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null 2>&1 || true
fi
if [ -f "{handoff_exit_flag}" ]; then
  exit 0
fi
exec sleep 30
""",
        )

        # Phase A: First bridge lifecycle (R4-H6 + R4-H2 + R4-H7 initial bind)
        runtime_dir = (tmp_dir / "xdg-runtime").resolve()
        runtime_dir.mkdir(parents=True, exist_ok=True)
        process = start_bridge(
            port,
            cwd=home_dir,
            extra_environment={
                "HOME": str(home_dir),
                "XDG_RUNTIME_DIR": str(runtime_dir),
                "MOE_AGY_COMMAND": fake_agy,
                "MOE_CODEX_COMMAND": fake_codex,
                "MOE_TEST_VERIFIED_LAUNCH_PAUSE_FILE": str(live_pause),
            },
        )
        client = None
        bound_session_id = ""
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            client.read_parent_status_until({"trayKey": "anonymous:1"})

            client.send_discussion_action(
                {
                    "action": "create",
                    "mode": "iterative",
                    "topic": "Round 4 option identity and handoff",
                    "workspacePath": str(project_dir),
                    "participants": ["antigravity", "codex"],
                }
            )
            settled = client.read_parent_status_where(
                lambda s: any(
                    r.get("kind") == "discussion"
                    and r.get("id") == "disc-1"
                    and r.get("resolutionStatus") == "needsUserDecision"
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "disc-1 settled with deferred user decision",
                timeout_seconds=12.0,
            )
            rev = int(
                next(
                    r
                    for r in settled["agentQueue"]["sessions"]
                    if r.get("id") == "disc-1"
                )["summaryRevision"]
            )

            # R4-H6: loadDecisions delivers full untruncated 200+ byte options.
            client.send_discussion_action(
                {
                    "action": "loadDecisions",
                    "discussionId": "disc-1",
                    "fromIndex": 0,
                    "maxTurns": 5,
                    "summaryRevision": rev,
                    "requestId": "req-r4-decpage",
                }
            )
            dec_page = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionDecisionsPage"
                and e.get("requestId") == "req-r4-decpage",
                "loadDecisions returns full untruncated options",
                timeout_seconds=6.0,
            )
            self.assertEqual(
                dec_page["decisions"][0]["options"], [full_opt_1, full_opt_2]
            )
            self.assertFalse(bool(dec_page["decisions"][0].get("optionsTruncated")))
            opt_tokens = dec_page["decisions"][0].get("optionTokens", [])
            self.assertEqual(len(opt_tokens), 2)
            self.assertNotEqual(opt_tokens[0], opt_tokens[1])

            # R4-H6 + R5-H3: Invalid optionIndex or mismatched/missing optionToken rejected with
            # correlated discussionNudgeResult(ok=False) leaving u1 open!
            client.send_discussion_action(
                {
                    "action": "nudge",
                    "discussionId": "disc-1",
                    "message": "",
                    "selectedOptions": [
                        {
                            "decisionId": "u1",
                            "optionIndex": 99,
                            "optionToken": opt_tokens[1],
                        }
                    ],
                    "requestId": "req-r4-bad-opt",
                }
            )
            bad_opt = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionNudgeResult"
                and e.get("requestId") == "req-r4-bad-opt",
                "invalid optionIndex rejected",
                timeout_seconds=6.0,
            )
            self.assertIs(bad_opt.get("ok"), False)

            client.send_discussion_action(
                {
                    "action": "nudge",
                    "discussionId": "disc-1",
                    "message": "",
                    "selectedOptions": [
                        {
                            "decisionId": "u1",
                            "optionIndex": 1,
                            "optionToken": opt_tokens[0],
                        }
                    ],
                    "requestId": "req-r5-stale-token",
                }
            )
            stale_tok = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionNudgeResult"
                and e.get("requestId") == "req-r5-stale-token",
                "mismatched optionToken rejected",
                timeout_seconds=6.0,
            )
            self.assertIs(stale_tok.get("ok"), False)
            self.assertIn("changed", str(stale_tok.get("error", "")))

            # R4-H6 + R5-H3: Valid selectedOptions with matching optionToken resolves FULL text!
            client.send_discussion_action(
                {
                    "action": "nudge",
                    "discussionId": "disc-1",
                    "message": "",
                    "selectedOptions": [
                        {
                            "decisionId": "u1",
                            "optionIndex": 1,
                            "optionToken": opt_tokens[1],
                        }
                    ],
                    "requestId": "req-r4-good-opt",
                }
            )
            good_opt = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionNudgeResult"
                and e.get("requestId") == "req-r4-good-opt",
                "valid selectedOptions accepted",
                timeout_seconds=6.0,
            )
            self.assertIs(good_opt.get("ok"), True)

            settled2 = client.read_parent_status_where(
                lambda s: any(
                    r.get("kind") == "discussion"
                    and r.get("id") == "disc-1"
                    and r.get("resolutionStatus") == "verified"
                    and int(r.get("summaryRevision", 0)) > rev
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "disc-1 resettles after selectedOptions nudge",
                timeout_seconds=12.0,
            )
            rev2 = int(
                next(
                    r
                    for r in settled2["agentQueue"]["sessions"]
                    if r.get("id") == "disc-1"
                )["summaryRevision"]
            )
            client.send_discussion_action(
                {"action": "refreshDetail", "discussionId": "disc-1"}
            )
            detail_after_opt = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {}).get("id") == "disc-1",
                "discussionDetail includes full resolved option text",
                timeout_seconds=6.0,
            )
            nudges = detail_after_opt["discussion"].get("nudges", [])
            self.assertTrue(
                any(full_opt_2 in n.get("message", "") for n in nudges),
                f"expected full untruncated option 2 in persisted nudges: {nudges!r}",
            )

            # R4-H2 Live bridge claimed-ticket revocation on verified-launch timeout:
            # Explicitly observe *.claimed before the parent deadline expires (Astra Section 6)!
            live_pause.write_text("hold\n", encoding="utf-8")
            client.send_discussion_action(
                {
                    "action": "handoff",
                    "discussionId": "disc-1",
                    "summaryRevision": rev2,
                    "provider": "codex",
                    "prompt": "Must revoke on timeout",
                    "requestId": "req-r4-revoked",
                }
            )
            verified_dir = runtime_dir / f"moe-verified-launch-{os.getuid()}"
            claim_deadline = time.monotonic() + 5.0
            saw_claimed = False
            while time.monotonic() < claim_deadline:
                if verified_dir.exists() and list(verified_dir.glob("*.claimed")):
                    saw_claimed = True
                    break
                time.sleep(0.02)
            self.assertTrue(
                saw_claimed,
                "live paused handoff must reach Phase 1 *.claimed before parent deadline expires",
            )
            revoked_evt = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionHandoffResult"
                and e.get("requestId") == "req-r4-revoked",
                "paused handoff times out and revokes claimed launch",
                timeout_seconds=10.0,
            )
            self.assertIs(revoked_evt.get("ok"), False)
            live_pause.unlink()
            time.sleep(0.4)
            self.assertFalse(
                live_marker.exists(),
                "revoked live handoff helper must NOT execute provider after unpause",
            )
            before_open = bool(
                settled2.get("agentQueue", {}).get("sidePaneOpen", False)
            )
            client.send_agent_action({"action": "toggleSidePane"})
            after_revoke_status = client.read_parent_status_where(
                lambda s: bool(s.get("agentQueue", {}).get("sidePaneOpen", False))
                != before_open,
                "unconditional status confirms zero phantom agents after claimed revocation",
                timeout_seconds=6.0,
            )
            self.assertEqual(
                [
                    r
                    for r in after_revoke_status.get("agentQueue", {}).get(
                        "sessions", []
                    )
                    if r.get("kind") != "discussion"
                ],
                [],
            )

            # R4-H7 Step 1: Perform a real handoff whose provider exits immediately without
            # recording a native provider session ID (non-resumable after restart).
            handoff_exit_flag.write_text("exit\n", encoding="utf-8")
            client.send_discussion_action(
                {
                    "action": "handoff",
                    "discussionId": "disc-1",
                    "summaryRevision": rev2,
                    "provider": "codex",
                    "prompt": "Bind agent-1 then exit immediately",
                    "requestId": "req-r4-bind",
                }
            )
            interleaved_bound_statuses: list[dict] = []
            bound_evt = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionHandoffResult"
                and e.get("requestId") == "req-r4-bind",
                "handoff binds agent-1",
                timeout_seconds=10.0,
                captured_statuses=interleaved_bound_statuses,
            )
            self.assertIs(bound_evt.get("ok"), True)
            bound_session_id = str(bound_evt.get("sessionId", ""))
            self.assertTrue(bound_session_id.startswith("agent-"))
            bound_closed_pred = lambda s: not any(
                r.get("id") == bound_session_id and r.get("state") != "closed"
                for r in s.get("agentQueue", {}).get("sessions", [])
            )
            if not any(
                bound_closed_pred(s)
                and any(
                    r.get("id") == "disc-1"
                    and r.get("boundImplementerSessionId") == bound_session_id
                    for r in s.get("agentQueue", {}).get("sessions", [])
                )
                for s in interleaved_bound_statuses
            ):
                client.read_parent_status_where(
                    bound_closed_pred,
                    "bound implementer exits cleanly before bridge restart",
                    timeout_seconds=8.0,
                )
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)

        # Phase B (R4-H7 Step 2): Restart bridge on the SAME state directory (same port)
        # and launch an unrelated Codex agent -> MUST allocate a strictly higher ID (never
        # reusing bound_session_id) and disc-1 MUST report hasLiveImplementer=False!
        handoff_exit_flag.unlink()
        process2 = start_bridge(
            port,
            cwd=home_dir,
            extra_environment={
                "HOME": str(home_dir),
                "MOE_AGY_COMMAND": fake_agy,
                "MOE_CODEX_COMMAND": fake_codex,
            },
        )
        client2 = None
        try:
            wait_for_health(port, process2)
            client2 = WebSocketClient(port)
            client2.read_parent_status_until({"trayKey": "anonymous:1"})

            client2.send_agent_action({"action": "launch", "provider": "codex"})
            launched_status = client2.read_parent_status_where(
                lambda s: any(
                    r.get("kind") != "discussion" and r.get("provider") == "codex"
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "unrelated codex launches after restart",
                timeout_seconds=10.0,
            )
            new_agents = [
                r
                for r in launched_status.get("agentQueue", {}).get("sessions", [])
                if r.get("kind") != "discussion"
            ]
            self.assertEqual(len(new_agents), 1)
            self.assertNotEqual(
                new_agents[0]["id"],
                bound_session_id,
                "restart MUST NOT reuse previously bound agent session ID",
            )

            client2.send_discussion_action(
                {"action": "refreshDetail", "discussionId": "disc-1"}
            )
            disc_detail = client2.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {}).get("id") == "disc-1",
                "disc-1 detail after restart",
                timeout_seconds=6.0,
            )
            self.assertEqual(
                disc_detail["discussion"].get("boundImplementerSessionId"),
                bound_session_id,
            )
            self.assertFalse(
                bool(disc_detail["discussion"].get("hasLiveImplementer")),
                "unrelated post-restart session must never alias disc-1 bound implementer",
            )
        finally:
            if client2 is not None:
                client2.close()
            stop_bridge(process2)

    def test_round4_nonblocking_parent_under_slow_git_probe_and_slow_prompt_wait(self):
        port = free_loopback_port()
        tmp_dir = Path(os.environ["TEST_TMPDIR"]) / f"discussion-r4-nb-{port}"
        home_dir = (tmp_dir / "fake-home").resolve()
        git_project = (tmp_dir / "git-project").resolve()
        home_dir.mkdir(parents=True, exist_ok=True)
        (git_project / ".git" / "objects").mkdir(parents=True, exist_ok=True)
        (git_project / ".git" / "refs").mkdir(parents=True, exist_ok=True)
        (git_project / ".git" / "HEAD").write_text(
            "ref: refs/heads/main\n", encoding="utf-8"
        )

        git_probe_started = tmp_dir / "git-probe.started"
        git_probe_release = tmp_dir / "git-probe.release"
        slow_shell_arm = tmp_dir / "slow-shell.arm"
        slow_shell_started = tmp_dir / "slow-shell.started"
        slow_shell_release = tmp_dir / "slow-shell.release"

        rc_gate = (
            f'if [ -f "{slow_shell_arm}" ]; then\n'
            f'  printf "started\\n" > "{slow_shell_started}"\n'
            f'  while [ ! -f "{slow_shell_release}" ]; do\n'
            f"    sleep 0.02\n"
            f"  done\n"
            f"fi\n"
        )
        (home_dir / ".bashrc").write_text(rc_gate, encoding="utf-8")
        (home_dir / ".zshrc").write_text(rc_gate, encoding="utf-8")

        fake_slow_git = write_executable_script(
            tmp_dir / "fake-slow-git.sh",
            f"""#!/bin/sh
printf 'started\\n' > "{git_probe_started}"
while [ ! -f "{git_probe_release}" ]; do
  sleep 0.02
done
printf 'true\\n'
""",
        )
        fake_agy = write_executable_script(
            tmp_dir / "fake-agy-nb.sh",
            """#!/bin/sh
printf '%s\\n' '{"event":"result","result":{"conversation_id":"agy-nb-1","status":"SUCCESS","response":"Proposal.\\n```json\\n{\\"verdict\\":\\"PROPOSAL\\",\\"brief\\":\\"Non-blocking parent check.\\",\\"points\\":[{\\"point_id\\":\\"p1\\",\\"revision\\":1,\\"title\\":\\"Async\\",\\"recommendation\\":\\"Never block event loop\\"}],\\"point_stances\\":[{\\"point_id\\":\\"p1\\",\\"revision\\":1,\\"stance\\":\\"support\\",\\"rationale\\":\\"Responsive\\"}]}\\n```"}}'
""",
        )
        fake_codex = write_executable_script(
            tmp_dir / "fake-codex-nb.sh",
            """#!/bin/sh
if [ "$1" = "exec" ]; then
  out=''
  while [ $# -gt 0 ]; do
    if [ "$1" = "-o" ] && [ $# -ge 2 ]; then
      out="$2"
      shift 2
      continue
    fi
    shift
  done
  cat <<'EOF' > "$out"
Agreed.
```json
{"verdict":"AGREED","point_stances":[{"point_id":"p1","revision":1,"stance":"support","rationale":"Responsive"}]}
```
EOF
  printf '%s\\n' '{"type":"turn.completed"}'
  exit 0
fi
if [ -n "${MOE_AGENT_HOOK_FORWARDER:-}" ]; then
  printf '{"hook_event_name":"SessionStart"}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null 2>&1 || true
fi
exec sleep 30
""",
        )

        process = start_bridge(
            port,
            cwd=home_dir,
            extra_environment={
                "HOME": str(home_dir),
                "ZDOTDIR": str(home_dir),
                "MOE_DISCUSSION_GIT_EXECUTABLE": fake_slow_git,
                "MOE_AGY_COMMAND": fake_agy,
                "MOE_CODEX_COMMAND": fake_codex,
            },
        )
        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            initial = client.read_parent_status_until({"trayKey": "anonymous:1"})
            pane1_id = int(initial["paneView"]["focusedPane"])

            # Warm up pane 1 shell prompt before gating.
            client.send_pane_input(
                "anonymous:1", pane1_id, shell_marker_command("R4_WARMUP")
            )
            client.read_pane_output_until("R4_WARMUP", timeout_seconds=5.0)

            # Part 1: Trigger discussion create on a .git dir -> async Git probe blocks on gate.
            client.send_discussion_action(
                {
                    "action": "create",
                    "mode": "iterative",
                    "topic": "Non-blocking git probe test",
                    "workspacePath": str(git_project),
                    "participants": ["antigravity", "codex"],
                }
            )
            wait_for_file(git_probe_started, timeout_seconds=5.0)

            # While Git probe is actively held, pane 1 shell I/O MUST remain fast & responsive!
            t0 = time.monotonic()
            client.send_pane_input(
                "anonymous:1", pane1_id, shell_marker_command("R4_LIVE_DURING_GIT")
            )
            client.read_pane_output_until("R4_LIVE_DURING_GIT", timeout_seconds=2.0)
            self.assertLess(
                time.monotonic() - t0,
                1.5,
                "parent event loop must NOT block while async Git worktree probe runs",
            )

            # Release Git probe -> discussion finishes creating as a Git repo and settles!
            git_probe_release.write_text("go\n", encoding="utf-8")
            client.read_parent_status_where(
                lambda s: any(
                    r.get("kind") == "discussion"
                    and r.get("id") == "disc-1"
                    and r.get("resolutionStatus") == "verified"
                    and r.get("isGitRepository") is True
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "disc-1 completes creation after async Git probe finishes",
                timeout_seconds=12.0,
            )

            # Part 2: Arm slow shell startup gate -> launch Codex on anonymous:2 -> enters
            # non-blocking WAITING_FOR_PROMPT state without stalling pane 1 OR discussions!
            slow_shell_arm.write_text("arm\n", encoding="utf-8")
            client.send_agent_action(
                {
                    "action": "launch",
                    "provider": "codex",
                    "targetTrayKey": "anonymous:2",
                }
            )
            wait_for_file(slow_shell_started, timeout_seconds=5.0)

            t1 = time.monotonic()
            client.send_pane_input(
                "anonymous:1",
                pane1_id,
                shell_marker_command("R4_LIVE_DURING_PROMPT_WAIT"),
            )
            client.read_pane_output_until(
                "R4_LIVE_DURING_PROMPT_WAIT", timeout_seconds=2.0
            )
            self.assertLess(
                time.monotonic() - t1,
                1.5,
                "parent event loop must NOT block while another tray waits for shell prompt",
            )

            t2 = time.monotonic()
            client.send_discussion_action(
                {
                    "action": "nudge",
                    "discussionId": "disc-1",
                    "message": "Nudge while anonymous:2 awaits prompt",
                    "requestId": "req-r4-nb-nudge",
                }
            )
            nudge_res = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionNudgeResult"
                and e.get("requestId") == "req-r4-nb-nudge",
                "discussion nudge completes while anonymous:2 waits for prompt",
                timeout_seconds=2.0,
            )
            self.assertIs(nudge_res.get("ok"), True)
            self.assertLess(time.monotonic() - t2, 1.5)

            # Release slow shell gate -> pending Codex launch on anonymous:2 completes!
            slow_shell_release.write_text("go\n", encoding="utf-8")
            client.read_parent_status_where(
                lambda s: any(
                    r.get("kind") != "discussion"
                    and r.get("provider") == "codex"
                    and r.get("trayKey") == "anonymous:2"
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "pending agent launch on anonymous:2 finishes once shell prompt becomes ready",
                timeout_seconds=10.0,
            )
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_round5_watcher_failures_and_closed_agent_inject_rejection(self):
        port = free_loopback_port()
        tmp_dir = Path(os.environ["TEST_TMPDIR"]) / f"discussion-r5-a-{port}"
        home_dir = (tmp_dir / "fake-home").resolve()
        project_dir = (tmp_dir / "r5-project").resolve()
        home_dir.mkdir(parents=True, exist_ok=True)
        project_dir.mkdir(parents=True, exist_ok=True)
        parent_bin = runfile_path("src/parent/workspace_parent")

        # 1. R5-H2 Direct test: helper dies after watcher readiness BEFORE Phase 2 commit.
        # 0-byte EOF on exec_pipe MUST write exec_fail:... (NEVER false-positive "ok")!
        kill_ticket = tmp_dir / "kill.ticket"
        kill_claimed = tmp_dir / "kill.claimed"
        kill_committed = tmp_dir / "kill.committed"
        kill_status = tmp_dir / "kill.status"
        kill_flag = tmp_dir / "kill.before.commit"
        kill_marker = tmp_dir / "kill.provider.ran"
        kill_ticket.write_text("launch\n", encoding="utf-8")
        kill_flag.write_text("die\n", encoding="utf-8")

        kill_proc = subprocess.run(
            [
                parent_bin,
                "--verified-launch",
                str(kill_ticket),
                str(kill_claimed),
                str(kill_committed),
                str(kill_status),
                str(project_dir),
                "--",
                "/bin/sh",
                "-c",
                f'printf ran > "{kill_marker}"',
            ],
            env={
                **os.environ,
                "MOE_TEST_VERIFIED_LAUNCH_KILL_BEFORE_COMMIT_FILE": str(kill_flag),
            },
            capture_output=True,
            text=True,
            timeout=10.0,
            check=False,
        )
        self.assertEqual(kill_proc.returncode, 99)
        self.assertFalse(kill_committed.exists())
        self.assertFalse(kill_marker.exists())
        status_text = wait_for_file(kill_status, timeout_seconds=5.0).strip()
        self.assertTrue(
            status_text.startswith("exec_fail:"),
            f"0-byte EOF before commit must emit exec_fail, got: {status_text!r}",
        )

        # 2. Live bridge: R5-H2 watcher publication failure -> WAITING_FOR_COMMITTED_STATUS
        # timeout MUST fail closed (ok=False, zero bound implementer, zero phantom agent) AND
        # R5-H1 server-side injectPrompt on a closed agent MUST be rejected with zero bytes
        # reaching the underlying shell!
        watcher_fail_flag = tmp_dir / "watcher-fail.flag"
        closed_exit_flag = tmp_dir / "codex-closed-exit.flag"
        fake_agy = write_executable_script(
            tmp_dir / "fake-agy-r5.sh",
            """#!/bin/sh
printf '%s\\n' '{"event":"result","result":{"conversation_id":"agy-r5-1","status":"SUCCESS","response":"Proposal.\\n```json\\n{\\"verdict\\":\\"PROPOSAL\\",\\"brief\\":\\"Round 5 watcher and inject safety.\\",\\"points\\":[{\\"point_id\\":\\"p1\\",\\"revision\\":1,\\"title\\":\\"Confirm\\",\\"recommendation\\":\\"Fail closed\\"}],\\"point_stances\\":[{\\"point_id\\":\\"p1\\",\\"revision\\":1,\\"stance\\":\\"support\\",\\"rationale\\":\\"Safe\\"}]}\\n```"}}'
""",
        )
        fake_codex = write_executable_script(
            tmp_dir / "fake-codex-r5.sh",
            f"""#!/bin/sh
if [ "$1" = "exec" ]; then
  out=''
  while [ $# -gt 0 ]; do
    if [ "$1" = "-o" ] && [ $# -ge 2 ]; then
      out="$2"
      shift 2
      continue
    fi
    shift
  done
  cat <<'EOF' > "$out"
Agreed.
```json
{{"verdict":"AGREED","point_stances":[{{"point_id":"p1","revision":1,"stance":"support","rationale":"Safe"}}]}}
```
EOF
  printf '%s\\n' '{{"type":"turn.completed"}}'
  exit 0
fi
if [ -f "{closed_exit_flag}" ]; then
  printf '{{"session_id":"codex-r5-closed-99","hook_event_name":"Stop","prompt":"Done"}}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
  exit 0
fi
if [ -n "${{MOE_AGENT_HOOK_FORWARDER:-}}" ]; then
  printf '{{"hook_event_name":"SessionStart"}}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null 2>&1 || true
fi
exec sleep 30
""",
        )

        process = start_bridge(
            port,
            cwd=home_dir,
            extra_environment={
                "HOME": str(home_dir),
                "MOE_AGY_COMMAND": fake_agy,
                "MOE_CODEX_COMMAND": fake_codex,
                "MOE_TEST_VERIFIED_LAUNCH_WATCHER_FAIL_FILE": str(watcher_fail_flag),
            },
        )
        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            initial = client.read_parent_status_until({"trayKey": "anonymous:1"})
            pane1_id = int(initial["paneView"]["focusedPane"])
            client.send_pane_input(
                "anonymous:1", pane1_id, shell_marker_command("R5A_READY")
            )
            client.read_pane_output_until("R5A_READY", timeout_seconds=5.0)

            client.send_discussion_action(
                {
                    "action": "create",
                    "mode": "iterative",
                    "topic": "Round 5 watcher failure check",
                    "workspacePath": str(project_dir),
                    "participants": ["antigravity", "codex"],
                }
            )
            settled = client.read_parent_status_where(
                lambda s: any(
                    r.get("kind") == "discussion"
                    and r.get("id") == "disc-1"
                    and r.get("resolutionStatus") == "verified"
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "disc-1 settled for watcher failure test",
                timeout_seconds=12.0,
            )
            rev = int(
                next(
                    r
                    for r in settled["agentQueue"]["sessions"]
                    if r.get("id") == "disc-1"
                )["summaryRevision"]
            )

            # Arm watcher publication failure -> helper commits Phase 2, watcher skips writing
            # status -> parent WAITING_FOR_COMMITTED_STATUS expires -> MUST emit ok=False!
            watcher_fail_flag.write_text("drop-status\n", encoding="utf-8")
            client.send_discussion_action(
                {
                    "action": "handoff",
                    "discussionId": "disc-1",
                    "summaryRevision": rev,
                    "provider": "codex",
                    "prompt": "Must not succeed without watcher status",
                    "requestId": "req-r5-watcher-fail",
                }
            )
            watcher_res = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionHandoffResult"
                and e.get("requestId") == "req-r5-watcher-fail",
                "watcher failure aborts handoff with ok=False",
                timeout_seconds=10.0,
            )
            self.assertIs(watcher_res.get("ok"), False)
            watcher_fail_flag.unlink()

            # Unconditional status observation: zero phantom agents & no bound implementer!
            before_open = bool(settled.get("agentQueue", {}).get("sidePaneOpen", False))
            client.send_agent_action({"action": "toggleSidePane"})
            after_watcher = client.read_parent_status_where(
                lambda s: bool(s.get("agentQueue", {}).get("sidePaneOpen", False))
                != before_open,
                "unconditional status after watcher failure",
                timeout_seconds=6.0,
            )
            self.assertEqual(
                [
                    r
                    for r in after_watcher.get("agentQueue", {}).get("sessions", [])
                    if r.get("kind") != "discussion"
                ],
                [],
            )
            disc_row = next(
                r
                for r in after_watcher["agentQueue"]["sessions"]
                if r.get("id") == "disc-1"
            )
            self.assertFalse(bool(disc_row.get("boundImplementerSessionId")))

            # Ensure pane 1 shell prompt is ready after watcher-failure cleanup before launching Codex.
            focused_pane_id = int(after_watcher["paneView"]["focusedPane"])
            client.send_pane_input(
                "anonymous:1",
                focused_pane_id,
                shell_marker_command("R5_AFTER_WATCHER_READY"),
            )
            client.read_pane_output_until("R5_AFTER_WATCHER_READY", timeout_seconds=5.0)

            # R5-H1 Live server-side check: launch a resumable Codex session that exits back to
            # shell (remaining in registry as state="closed"), then send injectPrompt for that
            # closed session -> MUST be rejected with zero bytes reaching the shell!
            closed_exit_flag.write_text("exit\n", encoding="utf-8")
            closed_status = launch_codex_when_prompt_ready(
                client,
                lambda s: any(
                    r.get("kind") != "discussion"
                    and r.get("provider") == "codex"
                    and r.get("state") == "closed"
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "codex session exits back to shell as closed",
                timeout_seconds=14.0,
            )
            closed_agent = next(
                r
                for r in closed_status["agentQueue"]["sessions"]
                if r.get("kind") != "discussion" and r.get("state") == "closed"
            )
            closed_id = closed_agent["id"]
            closed_pane_id = int(closed_agent["paneId"])
            shell_leak_file = tmp_dir / "shell-leak.txt"

            client.send_agent_action(
                {
                    "action": "injectPrompt",
                    "sessionId": closed_id,
                    "initialPrompt": f"printf leaked > {shell_leak_file}",
                    "submit": True,
                }
            )
            client.read_parent_status_where(
                lambda s: "closed"
                in str(s.get("agentQueue", {}).get("notice", "")).lower(),
                "server rejects injectPrompt for closed agent",
                timeout_seconds=6.0,
            )
            # Run a real shell marker on that exact pane and verify the rejected prompt NEVER ran!
            client.send_pane_input(
                "anonymous:1",
                closed_pane_id,
                shell_marker_command("R5_AFTER_CLOSED_REJECT"),
            )
            client.read_pane_output_until("R5_AFTER_CLOSED_REJECT", timeout_seconds=5.0)
            self.assertFalse(
                shell_leak_file.exists(),
                "R5-H1: rejected injectPrompt for closed agent MUST NEVER execute in shell",
            )
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_round5_async_handoff_invalidation_and_tray_clear_cancels_pending_create(
        self,
    ):
        port = free_loopback_port()
        tmp_dir = Path(os.environ["TEST_TMPDIR"]) / f"discussion-r5-b-{port}"
        home_dir = (tmp_dir / "fake-home").resolve()
        project_dir = (tmp_dir / "r5-non-git").resolve()
        git_project = (tmp_dir / "r5-git-tray2").resolve()
        home_dir.mkdir(parents=True, exist_ok=True)
        project_dir.mkdir(parents=True, exist_ok=True)
        (git_project / ".git" / "objects").mkdir(parents=True, exist_ok=True)
        (git_project / ".git" / "refs").mkdir(parents=True, exist_ok=True)
        (git_project / ".git" / "HEAD").write_text(
            "ref: refs/heads/main\n", encoding="utf-8"
        )

        git_probe_started = tmp_dir / "git-probe.started"
        git_probe_release = tmp_dir / "git-probe.release"
        slow_shell_arm = tmp_dir / "slow-shell.arm"
        slow_shell_started = tmp_dir / "slow-shell.started"
        slow_shell_release = tmp_dir / "slow-shell.release"
        handoff_marker = tmp_dir / "obsolete-handoff.ran"

        rc_gate = (
            f'if [ -f "{slow_shell_arm}" ]; then\n'
            f'  printf "started\\n" > "{slow_shell_started}"\n'
            f'  while [ ! -f "{slow_shell_release}" ]; do\n'
            f"    sleep 0.02\n"
            f"  done\n"
            f"fi\n"
        )
        (home_dir / ".bashrc").write_text(rc_gate, encoding="utf-8")
        (home_dir / ".zshrc").write_text(rc_gate, encoding="utf-8")

        fake_slow_git = write_executable_script(
            tmp_dir / "fake-slow-git-r5.sh",
            f"""#!/bin/sh
printf 'started\\n' > "{git_probe_started}"
while [ ! -f "{git_probe_release}" ]; do
  sleep 0.02
done
printf 'true\\n'
""",
        )
        fake_agy = write_executable_script(
            tmp_dir / "fake-agy-r5b.sh",
            """#!/bin/sh
printf '%s\\n' '{"event":"result","result":{"conversation_id":"agy-r5b-1","status":"SUCCESS","response":"Proposal.\\n```json\\n{\\"verdict\\":\\"PROPOSAL\\",\\"brief\\":\\"Async lifecycle brief.\\",\\"points\\":[{\\"point_id\\":\\"p1\\",\\"revision\\":1,\\"title\\":\\"Lifecycle\\",\\"recommendation\\":\\"Invalidate stale pending ops\\"}],\\"point_stances\\":[{\\"point_id\\":\\"p1\\",\\"revision\\":1,\\"stance\\":\\"support\\",\\"rationale\\":\\"Consistent\\"}]}\\n```"}}'
""",
        )
        fake_codex = write_executable_script(
            tmp_dir / "fake-codex-r5b.sh",
            f"""#!/bin/sh
if [ "$1" = "exec" ]; then
  out=''
  while [ $# -gt 0 ]; do
    if [ "$1" = "-o" ] && [ $# -ge 2 ]; then
      out="$2"
      shift 2
      continue
    fi
    shift
  done
  cat <<'EOF' > "$out"
Agreed.
```json
{{"verdict":"AGREED","point_stances":[{{"point_id":"p1","revision":1,"stance":"support","rationale":"Consistent"}}]}}
```
EOF
  printf '%s\\n' '{{"type":"turn.completed"}}'
  exit 0
fi
printf 'ran\\n' > "{handoff_marker}"
if [ -n "${{MOE_AGENT_HOOK_FORWARDER:-}}" ]; then
  printf '{{"hook_event_name":"SessionStart"}}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null 2>&1 || true
fi
exec sleep 30
""",
        )

        process = start_bridge(
            port,
            cwd=home_dir,
            extra_environment={
                "HOME": str(home_dir),
                "ZDOTDIR": str(home_dir),
                "MOE_DISCUSSION_GIT_EXECUTABLE": fake_slow_git,
                "MOE_AGY_COMMAND": fake_agy,
                "MOE_CODEX_COMMAND": fake_codex,
            },
        )
        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            initial = client.read_parent_status_until({"trayKey": "anonymous:1"})
            pane1_id = int(initial["paneView"]["focusedPane"])
            client.send_pane_input(
                "anonymous:1", pane1_id, shell_marker_command("R5B_WARMUP")
            )
            client.read_pane_output_until("R5B_WARMUP", timeout_seconds=5.0)

            # Part 1 (R5-H5): Create and settle disc-1 on anonymous:1. Make pane 1 busy so
            # handoff splits a new pane whose shell startup blocks on slow_shell_arm
            # (WAITING_FOR_PROMPT). While pending, nudge disc-1 -> MUST invalidate the pending
            # handoff (ok=False) and NEVER launch or bind the obsolete implementer!
            client.send_discussion_action(
                {
                    "action": "create",
                    "mode": "iterative",
                    "topic": "R5 async handoff invalidation",
                    "workspacePath": str(project_dir),
                    "participants": ["antigravity", "codex"],
                }
            )
            settled = client.read_parent_status_where(
                lambda s: any(
                    r.get("kind") == "discussion"
                    and r.get("id") == "disc-1"
                    and r.get("resolutionStatus") == "verified"
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "disc-1 settled on anonymous:1",
                timeout_seconds=12.0,
            )
            rev = int(
                next(
                    r
                    for r in settled["agentQueue"]["sessions"]
                    if r.get("id") == "disc-1"
                )["summaryRevision"]
            )

            # Occupy pane 1 with sleep 30 so handoff must auto-split a new pane, and arm slow rc!
            client.send_pane_input(
                "anonymous:1",
                pane1_id,
                b"printf 'PANE1_SLEEPING_R5\\n'; sleep 30\r",
            )
            client.read_pane_output_until("PANE1_SLEEPING_R5", timeout_seconds=5.0)
            time.sleep(0.15)
            slow_shell_arm.write_text("arm\n", encoding="utf-8")
            client.send_discussion_action(
                {
                    "action": "handoff",
                    "discussionId": "disc-1",
                    "summaryRevision": rev,
                    "provider": "codex",
                    "prompt": "Obsolete prompt approved at rev 1",
                    "requestId": "req-r5-stale-handoff",
                }
            )
            wait_for_file(slow_shell_started, timeout_seconds=5.0)

            # While handoff is actively held in WAITING_FOR_PROMPT, nudge disc-1!
            client.send_discussion_action(
                {
                    "action": "nudge",
                    "discussionId": "disc-1",
                    "message": "Change architecture before handoff launches",
                    "requestId": "req-r5-nudge-invalidates",
                }
            )
            invalidated_handoff = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionHandoffResult"
                and e.get("requestId") == "req-r5-stale-handoff",
                "nudge invalidates pending WAITING_FOR_PROMPT handoff",
                timeout_seconds=6.0,
            )
            self.assertIs(invalidated_handoff.get("ok"), False)
            slow_shell_arm.unlink()
            slow_shell_release.write_text("go\n", encoding="utf-8")

            # Wait for nudged disc-1 to settle at newer summaryRevision and confirm ZERO obsolete
            # implementer ever ran or bound!
            settled_after_nudge = client.read_parent_status_where(
                lambda s: any(
                    r.get("kind") == "discussion"
                    and r.get("id") == "disc-1"
                    and r.get("resolutionStatus") == "verified"
                    and int(r.get("summaryRevision", 0)) > rev
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "disc-1 resettles after nudge",
                timeout_seconds=12.0,
            )
            time.sleep(0.3)
            self.assertFalse(
                handoff_marker.exists(),
                "R5-H5: invalidated pending handoff must NEVER execute provider after shell becomes ready",
            )
            disc_after = next(
                r
                for r in settled_after_nudge["agentQueue"]["sessions"]
                if r.get("id") == "disc-1"
            )
            self.assertFalse(bool(disc_after.get("boundImplementerSessionId")))

            # Part 2 (R5-H6): Switch to anonymous:2, start discussion creation on git_project
            # (blocks on slow Git probe), call clearTray on anonymous:2 BEFORE releasing probe ->
            # releasing probe MUST NOT create a resurrected discussion for destroyed anonymous:2!
            client.send_tray_switch(2)
            client.read_parent_status_until({"trayKey": "anonymous:2"})
            client.send_discussion_action(
                {
                    "action": "create",
                    "mode": "iterative",
                    "topic": "Must cancel on clearTray during Git probe",
                    "trayKey": "anonymous:2",
                    "workspacePath": str(git_project),
                    "participants": ["antigravity", "codex"],
                }
            )
            wait_for_file(git_probe_started, timeout_seconds=5.0)

            client.send_agent_action({"action": "clearTray", "trayKey": "anonymous:2"})
            client.read_parent_status_where(
                lambda s: not any(
                    t.get("key") == "anonymous:2" and t.get("live") is True
                    for t in s.get("trays", [])
                ),
                "anonymous:2 cleared while Git probe held",
                timeout_seconds=6.0,
            )
            git_probe_release.write_text("go\n", encoding="utf-8")
            time.sleep(0.3)
            before_side = bool(
                settled_after_nudge.get("agentQueue", {}).get("sidePaneOpen", False)
            )
            client.send_agent_action({"action": "toggleSidePane"})
            after_probe = client.read_parent_status_where(
                lambda s: bool(s.get("agentQueue", {}).get("sidePaneOpen", False))
                != before_side,
                "unconditional status after releasing cancelled Git probe",
                timeout_seconds=6.0,
            )
            self.assertEqual(
                [
                    r
                    for r in after_probe.get("agentQueue", {}).get("sessions", [])
                    if r.get("kind") == "discussion"
                    and r.get("trayKey") == "anonymous:2"
                ],
                [],
                "R5-H6: clearTray during held Git probe MUST cancel pending discussion creation",
            )
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_round6_exec_proof_pgid_cleanup_picker_archive_and_nudge_validation(self):
        port = free_loopback_port()
        tmp_dir = Path(os.environ["TEST_TMPDIR"]) / f"discussion-r6-{port}"
        home_dir = (tmp_dir / "fake-home").resolve()
        project_dir = (tmp_dir / "r6-project").resolve()
        git_project = (tmp_dir / "r6-git-tray2").resolve()
        home_dir.mkdir(parents=True, exist_ok=True)
        project_dir.mkdir(parents=True, exist_ok=True)
        (git_project / ".git" / "objects").mkdir(parents=True, exist_ok=True)
        (git_project / ".git" / "refs").mkdir(parents=True, exist_ok=True)
        (git_project / ".git" / "HEAD").write_text(
            "ref: refs/heads/main\n", encoding="utf-8"
        )
        parent_bin = runfile_path("src/parent/workspace_parent")

        # 1. R6-H2 Direct --verified-launch test: child dies AFTER Phase 2 commit and AFTER
        # writing armed byte 'A' but BEFORE execvp() -> kernel /proc/<child>/comm still holds
        # the arm sentinel, so supervisor MUST publish exec_fail:... (NEVER false-positive "ok")!
        arm_ticket = tmp_dir / "arm.ticket"
        arm_claimed = tmp_dir / "arm.claimed"
        arm_committed = tmp_dir / "arm.committed"
        arm_status = tmp_dir / "arm.status"
        arm_kill_flag = tmp_dir / "arm.kill"
        arm_marker = tmp_dir / "arm.provider.ran"
        arm_ticket.write_text("launch\n", encoding="utf-8")
        arm_kill_flag.write_text("die\n", encoding="utf-8")

        arm_proc = subprocess.run(
            [
                parent_bin,
                "--verified-launch",
                str(arm_ticket),
                str(arm_claimed),
                str(arm_committed),
                str(arm_status),
                str(project_dir),
                "--",
                "/bin/sh",
                "-c",
                f'printf ran > "{arm_marker}"',
            ],
            env={
                **os.environ,
                "MOE_TEST_VERIFIED_LAUNCH_KILL_AFTER_ARM_FILE": str(arm_kill_flag),
            },
            capture_output=True,
            text=True,
            timeout=10.0,
            check=False,
        )
        self.assertEqual(arm_proc.returncode, 98)
        self.assertTrue(arm_committed.exists())
        self.assertFalse(arm_marker.exists())
        arm_status_text = wait_for_file(arm_status, timeout_seconds=5.0).strip()
        self.assertTrue(
            arm_status_text.startswith("exec_fail:"),
            f"R6-H2: post-arm pre-exec death must emit exec_fail, got: {arm_status_text!r}",
        )

        # Unconfirmed clean exit 0 emits "unconfirmed_clean_exit" (NEVER false-positive "ok"),
        # while a fast-exiting hook-confirmed provider emits "ok".
        fast_ticket = tmp_dir / "fast.ticket"
        fast_claimed = tmp_dir / "fast.claimed"
        fast_committed = tmp_dir / "fast.committed"
        fast_status = tmp_dir / "fast.status"
        fast_ticket.write_text("launch\n", encoding="utf-8")
        fast_proc = subprocess.run(
            [
                parent_bin,
                "--verified-launch",
                str(fast_ticket),
                str(fast_claimed),
                str(fast_committed),
                str(fast_status),
                str(project_dir),
                "--",
                "/bin/sh",
                "-c",
                "exit 0",
            ],
            capture_output=True,
            text=True,
            timeout=10.0,
            check=False,
        )
        self.assertEqual(fast_proc.returncode, 0)
        self.assertTrue(fast_committed.exists())
        self.assertEqual(
            wait_for_file(fast_status, timeout_seconds=5.0).strip(),
            "unconfirmed_clean_exit",
        )

        fast_hook_ticket = tmp_dir / "fast-hook.ticket"
        fast_hook_claimed = tmp_dir / "fast-hook.claimed"
        fast_hook_committed = tmp_dir / "fast-hook.committed"
        fast_hook_status = tmp_dir / "fast-hook.status"
        fast_hook_ticket.write_text("launch\n", encoding="utf-8")
        with LocalEventSocketServer() as ev_server:
            fast_hook_proc = subprocess.run(
                [
                    parent_bin,
                    "--verified-launch",
                    str(fast_hook_ticket),
                    str(fast_hook_claimed),
                    str(fast_hook_committed),
                    str(fast_hook_status),
                    str(project_dir),
                    "--",
                    "/bin/sh",
                    "-c",
                    'printf \'{"hook_event_name":"SessionStart"}\' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null',
                ],
                env={**os.environ, **ev_server.env_for(parent_bin)},
                capture_output=True,
                text=True,
                timeout=10.0,
                check=False,
            )
            self.assertEqual(fast_hook_proc.returncode, 0)
            self.assertTrue(fast_hook_committed.exists())
            self.assertEqual(
                wait_for_file(fast_hook_status, timeout_seconds=5.0).strip(), "ok"
            )

        # 2. Live bridge checks for R6-H6, R6-H8, R6-H5, and R6-M2.
        watcher_fail_flag = tmp_dir / "r6-watcher-fail.flag"
        pause_flag = tmp_dir / "r6-pause.flag"
        fast_hook_exit_flag = tmp_dir / "r6-fast-hook-exit.flag"
        hook_exit_marker = tmp_dir / "r6-hook-exit.done"
        picker_archive_arm = tmp_dir / "r6-picker-archive.arm"
        picker_archive_ran = tmp_dir / "r6-picker-archive.ran"
        unrelated_pid_file = tmp_dir / "r6-unrelated-sleep.pid"
        git_probe_started = tmp_dir / "r6-git-probe.started"
        git_probe_release = tmp_dir / "r6-git-probe.release"

        fake_slow_git = write_executable_script(
            tmp_dir / "fake-slow-git-r6.sh",
            f"""#!/bin/sh
printf 'started\\n' > "{git_probe_started}"
while [ ! -f "{git_probe_release}" ]; do
  sleep 0.02
done
printf 'true\\n'
""",
        )
        fake_agy = write_executable_script(
            tmp_dir / "fake-agy-r6.sh",
            """#!/bin/sh
printf '%s\\n' '{"event":"result","result":{"conversation_id":"agy-r6-1","status":"SUCCESS","response":"Proposal.\\n```json\\n{\\"verdict\\":\\"PROPOSAL\\",\\"brief\\":\\"Round 6 hardening brief.\\",\\"points\\":[{\\"point_id\\":\\"p1\\",\\"revision\\":1,\\"title\\":\\"Safety\\",\\"recommendation\\":\\"Scope PGID and picker archive\\"}],\\"point_stances\\":[{\\"point_id\\":\\"p1\\",\\"revision\\":1,\\"stance\\":\\"support\\",\\"rationale\\":\\"Safe\\"}]}\\n```"}}'
""",
        )
        fake_codex = write_executable_script(
            tmp_dir / "fake-codex-r6.sh",
            f"""#!/bin/sh
if [ "$1" = "exec" ]; then
  out=''
  while [ $# -gt 0 ]; do
    if [ "$1" = "-o" ] && [ $# -ge 2 ]; then
      out="$2"
      shift 2
      continue
    fi
    shift
  done
  cat <<'EOF' > "$out"
Agreed.
```json
{{"verdict":"AGREED","point_stances":[{{"point_id":"p1","revision":1,"stance":"support","rationale":"Safe"}}]}}
```
EOF
  printf '%s\\n' '{{"type":"turn.completed"}}'
  exit 0
fi
if [ -f "{fast_hook_exit_flag}" ]; then
  printf '{{"session_id":"codex-r6-identified-88","hook_event_name":"Stop","prompt":"Identified"}}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
  printf 'done\\n' > "{hook_exit_marker}"
  exit 0
fi
if [ -f "{picker_archive_arm}" ]; then
  printf 'ran\\n' > "{picker_archive_ran}"
fi
if [ -n "${{MOE_AGENT_HOOK_FORWARDER:-}}" ]; then
  printf '{{"hook_event_name":"SessionStart"}}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null 2>&1 || true
fi
exec sleep 30
""",
        )

        runtime_dir = (tmp_dir / "runtime").resolve()
        runtime_dir.mkdir(parents=True, exist_ok=True)
        verified_dir = runtime_dir / f"moe-verified-launch-{os.getuid()}"
        process = start_bridge(
            port,
            cwd=home_dir,
            extra_environment={
                "HOME": str(home_dir),
                "XDG_RUNTIME_DIR": str(runtime_dir),
                "MOE_DISCUSSION_GIT_EXECUTABLE": fake_slow_git,
                "MOE_AGY_COMMAND": fake_agy,
                "MOE_CODEX_COMMAND": fake_codex,
                "MOE_TEST_VERIFIED_LAUNCH_WATCHER_FAIL_FILE": str(watcher_fail_flag),
                "MOE_TEST_VERIFIED_LAUNCH_PAUSE_FILE": str(pause_flag),
            },
        )
        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            initial = client.read_parent_status_until({"trayKey": "anonymous:1"})
            pane1_id = int(initial["paneView"]["focusedPane"])
            client.send_pane_input(
                "anonymous:1", pane1_id, shell_marker_command("R6_WARMUP")
            )
            client.read_pane_output_until("R6_WARMUP", timeout_seconds=5.0)

            client.send_discussion_action(
                {
                    "action": "create",
                    "mode": "iterative",
                    "topic": "Round 6 end-to-end checks",
                    "workspacePath": str(project_dir),
                    "participants": ["antigravity", "codex"],
                }
            )
            settled = client.read_parent_status_where(
                lambda s: any(
                    r.get("kind") == "discussion"
                    and r.get("id") == "disc-1"
                    and r.get("resolutionStatus") == "verified"
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "disc-1 settled for R6 checks",
                timeout_seconds=12.0,
            )
            rev = int(
                next(
                    r
                    for r in settled["agentQueue"]["sessions"]
                    if r.get("id") == "disc-1"
                )["summaryRevision"]
            )

            # Check A (R6-H6): Reject browser answeredDecisionIds with embedded control chars!
            client.send_discussion_action(
                {
                    "action": "nudge",
                    "discussionId": "disc-1",
                    "message": "Proceed",
                    "answeredDecisionIds": ["u1\nlegacy"],
                    "requestId": "req-r6-bad-ans",
                }
            )
            bad_nudge = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionNudgeResult"
                and e.get("requestId") == "req-r6-bad-ans",
                "invalid control-char answeredDecisionId rejected",
                timeout_seconds=6.0,
            )
            self.assertIs(bad_nudge.get("ok"), False)

            # Check B (R6-H8): Watcher publication failure + fast provider hook identification +
            # immediate exit -> user starts unrelated `sleep 30` in that pane -> timeout MUST
            # fail closed (ok=False), discard the already-identified provisional session (ZERO
            # phantom agents!), AND leave the unrelated `sleep 30` alive!
            watcher_fail_flag.write_text("drop\n", encoding="utf-8")
            fast_hook_exit_flag.write_text("exit\n", encoding="utf-8")
            client.send_discussion_action(
                {
                    "action": "handoff",
                    "discussionId": "disc-1",
                    "summaryRevision": rev,
                    "provider": "codex",
                    "prompt": "Must abort cleanly without killing unrelated foreground",
                    "requestId": "req-r6-h8",
                }
            )
            wait_for_file(hook_exit_marker, timeout_seconds=8.0)
            time.sleep(0.2)
            client.send_pane_input(
                "anonymous:1",
                pane1_id,
                f'sh -c \'printf "%s\\n" "$$" > "{unrelated_pid_file}"; exec sleep 30\'\r'.encode(
                    "utf-8"
                ),
            )
            unrelated_pid = int(
                wait_for_file(unrelated_pid_file, timeout_seconds=5.0).strip()
            )
            h8_res = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionHandoffResult"
                and e.get("requestId") == "req-r6-h8",
                "R6-H8 watcher timeout aborts handoff",
                timeout_seconds=12.0,
            )
            self.assertIs(h8_res.get("ok"), False)
            watcher_fail_flag.unlink()
            fast_hook_exit_flag.unlink()

            before_side = bool(settled.get("agentQueue", {}).get("sidePaneOpen", False))
            client.send_agent_action({"action": "toggleSidePane"})
            after_h8 = client.read_parent_status_where(
                lambda s: bool(s.get("agentQueue", {}).get("sidePaneOpen", False))
                != before_side,
                "unconditional status after R6-H8 timeout",
                timeout_seconds=6.0,
            )
            self.assertEqual(
                [
                    r
                    for r in after_h8.get("agentQueue", {}).get("sessions", [])
                    if r.get("kind") != "discussion"
                ],
                [],
                "R6-H8: identified provisional launch must be discarded on watcher timeout",
            )
            time.sleep(0.2)
            os.kill(unrelated_pid, 0)  # Must NOT raise ProcessLookupError!

            # Cleanly terminate unrelated sleep so pane 1 returns to shell prompt.
            client.send_pane_input("anonymous:1", pane1_id, b"\x03")
            wait_for_process_exit(unrelated_pid, timeout_seconds=4.0)
            client.send_pane_input(
                "anonymous:1", pane1_id, shell_marker_command("R6_AFTER_H8")
            )
            client.read_pane_output_until("R6_AFTER_H8", timeout_seconds=5.0)

            # Check C (R6-H5 Part 1): Recent picker archive (agent action archive without
            # sessionId) MUST revoke a pending claimed-ticket handoff before Phase 2 commit!
            pause_flag.write_text("hold\n", encoding="utf-8")
            picker_archive_arm.write_text("arm\n", encoding="utf-8")
            picker_req_id = start_claimed_handoff(
                client,
                {
                    "action": "handoff",
                    "discussionId": "disc-1",
                    "summaryRevision": rev,
                    "provider": "codex",
                    "prompt": "Must be revoked by Recent picker archive",
                    "requestId": "req-r6-picker-archive",
                },
                verified_dir,
            )
            client.send_agent_action({"action": "togglePicker"})
            client.read_parent_status_where(
                lambda s: s.get("overlay") == "agentPicker",
                "agent picker opened",
                timeout_seconds=6.0,
            )
            client.send_agent_action({"action": "archive"})
            picker_res = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionHandoffResult"
                and e.get("requestId") == picker_req_id,
                "Recent picker archive revokes pending handoff",
                timeout_seconds=8.0,
            )
            self.assertIs(picker_res.get("ok"), False)
            pause_flag.unlink()
            picker_archive_arm.unlink()
            time.sleep(0.3)
            self.assertFalse(
                picker_archive_ran.exists(),
                "R6-H5: Recent picker archive must prevent provider exec after pause release",
            )

            # Check D (R6-H5 Part 2): Navigating to another pane while handoff is in flight
            # MUST preserve user focus on that pane once handoff completes!
            client.send_agent_action({"action": "launchShell"})
            two_panes = client.read_parent_status_where(
                lambda s: len(
                    [p for p in s.get("panes", []) if p.get("trayKey") == "anonymous:1"]
                )
                >= 2,
                "second shell pane opened in anonymous:1",
                timeout_seconds=8.0,
            )
            other_pane_id = int(
                next(
                    p["paneId"]
                    for p in two_panes["panes"]
                    if p.get("trayKey") == "anonymous:1"
                    and int(p["paneId"]) != pane1_id
                )
            )
            client.send_agent_action(
                {
                    "action": "focusPane",
                    "trayKey": "anonymous:1",
                    "panes": [pane1_id],
                }
            )
            client.read_parent_status_where(
                lambda s: str(s.get("paneView", {}).get("focusedPane"))
                == str(pane1_id),
                "focused pane 1 before reopening disc-1",
                timeout_seconds=6.0,
            )
            client.send_pane_input(
                "anonymous:1", pane1_id, shell_marker_command("R6_PANE1_READY")
            )
            client.read_pane_output_until("R6_PANE1_READY", timeout_seconds=5.0)

            client.send_discussion_action(
                {"action": "reopen", "discussionId": "disc-1"}
            )
            reopened = client.read_parent_status_where(
                lambda s: s.get("agentQueue", {}).get("openDiscussionId") == "disc-1",
                "disc-1 reopened for focus guard check",
                timeout_seconds=8.0,
            )
            reopen_rev = int(
                next(
                    r
                    for r in reopened["agentQueue"]["sessions"]
                    if r.get("id") == "disc-1"
                )["summaryRevision"]
            )
            pause_flag.write_text("hold\n", encoding="utf-8")
            focus_req_id = start_claimed_handoff(
                client,
                {
                    "action": "handoff",
                    "discussionId": "disc-1",
                    "summaryRevision": reopen_rev,
                    "provider": "codex",
                    "prompt": "Focus guard handoff",
                    "requestId": "req-r6-focus-guard",
                },
                verified_dir,
            )
            client.send_agent_action(
                {
                    "action": "focusPane",
                    "trayKey": "anonymous:1",
                    "panes": [other_pane_id],
                }
            )
            client.read_parent_status_where(
                lambda s: str(s.get("paneView", {}).get("focusedPane"))
                == str(other_pane_id)
                and not s.get("agentQueue", {}).get("openDiscussionId"),
                "navigated to other pane while handoff held",
                timeout_seconds=6.0,
            )
            pause_flag.unlink()
            interleaved_focus_statuses: list[dict] = []
            focus_res = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionHandoffResult"
                and e.get("requestId") == focus_req_id,
                "held handoff succeeds after navigation",
                timeout_seconds=10.0,
                captured_statuses=interleaved_focus_statuses,
            )
            self.assertIs(focus_res.get("ok"), True)
            focus_bound_pred = lambda s: any(
                r.get("kind") == "discussion"
                and r.get("id") == "disc-1"
                and bool(r.get("boundImplementerSessionId"))
                for r in s.get("agentQueue", {}).get("sessions", [])
            )
            matched_focus = [
                s for s in interleaved_focus_statuses if focus_bound_pred(s)
            ]
            after_focus = (
                matched_focus[-1]
                if matched_focus
                else client.read_parent_status_where(
                    focus_bound_pred,
                    "disc-1 bound after handoff",
                    timeout_seconds=8.0,
                )
            )
            self.assertEqual(
                str(after_focus.get("paneView", {}).get("focusedPane")),
                str(other_pane_id),
                "R6-H5: completed handoff must NOT steal focus away from pane user navigated to",
            )

            # Check E (R6-M2): Natural shell `exit` on anonymous:2 during held Git probe MUST
            # cancel pending discussion creation across all event-loop poll sites!
            client.send_tray_switch(2)
            tray2_status = client.read_parent_status_until({"trayKey": "anonymous:2"})
            tray2_pane_id = int(tray2_status["paneView"]["focusedPane"])
            client.send_pane_input(
                "anonymous:2", tray2_pane_id, shell_marker_command("R6_TRAY2_READY")
            )
            client.read_pane_output_until("R6_TRAY2_READY", timeout_seconds=5.0)
            client.send_discussion_action(
                {
                    "action": "create",
                    "mode": "iterative",
                    "topic": "Must cancel on natural exit during Git probe",
                    "trayKey": "anonymous:2",
                    "workspacePath": str(git_project),
                    "participants": ["antigravity", "codex"],
                }
            )
            wait_for_file(git_probe_started, timeout_seconds=5.0)
            client.send_pane_input("anonymous:2", tray2_pane_id, b"exit\r")
            exited_status = client.read_parent_status_where(
                lambda s: not any(
                    t.get("key") == "anonymous:2" and t.get("live") is True
                    for t in s.get("trays", [])
                ),
                "anonymous:2 exited naturally while Git probe held",
                timeout_seconds=8.0,
            )
            git_probe_release.write_text("go\n", encoding="utf-8")
            time.sleep(0.3)
            before_side2 = bool(
                exited_status.get("agentQueue", {}).get("sidePaneOpen", False)
            )
            client.send_agent_action({"action": "toggleSidePane"})
            after_exit = client.read_parent_status_where(
                lambda s: bool(s.get("agentQueue", {}).get("sidePaneOpen", False))
                != before_side2,
                "unconditional status after releasing probe on naturally exited tray",
                timeout_seconds=6.0,
            )
            self.assertEqual(
                [
                    r
                    for r in after_exit.get("agentQueue", {}).get("sessions", [])
                    if r.get("kind") == "discussion"
                    and r.get("trayKey") == "anonymous:2"
                ],
                [],
                "R6-M2: natural shell exit during held Git probe must cancel pending discussion create",
            )
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_round7_exec_rlimit_provisional_archive_nul_prompt_and_tray_navigation(
        self,
    ):
        port = free_loopback_port()
        tmp_dir = Path(os.environ["TEST_TMPDIR"]) / f"disc-r7-{port}"
        home_dir = tmp_dir / "home"
        project_dir = tmp_dir / "project"
        home_dir.mkdir(parents=True, exist_ok=True)
        project_dir.mkdir(parents=True, exist_ok=True)
        parent_bin = runfile_path("src/parent/workspace_parent")

        # 1. R7-H2 Direct --verified-launch verification:
        #    (a) Post-begin_new_exec dynamic-loader SIGSEGV under RLIMIT_AS=65536 MUST emit exec_fail:
        rlimit_ticket = tmp_dir / "rlimit.ticket"
        rlimit_claimed = tmp_dir / "rlimit.claimed"
        rlimit_committed = tmp_dir / "rlimit.committed"
        rlimit_status = tmp_dir / "rlimit.status"
        rlimit_ticket.write_text("launch\n", encoding="utf-8")
        rlimit_env = dict(os.environ)
        rlimit_env["MOE_TEST_VERIFIED_LAUNCH_RLIMIT_AS_BYTES"] = "65536"
        rlimit_proc = subprocess.run(
            [
                parent_bin,
                "--verified-launch",
                str(rlimit_ticket),
                str(rlimit_claimed),
                str(rlimit_committed),
                str(rlimit_status),
                str(project_dir),
                "--",
                "/bin/sh",
                "-c",
                "exit 0",
            ],
            env=rlimit_env,
            capture_output=True,
            text=True,
            timeout=10.0,
            check=False,
        )
        self.assertNotEqual(rlimit_proc.returncode, 0)
        self.assertTrue(rlimit_committed.exists())
        rlimit_status_text = wait_for_file(rlimit_status, timeout_seconds=5.0).strip()
        self.assertTrue(
            rlimit_status_text.startswith("exec_fail:"),
            f"R7-H2: post-begin_new_exec RLIMIT_AS crash must emit exec_fail, got: {rlimit_status_text!r}",
        )

        #    (b) prctl(PR_SET_NAME) failure MUST emit exec_fail: (never 'A' or "ok")!
        prctl_flag = tmp_dir / "prctl-fail.flag"
        prctl_flag.write_text("fail\n", encoding="utf-8")
        prctl_ticket = tmp_dir / "prctl.ticket"
        prctl_claimed = tmp_dir / "prctl.claimed"
        prctl_committed = tmp_dir / "prctl.committed"
        prctl_status = tmp_dir / "prctl.status"
        prctl_ticket.write_text("launch\n", encoding="utf-8")
        prctl_env = dict(os.environ)
        prctl_env["MOE_TEST_VERIFIED_LAUNCH_FAIL_PRCTL_FILE"] = str(prctl_flag)
        prctl_proc = subprocess.run(
            [
                parent_bin,
                "--verified-launch",
                str(prctl_ticket),
                str(prctl_claimed),
                str(prctl_committed),
                str(prctl_status),
                str(project_dir),
                "--",
                "/bin/sh",
                "-c",
                "exit 0",
            ],
            env=prctl_env,
            capture_output=True,
            text=True,
            timeout=10.0,
            check=False,
        )
        self.assertNotEqual(prctl_proc.returncode, 0)
        prctl_status_text = wait_for_file(prctl_status, timeout_seconds=5.0).strip()
        self.assertTrue(
            prctl_status_text.startswith("exec_fail:"),
            f"R7-H2: prctl failure must emit exec_fail, got: {prctl_status_text!r}",
        )

        #    (c) Fast unconfirmed exit 0 reports "unconfirmed_clean_exit" separately from "ok".
        fast_ticket = tmp_dir / "r7-fast.ticket"
        fast_claimed = tmp_dir / "r7-fast.claimed"
        fast_committed = tmp_dir / "r7-fast.committed"
        fast_status = tmp_dir / "r7-fast.status"
        fast_ticket.write_text("launch\n", encoding="utf-8")
        fast_proc = subprocess.run(
            [
                parent_bin,
                "--verified-launch",
                str(fast_ticket),
                str(fast_claimed),
                str(fast_committed),
                str(fast_status),
                str(project_dir),
                "--",
                "/bin/sh",
                "-c",
                "exit 0",
            ],
            capture_output=True,
            text=True,
            timeout=10.0,
            check=False,
        )
        self.assertEqual(fast_proc.returncode, 0)
        self.assertEqual(
            wait_for_file(fast_status, timeout_seconds=5.0).strip(),
            "unconfirmed_clean_exit",
        )

        # 2. Live bridge checks for R7-H6, R7-H7, R7-H5, and R7-H1.
        watcher_fail_flag = tmp_dir / "r7-watcher-fail.flag"
        pause_flag = tmp_dir / "r7-pause.flag"
        fast_hook_exit_flag = tmp_dir / "r7-fast-hook-exit.flag"
        closed_exit_flag = tmp_dir / "r7-closed-exit.flag"
        hook_exit_marker = tmp_dir / "r7-hook-exit.done"
        unrelated_pid_file = tmp_dir / "r7-unrelated-sleep.pid"

        fake_agy = write_executable_script(
            tmp_dir / "fake-agy-r7.sh",
            """#!/bin/sh
printf '%s\\n' '{"event":"result","result":{"conversation_id":"agy-r7-1","status":"SUCCESS","response":"Proposal.\\n```json\\n{\\"verdict\\":\\"PROPOSAL\\",\\"brief\\":\\"Round 7 hardening brief.\\",\\"points\\":[{\\"point_id\\":\\"p1\\",\\"revision\\":1,\\"title\\":\\"Safety\\",\\"recommendation\\":\\"Scope PGID, reject NUL, track epoch\\"}],\\"point_stances\\":[{\\"point_id\\":\\"p1\\",\\"revision\\":1,\\"stance\\":\\"support\\",\\"rationale\\":\\"Clean\\"}]}\\n```"}}'
""",
        )
        fake_codex = write_executable_script(
            tmp_dir / "fake-codex-r7.sh",
            f"""#!/bin/sh
if [ "$1" = "exec" ]; then
  out=''
  while [ $# -gt 0 ]; do
    if [ "$1" = "-o" ] && [ $# -ge 2 ]; then
      out="$2"
      shift 2
      continue
    fi
    shift
  done
  cat <<'EOF' > "$out"
Agreed.
```json
{{"verdict":"AGREED","point_stances":[{{"point_id":"p1","revision":1,"stance":"support","rationale":"Clean"}}]}}
```
EOF
  printf '%s\\n' '{{"type":"turn.completed"}}'
  exit 0
fi
if [ -f "{fast_hook_exit_flag}" ]; then
  printf '{{"session_id":"codex-r7-provisional-77","hook_event_name":"Stop","prompt":"Provisional"}}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
  printf 'done\\n' > "{hook_exit_marker}"
  exit 0
fi
if [ -f "{closed_exit_flag}" ]; then
  printf '{{"session_id":"codex-r7-closed-99","hook_event_name":"Stop","prompt":"Closing"}}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
  exit 0
fi
if [ -n "${{MOE_AGENT_HOOK_FORWARDER:-}}" ]; then
  printf '{{"hook_event_name":"SessionStart"}}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null 2>&1 || true
fi
exec sleep 30
""",
        )

        runtime_dir = (tmp_dir / "runtime").resolve()
        runtime_dir.mkdir(parents=True, exist_ok=True)
        verified_dir = runtime_dir / f"moe-verified-launch-{os.getuid()}"
        process = start_bridge(
            port,
            cwd=home_dir,
            extra_environment={
                "HOME": str(home_dir),
                "XDG_RUNTIME_DIR": str(runtime_dir),
                "MOE_AGY_COMMAND": fake_agy,
                "MOE_CODEX_COMMAND": fake_codex,
                "MOE_TEST_VERIFIED_LAUNCH_WATCHER_FAIL_FILE": str(watcher_fail_flag),
                "MOE_TEST_VERIFIED_LAUNCH_PAUSE_FILE": str(pause_flag),
            },
        )
        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            initial = client.read_parent_status_until({"trayKey": "anonymous:1"})
            pane1_id = int(initial["paneView"]["focusedPane"])
            client.send_pane_input(
                "anonymous:1", pane1_id, shell_marker_command("R7_WARMUP")
            )
            client.read_pane_output_until("R7_WARMUP", timeout_seconds=5.0)

            client.send_discussion_action(
                {
                    "action": "create",
                    "mode": "iterative",
                    "topic": "Round 7 live bridge checks",
                    "workspacePath": str(project_dir),
                    "participants": ["antigravity", "codex"],
                }
            )
            settled = client.read_parent_status_where(
                lambda s: any(
                    r.get("kind") == "discussion"
                    and r.get("id") == "disc-1"
                    and r.get("resolutionStatus") == "verified"
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "disc-1 settled for R7 checks",
                timeout_seconds=12.0,
            )
            rev = int(
                next(
                    r
                    for r in settled["agentQueue"]["sessions"]
                    if r.get("id") == "disc-1"
                )["summaryRevision"]
            )

            # Check 2 (R7-H6): Handoff prompt containing embedded NUL MUST be rejected cleanly!
            client.send_discussion_action(
                {
                    "action": "handoff",
                    "discussionId": "disc-1",
                    "summaryRevision": rev,
                    "provider": "codex",
                    "prompt": "first\x00last",
                    "requestId": "req-r7-nul-handoff",
                }
            )
            nul_res = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionHandoffResult"
                and e.get("requestId") == "req-r7-nul-handoff",
                "R7-H6 embedded NUL handoff rejected",
                timeout_seconds=6.0,
            )
            self.assertIs(nul_res.get("ok"), False)
            self.assertIn("nul", str(nul_res.get("error", "")).lower())

            # Check 3 (R7-H7): Archiving a provisional identified agent during WAITING_FOR_COMMITTED_STATUS
            # MUST revoke the pending handoff WITHOUT killing an unrelated foreground job in the pane!
            watcher_fail_flag.write_text("drop-status\n", encoding="utf-8")
            fast_hook_exit_flag.write_text("identify-and-exit\n", encoding="utf-8")
            client.send_discussion_action(
                {
                    "action": "handoff",
                    "discussionId": "disc-1",
                    "summaryRevision": rev,
                    "provider": "codex",
                    "prompt": "Provisional archive PGID check",
                    "requestId": "req-r7-h7-provisional-archive",
                }
            )
            wait_for_file(hook_exit_marker, timeout_seconds=8.0)
            provisional_status = client.read_parent_status_where(
                lambda s: any(
                    r.get("kind") != "discussion" and r.get("provider") == "codex"
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "provisional agent visible in agentQueue during WAITING_FOR_COMMITTED_STATUS",
                timeout_seconds=6.0,
            )
            provisional_id = next(
                r["id"]
                for r in provisional_status["agentQueue"]["sessions"]
                if r.get("kind") != "discussion" and r.get("provider") == "codex"
            )
            time.sleep(0.15)
            client.send_pane_input(
                "anonymous:1",
                pane1_id,
                f'sh -c \'printf "%s\\n" "$$" > "{unrelated_pid_file}"; exec sleep 30\'\r'.encode(
                    "utf-8"
                ),
            )
            unrelated_pid = int(
                wait_for_file(unrelated_pid_file, timeout_seconds=5.0).strip()
            )
            client.send_agent_action({"action": "archive", "sessionId": provisional_id})
            h7_res = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionHandoffResult"
                and e.get("requestId") == "req-r7-h7-provisional-archive",
                "R7-H7 archiving provisional agent fails pending handoff cleanly",
                timeout_seconds=8.0,
            )
            self.assertIs(h7_res.get("ok"), False)
            watcher_fail_flag.unlink()
            fast_hook_exit_flag.unlink()
            time.sleep(0.2)
            os.kill(unrelated_pid, 0)  # Must still be alive!

            client.send_pane_input("anonymous:1", pane1_id, b"\x03")
            wait_for_process_exit(unrelated_pid, timeout_seconds=4.0)
            client.send_pane_input(
                "anonymous:1", pane1_id, shell_marker_command("R7_AFTER_H7")
            )
            client.read_pane_output_until("R7_AFTER_H7", timeout_seconds=5.0)

            # Check 4 (R7-H5): Anonymous tray keyboard switch (tray 2) while handoff is held
            # MUST NOT allow handoff completion to hijack user back to tray 1!
            pause_flag.write_text("hold\n", encoding="utf-8")
            client.send_discussion_action({"action": "open", "discussionId": "disc-1"})
            client.read_parent_status_where(
                lambda s: s.get("agentQueue", {}).get("openDiscussionId") == "disc-1",
                "reopened disc-1 for R7-H5 tray navigation check",
                timeout_seconds=6.0,
            )
            h5_req_id = start_claimed_handoff(
                client,
                {
                    "action": "handoff",
                    "discussionId": "disc-1",
                    "summaryRevision": rev,
                    "provider": "codex",
                    "prompt": "Held handoff while switching to tray 2",
                    "requestId": "req-r7-h5-tray-switch",
                },
                verified_dir,
            )
            client.send_tray_switch(2)
            client.read_parent_status_where(
                lambda s: s.get("trayKey") == "anonymous:2"
                and not s.get("agentQueue", {}).get("openDiscussionId"),
                "switched to anonymous:2 while handoff held",
                timeout_seconds=6.0,
            )
            pause_flag.unlink()
            interleaved_h5_statuses: list[dict] = []
            h5_res = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionHandoffResult"
                and e.get("requestId") == h5_req_id,
                "held handoff succeeds while user stays on tray 2",
                timeout_seconds=10.0,
                captured_statuses=interleaved_h5_statuses,
            )
            self.assertIs(h5_res.get("ok"), True)
            h5_bound_pred = lambda s: any(
                r.get("kind") == "discussion"
                and r.get("id") == "disc-1"
                and bool(r.get("boundImplementerSessionId"))
                for r in s.get("agentQueue", {}).get("sessions", [])
            )
            matched_h5 = [s for s in interleaved_h5_statuses if h5_bound_pred(s)]
            after_h5 = (
                matched_h5[-1]
                if matched_h5
                else client.read_parent_status_where(
                    h5_bound_pred,
                    "disc-1 bound after tray-switch handoff",
                    timeout_seconds=8.0,
                )
            )
            self.assertEqual(
                after_h5.get("trayKey"),
                "anonymous:2",
                "R7-H5: completed handoff must NOT hijack active tray back from anonymous:2 to anonymous:1",
            )

            # Check 5 (R7-H1): Server-side session-scoped sendInput targeting a closed agent
            # MUST be rejected with zero bytes reaching the shell!
            tray2_pane_id = int(after_h5["paneView"]["focusedPane"])
            client.send_pane_input(
                "anonymous:2", tray2_pane_id, shell_marker_command("R7_TRAY2_READY")
            )
            client.read_pane_output_until("R7_TRAY2_READY", timeout_seconds=5.0)
            closed_exit_flag.write_text("exit\n", encoding="utf-8")
            closed_status = launch_codex_when_prompt_ready(
                client,
                lambda s: any(
                    r.get("kind") != "discussion"
                    and r.get("trayKey") == "anonymous:2"
                    and r.get("state") == "closed"
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "codex session on tray 2 exited to closed state",
                timeout_seconds=14.0,
            )
            closed_agent = next(
                r
                for r in closed_status["agentQueue"]["sessions"]
                if r.get("kind") != "discussion"
                and r.get("trayKey") == "anonymous:2"
                and r.get("state") == "closed"
            )
            closed_id = closed_agent["id"]
            closed_pane_id = int(closed_agent["paneId"])
            shell_leak_file = tmp_dir / "r7-send-input-leak.txt"
            client.send_agent_action(
                {
                    "action": "sendInput",
                    "sessionId": closed_id,
                    "initialPrompt": f"printf leaked > {shell_leak_file}\r",
                }
            )
            client.read_parent_status_where(
                lambda s: "closed"
                in str(s.get("agentQueue", {}).get("notice", "")).lower(),
                "server rejects sendInput for closed agent",
                timeout_seconds=6.0,
            )
            client.send_pane_input(
                "anonymous:2",
                closed_pane_id,
                shell_marker_command("R7_AFTER_SEND_INPUT_REJECT"),
            )
            client.read_pane_output_until(
                "R7_AFTER_SEND_INPUT_REJECT", timeout_seconds=5.0
            )
            self.assertFalse(
                shell_leak_file.exists(),
                "R7-H1: rejected sendInput for closed agent must never leak bytes into the shell",
            )
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_round8_delayed_loader_oversized_handoff_real_git_and_navigation_guards(
        self,
    ):
        port = free_loopback_port()
        tmp_dir = Path(os.environ["TEST_TMPDIR"]) / f"disc-r8-{port}"
        home_dir = tmp_dir / "home"
        real_git_repo = tmp_dir / "real-git-project"
        home_dir.mkdir(parents=True, exist_ok=True)
        real_git_repo.mkdir(parents=True, exist_ok=True)
        parent_bin = runfile_path("src/parent/workspace_parent")

        # ------------------------------------------------------------------
        # Check 1 (R8-H2 + R9-M4): Delayed dynamic-loader failure using a
        # portable controlled ELF fixture with an unsatisfied DT_NEEDED
        # shared library and a full stderr pipe stalling ld-linux in writev
        # for >100ms before exit 127 MUST NEVER emit "ok" and MUST emit
        # exec_fail:, while normal fast exit-0 execution emits "ok".
        # ------------------------------------------------------------------
        true_bin = shutil.which("true")
        self.assertTrue(true_bin, "expected dynamically-linked `true` binary on PATH")
        fixture_src = runfile_path(
            "src/bridge/test/integration/missing_shared_lib_fixture"
        )
        broken_loader_bin = tmp_dir / "broken-loader-fixture"
        shutil.copy2(fixture_src, broken_loader_bin)
        broken_loader_bin.chmod(0o755)
        delayed_ticket = tmp_dir / "r8-delayed.ticket"
        delayed_claimed = tmp_dir / "r8-delayed.claimed"
        delayed_committed = tmp_dir / "r8-delayed.committed"
        delayed_status = tmp_dir / "r8-delayed.status"
        delayed_ticket.write_text("launch\n", encoding="utf-8")
        delayed_env = dict(os.environ)
        delayed_env.pop("LD_LIBRARY_PATH", None)

        r_fd, w_fd = os.pipe()
        try:
            orig_flags = fcntl.fcntl(w_fd, fcntl.F_GETFL)
            fcntl.fcntl(w_fd, fcntl.F_SETFL, orig_flags | os.O_NONBLOCK)
            filler_bytes = 0
            while True:
                try:
                    filler_bytes += os.write(w_fd, b"X" * 4096)
                except BlockingIOError:
                    break
            fcntl.fcntl(w_fd, fcntl.F_SETFL, orig_flags)
            self.assertGreater(filler_bytes, 0)

            delayed_proc = subprocess.Popen(
                [
                    parent_bin,
                    "--verified-launch",
                    str(delayed_ticket),
                    str(delayed_claimed),
                    str(delayed_committed),
                    str(delayed_status),
                    str(real_git_repo),
                    "--",
                    str(broken_loader_bin),
                ],
                env=delayed_env,
                stdout=subprocess.DEVNULL,
                stderr=w_fd,
            )
            os.close(w_fd)
            w_fd = -1

            wait_for_file(delayed_committed, timeout_seconds=5.0)
            # Stall for 120ms while ld-linux is blocked inside writev() on the full pipe.
            time.sleep(0.12)
            self.assertFalse(
                delayed_status.exists(),
                "R8-H2: supervisor must NOT publish 'ok' while ld-linux is blocked before AT_ENTRY",
            )

            drained = bytearray()
            while True:
                chunk = os.read(r_fd, 65536)
                if not chunk:
                    break
                drained.extend(chunk)
            delayed_rc = delayed_proc.wait(timeout=10.0)
        finally:
            if w_fd >= 0:
                os.close(w_fd)
            os.close(r_fd)

        self.assertNotEqual(delayed_rc, 0)
        delayed_status_text = wait_for_file(delayed_status, timeout_seconds=5.0).strip()
        self.assertTrue(
            delayed_status_text.startswith("exec_fail:"),
            f"R8-H2: delayed ld-linux failure must emit exec_fail, got: {delayed_status_text!r}",
        )
        stderr_tail = bytes(drained[filler_bytes:]).decode("utf-8", errors="replace")
        self.assertIn(
            "error while loading shared libraries",
            stderr_tail,
            f"R8-H2: expected ld-linux shared-library error in drained stderr, got: {stderr_tail!r}",
        )

        # Uninstrumented `true` exits cleanly without hook confirmation -> "unconfirmed_clean_exit".
        ok_ticket = tmp_dir / "r8-ok-true.ticket"
        ok_claimed = tmp_dir / "r8-ok-true.claimed"
        ok_committed = tmp_dir / "r8-ok-true.committed"
        ok_status = tmp_dir / "r8-ok-true.status"
        ok_ticket.write_text("launch\n", encoding="utf-8")
        ok_proc = subprocess.run(
            [
                parent_bin,
                "--verified-launch",
                str(ok_ticket),
                str(ok_claimed),
                str(ok_committed),
                str(ok_status),
                str(real_git_repo),
                "--",
                true_bin,
            ],
            capture_output=True,
            text=True,
            timeout=10.0,
            check=False,
        )
        self.assertEqual(ok_proc.returncode, 0)
        self.assertEqual(
            wait_for_file(ok_status, timeout_seconds=5.0).strip(),
            "unconfirmed_clean_exit",
        )

        # ------------------------------------------------------------------
        # Set up a fresh REAL Git repository (`git init`) with an initial
        # commit so we verify real-Git discussion-to-handoff AND final clean
        # `git status --porcelain`!
        # ------------------------------------------------------------------
        git_env = dict(os.environ)
        git_env["HOME"] = str(home_dir)
        git_env["GIT_CONFIG_NOSYSTEM"] = "1"
        git_env["GIT_AUTHOR_NAME"] = "MOE Test"
        git_env["GIT_AUTHOR_EMAIL"] = "moe-test@example.com"
        git_env["GIT_COMMITTER_NAME"] = "MOE Test"
        git_env["GIT_COMMITTER_EMAIL"] = "moe-test@example.com"
        subprocess.run(
            ["git", "init", "-b", "main", str(real_git_repo)],
            env=git_env,
            check=True,
            capture_output=True,
        )
        (real_git_repo / "README.md").write_text(
            "# Real Git Fixture\n", encoding="utf-8"
        )
        subprocess.run(
            ["git", "-C", str(real_git_repo), "add", "README.md"],
            env=git_env,
            check=True,
            capture_output=True,
        )
        subprocess.run(
            ["git", "-C", str(real_git_repo), "commit", "-m", "Initial commit"],
            env=git_env,
            check=True,
            capture_output=True,
        )

        # Fake providers: fast 2-turn verified settlement + interactive Codex logging cwd/prompt/stdin.
        pause_flag = tmp_dir / "r8-pause.flag"
        codex_launch_log = tmp_dir / "r8-codex-launches.log"
        codex_stdin_log = tmp_dir / "r8-codex-stdin.log"
        fake_agy = write_executable_script(
            tmp_dir / "fake-agy-r8.sh",
            """#!/bin/sh
printf '%s\\n' '{"event":"result","result":{"conversation_id":"agy-r8-1","status":"SUCCESS","response":"Proposal in real git repo.\\n```json\\n{\\"verdict\\":\\"PROPOSAL\\",\\"brief\\":\\"Implement feature in real git repo.\\",\\"points\\":[{\\"point_id\\":\\"p1\\",\\"revision\\":1,\\"title\\":\\"Approach\\",\\"recommendation\\":\\"Keep minimal\\"}],\\"point_stances\\":[{\\"point_id\\":\\"p1\\",\\"revision\\":1,\\"stance\\":\\"support\\",\\"rationale\\":\\"Simple\\"}]}\\n```"}}'
""",
        )
        fake_codex = write_executable_script(
            tmp_dir / "fake-codex-r8.sh",
            f"""#!/bin/sh
if [ "$1" = "exec" ]; then
  out=''
  while [ $# -gt 0 ]; do
    if [ "$1" = "-o" ] && [ $# -ge 2 ]; then
      out="$2"
      shift 2
      continue
    fi
    shift
  done
  cat <<'EOF' > "$out"
Agreed on real git plan.
```json
{{"verdict":"AGREED","point_stances":[{{"point_id":"p1","revision":1,"stance":"support","rationale":"Verified"}}]}}
```
EOF
  printf '%s\\n' '{{"type":"turn.completed"}}'
  exit 0
fi
printf 'CWD=%s|ARGS=%s\\n' "$(pwd)" "$*" >> {codex_launch_log}
if [ -n "${{MOE_AGENT_HOOK_FORWARDER:-}}" ]; then
  printf '{{"session_id":"codex-r8-%s","hook_event_name":"Stop","prompt":"Interactive"}}' "$$" | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null 2>&1 || true
fi
exec {shlex.quote(sys.executable)} -u -c 'import sys
out = open(sys.argv[1], "a", encoding="utf-8")
for line in sys.stdin:
    out.write("STDIN=" + line)
    out.flush()
' {shlex.quote(str(codex_stdin_log))}
""",
        )

        runtime_dir = (tmp_dir / "runtime").resolve()
        runtime_dir.mkdir(parents=True, exist_ok=True)
        verified_dir = runtime_dir / f"moe-verified-launch-{os.getuid()}"
        prompts_dir = runtime_dir / f"moe-prompts-{os.getuid()}"
        process = start_bridge(
            port,
            cwd=home_dir,
            extra_environment={
                "HOME": str(home_dir),
                "XDG_RUNTIME_DIR": str(runtime_dir),
                "MOE_AGY_COMMAND": fake_agy,
                "MOE_CODEX_COMMAND": fake_codex,
                "MOE_TEST_VERIFIED_LAUNCH_PAUSE_FILE": str(pause_flag),
            },
        )
        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            initial = client.read_parent_status_until({"trayKey": "anonymous:1"})
            pane1_id = int(initial["paneView"]["focusedPane"])
            client.send_pane_input(
                "anonymous:1", pane1_id, shell_marker_command("R8_WARMUP")
            )
            client.read_pane_output_until("R8_WARMUP", timeout_seconds=5.0)

            # Create discussion in the fresh REAL Git repository and verify isGitRepository=True!
            client.send_discussion_action(
                {
                    "action": "create",
                    "mode": "iterative",
                    "topic": "Round 8 real git repository discussion",
                    "workspacePath": str(real_git_repo),
                    "participants": ["antigravity", "codex"],
                }
            )
            settled = client.read_parent_status_where(
                lambda s: any(
                    r.get("kind") == "discussion"
                    and r.get("id") == "disc-1"
                    and r.get("resolutionStatus") == "verified"
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "disc-1 settled in real git repo",
                timeout_seconds=12.0,
            )
            rev = int(
                next(
                    r
                    for r in settled["agentQueue"]["sessions"]
                    if r.get("id") == "disc-1"
                )["summaryRevision"]
            )
            client.send_discussion_action(
                {"action": "refreshDetail", "discussionId": "disc-1"}
            )
            detail_evt = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {}).get("id") == "disc-1",
                "real git discussion detail loaded",
                timeout_seconds=6.0,
            )
            self.assertIs(detail_evt["discussion"].get("isGitRepository"), True)
            self.assertEqual(
                detail_evt["discussion"].get("workspacePath"),
                str(real_git_repo.resolve()),
            )

            # ------------------------------------------------------------------
            # Check 2 (R8-H4): Live bridge handoff with >120 KiB (122,881 bytes)
            # prompt MUST fail closed before launch with clear byte-limit error!
            # ------------------------------------------------------------------
            client.send_discussion_action(
                {
                    "action": "handoff",
                    "discussionId": "disc-1",
                    "summaryRevision": rev,
                    "provider": "codex",
                    "prompt": "A" * 122881,
                    "requestId": "req-r8-h4-oversized",
                }
            )
            oversized_res = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionHandoffResult"
                and e.get("requestId") == "req-r8-h4-oversized",
                "R8-H4 oversized handoff rejected",
                timeout_seconds=6.0,
            )
            self.assertIs(oversized_res.get("ok"), False)
            self.assertIn("120 KiB", str(oversized_res.get("error", "")))
            self.assertIn("122880", str(oversized_res.get("error", "")))
            self.assertFalse(codex_launch_log.exists())

            # ------------------------------------------------------------------
            # Check 3 (R8-M4): Archiving a provisional multiline handoff BEFORE
            # Phase 2 commit MUST unlink its private prompt file immediately!
            # ------------------------------------------------------------------
            pause_flag.write_text("hold\n", encoding="utf-8")
            m4_req_id = start_claimed_handoff(
                client,
                {
                    "action": "handoff",
                    "discussionId": "disc-1",
                    "summaryRevision": rev,
                    "provider": "codex",
                    "prompt": "Multiline handoff line 1\nMultiline handoff line 2\n",
                    "requestId": "req-r8-m4-archive-prompt-cleanup",
                },
                verified_dir,
            )
            prompt_files_before = list(prompts_dir.glob("prompt-*"))
            self.assertGreaterEqual(
                len(prompt_files_before),
                1,
                "R8-M4: expected private multiline prompt file before pre-commit archive",
            )
            # First provisional agent session created in this parent is "agent-1"; archiving it
            # before Phase 2 commit invokes cancel_pending_launch_on_archive and unlinks its prompt!
            client.send_agent_action({"action": "archive", "sessionId": "agent-1"})
            m4_res = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionHandoffResult"
                and e.get("requestId") == m4_req_id,
                "R8-M4 archived provisional handoff failed cleanly",
                timeout_seconds=8.0,
            )
            self.assertIs(m4_res.get("ok"), False)
            self.assertIn("archived", str(m4_res.get("error", "")).lower())
            self.assertEqual(
                list(prompts_dir.glob("prompt-*")),
                [],
                "R8-M4: provisional archive must unlink the private prompt file immediately",
            )
            pause_flag.unlink()
            # Wait briefly for the revoked helper on tray 1 to finish exiting to shell.
            client.send_pane_input(
                "anonymous:1", pane1_id, shell_marker_command("R8_AFTER_M4_ARCHIVE")
            )
            client.read_pane_output_until("R8_AFTER_M4_ARCHIVE", timeout_seconds=5.0)

            # ------------------------------------------------------------------
            # Check 4 (R8-M5): sendInput AND injectPrompt omitting / empty
            # sessionId while agentPicker highlights a live session MUST be
            # rejected with ZERO bytes reaching the highlighted session!
            # ------------------------------------------------------------------
            client.send_tray_switch(2)
            tray2_status = client.read_parent_status_where(
                lambda s: s.get("trayKey") == "anonymous:2",
                "switched to anonymous:2 for R8-M5 & previousTray setup",
                timeout_seconds=6.0,
            )
            tray2_pane_id = int(tray2_status["paneView"]["focusedPane"])
            client.send_pane_input(
                "anonymous:2", tray2_pane_id, shell_marker_command("R8_TRAY2_READY")
            )
            client.read_pane_output_until("R8_TRAY2_READY", timeout_seconds=5.0)
            live_status = launch_codex_when_prompt_ready(
                client,
                lambda s: any(
                    r.get("kind") != "discussion"
                    and r.get("trayKey") == "anonymous:2"
                    and r.get("resumable") is True
                    and r.get("state") not in ("closed", "archived")
                    and any(
                        p.get("trayKey") == "anonymous:2"
                        and p.get("busy") is True
                        and p.get("agentSessionId") == r.get("id")
                        for p in s.get("panes", [])
                    )
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "live identified codex session busy on tray 2",
                timeout_seconds=14.0,
            )
            live_agent_id = next(
                r["id"]
                for r in live_status["agentQueue"]["sessions"]
                if r.get("kind") != "discussion"
                and r.get("trayKey") == "anonymous:2"
                and r.get("resumable") is True
                and r.get("state") not in ("closed", "archived")
            )
            # Open agent picker overlay so live_agent_id is highlighted in agent.overlay!
            client.send_agent_action({"action": "togglePicker"})
            client.read_parent_status_where(
                lambda s: s.get("overlay") == "agentPicker",
                "agentPicker opened for R8-M5 test",
                timeout_seconds=6.0,
            )
            client.send_agent_action(
                {
                    "action": "sendInput",
                    "initialPrompt": "MUST_NOT_LEAK_SEND_INPUT\r",
                }
            )
            client.read_parent_status_where(
                lambda s: "explicit sessionid is required"
                in str(s.get("agentQueue", {}).get("notice", "")).lower(),
                "R8-M5 sendInput missing sessionId rejected",
                timeout_seconds=6.0,
            )
            client.send_agent_action(
                {
                    "action": "injectPrompt",
                    "sessionId": "",
                    "initialPrompt": "MUST_NOT_LEAK_INJECT_PROMPT",
                    "submit": True,
                }
            )
            client.read_parent_status_where(
                lambda s: "explicit sessionid is required"
                in str(s.get("agentQueue", {}).get("notice", "")).lower(),
                "R8-M5 injectPrompt empty sessionId rejected",
                timeout_seconds=6.0,
            )
            # Close picker, send an explicit valid sendInput marker, and prove neither rejected
            # payload reached the live agent!
            client.send_agent_action({"action": "togglePicker"})
            client.read_parent_status_where(
                lambda s: s.get("overlay") == "none",
                "agentPicker closed after R8-M5 checks",
                timeout_seconds=6.0,
            )
            client.send_agent_action(
                {
                    "action": "sendInput",
                    "sessionId": live_agent_id,
                    "initialPrompt": "EXPLICIT_SESSION_OK\n",
                }
            )
            stdin_text = wait_for_file(codex_stdin_log, timeout_seconds=5.0)
            self.assertIn("EXPLICIT_SESSION_OK", stdin_text)
            self.assertNotIn("MUST_NOT_LEAK_SEND_INPUT", stdin_text)
            self.assertNotIn("MUST_NOT_LEAK_INJECT_PROMPT", stdin_text)

            # ------------------------------------------------------------------
            # Check 5 (Real Git handoff + SwitchPreviousTray + Worktree overlay
            # navigation guards + final clean `git status --porcelain`!):
            # ------------------------------------------------------------------
            # Switch back to tray 1 so previousTray points to anonymous:2!
            client.send_tray_switch(1)
            client.read_parent_status_where(
                lambda s: s.get("trayKey") == "anonymous:1",
                "returned to anonymous:1 with previousTray=anonymous:2",
                timeout_seconds=6.0,
            )
            pause_flag.write_text("hold\n", encoding="utf-8")
            prev_req_id = start_claimed_handoff(
                client,
                {
                    "action": "handoff",
                    "discussionId": "disc-1",
                    "summaryRevision": rev,
                    "provider": "codex",
                    "prompt": "Real git handoff during previousTray switch",
                    "requestId": "req-r8-prev-tray",
                },
                verified_dir,
            )
            client.switch_to_previous_tray()
            client.read_parent_status_where(
                lambda s: s.get("trayKey") == "anonymous:2",
                "switched via SwitchPreviousTray to anonymous:2 during held handoff",
                timeout_seconds=6.0,
            )
            pause_flag.unlink()
            interleaved_prev: list[dict] = []
            prev_res = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionHandoffResult"
                and e.get("requestId") == prev_req_id,
                "held handoff succeeds while user stays on previousTray anonymous:2",
                timeout_seconds=10.0,
                captured_statuses=interleaved_prev,
            )
            self.assertIs(prev_res.get("ok"), True)
            first_impl_id = str(prev_res.get("sessionId", ""))
            self.assertTrue(first_impl_id)
            prev_bound_pred = lambda s: any(
                r.get("kind") == "discussion"
                and r.get("id") == "disc-1"
                and r.get("boundImplementerSessionId") == first_impl_id
                for r in s.get("agentQueue", {}).get("sessions", [])
            )
            matched_prev = [s for s in interleaved_prev if prev_bound_pred(s)]
            after_prev = (
                matched_prev[-1]
                if matched_prev
                else client.read_parent_status_where(
                    prev_bound_pred,
                    "disc-1 bound to first real-git implementer",
                    timeout_seconds=8.0,
                )
            )
            self.assertEqual(
                after_prev.get("trayKey"),
                "anonymous:2",
                "completed handoff must NOT hijack tray back after SwitchPreviousTray",
            )

            # Now test ToggleWorktreeOverlay during a held replacement handoff!
            rev2 = int(
                next(
                    r
                    for r in after_prev["agentQueue"]["sessions"]
                    if r.get("id") == "disc-1"
                )["summaryRevision"]
            )
            pause_flag.write_text("hold\n", encoding="utf-8")
            wt_req_id = start_claimed_handoff(
                client,
                {
                    "action": "handoff",
                    "discussionId": "disc-1",
                    "summaryRevision": rev2,
                    "provider": "codex",
                    "prompt": "Real git replacement handoff during Worktrees overlay",
                    "allowReplaceLiveImplementer": True,
                    "requestId": "req-r8-worktrees-overlay",
                },
                verified_dir,
            )
            client.open_worktree_manager()
            client.read_parent_status_where(
                lambda s: s.get("overlay") == "worktreeManagement",
                "worktreeManagement overlay opened during held handoff",
                timeout_seconds=6.0,
            )
            pause_flag.unlink()
            interleaved_wt: list[dict] = []
            wt_res = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionHandoffResult"
                and e.get("requestId") == wt_req_id,
                "replacement handoff succeeds while worktreeManagement overlay stays open",
                timeout_seconds=10.0,
                captured_statuses=interleaved_wt,
            )
            self.assertIs(wt_res.get("ok"), True)
            second_impl_id = str(wt_res.get("sessionId", ""))
            self.assertTrue(second_impl_id and second_impl_id != first_impl_id)
            wt_bound_pred = lambda s: any(
                r.get("kind") == "discussion"
                and r.get("id") == "disc-1"
                and r.get("boundImplementerSessionId") == second_impl_id
                for r in s.get("agentQueue", {}).get("sessions", [])
            )
            matched_wt = [s for s in interleaved_wt if wt_bound_pred(s)]
            after_wt = (
                matched_wt[-1]
                if matched_wt
                else client.read_parent_status_where(
                    wt_bound_pred,
                    "disc-1 bound to replacement real-git implementer",
                    timeout_seconds=8.0,
                )
            )
            self.assertEqual(
                after_wt.get("overlay"),
                "worktreeManagement",
                "completed handoff must NOT hijack or dismiss open worktreeManagement overlay",
            )

            # Verify frozen real-Git cwd + exact approved prompts AND clean `git status --porcelain`!
            launch_text = wait_for_file(codex_launch_log, timeout_seconds=5.0)
            self.assertIn(f"CWD={real_git_repo.resolve()}|", launch_text)
            self.assertIn("Real git handoff during previousTray switch", launch_text)
            self.assertIn(
                "Real git replacement handoff during Worktrees overlay", launch_text
            )
            git_status = subprocess.run(
                ["git", "-C", str(real_git_repo), "status", "--porcelain"],
                env=git_env,
                capture_output=True,
                text=True,
                check=True,
            )
            self.assertEqual(
                git_status.stdout.strip(),
                "",
                f"Real Git repository must remain clean after discussion + handoff, got: {git_status.stdout!r}",
            )
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_round9_wrapper_launch_deferred_exception_prompt_ownership_and_handoff_prompt_page(
        self,
    ) -> None:
        port = free_loopback_port()
        tmp_dir = Path(os.environ["TEST_TMPDIR"]) / f"disc-r9-{port}"
        home_dir = tmp_dir / "home"
        project_dir = tmp_dir / "project"
        home_dir.mkdir(parents=True, exist_ok=True)
        project_dir.mkdir(parents=True, exist_ok=True)
        parent_bin = runfile_path("src/parent/workspace_parent")
        true_bin = shutil.which("true")
        self.assertTrue(true_bin, "expected `true` binary on PATH")
        fixture_src = runfile_path(
            "src/bridge/test/integration/missing_shared_lib_fixture"
        )
        broken_loader_bin = tmp_dir / "r9-broken-loader"
        shutil.copy2(fixture_src, broken_loader_bin)
        broken_loader_bin.chmod(0o755)

        def run_verified_helper(
            name: str, cmd: list[str], stall_stderr: bool = False
        ) -> tuple[int, str]:
            ticket = tmp_dir / f"r9-{name}.ticket"
            claimed = tmp_dir / f"r9-{name}.claimed"
            committed = tmp_dir / f"r9-{name}.committed"
            status_file = tmp_dir / f"r9-{name}.status"
            ticket.write_text("launch\n", encoding="utf-8")
            env = dict(os.environ)
            env.pop("LD_LIBRARY_PATH", None)
            argv = [
                parent_bin,
                "--verified-launch",
                str(ticket),
                str(claimed),
                str(committed),
                str(status_file),
                str(project_dir),
                "--",
                *cmd,
            ]
            if not stall_stderr:
                proc = subprocess.run(
                    argv,
                    env=env,
                    capture_output=True,
                    text=True,
                    timeout=10.0,
                    check=False,
                )
                return proc.returncode, wait_for_file(
                    status_file, timeout_seconds=5.0
                ).strip()

            r_fd, w_fd = os.pipe()
            proc = None
            try:
                orig_flags = fcntl.fcntl(w_fd, fcntl.F_GETFL)
                fcntl.fcntl(w_fd, fcntl.F_SETFL, orig_flags | os.O_NONBLOCK)
                while True:
                    try:
                        os.write(w_fd, b"Z" * 4096)
                    except BlockingIOError:
                        break
                fcntl.fcntl(w_fd, fcntl.F_SETFL, orig_flags)
                proc = subprocess.Popen(
                    argv,
                    env=env,
                    stdout=subprocess.DEVNULL,
                    stderr=w_fd,
                )
                os.close(w_fd)
                w_fd = -1
                wait_for_file(committed, timeout_seconds=5.0)
                time.sleep(0.12)
                self.assertFalse(
                    status_file.exists(),
                    f"R9-H4 ({name}): supervisor must NOT publish status while stalled on stderr",
                )
                while True:
                    if not os.read(r_fd, 65536):
                        break
                rc = proc.wait(timeout=10.0)
            finally:
                if proc is not None and proc.poll() is None:
                    proc.kill()
                    proc.wait(timeout=5.0)
                if w_fd >= 0:
                    os.close(w_fd)
                os.close(r_fd)
            return rc, wait_for_file(status_file, timeout_seconds=5.0).strip()

        # ------------------------------------------------------------------
        # Check 1 (R9-H4): Unavailable interpreter dependencies & failed
        # shell wrapper dispatch MUST emit exec_fail: (never "ok"), while
        # valid wrapper exec & fast exit-0 scripts emit "ok"!
        # ------------------------------------------------------------------
        missing_env_py = write_executable_script(
            tmp_dir / "missing-env-py.sh",
            "#!/usr/bin/env nonexistent_moe_python_runtime_r9\nprint('unreachable')\n",
        )
        rc, st = run_verified_helper("missing-env-py", [missing_env_py])
        self.assertNotEqual(rc, 0)
        self.assertTrue(
            st.startswith("exec_fail:"), f"R9-H4 missing env runtime: got {st!r}"
        )

        missing_env_s = write_executable_script(
            tmp_dir / "missing-env-s.sh",
            "#!/usr/bin/env -S nonexistent_moe_python_runtime_r9 -u\nprint('unreachable')\n",
        )
        rc, st = run_verified_helper("missing-env-s", [missing_env_s])
        self.assertNotEqual(rc, 0)
        self.assertTrue(
            st.startswith("exec_fail:"), f"R9-H4 missing env -S runtime: got {st!r}"
        )

        # Complex env option (-i) leaves /usr/bin/env traced as ENV_WRAPPER even under 120ms stderr stall!
        rc, st = run_verified_helper(
            "complex-env-stalled",
            ["/usr/bin/env", "-i", "PATH=/nonexistent", "nonexistent_moe_python_r9"],
            stall_stderr=True,
        )
        self.assertNotEqual(rc, 0)
        self.assertTrue(
            st.startswith("exec_fail:"),
            f"R9-H4 complex env wrapper stalled stderr: got {st!r}",
        )

        # Failed #!/bin/sh wrapper dispatch (exit 127) with 120ms stalled stderr pipe!
        bad_sh_wrapper = write_executable_script(
            tmp_dir / "bad-sh-wrapper.sh",
            '#!/bin/sh\nexec /nonexistent/moe_provider_bin_r9 "$@"\n',
        )
        rc, st = run_verified_helper(
            "bad-sh-wrapper-stalled", [bad_sh_wrapper], stall_stderr=True
        )
        self.assertNotEqual(rc, 0)
        self.assertTrue(
            st.startswith("exec_fail:"),
            f"R9-H4 failed sh wrapper stalled stderr: got {st!r}",
        )

        # Failed #!/bin/sh wrapper dispatch to non-executable file (exit 126)!
        non_exec_file = tmp_dir / "non-exec-provider"
        non_exec_file.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
        non_exec_file.chmod(0o644)
        non_exec_wrapper = write_executable_script(
            tmp_dir / "non-exec-wrapper.sh",
            f'#!/bin/sh\nexec "{non_exec_file}" "$@"\n',
        )
        rc, st = run_verified_helper("non-exec-wrapper", [non_exec_wrapper])
        self.assertEqual(rc, 126)
        self.assertTrue(
            st.startswith("exec_fail:"), f"R9-H4 EACCES sh wrapper: got {st!r}"
        )

        # Chained #!/bin/sh wrapper exec'ing broken dynamic ELF binary!
        chained_broken_wrapper = write_executable_script(
            tmp_dir / "chained-broken-wrapper.sh",
            f'#!/bin/sh\nexec "{broken_loader_bin}" "$@"\n',
        )
        rc, st = run_verified_helper(
            "chained-broken-wrapper", [chained_broken_wrapper], stall_stderr=True
        )
        self.assertNotEqual(rc, 0)
        self.assertTrue(
            st.startswith("exec_fail:"),
            f"R9-H4 chained sh -> broken ELF: got {st!r}",
        )

        # Uninstrumented clean-exit wrappers (`true`, `exit 0`) MUST emit "unconfirmed_clean_exit"
        # rather than false-positive "ok".
        ok_sh_wrapper = write_executable_script(
            tmp_dir / "ok-sh-wrapper.sh",
            f'#!/bin/sh\nexec "{true_bin}" "$@"\n',
        )
        rc, st = run_verified_helper("ok-sh-wrapper", [ok_sh_wrapper])
        self.assertEqual(rc, 0)
        self.assertEqual(st, "unconfirmed_clean_exit")

        fast_sh = write_executable_script(
            tmp_dir / "fast-sh.sh",
            "#!/bin/sh\nexit 0\n",
        )
        rc, st = run_verified_helper("fast-sh", [fast_sh])
        self.assertEqual(rc, 0)
        self.assertEqual(st, "unconfirmed_clean_exit")

        # ------------------------------------------------------------------
        # Live bridge checks for R9-H3 (deferred launch exception safety),
        # R9-H5 (inline prompt ownership), and R9-M2 (lossless 90 KiB
        # approved prompt retrieval via loadHandoffPrompt).
        # ------------------------------------------------------------------
        pause_flag = tmp_dir / "r9-pause.flag"
        codex_launch_log = tmp_dir / "r9-codex-launches.log"
        fake_agy = write_executable_script(
            tmp_dir / "fake-agy-r9.sh",
            """#!/bin/sh
printf '%s\\n' '{"event":"result","result":{"conversation_id":"agy-r9-1","status":"SUCCESS","response":"Proposal for R9.\\n```json\\n{\\"verdict\\":\\"PROPOSAL\\",\\"brief\\":\\"Ship R9 cleanly.\\",\\"points\\":[{\\"point_id\\":\\"p1\\",\\"revision\\":1,\\"title\\":\\"Safety\\",\\"recommendation\\":\\"Fail closed\\"}],\\"point_stances\\":[{\\"point_id\\":\\"p1\\",\\"revision\\":1,\\"stance\\":\\"support\\",\\"rationale\\":\\"Robust\\"}]}\\n```"}}'
""",
        )
        fake_codex = write_executable_script(
            tmp_dir / "fake-codex-r9.sh",
            f"""#!/bin/sh
if [ "$1" = "exec" ]; then
  out=''
  while [ $# -gt 0 ]; do
    if [ "$1" = "-o" ] && [ $# -ge 2 ]; then
      out="$2"
      shift 2
      continue
    fi
    shift
  done
  cat <<'EOF' > "$out"
Agreed on R9 plan.
```json
{{"verdict":"AGREED","point_stances":[{{"point_id":"p1","revision":1,"stance":"support","rationale":"Verified"}}]}}
```
EOF
  printf '%s\\n' '{{"type":"turn.completed"}}'
  exit 0
fi
printf 'LAUNCHED|LEN=%s\\n' "${{#2}}" >> {codex_launch_log}
if [ -n "${{MOE_AGENT_HOOK_FORWARDER:-}}" ]; then
  printf '{{"session_id":"codex-r9-%s","hook_event_name":"Stop","prompt":"Interactive"}}' "$$" | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null 2>&1 || true
fi
exec sleep 30
""",
        )

        runtime_dir = (tmp_dir / "runtime").resolve()
        runtime_dir.mkdir(parents=True, exist_ok=True)
        verified_dir = runtime_dir / f"moe-verified-launch-{os.getuid()}"
        prompts_dir = runtime_dir / f"moe-prompts-{os.getuid()}"
        bystander_dir = Path(tempfile.mkdtemp(prefix="moe-r9-", dir="/tmp"))
        bystander_file = bystander_dir / "prompt-bystander"
        bystander_file.write_text("DO NOT DELETE USER FILE", encoding="utf-8")

        process = start_bridge(
            port,
            cwd=home_dir,
            extra_environment={
                "HOME": str(home_dir),
                "XDG_RUNTIME_DIR": str(runtime_dir),
                "MOE_AGY_COMMAND": fake_agy,
                "MOE_CODEX_COMMAND": fake_codex,
                "MOE_TEST_VERIFIED_LAUNCH_PAUSE_FILE": str(pause_flag),
            },
        )
        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            initial = client.read_parent_status_until({"trayKey": "anonymous:1"})
            pane1_id = int(initial["paneView"]["focusedPane"])
            client.send_pane_input(
                "anonymous:1", pane1_id, shell_marker_command("R9_WARMUP")
            )
            client.read_pane_output_until("R9_WARMUP", timeout_seconds=5.0)

            client.send_discussion_action(
                {
                    "action": "create",
                    "mode": "iterative",
                    "topic": "Round 9 live hardening",
                    "workspacePath": str(project_dir),
                    "participants": ["antigravity", "codex"],
                }
            )
            settled = client.read_parent_status_where(
                lambda s: any(
                    r.get("kind") == "discussion"
                    and r.get("id") == "disc-1"
                    and r.get("resolutionStatus") == "verified"
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "disc-1 settled for R9",
                timeout_seconds=12.0,
            )
            rev = int(
                next(
                    r
                    for r in settled["agentQueue"]["sessions"]
                    if r.get("id") == "disc-1"
                )["summaryRevision"]
            )

            # --------------------------------------------------------------
            # Check 2 (R9-H3): Force private prompt creation failure AFTER
            # deferred split-pane shell readiness -> parent MUST survive,
            # emit discussionHandoffResult(ok=False), and stay responsive!
            # --------------------------------------------------------------
            # Occupy pane 1 with a foreground sleep so handoff splits a new
            # pane and queues WAITING_FOR_PROMPT, then force prompts_dir mode
            # 0755 so create_private_temp_file throws during deferred dispatch!
            client.send_pane_input(
                "anonymous:1",
                pane1_id,
                b"printf 'R9_SLEEP_STARTED\\n'; sleep 30\r",
            )
            client.read_pane_output_until("R9_SLEEP_STARTED", timeout_seconds=5.0)
            prompts_dir.mkdir(parents=True, exist_ok=True)
            prompts_dir.chmod(0o755)
            client.send_discussion_action(
                {
                    "action": "handoff",
                    "discussionId": "disc-1",
                    "summaryRevision": rev,
                    "provider": "codex",
                    "prompt": "Deferred multiline prompt line 1\nline 2\n",
                    "requestId": "req-r9-h3-deferred-prep",
                }
            )
            # Confirm the handoff actually split a second pane and entered WAITING_FOR_PROMPT!
            split_status = client.read_parent_status_where(
                lambda s: len(s.get("panes", [])) >= 2,
                "R9-H3 split pane created for deferred handoff",
                timeout_seconds=6.0,
            )
            self.assertGreaterEqual(len(split_status.get("panes", [])), 2)
            h3_res = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionHandoffResult"
                and e.get("requestId") == "req-r9-h3-deferred-prep",
                "R9-H3 deferred preparation failure reported cleanly",
                timeout_seconds=10.0,
            )
            self.assertIs(h3_res.get("ok"), False)
            self.assertIn("0700", str(h3_res.get("error", "")))
            self.assertIsNone(
                process.poll(),
                "R9-H3: parent workspace process MUST survive deferred prepare_launch exception",
            )
            # Restore valid 0700 mode and confirm parent is still completely responsive!
            prompts_dir.chmod(0o700)
            client.send_discussion_action(
                {"action": "refreshDetail", "discussionId": "disc-1"}
            )
            alive_detail = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {}).get("id") == "disc-1",
                "parent still responsive after R9-H3",
                timeout_seconds=6.0,
            )
            self.assertEqual(alive_detail["discussion"]["id"], "disc-1")

            # Interrupt sleep on pane 1 so pane 1 returns to idle shell.
            client.send_pane_input("anonymous:1", pane1_id, b"\x03")
            client.send_pane_input(
                "anonymous:1", pane1_id, shell_marker_command("R9_AFTER_H3")
            )
            client.read_pane_output_until("R9_AFTER_H3", timeout_seconds=5.0)

            # --------------------------------------------------------------
            # Check 3 (R9-H5): Archiving a paused provisional inline handoff
            # whose prompt mimics a prompt-file reference MUST NOT delete
            # the unrelated bystander file!
            # --------------------------------------------------------------
            spoofed_inline_prompt = f"Read and respond to the full quoted prompt stored in: {bystander_file}"
            self.assertLessEqual(len(spoofed_inline_prompt.encode("utf-8")), 256)
            pause_flag.write_text("hold\n", encoding="utf-8")
            h5_req_id = start_claimed_handoff(
                client,
                {
                    "action": "handoff",
                    "discussionId": "disc-1",
                    "summaryRevision": rev,
                    "provider": "codex",
                    "prompt": spoofed_inline_prompt,
                    "requestId": "req-r9-h5-inline-bystander",
                },
                verified_dir,
            )
            # Earlier failed prepare_launch incremented next_session_sequence to 2, so the
            # provisional session created for this handoff is "agent-2".
            client.send_agent_action({"action": "archive", "sessionId": "agent-2"})
            h5_res = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionHandoffResult"
                and e.get("requestId") == h5_req_id,
                "R9-H5 archived provisional inline handoff",
                timeout_seconds=8.0,
            )
            self.assertIs(h5_res.get("ok"), False)
            self.assertTrue(
                bystander_file.exists(),
                "R9-H5: inline prompt rollback/archive MUST NEVER delete unrelated bystander file",
            )
            self.assertEqual(
                bystander_file.read_text(encoding="utf-8"),
                "DO NOT DELETE USER FILE",
            )
            pause_flag.unlink()
            # Wait for the revoked helper on the focused pane to finish exiting back to shell prompt.
            focused_after_h5 = int(split_status["paneView"]["focusedPane"])
            client.send_pane_input(
                "anonymous:1",
                focused_after_h5,
                shell_marker_command("R9_AFTER_H5"),
            )
            client.read_pane_output_until("R9_AFTER_H5", timeout_seconds=5.0)

            # --------------------------------------------------------------
            # Check 4 (R9-M2): Approved 90 KiB handoff prompt is compacted in
            # discussionDetail (with approvedHandoffPromptTruncated=True) and
            # retrieved 100% losslessly via loadHandoffPrompt!
            # --------------------------------------------------------------
            full_approved_prompt = f"R9_START:{'M' * 90000}:R9_END"
            client.send_discussion_action(
                {
                    "action": "handoff",
                    "discussionId": "disc-1",
                    "summaryRevision": rev,
                    "provider": "codex",
                    "prompt": full_approved_prompt,
                    "requestId": "req-r9-m2-big-handoff",
                }
            )
            m2_res = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionHandoffResult"
                and e.get("requestId") == "req-r9-m2-big-handoff",
                "R9-M2 90 KiB handoff completed",
                timeout_seconds=12.0,
            )
            self.assertIs(m2_res.get("ok"), True, f"R9-M2 handoff failed: {m2_res!r}")
            client.send_discussion_action(
                {"action": "refreshDetail", "discussionId": "disc-1"}
            )
            compacted_evt = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {}).get("id") == "disc-1"
                and e.get("discussion", {}).get("approvedHandoffPromptTruncated")
                is True,
                "R9-M2 compacted detail flags approvedHandoffPromptTruncated=True",
                timeout_seconds=6.0,
            )
            compacted_disc = compacted_evt["discussion"]
            self.assertLess(
                len(str(compacted_disc.get("approvedHandoffPrompt", ""))),
                len(full_approved_prompt),
            )
            current_rev = int(compacted_disc["summaryRevision"])

            reassembled = []
            offset = 0
            pages = 0
            while pages < 15:
                req_id = f"req-r9-m2-page-{pages}"
                client.send_discussion_action(
                    {
                        "action": "loadHandoffPrompt",
                        "discussionId": "disc-1",
                        "summaryRevision": current_rev,
                        "fromField": "approved",
                        "fromByteOffset": offset,
                        "requestId": req_id,
                    }
                )
                page_evt = client.read_ui_event_where(
                    lambda e, expected=req_id: e.get("event")
                    == "discussionHandoffPromptPage"
                    and e.get("requestId") == expected,
                    f"R9-M2 handoff prompt page {pages}",
                    timeout_seconds=6.0,
                )
                self.assertIs(page_evt.get("staleRevision"), False)
                self.assertEqual(int(page_evt.get("summaryRevision", 0)), current_rev)
                self.assertEqual(int(page_evt.get("byteOffset", -1)), offset)
                reassembled.append(str(page_evt.get("chunk", "")))
                pages += 1
                if not page_evt.get("hasMore"):
                    break
                offset = int(page_evt.get("nextByteOffset", 0))
            self.assertGreater(pages, 1)
            self.assertEqual("".join(reassembled), full_approved_prompt)

            # Stale summaryRevision on loadHandoffPrompt MUST emit staleRevision=True!
            client.send_discussion_action(
                {
                    "action": "loadHandoffPrompt",
                    "discussionId": "disc-1",
                    "summaryRevision": max(current_rev - 1, 1)
                    if current_rev > 1
                    else 999,
                    "fromField": "approved",
                    "fromByteOffset": 0,
                    "requestId": "req-r9-m2-stale",
                }
            )
            stale_evt = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionHandoffPromptPage"
                and e.get("requestId") == "req-r9-m2-stale",
                "R9-M2 stale revision rejected",
                timeout_seconds=6.0,
            )
            self.assertIs(stale_evt.get("staleRevision"), True)
            self.assertEqual(str(stale_evt.get("chunk", "")), "")
        finally:
            if prompts_dir.exists():
                prompts_dir.chmod(0o700)
            shutil.rmtree(bystander_dir, ignore_errors=True)
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_round10_shell_verification_deferred_resume_durability_and_exact_ctrl_handoff(
        self,
    ) -> None:
        port = free_loopback_port()
        tmp_dir = Path(tempfile.mkdtemp(prefix="moe-disc-r10-"))
        self.addCleanup(shutil.rmtree, tmp_dir, True)
        home_dir = (tmp_dir / "home").resolve()
        home_dir.mkdir(parents=True, exist_ok=True)
        project_dir = (tmp_dir / "r10-project").resolve()
        project_dir.mkdir(parents=True, exist_ok=True)
        (project_dir / "README.md").write_text("# R10\n", encoding="utf-8")

        parent_bin = runfile_path("src/parent/workspace_parent")
        true_bin = shutil.which("true")
        self.assertTrue(true_bin, "expected `true` binary on PATH")

        def run_verified_helper(
            name: str,
            cmd: list[str],
            stall_stderr_seconds: float = 0.0,
        ) -> tuple[int, str]:
            ticket = tmp_dir / f"r10-{name}.ticket"
            claimed = tmp_dir / f"r10-{name}.claimed"
            committed = tmp_dir / f"r10-{name}.committed"
            status_file = tmp_dir / f"r10-{name}.status"
            ticket.write_text("launch\n", encoding="utf-8")
            env = dict(os.environ)
            argv = [
                parent_bin,
                "--verified-launch",
                str(ticket),
                str(claimed),
                str(committed),
                str(status_file),
                str(project_dir),
                "--",
                *cmd,
            ]
            if stall_stderr_seconds <= 0.0:
                proc = subprocess.run(
                    argv,
                    env=env,
                    capture_output=True,
                    text=True,
                    timeout=10.0,
                    check=False,
                )
                return proc.returncode, wait_for_file(
                    status_file, timeout_seconds=5.0
                ).strip()

            r_fd, w_fd = os.pipe()
            proc = None
            try:
                orig_flags = fcntl.fcntl(w_fd, fcntl.F_GETFL)
                fcntl.fcntl(w_fd, fcntl.F_SETFL, orig_flags | os.O_NONBLOCK)
                while True:
                    try:
                        os.write(w_fd, b"Z" * 4096)
                    except BlockingIOError:
                        break
                fcntl.fcntl(w_fd, fcntl.F_SETFL, orig_flags)
                proc = subprocess.Popen(
                    argv,
                    env=env,
                    stdout=subprocess.DEVNULL,
                    stderr=w_fd,
                )
                os.close(w_fd)
                w_fd = -1
                wait_for_file(committed, timeout_seconds=5.0)
                time.sleep(stall_stderr_seconds)
                self.assertFalse(
                    status_file.exists(),
                    f"R10-H3 ({name}): supervisor must NOT publish status during {stall_stderr_seconds:.2f}s stderr stall",
                )
                while True:
                    if not os.read(r_fd, 65536):
                        break
                rc = proc.wait(timeout=10.0)
            finally:
                if proc is not None and proc.poll() is None:
                    proc.kill()
                    proc.wait(timeout=5.0)
                if w_fd >= 0:
                    os.close(w_fd)
                os.close(r_fd)
            return rc, wait_for_file(status_file, timeout_seconds=5.0).strip()

        # ------------------------------------------------------------------
        # Check 1 (R10-H3): Reject initialization exit 1, syntax exit 2,
        # delayed missing dispatch (350ms sleep + exec /nonexistent), and
        # stderr stalls exceeding 500ms (650ms stall); confirm delayed valid
        # wrapper exec and clean exit 0!
        # ------------------------------------------------------------------
        init_fail_sh = write_executable_script(
            tmp_dir / "init-fail.sh",
            "#!/bin/sh\ncd /nonexistent-r10-directory || exit 1\n",
        )
        rc, st = run_verified_helper("init-exit-1", [init_fail_sh])
        self.assertEqual(rc, 1)
        self.assertTrue(
            st.startswith("exec_fail:"),
            f"R10-H3 init exit 1 must emit exec_fail, got: {st!r}",
        )

        syntax_fail_sh = write_executable_script(
            tmp_dir / "syntax-fail.sh",
            "#!/bin/sh\nif then fi\n",
        )
        rc, st = run_verified_helper("syntax-fail", [syntax_fail_sh])
        self.assertNotEqual(rc, 0)
        self.assertTrue(
            st.startswith("exec_fail:"),
            f"R10-H3 syntax failure must emit exec_fail, got: {st!r}",
        )

        delayed_missing_sh = write_executable_script(
            tmp_dir / "delayed-missing.sh",
            "#!/bin/sh\nsleep 0.35\nexec /nonexistent-r10-provider\n",
        )
        rc, st = run_verified_helper("delayed-missing", [delayed_missing_sh])
        self.assertEqual(rc, 127)
        self.assertTrue(
            st.startswith("exec_fail:"),
            f"R10-H3 delayed missing dispatch must emit exec_fail (never ok), got: {st!r}",
        )

        stalled_missing_sh = write_executable_script(
            tmp_dir / "stalled-missing.sh",
            "#!/bin/sh\nexec /nonexistent-r10-stalled-provider\n",
        )
        rc, st = run_verified_helper(
            "stalled-missing-650ms",
            [stalled_missing_sh],
            stall_stderr_seconds=0.65,
        )
        self.assertEqual(rc, 127)
        self.assertTrue(
            st.startswith("exec_fail:"),
            f"R10-H3 >500ms stderr stall must emit exec_fail after drain, got: {st!r}",
        )

        delayed_ok_sh = write_executable_script(
            tmp_dir / "delayed-ok.sh",
            f'#!/bin/sh\nsleep 0.25\nexec "{true_bin}" "$@"\n',
        )
        rc, st = run_verified_helper("delayed-ok", [delayed_ok_sh])
        self.assertEqual(rc, 0)
        self.assertEqual(st, "unconfirmed_clean_exit")

        fast_exit0_sh = write_executable_script(
            tmp_dir / "fast-exit0.sh",
            "#!/bin/sh\nexit 0\n",
        )
        rc, st = run_verified_helper("fast-exit0", [fast_exit0_sh])
        self.assertEqual(rc, 0)
        self.assertEqual(st, "unconfirmed_clean_exit")

        # ------------------------------------------------------------------
        # Check 2 (R10-H4) & Check 3 (R10-M3): Live deferred split-pane
        # resume survives persistent storage failure (chmod 0500 state dir)
        # while an unrelated pane stays responsive; 90 KiB approved prompt
        # containing \x0c (form-feed) & \x1b is recovered byte-for-byte!
        # ------------------------------------------------------------------
        codex_launch_log = tmp_dir / "r10-codex-launches.log"
        fake_agy = write_executable_script(
            tmp_dir / "fake-agy-r10.sh",
            """#!/bin/sh
printf '%s\\n' '{"event":"result","result":{"conversation_id":"agy-r10-1","status":"SUCCESS","response":"Proposal for R10.\\n```json\\n{\\"verdict\\":\\"PROPOSAL\\",\\"brief\\":\\"Ship R10 cleanly.\\",\\"points\\":[{\\"point_id\\":\\"p1\\",\\"revision\\":1,\\"title\\":\\"Durability\\",\\"recommendation\\":\\"Survive persist failure\\"}],\\"point_stances\\":[{\\"point_id\\":\\"p1\\",\\"revision\\":1,\\"stance\\":\\"support\\",\\"rationale\\":\\"Safe\\"}]}\\n```"}}'
""",
        )
        fake_codex = write_executable_script(
            tmp_dir / "fake-codex-r10.sh",
            f"""#!/bin/sh
if [ "$1" = "exec" ]; then
  out=''
  while [ $# -gt 0 ]; do
    if [ "$1" = "-o" ] && [ $# -ge 2 ]; then
      out="$2"
      shift 2
      continue
    fi
    shift
  done
  cat <<'EOF' > "$out"
Agreed on R10 plan.
```json
{{"verdict":"AGREED","point_stances":[{{"point_id":"p1","revision":1,"stance":"support","rationale":"Verified"}}]}}
```
EOF
  printf '%s\\n' '{{"type":"turn.completed"}}'
  exit 0
fi
printf 'PWD=%s|ARGS=%s\\n' "$(pwd)" "$*" >> "{codex_launch_log}"
if [ -n "${{MOE_AGENT_HOOK_FORWARDER:-}}" ]; then
  printf '{{"session_id":"codex-r10-resume-1","hook_event_name":"Stop","prompt":"Done"}}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null 2>&1 || true
fi
exit 0
""",
        )

        state_dir = Path(bridge_state_directory(port)).resolve()
        process = start_bridge(
            port,
            cwd=home_dir,
            extra_environment={
                "HOME": str(home_dir),
                "MOE_AGY_COMMAND": fake_agy,
                "MOE_CODEX_COMMAND": fake_codex,
            },
        )
        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            initial = client.read_parent_status_until({"trayKey": "anonymous:1"})
            pane1_id = int(initial["paneView"]["focusedPane"])
            client.send_pane_input(
                "anonymous:1", pane1_id, shell_marker_command("R10_WARMUP")
            )
            client.read_pane_output_until("R10_WARMUP", timeout_seconds=5.0)

            client.send_discussion_action(
                {
                    "action": "create",
                    "mode": "iterative",
                    "topic": "Round 10 live durability and exact ctrl prompt",
                    "workspacePath": str(project_dir),
                    "participants": ["antigravity", "codex"],
                }
            )
            settled = client.read_parent_status_where(
                lambda s: any(
                    r.get("kind") == "discussion"
                    and r.get("id") == "disc-1"
                    and r.get("resolutionStatus") == "verified"
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "disc-1 settled for R10 checks",
                timeout_seconds=12.0,
            )
            rev = int(
                next(
                    r
                    for r in settled["agentQueue"]["sessions"]
                    if r.get("id") == "disc-1"
                )["summaryRevision"]
            )

            # Check 3 (R10-M3): Hand off a 90 KiB approved prompt containing \x0c (form-feed)
            # and \x1b (ESC), then recover it 100% byte-for-byte via loadHandoffPrompt!
            ctrl_approved_prompt = (
                "R10_CTRL_START\x0cMID\x1b:" + ("P" * 90000) + ":\x0cR10_CTRL_END"
            )
            client.send_discussion_action(
                {
                    "action": "handoff",
                    "discussionId": "disc-1",
                    "summaryRevision": rev,
                    "provider": "codex",
                    "prompt": ctrl_approved_prompt,
                    "requestId": "req-r10-ctrl-handoff",
                }
            )
            ho_res = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionHandoffResult"
                and e.get("requestId") == "req-r10-ctrl-handoff",
                "R10-M3 ctrl prompt handoff succeeded",
                timeout_seconds=12.0,
            )
            self.assertIs(ho_res.get("ok"), True, f"R10 handoff failed: {ho_res!r}")
            impl_id = str(ho_res["sessionId"])

            client.send_discussion_action(
                {"action": "refreshDetail", "discussionId": "disc-1"}
            )
            detail_evt = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {}).get("id") == "disc-1"
                and e.get("discussion", {}).get("approvedHandoffPromptTruncated")
                is True,
                "R10-M3 compacted detail flags approvedHandoffPromptTruncated=True",
                timeout_seconds=6.0,
            )
            cur_rev = int(detail_evt["discussion"]["summaryRevision"])
            reassembled_chunks: list[str] = []
            offset = 0
            pages = 0
            while pages < 15:
                req_id = f"req-r10-m3-page-{pages}"
                client.send_discussion_action(
                    {
                        "action": "loadHandoffPrompt",
                        "discussionId": "disc-1",
                        "summaryRevision": cur_rev,
                        "fromField": "approved",
                        "fromByteOffset": offset,
                        "requestId": req_id,
                    }
                )
                page_evt = client.read_ui_event_where(
                    lambda e, expected=req_id: e.get("event")
                    == "discussionHandoffPromptPage"
                    and e.get("requestId") == expected,
                    f"R10-M3 prompt page {pages}",
                    timeout_seconds=6.0,
                )
                self.assertIs(page_evt.get("staleRevision"), False)
                self.assertEqual(int(page_evt.get("summaryRevision", 0)), cur_rev)
                self.assertEqual(int(page_evt.get("byteOffset", -1)), offset)
                reassembled_chunks.append(str(page_evt.get("chunk", "")))
                pages += 1
                if not page_evt.get("hasMore"):
                    break
                offset = int(page_evt.get("nextByteOffset", 0))
            self.assertGreater(pages, 1)
            self.assertEqual(
                "".join(reassembled_chunks),
                ctrl_approved_prompt,
                "R10-M3: form-feed/ESC approved prompt must be recovered byte-for-byte",
            )

            # Check 2 (R10-H4): Wait for impl_id to become resumable, archive it, occupy pane 1
            # so resume MUST split a fresh pane 2 (deferred RESUME_AGENT), make state_dir
            # read-only so commit_resume() persist() throws -> workspace_parent MUST survive
            # and an unrelated tray's pane MUST stay responsive!
            wait_for_file(codex_launch_log, timeout_seconds=8.0)
            client.send_agent_action({"action": "toggleSidePane"})
            client.read_parent_status_where(
                lambda s: any(
                    r.get("id") == impl_id and r.get("resumable") is True
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "R10-H4 implementer recorded provider session id",
                timeout_seconds=8.0,
            )
            client.send_agent_action({"action": "archive", "sessionId": impl_id})
            client.read_parent_status_where(
                lambda s: not any(
                    r.get("id") == impl_id
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "R10-H4 implementer archived",
                timeout_seconds=8.0,
            )

            # Occupy pane 1 with a live foreground sleep so resuming impl_id splits a fresh pane.
            client.send_pane_input(
                "anonymous:1",
                pane1_id,
                b"printf 'R10_PANE1_BUSY\\n'; sleep 30\r",
            )
            client.read_pane_output_until("R10_PANE1_BUSY", timeout_seconds=5.0)
            time.sleep(0.15)
            client.send_agent_action({"action": "toggleSidePane"})
            client.read_parent_status_where(
                lambda s: any(
                    int(p.get("paneId", 0)) == pane1_id and bool(p.get("busy"))
                    for p in s.get("panes", [])
                ),
                "R10-H4 pane 1 is busy before deferred resume",
                timeout_seconds=5.0,
            )

            # Make the agent registry store directory read-only so commit_resume() persist() throws!
            self.assertTrue(state_dir.exists(), f"expected state dir {state_dir}")
            os.chmod(state_dir, 0o500)

            client.send_agent_action({"action": "focus", "sessionId": impl_id})
            deadline = time.monotonic() + 12.0
            launch_log_text = ""
            while time.monotonic() < deadline:
                if codex_launch_log.exists():
                    launch_log_text = codex_launch_log.read_text(encoding="utf-8")
                    if "resume codex-r10-resume-1" in launch_log_text:
                        break
                time.sleep(0.05)
            self.assertIn(
                "resume codex-r10-resume-1",
                launch_log_text,
                "R10-H4: expected deferred resume to launch fake_codex with resume session ID",
            )

            # Parent MUST still be alive, surface durability notice cleanly, and keep an unrelated
            # tray's pane completely responsive!
            self.assertIsNone(
                process.poll(),
                "R10-H4: workspace_parent must NOT terminate when deferred resume persist() throws",
            )
            after_persist_err = client.read_parent_status_where(
                lambda s: "failed to persist session state"
                in str(s.get("agentQueue", {}).get("notice", "")).lower(),
                "R10-H4 durability notice published cleanly",
                timeout_seconds=8.0,
            )
            self.assertGreaterEqual(
                len(
                    [
                        p
                        for p in after_persist_err.get("panes", [])
                        if p.get("trayKey") == "anonymous:1"
                    ]
                ),
                2,
                "R10-H4: resume while pane 1 is busy must have split a deferred second pane",
            )
            resumed_row = next(
                (
                    r
                    for r in after_persist_err.get("agentQueue", {}).get("sessions", [])
                    if r.get("id") == impl_id
                ),
                None,
            )
            self.assertIsNotNone(
                resumed_row,
                "R10-H4: already-launched resumed session must remain active in memory",
            )
            self.assertNotEqual(
                resumed_row.get("resumeFailureReason"),
                "provider_launch_failed",
                "R10-H4: durability failure must NOT misclassify launched resume as provider launch failure",
            )

            # Verify an unrelated pane on anonymous:2 responds normally!
            client.send_tray_switch(2)
            tray2_status = client.read_parent_status_until({"trayKey": "anonymous:2"})
            tray2_pane = int(tray2_status["paneView"]["focusedPane"])
            client.send_pane_input(
                "anonymous:2",
                tray2_pane,
                shell_marker_command("R10_UNRELATED_PANE_ALIVE"),
            )
            client.read_pane_output_until(
                "R10_UNRELATED_PANE_ALIVE", timeout_seconds=5.0
            )
            self.assertIsNone(process.poll())
        finally:
            if state_dir.exists():
                os.chmod(state_dir, 0o700)
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_round11_hook_confirmed_launch_wrappers_and_cli_ipc_durability(self):
        port = free_loopback_port()
        tmp_dir = Path(os.environ["TEST_TMPDIR"]) / f"discussion-r11-{port}"
        home_dir = (tmp_dir / "fake-home").resolve()
        project_dir = (tmp_dir / "r11-project").resolve()
        state_dir = Path(bridge_state_directory(port)).resolve()
        home_dir.mkdir(parents=True, exist_ok=True)
        project_dir.mkdir(parents=True, exist_ok=True)
        state_dir.mkdir(parents=True, exist_ok=True)
        parent_bin = runfile_path("src/parent/workspace_parent")
        true_bin = shutil.which("true") or "/bin/true"
        nice_bin = shutil.which("nice") or "/usr/bin/nice"
        timeout_bin = shutil.which("timeout") or "/usr/bin/timeout"

        def run_verified_exit(
            name: str, cmd: list[str], extra_env: dict[str, str] | None = None
        ) -> tuple[int, str]:
            ticket = tmp_dir / f"r11-{name}.ticket"
            claimed = tmp_dir / f"r11-{name}.claimed"
            committed = tmp_dir / f"r11-{name}.committed"
            status_file = tmp_dir / f"r11-{name}.status"
            ticket.write_text("launch\n", encoding="utf-8")
            env = dict(os.environ)
            if extra_env:
                env.update(extra_env)
            proc = subprocess.run(
                [
                    parent_bin,
                    "--verified-launch",
                    str(ticket),
                    str(claimed),
                    str(committed),
                    str(status_file),
                    str(project_dir),
                    "--",
                    *cmd,
                ],
                env=env,
                capture_output=True,
                text=True,
                timeout=10.0,
                check=False,
            )
            return proc.returncode, wait_for_file(
                status_file, timeout_seconds=5.0
            ).strip()

        def run_verified_live(
            name: str, cmd: list[str], extra_env: dict[str, str] | None = None
        ) -> str:
            ticket = tmp_dir / f"r11-live-{name}.ticket"
            claimed = tmp_dir / f"r11-live-{name}.claimed"
            committed = tmp_dir / f"r11-live-{name}.committed"
            status_file = tmp_dir / f"r11-live-{name}.status"
            ticket.write_text("launch\n", encoding="utf-8")
            with LocalEventSocketServer() as ev_server:
                env = dict(os.environ)
                env.update(ev_server.env_for(parent_bin))
                if extra_env:
                    env.update(extra_env)
                proc = subprocess.Popen(
                    [
                        parent_bin,
                        "--verified-launch",
                        str(ticket),
                        str(claimed),
                        str(committed),
                        str(status_file),
                        str(project_dir),
                        "--",
                        *cmd,
                    ],
                    env=env,
                    start_new_session=True,
                    stdout=subprocess.DEVNULL,
                    stderr=subprocess.DEVNULL,
                )
                try:
                    status_text = wait_for_file(
                        status_file, timeout_seconds=5.0
                    ).strip()
                    # Process must still be running live right after hook confirmation!
                    self.assertIsNone(
                        proc.poll(),
                        f"R11-H4 ({name}): live provider should still be running after 'ok'",
                    )
                    self.assertTrue(
                        ev_server.received_lines,
                        f"R12-H3 ({name}): expected forwarded hook delivery on event socket",
                    )
                    return status_text
                finally:
                    try:
                        os.kill(proc.pid, signal.SIGTERM)
                    except ProcessLookupError:
                        pass
                    try:
                        proc.wait(timeout=5.0)
                    except subprocess.TimeoutExpired:
                        try:
                            os.killpg(proc.pid, signal.SIGKILL)
                        except ProcessLookupError:
                            pass
                        proc.wait(timeout=5.0)

        # ------------------------------------------------------------------
        # 1. R11-H4 Negative intermediate launchers MUST fail closed with
        #    exec_fail: (ZERO false "ok" regardless of binary name!).
        # ------------------------------------------------------------------
        bad_nice_sh = write_executable_script(
            tmp_dir / "bad-nice.sh",
            f'#!/bin/sh\nexec "{nice_bin}" -n 1 /nonexistent-r11-provider "$@"\n',
        )
        rc, st = run_verified_exit("bad-nice", [bad_nice_sh])
        self.assertNotEqual(rc, 0)
        self.assertTrue(
            st.startswith("exec_fail:"),
            f"R11-H4: nice -> missing target must emit exec_fail, got {st!r}",
        )

        bad_timeout_sh = write_executable_script(
            tmp_dir / "bad-timeout.sh",
            f'#!/bin/sh\nexec "{timeout_bin}" 2 /nonexistent-r11-provider "$@"\n',
        )
        rc, st = run_verified_exit("bad-timeout", [bad_timeout_sh])
        self.assertNotEqual(rc, 0)
        self.assertTrue(
            st.startswith("exec_fail:"),
            f"R11-H4: timeout -> missing target must emit exec_fail, got {st!r}",
        )

        bad_python_sh = write_executable_script(
            tmp_dir / "bad-python.sh",
            f'#!/bin/sh\nexec {shlex.quote(sys.executable)} /nonexistent-r11-provider.py "$@"\n',
        )
        rc, st = run_verified_exit("bad-python", [bad_python_sh])
        self.assertNotEqual(rc, 0)
        self.assertTrue(
            st.startswith("exec_fail:"),
            f"R11-H4: python3 -> missing script must emit exec_fail, got {st!r}",
        )

        # Silent hung non-provider wrapper (no hook, never exits) MUST NOT publish "ok"!
        silent_hang_sh = write_executable_script(
            tmp_dir / "silent-hang.sh",
            "#!/bin/sh\nsleep 30\n",
        )
        hang_ticket = tmp_dir / "r11-hang.ticket"
        hang_claimed = tmp_dir / "r11-hang.claimed"
        hang_committed = tmp_dir / "r11-hang.committed"
        hang_status = tmp_dir / "r11-hang.status"
        hang_ticket.write_text("launch\n", encoding="utf-8")
        hang_proc = subprocess.Popen(
            [
                parent_bin,
                "--verified-launch",
                str(hang_ticket),
                str(hang_claimed),
                str(hang_committed),
                str(hang_status),
                str(project_dir),
                "--",
                silent_hang_sh,
            ],
            start_new_session=True,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        try:
            wait_for_file(hang_committed, timeout_seconds=5.0)
            time.sleep(0.35)
            self.assertFalse(
                hang_status.exists(),
                "R11-H4: unconfirmed non-provider wrapper must NOT publish 'ok' on elapsed time",
            )
        finally:
            try:
                os.killpg(hang_proc.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
            hang_proc.wait(timeout=5.0)

        # ------------------------------------------------------------------
        # 2. R11-H4 Positive launchers across intermediate wrappers AND
        #    non-exec shell dispatch (distinct child PID!) MUST confirm "ok"!
        # ------------------------------------------------------------------
        hooked_live_provider = write_executable_script(
            tmp_dir / "hooked-live-provider.sh",
            """#!/bin/sh
printf '{"hook_event_name":"SessionStart"}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
exec sleep 30
""",
        )
        good_nice_sh = write_executable_script(
            tmp_dir / "good-nice.sh",
            f'#!/bin/sh\nexec "{nice_bin}" -n 1 "{hooked_live_provider}" "$@"\n',
        )
        self.assertEqual(run_verified_live("good-nice", [good_nice_sh]), "ok")

        good_timeout_sh = write_executable_script(
            tmp_dir / "good-timeout.sh",
            f'#!/bin/sh\nexec "{timeout_bin}" 15 "{hooked_live_provider}" "$@"\n',
        )
        self.assertEqual(run_verified_live("good-timeout", [good_timeout_sh]), "ok")

        non_exec_sh = write_executable_script(
            tmp_dir / "non-exec-wrapper.sh",
            f'#!/bin/sh\n"{hooked_live_provider}" "$@"\n',
        )
        self.assertEqual(run_verified_live("non-exec-sh", [non_exec_sh]), "ok")

        hooked_py = tmp_dir / "hooked_provider.py"
        hooked_py.write_text(
            "import os, subprocess, time\n"
            "subprocess.run([os.environ['MOE_AGENT_HOOK_FORWARDER'], '--forward-agent-hook-event'], "
            'input=\'{"hook_event_name":"SessionStart"}\', text=True, check=True, stdout=subprocess.DEVNULL)\n'
            "time.sleep(30)\n",
            encoding="utf-8",
        )
        good_python_sh = write_executable_script(
            tmp_dir / "good-python.sh",
            f'#!/bin/sh\nexec {shlex.quote(sys.executable)} "{hooked_py}" "$@"\n',
        )
        self.assertEqual(run_verified_live("good-python", [good_python_sh]), "ok")

        non_exec_true_sh = write_executable_script(
            tmp_dir / "non-exec-true.sh",
            f'#!/bin/sh\n"{true_bin}"\n',
        )
        rc, st = run_verified_exit("non-exec-true", [non_exec_true_sh])
        self.assertEqual(rc, 0)
        self.assertEqual(st, "unconfirmed_clean_exit")

        # ------------------------------------------------------------------
        # 3. R11-H2 Live bridge unwritable-store (chmod 0500 state_dir):
        #    Manually starting a CLI provider via workspace IPC
        #    (`codex` -> `workspace_parent --exec-agent codex` ->
        #    `register_cli_launch()`) MUST NOT terminate workspace_parent,
        #    must register the session in memory with durability notice, and
        #    must keep an unrelated pane completely responsive!
        # ------------------------------------------------------------------
        cli_log = tmp_dir / "r11-cli-agent.log"
        fake_cli_codex = write_executable_script(
            tmp_dir / "fake-cli-codex.sh",
            f"""#!/bin/sh
printf 'LAUNCH_ID=%s\\n' "${{MOE_AGENT_LAUNCH_ID:-}}" > "{cli_log}"
printf '{{"session_id":"codex-r11-cli-1","hook_event_name":"Stop","prompt":"Manual CLI"}}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null 2>&1 || true
sleep 30
""",
        )

        process = start_bridge(
            port,
            cwd=home_dir,
            extra_environment={
                "HOME": str(home_dir),
                "MOE_CODEX_COMMAND": fake_cli_codex,
            },
        )
        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            initial = client.read_parent_status_until({"trayKey": "anonymous:1"})
            pane1_id = int(initial["paneView"]["focusedPane"])
            client.send_pane_input(
                "anonymous:1", pane1_id, shell_marker_command("R11_READY")
            )
            client.read_pane_output_until("R11_READY", timeout_seconds=5.0)

            # Make state_dir read-only so register_cli_launch() -> persist() fails on mkostemp!
            os.chmod(state_dir, 0o500)

            # Manually start `codex` through MOE's pane wrapper (invokes workspace IPC
            # `register_cli_launch()` inside the parent event loop).
            client.send_pane_input("anonymous:1", pane1_id, b"codex\r")
            cli_log_text = wait_for_file(cli_log, timeout_seconds=8.0)
            self.assertIn(
                "LAUNCH_ID=agent-",
                cli_log_text,
                f"R11-H2: expected manual CLI launch to register via workspace IPC, got {cli_log_text!r}",
            )

            self.assertIsNone(
                process.poll(),
                "R11-H2: workspace_parent must NOT crash when register_cli_launch() cannot write to state_dir",
            )
            after_cli = client.read_parent_status_where(
                lambda s: any(
                    r.get("kind") != "discussion" and r.get("provider") == "codex"
                    for r in s.get("agentQueue", {}).get("sessions", [])
                )
                and "failed to persist session state"
                in str(s.get("agentQueue", {}).get("notice", "")).lower(),
                "R11-H2 manual CLI agent registered coherently with durability notice",
                timeout_seconds=8.0,
            )
            self.assertTrue(
                any(
                    r.get("kind") != "discussion" and r.get("provider") == "codex"
                    for r in after_cli.get("agentQueue", {}).get("sessions", [])
                )
            )

            # Unrelated tray/pane must remain completely responsive!
            client.send_tray_switch(2)
            tray2 = client.read_parent_status_until({"trayKey": "anonymous:2"})
            tray2_pane = int(tray2["paneView"]["focusedPane"])
            client.send_pane_input(
                "anonymous:2",
                tray2_pane,
                shell_marker_command("R11_UNRELATED_PANE_ALIVE"),
            )
            client.read_pane_output_until(
                "R11_UNRELATED_PANE_ALIVE", timeout_seconds=5.0
            )
            self.assertIsNone(process.poll())
        finally:
            if state_dir.exists():
                os.chmod(state_dir, 0o700)
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_round12_launch_confirmation_and_timeout_tree_cleanup(self):
        port = free_loopback_port()
        tmp_dir = Path(os.environ["TEST_TMPDIR"]) / f"discussion-r12-{port}"
        home_dir = (tmp_dir / "fake-home").resolve()
        project_dir = (tmp_dir / "r12-project").resolve()
        home_dir.mkdir(parents=True, exist_ok=True)
        project_dir.mkdir(parents=True, exist_ok=True)
        parent_bin = runfile_path("src/parent/workspace_parent")
        timeout_bin = shutil.which("timeout") or "/usr/bin/timeout"

        def run_verified_exit(
            name: str, cmd: list[str], extra_env: dict[str, str] | None = None
        ) -> tuple[int, str]:
            ticket = tmp_dir / f"r12-{name}.ticket"
            claimed = tmp_dir / f"r12-{name}.claimed"
            committed = tmp_dir / f"r12-{name}.committed"
            status_file = tmp_dir / f"r12-{name}.status"
            ticket.write_text("launch\n", encoding="utf-8")
            env = dict(os.environ)
            if extra_env:
                env.update(extra_env)
            proc = subprocess.run(
                [
                    parent_bin,
                    "--verified-launch",
                    str(ticket),
                    str(claimed),
                    str(committed),
                    str(status_file),
                    str(project_dir),
                    "--",
                    *cmd,
                ],
                env=env,
                capture_output=True,
                text=True,
                timeout=10.0,
                check=False,
            )
            return proc.returncode, wait_for_file(
                status_file, timeout_seconds=5.0
            ).strip()

        # ------------------------------------------------------------------
        # 1. R12-H3: Clean-exit wrappers that mask missing providers MUST
        #    NEVER confirm as "ok" (report "unconfirmed_clean_exit" instead),
        #    and unknown/cross-provider/undelivered hooks MUST NOT confirm!
        # ------------------------------------------------------------------
        masked_pipe_sh = write_executable_script(
            tmp_dir / "masked-pipe.sh",
            '#!/bin/sh\n/nonexistent-r12-provider "$@" 2>&1 | cat\n',
        )
        rc, st = run_verified_exit("masked-pipe", [masked_pipe_sh])
        self.assertEqual(rc, 0)
        self.assertEqual(st, "unconfirmed_clean_exit")

        cleanup_wrapper_sh = write_executable_script(
            tmp_dir / "cleanup-wrapper.sh",
            '#!/bin/sh\n/nonexistent-r12-provider "$@" || printf "cleanup ok\\n"\n',
        )
        rc, st = run_verified_exit("cleanup-wrapper", [cleanup_wrapper_sh])
        self.assertEqual(rc, 0)
        self.assertEqual(st, "unconfirmed_clean_exit")

        conditional_noop_sh = write_executable_script(
            tmp_dir / "conditional-noop.sh",
            '#!/bin/sh\nif [ -x /nonexistent-r12-provider ]; then exec /nonexistent-r12-provider "$@"; fi\n',
        )
        rc, st = run_verified_exit("conditional-noop", [conditional_noop_sh])
        self.assertEqual(rc, 0)
        self.assertEqual(st, "unconfirmed_clean_exit")

        unknown_method_sh = write_executable_script(
            tmp_dir / "unknown-method.sh",
            '#!/bin/sh\nprintf \'{"method":"unknown"}\' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null\n',
        )
        with LocalEventSocketServer() as ev_server:
            rc, st = run_verified_exit(
                "unknown-method",
                [unknown_method_sh],
                extra_env=ev_server.env_for(parent_bin, provider="codex"),
            )
            self.assertEqual(rc, 0)
            self.assertEqual(st, "unconfirmed_clean_exit")

            cross_provider_sh = write_executable_script(
                tmp_dir / "cross-provider.sh",
                '#!/bin/sh\nprintf \'{"method":"thread/started"}\' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null\n',
            )
            rc, st = run_verified_exit(
                "cross-provider",
                [cross_provider_sh],
                extra_env=ev_server.env_for(parent_bin, provider="antigravity"),
            )
            self.assertEqual(rc, 0)
            self.assertEqual(st, "unconfirmed_clean_exit")

            # Dead/unreachable event socket MUST NOT confirm even for a valid SessionStart!
            dead_sock_env = ev_server.env_for(parent_bin, provider="codex")
            dead_sock_env["MOE_AGENT_EVENT_SOCKET"] = str(tmp_dir / "missing.sock")
            valid_hook_exit_sh = write_executable_script(
                tmp_dir / "valid-hook-exit.sh",
                '#!/bin/sh\nprintf \'{"hook_event_name":"SessionStart"}\' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null\n',
            )
            rc, st = run_verified_exit(
                "dead-socket", [valid_hook_exit_sh], extra_env=dead_sock_env
            )
            self.assertEqual(rc, 0)
            self.assertEqual(st, "unconfirmed_clean_exit")

            # Recognized Codex method (`thread/started`) with live socket DOES confirm "ok"!
            rc, st = run_verified_exit(
                "codex-thread-started",
                [cross_provider_sh],
                extra_env=ev_server.env_for(parent_bin, provider="codex"),
            )
            self.assertEqual(rc, 0)
            self.assertEqual(st, "ok")

        # ------------------------------------------------------------------
        # 2. R12-H4 standalone check: `timeout 30 <trapped_child>` creates a
        #    DISTINCT process group; sending SIGTERM ONLY to supervisor PID
        #    MUST kill and reap BOTH `timeout` AND the SIGTERM-trapping child!
        # ------------------------------------------------------------------
        child_meta = tmp_dir / "r12-standalone-timeout-child.meta"
        trapped_child_py = tmp_dir / "r12_trapped_child.py"
        trapped_child_py.write_text(
            "import os, signal, subprocess, sys, time\n"
            "signal.signal(signal.SIGTERM, signal.SIG_IGN)\n"
            f"with open({str(child_meta)!r}, 'w', encoding='utf-8') as f:\n"
            "    f.write(f'{os.getpid()} {os.getpgrp()}\\n')\n"
            "if os.environ.get('R12_EMIT_HOOK') == '1':\n"
            "    subprocess.run([os.environ['MOE_AGENT_HOOK_FORWARDER'], '--forward-agent-hook-event'], "
            'input=\'{"hook_event_name":"SessionStart"}\', text=True, check=True, stdout=subprocess.DEVNULL)\n'
            "time.sleep(30)\n",
            encoding="utf-8",
        )
        timeout_wrapper_sh = write_executable_script(
            tmp_dir / "r12-standalone-timeout.sh",
            f'#!/bin/sh\nexec "{timeout_bin}" 30 {shlex.quote(sys.executable)} "{trapped_child_py}" "$@"\n',
        )
        with LocalEventSocketServer() as ev_server:
            st_ticket = tmp_dir / "r12-to-stand.ticket"
            st_claimed = tmp_dir / "r12-to-stand.claimed"
            st_committed = tmp_dir / "r12-to-stand.committed"
            st_status = tmp_dir / "r12-to-stand.status"
            st_ticket.write_text("launch\n", encoding="utf-8")
            env = {
                **os.environ,
                **ev_server.env_for(parent_bin, provider="codex"),
                "R12_EMIT_HOOK": "1",
            }
            sup_proc = subprocess.Popen(
                [
                    parent_bin,
                    "--verified-launch",
                    str(st_ticket),
                    str(st_claimed),
                    str(st_committed),
                    str(st_status),
                    str(project_dir),
                    "--",
                    timeout_wrapper_sh,
                ],
                env=env,
                start_new_session=True,
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
            )
            try:
                self.assertEqual(
                    wait_for_file(st_status, timeout_seconds=5.0).strip(), "ok"
                )
                committed_parts = wait_for_file(
                    st_committed, timeout_seconds=5.0
                ).split()
                sup_pgid = int(committed_parts[0])
                child_parts = wait_for_file(child_meta, timeout_seconds=5.0).split()
                child_pid, child_pgid = int(child_parts[0]), int(child_parts[1])
                self.assertNotEqual(
                    child_pgid,
                    sup_pgid,
                    "R12-H4 fixture sanity: GNU timeout must place child in a distinct PGID",
                )
                # Send SIGTERM ONLY to supervisor PID (not child_pgid!): supervisor must escalate
                # to SIGKILL across the separate PGID because child ignores SIGTERM!
                os.kill(sup_proc.pid, signal.SIGTERM)
                sup_proc.wait(timeout=5.0)
                wait_for_process_exit(child_pid, timeout_seconds=3.0)
            finally:
                if sup_proc.poll() is None:
                    sup_proc.kill()
                    sup_proc.wait(timeout=5.0)

        # ------------------------------------------------------------------
        # 3. R12-H3 + R12-H4 LIVE BRIDGE verification across ALL 3 cancellation
        #    paths for a `timeout`-wrapped provider (separate PGID!) PLUS an
        #    uninstrumented long-running provider AND unrelated foreground check!
        # ------------------------------------------------------------------
        mode_file = tmp_dir / "r12-codex-mode.txt"
        release_hook_file = tmp_dir / "r12-release-hook.flag"
        live_child_meta = tmp_dir / "r12-live-child.meta"
        watcher_fail_flag = tmp_dir / "r12-watcher-fail.flag"
        unrelated_pid_file = tmp_dir / "r12-unrelated-fg.pid"

        fake_agy = write_executable_script(
            tmp_dir / "fake-agy-r12.sh",
            """#!/bin/sh
printf '%s\\n' '{"event":"result","result":{"conversation_id":"agy-r12-1","status":"SUCCESS","response":"Proposal for R12.\\n```json\\n{\\"verdict\\":\\"PROPOSAL\\",\\"brief\\":\\"Verify hook confirmation and timeout tree ownership.\\",\\"points\\":[{\\"point_id\\":\\"p1\\",\\"revision\\":1,\\"title\\":\\"Ownership\\",\\"recommendation\\":\\"Reap timeout descendants\\"}],\\"point_stances\\":[{\\"point_id\\":\\"p1\\",\\"revision\\":1,\\"stance\\":\\"support\\",\\"rationale\\":\\"Safe\\"}]}\\n```"}}'
""",
        )
        live_child_py = tmp_dir / "r12_live_child.py"
        live_child_py.write_text(
            "import os, pathlib, subprocess, time\n"
            f"mode_path = pathlib.Path({str(mode_file)!r})\n"
            f"release_path = pathlib.Path({str(release_hook_file)!r})\n"
            f"meta_path = pathlib.Path({str(live_child_meta)!r})\n"
            "mode = mode_path.read_text(encoding='utf-8').strip() if mode_path.exists() else 'unhooked'\n"
            "meta_path.write_text(f'{os.getpid()} {os.getpgrp()}\\n', encoding='utf-8')\n"
            "if mode == 'delayed_hook':\n"
            "    deadline = time.monotonic() + 10.0\n"
            "    while not release_path.exists() and time.monotonic() < deadline:\n"
            "        time.sleep(0.03)\n"
            "    subprocess.run([os.environ['MOE_AGENT_HOOK_FORWARDER'], '--forward-agent-hook-event'], "
            'input=\'{"hook_event_name":"SessionStart"}\', text=True, check=False, stdout=subprocess.DEVNULL)\n'
            "elif mode == 'immediate_hook':\n"
            "    subprocess.run([os.environ['MOE_AGENT_HOOK_FORWARDER'], '--forward-agent-hook-event'], "
            'input=\'{"hook_event_name":"SessionStart"}\', text=True, check=False, stdout=subprocess.DEVNULL)\n'
            "time.sleep(30)\n",
            encoding="utf-8",
        )
        fake_codex = write_executable_script(
            tmp_dir / "fake-codex-r12.sh",
            f"""#!/bin/sh
if [ "$1" = "exec" ]; then
  out=''
  while [ $# -gt 0 ]; do
    if [ "$1" = "-o" ] && [ $# -ge 2 ]; then
      out="$2"
      shift 2
      continue
    fi
    shift
  done
  cat <<'EOF' > "$out"
Agreed on R12 plan.
```json
{{"verdict":"AGREED","point_stances":[{{"point_id":"p1","revision":1,"stance":"support","rationale":"Verified"}}]}}
```
EOF
  printf '%s\\n' '{{"type":"turn.completed"}}'
  exit 0
fi
exec "{timeout_bin}" 30 {shlex.quote(sys.executable)} "{live_child_py}" "$@"
""",
        )

        process = start_bridge(
            port,
            cwd=home_dir,
            extra_environment={
                "HOME": str(home_dir),
                "MOE_AGY_COMMAND": fake_agy,
                "MOE_CODEX_COMMAND": fake_codex,
                "MOE_TEST_VERIFIED_LAUNCH_WATCHER_FAIL_FILE": str(watcher_fail_flag),
            },
        )
        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            initial = client.read_parent_status_until({"trayKey": "anonymous:1"})
            pane1_id = int(initial["paneView"]["focusedPane"])
            client.send_pane_input(
                "anonymous:1", pane1_id, shell_marker_command("R12_READY")
            )
            client.read_pane_output_until("R12_READY", timeout_seconds=5.0)

            client.send_discussion_action(
                {
                    "action": "create",
                    "mode": "iterative",
                    "topic": "Round 12 timeout cleanup and uninstrumented fail-closed",
                    "workspacePath": str(project_dir),
                    "participants": ["antigravity", "codex"],
                }
            )
            settled = client.read_parent_status_where(
                lambda s: any(
                    r.get("kind") == "discussion"
                    and r.get("id") == "disc-1"
                    and r.get("resolutionStatus") == "verified"
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "disc-1 settled for R12 live checks",
                timeout_seconds=12.0,
            )
            rev = int(
                next(
                    r
                    for r in settled["agentQueue"]["sessions"]
                    if r.get("id") == "disc-1"
                )["summaryRevision"]
            )

            # Path A (R12-H3 + R12-H4): Uninstrumented long-running `timeout 30 <child>`
            # expires without recognized provider hook -> handoff fails closed AND descendant
            # in `timeout`'s separate PGID is terminated!
            mode_file.write_text("unhooked\n", encoding="utf-8")
            if live_child_meta.exists():
                live_child_meta.unlink()
            client.send_discussion_action(
                {
                    "action": "handoff",
                    "discussionId": "disc-1",
                    "summaryRevision": rev,
                    "provider": "codex",
                    "prompt": "R12 uninstrumented timeout check",
                    "requestId": "req-r12-unhooked",
                }
            )
            unhooked_pid, unhooked_pgid = (
                int(x)
                for x in wait_for_file(live_child_meta, timeout_seconds=8.0).split()
            )
            ho_unhooked = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionHandoffResult"
                and e.get("requestId") == "req-r12-unhooked",
                "R12-H3 uninstrumented long-running handoff fails closed",
                timeout_seconds=12.0,
            )
            self.assertIs(ho_unhooked.get("ok"), False)
            self.assertIn("provider hook", str(ho_unhooked.get("error", "")).lower())
            wait_for_process_exit(unhooked_pid, timeout_seconds=4.0)
            self.assertGreater(unhooked_pgid, 0)

            # Wait briefly for pane shell to return to prompt after supervisor exit.
            time.sleep(0.25)

            # Path B (R12-H4): Provisional session archival while `timeout 30 <child>` is running
            # MUST terminate the managed descendant in its separate PGID!
            mode_file.write_text("unhooked\n", encoding="utf-8")
            if live_child_meta.exists():
                live_child_meta.unlink()
            client.send_discussion_action(
                {
                    "action": "handoff",
                    "discussionId": "disc-1",
                    "summaryRevision": rev,
                    "provider": "codex",
                    "prompt": "R12 provisional archive timeout check",
                    "requestId": "req-r12-archive-timeout",
                }
            )
            arch_pid, _ = (
                int(x)
                for x in wait_for_file(live_child_meta, timeout_seconds=8.0).split()
            )
            prov_status = client.read_parent_status_where(
                lambda s: any(
                    r.get("kind") != "discussion" and r.get("provider") == "codex"
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "provisional agent visible before archive",
                timeout_seconds=5.0,
            )
            prov_id = next(
                r["id"]
                for r in prov_status["agentQueue"]["sessions"]
                if r.get("kind") != "discussion" and r.get("provider") == "codex"
            )
            client.send_agent_action({"action": "archive", "sessionId": prov_id})
            ho_arch = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionHandoffResult"
                and e.get("requestId") == "req-r12-archive-timeout",
                "R12-H4 provisional archive fails handoff",
                timeout_seconds=8.0,
            )
            self.assertIs(ho_arch.get("ok"), False)
            wait_for_process_exit(arch_pid, timeout_seconds=4.0)
            time.sleep(0.25)

            # Path C (R12-H4): Stale handoff completion after intervening discussion archive
            # MUST terminate `timeout`'s managed descendant in its separate PGID!
            mode_file.write_text("delayed_hook\n", encoding="utf-8")
            if release_hook_file.exists():
                release_hook_file.unlink()
            if live_child_meta.exists():
                live_child_meta.unlink()
            client.send_discussion_action(
                {
                    "action": "handoff",
                    "discussionId": "disc-1",
                    "summaryRevision": rev,
                    "provider": "codex",
                    "prompt": "R12 stale handoff timeout check",
                    "requestId": "req-r12-stale-timeout",
                }
            )
            stale_pid, _ = (
                int(x)
                for x in wait_for_file(live_child_meta, timeout_seconds=8.0).split()
            )
            # Archive discussion while hook is held -> handoff becomes stale when hook confirms!
            client.send_discussion_action(
                {"action": "archive", "discussionId": "disc-1"}
            )
            client.read_parent_status_where(
                lambda s: not any(
                    r.get("kind") == "discussion" and r.get("id") == "disc-1"
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "disc-1 archived before delayed hook release",
                timeout_seconds=5.0,
            )
            release_hook_file.write_text("go\n", encoding="utf-8")
            ho_stale = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionHandoffResult"
                and e.get("requestId") == "req-r12-stale-timeout",
                "R12-H4 stale handoff fails cleanly",
                timeout_seconds=10.0,
            )
            self.assertIs(ho_stale.get("ok"), False)
            wait_for_process_exit(stale_pid, timeout_seconds=4.0)

            # Unrelated foreground process check: start an unrelated sleep in pane 1 after all
            # cancelled launches finished and verify it stays alive and undisturbed!
            time.sleep(0.3)
            client.send_pane_input(
                "anonymous:1",
                pane1_id,
                f"sh -c 'echo $$ > \"{unrelated_pid_file}\"; exec sleep 30'\r".encode(
                    "utf-8"
                ),
            )
            unrelated_pid = int(
                wait_for_file(unrelated_pid_file, timeout_seconds=5.0).strip()
            )
            time.sleep(0.4)
            os.kill(unrelated_pid, 0)
            self.assertIsNone(process.poll())
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_round13_early_exit_descendant_cleanup_and_session_collision(self):
        port = free_loopback_port()
        tmp_dir = Path(os.environ["TEST_TMPDIR"]) / f"discussion-r13-{port}"
        home_dir = (tmp_dir / "fake-home").resolve()
        project_dir = (tmp_dir / "r13-project").resolve()
        home_dir.mkdir(parents=True, exist_ok=True)
        project_dir.mkdir(parents=True, exist_ok=True)
        parent_bin = runfile_path("src/parent/workspace_parent")

        # ------------------------------------------------------------------
        # 1. R13-H2 Part A: Unconfirmed early-exiting wrappers (exit 0 AND
        #    exit 1) that background a SIGTERM-ignoring descendant MUST kill
        #    and reap every descendant BEFORE publishing failure status!
        # ------------------------------------------------------------------
        for label, exit_code, expected_status_prefix in (
            ("early-exit0", 0, "unconfirmed_clean_exit"),
            ("early-exit1", 1, "exec_fail:provider exited with status 1"),
        ):
            wrapper_pid_file = tmp_dir / f"{label}.wrapper.pid"
            bg_pid_file = tmp_dir / f"{label}.bg.pid"
            bg_child_sh = write_executable_script(
                tmp_dir / f"{label}-bg.sh",
                f"""#!/bin/sh
trap '' TERM
echo $$ > "{bg_pid_file}"
sleep 30
""",
            )
            wrapper_sh = write_executable_script(
                tmp_dir / f"{label}.sh",
                f"""#!/bin/sh
echo $$ > "{wrapper_pid_file}"
"{bg_child_sh}" </dev/null >/dev/null 2>&1 &
while [ ! -s "{bg_pid_file}" ]; do
  sleep 0.02
done
exit {exit_code}
""",
            )
            ticket = tmp_dir / f"r13-{label}.ticket"
            claimed = tmp_dir / f"r13-{label}.claimed"
            committed = tmp_dir / f"r13-{label}.committed"
            status_file = tmp_dir / f"r13-{label}.status"
            ticket.write_text("launch\n", encoding="utf-8")
            proc = subprocess.run(
                [
                    parent_bin,
                    "--verified-launch",
                    str(ticket),
                    str(claimed),
                    str(committed),
                    str(status_file),
                    str(project_dir),
                    "--",
                    wrapper_sh,
                ],
                capture_output=True,
                text=True,
                timeout=10.0,
                check=False,
            )
            self.assertEqual(proc.returncode, exit_code)
            status_text = wait_for_file(status_file, timeout_seconds=5.0).strip()
            self.assertTrue(
                status_text.startswith(expected_status_prefix),
                f"{label}: unexpected status {status_text!r}",
            )
            wrapper_pid = int(wrapper_pid_file.read_text(encoding="utf-8").strip())
            bg_pid = int(bg_pid_file.read_text(encoding="utf-8").strip())
            self.assertNotEqual(bg_pid, wrapper_pid)
            with self.assertRaises(ProcessLookupError):
                os.kill(bg_pid, 0)

        # ------------------------------------------------------------------
        # 2. R13-H2 Part B: Confirmed early-exiting wrapper lifetime contract!
        #    If the provider confirms via a valid launch-bound hook and the
        #    direct wrapper then exits 0 while the real provider keeps running
        #    in the background, the subreaper supervisor stays alive owning
        #    the descendant and cleanly terminates & reaps it on SIGTERM!
        # ------------------------------------------------------------------
        with LocalEventSocketServer() as ev_server:
            conf_wrapper_pid_file = tmp_dir / "confirmed-early.wrapper.pid"
            bg_conf_pid_file = tmp_dir / "confirmed-early.bg.pid"
            bg_conf_ack_flag = tmp_dir / "confirmed-early.acked"
            bg_conf_child_sh = write_executable_script(
                tmp_dir / "confirmed-early-bg.sh",
                f"""#!/bin/sh
trap '' TERM
echo $$ > "{bg_conf_pid_file}"
printf '{{"hook_event_name":"SessionStart","session_id":"conv-r13-bg"}}' \\
  | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
: > "{bg_conf_ack_flag}"
sleep 30
""",
            )
            confirmed_early_sh = write_executable_script(
                tmp_dir / "confirmed-early.sh",
                f"""#!/bin/sh
echo $$ > "{conf_wrapper_pid_file}"
"{bg_conf_child_sh}" </dev/null >/dev/null 2>&1 &
while [ ! -f "{bg_conf_ack_flag}" ]; do
  sleep 0.02
done
exit 0
""",
            )
            ticket = tmp_dir / "r13-conf-early.ticket"
            claimed = tmp_dir / "r13-conf-early.claimed"
            committed = tmp_dir / "r13-conf-early.committed"
            status_file = tmp_dir / "r13-conf-early.status"
            ticket.write_text("launch\n", encoding="utf-8")
            sup = subprocess.Popen(
                [
                    parent_bin,
                    "--verified-launch",
                    str(ticket),
                    str(claimed),
                    str(committed),
                    str(status_file),
                    str(project_dir),
                    "--",
                    confirmed_early_sh,
                ],
                env={
                    **os.environ,
                    **ev_server.env_for(parent_bin, provider="codex"),
                },
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
            )
            try:
                self.assertEqual(
                    wait_for_file(status_file, timeout_seconds=5.0).strip(), "ok"
                )
                conf_wrapper_pid = int(
                    wait_for_file(conf_wrapper_pid_file, timeout_seconds=5.0).strip()
                )
                bg_conf_pid = int(
                    wait_for_file(bg_conf_pid_file, timeout_seconds=5.0).strip()
                )
                self.assertNotEqual(bg_conf_pid, conf_wrapper_pid)
                wait_for_process_exit(conf_wrapper_pid, timeout_seconds=3.0)
                time.sleep(0.25)
                # Direct wrapper has exited 0, yet supervisor MUST stay alive
                # owning the confirmed background provider!
                self.assertIsNone(sup.poll())
                os.kill(bg_conf_pid, 0)
                sup.send_signal(signal.SIGTERM)
                sup.wait(timeout=5.0)
                wait_for_process_exit(bg_conf_pid, timeout_seconds=3.0)
            finally:
                if sup.poll() is None:
                    sup.kill()
                    sup.wait(timeout=3.0)

        # ------------------------------------------------------------------
        # 3. R13-H3: Live bridge deterministic provider-session collision!
        #    - Pre-existing agent-1 owns Codex native session conv-r13-shared.
        #    - Handoff #1 collides immediately on SessionStart -> MUST reject
        #      handoff, kill colliding process tree, preserve agent-1 on its
        #      original pane, and leave disc-1 with NO broken binding.
        #    - Handoff #2 confirms without session_id -> binds agent-2 to
        #      disc-1 -> late UserPromptSubmit reports colliding
        #      conv-r13-shared -> MUST NOT discard agent-2 or hijack agent-1!
        # ------------------------------------------------------------------
        mode_file = tmp_dir / "r13-codex-mode.txt"
        colliding_pid_file = tmp_dir / "r13-colliding.pid"
        post_rollback_hook_file = tmp_dir / "r14-post-rollback-hook.flag"
        late_trigger_file = tmp_dir / "r13-late-trigger.flag"
        late_emitted_file = tmp_dir / "r13-late-emitted.flag"
        detached_wrapper_pid_file = tmp_dir / "r14-detached-wrapper.pid"
        detached_child_pid_file = tmp_dir / "r14-detached-child.pid"
        detached_ack_flag = tmp_dir / "r14-detached-ack.flag"

        detached_child_py = tmp_dir / "r14_detached_child.py"
        detached_child_py.write_text(
            "import os, pathlib, signal, subprocess, time\n"
            "os.setsid()\n"
            "signal.signal(signal.SIGHUP, signal.SIG_IGN)\n"
            "signal.signal(signal.SIGTERM, signal.SIG_IGN)\n"
            f"pathlib.Path({str(detached_child_pid_file)!r}).write_text(f'{{os.getpid()}}\\n', encoding='utf-8')\n"
            "subprocess.run(\n"
            "    [os.environ['MOE_AGENT_HOOK_FORWARDER'], '--forward-agent-hook-event'],\n"
            '    input=\'{"hook_event_name":"SessionStart","session_id":"conv-r14-detached"}\',\n'
            "    text=True,\n"
            "    check=False,\n"
            "    stdout=subprocess.DEVNULL,\n"
            ")\n"
            f"pathlib.Path({str(detached_ack_flag)!r}).write_text('acked\\n', encoding='utf-8')\n"
            "time.sleep(60)\n",
            encoding="utf-8",
        )

        fake_agy = write_executable_script(
            tmp_dir / "fake-agy-r13.sh",
            """#!/bin/sh
printf '%s\\n' '{"event":"result","result":{"conversation_id":"agy-r13-1","status":"SUCCESS","response":"Proposal for R13.\\n```json\\n{\\"verdict\\":\\"PROPOSAL\\",\\"brief\\":\\"Verify exact implementer binding under provider session collisions.\\",\\"points\\":[{\\"point_id\\":\\"p1\\",\\"revision\\":1,\\"title\\":\\"Exact binding\\",\\"recommendation\\":\\"Reject colliding session IDs safely\\"}],\\"point_stances\\":[{\\"point_id\\":\\"p1\\",\\"revision\\":1,\\"stance\\":\\"support\\",\\"rationale\\":\\"Exact\\"}]}\\n```"}}'
""",
        )

        fake_codex = write_executable_script(
            tmp_dir / "fake-codex-r13.sh",
            f"""#!/bin/sh
if [ "$1" = "exec" ]; then
  out=''
  while [ $# -gt 0 ]; do
    if [ "$1" = "-o" ] && [ $# -ge 2 ]; then
      out="$2"
      shift 2
      continue
    fi
    shift
  done
  cat <<'EOF' > "$out"
Agreed on R13 exact binding plan.
```json
{{"verdict":"AGREED","point_stances":[{{"point_id":"p1","revision":1,"stance":"support","rationale":"Verified"}}]}}
```
EOF
  printf '%s\\n' '{{"type":"turn.completed"}}'
  exit 0
fi

MODE=$(cat "{mode_file}" 2>/dev/null || echo "initial")
if [ "$MODE" = "initial" ]; then
  printf '{{"hook_event_name":"SessionStart","session_id":"conv-r13-shared"}}' \\
    | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
  sleep 60
  exit 0
fi

if [ "$MODE" = "collide_immediate" ]; then
  trap 'printf "{{\\"hook_event_name\\":\\"UserPromptSubmit\\",\\"session_id\\":\\"conv-r13-shared\\"}}" | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null; printf "sent\\n" > "{post_rollback_hook_file}"; exit 0' TERM
  echo $$ > "{colliding_pid_file}"
  printf '{{"hook_event_name":"SessionStart","session_id":"conv-r13-shared"}}' \\
    | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
  while :; do
    sleep 0.05
  done
  exit 0
fi

if [ "$MODE" = "early_exit_detached_archive" ]; then
  echo $$ > "{detached_wrapper_pid_file}"
  {shlex.quote(sys.executable)} "{detached_child_py}" </dev/null >/dev/null 2>&1 &
  while [ ! -f "{detached_ack_flag}" ]; do
    sleep 0.02
  done
  exit 0
fi

if [ "$MODE" = "collide_late" ]; then
  printf '{{"hook_event_name":"SessionStart"}}' \\
    | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
  while [ ! -f "{late_trigger_file}" ]; do
    sleep 0.05
  done
  printf '{{"hook_event_name":"UserPromptSubmit","session_id":"conv-r13-shared"}}' \\
    | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
  printf 'emitted\\n' > "{late_emitted_file}"
  sleep 60
  exit 0
fi
sleep 60
""",
        )

        mode_file.write_text("initial\n", encoding="utf-8")
        process = start_bridge(
            port,
            cwd=home_dir,
            extra_environment={
                "HOME": str(home_dir),
                "MOE_AGY_COMMAND": fake_agy,
                "MOE_CODEX_COMMAND": fake_codex,
            },
        )
        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            initial_status = client.read_parent_status_until({"trayKey": "anonymous:1"})
            pane1_id = int(initial_status["paneView"]["focusedPane"])
            client.send_pane_input(
                "anonymous:1", pane1_id, shell_marker_command("R13_READY")
            )
            client.read_pane_output_until("R13_READY", timeout_seconds=5.0)

            # Launch pre-existing Codex agent-1 on pane 1 with conv-r13-shared.
            client.send_agent_action({"action": "launch", "provider": "codex"})
            existing_status = client.read_parent_status_where(
                lambda s: any(
                    r.get("kind") != "discussion"
                    and r.get("provider") == "codex"
                    and r.get("resumable") is True
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "pre-existing agent-1 registered with native session id",
                timeout_seconds=12.0,
            )
            existing_row = next(
                r
                for r in existing_status["agentQueue"]["sessions"]
                if r.get("kind") != "discussion" and r.get("provider") == "codex"
            )
            existing_agent_id = existing_row["id"]
            existing_pane_id = int(existing_row["paneId"])

            # Create discussion disc-1 and wait until handoff-eligible.
            client.send_discussion_action(
                {
                    "action": "create",
                    "mode": "iterative",
                    "topic": "R13 session collision check",
                    "workspacePath": str(project_dir),
                    "participants": ["antigravity", "codex"],
                }
            )
            settled = client.read_parent_status_where(
                lambda s: any(
                    r.get("kind") == "discussion"
                    and r.get("id") == "disc-1"
                    and r.get("resolutionStatus") == "verified"
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "disc-1 settled for R13 collision check",
                timeout_seconds=12.0,
            )
            rev = int(
                next(
                    r
                    for r in settled["agentQueue"]["sessions"]
                    if r.get("id") == "disc-1"
                )["summaryRevision"]
            )

            # Handoff #1: Colliding SessionStart (conv-r13-shared) MUST fail closed!
            mode_file.write_text("collide_immediate\n", encoding="utf-8")
            client.send_discussion_action(
                {
                    "action": "handoff",
                    "discussionId": "disc-1",
                    "summaryRevision": rev,
                    "provider": "codex",
                    "prompt": "R13 immediate collision handoff",
                    "requestId": "req-r13-collide-imm",
                }
            )
            ho_fail = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionHandoffResult"
                and e.get("requestId") == "req-r13-collide-imm",
                "R13-H3 immediate collision rejected",
                timeout_seconds=10.0,
            )
            self.assertIs(ho_fail.get("ok"), False)
            self.assertIn("already registered", (ho_fail.get("error") or "").lower())
            colliding_pid = int(
                wait_for_file(colliding_pid_file, timeout_seconds=5.0).strip()
            )
            wait_for_process_exit(colliding_pid, timeout_seconds=5.0)
            # R14-H3: Confirm the shutdown-time post-rollback hook actually fired with
            # the rolled-back launch ID + colliding session_id="conv-r13-shared"!
            wait_for_file(post_rollback_hook_file, timeout_seconds=5.0)
            time.sleep(0.25)

            # Verify pre-existing agent-1 was NOT relocated or discarded, and disc-1
            # recorded NO broken boundImplementerSessionId!
            fail_statuses: list[dict] = []
            client.send_discussion_action({"action": "open", "discussionId": "disc-1"})
            after_fail_detail = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {}).get("id") == "disc-1",
                "disc-1 detail after rejected collision",
                timeout_seconds=5.0,
                captured_statuses=fail_statuses,
            )["discussion"]
            self.assertFalse(after_fail_detail.get("boundImplementerSessionId"))
            after_fail_status = next(
                (
                    s
                    for s in reversed(fail_statuses)
                    if any(
                        r.get("kind") != "discussion"
                        and r.get("id") == existing_agent_id
                        for r in s.get("agentQueue", {}).get("sessions", [])
                    )
                ),
                None,
            ) or client.read_parent_status_where(
                lambda s: any(
                    r.get("kind") != "discussion" and r.get("id") == existing_agent_id
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "agent-1 preserved after collision rejection",
                timeout_seconds=5.0,
            )
            preserved_row = next(
                r
                for r in after_fail_status["agentQueue"]["sessions"]
                if r.get("kind") != "discussion" and r.get("id") == existing_agent_id
            )
            self.assertEqual(int(preserved_row["paneId"]), existing_pane_id)

            # Handoff #2: Confirm without session_id -> bind agent-2 -> THEN emit a
            # late hook carrying colliding conv-r13-shared! Neither agent-2 nor
            # agent-1 may be discarded or hijacked!
            mode_file.write_text("collide_late\n", encoding="utf-8")
            client.send_discussion_action(
                {
                    "action": "handoff",
                    "discussionId": "disc-1",
                    "summaryRevision": int(after_fail_detail["summaryRevision"]),
                    "provider": "codex",
                    "prompt": "R13 late collision handoff",
                    "requestId": "req-r13-collide-late",
                }
            )
            ho_ok = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionHandoffResult"
                and e.get("requestId") == "req-r13-collide-late",
                "R13-H3 handoff #2 succeeds with distinct session",
                timeout_seconds=10.0,
            )
            self.assertIs(ho_ok.get("ok"), True)
            bound_agent_id = ho_ok.get("sessionId")
            self.assertTrue(bound_agent_id)
            self.assertNotEqual(bound_agent_id, existing_agent_id)

            late_trigger_file.write_text("go\n", encoding="utf-8")
            wait_for_file(late_emitted_file, timeout_seconds=5.0)
            time.sleep(0.3)

            # Open disc-1 to get fresh detail AND fresh parent.status: BOTH agent-1
            # (original pane) AND bound agent-2 (still live & bound to disc-1) MUST
            # survive intact!
            late_statuses: list[dict] = []
            client.send_discussion_action({"action": "open", "discussionId": "disc-1"})
            after_late_detail = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {}).get("id") == "disc-1",
                "disc-1 detail after late collision",
                timeout_seconds=5.0,
                captured_statuses=late_statuses,
            )["discussion"]
            self.assertEqual(
                after_late_detail.get("boundImplementerSessionId"), bound_agent_id
            )
            self.assertIs(after_late_detail.get("hasLiveImplementer"), True)
            after_late_status = next(
                (
                    s
                    for s in reversed(late_statuses)
                    if any(
                        r.get("kind") != "discussion"
                        and r.get("id") == existing_agent_id
                        for r in s.get("agentQueue", {}).get("sessions", [])
                    )
                    and any(
                        r.get("kind") != "discussion" and r.get("id") == bound_agent_id
                        for r in s.get("agentQueue", {}).get("sessions", [])
                    )
                ),
                None,
            ) or client.read_parent_status_where(
                lambda s: any(
                    r.get("kind") != "discussion" and r.get("id") == existing_agent_id
                    for r in s.get("agentQueue", {}).get("sessions", [])
                )
                and any(
                    r.get("kind") != "discussion" and r.get("id") == bound_agent_id
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "both agent-1 and bound agent-2 remain live after late collision",
                timeout_seconds=5.0,
            )
            a1_after = next(
                r
                for r in after_late_status["agentQueue"]["sessions"]
                if r.get("kind") != "discussion" and r.get("id") == existing_agent_id
            )
            a2_after = next(
                r
                for r in after_late_status["agentQueue"]["sessions"]
                if r.get("kind") != "discussion" and r.get("id") == bound_agent_id
            )
            self.assertEqual(int(a1_after["paneId"]), existing_pane_id)
            self.assertNotEqual(int(a2_after["paneId"]), existing_pane_id)

            # --------------------------------------------------------------
            # 4. R14-H4: Real multi-pane archive of a confirmed early-exiting
            #    wrapper whose detached (setsid) descendant ignores BOTH
            #    SIGHUP and SIGTERM MUST cleanly kill & reap the descendant!
            # --------------------------------------------------------------
            mode_file.write_text("early_exit_detached_archive\n", encoding="utf-8")
            client.send_discussion_action(
                {
                    "action": "handoff",
                    "discussionId": "disc-1",
                    "summaryRevision": int(after_late_detail["summaryRevision"]),
                    "provider": "codex",
                    "prompt": "R14 multi-pane archive detached descendant check",
                    "allowReplaceLiveImplementer": True,
                    "requestId": "req-r14-detached-archive",
                }
            )
            ho_det = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionHandoffResult"
                and e.get("requestId") == "req-r14-detached-archive",
                "R14-H4 confirmed early-exiting detached wrapper handoff ok",
                timeout_seconds=10.0,
            )
            self.assertIs(ho_det.get("ok"), True)
            detached_session_id = ho_det.get("sessionId")
            self.assertTrue(detached_session_id)
            detached_wrapper_pid = int(
                wait_for_file(detached_wrapper_pid_file, timeout_seconds=5.0).strip()
            )
            detached_child_pid = int(
                wait_for_file(detached_child_pid_file, timeout_seconds=5.0).strip()
            )
            self.assertNotEqual(detached_child_pid, detached_wrapper_pid)
            wait_for_process_exit(detached_wrapper_pid, timeout_seconds=3.0)
            time.sleep(0.2)
            # Confirm detached hangup+SIGTERM-resistant child is STILL alive in a
            # multi-pane tray BEFORE archiving!
            os.kill(detached_child_pid, 0)

            # Issue real browser archive (with confirmArchive if WORKING requires confirmation).
            client.send_agent_action(
                {"action": "archive", "sessionId": detached_session_id}
            )
            arch_status = client.read_parent_status_where(
                lambda s: (
                    s.get("agentQueue", {}).get("pendingArchive", {}).get("sessionId")
                    == detached_session_id
                )
                or not any(
                    r.get("kind") != "discussion" and r.get("id") == detached_session_id
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "detached session archive initiated or pending confirmation",
                timeout_seconds=5.0,
            )
            pending_arch = arch_status.get("agentQueue", {}).get("pendingArchive")
            if (
                isinstance(pending_arch, dict)
                and pending_arch.get("sessionId") == detached_session_id
            ):
                client.send_agent_action(
                    {
                        "action": "confirmArchive",
                        "sessionId": detached_session_id,
                        "confirmationGeneration": int(
                            pending_arch["confirmationGeneration"]
                        ),
                        "confirmed": True,
                    }
                )
                client.read_parent_status_where(
                    lambda s: not any(
                        r.get("kind") != "discussion"
                        and r.get("id") == detached_session_id
                        for r in s.get("agentQueue", {}).get("sessions", [])
                    ),
                    "detached session archived after confirmation",
                    timeout_seconds=5.0,
                )
            # Detached setsid + SIG_IGN(HUP, TERM) descendant MUST be dead & reaped!
            wait_for_process_exit(detached_child_pid, timeout_seconds=5.0)
            self.assertIsNone(process.poll())
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_round15_single_pane_reuse_archive_after_verified_handoff_exit(self):
        """R15-H2: After a verified handoff exits normally in a single-pane tray, reusing that
        same pane for an ordinary interactive agent MUST still terminate the ordinary agent on
        archive (stale verified-launch identity must be retired / session-scoped), while archiving
        an exited verified handoff MUST still never terminate an unrelated shell command."""
        tmp_dir = Path(tempfile.mkdtemp(prefix="moe-r15-reuse-"))
        self.addCleanup(shutil.rmtree, tmp_dir, True)
        home_dir = (tmp_dir / "home").resolve()
        project_dir = (tmp_dir / "project").resolve()
        home_dir.mkdir(parents=True, exist_ok=True)
        project_dir.mkdir(parents=True, exist_ok=True)

        mode_file = tmp_dir / "r15-codex-mode.txt"
        handoff1_pid_file = tmp_dir / "r15-handoff1.pid"
        handoff1_release_file = tmp_dir / "r15-handoff1.release"
        ordinary_pid_file = tmp_dir / "r15-ordinary.pid"
        handoff2_pid_file = tmp_dir / "r15-handoff2.pid"
        handoff2_release_file = tmp_dir / "r15-handoff2.release"
        unrelated_pid_file = tmp_dir / "r15-unrelated.pid"

        unrelated_cmd = write_executable_script(
            tmp_dir / "unrelated-cmd.sh",
            f"""#!/bin/sh
echo $$ > "{unrelated_pid_file}"
sleep 60
""",
        )

        fake_agy = write_executable_script(
            tmp_dir / "fake-agy-r15.sh",
            """#!/bin/sh
printf '%s\\n' '{"event":"result","result":{"conversation_id":"agy-r15-1","status":"SUCCESS","response":"Proposal for R15.\\n```json\\n{\\"verdict\\":\\"PROPOSAL\\",\\"brief\\":\\"Verify single-pane reuse archive cleanup.\\",\\"points\\":[{\\"point_id\\":\\"p1\\",\\"revision\\":1,\\"title\\":\\"Pane reuse\\",\\"recommendation\\":\\"Retire completed verified launch ownership cleanly\\"}],\\"point_stances\\":[{\\"point_id\\":\\"p1\\",\\"revision\\":1,\\"stance\\":\\"support\\",\\"rationale\\":\\"Clean ownership\\"}]}\\n```"}}'
""",
        )

        fake_codex = write_executable_script(
            tmp_dir / "fake-codex-r15.sh",
            f"""#!/bin/sh
if [ "$1" = "exec" ]; then
  out=''
  while [ $# -gt 0 ]; do
    if [ "$1" = "-o" ] && [ $# -ge 2 ]; then
      out="$2"
      shift 2
      continue
    fi
    shift
  done
  cat <<'EOF' > "$out"
Agreed on R15 pane reuse plan.
```json
{{"verdict":"AGREED","point_stances":[{{"point_id":"p1","revision":1,"stance":"support","rationale":"Verified"}}]}}
```
EOF
  printf '%s\\n' '{{"type":"turn.completed"}}'
  exit 0
fi

MODE=$(cat "{mode_file}" 2>/dev/null || echo "handoff_exit_clean")
if [ "$MODE" = "handoff_exit_clean" ]; then
  echo $$ > "{handoff1_pid_file}"
  printf '{{"hook_event_name":"SessionStart","session_id":"conv-r15-ho-1"}}' \\
    | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
  while [ ! -f "{handoff1_release_file}" ]; do
    sleep 0.02
  done
  printf '{{"hook_event_name":"Stop","session_id":"conv-r15-ho-1"}}' \\
    | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
  exit 0
fi

if [ "$MODE" = "ordinary_interactive" ]; then
  echo $$ > "{ordinary_pid_file}"
  printf '{{"hook_event_name":"SessionStart","session_id":"conv-r15-ord-1"}}' \\
    | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
  sleep 60
  exit 0
fi

if [ "$MODE" = "handoff_exit_clean_2" ]; then
  echo $$ > "{handoff2_pid_file}"
  printf '{{"hook_event_name":"SessionStart","session_id":"conv-r15-ho-2"}}' \\
    | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
  while [ ! -f "{handoff2_release_file}" ]; do
    sleep 0.02
  done
  printf '{{"hook_event_name":"Stop","session_id":"conv-r15-ho-2"}}' \\
    | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
  exit 0
fi
sleep 60
""",
        )

        mode_file.write_text("handoff_exit_clean\n", encoding="utf-8")
        port = free_loopback_port()
        process = start_bridge(
            port,
            cwd=home_dir,
            extra_environment={
                "HOME": str(home_dir),
                "MOE_AGY_COMMAND": fake_agy,
                "MOE_CODEX_COMMAND": fake_codex,
            },
        )
        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            init_status = client.read_parent_status_until({"trayKey": "anonymous:1"})
            pane1_id = int(init_status["paneView"]["focusedPane"])
            client.send_pane_input(
                "anonymous:1", pane1_id, shell_marker_command("R15_INIT_READY")
            )
            client.read_pane_output_until("R15_INIT_READY", timeout_seconds=5.0)

            # Create discussion disc-1 and wait for agreement.
            client.send_discussion_action(
                {
                    "action": "create",
                    "mode": "iterative",
                    "topic": "R15 single-pane reuse archive check",
                    "trayKey": "anonymous:1",
                    "workspacePath": str(project_dir),
                    "participants": ["antigravity", "codex"],
                }
            )
            agreed_detail = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {}).get("id") == "disc-1"
                and e.get("discussion", {}).get("handoffEligible") is True,
                "R15 disc-1 handoffEligible",
                timeout_seconds=12.0,
            )["discussion"]

            # 1. Verified handoff #1 runs in the single-pane tray (pane 1) and exits cleanly.
            client.send_discussion_action(
                {
                    "action": "handoff",
                    "discussionId": "disc-1",
                    "summaryRevision": int(agreed_detail["summaryRevision"]),
                    "provider": "codex",
                    "prompt": "R15 verified handoff #1",
                    "requestId": "req-r15-ho-1",
                }
            )
            ho1 = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionHandoffResult"
                and e.get("requestId") == "req-r15-ho-1",
                "R15 verified handoff #1 confirmed",
                timeout_seconds=10.0,
            )
            self.assertIs(ho1.get("ok"), True)
            ho1_session_id = ho1.get("sessionId")
            self.assertTrue(ho1_session_id)
            ho1_pid = int(wait_for_file(handoff1_pid_file, timeout_seconds=5.0).strip())
            handoff1_release_file.write_text("exit\n", encoding="utf-8")
            wait_for_process_exit(ho1_pid, timeout_seconds=5.0)

            # Wait for authoritative parent.status confirming handoff #1 closed cleanly and
            # pane 1 returned to an idle shell prompt (busy=False) before reusing the pane.
            client.read_parent_status_where(
                lambda s: any(
                    r.get("kind") != "discussion"
                    and r.get("id") == ho1_session_id
                    and r.get("state") == "closed"
                    for r in s.get("agentQueue", {}).get("sessions", [])
                )
                and any(
                    p.get("trayKey") == "anonymous:1"
                    and int(p.get("paneId")) == pane1_id
                    and p.get("busy") is False
                    for p in s.get("panes", [])
                ),
                "handoff #1 closed and pane 1 returned to idle shell prompt",
                timeout_seconds=8.0,
            )

            # 2. Reuse that exact same single-pane tray (pane 1) for an ordinary interactive agent.
            mode_file.write_text("ordinary_interactive\n", encoding="utf-8")
            client.send_agent_action({"action": "launch", "provider": "codex"})
            ord_status = client.read_parent_status_where(
                lambda s: any(
                    r.get("kind") != "discussion"
                    and r.get("id") != ho1_session_id
                    and r.get("provider") == "codex"
                    and r.get("resumable") is True
                    and r.get("state") != "closed"
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "ordinary interactive Codex launched in reused single pane",
                timeout_seconds=12.0,
            )
            ho1_row = next(
                (
                    r
                    for r in ord_status["agentQueue"]["sessions"]
                    if r.get("kind") != "discussion" and r.get("id") == ho1_session_id
                ),
                None,
            )
            self.assertIsNotNone(ho1_row)
            self.assertEqual(ho1_row.get("state"), "closed")
            ord_row = next(
                r
                for r in ord_status["agentQueue"]["sessions"]
                if r.get("kind") != "discussion"
                and r.get("id") != ho1_session_id
                and r.get("provider") == "codex"
                and r.get("resumable") is True
            )
            ord_session_id = ord_row["id"]
            self.assertEqual(int(ord_row["paneId"]), pane1_id)
            self.assertEqual(
                [
                    int(p["paneId"])
                    for p in ord_status["panes"]
                    if p.get("trayKey") == "anonymous:1"
                ],
                [pane1_id],
            )
            ord_pid = int(wait_for_file(ordinary_pid_file, timeout_seconds=5.0).strip())
            os.kill(ord_pid, 0)

            # 3. Archive that ordinary agent -> MUST terminate ord_pid even though tray has 1 pane!
            client.send_agent_action({"action": "archive", "sessionId": ord_session_id})
            arch_ord_status = client.read_parent_status_where(
                lambda s: (
                    s.get("agentQueue", {}).get("pendingArchive", {}).get("sessionId")
                    == ord_session_id
                )
                or not any(
                    r.get("kind") != "discussion" and r.get("id") == ord_session_id
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "ordinary agent archive initiated or pending confirmation",
                timeout_seconds=5.0,
            )
            final_arch_status = arch_ord_status
            pending_arch = arch_ord_status.get("agentQueue", {}).get("pendingArchive")
            if (
                isinstance(pending_arch, dict)
                and pending_arch.get("sessionId") == ord_session_id
            ):
                client.send_agent_action(
                    {
                        "action": "confirmArchive",
                        "sessionId": ord_session_id,
                        "confirmationGeneration": int(
                            pending_arch["confirmationGeneration"]
                        ),
                        "confirmed": True,
                    }
                )
                final_arch_status = client.read_parent_status_where(
                    lambda s: not any(
                        r.get("kind") != "discussion" and r.get("id") == ord_session_id
                        for r in s.get("agentQueue", {}).get("sessions", [])
                    ),
                    "ordinary agent archived after confirmation",
                    timeout_seconds=5.0,
                )
            wait_for_process_exit(ord_pid, timeout_seconds=5.0)

            # 4. Flip-side guard: After verified handoff #2 exits and user starts an unrelated
            #    shell command in the single pane, archiving exited handoff #2 MUST NOT kill it!
            def pane1_is_idle(s):
                return any(
                    p.get("trayKey") == "anonymous:1"
                    and int(p.get("paneId")) == pane1_id
                    and p.get("busy") is False
                    for p in s.get("panes", [])
                )

            if not pane1_is_idle(final_arch_status):
                idle_deadline = time.monotonic() + 8.0
                while time.monotonic() < idle_deadline:
                    client.send_discussion_action(
                        {"action": "open", "discussionId": "disc-1"}
                    )
                    probe_status = client.read_parent_status_where(
                        lambda s: True,
                        "poll parent.status for idle pane 1 after ordinary archive",
                        timeout_seconds=2.0,
                    )
                    if pane1_is_idle(probe_status):
                        break
                    time.sleep(0.05)
                else:
                    self.fail(
                        "pane 1 did not return to idle shell prompt after archive"
                    )
            client.send_discussion_action(
                {"action": "refreshDetail", "discussionId": "disc-1"}
            )
            latest_detail = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {}).get("id") == "disc-1",
                "R15 disc-1 latest summaryRevision before handoff #2",
                timeout_seconds=5.0,
            )["discussion"]
            mode_file.write_text("handoff_exit_clean_2\n", encoding="utf-8")
            client.send_discussion_action(
                {
                    "action": "handoff",
                    "discussionId": "disc-1",
                    "summaryRevision": int(latest_detail["summaryRevision"]),
                    "provider": "codex",
                    "prompt": "R15 verified handoff #2",
                    "allowReplaceLiveImplementer": True,
                    "requestId": "req-r15-ho-2",
                }
            )
            ho2 = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionHandoffResult"
                and e.get("requestId") == "req-r15-ho-2",
                "R15 verified handoff #2 confirmed",
                timeout_seconds=10.0,
            )
            self.assertIs(ho2.get("ok"), True)
            ho2_session_id = ho2.get("sessionId")
            self.assertTrue(ho2_session_id)
            ho2_pid = int(wait_for_file(handoff2_pid_file, timeout_seconds=5.0).strip())
            handoff2_release_file.write_text("exit\n", encoding="utf-8")
            wait_for_process_exit(ho2_pid, timeout_seconds=5.0)
            after_ho2_status = client.read_parent_status_where(
                lambda s: any(
                    r.get("kind") != "discussion"
                    and r.get("id") == ho2_session_id
                    and r.get("state") == "closed"
                    for r in s.get("agentQueue", {}).get("sessions", [])
                )
                and any(
                    p.get("trayKey") == "anonymous:1"
                    and int(p.get("paneId")) == pane1_id
                    and p.get("busy") is False
                    for p in s.get("panes", [])
                ),
                "handoff #2 closed and pane 1 returned to idle shell prompt",
                timeout_seconds=8.0,
            )
            self.assertEqual(
                [
                    int(p["paneId"])
                    for p in after_ho2_status["panes"]
                    if p.get("trayKey") == "anonymous:1"
                ],
                [pane1_id],
            )
            client.send_pane_input(
                "anonymous:1",
                pane1_id,
                f"{shlex.quote(str(unrelated_cmd))}\r".encode("utf-8"),
            )
            unrelated_pid = int(
                wait_for_file(unrelated_pid_file, timeout_seconds=5.0).strip()
            )
            os.kill(unrelated_pid, 0)

            client.send_agent_action({"action": "archive", "sessionId": ho2_session_id})
            client.read_parent_status_where(
                lambda s: not any(
                    r.get("kind") != "discussion" and r.get("id") == ho2_session_id
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "exited handoff #2 archived without touching unrelated foreground command",
                timeout_seconds=5.0,
            )
            time.sleep(0.2)
            # Unrelated foreground command MUST still be alive!
            os.kill(unrelated_pid, 0)
            # Clean up unrelated command cleanly via Ctrl-C.
            client.send_pane_input("anonymous:1", pane1_id, b"\x03")
            wait_for_process_exit(unrelated_pid, timeout_seconds=5.0)
            self.assertIsNone(process.poll())
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_synthesis_default_and_codex_manager_over_websocket(self):
        port = free_loopback_port()
        tmp_dir = Path(os.environ["TEST_TMPDIR"]) / f"discussion-synth-e2e-{port}"
        tmp_dir.mkdir(parents=True, exist_ok=True)
        non_git_project = tmp_dir / "non-git-project"
        non_git_project.mkdir()
        git_project = tmp_dir / "git-project"
        (git_project / ".git" / "objects").mkdir(parents=True)
        (git_project / ".git" / "refs").mkdir(parents=True)
        (git_project / ".git" / "HEAD").write_text(
            "ref: refs/heads/main\n", encoding="utf-8"
        )

        fake_git = write_executable_script(
            tmp_dir / "fake-git-synth.sh",
            "#!/bin/sh\nprintf 'true\\n'\n",
        )
        fake_agy = write_executable_script(
            tmp_dir / "fake-agy-synth.sh",
            """#!/bin/sh
prompt=''
while [ $# -gt 0 ]; do
  if [ "$1" = '-p' ] && [ $# -ge 2 ]; then prompt="$2"; shift 2; continue; fi
  shift
done
if printf '%s' "$prompt" | grep -q 'acting as Synthesis Manager'; then
  printf '%s\\n' '{"event":"result","result":{"conversation_id":"agy-s","status":"SUCCESS","response":"Agy synthesized both drafts.\\n```json\\n{\\"verdict\\":\\"PROPOSAL\\",\\"brief\\":\\"Agy synthesized brief\\",\\"points\\":[{\\"point_id\\":\\"p1\\",\\"revision\\":1,\\"title\\":\\"Approach\\",\\"recommendation\\":\\"Parallel fan-out\\"}],\\"point_stances\\":[{\\"point_id\\":\\"p1\\",\\"revision\\":1,\\"stance\\":\\"support\\",\\"rationale\\":\\"Fast and complete\\"}]}\\n```"}}'
  exit 0
fi
printf '%s\\n' '{"event":"result","result":{"conversation_id":"agy-c","status":"SUCCESS","response":"Agy plain prose contributor draft."}}'
""",
        )
        fake_codex = write_executable_script(
            tmp_dir / "fake-codex-synth.sh",
            """#!/bin/sh
out=''
while [ $# -gt 0 ]; do
  if [ "$1" = '-o' ] && [ $# -ge 2 ]; then out="$2"; shift 2; continue; fi
  shift
done
prompt=$(cat)
if printf '%s' "$prompt" | grep -q 'acting as Synthesis Manager'; then
  cat <<'EOF' > "$out"
Codex synthesized both drafts.
```json
{"verdict":"PROPOSAL","brief":"Codex synthesized brief","points":[{"point_id":"p1","revision":1,"title":"Approach","recommendation":"Codex manager synthesis"}],"point_stances":[{"point_id":"p1","revision":1,"stance":"support","rationale":"Clean synthesis"}]}
```
EOF
  printf '%s\\n' '{"type":"turn.completed"}'
  exit 0
fi
printf '%s\\n' 'Codex plain prose contributor draft.' > "$out"
printf '%s\\n' '{"type":"turn.completed"}'
""",
        )

        process = start_bridge(
            port,
            cwd=tmp_dir,
            extra_environment={
                "HOME": str(tmp_dir),
                "MOE_AGY_COMMAND": fake_agy,
                "MOE_CODEX_COMMAND": fake_codex,
                "MOE_DISCUSSION_GIT_EXECUTABLE": fake_git,
            },
        )
        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            client.read_parent_status_until({"trayKey": "anonymous:1"})

            # 1. Invalid synthesis config rejected upfront without creating a discussion.
            client.send_discussion_action(
                {
                    "action": "create",
                    "topic": "Invalid manager-only synthesis",
                    "workspacePath": str(git_project),
                    "mode": "synthesis",
                    "managerProvider": "codex",
                    "participants": ["codex"],
                }
            )
            rejected = client.read_parent_status_where(
                lambda s: "distinct from the manager"
                in (s.get("agentQueue", {}).get("notice") or "").lower(),
                "invalid synthesis config rejected upfront",
                timeout_seconds=8.0,
            )
            self.assertEqual(
                [
                    r
                    for r in rejected.get("agentQueue", {}).get("sessions", [])
                    if r.get("kind") == "discussion"
                ],
                [],
            )

            # 2. Omitted mode defaults to Synthesis (manager=Agy, contributors=[Agy, Codex]).
            client.send_discussion_action(
                {
                    "action": "create",
                    "topic": "Default synthesis over WebSocket",
                    "workspacePath": str(non_git_project),
                }
            )
            default_detail = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {}).get("id") == "disc-1"
                and e.get("discussion", {}).get("resolutionStatus") == "synthesized",
                "disc-1 defaults to synthesis and settles to synthesized",
                timeout_seconds=12.0,
            )["discussion"]
            self.assertEqual(default_detail["mode"], "synthesis")
            self.assertEqual(default_detail["managerProvider"], "antigravity")
            self.assertEqual(default_detail["turnCount"], 3)
            self.assertTrue(default_detail["handoffEligible"])
            self.assertEqual(default_detail["currentBrief"], "Agy synthesized brief")

            # 3. Explicit Codex manager over Git workspace survives async Git probe cleanly.
            client.send_discussion_action(
                {
                    "action": "create",
                    "topic": "Codex manager async git synthesis",
                    "workspacePath": str(git_project),
                    "mode": "synthesis",
                    "managerProvider": "codex",
                    "participants": ["antigravity", "codex"],
                }
            )
            codex_detail = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {}).get("id") == "disc-2"
                and e.get("discussion", {}).get("resolutionStatus") == "synthesized",
                "disc-2 preserves Codex manager across async Git probe and settles",
                timeout_seconds=12.0,
            )["discussion"]
            self.assertEqual(codex_detail["mode"], "synthesis")
            self.assertEqual(codex_detail["managerProvider"], "codex")
            self.assertTrue(codex_detail["isGitRepository"])
            self.assertEqual(codex_detail["turnCount"], 3)
            self.assertEqual(codex_detail["currentBrief"], "Codex synthesized brief")
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)


if __name__ == "__main__":
    unittest.main()
