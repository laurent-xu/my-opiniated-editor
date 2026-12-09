import json
import os
import pathlib
import sys
import termios
import tty


def write_json_log(environment_name: str, value: object) -> None:
    path = os.environ.get(environment_name)
    if not path:
        return
    pathlib.Path(path).parent.mkdir(parents=True, exist_ok=True)
    with open(path, "a", encoding="utf-8") as output:
        output.write(json.dumps(value))
        output.write("\n")


def focus_notification(index: int) -> bytes:
    return f"\x1b]697;focus;{index}\x07".encode()


def initial_selected_index(arguments: list[str], candidate_count: int) -> int:
    if candidate_count == 0:
        return 0
    for argument in arguments:
        if not argument.startswith("--bind="):
            continue
        binding = argument.removeprefix("--bind=")
        if binding.startswith("start:pos(") and binding.endswith(")"):
            raw_position = binding.removeprefix("start:pos(").removesuffix(")")
            if raw_position.isdigit():
                position = int(raw_position)
                if position >= 1:
                    return min(position - 1, candidate_count - 1)
    return 0


def main() -> int:
    prompt = next(
        (
            argument.removeprefix("--prompt=")
            for argument in sys.argv[1:]
            if argument.startswith("--prompt=")
        ),
        "> ",
    )
    candidate_bytes = sys.stdin.buffer.read()
    candidates = [
        candidate.decode(errors="surrogateescape")
        for candidate in candidate_bytes.split(b"\0")
        if candidate
    ]
    write_json_log("MOE_FAKE_FZF_CANDIDATES_LOG", candidates)

    tty_descriptor = os.open("/dev/tty", os.O_RDWR)
    original_attributes = termios.tcgetattr(tty_descriptor)
    tty.setraw(tty_descriptor)
    selected_index = initial_selected_index(sys.argv[1:], len(candidates))
    received = bytearray()
    pending = bytearray()
    try:
        os.write(
            tty_descriptor,
            ("\x1b[2J\x1b[H" + prompt + "\r\n" + "\r\n".join(candidates)).encode(
                errors="surrogateescape"
            )
            + (focus_notification(selected_index) if candidates else b""),
        )
        while True:
            chunk = os.read(tty_descriptor, 64)
            if not chunk:
                return 130
            received.extend(chunk)
            pending.extend(chunk)
            while pending:
                if pending.startswith(b"\x1b[B"):
                    del pending[:3]
                    if candidates:
                        selected_index = min(selected_index + 1, len(candidates) - 1)
                        os.write(tty_descriptor, focus_notification(selected_index))
                    continue
                if pending.startswith(b"\x1b[A"):
                    del pending[:3]
                    if candidates:
                        selected_index = max(selected_index - 1, 0)
                        os.write(tty_descriptor, focus_notification(selected_index))
                    continue
                if pending[0] in (ord("\r"), ord("\n")):
                    if candidates:
                        sys.stdout.buffer.write(f"{selected_index}\0".encode())
                        sys.stdout.buffer.flush()
                    return 0
                if pending in (b"\x1b", b"\x1b["):
                    break
                del pending[:1]
    finally:
        write_json_log("MOE_FAKE_FZF_INPUT_LOG", received.hex())
        termios.tcsetattr(tty_descriptor, termios.TCSANOW, original_attributes)
        os.close(tty_descriptor)


if __name__ == "__main__":
    raise SystemExit(main())
