#!/usr/bin/env python3
"""How much margin this scope's ADC timing has: FreeHDS samples its ADC at one fixed clock phase, and this measures at
which of the 64 phases (125 ps apart) the samples are right. It reports, and changes nothing for good.

    python tools/host/adctiming.py --note cold      # about 2.5 minutes, over USB; nothing connected to CH1 and CH2

For an HDS25, HDS242 or HDS272 (S or not) with FreeHDS 0.25.0 or later and FreeHDS's FPGA image. Leave the keys alone meanwhile;
a stopped record on the screen is lost. Ctrl-C ends it early; every exit gives the settings back. If USB is pulled out,
the scope takes its timing back by itself within a minute, and the settings to put back by hand are printed.
How to read the result: docs/gateware-bench.md "A unit's ADC timing". The file, out/adctiming/<time>.json, names the
model and the versions, not the serial number. Exit code: 0 good, 1 bad, 2 thin or unsure, 3 refused or cut short.
"""
import argparse
import collections
import contextlib
import json
import signal
import sys
import time
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import hds25s  # noqa: E402
from adcbench import circular_run, set_phase  # noqa: E402

ERR = hds25s.HDS25SError
MODELS = [f"HDS{n}{s}" for n in ("25", "242", "252", "272") for s in ("", "S")]   # src/model.c
# FPGA registers (docs/gateware-registers.md)
ID0, ID1, VERSION, READY, FEATURES, BUILD = 0x00, 0x04, 0x05, 0x49, 0x0F, (0x07, 0x06)
RECORDS, ADC_CLOCK, ADC_LIVE, TRIM_A, TRIM_B, OFFSET = 0x19, 0x50, 0x52, 0x64, 0x65, 0x66
F_LS = 1 << 12           # the HDS2202S's image, which has another ADC (branch hds2202s)
PHASES, STEP_PS = 64, 125
# 1 ns either side: 3 phases as the bad ones' edges are only seen by chance (stage 4 saw 33 and 36, not 34, 35), and 5
# for what one run can't see, heat and supply: 40 % of the 1.5 ns the MXT2088's data may take to change (docs/vendor-docs.md)
NEED = 8
# Five levels, each on the step from code c - 1 to c: at 0 all eight bits change, at 64 the lower seven, at 32 and 96 six, at
# 48 five. Where the first can't be held (a code too narrow, a level that wanders) the next stands in
LEVELS = ((0,), (32, 96, 48), (-32, -96, -48), (64, 96, 48), (-64, -96, -48))
MIN_LEVELS = 3           # a phase is judged by this many of them, 0 among them (only there the top bit changes)
TRIES, CENTRES = 16, 6   # positions tried for a level; times a visit may set a level that wandered off
WELL, ENOUGH = 0.25, 0.1  # of the samples on the rarer side of the step: taken at once; the least after all tries
REPEATS = 4              # records of a level near its step: at code 0 an HDS242S read all one code now and then (2026-12-25)
LIVE_READS = 60          # single samples straight from the ADC, for a step the gain hides
SAMPLES = 4000           # a half of the ADC, each record: more only takes longer to read (some 230 KB/s, from stage 4's runs)
AGAIN = 2                # more records in each visit at the fixed phase and NEED either side: the verdict rests on them
SHARE = 0.005            # of the samples on either side of the step, at least: else its bits didn't change
NOISY, MOVING = 1.5, 1.0  # counts: more than an open input's own noise, and its mean's wander from record to record
CORE = 3                 # counts about the middle that noise is taken from: farther samples may be the errors looked for
SCATTER = 4              # separate groups of phases with small errors, or half of all phases: not the clock's, whose errors lie together
BINS = 40                # of half a count: how far samples lay from their level
SETTLE_S, NUDGE_S = 0.3, 0.15    # after a position: gw_bench.py's; after one within two codes
GOOD, BAD, ASK, CUT = 0, 1, 2, 3   # exit codes
EXIT = {"GOOD": GOOD, "BAD": BAD, "THIN": ASK, "UNSURE": ASK}
# A level is only kept if V/div never goes down (scope.c level_clamp), so V/div goes up, within the relay's side
KEYS = ("CHAN1:SCAL", "CHAN1:COUP", "CHAN1:BWL", "CHAN2:SCAL", "CHAN2:COUP", "CHAN2:BWL", "CHAN2:DISP", "TIM:SCAL", "TIM:OFFS",
        "ACQ:MODE", "ACQ:TYPE", "TRIG:EDGE:SOUR", "TRIG:HOLD", "TRIG:EDGE:LEV", "TRIG:SWE", "WAV:SOUR", "WAV:POIN",
        "WAV:STAR", "WAV:STOP")


MORE = " Run it once more with nothing connected; if it says so again, please send us the file."
SAYS = {"GOOD": "GOOD: the fixed ADC timing fits this scope.",
        "THIN": "THIN: the fixed ADC timing works on this scope now, but with little to spare." + MORE,
        "UNSURE": "UNSURE: this run doesn't tell." + MORE,
        "BAD": "BAD: the fixed ADC timing gives wrong samples on this scope." + MORE}


class Lost(ERR):
    """The level can't be held on a code's step."""


def core(x: np.ndarray) -> float:
    """The standard deviation of the samples about the middle: a few far ones, perhaps wrong, don't widen it."""
    return float(x[np.abs(x - np.median(x)) <= CORE].std())


def do(s, cmd: str) -> None:
    s.write(cmd)
    err = s.query(":SYST:ERR?")
    if not err.startswith("0"):
        raise ERR(f"{cmd}: {err}")


def reg(s, r: int) -> int:
    return int(s.query(f":DEBug:FPGA? {r}"))


def signed(v: int, bits: int) -> int:
    return v - (1 << bits) if v >> (bits - 1) & 1 else v


def check(s) -> dict:
    """The scope this is for, or a refusal; what the file says of it."""
    idn = s.query("*IDN?").split(",")
    if idn[0] != "FreeHDS" or len(idn) < 4 or idn[1] not in MODELS or idn[3].startswith("loader"):
        raise ERR(f"refused: this is for an HDS25, HDS242 or HDS272 with FreeHDS, and here answers {' '.join(idn[:2])}")
    info = (s.query(":SYST:GATE:INFO?").split(",") + [""])[1]
    if info != "freehds" or [reg(s, r) for r in (ID0, ID1, READY, VERSION)] != [0x4648, 0x4453, 1, 1]:
        raise ERR("refused: the FPGA doesn't run FreeHDS's image (System > About), whose timing this measures")
    if reg(s, FEATURES) & F_LS:
        raise ERR("refused: this is the HDS2202S's FPGA image, whose ADC is another")
    return {"model": idn[1], "firmware": idn[3], "gateware": "".join(f"{reg(s, r):04X}" for r in BUILD)}


class Mode:
    """One way of sampling: its two halves of the ADC, and what was seen of each at every phase."""

    def __init__(self, s, ilv: bool, ours: int, say=print):
        self.s, self.ilv, self.ours, self.say = s, ilv, ours, say
        self.names = ("CH1 half A", "CH1 half B") if ilv else ("CH1", "CH2")
        self.source = 1                             # WAV:SOUR
        self.none = 0                               # reads answered without a record, taken again
        self.dac = {}                               # each channel's position, as held
        self.home, self.slope = [ours, ours], [0.0, 0.0]
        self.at: list[dict[int, int]] = [{}, {}]    # the position that puts a half's level on a code's step
        self.levels: list[dict] = [{}, {}]          # which code stands for each of LEVELS, None for none
        self.tries: list[dict] = []                 # every look at a level, for the file
        self.noise: list[dict[int, float]] = [{}, {}]   # at each code held
        self.refs: list[dict] = []                  # the records at a clean phase each visit starts with, for the file
        self.dist: list[dict[int, np.ndarray]] = [{}, {}]   # by code: samples by phase and distance from the level
        self.big = [[0] * PHASES, [0] * PHASES]     # samples wrong by bit 4 or more, at any level
        self.samples = [[0] * PHASES, [0] * PHASES]
        self.codes = [[set() for _ in range(PHASES)] for _ in range(2)]

    def begin(self) -> None:
        s = self.s
        do(s, f"CHAN2:DISP {'OFF' if self.ilv else 'ON'}")
        do(s, "WAV:SOUR CHAN1")
        do(s, f"WAV:STOP {SAMPLES * (2 if self.ilv else 1)}")
        time.sleep(SETTLE_S)
        self.clock = reg(s, ADC_CLOCK)
        if self.clock & 3 != (3 if self.ilv else 1):
            raise ERR(f"the ADC's clocks are not as {'one channel' if self.ilv else 'two channels'} at 1 us/div should set "
                      f"them (ADC_CLOCK {self.clock:02X})")
        off = reg(s, OFFSET)
        self.scale = [(signed(off & 0xFF, 8), signed(reg(s, TRIM_A) & 0xFFF, 12)),
                      (signed(off >> 8, 8), signed(reg(s, TRIM_B) & 0xFFF, 12))]

    def count(self, lane: int, code: int) -> int:
        """What a record shows for an ADC code: offset, then gain (gateware/rtl/vertical_half.v)."""
        off, trim = self.scale[lane]
        return (code + off) * trim >> 10

    def channel(self, lane: int) -> int:
        return 1 if self.ilv else lane + 1

    def capture(self, p: int) -> list[np.ndarray]:
        """A record begun after the phase was set, as the counts of each half. Setting the phase lets the last record go and
        starts the capture again; no trigger is due, so it is forced, once more if that came too early or a read has none."""
        s, last = self.s, ""
        for _ in range(10):
            if not set_phase(s, p, time.sleep):
                raise ERR("the scope took its ADC phase back during the run")
            before = reg(s, RECORDS)    # by the FPGA's count: two records of a steady level can be the same bytes
            s.write("TFOR")
            last = s.query("WAV:SEQ?")
            if last.isdigit() and reg(s, RECORDS) != before:
                got = {}
                for ch in (1,) if self.ilv else (self.source, 3 - self.source):     # the one read last first: a write less
                    if ch != self.source:
                        s.write(f"WAV:SOUR CHAN{ch}")
                        self.source = ch
                    r = s.query_raw("WAV:DATA?")
                    # NAN: no record, or the scope's USB drive took a command of the computer's just then
                    got[ch] = s.query_ieee_bytes(r) if r[:1] == b"#" else b""
                    if not got[ch]:
                        self.none += 1
                        last = r[:16].decode("ascii", "replace").strip()
                        break
                if min(map(len, got.values())) >= 2000:
                    break
            s.write("*CLS")
            time.sleep(0.02)
        else:
            raise ERR(f"no new record comes (the last answer: {last}): was a key pressed?")
        x = [np.round((np.frombuffer(got[ch], np.uint8).astype(float) - 128) * 15 / 16).astype(int) for ch in sorted(got)]
        return [x[0][0::2], x[0][1::2]] if self.ilv else x

    def move(self, dac: dict[int, int]) -> None:
        """Holds the positions given; after a longer way, until the level stands still (1.5 s at most)."""
        far = {ch: abs(v - self.dac.get(ch, v + 30000)) for ch, v in dac.items() if self.dac.get(ch) != v}
        if not far:
            return
        for ch in far:
            do(self.s, f":DEBug:ADC:POS {ch},{dac[ch]}")
        self.dac |= dac
        long = any(d * (abs(self.slope[0 if self.ilv else ch - 1]) or 1) > 2 for ch, d in far.items())
        time.sleep(SETTLE_S if long else NUDGE_S)
        was = [v.mean() for v in self.capture(self.home[0])]    # one taken on the way is let go
        for _ in range(8 if long else 0):
            time.sleep(0.1)
            now = [v.mean() for v in self.capture(self.home[0])]
            if max(abs(a - b) for a, b in zip(now, was)) < 0.1:
                break
            was = now

    def level(self, lane: int, dac: int) -> float:
        self.move({self.channel(lane): dac})
        return float(self.capture(self.home[lane])[lane].mean())

    def merged(self, lane: int, code: int) -> bool:
        """The gain shows code - 1 and code as one count, so a record can't show the step."""
        return self.count(lane, code - 1) == self.count(lane, code)

    def raw(self, lane: int) -> np.ndarray:
        if not set_phase(self.s, self.home[lane], time.sleep):
            raise ERR("the scope took its ADC phase back during the run")
        return np.array([signed(reg(self.s, ADC_LIVE) >> 8 * lane & 0xFF, 8) for _ in range(LIVE_READS)])

    def look(self, lane: int, code: int) -> tuple[float, float, float]:
        """Of the samples at the position held: the part below the step, the part above, and the mean's way to its middle.
        Near the step several records count together, as a level can stand on one side in one and flip in the next."""
        lo, hi = self.count(lane, code - 1), self.count(lane, code)
        if lo == hi:
            lo, hi, take = code - 1, code, self.raw
        else:
            take = lambda k: self.capture(self.home[k])[k]  # noqa: E731
        x = take(lane)
        for _ in range(REPEATS - 1):
            if min((x <= lo).mean(), (x >= hi).mean()) >= ENOUGH or abs((lo + hi) / 2 - x.mean()) > 0.75:
                break
            x = np.concatenate([x, take(lane)])
        self.seen_last = x
        below, above, mean = float((x <= lo).mean()), float((x >= hi).mean()), float(x.mean())
        self.tries.append({"half": self.names[lane], "code": code, "dac": self.dac[self.channel(lane)], "mean": round(mean, 3),
                           "std": round(float(x.std()), 3), "below": round(below, 3), "above": round(above, 3), "of": len(x)})
        return below, above, (lo + hi) / 2 - mean

    def seek(self, lane: int, code: int) -> int:
        """A position with samples on both sides of the step from code - 1 to code, so that noise alone changes the bits.
        With little noise the mean is a staircase, flat between steps: so the step is bracketed and halved, not aimed at."""
        near = min(self.at[lane], key=lambda c: abs(c - code))
        dac = self.at[lane][near] + (self.count(lane, code) - self.count(lane, near)) / self.slope[lane]
        first, best, low, high = len(self.tries), (0.0, 0), None, None
        for _ in range(TRIES):
            dac = min(30000, max(0, round(dac)))
            self.move({self.channel(lane): dac})
            below, above, miss = self.look(lane, code)
            best = max(best, (min(below, above), dac))
            if best[0] >= WELL:
                self.heard(lane, code, self.seen_last)
                return dac
            # Two places side by side with nothing between: the level drifted, so the older one is dropped
            if above < 0.5:
                low = dac
                high = None if high is not None and abs(high - low) <= 1 else high
            else:
                high = dac
                low = None if low is not None and abs(high - low) <= 1 else low
            if low is not None and high is not None:
                dac = (low + high) / 2
            else:       # half a code at least: a flat stretch says little of how far it is
                dac += (max(miss, 0.5) if above < 0.5 else min(miss, -0.5)) / self.slope[lane]
        if best[0] >= ENOUGH:
            self.move({self.channel(lane): best[1]})
            if min(self.look(lane, code)[:2]) >= ENOUGH:
                self.heard(lane, code, self.seen_last)
                return best[1]
        self.say(f"{self.names[lane]}: the level can't be held between codes {code - 1} and {code}. Tried (DAC, mean, std, part above):")
        for k in self.tries[first:]:
            self.say(f"    {k['dac']:>6} {k['mean']:>8.2f} {k['std']:>6.2f} {k['above']:>6.1%}")
        raise Lost(f"{self.names[lane]}: no hold on code {code}")

    def limit(self, lane: int, code: int) -> float:
        """How far noise alone takes a sample: 6.5 sigma. One count more, as two codes shown as one hide some of it."""
        return max(3.2, 6.5 * self.noise[lane].get(code, 0.5)) + (self.scale[lane][1] < 1024)

    def shows(self, lane: int, bit: int) -> float:
        """The least distance from the level, in counts, of a sample with this bit wrong: less the way across the step."""
        return (1 << bit) * self.scale[lane][1] / 1024 - 1

    def heard(self, lane: int, code: int, x: np.ndarray) -> None:
        self.noise[lane][code] = max(self.noise[lane].get(code, 0.0), core(x))

    def reference(self, lane: int, target: dict[int, int]) -> float:
        """A half's level at its clean phase, noted; its noise too where it is on a step of its own."""
        x = self.capture(self.home[lane])[lane]
        off, trim = self.scale[lane]
        note = {"half": self.names[lane], "set_for": {self.names[k]: c for k, c in target.items()},
                "dac": self.dac.get(self.channel(lane)), "near_code": round((float(x.mean()) + 0.5) * 1024 / trim) - off,
                "mean": round(float(x.mean()), 3), "std": round(float(x.std()), 3), "core": round(core(x), 3),
                "low": int(x.min()), "high": int(x.max())}
        if lane in target:
            code = target[lane]
            self.heard(lane, code, x)
            note |= {"below": round(float((x <= self.count(lane, code - 1)).mean()), 3),
                     "above": round(float((x >= self.count(lane, code)).mean()), 3)}
        self.refs.append(note)
        return float(x.mean())

    def quiet(self, lane: int) -> bool:
        x = [self.capture(self.home[lane])[lane] for _ in range(4)]
        means = [float(v.mean()) for v in x]
        return max(map(core, x)) <= NOISY and max(means) - min(means) <= MOVING and all(
            np.abs(v - v.mean()).max() <= self.shows(lane, 4) for v in x)

    def find_home(self, lane: int) -> None:
        """A phase with clean samples to set the level by: the fixed one, unless that is a bad one here."""
        ch, lost = self.channel(lane), 0
        for add in (0, 32, 16, 48, 8, 40, 24, 56):
            self.home[lane] = (self.ours + add) % PHASES
            own = int(self.s.query(f":DEBug:ADC:POS? {ch}").split(",")[1])
            at = self.level(lane, own)
            if not self.quiet(lane):
                continue
            k = (self.level(lane, own + (400 if own <= 15000 else -400)) - at) / (400 if own <= 15000 else -400)
            if not 0.005 < abs(k) < 1:
                continue
            # the raw code at the scope's own position, as an anchor for seek()
            off, trim = self.scale[lane]
            self.slope[lane], self.at[lane] = k, {round(at * 1024 / trim) - off: own}
            try:
                mid = self.seek(lane, 0)
            except Lost:    # not the phase's fault twice: then without that level
                lost += 1
                self.levels[lane][0] = None
                if lost == 2:
                    return
                continue
            self.move({ch: mid})
            if self.quiet(lane):
                self.at[lane], self.levels[lane][0] = {0: mid}, 0
                return
        raise ERR(f"{self.names[lane]}: no phase gives a steady, quiet trace. Unplug everything from CH1 and CH2 and run it "
                  "again; if it stays so, send the file")

    def place(self, lane: int, k: int) -> int | None:
        """The code that stands for level k of a half, found once; None where none can be held."""
        mine = self.levels[lane]
        if k not in mine:
            mine[k] = None
            for code in LEVELS[k]:
                if code in mine.values():
                    continue
                with contextlib.suppress(Lost):
                    self.at[lane][code] = self.seek(lane, code)
                    mine[k] = code
                    break
        return mine[k]

    def visit(self, lanes: tuple[int, ...], level: int) -> None:
        """Every phase, with this level of these halves held. A level that wanders off is set again, CENTRES times in all."""
        target = {lane: code for lane in lanes if (code := self.place(lane, level)) is not None}
        if not target:
            return
        every = [*range(PHASES), *[(self.ours + d) % PHASES for d in (0, NEED, -NEED)] * AGAIN]
        todo = list(enumerate(every))
        queue, spare = collections.deque(todo), len(todo)   # and the records that may go without the step
        got: dict[int, set] = {lane: set() for lane in target}  # which of todo each half has seen its step at
        for n in range(CENTRES):
            try:
                for lane, code in target.items():
                    if n:
                        self.at[lane][code] = self.seek(lane, code)
            except Lost:
                break       # what was seen until then counts
            self.move({self.channel(lane): self.at[lane][code] for lane, code in target.items()})
            ref = [self.reference(lane, target) for lane in range(2)]
            flat = 0                    # records in a row without the step
            while queue and spare:
                k, p = queue.popleft()
                for lane in self.judge(p, self.capture(p), target, ref):
                    got[lane].add(k)
                lack = [lane for lane in target if k not in got[lane]]
                if not lack:
                    flat = 0
                    continue
                queue.append((k, p))
                flat, spare = flat + 1, spare - 1
                if flat == 3:
                    if any(min(self.look(lane, target[lane])[:2]) < SHARE for lane in lack):
                        break           # wandered off, not only one of two states
                    flat = 0
            for lane, code in target.items():
                if self.merged(lane, code):     # its records don't show the step: they count if the level still holds
                    if min(self.look(lane, code)[:2]) > 0:
                        for k in got[lane]:
                            self.codes[lane][every[k]].add(code)
                    elif spare:
                        got[lane] = set()
                        queue = collections.deque(todo)
            if not queue or not spare:
                break
        for ch, dac in self.dac.items():
            if not self.holds(ch, dac):
                raise ERR("the scope took a position back during the run: leave its keys alone")
        if reg(self.s, ADC_CLOCK) != self.clock:
            raise ERR("the scope set its ADC's clocks anew during the run: leave its keys alone")

    def holds(self, ch: int, dac: int) -> bool:
        now, _, on = (int(v) for v in self.s.query(f":DEBug:ADC:POS? {ch}").split(","))
        return now == dac and on == 1

    def judge(self, p: int, x: list[np.ndarray], target: dict[int, int], ref: list) -> list[int]:
        """Counts the samples off the level at phase p; the halves that had samples on both sides of their step, or wrong ones."""
        shown = []
        for lane, v in enumerate(x):
            mean = ref[lane]
            if abs(np.median(v) - mean) > 3 and abs(np.median(self.capture(self.home[lane])[lane]) - mean) > 2:
                raise ERR(f"{self.names[lane]}: the level moved during the run (a key, or something connected?)")
            away = np.abs(v - mean)
            self.big[lane][p] += int((away > self.shows(lane, 4)).sum())
            self.samples[lane][p] += len(v)
            if lane not in target:
                continue    # beside its step a half shows only big errors
            code = target[lane]
            off = (away > self.limit(lane, code)).any()
            dist = self.dist[lane].setdefault(code, np.zeros((PHASES, BINS), int))
            np.add.at(dist[p], np.minimum((away * 2).astype(int), BINS - 1), 1)
            if self.merged(lane, code):
                stepped = abs(float(v.mean()) - self.count(lane, code)) <= 0.6
            else:
                stepped = min((v <= self.count(lane, code - 1)).mean(), (v >= self.count(lane, code)).mean()) >= SHARE
                if stepped:
                    self.codes[lane][p].add(code)
            if stepped or off:
                shown.append(lane)
        return shown

    def visits(self) -> list[tuple]:
        """Each half sees every level twice: both channels at once, or, on one input, each half's own level in turn (their
        offsets differ, so the other half is a few codes beside its step)."""
        if self.ilv:
            return [((lane,), k) for lane in (0, 1) for k in range(len(LEVELS))]
        return [((0, 1), k) for _ in range(2) for k in range(len(LEVELS))]

    def level_seen(self, lane: int, code: int) -> dict:
        """What a level can tell. Small errors (under bit 4) scattered over the phases are the input's, not the clock's: such a
        level, or a noisy one, says nothing of bit 3, and only code 0's still counts, for the top bit that changes there alone."""
        limit, dist = self.limit(lane, code), self.dist[lane].get(code, np.zeros((PHASES, BINS), int))
        far = dist[:, int(np.ceil(limit * 2)):].sum(axis=1)
        small = [int(n) if not b else 0 for n, b in zip(far, self.big[lane])]
        groups = sum(1 for p in range(PHASES) if small[p] and not small[p - 1])
        wide = groups >= SCATTER or sum(map(bool, small)) >= PHASES // 2
        clean = [p for p in range(PHASES) if not self.big[lane][p] and (wide or not small[p])]
        farthest = max((int(np.flatnonzero(dist[p])[-1]) for p in clean if dist[p].any()), default=0) / 2
        sharp = not wide and limit <= self.shows(lane, 3)
        return {"noise": round(self.noise[lane].get(code, 0.0), 2), "limit": round(limit, 1), "farthest": farthest,
                "scattered": wide, "sharp": sharp, "counts": sharp or (code == 0 and limit <= self.shows(lane, 4)),
                "small_errors": small}

    def seen(self) -> dict:
        """What was found so far, also of a run cut short."""
        halves = {}
        for k, name in enumerate(self.names):
            at = {c: self.level_seen(k, c) for c in sorted(self.noise[k])}
            strays = [self.big[k][p] + sum(v["small_errors"][p] for v in at.values() if not v["scattered"]) for p in range(PHASES)]
            sharp = [v["limit"] for v in at.values() if v["sharp"]]
            halves[name] = {
                "at_code": at, "hides_codes": max(1 << b for b in range(8) if not sharp or b == 0 or self.shows(k, b) < min(sharp)),
                "offset_trim": self.scale[k], "counts_per_dac": round(self.slope[k], 5), "home": self.home[k],
                "positions": self.at[k], "levels": [self.levels[k].get(i) for i in range(len(LEVELS))], "strays": strays,
                "big_errors": self.big[k], "samples": self.samples[k], "codes": [sorted(c) for c in self.codes[k]]}
        return {"adc_clock": self.clock, "reads_without_record": self.none, "tries": self.tries, "references": self.refs, "halves": halves}

    def result(self) -> dict:
        out = self.seen()
        for k, (name, r) in enumerate(out["halves"].items()):
            sharp = {c for c, v in r["at_code"].items() if v["sharp"]}
            use = {c for c, v in r["at_code"].items() if v["counts"]}
            r |= margins(r["strays"], [len(c & use) >= MIN_LEVELS and 0 in c & use and len(c & sharp) >= MIN_LEVELS - 1
                                       for c in self.codes[k]], self.ours)
            r["spread"] = self.spread(name, r["at_code"])
        return out

    def spread(self, name: str, at: dict) -> list[str]:
        """Where a half's samples spread wider than one step's two codes do: a finding of its own, not an error of the clock."""
        out = []
        mine = [x for x in self.refs if x["half"] == name]
        least = min((x["std"] for x in mine if "below" in x), default=0.5)
        wide: dict[str, dict] = {}
        for x in mine:
            where = f"on code {x['set_for'][name]}'s step" if "below" in x else f"beside its step, near code {x['near_code']}"
            if x["std"] > max(0.65, 1.3 * least) and x["std"] > wide.get(where, x)["std"] - 1e-9:
                wide[where] = x
        for where, x in wide.items():
            out.append(f"{where}: std {x['std']:.2f} (at its quietest step {least:.2f}), from {x['low']} to {x['high']} about {x['mean']:.1f}")
        for code, v in at.items():
            if v["scattered"]:
                out.append(f"on code {code}'s step: samples up to {v['farthest']:g} counts off, at phases all round")
        return out


def margins(strays: list[int], shown: list[bool], ours: int) -> dict:
    """The verdict on one half. A phase is good (.) without a stray sample over enough codes, bad (x) with one, else ?."""
    marks = "".join("x" if n else "." if ok else "?" for n, ok in zip(strays, shown))
    way = {}
    for name, d in (("earlier", -1), ("later", 1)):
        n = 0
        while n < PHASES - 1 and marks[(ours + d * (n + 1)) % PHASES] == ".":
            n += 1
        way[name] = n, marks[(ours + d * (n + 1)) % PHASES]
    least = min(n for n, _ in way.values())
    start, length = circular_run([m == "." for m in marks])
    if marks[ours] == "x":
        v, why = "BAD", "wrong samples at the fixed phase itself"
    elif "x" not in marks:
        v, why = "UNSURE", "no phase gave a wrong sample, so the place where the data changes was not seen"
    elif marks[ours] == "?" or any(n < NEED and end == "?" for n, end in way.values()):
        v, why = "UNSURE", f"fewer than {MIN_LEVELS} levels, code 0 among them, held and were quiet enough near the fixed phase"
    elif least < NEED:
        v, why = "THIN", f"clean at the fixed phase, but with less than {NEED * STEP_PS} ps to spare on one side"
    else:
        v, why = "GOOD", f"{NEED * STEP_PS} ps or more to spare on both sides"
    return {"verdict": v, "why": why, "phases": marks, "window": [start, length],
            "earlier_ps": way["earlier"][0] * STEP_PS if marks[ours] == "." else None,
            "later_ps": way["later"][0] * STEP_PS if marks[ours] == "." else None}


def lines(name: str, r: dict) -> list[str]:
    out = [f"{name}: {r['verdict']}, {r['why']}", f"    phases 0-63  {r['phases']}"]
    for want, code in zip(LEVELS, r["levels"]):
        if code != want[0]:
            out.append(f"    level at code {want[0]} could not be held: " + ("left out" if code is None else f"code {code} instead"))
    out.append(f"    a sample wrong by {r['hides_codes']} codes or less would not have shown")
    for code, c in r["at_code"].items():
        if not c["counts"]:
            out.append(f"    level at code {code} doesn't count: its noise ({c['noise']} counts) or scattered samples would hide a wrong bit 3")
    out += [f"    wider spread, not the clock's: {text}" for text in r["spread"]]
    if r["earlier_ps"] is not None and "x" in r["phases"]:
        out.append(f"    clean for {r['earlier_ps']} ps earlier and {r['later_ps']} ps later than the fixed phase")
    elif r["window"][1] and "x" in r["phases"]:
        a, n = r["window"]
        out.append(f"    the widest clean stretch: phases {a} to {(a + n - 1) % PHASES}, {n * STEP_PS} ps")
    return out


SIGNALS = [getattr(signal, n) for n in ("SIGINT", "SIGTERM", "SIGHUP", "SIGBREAK") if hasattr(signal, n)]


def deaf() -> None:
    for k in SIGNALS:
        signal.signal(k, signal.SIG_IGN)


@contextlib.contextmanager
def ends():
    """Ctrl-C, a kill and a closed terminal all end the run through its clean-up, which another one can't cut short."""
    def stop(num, frame):
        deaf()
        raise KeyboardInterrupt

    old = {k: signal.signal(k, stop) for k in SIGNALS}
    try:
        yield
    finally:
        for k, was in old.items():
            signal.signal(k, was)


def free(s, ours: int | None = None) -> int:
    """Every hold given back; the scope's own phase, which must be OURS if that is given."""
    s.write(":DEBug:ADC:END")
    for _ in range(20):
        phase, moving, on = (int(v) for v in s.query(":DEBug:ADC:PHAS?").split(","))
        if not moving and not on and ours in (None, phase):
            return phase
        time.sleep(0.01)
    raise ERR(f"the ADC's phase is not given back ({phase}, was {ours}): switch the scope off and on")


def setup(s, was: dict) -> None:
    for cmd in ("TRIG:SWE NORM", "RUN"):    # a stopped scope takes no V/div
        do(s, cmd)
    for ch in (1, 2):
        probe = float(s.query(f"CHAN{ch}:PROB?"))
        low = float(was[f"CHAN{ch}:SCAL"]) / probe < 0.201      # the relay switches between 200 and 500 mV/div
        do(s, f"CHAN{ch}:SCAL {(0.2 if low else 10) * probe:g}")
        do(s, f"CHAN{ch}:BWL OFF")
        if was[f"CHAN{ch}:COUP"].startswith("GND"):     # a ground made of zeros: no samples
            do(s, f"CHAN{ch}:COUP DC")
    for cmd in ("ACQ:MODE RTIM", "ACQ:TYPE NORM", "TIM:SCAL 0.000001", "TIM:OFFS 0", "TRIG:HOLD 0", "WAV:POIN 0", "WAV:STAR 1"):
        do(s, cmd)


@contextlib.contextmanager
def borrowed(s, was: dict):
    """The settings the records need; on every exit the scope's own phase, positions and settings. was: them, as found."""
    ours = free(s)      # whatever an earlier run left
    mode = s.query("SYST:MODE?")
    try:
        with s.kept(*KEYS) as found:
            was |= found
            try:
                setup(s, was)
                yield ours
            except BaseException:
                time.sleep(0.5)  # the longest a reply takes that is still on its way
                raise
            finally:
                deaf()
                s.link.drain()
                s.write("*CLS")
                free(s, ours)
                s.write(f"CHAN2:DISP {was['CHAN2:DISP']}")      # before the trigger's source, which may be CH2
    except BaseException:
        if not was:     # cut short while kept() still read the settings: it had only changed the screen
            s.link.drain()
            s.write(f"SYST:MODE {mode}")
        raise


def measure(s, out: dict, say) -> None:
    was: dict = {}
    spent = out["level_s"] = []
    try:
        with ends(), borrowed(s, was) as ours:
            out["phase"] = ours
            say(f"The scope samples at phase {ours}. About 2.5 minutes; leave its keys alone. Ctrl-C ends it early.")
            for k, ilv in enumerate((False, True)):
                m = Mode(s, ilv, ours, say)
                name = ("two channels, 125 MS/s each", "CH1 alone, interleaved at 250 MS/s")[k]
                m.begin()
                try:
                    for lane in (0, 1):
                        m.find_home(lane)
                    visits = m.visits()
                    for i, (lanes, level) in enumerate(visits):
                        t1 = time.monotonic()
                        m.visit(lanes, level)
                        spent.append(round(time.monotonic() - t1, 1))
                        left = sum(spent) / len(spent) * (2 * len(visits) - len(spent))
                        say(f"{name}: {i + 1} of {len(visits)} levels, about {left:.0f} s left")
                except BaseException:
                    out["cut"] = {name: m.seen()}
                    raise
                free(s, ours)
                out["modes"][name] = m.result()
    except OSError:
        say("USB went away. The scope takes its ADC phase and positions back by itself within a minute. These settings may "
            "be left changed; they were:\n    " + "\n    ".join(f"{k} {v}" for k, v in was.items()))
        raise


def run(s, a, say=print) -> int:
    """Measures, prints and writes the file, also of a run cut short, whose finished half still counts."""
    out = {"tool": "adctiming", "scope": check(s), "time": time.strftime("%Y-%m-%d %H:%M:%S"), "note": a.note,
           "ended": "whole", "step_ps": STEP_PS, "need_ps": NEED * STEP_PS, "modes": {}}
    t0 = time.monotonic()
    try:
        measure(s, out, say)
    except KeyboardInterrupt:
        out["ended"] = "stopped by hand"
    except (ERR, OSError) as e:
        out["ended"] = str(e)
    out["took_s"] = round(time.monotonic() - t0)
    say("")
    for name, m in out["modes"].items():
        say(f"{name[0].upper()}{name[1:]}")
        for half, r in m["halves"].items():
            say("  " + "\n  ".join(lines(half, r)))
    words = [r["verdict"] for m in out["modes"].values() for r in m["halves"].values()]
    if out["ended"] == "whole":
        out["verdict"] = next(w for w in ("BAD", "UNSURE", "THIN", "GOOD") if w in words)
        say(SAYS[out["verdict"]])
    else:
        say(f"Ended early, no verdict: {out['ended']}")
    a.out.parent.mkdir(parents=True, exist_ok=True)
    a.out.write_text(json.dumps(out, default=float) + "\n", encoding="utf-8")
    say(f"written: {a.out}")
    return EXIT[out["verdict"]] if "verdict" in out else CUT


def main(argv=None) -> int:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--note", default="", help="kept in the file: cold, warm, which scope")
    p.add_argument("--out", type=Path, default=HERE.parents[1] / "out/adctiming" / time.strftime("%Y%m%d-%H%M%S.json"))
    a = p.parse_args(argv)
    try:
        with hds25s.HDS25S(clock=False) as s:
            return run(s, a)
    except (ERR, OSError) as e:
        print(e, file=sys.stderr)
        return CUT


if __name__ == "__main__":
    sys.exit(main())
