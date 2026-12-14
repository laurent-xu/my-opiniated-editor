"""Runs the hermetic Node.js behavior test suite for desktop and mobile discussion UI."""

import os
import subprocess
import sys


def main() -> int:
    if len(sys.argv) not in (4, 5):
        sys.stderr.write(
            "usage: discussion_ui_behavior_test.py <node> <test_mjs> <asset_dumper> [wire_dumper]\n"
        )
        return 2
    node_path = os.path.abspath(sys.argv[1])
    test_script = os.path.abspath(sys.argv[2])
    asset_dumper = os.path.abspath(sys.argv[3])
    cmd = [node_path, test_script, asset_dumper]
    if len(sys.argv) == 5:
        cmd.append(os.path.abspath(sys.argv[4]))
    completed = subprocess.run(
        cmd,
        check=False,
    )
    return completed.returncode


if __name__ == "__main__":
    raise SystemExit(main())
