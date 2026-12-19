#!/usr/bin/env python3
"""Flash traffic per zone in regtrace's scope and ui scenarios: code bytes executed and data words read below and
beyond FLASH_ZERO_WAIT_END (0x08040000, where flash reads turn slow: docs/internals.md "Flash speed").

    uv run --no-project --with unicorn --with pyelftools tools/zoneprof.py old.elf build/app.elf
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
for elf in map(pathlib.Path, sys.argv[1:]):
    for scenario in (rt.scope_scenario, rt.ui_scenario):
        count.clear()
        scenario(rt.Machine(elf, flash if flash.exists() else None))
        print(f"{elf.name:16} {scenario.__name__.split('_')[0]:6}", dict(count))
