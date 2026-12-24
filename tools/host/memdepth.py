"""ACQ:MDEP given back after a check, for hds25s.py and gw_bench.py (which starts without numpy)."""

from __future__ import annotations


def depth_back(was: dict[str, str]) -> list[str]:
    """The commands that give back the whole record memory, before the other settings, where ACQ:MDEP? told a record
    of it (docs/scpi.md): 65536, which only one channel in sample mode takes. Empty for a shorter length."""
    kind = next((v for k, v in was.items() if k.endswith("TYPE")), "NORM")
    two = was.get("CHAN2:DISP", "0") in ("1", "ON")
    if float(was.get("ACQ:MDEP", 0)) < (8000 if kind.startswith(("HRES", "AVER")) else 32768 >> two):
        return []
    # CH2 on again at once: a trigger source of CH2 needs it
    return ["ACQ:TYPE NORM", "CHAN2:DISP OFF", "ACQ:MDEP 65536"] + ["CHAN2:DISP ON"] * two
