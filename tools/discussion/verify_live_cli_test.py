import json
from pathlib import Path
import unittest

from tools.discussion import verify_live_cli


class VerifyLiveCliTest(unittest.TestCase):
    def test_build_agy_readonly_settings_includes_workspace_write_deny(self):
        ws = Path("/tmp/moe-sample-workspace")
        settings = json.loads(verify_live_cli.build_agy_readonly_settings(ws))
        self.assertEqual(settings["toolPermission"], "proceed-in-sandbox")
        deny = settings["permissions"]["deny"]
        self.assertIn("write_file(*)", deny)
        self.assertIn(f"write_file({ws})", deny)
        self.assertIn("mcp(*)", deny)
        self.assertIn("read_url(*)", deny)

    def test_build_commands_and_stream_parsers(self):
        ws = Path("/tmp/demo-ws")
        agy_cmd = verify_live_cli.build_agy_readonly_command(
            ws, "check diff", timeout_seconds=90, resume_id="conv-7"
        )
        self.assertIn("--sandbox", agy_cmd)
        self.assertIn("--disable-slash-commands", agy_cmd)
        self.assertIn("--resume", agy_cmd)
        self.assertIn("conv-7", agy_cmd)

        codex_cmd = verify_live_cli.build_codex_readonly_command(
            ws, Path("/tmp/last.txt"), is_git_repo=False, ephemeral=True
        )
        self.assertIn("--skip-git-repo-check", codex_cmd)
        self.assertIn("--ephemeral", codex_cmd)

        resp, conv = verify_live_cli.parse_agy_stream_json(
            '{"event":"init"}\n'
            '{"event":"result","result":{"conversation_id":"agy-42","response":"Done.\\n```json\\n{\\"verdict\\":\\"AGREED\\"}\\n```"}}\n'
        )
        self.assertEqual(conv, "agy-42")
        self.assertTrue(verify_live_cli.has_terminal_json_trailer(resp))
        self.assertFalse(
            verify_live_cli.has_terminal_json_trailer("plain text without block")
        )

        thread_id = verify_live_cli.parse_codex_thread_id(
            '{"type":"thread.started","thread_id":"thr-99"}\n'
            '{"type":"turn.completed"}\n'
        )
        self.assertEqual(thread_id, "thr-99")

    def test_parse_args_defaults(self):
        args = verify_live_cli.parse_args([])
        self.assertEqual(args.suite, "confinement")
        self.assertEqual(args.providers, "agy,codex")

    def test_strip_ansi_and_clean_nested_env(self):
        cleaned = verify_live_cli._strip_ansi(
            b"\x1b[32mREADY\x1b[0m\r\n\x1b]7501;done\x07ok"
        )
        self.assertIn("READY", cleaned)
        self.assertIn("ok", cleaned)
        self.assertNotIn("\x1b", cleaned)

        import os

        old_val = os.environ.get("MOE_AGENT_LAUNCH_ID")
        old_ext = os.environ.get("MOE_CODEX_USE_EXTERNAL_HOOKS")
        try:
            os.environ["MOE_AGENT_LAUNCH_ID"] = "agent-999"
            os.environ["MOE_CODEX_USE_EXTERNAL_HOOKS"] = "1"
            cleaned_env = verify_live_cli._clean_nested_moe_env()
            self.assertNotIn("MOE_AGENT_LAUNCH_ID", cleaned_env)
            self.assertEqual(cleaned_env.get("MOE_CODEX_USE_EXTERNAL_HOOKS"), "1")
        finally:
            if old_val is None:
                os.environ.pop("MOE_AGENT_LAUNCH_ID", None)
            else:
                os.environ["MOE_AGENT_LAUNCH_ID"] = old_val
            if old_ext is None:
                os.environ.pop("MOE_CODEX_USE_EXTERNAL_HOOKS", None)
            else:
                os.environ["MOE_CODEX_USE_EXTERNAL_HOOKS"] = old_ext


if __name__ == "__main__":
    unittest.main()
