#!/usr/bin/env python3
"""Stages a file's working text with some edits taken back, for splitting one working tree into several commits
without touching it: each OLD=NEW pair (files of text) is replaced NEW -> OLD before staging. The working file stays.

    python3 tools/stage_text.py <repo-relative path> <old-file> <new-file> [<old-file> <new-file> ...]
"""
import pathlib
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent


def main() -> int:
    if len(sys.argv) < 4 or len(sys.argv) % 2:
        print(__doc__, file=sys.stderr)
        return 2
    rel = sys.argv[1]
    text = (ROOT / rel).read_text()
    for i in range(2, len(sys.argv), 2):
        old = pathlib.Path(sys.argv[i]).read_text()
        new = pathlib.Path(sys.argv[i + 1]).read_text()
        if text.count(new) != 1:
            print(f"{rel}: the text of {sys.argv[i + 1]} occurs {text.count(new)} times, not once", file=sys.stderr)
            return 1
        text = text.replace(new, old)
    sha = subprocess.run(["git", "-C", str(ROOT), "hash-object", "-w", "--stdin"], input=text.encode(),
                         capture_output=True, check=True).stdout.decode().strip()
    subprocess.run(["git", "-C", str(ROOT), "update-index", "--cacheinfo", f"100644,{sha},{rel}"], check=True)
    print(f"staged {rel} {sha[:10]}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
