#!/usr/bin/env python3
"""Replace a Markdown file's lines from the heading that starts with PREFIX up to the next heading of the same or a
higher level (or the end) with the text of a file.

    tools/doc_cut.py docs/x.md "## 7. " new_section.md
"""
import sys
from pathlib import Path


def main() -> int:
    path, prefix, repl = Path(sys.argv[1]), sys.argv[2], Path(sys.argv[3]).read_text(encoding="utf-8")
    lines = path.read_text(encoding="utf-8").splitlines(keepends=True)
    level = len(prefix) - len(prefix.lstrip("#"))
    start = next((i for i, ln in enumerate(lines) if ln.startswith(prefix)), None)
    if start is None:
        sys.exit(f"{path}: no heading starting with {prefix!r}")
    end = len(lines)
    for i in range(start + 1, len(lines)):
        hashes = len(lines[i]) - len(lines[i].lstrip("#"))
        if 0 < hashes <= level and lines[i][hashes:hashes + 1] == " ":
            end = i
            break
    if not repl.endswith("\n"):
        repl += "\n"
    if end < len(lines):
        repl += "\n"
    path.write_text("".join(lines[:start]) + repl + "".join(lines[end:]), encoding="utf-8")
    print(f"{path}: lines {start + 1}-{end} replaced")
    return 0


if __name__ == "__main__":
    sys.exit(main())
