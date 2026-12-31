#!/usr/bin/env python3
"""The host tests GitHub's check spreads over several runners (.github/workflows/ci.yml): split, then add up.

  ci_tests.py programs <build> [<regex>]   the targets that the split tests run, or those with such a name, for
                                           cmake --build --target (release_check.sh --gen, too)
  ci_tests.py split <build> <n> <out>      <out>/part-1.txt ... part-<n>.txt for ctest --tests-from-file, and tests.json
  ci_tests.py check <tests.json> <dir>     <dir>'s JUnit files: every test ran once and passed, or fails naming them

Split are the tests labelled "model" or "full"; the others run in the host-tests job. A new test or model needs no change here.
"""
import json
import re
import subprocess
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

SPLIT = {"model", "full"}
NO_COST = 5  # seconds taken for a test without a COST in tests/CMakeLists.txt
NO_VERILATOR = re.compile(r"skipped: no Verilator\s*$")


def tests(build):
    """Every test of a configured build: name -> labels, cost, fixtures."""
    out = subprocess.run(["ctest", "--test-dir", build, "--show-only=json-v1"], check=True, capture_output=True, text=True)
    found = {}
    for t in json.loads(out.stdout)["tests"]:
        p = {q["name"]: q["value"] for q in t["properties"]}
        found[t["name"]] = {"labels": p.get("LABELS", []), "cost": p.get("COST") or NO_COST,
                            "fixtures": p.get("FIXTURES_SETUP", []) + p.get("FIXTURES_REQUIRED", [])}
    if re.search(r'"gw_\w+ skipped: [^"]*"', (Path(build) / "CTestTestfile.cmake").read_text()):
        sys.exit("the gateware model's tests are only stand-ins here: the configure says why (gateware model tests skipped: ...)")
    return found


def chosen(found):
    return {name: t for name, t in found.items() if SPLIT & set(t["labels"])}


def programs(build, only=None):
    # ctest's JSON has no command for a program not built yet; CMake's list has, names in [=[ ]=] or, from 4.5 on, quoted
    text = (Path(build) / "CTestTestfile.cmake").read_text()
    listed = dict(re.findall(r'^add_test\((?:\[=*\[|")(.*?)(?:\]=*\]|") "([^"]*)"', text, re.M))
    found = tests(build)
    wanted = [name for name in found if re.match(only, name)] if only else list(chosen(found))
    unread = set(wanted) - listed.keys()
    if unread:
        sys.exit(f"{build}/CTestTestfile.cmake: no program read for {', '.join(sorted(unread))}")
    paths = {Path(listed[name]) for name in wanted}
    print(*sorted(p.name for p in paths if p.parent.resolve() == Path(build).resolve()))


def split(build, n, out):
    found = tests(build)
    groups = {}  # tests that share a fixture stay together: ctest would run its setup in each part
    for name, t in chosen(found).items():
        groups.setdefault(tuple(t["fixtures"][:1]) or name, []).append(name)
    cost = {key: sum(found[name]["cost"] for name in names) for key, names in groups.items()}
    parts = [[0, []] for _ in range(n)]
    for key in sorted(groups, key=lambda k: (-cost[k], str(k))):  # the longest first, each to the least loaded part
        part = min(parts, key=lambda p: p[0])
        part[0] += cost[key]
        part[1] += groups[key]
    out = Path(out)
    out.mkdir(parents=True, exist_ok=True)
    (out / "tests.json").write_text(json.dumps(found, indent=1))
    for i, (load, names) in enumerate(parts, 1):
        (out / f"part-{i}.txt").write_text("\n".join(names) + "\n")
        print(f"part {i}: {len(names)} tests, {load:.0f} s by their COST")


def check(listing, results):
    found = json.loads(Path(listing).read_text())
    ran, bad = {}, []
    for f in sorted(Path(results).rglob("*.xml")):
        cases = ET.parse(f).getroot().findall("testcase")
        print(f"{f.stem}: {len(cases)} tests, {sum(float(c.get('time')) for c in cases):.0f} s")
        for c in cases:
            name, status = c.get("name"), c.get("status")
            # Without Verilator one stand-in is there for a program's tests; found has the tests themselves
            if status == "notrun" and NO_VERILATOR.search(c.findtext("system-out") or ""):
                continue
            ran.setdefault(name, []).append(status)
    skipped = []
    for name in sorted(found.keys() | ran.keys()):
        got = ran.get(name, [])
        if got == ["notrun"] and "dump" in found.get(name, {"labels": []})["labels"]:
            skipped.append(name)
        elif got != ["run"]:
            bad.append(f"{name}: {', '.join(got) or 'in no part'}")
    print(f"{len(ran)} of {len(found.keys() | ran.keys())} tests accounted for; skipped for want of the dump: {', '.join(skipped) or 'none'}")
    if bad:
        sys.exit("not run once and passed:\n  " + "\n  ".join(bad))


if __name__ == "__main__":
    args = sys.argv[1:]
    if args[:1] == ["programs"] and len(args) in (2, 3):
        programs(*args[1:])
    elif args[:1] == ["split"] and len(args) == 4:
        split(args[1], int(args[2]), args[3])
    elif args[:1] == ["check"] and len(args) == 3:
        check(args[1], args[2])
    else:
        sys.exit(__doc__)
