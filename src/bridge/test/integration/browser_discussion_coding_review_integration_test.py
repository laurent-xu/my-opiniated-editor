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
    free_loopback_port,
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
        time.sleep(0.03)
    raise AssertionError(f"timed out waiting for non-empty file {path}")


def wait_for_file_contains(
    path: Path, needle: str, timeout_seconds: float = 10.0
) -> str:
    deadline = time.monotonic() + timeout_seconds
    last_text = ""
    while time.monotonic() < deadline:
        if path.exists():
            last_text = path.read_text(encoding="utf-8")
            if needle in last_text:
                return last_text
        time.sleep(0.03)
    raise AssertionError(
        f"timed out waiting for {needle!r} in {path}; last contents={last_text!r}"
    )


def init_disposable_git_repo(repo_dir: Path) -> None:
    repo_dir.mkdir(parents=True, exist_ok=True)
    (repo_dir / "app.py").write_text(
        "def compute(x):\n    return x + 1\n", encoding="utf-8"
    )
    subprocess.run(
        ["git", "init", "-b", "main"],
        cwd=repo_dir,
        check=True,
        capture_output=True,
    )
    subprocess.run(
        ["git", "config", "user.email", "test@example.com"],
        cwd=repo_dir,
        check=True,
        capture_output=True,
    )
    subprocess.run(
        ["git", "config", "user.name", "MOE Test"],
        cwd=repo_dir,
        check=True,
        capture_output=True,
    )
    subprocess.run(
        ["git", "add", "app.py"],
        cwd=repo_dir,
        check=True,
        capture_output=True,
    )
    subprocess.run(
        ["git", "commit", "-m", "initial commit"],
        cwd=repo_dir,
        check=True,
        capture_output=True,
    )


def parse_env_file(env_path: Path) -> dict[str, str]:
    env: dict[str, str] = {}
    for line in env_path.read_text(encoding="utf-8").splitlines():
        if "=" in line:
            k, v = line.split("=", 1)
            env[k] = v
    return env


def run_review_reply_cli(
    impl_env: dict[str, str], args: list[str]
) -> subprocess.CompletedProcess[str]:
    env = dict(os.environ)
    env.update(impl_env)
    helper = impl_env["MOE_WORKSPACE_HELPER"]
    return subprocess.run(
        [helper, "--review-reply", *args],
        env=env,
        capture_output=True,
        text=True,
        timeout=10.0,
    )


def emit_stop_hook(impl_env: dict[str, str], provider_session_id: str) -> None:
    env = dict(os.environ)
    env.update(impl_env)
    payload = json.dumps(
        {
            "session_id": provider_session_id,
            "hook_event_name": "Stop",
            "prompt": "Implementer turn stopped",
        }
    )
    subprocess.run(
        [impl_env["MOE_AGENT_HOOK_FORWARDER"], "--forward-agent-hook-event"],
        input=payload,
        env=env,
        text=True,
        check=True,
        capture_output=True,
        timeout=10.0,
    )


class BrowserDiscussionCodingReviewIntegrationTest(unittest.TestCase):
    def _create_and_handoff_discussion(
        self,
        client: WebSocketClient,
        repo_dir: Path,
        impl_env_file: Path,
    ) -> tuple[str, dict[str, str]]:
        client.send_discussion_action(
            {
                "action": "create",
                "mode": "iterative",
                "topic": "Implement safe parser guard",
                "workspacePath": str(repo_dir),
                "participants": ["antigravity", "codex"],
            }
        )
        settled = client.read_ui_event_where(
            lambda e: e.get("event") == "discussionDetail"
            and e.get("discussion", {}).get("id") == "disc-1"
            and e.get("discussion", {}).get("resolutionStatus") == "verified"
            and e.get("discussion", {}).get("burstInProgress") is False,
            "disc-1 settled Verified before handoff",
            timeout_seconds=12.0,
        )["discussion"]
        self.assertTrue(settled.get("isGitRepository"))

        client.send_discussion_action(
            {
                "action": "handoff",
                "discussionId": "disc-1",
                "summaryRevision": int(settled["summaryRevision"]),
                "provider": "codex",
                "prompt": "Implement the parser guard in app.py",
                "requestId": "req-s3-handoff",
            }
        )
        handoff_res = client.read_ui_event_where(
            lambda e: e.get("event") == "discussionHandoffResult"
            and e.get("requestId") == "req-s3-handoff",
            "Slice 3 handoff confirmed",
            timeout_seconds=12.0,
        )
        self.assertIs(handoff_res.get("ok"), True, repr(handoff_res))
        session_id = str(handoff_res["sessionId"])
        wait_for_file(impl_env_file, timeout_seconds=10.0)
        impl_env = parse_env_file(impl_env_file)
        self.assertEqual(impl_env.get("MOE_AGENT_LAUNCH_ID"), session_id)
        self.assertTrue(impl_env.get("MOE_WORKSPACE_HELPER"))
        self.assertTrue(impl_env.get("MOE_WORKSPACE_SOCKET"))

        # Re-open discussion panel so subsequent updates stream discussionDetail.
        client.send_discussion_action({"action": "open", "discussionId": "disc-1"})
        opened = client.read_ui_event_where(
            lambda e: e.get("event") == "discussionDetail"
            and e.get("discussion", {}).get("id") == "disc-1"
            and e.get("discussion", {}).get("canReviewDiff") is True,
            "disc-1 reopened with canReviewDiff=true",
            timeout_seconds=8.0,
        )["discussion"]
        self.assertEqual(opened.get("boundImplementerSessionId"), session_id)
        return session_id, impl_env

    def test_coding_review_delivery_ipc_rebuttal_stale_and_incomplete_guards(self):
        port = free_loopback_port()
        tmp_dir = Path(os.environ["TEST_TMPDIR"]) / f"coding-review-s3-a-{port}"
        home_dir = tmp_dir / "fake-home"
        repo_dir = tmp_dir / "sample-repo"
        home_dir.mkdir(parents=True, exist_ok=True)
        init_disposable_git_repo(repo_dir)
        home_dir = home_dir.resolve()
        repo_dir = repo_dir.resolve()

        agy_mode_file = tmp_dir / "agy-mode.txt"
        agy_review_count_file = tmp_dir / "agy-review-count.txt"
        agy_prompt_log = tmp_dir / "agy-last-prompt.txt"
        agy_started_file = tmp_dir / "agy-started.txt"
        agy_release_file = tmp_dir / "agy-release.txt"
        impl_env_file = tmp_dir / "impl-env.txt"
        impl_stdin_log = tmp_dir / "impl-stdin.log"
        agy_mode_file.write_text("design\n", encoding="utf-8")

        fake_agy = write_executable_script(
            tmp_dir / "fake-agy.sh",
            f"""#!/bin/sh
prompt=""
while [ $# -gt 0 ]; do
  if [ "$1" = "-p" ] && [ $# -ge 2 ]; then
    prompt="$2"
    shift 2
    continue
  fi
  shift
done
printf '%s' "$prompt" > "{agy_prompt_log}"
mode=$(cat "{agy_mode_file}" 2>/dev/null || echo design)
if [ "$mode" = "design" ]; then
  printf '%s\\n' '{{"event":"result","result":{{"conversation_id":"agy-design","status":"SUCCESS","response":"Design proposal.\\n```json\\n{{\\"verdict\\":\\"PROPOSAL\\",\\"brief\\":\\"Add input guard to compute().\\",\\"points\\":[{{\\"point_id\\":\\"p1\\",\\"revision\\":1,\\"title\\":\\"Validate None\\",\\"recommendation\\":\\"Check None before arithmetic\\"}}],\\"point_stances\\":[{{\\"point_id\\":\\"p1\\",\\"revision\\":1,\\"stance\\":\\"support\\",\\"rationale\\":\\"Avoids TypeError\\"}}]}}\\n```"}}}}'
  exit 0
fi

rc=0
if [ -f "{agy_review_count_file}" ]; then
  rc=$(cat "{agy_review_count_file}")
fi
rc=$((rc + 1))
printf '%s' "$rc" > "{agy_review_count_file}"

if [ "$mode" = "review_hold_agreed" ]; then
  printf '%s\\n' "$$" > "{agy_started_file}"
  while [ ! -f "{agy_release_file}" ]; do
    sleep 0.02
  done
  printf '%s\\n' '{{"event":"result","result":{{"conversation_id":"agy-rev","status":"SUCCESS","response":"Looks clean.\\n```json\\n{{\\"verdict\\":\\"AGREED\\",\\"refs\\":[\\"app.py:1\\"]}}\\n```"}}}}'
elif [ "$mode" = "review_pushback" ]; then
  printf '%s\\n' '{{"event":"result","result":{{"conversation_id":"agy-rev","status":"SUCCESS","response":"Missing None check in compute().\\n```json\\n{{\\"verdict\\":\\"PUSHBACK\\",\\"disputed_decision\\":\\"None input handling\\",\\"evidence\\":\\"app.py:2 adds integer without None guard\\",\\"resolution_condition\\":\\"Guard None or prove caller invariant\\",\\"refs\\":[\\"app.py:2\\"],\\"points\\":[{{\\"point_id\\":\\"f1\\",\\"revision\\":1,\\"title\\":\\"Handle None input\\",\\"recommendation\\":\\"Raise ValueError when x is None\\"}}],\\"point_stances\\":[{{\\"point_id\\":\\"f1\\",\\"revision\\":1,\\"stance\\":\\"support\\",\\"rationale\\":\\"Prevents runtime TypeError\\"}}]}}\\n```"}}}}'
elif [ "$mode" = "review_accept_rebuttal" ]; then
  printf '%s\\n' '{{"event":"result","result":{{"conversation_id":"agy-rev","status":"SUCCESS","response":"Rebuttal verified; caller enforces non-None.\\n```json\\n{{\\"verdict\\":\\"AGREED\\",\\"refs\\":[\\"app.py:2\\"],\\"point_stances\\":[{{\\"point_id\\":\\"f1\\",\\"revision\\":1,\\"stance\\":\\"support\\",\\"rationale\\":\\"Accepted caller invariant\\"}}]}}\\n```"}}}}'
elif [ "$mode" = "review_verify_fix" ]; then
  printf '%s\\n' '{{"event":"result","result":{{"conversation_id":"agy-rev","status":"SUCCESS","response":"Fix verified on updated snapshot.\\n```json\\n{{\\"verdict\\":\\"AGREED\\",\\"refs\\":[\\"app.py:2\\"],\\"point_stances\\":[{{\\"point_id\\":\\"f1\\",\\"revision\\":1,\\"stance\\":\\"support\\",\\"rationale\\":\\"None guard added cleanly\\"}}]}}\\n```"}}}}'
else
  printf '%s\\n' '{{"event":"result","result":{{"conversation_id":"agy-rev","status":"SUCCESS","response":"Clean diff.\\n```json\\n{{\\"verdict\\":\\"AGREED\\",\\"refs\\":[\\"app.py:1\\"]}}\\n```"}}}}'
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
  cat <<'EOF' > "$out"
Codex agrees with the design brief.
```json
{{"verdict":"AGREED","point_stances":[{{"point_id":"p1","revision":1,"stance":"support","rationale":"Clean and simple"}}]}}
```
EOF
  printf '%s\\n' '{{"type":"turn.completed"}}'
  exit 0
fi

# Interactive live implementer mode: capture MOE IPC/hook env and log pasted stdin.
{{
  printf 'MOE_AGENT_LAUNCH_ID=%s\\n' "$MOE_AGENT_LAUNCH_ID"
  printf 'MOE_WORKSPACE_HELPER=%s\\n' "$MOE_WORKSPACE_HELPER"
  printf 'MOE_WORKSPACE_SOCKET=%s\\n' "$MOE_WORKSPACE_SOCKET"
  printf 'MOE_AGENT_HOOK_FORWARDER=%s\\n' "$MOE_AGENT_HOOK_FORWARDER"
  printf 'MOE_AGENT_EVENT_SOCKET=%s\\n' "$MOE_AGENT_EVENT_SOCKET"
  printf 'MOE_AGENT_PROVIDER=%s\\n' "$MOE_AGENT_PROVIDER"
  printf 'MOE_TRAY_KEY=%s\\n' "$MOE_TRAY_KEY"
  printf 'MOE_PANE_ID=%s\\n' "$MOE_PANE_ID"
}} > "{impl_env_file}"
printf '{{"session_id":"codex-s3-live-1","hook_event_name":"SessionStart"}}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
while IFS= read -r line; do
  printf '%s\\n' "$line" >> "{impl_stdin_log}"
done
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

            session_id, impl_env = self._create_and_handoff_discussion(
                client, repo_dir, impl_env_file
            )

            # 1. Implementer modifies app.py; test mid-review stale suppression!
            (repo_dir / "app.py").write_text(
                "def compute(x):\n    return x + 2\n", encoding="utf-8"
            )
            agy_mode_file.write_text("review_hold_agreed\n", encoding="utf-8")
            client.send_discussion_action(
                {"action": "reviewDiff", "discussionId": "disc-1"}
            )
            wait_for_file(agy_started_file, timeout_seconds=8.0)
            # Mutate file mid-review before reviewer returns AGREED!
            (repo_dir / "app.py").write_text(
                "def compute(x):\n    return x + 3\n", encoding="utf-8"
            )
            agy_release_file.write_text("go\n", encoding="utf-8")
            stale_mid = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {})
                .get("activeReviewCheckpoint", {})
                .get("status")
                == "stale",
                "mid-review edit suppresses AGREED -> stale",
                timeout_seconds=10.0,
            )["discussion"]["activeReviewCheckpoint"]
            self.assertFalse(stale_mid.get("canSendToImplementer", False))

            # 2. Fresh review returns PUSHBACK finding f1 -> mutate BEFORE send -> stale rejection!
            agy_mode_file.write_text("review_pushback\n", encoding="utf-8")
            client.send_discussion_action(
                {"action": "reviewDiff", "discussionId": "disc-1"}
            )
            ready_chk = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {})
                .get("activeReviewCheckpoint", {})
                .get("status")
                == "findingsReady",
                "review pass produces findingsReady",
                timeout_seconds=10.0,
            )["discussion"]["activeReviewCheckpoint"]
            self.assertTrue(ready_chk.get("canSendToImplementer"))
            self.assertEqual(ready_chk["findings"][0]["findingId"], "f1")

            # Mutate file right before deliberate Send to implementer -> MUST reject & mark stale!
            (repo_dir / "app.py").write_text(
                "def compute(x):\n    return x + 4\n", encoding="utf-8"
            )
            client.send_discussion_action(
                {
                    "action": "sendReviewFindings",
                    "discussionId": "disc-1",
                    "checkpointId": ready_chk["id"],
                    "passNumber": int(ready_chk["passNumber"]),
                }
            )
            stale_pre_send = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {}).get("activeReviewCheckpoint", {}).get("id")
                == ready_chk["id"]
                and e.get("discussion", {})
                .get("activeReviewCheckpoint", {})
                .get("status")
                == "stale",
                "pre-send edit rejects delivery -> stale",
                timeout_seconds=8.0,
            )["discussion"]["activeReviewCheckpoint"]
            self.assertFalse(stale_pre_send.get("canSendToImplementer", False))
            self.assertFalse(
                impl_stdin_log.exists(),
                "stale delivery must not paste anything into implementer pane",
            )

            # 3. Fresh review -> deliberate Send to implementer -> verify stamped pane delivery!
            client.send_discussion_action(
                {"action": "reviewDiff", "discussionId": "disc-1"}
            )
            fresh_chk = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {}).get("activeReviewCheckpoint", {}).get("id")
                != ready_chk["id"]
                and e.get("discussion", {})
                .get("activeReviewCheckpoint", {})
                .get("status")
                == "findingsReady",
                "fresh review checkpoint findingsReady",
                timeout_seconds=10.0,
            )["discussion"]["activeReviewCheckpoint"]
            chk_id = str(fresh_chk["id"])
            pass_num = int(fresh_chk["passNumber"])

            client.send_discussion_action(
                {
                    "action": "sendReviewFindings",
                    "discussionId": "disc-1",
                    "checkpointId": chk_id,
                    "passNumber": pass_num,
                }
            )
            client.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {}).get("activeReviewCheckpoint", {}).get("id")
                == chk_id
                and e.get("discussion", {})
                .get("activeReviewCheckpoint", {})
                .get("status")
                == "awaitingImplementer",
                "deliberate delivery transitions checkpoint to awaitingImplementer",
                timeout_seconds=8.0,
            )
            delivered_text = wait_for_file_contains(
                impl_stdin_log, "moe review-reply", timeout_seconds=8.0
            )
            self.assertIn(f"checkpoint={chk_id}", delivered_text)
            self.assertIn(f"pass={pass_num}", delivered_text)
            self.assertIn("f1@1", delivered_text)
            self.assertIn("moe review-reply", delivered_text)

            # 4. Real workspace IPC CLI validation: wrong session/pass rejected; rebuttal + dup ignored -> Verified!
            bad_sess = run_review_reply_cli(
                impl_env,
                [
                    "--session-id",
                    "agent-999",
                    "--checkpoint",
                    chk_id,
                    "--pass",
                    str(pass_num),
                    "--kind",
                    "rebuttal",
                    "--summary",
                    "wrong session",
                ],
            )
            self.assertNotEqual(bad_sess.returncode, 0)

            bad_pass = run_review_reply_cli(
                impl_env,
                [
                    "--checkpoint",
                    chk_id,
                    "--pass",
                    "99",
                    "--kind",
                    "rebuttal",
                    "--summary",
                    "wrong pass",
                ],
            )
            self.assertNotEqual(bad_pass.returncode, 0)

            count_before_rebuttal = int(
                agy_review_count_file.read_text(encoding="utf-8").strip()
            )
            agy_mode_file.write_text("review_accept_rebuttal\n", encoding="utf-8")
            good_rebuttal = run_review_reply_cli(
                impl_env,
                [
                    "--checkpoint",
                    chk_id,
                    "--pass",
                    str(pass_num),
                    "--kind",
                    "rebuttal",
                    "--summary",
                    "Caller enforces non-None invariant",
                    "--stance",
                    "f1@1:dissent:Caller validates before compute()",
                    "--test",
                    "python3 -m unittest",
                ],
            )
            self.assertEqual(
                good_rebuttal.returncode,
                0,
                f"stderr={good_rebuttal.stderr!r} stdout={good_rebuttal.stdout!r}",
            )
            self.assertIn("accepted", good_rebuttal.stdout)

            # Exact same-pass duplicate reply -> idempotent duplicate_ignored!
            dup_rebuttal = run_review_reply_cli(
                impl_env,
                [
                    "--checkpoint",
                    chk_id,
                    "--pass",
                    str(pass_num),
                    "--kind",
                    "rebuttal",
                    "--summary",
                    "Caller enforces non-None invariant",
                ],
            )
            self.assertEqual(dup_rebuttal.returncode, 0, dup_rebuttal.stderr)
            self.assertIn("duplicate_ignored", dup_rebuttal.stdout)

            verified_chk = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {}).get("activeReviewCheckpoint", {}).get("id")
                == chk_id
                and e.get("discussion", {})
                .get("activeReviewCheckpoint", {})
                .get("status")
                == "verified",
                "rebuttal accepted by reviewer -> Verified",
                timeout_seconds=10.0,
            )["discussion"]["activeReviewCheckpoint"]
            self.assertEqual(
                int(agy_review_count_file.read_text(encoding="utf-8").strip()),
                count_before_rebuttal + 1,
                "duplicate reply must never double-trigger reviewer",
            )
            self.assertEqual(verified_chk["implementerReplies"][0]["kind"], "rebuttal")
            self.assertEqual(verified_chk["implementerSessionId"], session_id)

            # 4b. Fix-and-reverify flow: PUSHBACK -> deliberate send -> edit + fixed -> Verified!
            agy_mode_file.write_text("review_pushback\n", encoding="utf-8")
            client.send_discussion_action(
                {"action": "reviewDiff", "discussionId": "disc-1"}
            )
            fix_chk = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {}).get("activeReviewCheckpoint", {}).get("id")
                != chk_id
                and e.get("discussion", {})
                .get("activeReviewCheckpoint", {})
                .get("status")
                == "findingsReady",
                "fix-and-reverify checkpoint findingsReady",
                timeout_seconds=10.0,
            )["discussion"]["activeReviewCheckpoint"]
            fix_chk_id = str(fix_chk["id"])
            client.send_discussion_action(
                {
                    "action": "sendReviewFindings",
                    "discussionId": "disc-1",
                    "checkpointId": fix_chk_id,
                    "passNumber": 1,
                }
            )
            client.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {}).get("activeReviewCheckpoint", {}).get("id")
                == fix_chk_id
                and e.get("discussion", {})
                .get("activeReviewCheckpoint", {})
                .get("status")
                == "awaitingImplementer",
                "fix-and-reverify awaitingImplementer",
                timeout_seconds=8.0,
            )
            wait_for_file_contains(
                impl_stdin_log, f"--checkpoint {fix_chk_id}", timeout_seconds=8.0
            )
            (repo_dir / "app.py").write_text(
                "def compute(x):\n    if x is None:\n        raise ValueError('x')\n    return x + 4\n",
                encoding="utf-8",
            )
            agy_mode_file.write_text("review_verify_fix\n", encoding="utf-8")
            fix_reply = run_review_reply_cli(
                impl_env,
                [
                    "--checkpoint",
                    fix_chk_id,
                    "--pass",
                    "1",
                    "--kind",
                    "fixed",
                    "--summary",
                    "Added None check raising ValueError",
                    "--stance",
                    "f1@1:support:Added None guard",
                    "--test",
                    "python3 -m unittest",
                ],
            )
            self.assertEqual(fix_reply.returncode, 0, fix_reply.stderr)
            self.assertIn("accepted", fix_reply.stdout)
            fix_verified = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {}).get("activeReviewCheckpoint", {}).get("id")
                == fix_chk_id
                and e.get("discussion", {})
                .get("activeReviewCheckpoint", {})
                .get("status")
                == "verified",
                "fixed reply with changed snapshot re-reviewed -> Verified",
                timeout_seconds=10.0,
            )["discussion"]["activeReviewCheckpoint"]
            self.assertEqual(fix_verified["passNumber"], 2)
            self.assertEqual(fix_verified["findings"][0]["consensus"], "agreed")

            # 5. Incomplete snapshot guard: untracked .env secret must be skipped & block Verified!
            (repo_dir / ".env").write_text(
                "SECRET_TOKEN=super-secret-value\n", encoding="utf-8"
            )
            agy_mode_file.write_text("review_agreed\n", encoding="utf-8")
            client.send_discussion_action(
                {"action": "reviewDiff", "discussionId": "disc-1"}
            )
            inc_chk = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {}).get("activeReviewCheckpoint", {}).get("id")
                != fix_chk_id
                and e.get("discussion", {})
                .get("activeReviewCheckpoint", {})
                .get("status")
                != "reviewing",
                "incomplete snapshot review settles without Verified",
                timeout_seconds=10.0,
            )["discussion"]["activeReviewCheckpoint"]
            self.assertTrue(inc_chk.get("snapshotIncomplete"))
            self.assertNotEqual(inc_chk.get("status"), "verified")
            self.assertTrue(
                any(".env" in r for r in inc_chk.get("incompleteReasons", [])),
                repr(inc_chk.get("incompleteReasons")),
            )
            self.assertNotIn(
                "super-secret-value",
                agy_prompt_log.read_text(encoding="utf-8"),
                "sensitive untracked file contents must never be sent to reviewer",
            )
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_coding_review_stop_hook_fallback_and_turn6_pending_verification(self):
        port = free_loopback_port()
        tmp_dir = Path(os.environ["TEST_TMPDIR"]) / f"coding-review-s3-b-{port}"
        home_dir = tmp_dir / "fake-home"
        repo_dir = tmp_dir / "sample-repo"
        home_dir.mkdir(parents=True, exist_ok=True)
        init_disposable_git_repo(repo_dir)
        home_dir = home_dir.resolve()
        repo_dir = repo_dir.resolve()

        agy_mode_file = tmp_dir / "agy-mode.txt"
        agy_review_count_file = tmp_dir / "agy-review-count.txt"
        impl_env_file = tmp_dir / "impl-env.txt"
        impl_stdin_log = tmp_dir / "impl-stdin.log"
        agy_mode_file.write_text("design\n", encoding="utf-8")

        fake_agy = write_executable_script(
            tmp_dir / "fake-agy.sh",
            f"""#!/bin/sh
mode=$(cat "{agy_mode_file}" 2>/dev/null || echo design)
if [ "$mode" = "design" ]; then
  printf '%s\\n' '{{"event":"result","result":{{"conversation_id":"agy-design","status":"SUCCESS","response":"Design proposal.\\n```json\\n{{\\"verdict\\":\\"PROPOSAL\\",\\"brief\\":\\"Implement helper.\\",\\"points\\":[{{\\"point_id\\":\\"p1\\",\\"revision\\":1,\\"title\\":\\"Helper\\",\\"recommendation\\":\\"Keep simple\\"}}],\\"point_stances\\":[{{\\"point_id\\":\\"p1\\",\\"revision\\":1,\\"stance\\":\\"support\\",\\"rationale\\":\\"Simple\\"}}]}}\\n```"}}}}'
  exit 0
fi

rc=0
if [ -f "{agy_review_count_file}" ]; then
  rc=$(cat "{agy_review_count_file}")
fi
rc=$((rc + 1))
printf '%s' "$rc" > "{agy_review_count_file}"

# Each review pass produces a distinct finding revision so diminishing-returns never early-stops
# before Turn 6!
printf '%s\\n' '{{"event":"result","result":{{"conversation_id":"agy-rev","status":"SUCCESS","response":"Review pass '"$rc"' pushback.\\n```json\\n{{\\"verdict\\":\\"PUSHBACK\\",\\"disputed_decision\\":\\"Issue '"$rc"'\\",\\"evidence\\":\\"app.py:1 pass '"$rc"'\\",\\"resolution_condition\\":\\"Address finding f'"$rc"'\\",\\"refs\\":[\\"app.py:1\\"],\\"points\\":[{{\\"point_id\\":\\"f'"$rc"'\\",\\"revision\\":1,\\"title\\":\\"Fix issue '"$rc"'\\",\\"recommendation\\":\\"Update app.py for pass '"$rc"'\\"}}],\\"point_stances\\":[{{\\"point_id\\":\\"f'"$rc"'\\",\\"revision\\":1,\\"stance\\":\\"support\\",\\"rationale\\":\\"Needs change '"$rc"'\\"}}]}}\\n```"}}}}'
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
  cat <<'EOF' > "$out"
Codex agrees.
```json
{{"verdict":"AGREED","point_stances":[{{"point_id":"p1","revision":1,"stance":"support","rationale":"Agreed"}}]}}
```
EOF
  printf '%s\\n' '{{"type":"turn.completed"}}'
  exit 0
fi

{{
  printf 'MOE_AGENT_LAUNCH_ID=%s\\n' "$MOE_AGENT_LAUNCH_ID"
  printf 'MOE_WORKSPACE_HELPER=%s\\n' "$MOE_WORKSPACE_HELPER"
  printf 'MOE_WORKSPACE_SOCKET=%s\\n' "$MOE_WORKSPACE_SOCKET"
  printf 'MOE_AGENT_HOOK_FORWARDER=%s\\n' "$MOE_AGENT_HOOK_FORWARDER"
  printf 'MOE_AGENT_EVENT_SOCKET=%s\\n' "$MOE_AGENT_EVENT_SOCKET"
  printf 'MOE_AGENT_PROVIDER=%s\\n' "$MOE_AGENT_PROVIDER"
  printf 'MOE_TRAY_KEY=%s\\n' "$MOE_TRAY_KEY"
  printf 'MOE_PANE_ID=%s\\n' "$MOE_PANE_ID"
}} > "{impl_env_file}"
printf '{{"session_id":"codex-s3-live-2","hook_event_name":"SessionStart"}}' | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
while IFS= read -r line; do
  printf '%s\\n' "$line" >> "{impl_stdin_log}"
done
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

            _session_id, impl_env = self._create_and_handoff_discussion(
                client, repo_dir, impl_env_file
            )

            # 1. Edit app.py, review -> findingsReady, send to implementer -> awaitingImplementer.
            (repo_dir / "app.py").write_text(
                "def compute(x):\n    return x + 10\n", encoding="utf-8"
            )
            agy_mode_file.write_text("review\n", encoding="utf-8")
            client.send_discussion_action(
                {"action": "reviewDiff", "discussionId": "disc-1"}
            )
            chk1 = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {})
                .get("activeReviewCheckpoint", {})
                .get("status")
                == "findingsReady",
                "Stop-hook test pass 1 findingsReady",
                timeout_seconds=10.0,
            )["discussion"]["activeReviewCheckpoint"]
            client.send_discussion_action(
                {
                    "action": "sendReviewFindings",
                    "discussionId": "disc-1",
                    "checkpointId": chk1["id"],
                    "passNumber": int(chk1["passNumber"]),
                }
            )
            client.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {})
                .get("activeReviewCheckpoint", {})
                .get("status")
                == "awaitingImplementer",
                "Stop-hook test awaitingImplementer",
                timeout_seconds=8.0,
            )
            wait_for_file_contains(
                impl_stdin_log,
                f"--checkpoint {chk1['id']} --pass {int(chk1['passNumber'])}",
                timeout_seconds=8.0,
            )
            count_before_stop = int(
                agy_review_count_file.read_text(encoding="utf-8").strip()
            )

            # 2. Emit Stop hook with UNCHANGED diff -> clear notice, no auto-launch!
            emit_stop_hook(impl_env, "codex-s3-live-2")
            unchanged_chk = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and "Implementer finished without diff change or structured reply"
                in str(
                    e.get("discussion", {})
                    .get("activeReviewCheckpoint", {})
                    .get("statusNotice", "")
                ),
                "Stop hook with unchanged diff sets exact fallback notice",
                timeout_seconds=8.0,
            )["discussion"]["activeReviewCheckpoint"]
            self.assertEqual(unchanged_chk["status"], "awaitingImplementer")
            self.assertEqual(
                int(agy_review_count_file.read_text(encoding="utf-8").strip()),
                count_before_stop,
            )

            # 3. Edit app.py and emit Stop hook -> readyForManualRecheck WITHOUT auto-launch!
            (repo_dir / "app.py").write_text(
                "def compute(x):\n    return x + 11\n", encoding="utf-8"
            )
            emit_stop_hook(impl_env, "codex-s3-live-2")
            recheck_chk = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {})
                .get("activeReviewCheckpoint", {})
                .get("status")
                == "readyForManualRecheck",
                "Stop hook with changed diff -> readyForManualRecheck",
                timeout_seconds=8.0,
            )["discussion"]["activeReviewCheckpoint"]
            self.assertEqual(recheck_chk["id"], chk1["id"])
            time.sleep(0.25)
            self.assertEqual(
                int(agy_review_count_file.read_text(encoding="utf-8").strip()),
                count_before_stop,
                "Stop hook must NOT auto-launch reviewer",
            )

            # 4. 6-turn ceiling: Turn 6 `fixed` MUST settle in Pending verification (never Verified)!
            client.send_discussion_action(
                {"action": "reviewDiff", "discussionId": "disc-1"}
            )
            c = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {}).get("activeReviewCheckpoint", {}).get("id")
                != chk1["id"]
                and e.get("discussion", {})
                .get("activeReviewCheckpoint", {})
                .get("status")
                == "findingsReady",
                "6-turn checkpoint pass 1 findingsReady (turn 1)",
                timeout_seconds=10.0,
            )["discussion"]["activeReviewCheckpoint"]
            budget_chk_id = str(c["id"])

            # Pass 1 -> send -> rebuttal (turn 2) -> Pass 2 reviewer (turn 3)
            client.send_discussion_action(
                {
                    "action": "sendReviewFindings",
                    "discussionId": "disc-1",
                    "checkpointId": budget_chk_id,
                    "passNumber": 1,
                }
            )
            client.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {})
                .get("activeReviewCheckpoint", {})
                .get("status")
                == "awaitingImplementer",
                "pass 1 awaitingImplementer",
                timeout_seconds=8.0,
            )
            wait_for_file_contains(
                impl_stdin_log,
                f"--checkpoint {budget_chk_id} --pass 1",
                timeout_seconds=8.0,
            )
            r1 = run_review_reply_cli(
                impl_env,
                [
                    "--checkpoint",
                    budget_chk_id,
                    "--pass",
                    "1",
                    "--kind",
                    "rebuttal",
                    "--summary",
                    "Rebuttal on pass 1",
                ],
            )
            self.assertEqual(r1.returncode, 0, r1.stderr)
            client.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {})
                .get("activeReviewCheckpoint", {})
                .get("passNumber")
                == 2
                and e.get("discussion", {})
                .get("activeReviewCheckpoint", {})
                .get("status")
                == "findingsReady",
                "pass 2 findingsReady (turn 3)",
                timeout_seconds=10.0,
            )

            # Pass 2 -> send -> edit + fixed (turn 4) -> Pass 3 reviewer (turn 5)
            client.send_discussion_action(
                {
                    "action": "sendReviewFindings",
                    "discussionId": "disc-1",
                    "checkpointId": budget_chk_id,
                    "passNumber": 2,
                }
            )
            client.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {})
                .get("activeReviewCheckpoint", {})
                .get("passNumber")
                == 2
                and e.get("discussion", {})
                .get("activeReviewCheckpoint", {})
                .get("status")
                == "awaitingImplementer",
                "pass 2 awaitingImplementer",
                timeout_seconds=8.0,
            )
            wait_for_file_contains(
                impl_stdin_log,
                f"--checkpoint {budget_chk_id} --pass 2",
                timeout_seconds=8.0,
            )
            (repo_dir / "app.py").write_text(
                "def compute(x):\n    return x + 12\n", encoding="utf-8"
            )
            r2 = run_review_reply_cli(
                impl_env,
                [
                    "--checkpoint",
                    budget_chk_id,
                    "--pass",
                    "2",
                    "--kind",
                    "fixed",
                    "--summary",
                    "Fixed pass 2 issue",
                ],
            )
            self.assertEqual(r2.returncode, 0, r2.stderr)
            client.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {})
                .get("activeReviewCheckpoint", {})
                .get("passNumber")
                == 3
                and e.get("discussion", {})
                .get("activeReviewCheckpoint", {})
                .get("status")
                == "findingsReady",
                "pass 3 findingsReady (turn 5)",
                timeout_seconds=10.0,
            )

            # Pass 3 -> send -> edit + fixed on Turn 6 -> Pending verification (never Verified)!
            client.send_discussion_action(
                {
                    "action": "sendReviewFindings",
                    "discussionId": "disc-1",
                    "checkpointId": budget_chk_id,
                    "passNumber": 3,
                }
            )
            client.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {})
                .get("activeReviewCheckpoint", {})
                .get("passNumber")
                == 3
                and e.get("discussion", {})
                .get("activeReviewCheckpoint", {})
                .get("status")
                == "awaitingImplementer",
                "pass 3 awaitingImplementer",
                timeout_seconds=8.0,
            )
            wait_for_file_contains(
                impl_stdin_log,
                f"--checkpoint {budget_chk_id} --pass 3",
                timeout_seconds=8.0,
            )
            count_before_turn6 = int(
                agy_review_count_file.read_text(encoding="utf-8").strip()
            )
            (repo_dir / "app.py").write_text(
                "def compute(x):\n    return x + 13\n", encoding="utf-8"
            )
            r3 = run_review_reply_cli(
                impl_env,
                [
                    "--checkpoint",
                    budget_chk_id,
                    "--pass",
                    "3",
                    "--kind",
                    "fixed",
                    "--summary",
                    "Fixed pass 3 issue at turn 6",
                ],
            )
            self.assertEqual(r3.returncode, 0, r3.stderr)
            turn6_chk = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {}).get("activeReviewCheckpoint", {}).get("id")
                == budget_chk_id
                and e.get("discussion", {})
                .get("activeReviewCheckpoint", {})
                .get("status")
                == "pendingVerification",
                "Turn-6 fixed settles in pendingVerification (never Verified)",
                timeout_seconds=8.0,
            )["discussion"]["activeReviewCheckpoint"]
            self.assertEqual(int(turn6_chk.get("burstTurnsCompleted", 0)), 6)
            time.sleep(0.25)
            self.assertEqual(
                int(agy_review_count_file.read_text(encoding="utf-8").strip()),
                count_before_turn6,
                "Turn-6 ceiling must NOT auto-run Turn 7",
            )
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_autopilot_zero_click_handoff_review_delivery_and_contention_gate(self):
        port = free_loopback_port()
        tmp_dir = Path(os.environ["TEST_TMPDIR"]) / f"coding-review-autopilot-{port}"
        home_dir = tmp_dir / "fake-home"
        repo_dir = tmp_dir / "sample-repo"
        home_dir.mkdir(parents=True, exist_ok=True)
        init_disposable_git_repo(repo_dir)
        home_dir = home_dir.resolve()
        repo_dir = repo_dir.resolve()

        codex_synth_mode_file = tmp_dir / "codex-synth-mode.txt"
        agy_review_mode_file = tmp_dir / "agy-review-mode.txt"
        agy_review_count_file = tmp_dir / "agy-review-count.txt"
        impl_launch_count_file = tmp_dir / "impl-launch-count.txt"
        impl_env_file = tmp_dir / "impl-env.txt"
        impl_stdin_log = tmp_dir / "impl-stdin.log"
        codex_synth_mode_file.write_text("clean\n", encoding="utf-8")
        agy_review_mode_file.write_text("pushback\n", encoding="utf-8")

        fake_agy = write_executable_script(
            tmp_dir / "fake-agy.sh",
            f"""#!/bin/sh
prompt=""
while [ $# -gt 0 ]; do
  if [ "$1" = "-p" ] && [ $# -ge 2 ]; then
    prompt="$2"
    shift 2
    continue
  fi
  shift
done
case "$prompt" in
  *"Independent Contributor"*)
    printf '%s\\n' '{{"event":"result","result":{{"conversation_id":"agy-contrib","status":"SUCCESS","response":"Agy draft: validate x is not None in compute()."}}}}'
    exit 0
    ;;
esac
rc=0
if [ -f "{agy_review_count_file}" ]; then
  rc=$(cat "{agy_review_count_file}")
fi
rc=$((rc + 1))
printf '%s' "$rc" > "{agy_review_count_file}"
mode=$(cat "{agy_review_mode_file}" 2>/dev/null || echo agreed)
if [ "$mode" = "pushback" ]; then
  printf '%s\\n' '{{"event":"result","result":{{"conversation_id":"agy-rev","status":"SUCCESS","response":"Missing None check.\\n```json\\n{{\\"verdict\\":\\"PUSHBACK\\",\\"disputed_decision\\":\\"None guard\\",\\"evidence\\":\\"app.py:2\\",\\"resolution_condition\\":\\"Raise ValueError on None\\",\\"refs\\":[\\"app.py:2\\"],\\"points\\":[{{\\"point_id\\":\\"f1\\",\\"revision\\":1,\\"title\\":\\"Handle None\\",\\"recommendation\\":\\"Check if x is None\\"}}],\\"point_stances\\":[{{\\"point_id\\":\\"f1\\",\\"revision\\":1,\\"stance\\":\\"support\\",\\"rationale\\":\\"Prevents TypeError\\"}}]}}\\n```"}}}}'
else
  printf '%s\\n' '{{"event":"result","result":{{"conversation_id":"agy-rev","status":"SUCCESS","response":"Verified clean fix.\\n```json\\n{{\\"verdict\\":\\"AGREED\\",\\"refs\\":[\\"app.py:2\\"],\\"point_stances\\":[{{\\"point_id\\":\\"f1\\",\\"revision\\":1,\\"stance\\":\\"support\\",\\"rationale\\":\\"Fix verified\\"}}]}}\\n```"}}}}'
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
  prompt_body=$(cat)
  case "$prompt_body" in
    *"Independent Contributor"*)
      printf 'Codex draft: add ValueError guard in compute().\\n' > "$out"
      ;;
    *)
      smode=$(cat "{codex_synth_mode_file}" 2>/dev/null || echo clean)
      if [ "$smode" = "dissent" ]; then
        cat <<'EOF' > "$out"
Synthesized with unresolved dissent on error type.
```json
{{"verdict":"PROPOSAL","brief":"Guard None input in compute().","points":[{{"point_id":"p1","revision":1,"title":"None guard","recommendation":"Raise ValueError on None"}}],"point_stances":[{{"point_id":"p1","revision":1,"stance":"dissent","rationale":"TypeError may be preferred","alternative":"Raise TypeError instead"}}]}}
```
EOF
      else
        cat <<'EOF' > "$out"
Synthesized cleanly without contention.
```json
{{"verdict":"PROPOSAL","brief":"Raise ValueError when x is None in compute().","points":[{{"point_id":"p1","revision":1,"title":"None guard","recommendation":"Raise ValueError on None"}}],"point_stances":[{{"point_id":"p1","revision":1,"stance":"support","rationale":"Clear and minimal"}}]}}
```
EOF
      fi
      ;;
  esac
  printf '%s\\n' '{{"type":"turn.completed"}}'
  exit 0
fi

# Interactive live implementer mode (launched automatically by Autopilot!).
lc=0
if [ -f "{impl_launch_count_file}" ]; then
  lc=$(cat "{impl_launch_count_file}")
fi
lc=$((lc + 1))
printf '%s' "$lc" > "{impl_launch_count_file}"
{{
  printf 'MOE_AGENT_LAUNCH_ID=%s\\n' "$MOE_AGENT_LAUNCH_ID"
  printf 'MOE_WORKSPACE_HELPER=%s\\n' "$MOE_WORKSPACE_HELPER"
  printf 'MOE_WORKSPACE_SOCKET=%s\\n' "$MOE_WORKSPACE_SOCKET"
  printf 'MOE_AGENT_HOOK_FORWARDER=%s\\n' "$MOE_AGENT_HOOK_FORWARDER"
  printf 'MOE_AGENT_EVENT_SOCKET=%s\\n' "$MOE_AGENT_EVENT_SOCKET"
  printf 'MOE_AGENT_PROVIDER=%s\\n' "$MOE_AGENT_PROVIDER"
}} > "{impl_env_file}"
printf '{{"session_id":"codex-autopilot-live-%s","hook_event_name":"SessionStart"}}' "$lc" | "$MOE_AGENT_HOOK_FORWARDER" --forward-agent-hook-event >/dev/null
while IFS= read -r line; do
  printf '%s\\n' "$line" >> "{impl_stdin_log}"
done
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

            # Scenario A: Zero-click Synthesis -> auto-handoff to default Manager (Codex) ->
            # implementer edits + Stop -> auto-review Pass 1 (PUSHBACK) -> auto-deliver findings
            # to idle implementer -> implementer fixes + Stop -> auto-review Pass 2 (VERIFIED)!
            client.send_discussion_action(
                {
                    "action": "create",
                    "mode": "synthesis",
                    "managerProvider": "codex",
                    "participants": ["antigravity", "codex"],
                    "topic": "Autopilot end-to-end guard",
                    "workspacePath": str(repo_dir),
                    "autopilot": True,
                }
            )
            # Zero manual clicks: discussion settles AND auto-launches Codex while staying open!
            auto_handed_off = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {}).get("id") == "disc-1"
                and bool(e.get("discussion", {}).get("boundImplementerSessionId")),
                "disc-1 auto-handed off to manager Codex without manual click",
                timeout_seconds=15.0,
            )["discussion"]
            self.assertTrue(auto_handed_off.get("autopilotEnabled"))
            self.assertEqual(auto_handed_off.get("boundImplementerProvider"), "codex")
            self.assertEqual(auto_handed_off.get("resolutionStatus"), "synthesized")
            wait_for_file(impl_env_file, timeout_seconds=10.0)
            impl_env = parse_env_file(impl_env_file)
            self.assertEqual(
                impl_env.get("MOE_AGENT_LAUNCH_ID"),
                auto_handed_off.get("boundImplementerSessionId"),
            )

            # Implementer makes initial edit and emits Stop hook (zero clicks!).
            (repo_dir / "app.py").write_text(
                "def compute(x):\n    return x + 2\n", encoding="utf-8"
            )
            emit_stop_hook(impl_env, "codex-autopilot-live-1")

            # Autopilot auto-runs Pass 1 (PUSHBACK) AND auto-delivers findings to idle Codex!
            client.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {}).get("id") == "disc-1"
                and e.get("discussion", {})
                .get("activeReviewCheckpoint", {})
                .get("status")
                == "awaitingImplementer",
                "Autopilot auto-reviewed Pass 1 and auto-delivered findings to implementer",
                timeout_seconds=15.0,
            )
            delivered_text = wait_for_file_contains(
                impl_stdin_log, "--kind <rebuttal|need_user>", timeout_seconds=8.0
            )
            self.assertIn("Autopilot is ON", delivered_text)
            self.assertIn("f1@1", delivered_text)

            # Implementer fixes app.py and emits Stop hook (no moe review-reply needed!).
            agy_review_mode_file.write_text("agreed\n", encoding="utf-8")
            (repo_dir / "app.py").write_text(
                "def compute(x):\n    if x is None:\n        raise ValueError('x')\n    return x + 2\n",
                encoding="utf-8",
            )
            emit_stop_hook(impl_env, "codex-autopilot-live-1")

            verified_disc = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {}).get("id") == "disc-1"
                and e.get("discussion", {})
                .get("activeReviewCheckpoint", {})
                .get("passNumber")
                == 2
                and e.get("discussion", {})
                .get("activeReviewCheckpoint", {})
                .get("status")
                == "verified",
                "Autopilot auto-re-reviewed Pass 2 on Stop and landed in verified",
                timeout_seconds=15.0,
            )["discussion"]
            self.assertEqual(verified_disc.get("resolutionStatus"), "synthesized")
            self.assertEqual(
                int(agy_review_count_file.read_text(encoding="utf-8").strip()), 2
            )

            # Another Stop hook with UNCHANGED diff MUST NOT loop into Pass 3!
            emit_stop_hook(impl_env, "codex-autopilot-live-1")
            time.sleep(0.35)
            self.assertEqual(
                int(agy_review_count_file.read_text(encoding="utf-8").strip()),
                2,
                "Unchanged diff on Stop must never trigger another review pass",
            )

            # Toggling Autopilot OFF via setAutopilot updates discussionDetail cleanly.
            client.send_discussion_action(
                {
                    "action": "setAutopilot",
                    "discussionId": "disc-1",
                    "autopilot": False,
                }
            )
            toggled_off = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {}).get("id") == "disc-1"
                and e.get("discussion", {}).get("autopilotEnabled") is False,
                "setAutopilot OFF reflected in detail",
                timeout_seconds=8.0,
            )["discussion"]
            self.assertFalse(toggled_off.get("autopilotEnabled"))

            # Scenario B: Contention (recommendationWithDissent) MUST block auto-handoff until
            # user nudges and settles cleanly!
            codex_synth_mode_file.write_text("dissent\n", encoding="utf-8")
            client.send_discussion_action(
                {
                    "action": "create",
                    "mode": "synthesis",
                    "managerProvider": "codex",
                    "participants": ["antigravity", "codex"],
                    "topic": "Autopilot contention gate",
                    "workspacePath": str(repo_dir),
                    "autopilot": True,
                }
            )
            contested = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {}).get("id") == "disc-2"
                and e.get("discussion", {}).get("resolutionStatus")
                == "recommendationWithDissent"
                and e.get("discussion", {}).get("burstInProgress") is False,
                "disc-2 settled with dissent",
                timeout_seconds=12.0,
            )["discussion"]
            self.assertFalse(contested.get("boundImplementerSessionId"))
            time.sleep(0.35)
            self.assertEqual(
                int(impl_launch_count_file.read_text(encoding="utf-8").strip()),
                1,
                "Contention MUST block auto-handoff",
            )

            # User nudges to resolve contention -> clean SYNTHESIZED -> Autopilot auto-hands off!
            codex_synth_mode_file.write_text("clean\n", encoding="utf-8")
            client.send_discussion_action(
                {
                    "action": "nudge",
                    "discussionId": "disc-2",
                    "message": "Use ValueError on None.",
                    "requestId": "req-auto-nudge",
                }
            )
            disc2_auto = client.read_ui_event_where(
                lambda e: e.get("event") == "discussionDetail"
                and e.get("discussion", {}).get("id") == "disc-2"
                and bool(e.get("discussion", {}).get("boundImplementerSessionId")),
                "disc-2 auto-handed off once post-nudge synthesis converged cleanly",
                timeout_seconds=15.0,
            )["discussion"]
            self.assertEqual(disc2_auto.get("resolutionStatus"), "synthesized")
            self.assertEqual(disc2_auto.get("boundImplementerProvider"), "codex")
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)


if __name__ == "__main__":
    unittest.main()
