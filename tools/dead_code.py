#!/usr/bin/env python3
"""Functions of our own sources that no image links: the .text sections the linker dropped (--gc-sections) from the app,
the loaders and stage 0 alike, read from their maps in the build directory.

    tools/dead_code.py [build_dir]     (default build/release-check/arm)

A function listed here is in no image; a host test may still use it (check with git grep before deleting).
"""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
SEC = r"^ \.(?:slow\.|fast\.)?text\.(\S+)\s*(?:\n\s+)?0x[0-9a-f]+\s+0x[0-9a-f]+\s+(\S+)"
IMAGES = ("app", "loader_a", "loader_b", "stage0")


def function(name: str, obj: str) -> str:
    """A SLOW or FAST function's section carries its source line (src/hot.h): the name there."""
    if not name.isdigit():
        return name
    src = ROOT / "src" / obj.split("/src/")[-1].removesuffix(".obj").removesuffix(".o")
    line = src.read_text().splitlines()[int(name) - 1] if src.exists() else ""
    m = re.search(r"\b(?:SLOW|FAST)\b.*?(\w+)\(", line)
    return m.group(1) if m else f"{pathlib.Path(obj).name}:{name}"


def discarded(map_text: str) -> set[tuple[str, str]]:
    """(function, object) pairs from the map's "Discarded input sections" block, our objects only."""
    block = map_text.split("Discarded input sections", 1)[-1].split("Memory Configuration", 1)[0]
    out = set()
    for m in re.finditer(SEC, block, re.M):
        name, obj = m.group(1), m.group(2)
        if "/src/" in obj or obj.startswith("CMakeFiles"):
            out.add((function(name, obj), pathlib.Path(obj).name.replace(".obj", "").replace(".o", "")))
    return out


def main() -> int:
    build = pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "build/release-check/arm"
    sets = []
    for img in IMAGES:
        path = build / f"{img}.map"
        if not path.exists():
            print(f"no {path}: build first", file=sys.stderr)
            return 1
        sets.append({n for n, _ in discarded(path.read_text())})
    # dropped from every image that compiled it: an image that never compiled the file has no entry for it
    compiled = {img: {function(*m) for m in re.findall(SEC, (build / f"{img}.map").read_text(), re.M)} for img in IMAGES}
    dead = sorted(n for n in set.union(*sets)
                  if all(n in sets[i] or n not in compiled[img] for i, img in enumerate(IMAGES)))
    objs = {}
    for img in IMAGES:
        for n, o in discarded((build / f"{img}.map").read_text()):
            objs.setdefault(n, o)
    for n in dead:
        print(f"{objs.get(n, '?'):28} {n}")
    print(f"{len(dead)} functions in no image")
    return 0


if __name__ == "__main__":
    sys.exit(main())
