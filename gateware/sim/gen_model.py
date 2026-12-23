"""What the generator (rtl/gen.v) must give: a script for tb_gen with src/gen.c's tables and this unit's levels, and
the check of every DAC code captured; where a write takes effect is searched for."""
import copy
import random

MID = 0x2000
PWM = 12500
M48 = (1 << 48) - 1
SQUARE_STEP = 0x0E38E38E38E3            # stock's fixed step for its square engine (src/gen.c)
STEP_1MHZ = 0x020C49BA5E35              # docs/re/fpga-registers.md, 80-82
# This unit's values as stock writes them (docs/re/fpga-registers.md, "Predicted and stock values")
AMPS = [0x29BE, 0x5390, 0x1742, 0x2B73, 0x318C, 0x32F7]
LEVELS = [(0x0A8C, 0x1B0B), (0x2134, 0x17B7), (0xFFFF, 0x1E4E), (0, PWM), (PWM - 1, 1)]
START54, ZERO = 0x0A8C, 0x1B0B          # fh_regs.vh FH_GEN_RANGE, FH_GEN_ZERO: from configuration on
ZERO_UNIT = 0x17B7                      # a unit's own 0 V code, given through GEN_ZERO (tb_gen's UNIT_ZERO)
WINDOW = 80                             # samples a write may take to show: the bus access, the sync, the pipeline


def sine_table():
    """src/gen.c load_sine, step for step."""
    c, s = 0.99999970586288223, 7.6699031874270453e-4
    x, y, out = 1.0, 0.0, []
    for i in range(8192):
        out.append(max(0, min(0x3FFF, int(8192.0 - 8191.0 * y + 0.5))))
        x, y = x * c - y * s, x * s + y * c
        if i & 1023 == 1023:
            r = 1.5 - 0.5 * (x * x + y * y)
            x, y = x * r, y * r
    return out


def square_table():
    """src/gen.c load_square: stock's shape for its square engine."""
    rise = [(i * 0x3FFF + 900) // 1800 for i in range(1800)]
    return [0] * 2296 + rise + [0x3FFF] * 2296 + [0x3FFF - v for v in rise]


class Gen:
    """The registers as the bus sees them, and the DDS."""

    def __init__(self):
        self.unlocked, self.open = False, 0
        self.staged = {i: 0 for i in (0x80, 0x81, 0x82, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8A)}
        self.step = self.half_hi = self.half_lo = 0
        self.engine, self.duty, self.amp = 0, 0x8000, 0
        self.range, self.offset, self.zero = START54, ZERO, ZERO
        self.on, self.off = 0, 1
        self.table, self.pos, self.wrap = [0] * 8192, 0, 0

    def gen_open(self):
        return self.unlocked and self.open & 8

    def playing(self):
        return self.gen_open() and self.on

    def shut(self):
        if not self.gen_open():
            self.on, self.off, self.offset = 0, 1, self.zero

    def write(self, i, v):
        if i == 0x0C:
            self.unlocked = v == 0x5A01
            if not self.unlocked:
                self.open = 0
        elif i == 0x0D and self.unlocked:
            self.open = v >> 1 & 15
        elif self.gen_open():
            if i in self.staged:
                self.staged[i] = v
                s = self.staged
                if i == 0x82:
                    self.step = v << 32 | s[0x81] << 16 | s[0x80]
                if i == 0x87:
                    self.half_hi = v << 32 | s[0x86] << 16 | s[0x85]
                if i == 0x8A:
                    self.half_lo = v << 32 | s[0x89] << 16 | s[0x88]
            elif i == 0x83:
                self.pos, self.wrap = 0, 0
            elif i == 0x84:
                self.table[self.pos] = v & 0x3FFF
                self.wrap |= self.pos == 8191
                self.pos = (self.pos + 1) & 8191
            else:
                attr = {0x8B: "engine", 0x8F: "duty", 0x90: "on", 0xB8: "off", 0x54: "range", 0x5B: "amp",
                        0x56: "offset", 0x57: "zero"}.get(i)
                if attr:
                    setattr(self, attr, v & {"engine": 15, "on": 1, "off": 1}.get(attr, 0xFFFF))
        self.shut()

    def read(self, i):
        """What a read gives; a read of 84 moves on while not playing."""
        if i == 0x0C:
            return int(self.unlocked)
        if i == 0x0D:
            return self.open << 1
        if i in self.staged:
            return self.staged[i]
        if i == 0x83:
            return self.wrap << 15 | self.pos
        if i == 0x84:
            if self.playing():
                return 0
            v = self.table[self.pos]
            self.pos = (self.pos + 1) & 8191
            return v
        return {0x8B: self.engine, 0x8F: self.duty, 0x90: self.on, 0xB8: self.off, 0x54: self.range,
                0x5B: self.amp, 0x56: self.offset, 0x57: self.zero}.get(i, 0)

    def pins(self):
        """gen_off, and the PWMs' clocks high a period; shut, stock's off at the 0 V code."""
        return self.off, min(self.range, PWM), min(self.offset, PWM)

    def code(self, p):
        if not self.playing():
            return MID
        s = (0x3FFF if p >> 32 < self.duty else 0) if self.engine == 4 else self.table[p >> 35]
        return ((s * self.amp >> 16) + ((0xFFFF - self.amp) >> 3)) & 0x3FFF     # stock's (stockgen.py)

    def next(self, p, hold):
        n = (p + self.step) & M48
        if self.engine != 1:
            return n, 0
        if hold:
            return p, hold - 1
        if n >> 47 != p >> 47:
            return n >> 47 << 47, self.half_hi if n >> 47 else self.half_lo
        return n, hold


def square_period(hi, lo):
    """Clocks a period of stock's square engine with HIGH = hi and LOW = lo, as the model plays it."""
    g = Gen()
    g.unlocked, g.open, g.on, g.engine, g.step, g.half_hi, g.half_lo = True, 8, 1, 1, SQUARE_STEP, hi, lo
    p, hold = g.next(0, lo)
    n = 1
    while (p, hold) != (0, lo):
        p, hold = g.next(p, hold)
        n += 1
    return n


def check_capture(g0, w1, w2, wait, cap):
    """None if cap is what the generator in state g0 gives with write w1 at the start and w2 wait ns after it."""
    g1 = copy.deepcopy(g0)
    g1.write(*w1)
    g2 = copy.deepcopy(g1)
    if w2:
        g2.write(*w2)
    lo2 = wait // 8 if w2 else len(cap)
    states, p, hold = [], 0, g1.half_lo
    for _ in cap:
        states.append((p, hold))
        p, hold = g1.next(p, hold)
    a = [g1.code(p) for p, _ in states]
    for k1 in range(WINDOW + 1):
        if k1 and cap[k1 - 1] != MID:
            break
        if cap[k1:lo2] != a[:max(0, lo2 - k1)]:
            continue
        if not w2:
            return None
        for k2 in range(lo2, min(len(cap), lo2 + WINDOW) + 1):
            if k2 > lo2 and cap[k2 - 1] != a[k2 - 1 - k1]:
                break
            p, hold = states[k2 - k1]
            b = []
            for _ in range(len(cap) - k2):
                b.append(g2.code(p))
                p, hold = g2.next(p, hold)
            if cap[k2:] == b:
                return None
    first = next((j for j, (x, y) in enumerate(zip(cap, [MID] * 30 + a)) if x != y), None)
    return f"no fit; the first codes {' '.join(f'{v:04x}' for v in cap[:40])}; differs near {first}"


class Script:
    """The bench's commands, with the model kept in step."""

    def __init__(self):
        self.g, self.lines, self.caps = Gen(), [], []

    def w(self, i, v):
        self.lines.append(f"w {i:02x} {v:04x}")
        self.g.write(i, v)

    def r(self, i):
        self.lines.append(f"r {i:02x} {self.g.read(i):04x}")

    def pins(self):
        off, h54, h56 = self.g.pins()
        self.lines += [f"e {off}", f"d {h54:04x} {h56:04x}"]

    def step(self, v):
        self.w(0x80, v & 0xFFFF)
        self.w(0x81, v >> 16 & 0xFFFF)
        self.w(0x82, v >> 32)

    def halves(self, hi, lo):
        for base, v in ((0x85, hi), (0x88, lo)):
            for k in range(3):
                self.w(base + k, v >> 16 * k & 0xFFFF)

    def table(self, values):
        self.w(0x83, 1)
        for v in values:
            self.w(0x84, v)

    def capture(self, n, w2=None, wait=0):
        """Output on at the start, then w2 after wait ns; left off afterwards."""
        assert not self.g.playing()
        self.lines.append("q 0")
        i2, v2 = w2 or (0xFF, 0)
        self.lines.append(f"c {n} 90 0001 {wait} {i2:02x} {v2:04x}")
        self.caps.append((copy.deepcopy(self.g), (0x90, 1), w2, wait, n))
        self.g.write(0x90, 1)
        if w2:
            self.g.write(*w2)
        if self.g.playing():
            self.w(0x90, 0)
        self.lines.append("q 1")


def make(seed):
    """(the script's lines, the captures to check)"""
    rnd = random.Random(seed)
    for half in (0xF41A, 0x0267, 37):           # stock's half period, 125 MHz / 2f less 10: 1 kHz, 100 kHz (src/gen.c)
        assert square_period(half, half) == 2 * (half + 10)
    s = Script()
    sine = sine_table()

    def hold_writes():
        for i, v in ((0x90, 1), (0x5B, 0xFFFF), (0x54, 0xFFFF), (0x56, 0x4000), (0x57, 0x2345), (0xB8, 0), (0x8B, 1)):
            s.w(i, v)
    hold_writes()                               # locked: taken nowhere
    s.pins()
    for i in (0x90, 0x5B, 0x54, 0x56, 0x57, 0xB8):
        s.r(i)
    s.w(0x0C, 0x5A01)                           # unlocked, the other groups open, the generator's shut
    s.w(0x0D, 0x000E)
    hold_writes()
    s.pins()
    s.r(0x90)
    s.r(0x5B)
    s.w(0x0D, 0x001E)                           # open
    s.r(0x0D)
    s.pins()
    s.w(0x57, ZERO_UNIT)                        # the unit's own code: for the shut group, 56 itself stays
    s.r(0x57)
    s.r(0x56)
    s.pins()
    s.w(0xB8, 0)
    s.pins()
    s.w(0xB8, 1)
    s.pins()
    for i in list(range(0x80, 0x8C)) + [0x8F, 0x54, 0x56, 0x5B, 0xB8]:
        if i not in (0x83, 0x84):
            s.w(i, rnd.getrandbits(16))
            s.r(i)
    for i in (0x8C, 0x8D, 0x8E):                # stock's driver writes them; nothing here
        s.w(i, 0x1234)
        s.r(i)
    s.w(0xB8, 1)
    for r54, r56 in LEVELS:                     # the PWMs at this unit's stored values
        s.w(0x54, r54)
        s.w(0x56, r56)
        s.pins()

    s.table(sine)                               # the sine as the firmware writes it, then a part read back
    s.r(0x83)
    s.w(0x83, 1)
    for _ in range(40):
        s.r(0x84)
    s.r(0x83)
    s.w(0x8B, 0)
    s.w(0x8F, 0x8000)
    for k, amp in enumerate(AMPS + [0xFFFF, 0]):
        s.step(STEP_1MHZ if k % 2 else rnd.getrandbits(44))
        s.w(0x5B, amp)
        s.capture(700, (0x90, 0), 3800)
    s.w(0x5B, AMPS[0])
    s.step(STEP_1MHZ)
    s.w(0x80, 0x1234)                           # staged: the old step goes on until 82
    s.w(0x81, 0x0567)
    s.capture(900, (0x82, 0x0003), 2400)
    s.capture(700, (0x5B, AMPS[1]), 2000)
    s.capture(700, (0x8B, 4), 2000)
    s.capture(500, (0x0C, 0), 1600)             # the lock in mid-run: off, settings kept
    s.w(0x0C, 0x5A01)
    s.w(0x0D, 0x001E)
    for i in (0x90, 0xB8, 0x5B, 0x82):
        s.r(i)
    s.pins()
    s.capture(500, (0x0D, 0x000E), 1600)        # the generator's group shut in mid-run
    s.r(0x90)
    s.pins()                                    # shut: 56 at the unit's 0 V code, 54 as it was
    s.w(0x0D, 0x001E)
    for i in (0x54, 0x56):                      # opened again: no offset back without a write
        s.r(i)
    s.pins()
    s.w(0x54, LEVELS[0][0])
    s.w(0x56, LEVELS[0][1])
    s.lines.append("q 0")
    s.w(0x90, 1)                                # while playing, 84 gives 0 and stays
    s.r(0x84)
    s.r(0x83)
    s.w(0x90, 0)
    s.lines.append("q 1")

    s.table(square_table())                     # stock's square engine
    s.step(SQUARE_STEP)
    s.w(0x8B, 1)
    s.w(0x5B, 0xFFFF)
    for hi, lo in ((100, 100), (37, 5), (0x267, 0x267), (0, 0)):
        s.halves(hi, lo)
        s.capture(min(3000, 4 * (hi + lo + 20) + 120), (0x90, 0), min(3000, 4 * (hi + lo + 20) + 120) * 8 - 900)
    s.halves(60, 60)
    s.w(0x85, 9)                                # staged until 87
    s.capture(800, (0x87, 0), 2000)
    s.halves(0x10000, 0x10000)                  # a long hold from before may not carry into a change to square
    s.w(0x8B, 0)
    s.capture(800, (0x8B, 1), 2000)

    s.w(0x8B, 4)                                # pulse by comparison
    s.w(0x5B, AMPS[0])
    for duty in (0x4000, 0x0000, 0xFFFF, rnd.getrandbits(16)):
        s.w(0x8F, duty)
        s.step(rnd.getrandbits(42))
        s.capture(600, (0x90, 0), 3600)
    s.w(0x8F, 0x2000)
    s.capture(700, (0x8F, 0xC000), 2000)

    s.table([rnd.getrandbits(14) for _ in range(700)])   # a part rewritten: the rest stays square
    for engine in (0, 2, 3, 0):
        s.w(0x8B, engine)
        s.w(0x5B, rnd.getrandbits(16))
        s.step(rnd.choice((rnd.getrandbits(48), rnd.getrandbits(40), rnd.getrandbits(30))))
        s.capture(600, (0x90, 0), 3600)

    s.table(sine)                               # left playing for the bench's clock stop
    s.w(0x8B, 0)
    s.w(0x5B, 0xFFFF)
    s.step(STEP_1MHZ)
    s.lines.append("q 0")
    s.w(0x90, 1)
    return s.lines, s.caps


def report(caps, lines):
    """(passed, text) for the captures the bench wrote, one a line."""
    got = [[int(v, 16) for v in line.split()[1:]] for line in lines if line.startswith("c")]
    wrong = []
    for k, ((g0, w1, w2, wait, n), cap) in enumerate(zip(caps, got)):
        why = "short" if len(cap) != n else check_capture(g0, w1, w2, wait, cap)
        if why:
            wrong.append(f"  capture {k} (then {w2}): {why}\n")
    ok = len(got) == len(caps) and not wrong
    return ok, f"captures: {len(got)} of {len(caps)}, {len(wrong)} wrong\n" + "".join(wrong[:8])
