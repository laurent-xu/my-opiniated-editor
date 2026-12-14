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
    start_bridge,
    stop_bridge,
    wait_for_health,
)
from websocket_client import shell_marker_command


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
  sleep 0.5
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

# Interactive handoff mode
{{
  printf 'PWD=%s\\n' "$(pwd)"
  printf 'ARGS=%s\\n' "$*"
  printf 'SPAWNED_BY=%s\\n' "$MOE_AGENT_SPAWNED_BY"
}} > "{handoff_log}"
printf '{{"session_id":"codex-handoff-1","hook_event_name":"Stop","prompt":"Implemented SQLite handoff"}}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
sleep 30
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
                    "topic": "Design external non-Git service",
                    "participants": ["antigravity", "codex"],
                }
            )

            # Verify parent PTY remains responsive while slow Turn 1 runs on the background worker.
            client.send_pane_input(
                "anonymous:1",
                1,
                shell_marker_command("__PTY_NONBLOCKING_OK__"),
            )
            client.read_pane_output_until("__PTY_NONBLOCKING_OK__", timeout_seconds=4.0)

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

            # 6. Reconnect sync + bounded on-demand transcript pagination.
            client2 = WebSocketClient(port)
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
                }
            )
            page1 = client2.read_ui_event_where(
                lambda e: e.get("event") == "discussionTranscriptPage"
                and e.get("discussionId") == "disc-1"
                and e.get("fromIndex", 0) == 0,
                "first transcript page",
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
                }
            )
            page2 = client2.read_ui_event_where(
                lambda e: e.get("event") == "discussionTranscriptPage"
                and e.get("discussionId") == "disc-1"
                and e.get("fromIndex") == 3,
                "second transcript page",
                timeout_seconds=8.0,
            )
            self.assertEqual(len(page2["turns"]), 3)
            self.assertFalse(page2.get("hasMore", False))

            # 7. Move pane 1 back to HOME before handoff to prove handoff uses frozen workspace!
            client.send_pane_input(
                "anonymous:1",
                1,
                f"cd '{home_dir}' && ".encode()
                + shell_marker_command("__HOME_CD_OK__"),
            )
            client.read_pane_output_until("__HOME_CD_OK__", timeout_seconds=8.0)

            custom_prompt = "CUSTOM HANDOFF PROMPT: implement SQLite store"
            client.send_discussion_action(
                {
                    "action": "handoff",
                    "discussionId": "disc-1",
                    "summaryRevision": summary_rev,
                    "provider": "codex",
                    "prompt": custom_prompt,
                }
            )
            handoff_text = wait_for_file(handoff_log, timeout_seconds=12.0)
            self.assertIn(f"PWD={external_project}", handoff_text)
            self.assertIn("CUSTOM HANDOFF PROMPT", handoff_text)

            # Discussion + bound implementer MUST be counted separately in agentQueue.counts!
            post_handoff = client.read_parent_status_where(
                lambda s: s.get("agentQueue", {}).get("counts", {}).get("agents") == 2
                and any(
                    r.get("kind") == "discussion"
                    and r.get("id") == "disc-1"
                    and bool(r.get("boundImplementerSessionId"))
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "discussion and bound implementer both present with separate counts",
                timeout_seconds=10.0,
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

            # Verify approvedHandoffPrompt is stored separately from unchanged currentBrief.
            client.send_discussion_action(
                {"action": "refreshDetail", "discussionId": "disc-1"}
            )
            detail_handoff = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {}).get("id") == "disc-1"
                and e.get("discussion", {}).get("boundImplementerSessionId") == impl_id,
                "discussionDetail reflects bound implementer and custom handoff prompt",
                timeout_seconds=8.0,
            )["discussion"]
            self.assertEqual(detail_handoff["approvedHandoffPrompt"], custom_prompt)
            self.assertEqual(
                detail_handoff["currentBrief"],
                "Final agreed SQLite service brief for external project.",
            )

            # 8. Unified P1/P2 priority across live agent and discussion + quickJump.
            client.send_agent_action({"action": "togglePriority", "sessionId": impl_id})
            client.send_discussion_action(
                {"action": "togglePriority", "discussionId": "disc-1"}
            )
            client.send_discussion_action(
                {"action": "movePriority", "discussionId": "disc-1", "direction": "up"}
            )
            reordered = client.read_parent_status_where(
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
            client.send_agent_action({"action": "quickJump"})
            client.read_parent_status_where(
                lambda s: any(
                    r.get("id") == impl_id and r.get("state") == "idle"
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "first quickJump acknowledges focused unread implementer",
                timeout_seconds=8.0,
            )
            client.send_agent_action({"action": "quickJump"})
            jumped = client.read_ui_event_where(
                lambda e: e.get("event") == "openDiscussion"
                and e.get("discussionId") == "disc-1",
                "second quickJump opens discussion target",
                timeout_seconds=8.0,
            )
            self.assertEqual(jumped["discussionId"], "disc-1")

            # 9. Archive and reopen restores discussion cleanly without native provider history.
            client.send_discussion_action(
                {"action": "archive", "discussionId": "disc-1"}
            )
            archived_status = client.read_parent_status_where(
                lambda s: s.get("agentQueue", {}).get("archivedDiscussionsCount") == 1
                and not any(
                    r.get("id") == "disc-1"
                    for r in s.get("agentQueue", {}).get("sessions", [])
                ),
                "discussion archived and removed from active queue",
                timeout_seconds=8.0,
            )
            self.assertEqual(archived_status["agentQueue"]["counts"]["agents"], 1)

            client.send_discussion_action(
                {"action": "reopen", "discussionId": "disc-1"}
            )
            client.read_parent_status_where(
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


if __name__ == "__main__":
    unittest.main()
