import base64
import json
import os
import socket
import struct
import time


def shell_marker_command(marker: str) -> bytes:
    escaped = "".join(f"\\{ord(character):03o}" for character in marker)
    return f"printf '{escaped}\\012'\n".encode()


class WebSocketClient:
    def __init__(self, port: int):
        self.sock = socket.create_connection(("127.0.0.1", port), timeout=5)
        self.sock.settimeout(5)
        self.pending = b""

        key = base64.b64encode(os.urandom(16)).decode()
        request = (
            "GET /ws HTTP/1.1\r\n"
            f"Host: 127.0.0.1:{port}\r\n"
            "Upgrade: websocket\r\n"
            "Connection: Upgrade\r\n"
            f"Sec-WebSocket-Key: {key}\r\n"
            "Sec-WebSocket-Version: 13\r\n"
            "Sec-WebSocket-Protocol: workspace-pty\r\n"
            f"Origin: http://127.0.0.1:{port}\r\n"
            "\r\n"
        )
        self.sock.sendall(request.encode())

        response = b""
        while b"\r\n\r\n" not in response:
            response += self.sock.recv(4096)

        header_bytes, self.pending = response.split(b"\r\n\r\n", 1)
        header_text = header_bytes.decode(errors="replace")
        if " 101 " not in header_text.splitlines()[0]:
            raise AssertionError(f"websocket upgrade failed: {header_text!r}")

    def close(self):
        self.send_close()
        self.sock.close()

    def send_close(self):
        self._send_frame(opcode=0x8, payload=b"")

    def send_binary(self, payload: bytes):
        self._send_frame(opcode=0x2, payload=payload)

    def send_terminal_input(self, payload: bytes):
        self.send_binary(b"0" + payload)

    def send_resize(self, columns: int, rows: int):
        payload = json.dumps(
            {"columns": columns, "rows": rows}, separators=(",", ":")
        ).encode()
        self.send_binary(b"1" + payload)

    def send_tray_switch(self, tray_number: int):
        payload = json.dumps({"tray": tray_number}, separators=(",", ":")).encode()
        self.send_binary(b"2" + payload)

    def switch_to_previous_tray(self):
        self.send_binary(b"2previous")

    def open_worktree_manager(self):
        self.send_binary(b"3")

    def toggle_command_mode(self):
        self.send_binary(b"5")

    def send_escape(self):
        self.send_binary(b"A")

    def send_worktree_picker_command(self, command: str):
        self.send_binary(b"6" + command.encode())

    def send_worktree_overlay_navigation(self, navigation: str):
        self.send_binary(b"7" + navigation.encode())

    def send_pane_action(self, action: str):
        self.send_binary(b"8" + action.encode())

    def send_agent_action(self, payload: dict):
        encoded = json.dumps(payload, separators=(",", ":")).encode()
        self.send_binary(b"B" + encoded)

    def send_pane_resize(self, tray_key: str, pane_id: int, rows: int, columns: int):
        tray_bytes = tray_key.encode()
        payload = (
            b"9"
            + struct.pack("!H", len(tray_bytes))
            + tray_bytes
            + struct.pack("!QII", pane_id, rows, columns)
        )
        self.send_binary(payload)

    def send_pane_focus(self, tray_key: str, pane_id: int):
        tray_bytes = tray_key.encode()
        payload = (
            b"C"
            + struct.pack("!H", len(tray_bytes))
            + tray_bytes
            + struct.pack("!Q", pane_id)
        )
        self.send_binary(payload)

    def send_pane_input(self, tray_key: str, pane_id: int, data: bytes):
        tray_bytes = tray_key.encode()
        payload = (
            b"4"
            + struct.pack("!H", len(tray_bytes))
            + tray_bytes
            + struct.pack("!Q", pane_id)
            + data
        )
        self.send_binary(payload)

    def send_user_activity(self):
        self.send_binary(b"F")

    def send_shell_marker(self, marker: str):
        self.send_terminal_input(shell_marker_command(marker))

    def send_clipboard_action(self, payload: dict):
        self.send_binary(b"D" + json.dumps(payload).encode())

    def send_ledger_action(self, payload: dict):
        encoded = json.dumps(payload, separators=(",", ":")).encode()
        self.send_binary(b"G" + encoded)

    def send_discussion_action(self, payload: dict):
        encoded = json.dumps(payload, separators=(",", ":")).encode()
        self.send_binary(b"H" + encoded)

    def _send_frame(self, opcode: int, payload: bytes):
        mask = os.urandom(4)
        first_byte = 0x80 | opcode
        length = len(payload)
        if length < 126:
            header = struct.pack("!BB", first_byte, 0x80 | length)
        elif length <= 0xFFFF:
            header = struct.pack("!BBH", first_byte, 0x80 | 126, length)
        else:
            header = struct.pack("!BBQ", first_byte, 0x80 | 127, length)

        masked = bytes(byte ^ mask[index % 4] for index, byte in enumerate(payload))
        self.sock.sendall(header + mask + masked)

    def read_exact(self, size: int) -> bytes:
        chunks = []
        if self.pending:
            chunk = self.pending[:size]
            self.pending = self.pending[size:]
            chunks.append(chunk)
            size -= len(chunk)

        while size > 0:
            chunk = self.sock.recv(size)
            if not chunk:
                raise ConnectionError("socket closed while reading websocket frame")
            chunks.append(chunk)
            size -= len(chunk)
        return b"".join(chunks)

    def read_frame(self) -> tuple[int, bytes]:
        first_byte, second_byte = self.read_exact(2)
        opcode = first_byte & 0x0F
        masked = (second_byte & 0x80) != 0
        length = second_byte & 0x7F
        if length == 126:
            length = struct.unpack("!H", self.read_exact(2))[0]
        elif length == 127:
            length = struct.unpack("!Q", self.read_exact(8))[0]

        mask = self.read_exact(4) if masked else b""
        payload = self.read_exact(length)
        if masked:
            payload = bytes(
                byte ^ mask[index % 4] for index, byte in enumerate(payload)
            )
        return opcode, payload

    def read_terminal_output_until(
        self, needle: str, timeout_seconds: float = 5.0
    ) -> str:
        deadline = time.monotonic() + timeout_seconds
        output = bytearray()

        while time.monotonic() < deadline:
            self.sock.settimeout(max(0.1, deadline - time.monotonic()))
            try:
                opcode, payload = self.read_frame()
            except TimeoutError:
                break
            if opcode == 0x8:
                break
            if opcode not in (0x1, 0x2) or not payload:
                continue

            command = chr(payload[0])
            data = payload[1:]
            if command == "0":
                output.extend(data)

            text = output.decode(errors="replace")
            if needle in text:
                return text

        text = output.decode(errors="replace")
        raise AssertionError(f"timed out waiting for {needle!r}; output was {text!r}")

    def read_pane_output_until(
        self, needle: str, timeout_seconds: float = 5.0
    ) -> tuple[str, int, bytes]:
        deadline = time.monotonic() + timeout_seconds
        outputs: dict[tuple[str, int], bytearray] = {}

        while time.monotonic() < deadline:
            self.sock.settimeout(max(0.1, deadline - time.monotonic()))
            try:
                opcode, payload = self.read_frame()
            except TimeoutError:
                break
            if opcode == 0x8:
                break
            if opcode not in (0x1, 0x2) or payload[:1] != b"2":
                continue
            body = payload[1:]
            if len(body) < 10:
                continue
            tray_length = struct.unpack("!H", body[:2])[0]
            pane_offset = 2 + tray_length
            if len(body) < pane_offset + 8:
                continue
            tray_key = body[2:pane_offset].decode()
            pane_id = struct.unpack("!Q", body[pane_offset : pane_offset + 8])[0]
            output = outputs.setdefault((tray_key, pane_id), bytearray())
            output.extend(body[pane_offset + 8 :])
            if needle in output.decode(errors="replace"):
                return tray_key, pane_id, bytes(output)

        rendered = {
            identity: output.decode(errors="replace")
            for identity, output in outputs.items()
        }
        raise AssertionError(
            f"timed out waiting for pane output {needle!r}; outputs were {rendered!r}"
        )

    def read_parent_status_until(
        self,
        expected: dict,
        timeout_seconds: float = 5.0,
        captured_terminal: bytearray | None = None,
    ) -> dict:
        deadline = time.monotonic() + timeout_seconds
        statuses = []

        while time.monotonic() < deadline:
            self.sock.settimeout(max(0.1, deadline - time.monotonic()))
            try:
                opcode, payload = self.read_frame()
            except TimeoutError:
                break
            if opcode == 0x8:
                break
            if opcode not in (0x1, 0x2) or not payload:
                continue
            if payload[:1] == b"0":
                if captured_terminal is not None:
                    captured_terminal.extend(payload[1:])
                continue
            if payload[:1] != b"1":
                continue

            status = json.loads(payload[1:].decode())
            statuses.append(status)
            if all(status.get(key) == value for key, value in expected.items()):
                return status

        raise AssertionError(
            f"timed out waiting for parent status {expected!r}; "
            f"statuses were {statuses!r}"
        )

    def read_parent_status_where(
        self,
        predicate,
        description: str,
        timeout_seconds: float = 8.0,
        captured_terminal: bytearray | None = None,
    ) -> dict:
        deadline = time.monotonic() + timeout_seconds
        statuses = []

        while time.monotonic() < deadline:
            self.sock.settimeout(max(0.1, deadline - time.monotonic()))
            try:
                opcode, payload = self.read_frame()
            except TimeoutError:
                break
            if opcode == 0x8:
                break
            if opcode not in (0x1, 0x2) or not payload:
                continue
            if payload[:1] == b"0":
                if captured_terminal is not None:
                    captured_terminal.extend(payload[1:])
                continue
            if payload[:1] != b"1":
                continue

            status = json.loads(payload[1:].decode())
            statuses.append(status)
            if predicate(status):
                return status

        raise AssertionError(
            f"timed out waiting for parent status ({description}); "
            f"statuses were {statuses[-5:]!r}"
        )

    def read_ui_event_until(
        self, expected_event: str, timeout_seconds: float = 5.0
    ) -> dict:
        deadline = time.monotonic() + timeout_seconds
        events = []

        while time.monotonic() < deadline:
            self.sock.settimeout(max(0.1, deadline - time.monotonic()))
            try:
                opcode, payload = self.read_frame()
            except TimeoutError:
                break
            if opcode == 0x8:
                break
            if opcode not in (0x1, 0x2) or not payload or payload[:1] != b"4":
                continue

            event = json.loads(payload[1:].decode())
            events.append(event)
            if event.get("event") == expected_event:
                return event

        raise AssertionError(
            f"timed out waiting for ui event {expected_event!r}; "
            f"events were {events!r}"
        )

    def read_ui_event_where(
        self,
        predicate,
        description: str,
        timeout_seconds: float = 8.0,
        captured_statuses: list[dict] | None = None,
    ) -> dict:
        deadline = time.monotonic() + timeout_seconds
        events = []

        while time.monotonic() < deadline:
            self.sock.settimeout(max(0.1, deadline - time.monotonic()))
            try:
                opcode, payload = self.read_frame()
            except TimeoutError:
                break
            if opcode == 0x8:
                break
            if opcode not in (0x1, 0x2) or not payload:
                continue
            if payload[:1] == b"1":
                if captured_statuses is not None:
                    captured_statuses.append(json.loads(payload[1:].decode()))
                continue
            if payload[:1] != b"4":
                continue

            event = json.loads(payload[1:].decode())
            events.append(event)
            if predicate(event):
                return event

        raise AssertionError(
            f"timed out waiting for ui event ({description}); "
            f"events were {events[-5:]!r}"
        )
