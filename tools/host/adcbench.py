"""The ADC clock's bench holds (docs/scpi.md `:DEBug:ADC:*`) and the circle of its 64 phases, for adctiming.py and
gw_bench.py (which starts without numpy)."""

from __future__ import annotations


def held(s, what: str, want: list[int]) -> bool:
    """The hold still stands: the scope hasn't taken it back."""
    got = [int(x) for x in s.query(f":DEBug:ADC:{what}?").split(",")]
    return got[:len(want)] == want and got[-1] == 1


def set_phase(s, p: int, sleep) -> bool:
    s.write(f":DEBug:ADC:PHAS {p}")
    for _ in range(20):
        got = [int(x) for x in s.query(":DEBug:ADC:PHAS?").split(",")]
        if got == [p, 0, 1]:
            return True
        sleep(0.01)
    return False


def circular_run(clean: list[bool]) -> tuple[int, int]:
    """(start, length) of the longest run of True on the circle of phases; (0, 0) for none."""
    n = len(clean)
    if all(clean):
        return 0, n
    best, start = (0, 0), None
    for i in range(2 * n):
        if clean[i % n]:
            start = i if start is None else start
            if i - start + 1 > best[1] and i - start + 1 <= n:
                best = (start % n, i - start + 1)
        else:
            start = None
    return best
