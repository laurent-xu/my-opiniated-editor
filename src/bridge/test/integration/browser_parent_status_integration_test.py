import json
import os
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


class BrowserParentStatusIntegrationTest(unittest.TestCase):
    def test_parent_status_is_shared_and_replayed_to_all_clients(self):
        port = free_loopback_port()
        process = start_bridge(port)

        first_client = None
        second_client = None
        reconnected_client = None
        try:
            wait_for_health(port, process)
            first_client = WebSocketClient(port)
            second_client = WebSocketClient(port)
            initial_status = {
                "commandMode": False,
                "trayKey": "anonymous:1",
                "trayLabel": "tray 1",
                "paneMode": "none",
                "paneSelectedNodes": 0,
            }
            first_client.read_parent_status_until(initial_status)
            second_client.read_parent_status_until(initial_status)

            first_client.toggle_command_mode()
            command_status = {"commandMode": True, "trayKey": "anonymous:1"}
            first_client.read_parent_status_until(command_status)
            second_client.read_parent_status_until(command_status)

            second_client.send_tray_switch(2)
            tray_status = {
                "commandMode": True,
                "trayKey": "anonymous:2",
                "trayLabel": "tray 2",
            }
            first_client.read_parent_status_until(tray_status)
            second_client.read_parent_status_until(tray_status)

            second_client.send_pane_action("splitLeftToRight")
            second_client.send_pane_action("toggleSelectionOrSwap")
            pane_status = {
                **tray_status,
                "paneMode": "selection",
                "paneSelectedNodes": 1,
            }
            first_client.read_parent_status_until(pane_status)
            second_client.read_parent_status_until(pane_status)

            reconnected_client = WebSocketClient(port)
            reconnected_client.read_parent_status_until(pane_status)
        finally:
            if first_client is not None:
                first_client.close()
            if second_client is not None:
                second_client.close()
            if reconnected_client is not None:
                reconnected_client.close()
            stop_bridge(process)

    def test_resize_publishes_updated_worktree_overlay_start_row(self):
        port = free_loopback_port()
        process = start_bridge(port)

        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            client.read_parent_status_until({"trayKey": "anonymous:1"})
            client.open_worktree_manager()
            client.read_parent_status_until({"overlay": "worktreeManagement"})
            client.send_worktree_overlay_navigation("tab")
            client.read_parent_status_until(
                {"overlay": "worktreeManagement", "worktreeOverlayStartRow": 16}
            )
            client.send_resize(100, 40)
            client.read_parent_status_until(
                {"overlay": "worktreeManagement", "worktreeOverlayStartRow": 32}
            )
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_publishes_host_cpu_and_memory_percentages_and_syncs_on_reconnect(self):
        port = free_loopback_port()
        process = start_bridge(port)

        first_client = None
        reconnected_client = None
        try:
            wait_for_health(port, process)
            first_client = WebSocketClient(port)
            status = first_client.read_parent_status_where(
                lambda payload: isinstance(payload.get("hostResources"), dict)
                and isinstance(payload["hostResources"].get("cpuPercent"), int)
                and isinstance(payload["hostResources"].get("memoryPercent"), int),
                "hostResources with cpuPercent and memoryPercent",
                timeout_seconds=5.0,
            )
            resources = status["hostResources"]
            self.assertGreaterEqual(resources["cpuPercent"], 0)
            self.assertLessEqual(resources["cpuPercent"], 100)
            self.assertGreaterEqual(resources["memoryPercent"], 0)
            self.assertLessEqual(resources["memoryPercent"], 100)

            reconnected_client = WebSocketClient(port)
            ui_event = reconnected_client.read_ui_event_until(
                "hostResources", timeout_seconds=5.0
            )
            self.assertIsInstance(ui_event.get("cpuPercent"), int)
            self.assertIsInstance(ui_event.get("memoryPercent"), int)
            self.assertGreaterEqual(ui_event["cpuPercent"], 0)
            self.assertLessEqual(ui_event["cpuPercent"], 100)
            self.assertGreaterEqual(ui_event["memoryPercent"], 0)
            self.assertLessEqual(ui_event["memoryPercent"], 100)
        finally:
            if first_client is not None:
                first_client.close()
            if reconnected_client is not None:
                reconnected_client.close()
            stop_bridge(process)

    def test_api_status_tracks_explicit_user_activity_only(self):
        port = free_loopback_port()
        process = start_bridge(port)

        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            client.read_parent_status_until({"trayKey": "anonymous:1"})

            # Non-activity messages (resize, visibility heartbeats, pane input) must not
            # record user activity.
            client.send_resize(100, 40)
            client.send_agent_action(
                {
                    "action": "visibility",
                    "visible": True,
                    "trayKey": "anonymous:1",
                    "panes": [1],
                }
            )
            client.send_pane_input("anonymous:1", 1, b"echo script-output\n")
            client.send_tray_switch(2)
            client.read_parent_status_until({"trayKey": "anonymous:2"})

            before_status = json.loads(fetch_text(port, "/api/status"))
            self.assertNotIn("lastUserActivityAgeSeconds", before_status)

            # Explicit user activity frame updates /api/status immediately.
            client.send_user_activity()
            client.send_tray_switch(1)
            client.read_parent_status_until({"trayKey": "anonymous:1"})

            after_status = json.loads(fetch_text(port, "/api/status"))
            age = after_status.get("lastUserActivityAgeSeconds")
            self.assertIsInstance(age, int)
            self.assertGreaterEqual(age, 0)
            self.assertLess(age, 10)
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)


if __name__ == "__main__":
    unittest.main()
