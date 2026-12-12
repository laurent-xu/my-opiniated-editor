import http.client
import os
from pathlib import Path
import sys
import unittest

sys.path.append(os.path.dirname(__file__))

from bridge_test_support import (
    WebSocketClient,
    fetch_text,
    free_loopback_port,
    start_bridge,
    stop_bridge,
    wait_for_health,
)
from browser_asset_assertions import assert_browser_assets


class BrowserReconnectIntegrationTest(unittest.TestCase):
    def test_reconnect_uses_same_parent_process(self):
        port = free_loopback_port()
        font_dir = Path(os.environ["TEST_TMPDIR"]) / f"mobile-fonts-{port}"
        font_dir.mkdir(parents=True, exist_ok=True)
        regular_font = font_dir / "JetBrainsMonoNerdFontMono-Regular.ttf"
        bold_font = font_dir / "JetBrainsMonoNerdFontMono-Bold.ttf"
        regular_bytes = b"\x00\x01\x00\x00regular-font-bytes"
        bold_bytes = b"\x00\x01\x00\x00bold-font-bytes"
        regular_font.write_bytes(regular_bytes)
        bold_font.write_bytes(bold_bytes)
        process = start_bridge(
            port,
            extra_environment={
                "MOE_MOBILE_FONT_REGULAR_PATH": str(regular_font),
                "MOE_MOBILE_FONT_BOLD_PATH": str(bold_font),
            },
        )

        first_client = None
        second_client = None
        third_client = None
        try:
            health = wait_for_health(port, process)
            expected_pid = health["parentPid"]
            assert_browser_assets(self, port)

            for font_path, expected_bytes in (
                ("/m/font-regular.ttf", regular_bytes),
                ("/m/font-bold.ttf", bold_bytes),
            ):
                conn = http.client.HTTPConnection("127.0.0.1", port, timeout=5)
                try:
                    conn.request("GET", font_path)
                    resp = conn.getresponse()
                    body = resp.read()
                finally:
                    conn.close()
                self.assertEqual(resp.status, 200, font_path)
                self.assertEqual(resp.getheader("Content-Type"), "font/ttf", font_path)
                self.assertIn("immutable", resp.getheader("Cache-Control") or "")
                self.assertEqual(body, expected_bytes)

            first_client = WebSocketClient(port)
            first_client.send_shell_marker("__moe_first_client__")
            _, _, first_output = first_client.read_pane_output_until(
                "__moe_first_client__"
            )
            self.assertIn(b"__moe_first_client__", first_output)
            html_during_open_websocket = fetch_text(port, "/")
            self.assertIn("@xterm/xterm", html_during_open_websocket)
            first_client.close()
            first_client = None

            health_after_reconnect = wait_for_health(port, process)
            self.assertEqual(health_after_reconnect["parentPid"], expected_pid)

            second_client = WebSocketClient(port)
            _, _, replayed_output = second_client.read_pane_output_until(
                "__moe_first_client__"
            )
            self.assertIn(b"__moe_first_client__", replayed_output)
            third_client = WebSocketClient(port)
            second_client.send_shell_marker("__moe_broadcast__")

            _, _, second_output = second_client.read_pane_output_until(
                "__moe_broadcast__"
            )
            _, _, third_output = third_client.read_pane_output_until(
                "__moe_broadcast__"
            )
            self.assertIn(b"__moe_broadcast__", second_output)
            self.assertIn(b"__moe_broadcast__", third_output)
        finally:
            if first_client is not None:
                first_client.close()
            if second_client is not None:
                second_client.close()
            if third_client is not None:
                third_client.close()
            stop_bridge(process)

    def test_heavy_output_in_one_tray_does_not_evict_another_tray_on_reconnect(self):
        port = free_loopback_port()
        process = start_bridge(port)

        first_client = None
        reconnected_client = None
        try:
            wait_for_health(port, process)
            first_client = WebSocketClient(port)
            first_client.read_parent_status_until({"trayKey": "anonymous:1"})
            first_client.send_shell_marker("__moe_quiet_tray_one__")
            first_client.read_pane_output_until("__moe_quiet_tray_one__")

            first_client.send_tray_switch(2)
            first_client.read_parent_status_until({"trayKey": "anonymous:2"})
            first_client.send_terminal_input(
                b"head -c 300000 /dev/zero | tr '\\0' 'x'; printf '\\n__moe_flood_done__\\n'\n"
            )
            first_client.read_pane_output_until(
                "__moe_flood_done__", timeout_seconds=10.0
            )
            first_client.close()
            first_client = None

            reconnected_client = WebSocketClient(port)
            tray_key, _, replayed = reconnected_client.read_pane_output_until(
                "__moe_quiet_tray_one__"
            )
            self.assertEqual(tray_key, "anonymous:1")
            self.assertIn(b"__moe_quiet_tray_one__", replayed)
        finally:
            if first_client is not None:
                first_client.close()
            if reconnected_client is not None:
                reconnected_client.close()
            stop_bridge(process)


if __name__ == "__main__":
    unittest.main()
