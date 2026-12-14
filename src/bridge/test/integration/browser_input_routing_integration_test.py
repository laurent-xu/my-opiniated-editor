import os
from pathlib import Path
import stat
import sys
import unittest

sys.path.append(os.path.dirname(__file__))

from bridge_test_support import (
    WebSocketClient,
    free_loopback_port,
    start_bridge,
    stop_bridge,
    wait_for_health,
)


class BrowserInputRoutingIntegrationTest(unittest.TestCase):
    def test_descend_selection_chooses_the_first_child(self):
        port = free_loopback_port()
        process = start_bridge(port)

        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            client.read_parent_status_until({"trayKey": "anonymous:1"})
            client.send_pane_action("splitLeftToRight")
            client.read_parent_status_until({"paneMode": "none"})
            client.send_pane_action("splitAboveBelow")
            nested = client.read_parent_status_until({"paneMode": "none"})
            nested_group = nested["paneView"]["layout"]["children"][1]

            client.send_pane_action("grow")
            resized = client.read_parent_status_until({"paneMode": "none"})
            self.assertEqual(
                resized["paneView"]["layout"]["children"][1]["percentages"],
                [45, 55],
            )
            client.send_pane_action("toggleSelectionOrSwap")
            client.read_parent_status_until({"paneMode": "selection"})
            client.send_pane_action("promote")
            client.read_parent_status_until({"paneSelectedNodes": 1})
            client.send_pane_action("equalize")
            equalized = client.read_parent_status_until({"paneMode": "selection"})
            self.assertEqual(
                equalized["paneView"]["layout"]["children"][1]["percentages"],
                [50, 50],
            )
            client.send_pane_action("descend")
            descended = client.read_parent_status_until({"paneMode": "selection"})

            first_child = nested_group["children"][0]["id"]
            self.assertEqual(descended["paneView"]["selection"]["nodes"], [first_child])
            self.assertEqual(descended["paneView"]["selection"]["active"], first_child)
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_each_split_pane_keeps_its_raw_output_stream(self):
        port = free_loopback_port()
        process = start_bridge(port)

        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            initial = client.read_parent_status_until({"trayKey": "anonymous:1"})
            self.assertEqual(initial["paneView"]["layout"]["pane"], "1")

            client.toggle_command_mode()
            client.read_parent_status_until({"commandMode": True})
            client.send_pane_action("splitLeftToRight")
            split = client.read_parent_status_until({"paneSelectedNodes": 0})
            self.assertEqual(split["paneView"]["layout"]["axis"], "leftToRight")
            self.assertEqual(len(split["paneView"]["layout"]["children"]), 2)

            client.toggle_command_mode()
            client.read_parent_status_until({"commandMode": False})
            client.send_shell_marker("__moe_raw_second_pane__")
            tray_key, pane_id, output = client.read_pane_output_until(
                "__moe_raw_second_pane__"
            )
            self.assertEqual(tray_key, "anonymous:1")
            self.assertEqual(pane_id, 2)
            self.assertNotIn(b"\x1b[2J", output)

            client.send_pane_resize("anonymous:1", 2, 7, 19)
            client.send_terminal_input(
                b"printf '__moe_size_%s__\\n' \"$(stty size | tr ' ' '_')\"\n"
            )
            _, resized_pane, _ = client.read_pane_output_until("__moe_size_7_19__")
            self.assertEqual(resized_pane, 2)

            client.send_pane_resize("anonymous:1", 2, 7, 19)
            _, snapshot_pane, snapshot = client.read_pane_output_until(
                "__moe_size_7_19__"
            )
            self.assertEqual(snapshot_pane, 2)
            self.assertIn(b"\x1b[H\x1b[2J", snapshot)
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_pane_input_returns_to_its_source_instead_of_the_focused_pane(self):
        port = free_loopback_port()
        process = start_bridge(port)

        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            client.read_parent_status_until({"trayKey": "anonymous:1"})
            client.toggle_command_mode()
            client.read_parent_status_until({"commandMode": True})
            client.send_pane_action("splitLeftToRight")
            split = client.read_parent_status_until({"paneMode": "none"})
            first_pane = int(split["paneView"]["layout"]["children"][0]["pane"])
            second_pane = int(split["paneView"]["focusedPane"])
            self.assertNotEqual(first_pane, second_pane)

            client.toggle_command_mode()
            client.read_parent_status_until({"commandMode": False})
            client.send_pane_input(
                "anonymous:1",
                first_pane,
                b"printf '__moe_source_pane__\\n'\n",
            )
            tray_key, pane_id, _ = client.read_pane_output_until("__moe_source_pane__")
            self.assertEqual(tray_key, "anonymous:1")
            self.assertEqual(pane_id, first_pane)
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_pane_actions_work_without_entering_command_mode(self):
        port = free_loopback_port()
        process = start_bridge(port)

        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            client.read_parent_status_until({"commandMode": False})

            client.send_pane_action("splitLeftToRight")
            split = client.read_parent_status_until({"paneMode": "none"})
            self.assertEqual(split["paneView"]["layout"]["axis"], "leftToRight")

            client.send_pane_action("close")
            client.send_pane_action("close")
            client.read_parent_status_until(
                {"commandMode": False, "paneMode": "closeConfirm"}
            )
            client.send_escape()
            client.read_parent_status_until({"paneMode": "none"})
            client.send_pane_action("close")
            client.read_parent_status_until({"paneMode": "closeConfirm"})
            client.send_pane_action("confirmClose")
            client.read_parent_status_until({"paneMode": "none"})
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_worktree_manager_control_opens_parent_overlay(self):
        port = free_loopback_port()
        process = start_bridge(port)

        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            client.read_parent_status_until({"commandMode": False})
            client.toggle_command_mode()
            client.read_parent_status_until({"commandMode": True})
            client.send_pane_action("splitLeftToRight")
            client.read_parent_status_until({"paneMode": "none"})
            client.open_worktree_manager()
            status = client.read_parent_status_until(
                {"commandMode": False, "overlay": "worktreeManagement"}
            )
            self.assertIsInstance(status.get("worktreeOverlayStartRow"), int)
            self.assertGreater(status["worktreeOverlayStartRow"], 0)
            output = client.read_terminal_output_until("/anonymous/1")
            self.assertIn("\x1b[48;5;244mWorktrees\x1b[48;5;236m", output)
            self.assertNotIn("Preview: /anonymous/1", output)
            self.assertNotIn("\x1b[0;48;5;240m", output)

            client.send_tray_switch(2)
            client.read_parent_status_until(
                {"trayKey": "anonymous:2", "overlay": "none"}
            )
            client.switch_to_previous_tray()
            client.read_parent_status_until(
                {"trayKey": "anonymous:1", "overlay": "worktreeManagement"}
            )
            refreshed_picker = client.read_terminal_output_until("/anonymous/2")
            self.assertIn("/anonymous/1", refreshed_picker)
            self.assertIn("/anonymous/2", refreshed_picker)

            client.send_terminal_input(b"\t\t")
            repository_mode = client.read_terminal_output_until("Repository root:")
            self.assertIn("\x1b[H\x1b[2J\x1b[3J", repository_mode)
            after_clear = repository_mode.rsplit("\x1b[H\x1b[2J\x1b[3J", 1)[1]
            self.assertIn(
                "\x1b[48;5;244mAdd repository\x1b[48;5;236m",
                after_clear,
            )
            self.assertNotIn("\x1b[0;48;5;240m", after_clear)
            client.send_terminal_input(b"draft-repo")
            client.read_terminal_output_until("> draft-repo")
            client.send_worktree_overlay_navigation("tab")
            client.read_terminal_output_until("No registered repositories")
            client.send_worktree_overlay_navigation("tab")
            client.read_terminal_output_until("Worktree> ")
            client.send_worktree_overlay_navigation("backtab")
            client.read_terminal_output_until("No registered repositories")
            client.send_worktree_overlay_navigation("backtab")
            client.read_terminal_output_until("> draft-repo")
            client.send_worktree_overlay_navigation("backtab")
            client.read_terminal_output_until("No registered repositories")
            client.send_worktree_overlay_navigation("tab")
            client.read_terminal_output_until("> draft-repo")
            client.send_escape()
            client.read_parent_status_until({"commandMode": False, "overlay": "none"})
            client.send_shell_marker("__moe_after_worktree_manager_close__")
            _, _, shell_output = client.read_pane_output_until(
                "__moe_after_worktree_manager_close__"
            )
            self.assertIn(b"__moe_after_worktree_manager_close__", shell_output)

            client.send_terminal_input(
                b"saved_tty=$(stty -g); stty -icanon -echo min 1 time 0; "
                b"printf '__moe_%s__\\n' escape_ready; "
                b"byte=$(dd bs=1 count=1 2>/dev/null | od -An -tu1 | tr -d ' '); "
                b'stty "$saved_tty"; printf \'__moe_escape_%s__\\n\' "$byte"\n'
            )
            client.read_pane_output_until("__moe_escape_ready__")
            client.send_escape()
            client.read_pane_output_until("__moe_escape_27__")
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_pane_focus_stays_put_with_worktree_overlay_open(self):
        port = free_loopback_port()
        process = start_bridge(port)

        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            client.read_parent_status_until({"commandMode": False})
            client.toggle_command_mode()
            client.read_parent_status_until({"commandMode": True})
            client.send_pane_action("splitLeftToRight")
            split = client.read_parent_status_until({"paneMode": "none"})
            left, right = split["paneView"]["layout"]["children"]

            client.open_worktree_manager()
            overlay_status = {"commandMode": False, "overlay": "worktreeManagement"}
            client.read_parent_status_until(overlay_status)
            client.send_pane_action("left")
            client.send_escape()
            client.read_parent_status_until(
                {
                    "overlay": "none",
                    "paneView": {**split["paneView"], "focusedPane": right["pane"]},
                }
            )

            client.send_pane_action("left")
            client.read_parent_status_until(
                {
                    "overlay": "none",
                    "paneView": {**split["paneView"], "focusedPane": left["pane"]},
                }
            )
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_worktree_navigation_and_confirmation_need_no_command_mode(self):
        port = free_loopback_port()
        process = start_bridge(port)

        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            client.read_parent_status_until({"trayKey": "anonymous:1"})
            client.send_tray_switch(2)
            client.read_parent_status_until({"trayKey": "anonymous:2"})
            client.send_shell_marker("__moe_preview_snapshot_marker__")
            client.read_pane_output_until("__moe_preview_snapshot_marker__")
            client.send_tray_switch(1)
            client.read_parent_status_until({"trayKey": "anonymous:1"})

            client.open_worktree_manager()
            open_terminal = bytearray()
            overlay_status = client.read_parent_status_where(
                lambda status: status.get("commandMode") is False
                and status.get("overlay") == "worktreeManagement"
                and isinstance(status.get("worktreeOverlayStartRow"), int)
                and status["worktreeOverlayStartRow"] > 0,
                "worktree overlay opens at bottom over live panes",
                captured_terminal=open_terminal,
            )
            self.assertNotIn("panePreview", overlay_status)
            self.assertNotIn("trayKey", overlay_status.get("paneView", {}))
            if "/anonymous/2" not in open_terminal.decode(errors="replace"):
                client.read_terminal_output_until("/anonymous/2")
            client.send_worktree_overlay_navigation("down")
            preview_status = client.read_parent_status_where(
                lambda status: status.get("overlay") == "worktreeManagement"
                and status.get("paneView", {}).get("trayKey") == "anonymous:2"
                and isinstance(status.get("worktreeOverlayStartRow"), int)
                and status["worktreeOverlayStartRow"] > 0,
                "worktree overlay previews tray 2 via live paneView without preview container",
            )
            self.assertNotIn("panePreview", preview_status)
            worktree_controls = {
                "canClear": True,
                "canRemove": False,
                "confirming": False,
                "editing": False,
                "running": False,
            }
            client.send_worktree_picker_command("c")
            confirm_terminal = bytearray()
            client.read_parent_status_until(
                {"worktreeControls": {**worktree_controls, "confirming": True}},
                captured_terminal=confirm_terminal,
            )
            confirmation = confirm_terminal.decode(errors="replace")
            if "[y/N]" not in confirmation:
                confirmation += client.read_terminal_output_until("[y/N]")
            self.assertIn("Clear /anonymous/2? [y/N]", confirmation)
            client.send_escape()
            client.read_parent_status_until(
                {
                    "commandMode": False,
                    "overlay": "worktreeManagement",
                    "worktreeControls": worktree_controls,
                }
            )

            client.send_worktree_overlay_navigation("tab")
            add_worktree_status = client.read_parent_status_until(
                {"overlay": "worktreeManagement", "worktreeOverlayStartRow": 16}
            )
            self.assertNotIn("panePreview", add_worktree_status)
            client.send_worktree_overlay_navigation("backtab")
            client.read_terminal_output_until("Worktree> ")
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_literal_ctrl_x_terminal_input_does_not_trigger_parent_commands(self):
        port = free_loopback_port()
        process = start_bridge(port)

        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            client.read_parent_status_until(
                {"trayKey": "anonymous:1", "overlay": "none"}
            )
            client.send_terminal_input(
                b"saved_tty=$(stty -g); stty -icanon -echo min 1 time 0; "
                b"printf '__moe_%s__\\n' ctrl_x_ready; "
                b"bytes=$(dd bs=1 count=2 2>/dev/null | od -An -tu1 | tr -s ' '); "
                b'stty "$saved_tty"; printf \'__moe_ctrl_x_%s__\\n\' "$bytes"\n'
            )
            client.read_pane_output_until("__moe_ctrl_x_ready__")
            client.send_terminal_input(b"\x18w")
            client.read_pane_output_until("__moe_ctrl_x_ 24 119__")
            client.send_tray_switch(2)
            client.read_parent_status_until(
                {"trayKey": "anonymous:2", "overlay": "none"}
            )
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_pane_focus_message_switches_focused_pane_and_respects_overlays(self):
        port = free_loopback_port()
        process = start_bridge(port)

        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            client.read_parent_status_until({"trayKey": "anonymous:1"})
            client.send_pane_action("splitLeftToRight")
            split = client.read_parent_status_until({"paneMode": "none"})
            left, right = split["paneView"]["layout"]["children"]
            self.assertEqual(split["paneView"]["focusedPane"], right["pane"])

            # Clicking the unfocused left pane focuses it and routes terminal input there.
            client.send_pane_focus("anonymous:1", int(left["pane"]))
            focused_left = client.read_parent_status_where(
                lambda s: s.get("paneView", {}).get("focusedPane") == left["pane"],
                "pane focus switches to left pane",
            )
            self.assertEqual(focused_left["paneView"]["focusedPane"], left["pane"])
            client.send_shell_marker("__moe_clicked_left_pane__")
            tray_key, pane_id, _ = client.read_pane_output_until(
                "__moe_clicked_left_pane__"
            )
            self.assertEqual(tray_key, "anonymous:1")
            self.assertEqual(str(pane_id), left["pane"])

            # Focus requests for an inactive tray or while an overlay/selection is active are ignored.
            client.send_pane_focus("anonymous:2", int(right["pane"]))
            client.send_pane_action("toggleSelectionOrSwap")
            selection_status = client.read_parent_status_until(
                {"paneMode": "selection"}
            )
            self.assertEqual(selection_status["paneView"]["focusedPane"], left["pane"])
            client.send_pane_focus("anonymous:1", int(right["pane"]))
            client.send_escape()
            after_escape = client.read_parent_status_until({"paneMode": "none"})
            self.assertEqual(after_escape["paneView"]["focusedPane"], left["pane"])

            # Once back in normal mode, clicking the right pane focuses it.
            client.send_pane_focus("anonymous:1", int(right["pane"]))
            focused_right = client.read_parent_status_where(
                lambda s: s.get("paneView", {}).get("focusedPane") == right["pane"],
                "pane focus switches back to right pane",
            )
            self.assertEqual(focused_right["paneView"]["focusedPane"], right["pane"])
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_clipboard_paste_to_selection_search_emits_ui_event(self):
        port = free_loopback_port()
        process = start_bridge(port)

        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            client.read_parent_status_until({"trayKey": "anonymous:1"})

            client.send_clipboard_action(
                {
                    "action": "copy",
                    "text": "needle-token\nsecond-line",
                    "source": "paneSelection",
                }
            )
            client.read_parent_status_where(
                lambda s: (s.get("clipboard") or {}).get("shortCount", 0) >= 1,
                "clipboard entry recorded",
            )

            client.send_clipboard_action({"action": "pasteToSelectionSearch"})
            ui_event = client.read_ui_event_until("selectionSearchPaste")
            self.assertEqual(ui_event.get("text"), "needle-token\nsecond-line")
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_selection_search_editor_overlay_forwards_escape_and_returns_edited_text(
        self,
    ):
        port = free_loopback_port()
        fake_editor = Path(os.environ["TEST_TMPDIR"]) / f"fake_search_editor_{port}.sh"
        fake_editor.write_text(
            "#!/bin/sh\n"
            "saved_tty=$(stty -g)\n"
            "stty -icanon -echo min 1 time 0\n"
            'printf "__SEARCH_EDITOR_READY__:%s\\n" "$(cat "$1")"\n'
            "byte=$(dd bs=1 count=1 2>/dev/null | od -An -tu1 | tr -d ' ')\n"
            'stty "$saved_tty"\n'
            'printf "__SEARCH_EDITOR_GOT_BYTE__:%s\\n" "$byte"\n'
            'printf "alpha line\\nbeta line\\n" > "$1"\n'
            "exit 0\n",
            encoding="utf-8",
        )
        fake_editor.chmod(stat.S_IRWXU)
        process = start_bridge(
            port,
            extra_environment={"MOE_EDITOR_COMMAND": str(fake_editor)},
        )

        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            client.read_parent_status_until({"trayKey": "anonymous:1"})

            client.send_clipboard_action(
                {"action": "editSelectionSearch", "text": "initial query"}
            )
            client.read_parent_status_until({"overlay": "searchEditor"})
            ready_output = client.read_terminal_output_until("__SEARCH_EDITOR_READY__")
            self.assertIn("__SEARCH_EDITOR_READY__:initial query", ready_output)

            # Plain Escape inside the search editor goes straight to Vim (byte 27),
            # instead of closing the overlay.
            client.send_escape()
            edit_event = client.read_ui_event_until("selectionSearchEditResult")
            self.assertTrue(edit_event.get("applied"))
            self.assertEqual(edit_event.get("text"), "alpha line\nbeta line")
            client.read_parent_status_until({"overlay": "none"})
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_selection_search_history_records_and_opens_fzf_picker(self):
        port = free_loopback_port()
        process = start_bridge(port)

        client = None
        try:
            wait_for_health(port, process)
            client = WebSocketClient(port)
            client.read_parent_status_until({"trayKey": "anonymous:1"})

            client.send_clipboard_action(
                {"action": "recordSelectionSearch", "text": "first-query"}
            )
            history_event = client.read_ui_event_until("selectionSearchHistory")
            self.assertEqual(history_event.get("entries"), ["first-query"])

            client.send_clipboard_action(
                {"action": "recordSelectionSearch", "text": "second\nmultiline"}
            )
            history_event = client.read_ui_event_until("selectionSearchHistory")
            self.assertEqual(
                history_event.get("entries"),
                ["second\nmultiline", "first-query"],
            )

            client.send_clipboard_action({"action": "openSelectionSearchHistory"})
            history_overlay_status = client.read_parent_status_until(
                {"overlay": "searchHistory"}
            )
            self.assertIsInstance(
                history_overlay_status.get("worktreeOverlayStartRow"), int
            )
            self.assertGreater(history_overlay_status["worktreeOverlayStartRow"], 0)
            client.read_terminal_output_until("second / multiline")
            client.send_terminal_input(b"\r")
            picked = client.read_ui_event_until("selectionSearchHistoryPicked")
            self.assertEqual(picked.get("text"), "second\nmultiline")
            # Confirm overlay closed (status frame may have arrived before the UI event).
            client.send_tray_switch(1)
            client.read_parent_status_until(
                {"trayKey": "anonymous:1", "overlay": "none"}
            )
        finally:
            if client is not None:
                client.close()
            stop_bridge(process)

    def test_two_clients_can_manually_resize_shared_pane_back_and_forth(self):
        port = free_loopback_port()
        process = start_bridge(port)

        desktop_client = None
        mobile_client = None
        reconnected_client = None
        try:
            wait_for_health(port, process)
            desktop_client = WebSocketClient(port)
            mobile_client = WebSocketClient(port)
            desktop_client.read_parent_status_until({"trayKey": "anonymous:1"})
            mobile_client.read_parent_status_until({"trayKey": "anonymous:1"})

            def wait_for_pane_resized(ws_client: WebSocketClient, rows: int, cols: int):
                for _ in range(10):
                    event = ws_client.read_ui_event_until("paneResized")
                    if (
                        event.get("trayKey") == "anonymous:1"
                        and event.get("paneId") == "1"
                        and event.get("rows") == rows
                        and event.get("cols") == cols
                    ):
                        return event
                self.fail(f"did not receive paneResized {rows}x{cols}")

            desktop_client.send_pane_resize("anonymous:1", 1, 45, 160)
            wait_for_pane_resized(mobile_client, 45, 160)
            desktop_client.send_pane_input(
                "anonymous:1",
                1,
                b"printf '__moe_dt1_%s__\\n' \"$(stty size | tr ' ' '_')\"\n",
            )
            _, pane_id, _ = desktop_client.read_pane_output_until("__moe_dt1_45_160__")
            self.assertEqual(pane_id, 1)

            mobile_client.send_pane_resize("anonymous:1", 1, 30, 44)
            wait_for_pane_resized(desktop_client, 30, 44)
            mobile_client.send_pane_input(
                "anonymous:1",
                1,
                b"printf '__moe_mb1_%s__\\n' \"$(stty size | tr ' ' '_')\"\n",
            )
            _, pane_id, _ = mobile_client.read_pane_output_until("__moe_mb1_30_44__")
            self.assertEqual(pane_id, 1)

            desktop_client.send_pane_resize("anonymous:1", 1, 45, 160)
            wait_for_pane_resized(mobile_client, 45, 160)
            desktop_client.send_pane_input(
                "anonymous:1",
                1,
                b"printf '__moe_dt2_%s__\\n' \"$(stty size | tr ' ' '_')\"\n",
            )
            _, pane_id, _ = desktop_client.read_pane_output_until("__moe_dt2_45_160__")
            self.assertEqual(pane_id, 1)

            mobile_client.send_pane_resize("anonymous:1", 1, 30, 44)
            wait_for_pane_resized(desktop_client, 30, 44)
            mobile_client.send_pane_input(
                "anonymous:1",
                1,
                b"printf '__moe_mb2_%s__\\n' \"$(stty size | tr ' ' '_')\"\n",
            )
            _, pane_id, _ = mobile_client.read_pane_output_until("__moe_mb2_30_44__")
            self.assertEqual(pane_id, 1)

            reconnected_client = WebSocketClient(port)
            sync_event = wait_for_pane_resized(reconnected_client, 30, 44)
            self.assertEqual(sync_event.get("rows"), 30)
            self.assertEqual(sync_event.get("cols"), 44)
        finally:
            if desktop_client is not None:
                desktop_client.close()
            if mobile_client is not None:
                mobile_client.close()
            if reconnected_client is not None:
                reconnected_client.close()
            stop_bridge(process)


if __name__ == "__main__":
    unittest.main()
