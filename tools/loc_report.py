#!/usr/bin/env python3
"""Lines of firmware source per area (scope, meter, generator, shared parts), plus tests, tools and docs.

    tools/loc_report.py
Areas go by file name (AREAS below, first match wins); blank lines count, so this is a size, not a logic count.
"""
import pathlib
import re

ROOT = pathlib.Path(__file__).resolve().parents[1]
AREAS = [
    ("Scope", r"^(scope|autoset|cal|ilv|timebase|screenfreq|ctrfilter|deepread|wav_calc|oscfmt|osc_scpi|decode|selfcal|"
              r"settings_level)|ui/(scope_screen|menu_scope)"),
    ("Meter", r"^(meter|wake)|ui/meter_screen"),
    ("Generator", r"^gen|ui/gen_screen"),
    ("OpenOSC/zoyi_gui commands", r"^(zoyi_scpi|menu_scpi)"),
    ("Loader, stage 0, updates", r"^(loader|stage0|slots|handoff|flash|line_rx|usb\.[ch]$)|ui/loader_screen"),  # usb.c: the loaders' stack
    ("USB, drive, screenshots", r"^(usb|msc|vfat|scpi_chan|png_enc|scrpng|shots)"),
    ("UI toolkit and fonts", r"^ui/(gfx|fonts|widgets|menu)|^(sysmenu|power_ui|ui_time)"),
    ("Platform (board, FPGA, LCD, UART, power, settings, SCPI core)", r"."),
]


def lines(p):
    return sum(1 for _ in p.open(errors="replace"))


def main():
    totals = {a: 0 for a, _ in AREAS}
    for p in sorted((ROOT / "src").rglob("*.[ch]")):
        rel = str(p.relative_to(ROOT / "src"))
        area = next(a for a, rx in AREAS if re.search(rx, rel))
        totals[area] += lines(p)
    for a, n in totals.items():
        print(f"{n:7,}  {a}")
    print(f"{sum(totals.values()):7,}  firmware total")
    tests = list(ROOT.glob("tests/*.[ch]"))
    gen = [p for p in tests if p.name.endswith("_cases.h")]  # tables made by tools/gen_*_cases.py
    prev = [p for p in tests if p.name == "ui_preview.c"]  # renders the UI previews: a tool
    written = [p for p in tests if p not in gen and p not in prev]
    print(f"{sum(map(lines, written)):7,}  tests, written")
    print(f"{sum(map(lines, gen)):7,}  tests, generated reference tables")
    print(f"{sum(map(lines, prev)):7,}  UI preview renderer")
    for name, pat in (("tools (incl. tools/re)", "tools/**/*.py"), ("docs (Markdown)", "docs/**/*.md")):
        print(f"{sum(lines(p) for p in ROOT.glob(pat)):7,}  {name}")


if __name__ == "__main__":
    main()
