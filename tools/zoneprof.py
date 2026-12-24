#!/usr/bin/env python3
"""Flash traffic per zone in regtrace's scope and ui scenarios: code bytes executed and data words read below and
beyond FLASH_ZERO_WAIT_END (0x08040000, where flash reads turn slow: docs/internals.md "Flash speed").

    uv run --no-project --with unicorn --with pyelftools tools/zoneprof.py [--steps] old.elf build/app.elf

--steps: the ui scenario alone, per screen the frame (modes_draw) and key (modes_key) that runs the most code beyond the
edge, and the time those bytes add at 19 cycles a word (the migration image's measurement) at 120 MHz.
"""
import importlib.util
import pathlib
import sys
from collections import Counter

from unicorn import UC_HOOK_BLOCK, UC_HOOK_MEM_READ

HERE = pathlib.Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location("regtrace", HERE / "regtrace.py")
rt = importlib.util.module_from_spec(spec)
sys.modules["regtrace"] = rt
spec.loader.exec_module(rt)
EDGE, TOP = 0x08040000, 0x08100000
count = Counter()
orig_init = rt.Machine.__init__


def init(self, *args, **kw):
    orig_init(self, *args, **kw)

    def block(_uc, addr, size, _data):
        if addr < TOP:
            count["code beyond" if addr >= EDGE else "code below"] += size

    def read(_uc, _access, addr, _size, _value, _data):
        count["reads beyond" if addr >= EDGE else "reads below"] += 1

    self.uc.hook_add(UC_HOOK_BLOCK, block)
    self.uc.hook_add(UC_HOOK_MEM_READ, read, begin=0x08000000, end=TOP)


rt.Machine.__init__ = init
flash = rt.ROOT / "out/firmware/gd32f303-flash-a.bin"
flash = flash if flash.exists() else None
args = [a for a in sys.argv[1:] if a != "--steps"]


def steps(elf: pathlib.Path):
    """The dearest call of each kind on each screen; the screen changes at Mode (key 5)."""
    worst, screen, orig = {}, ["scope"], rt.Machine.call
    order = {"scope": "meter", "meter": "generator", "generator": "generator"}

    def call(self, fn, cap, a=(), tick=0):
        count.clear()
        r = orig(self, fn, cap, a, tick)
        if fn in ("modes_draw", "modes_key"):
            key = (screen[0], fn)
            worst[key] = max(worst.get(key, (0, 0)), (count["code beyond"], count["code below"]))
        if fn == "modes_key" and a[0] == 5:
            screen[0] = order[screen[0]]
        return r

    rt.Machine.call = call
    try:
        rt.ui_scenario(rt.Machine(elf, flash))
    finally:
        rt.Machine.call = orig
    for (scr, fn), (beyond, below) in sorted(worst.items()):
        print(f"{elf.name:16} {scr:9} {fn:10} code bytes run: {below + beyond:8}, beyond {beyond:7}: "
              f"+ {beyond / 4 * 19 / 120:6.0f} us")


for elf in map(pathlib.Path, args):
    if "--steps" in sys.argv:
        steps(elf)
        continue
    for scenario in (rt.scope_scenario, rt.ui_scenario):
        count.clear()
        scenario(rt.Machine(elf, flash))
        print(f"{elf.name:16} {scenario.__name__.split('_')[0]:6}", dict(count))
