"""tools/host/i2cbench.py against the I2C source itself, built for this machine (i2c_source_host), and a modelled scope whose
trigger reads the source's own pattern, not samples. The model can be wrong in ways the bench must notice."""
import contextlib
import io
import json
import signal
import subprocess
import sys
import tempfile
import types
import unittest
from pathlib import Path
from unittest import mock

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools" / "host"))
import hds25s  # noqa: E402
import i2cbench as ib  # noqa: E402

HOST = sys.argv.pop(1) if len(sys.argv) > 1 and not sys.argv[1].startswith("-") else ""
usb = hds25s.usb
CLOCK = 102e6
TRIG = ":TRIG:I2C"
START = {
    "SYST:MODE": "SCOP", "TRIG:STAT": "AUTO", "CHAN1:PROB": "1", "CHAN2:PROB": "10", "CHAN1:SCAL": "0.05", "CHAN2:SCAL": "20",
    "CHAN1:OFFS": "0.01", "CHAN2:OFFS": "-5", "CHAN1:COUP": "AC", "CHAN2:COUP": "GND", "CHAN1:BWL": "1", "CHAN2:BWL": "0", "CHAN1:DISP": "1",
    "CHAN2:DISP": "1", "TIM:SCAL": "0.0002", "TIM:OFFS": "0.0001", "ACQ:MODE": "SEGM", "ACQ:TYPE": "HRES", "ACQ:MDEP": "4000", "ACQ:ROLL": "1",
    "TRIG:COUP": "AC", "TRIG:EDGE:SOUR": "CHAN2", "TRIG:EDGE:SLOP": "NEG", "TRIG:EDGE:NREJ": "1", "DEC:PROT": "SPI", "DEC:I2C:SDA": "CHAN2",
    "DEC:UART:BAUD": "AUTO", "DEC:UART:BITS": "7", "DEC:UART:PAR": "EVEN", "DEC:UART:STOP": "2", "DEC:UART:POL": "INV", "DEC:UART:SOUR": "CHAN2",
    ":TRIG:UART:TYPE": "FRAM", ":TRIG:UART:QUAL": "NOT", ":TRIG:UART:DATA": "7", ":TRIG:UART:BURS": "4",
    f"{TRIG}:TYPE": "NACK", f"{TRIG}:PATT:ADDR": "33", f"{TRIG}:PATT:ADDR:MASK": "3", f"{TRIG}:DIR": "READ", f"{TRIG}:PATT:DATA": "-1",
    f"{TRIG}:PATT:DATA:MASK": "0", f"{TRIG}:PATT:DATA2": "8", f"{TRIG}:PATT:DATA2:MASK": "9", f"{TRIG}:QUAL": "LESS", f"{TRIG}:BYTE": "12", f"{TRIG}:ACKN": "ACK",
    "TRIG:MODE": "RUNT", "TRIG:HOLD": "0.001", "TRIG:SWE": "NORM", "WAV:SOUR": "CHAN2", "WAV:POIN": "500",
    "WAV:STAR": "10", "WAV:STOP": "3000",
}  # fmt: skip
ALWAYS = ("SYST:MODE", "TRIG:STAT")
# Volts at the tip, by channel and whether for AC: the first and the second level (src/scope_priv.h)
LEVELS = {(1, False): [0.012, 0.02], (2, False): [16, 24], (1, True): [-0.03, -0.01], (2, True): [-8, 4]}


class Board:
    """The source's serial port, and what is on its two pins."""

    def __init__(self):
        self.p = subprocess.Popen([HOST], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        self.open, self.out, self.lines, self.cut, self.low = True, [], [], False, False

    def talk(self, line, last=lambda r: r == "ok" or r.startswith(("ok ", "error"))):
        self.p.stdin.write(line.encode() + b"\n")
        self.p.stdin.flush()
        out = []
        while not out or not last(out[-1]):
            out.append(self.p.stdout.readline().decode().rstrip("\n"))
        return out

    def write(self, data):
        if self.cut:
            raise OSError("the board is gone")
        line = data.decode().strip()
        if line:
            self.lines.append(line)
            self.out += [r.replace("scl=1", "scl=0") if self.low else r for r in self.talk(line)]
            if line == "stop":
                self.pattern()      # the transaction under way ends

    def readline(self):
        return self.out.pop(0).encode() + b"\r\n" if self.out else b""

    def reset_input_buffer(self):
        self.out.clear()

    def pattern(self):
        """The next transaction: [(clocks, GP12, GP13)], [] while the pins are inputs."""
        got = self.talk("pattern", lambda r: True)[0] if self.open and not self.cut else "-"
        if got == "-":
            return []
        return [(int(c), int(a), int(b)) for a, b, c in (w.split(",") for w in got.split(" "))]

    def now(self, key):
        return self.talk("status")[0].split(f"{key}=")[1].split(" ")[0]

    def state(self):
        return self.now("state")

    def close(self):
        if self.open:
            self.open = False
            self.talk("stop")
            self.talk("pattern", lambda r: True)

    def end(self):
        self.p.stdin.close()
        self.p.wait(10)
        self.p.stdout.close()


def bus(steps, sda, spikes):
    """The bus read step by step: (seconds, kind, byte, acknowledged, its number, address byte, byte before,
    the last data byte whatever came between)."""
    out, at, was, frame, reg, n, addr, before, data = [], 0, (1, 1), None, [], 0, 0, 0, 0
    for clocks, a, b in steps:
        c, d = (a, b) if sda == 1 else (b, a)       # CH1 is on GP13, CH2 on GP12
        t, at = at / CLOCK, at + clocks
        if clocks == 3 and not spikes:
            continue
        if was[0] and c and d != was[1]:
            out.append((t, "stop" if d else "restart" if frame else "start", 0, 0, 0, 0, 0, 0))
            frame, reg, n = not d, [], 0
        elif c and not was[0] and frame:
            reg.append(d)
            if len(reg) == 9:
                v = int("".join(map(str, reg[:8])), 2)
                addr = v if n == 0 else addr
                out.append((t, "byte", v, 1 - d, n, addr, before, data))
                before, data, reg, n = v, v if n else data, [], n + 1
        was = c, d
    return out


class Scope:
    """A link to a scope with FreeHDS and an FPGA image that has the I2C trigger. ERR says how it is wrong."""
    binary = True

    def __init__(self, board, err="", image=True, firmware=True, swapped=False, die=None, loose=None, **over):
        self.v, self.level = {**START, **over}, {k: list(v) for k, v in LEVELS.items()}
        self.board, self.err, self.image, self.firmware, self.swapped, self.die, self.loose = board, err, image, firmware, swapped, die, loose
        self.lines, self.out, self.queue, self.now, self.dead, self.rec = [], [], [], 0.0, False, None
        self.rng = np.random.default_rng(5)

    # its levels: AC's are left alone by a new V/div or position, DC's cut to the screen (scope.c scope_pos_restore)

    def i2c(self):
        return self.v["TRIG:MODE"] == "I2C"

    def pair(self):
        return self.level[self.source(), self.v["TRIG:COUP"] != "DC" and self.v["TRIG:MODE"] not in ("UART", "I2C")]

    def cut(self, ch, ac, x):
        div, pos = float(self.v[f"CHAN{ch}:SCAL"]), 0 if ac else float(self.v[f"CHAN{ch}:OFFS"])
        x = max(-4 * div - pos, min(x, 4 * div - pos))
        return int(round(x / div * 25, 6)) * div / 25

    def cut_dc(self, ch):
        div, pos = float(self.v[f"CHAN{ch}:SCAL"]), float(self.v[f"CHAN{ch}:OFFS"])
        both = self.level[ch, False]
        both[:] = [x if -4 * div - pos <= x <= 4 * div - pos else self.cut(ch, False, x) for x in both]

    def pick(self, was):
        """scope_pick_i2c: as I2C becomes the type, both DC levels go to the middle of their signals."""
        if self.i2c() and not was:
            for ch in (1, 2):
                self.level[ch, False][0] = self.cut(ch, False, 1.64)

    # what triggers

    def source(self):
        return int(self.v["TRIG:EDGE:SOUR"][-1])

    def fits(self, e):
        t, kind, v, ack, n, addr, before, data = e
        g = lambda k: self.v[f"{TRIG}:{k}"]  # noqa: E731
        ty = g("TYPE")
        if ty in ("STAR", "STOP", "REST"):
            return {"STAR": kind in ("start", "restart"), "STOP": kind == "stop", "REST": kind == "restart"}[ty]
        if kind != "byte" or ((addr >> 1) ^ max(0, int(g("PATT:ADDR")))) & int(g("PATT:ADDR:MASK")):
            return False
        if self.err != "direction" and g("DIR") != "EITH" and (g("DIR") == "READ") != bool(addr & 1):
            return False
        if ty == "NACK":
            return not ack
        if self.err != "ack" and g("ACKN") != "ANY" and (g("ACKN") == "ACK") != bool(ack):
            return False
        if ty == "ADDR":
            return n == 0
        two = g("PATT:DATA2") != "-1"
        want, mask = max(0, int(g("PATT:DATA"))), int(g("PATT:DATA:MASK"))
        if two:
            over_a_stop = self.err == "two" and n > 0
            if (n < 2 and not over_a_stop) or ((data if over_a_stop else before) ^ want) & mask:
                return False
            want, mask, n = int(g("PATT:DATA2")), int(g("PATT:DATA2:MASK")), n - 1
        if (n < 1 and not two) or (g("BYTE") != "ANY" and n != int(g("BYTE"))):
            return False
        a, b = v & mask, want & mask
        if self.err == "edges":
            return {"EQU": a == b, "NOT": a != b, "GRE": a >= b, "LESS": a <= b}[g("QUAL")]
        return {"EQU": a == b, "NOT": a != b, "GRE": a > b, "LESS": a < b}[g("QUAL")]

    def events(self, steps):
        """The seconds at which the trigger set would fire."""
        if self.v["TRIG:MODE"] == "EDGE":
            c, out, at, last = self.source(), [], 0, 1
            for clocks, a, b in steps:
                v = (b, a)[c - 1] if not self.swapped else (a, b)[c - 1]
                if last and not v:
                    out.append(at / CLOCK)
                last, at = v, at + clocks
            return out
        if self.v["TRIG:MODE"] == "UART":
            if self.v["DEC:UART:BAUD"] == "AUTO":
                return []
            bit = CLOCK / float(self.v["DEC:UART:BAUD"])
            sda = np.repeat([s[2] for s in steps], [s[0] for s in steps])
            i, out = 0, []
            while (fall := np.flatnonzero(sda[i:] == 0)).size:
                i += fall[0]
                at = [int(i + (k + 0.5) * bit) for k in range(10)]
                if sum(int(sda[x]) << k for k, x in enumerate(at[1:9])) == int(self.v[":TRIG:UART:DATA"]):
                    out.append(at[9] / CLOCK)
                i = at[9]
            return out
        sda = int(self.v["DEC:I2C:SDA"][-1])
        return [e[0] for e in bus(steps, sda, self.err == "spikes") if self.fits(e)]

    def capture(self, tries):
        """Lets the bus go on until something triggers; then the record is taken around it."""
        for _ in range(tries):
            steps = self.board.pattern()
            self.now += sum(s[0] for s in steps) / CLOCK
            hits = self.events(steps) if self.err != "deaf" else []
            if hits:
                self.rec = steps, hits[int(self.rng.integers(len(hits)))] + {"late": 144e-9, "far": 3e-6}.get(self.err, 0)
                return True
        return False

    def volts(self, ch):
        steps, at = self.rec if self.rec else ([], 0)
        n, div = 8000, float(self.v["TIM:SCAL"])
        dt = max(12 * div / n, 8e-9)
        t = (np.arange(n) - n // 2 + self.rec_phase) * dt
        ends = np.cumsum([s[0] for s in steps]) / CLOCK if steps else np.array([0.0])
        pin = (ch == 1) != self.swapped     # CH1 on GP13
        level = np.array([s[2 if pin else 1] for s in steps] + [1]) * 3.3
        k = np.where(t + at < 0, len(steps), np.searchsorted(ends, t + at, side="right"))
        v = level[np.minimum(k, len(level) - 1)]
        if self.board.now("mode") == "opendrain":   # pull-ups of 60 kOhm on some 30 pF
            v0, v = v, v.copy()
            for i in np.flatnonzero(np.diff(v0) > 0) + 1:
                fall = np.flatnonzero(v0[i:] == 0)
                j = i + (fall[0] if fall.size else n - i)
                v[i:j] = 3.3 * (1 - np.exp(-(t[i:j] - t[i] + dt / 2) / 1.8e-6))
        else:       # and a 10X probe's edge of some 6 ns
            v = np.convolve(v, np.ones(3) / 3, "same") if dt < 1e-8 else v
        if self.loose == ch:
            v = v * 0
        return t, dt, v + self.rng.normal(0, 0.02, n)

    rec_phase = 0.0

    # commands

    def fail(self, code):
        self.queue.append(code)
        return "NAN"

    def ask(self, k, a):
        if k == "*IDN?":
            return "FreeHDS,HDS242S,SECRET123,0.26.0"
        if k == ":SYST:GATE:INFO?":
            return "C84015,freehds,0,1,2,3"
        if k == "SYST:ERR?":
            return f'{self.queue.pop(0)},"x"' if self.queue else '0,"No error"'
        if k.startswith(TRIG) and not (self.image and self.firmware):
            return self.fail(-241 if self.firmware else -113)
        if k == f"{TRIG}:STAT?":
            return ("OK" if self.v["CHAN2:DISP"] == "1" else "ONECHAN") + f",{self.v['DEC:I2C:SDA']}"
        if k == "TRIG:STAT?":
            if self.v["TRIG:STAT"] == "WAIT" and self.v["TRIG:SWE"] == "SING":
                if self.capture(40):
                    self.v["TRIG:STAT"] = "STOP"
            elif self.v["TRIG:STAT"] != "STOP" and self.v["TRIG:SWE"] == "NORM":
                return "TD" if self.capture(5) else "WAIT"
            return self.v["TRIG:STAT"]
        if k == "TRIG:EDGE:LEV?":
            return f"{self.pair()[0]:g}"
        if k in ("TRIG:LEV:LOW?", "TRIG:LEV:HIGH?"):
            return f"{sorted(self.pair())['HIGH' in k]:g}"
        if k.startswith(":MEASure"):
            ch = int(k[len(":MEASure:CHANnel")])
            return str((0.02 if self.loose == ch else 3.28) + 0.05 * ("MAX" in k))
        if k == "WAV:PRE?":
            _, dt, _ = self.volts(1)
            return f"0,0,8000,1,{dt},{-4000 * dt},0,0.05,0,100"
        if k == "WAV:DATA?":
            if self.rec is None and self.v["TRIG:STAT"] == "STOP":
                self.rec = self.board.pattern(), 0
            v = self.volts(int(self.v["WAV:SOUR"][-1]))[2]
            return b"#48000" + np.clip(np.round(v / 0.05 + 100), 0, 255).astype(np.uint8).tobytes() + b"\n"
        return self.v[k[:-1]]

    def put(self, k, a):
        if k in ("RUN", "STOP"):
            self.v["TRIG:STAT"] = "WAIT" if k == "RUN" else "STOP"
        elif k == "SING":
            self.v["TRIG:SWE"], self.v["TRIG:STAT"], self.rec = "SING", "WAIT", None
        elif k == "*CLS":
            self.queue.clear()
        elif (k.startswith(TRIG) or f"{k} {a}" == "TRIG:MODE I2C") and not self.image:
            self.fail(-241)
        elif k == "TRIG:EDGE:LEV":
            self.pair()[0] = self.cut(self.source(), self.pair() is self.level[self.source(), True], float(a))
        elif k == "TRIG:LEV:LOW":
            first, second = pair = self.pair()
            x = self.cut(self.source(), pair is self.level[self.source(), True], float(a))
            if x > max(first, second):
                self.fail(-222)
            else:
                pair[first >= second] = x       # the lower of the two
        elif k == "TRIG:EDGE:SOUR" and a == "CHAN2" and self.v["CHAN2:DISP"] == "0":
            self.fail(-221)
        elif k == "TRIG:MODE" and a == "I2C" and "0" in (self.v["CHAN1:DISP"], self.v["CHAN2:DISP"]):
            self.fail(-221)
        elif k.endswith("SCAL") and k != "TIM:SCAL" and self.v["TRIG:STAT"] == "STOP":
            self.fail(-221)
        elif k in self.v:
            i2c = self.i2c()
            if k.endswith("PROB"):      # software only: every volt at the tip moves with it
                ch, by = int(k[4]), float(a) / float(self.v[k])
                for ac in (False, True):
                    self.level[ch, ac][:] = [x * by for x in self.level[ch, ac]]
                for q in ("SCAL", "OFFS"):
                    self.v[f"CHAN{ch}:{q}"] = f"{float(self.v[f'CHAN{ch}:{q}']) * by:g}"
            self.v[k] = {"ON": "1", "OFF": "0"}.get(a, a) if k not in ("DEC:PROT", ":TRIG:UART:BURS") else a
            self.pick(i2c)
            if k.endswith(("SCAL", "OFFS")) and k[:3] != "TIM":
                self.cut_dc(int(k[4]))
            if k.startswith(f"{TRIG}:PATT") and not k.endswith("MASK"):
                self.v[f"{k}:MASK"] = "0" if a == "-1" else "127" if "ADDR" in k else "255"
        else:
            raise AssertionError(f"not expected: {k} {a}")

    def write(self, data, timeout_ms, response=True):
        line = data.decode().strip()
        self.lines.append(line)
        self.now += 0.003
        if self.die and len(self.lines) >= self.die[0]:
            how, self.die = self.die[1], None
            if how == "usb":
                self.dead = True
            else:
                signal.raise_signal(how)
        if self.dead:
            raise usb.core.USBError("No such device")
        k, _, a = line.partition(" ")
        if k.endswith("?"):
            r = self.ask(k, a)
            self.out.append(r if isinstance(r, bytes) else r.encode() + b"\n")
        else:
            self.put(k, a)

    def reply(self, timeout_ms):
        if self.dead:
            raise usb.core.USBError("No such device")
        if not self.out:
            raise TimeoutError
        return self.out.pop(0)

    more = reply

    def drain(self):
        if self.dead:
            raise usb.core.USBError("No such device")
        self.out.clear()

    def sleep(self, seconds):
        self.now += seconds
        if self.v["TRIG:STAT"] != "STOP" and self.v["TRIG:SWE"] == "NORM" and seconds > 0.5:
            for _ in range(20):
                self.board.pattern()

    def close(self):
        pass


@unittest.skipUnless(HOST, "needs the path of i2c_source_host")
class Bench(unittest.TestCase):
    def setUp(self):
        self.board = Board()
        self.addCleanup(self.board.end)

    def go(self, *argv, **scope):
        """(exit code, the file, what was printed); the scope is self.scope"""
        s = self.scope = Scope(self.board, **scope)
        self.found = {k: v for k, v in s.v.items()}, {k: list(v) for k, v in s.level.items()}
        real = hds25s.HDS25S
        port = types.SimpleNamespace(vid=0x2E8A, pid=0x000A, product="FreeHDS I2C source", device="x")
        find, source = ib.find_source, ib.Source
        with tempfile.TemporaryDirectory() as d, contextlib.redirect_stdout(io.StringIO()) as said, contextlib.redirect_stderr(said), \
                mock.patch.object(hds25s, "HDS25S", lambda **k: real(link=s, lock=False)), mock.patch("time.sleep", s.sleep), \
                mock.patch("time.monotonic", lambda: s.now), mock.patch.object(ib, "open_source", lambda: (
                    find([port]), source(self.board, s.sleep, self.clock))[1]):
            real_measure = ib.measure
            with mock.patch.object(ib, "measure", lambda *a, **k: real_measure(*a, sleep=s.sleep, clock=self.clock, **k)):
                out = Path(d) / "r.json"
                code = ib.main([*argv, *([] if "--check" in argv else ["--target-off"]), "--out", str(out)])
                text = out.read_text() if out.exists() else ""
        return code, json.loads(text) if text else None, said.getvalue()

    def clock(self):
        self.scope.now += 0.001     # waiting costs time even where the model answers at once
        return self.scope.now

    def given_back(self, but=()):
        s = self.scope
        same = {k: v for k, v in s.v.items() if k not in (*ALWAYS, *but)}
        self.assertEqual(same, {k: v for k, v in self.found[0].items() if k not in (*ALWAYS, *but)})
        for k, was in self.found[1].items():
            np.testing.assert_allclose(s.level[k], was, atol=1e-9, err_msg=f"channel, AC: {k}")
        self.assertEqual((self.board.open, self.board.state()), (False, "idle"))

    def failed(self, rec):
        return {r["name"] for r in rec["results"] if not r["ok"]}

    def test_all(self):
        code, rec, said = self.go()
        self.assertEqual(code, 0, said)
        n = len(ib.CASES) * 4 + 2 * len(ib.SWAPPED) + len(ib.SLOW_ONES) + 2
        self.assertEqual((len(rec["results"]), rec["failed"], rec["ended"]), (n, 0, "whole"))
        self.assertIn(f"all {n} of {n} passed", said)
        self.assertNotIn("SECRET", said + json.dumps(rec))
        self.given_back()
        self.assertFalse([c for c in self.scope.lines if c.startswith((":DEBug", "SOUR", "OUTP", "CONF", ":SYST:CLOC"))])
        # both ways round without moving a lead: the source swaps, the scope's SDA follows
        self.assertIn("swap on", self.board.lines)
        self.assertIn("DEC:I2C:SDA CHAN2", self.scope.lines)
        self.assertIn("mode opendrain", self.board.lines)

    def test_faults(self):
        """What a wrong trigger does shows in the cases that ask for it, and in no other."""
        for err, only, want in (
            ("late", ["address"], {"address"}),
            ("far", ["start", "data"], {"start", "data"}),
            ("deaf", ["start", "no-data"], set()),      # nothing triggers, the wiring's edge neither
            ("ack", ["no-address-nack", "address-ack", "address-nack"], {"no-address-nack"}),
            ("direction", ["no-read", "no-data"], {"no-read"}),
            ("spikes", ["no-spike", "no-data"], {"no-spike"}),
            ("two", ["no-two", "data-two"], {"no-two"}),
        ):
            with self.subTest(err):
                self.board = Board()
                self.addCleanup(self.board.end)
                code, rec, said = self.go("--only", *only, err=err)
                self.assertEqual(code, 1, said)
                self.given_back()
                if err == "late":       # 144 ns shows where a sample is short enough, and always at the high speeds
                    late = {r["speed"] for r in rec["results"] if not r["ok"]}
                    self.assertTrue({1000000, 3400000} <= late, said)
                elif err != "deaf":
                    self.assertEqual(self.failed(rec), want, said)
                else:
                    self.assertEqual({r["ok"] for r in rec["results"] if r["name"] == "start"}, {False}, said)

    def test_refused(self):
        for over, text in (({"image": False}, "-241"), ({"firmware": False}, "-113")):
            code, rec, said = self.go(**over)
            self.assertEqual((code, rec), (1, None))
            self.assertIn(text, said)
            self.assertFalse(self.board.lines)          # the source isn't even spoken to
            self.assertEqual(self.scope.v, self.found[0])

    def test_levels(self):
        """Every trigger level goes back whatever the type and coupling found, as the firmware sets some of them itself."""
        for mode in ("I2C", "UART", "EDGE", "RUNT"):
            for coupling in ("DC", "AC", "LFR"):
                for source in ("CHAN1", "CHAN2"):
                    with self.subTest(mode=mode, coupling=coupling, source=source):
                        self.board = Board()
                        self.addCleanup(self.board.end)
                        over = {"TRIG:MODE": mode, "TRIG:COUP": coupling, "TRIG:EDGE:SOUR": source}
                        with mock.patch.object(ib, "SPEEDS", {100000: 1e-4}):
                            code, _, said = self.go("--only", "address", **over)
                        self.assertEqual(code, 0, said)
                        self.given_back()

    def test_level_lost(self):
        """A level the scope won't take back is told, and the run fails."""
        with mock.patch.object(Scope, "cut", lambda s, ch, ac, x, cut=Scope.cut: cut(s, ch, ac, x) if x != 16 else 15.2):
            code, rec, _ = self.go("--only", "address", **{"TRIG:EDGE:SOUR": "CHAN1"})
        self.assertEqual(code, 1)
        self.assertIn("not given back: CH2's DC trigger levels are 15.2 and 24 V, were 16 and 24", rec["ended"])

    def test_driven_only_when_safe(self):
        """No line is driven without --target-off, nor while one of them doesn't rest high."""
        said = io.StringIO()
        with contextlib.redirect_stderr(said), mock.patch.object(hds25s, "HDS25S", side_effect=AssertionError("opened")):
            self.assertEqual(ib.main([]), 1)
        self.assertIn("--target-off", said.getvalue())
        self.assertIn("debug target", said.getvalue())
        for low, over in ((True, {}), (False, {"loose": 1}), (False, {"loose": 2})):
            with self.subTest(low=low, **over):
                self.board = Board()
                self.addCleanup(self.board.end)
                self.board.low = low
                code, rec, said = self.go("--only", "start", **over)
                self.assertEqual((code, rec["results"]), (1, []))
                self.assertIn("nothing was driven", rec["ended"])
                self.assertIn("SWDIO", rec["ended"])
                self.assertNotIn("run", self.board.lines)
                self.given_back()

    def test_waiting_alone(self):
        """Checks that must wait bring one that must trigger, which a dead trigger fails."""
        code, rec, said = self.go("--only", "no-less", "no-greater")
        self.assertEqual((code, [r["name"] for r in rec["results"][:3]]), (0, ["start", "no-less", "no-greater"]), said)
        for err, only, bad in (("deaf", ["no-data"], {"start"}), ("edges", ["no-less", "no-greater"], {"no-less", "no-greater"})):
            self.board = Board()
            self.addCleanup(self.board.end)
            code, rec, said = self.go("--only", *only, err=err)
            self.assertEqual((code, self.failed(rec)), (1, bad), said)

    def test_wiring(self):
        for over, text in (({"swapped": True}, "wrong way round"),):
            with self.subTest(text):
                self.board = Board()
                self.addCleanup(self.board.end)
                code, rec, said = self.go("--only", "start", **over)
                self.assertEqual((code, rec["results"]), (1, []))
                self.assertIn(text, said)
                self.assertIn("SWDIO", said)
                self.given_back()

    def test_cut_short(self):
        """Ctrl-C, a kill and the scope unplugged, at places all through a run."""
        self.go("--only", "start", "no-data", "uart")
        whole = len(self.scope.lines)
        places = range(2 * len(ib.KEYS) + 10, whole - 3 * len(ib.KEYS) - 40, 23)     # past kept()'s reads, before it gives back
        self.assertGreater(len(places), 8)
        for at in places:
            for how in (signal.SIGINT, signal.SIGTERM, "usb"):
                with self.subTest(at=at, how=how):
                    self.board = Board()
                    self.addCleanup(self.board.end)
                    code, rec, said = self.go("--only", "start", "no-data", "uart", die=(at, how))
                    self.assertEqual(code, 1, said)
                    self.assertEqual((self.board.open, self.board.state()), (False, "idle"))
                    if how == "usb":
                        self.assertIn("TRIG:EDGE:SOUR CHAN2", said)
                    else:
                        self.assertEqual(rec["ended"], "stopped by hand")
                        self.given_back()
        self.assertEqual(signal.getsignal(signal.SIGINT), signal.default_int_handler)

    def test_source_gone(self):
        """The board unplugged in the middle: the scope still gets everything back."""
        self.go("--only", "start")
        self.board = Board()
        self.addCleanup(self.board.end)
        real, n = self.board.write, [0]

        def write(data):
            n[0] += 1
            self.board.cut = n[0] > 20
            real(data)

        self.board.write = write
        code, rec, said = self.go("--only", "start")
        self.assertEqual(code, 1)
        self.assertIn("the board is gone", rec["ended"])
        self.board.cut, self.board.write = False, real
        self.board.talk("stop")
        self.board.talk("pattern", lambda r: True)
        self.given_back()

    def test_limit(self):
        with mock.patch.object(ib, "LIMIT_S", 5.0), mock.patch.object(ib.measure, "__defaults__", (5.0, *ib.measure.__defaults__[1:])):
            code, rec, said = self.go()
        self.assertEqual((code, rec["ended"]), (1, "the time limit of the whole run is over"))
        self.given_back()

    def test_one_channel(self):
        """CH2 found off, the trigger on CH1: its hidden level goes back too."""
        code, _, said = self.go("--only", "edge", **{"CHAN2:DISP": "0", "TRIG:EDGE:SOUR": "CHAN1", "TRIG:MODE": "EDGE"})
        self.assertEqual(code, 0, said)
        self.given_back()

    def test_check(self):
        code, rec, said = self.go("--check")
        self.assertEqual((code, rec), (0, None), said)
        self.assertEqual({c for c in self.scope.lines if "?" not in c}, {"*CLS"})
        self.assertEqual(self.board.lines, ["id", "stop", "status", "status"])
        code, _, said = self.go("--check", loose=2)
        self.assertEqual(code, 1)
        self.assertIn("CH2     0.02 to 0.07 V: not SCL, GP12 at rest", said)


class Alone(unittest.TestCase):
    def test_find(self):
        P = types.SimpleNamespace
        src, probe = P(vid=0x2E8A, pid=10, product=ib.SOURCE, device="a"), P(vid=0x2E8A, pid=12, product="x", device="b")
        other = P(vid=0x2E8A, pid=10, product="Pico", device="c")
        self.assertEqual(ib.find_source([probe, other, src]), "a")
        for ports, text in (([src, src], "2 boards"), ([probe], "still runs"), ([other], "no board"), ([], "no board")):
            with self.assertRaisesRegex(hds25s.HDS25SError, text):
                ib.find_source(ports)

    def test_sent(self):
        self.assertRegex("S50W+ 5A+P", f"^(?:{ib.sent('S50W+ #+P')})$")
        self.assertEqual(ib.sent("S50W+ ~40 12+ ^D34+P").replace("\\", ""), "S50W+ 12+ 34+P")

    def test_commands(self):
        got = ib.Want("DATA", 0x50, data=0x30, data_mask=0xF0).commands()
        self.assertLess(got.index(f"{TRIG}:PATT:DATA 48"), got.index(f"{TRIG}:PATT:DATA:MASK 240"))
        self.assertIn(f"{TRIG}:PATT:DATA2 -1", got)
        self.assertIn(f"{TRIG}:BYTE ANY", got)

    def test_names(self):
        """Every name the bench uses is in this scope's documented commands, once the firmware's branch is here."""
        text = (Path(__file__).resolve().parents[1] / "docs/scpi.md").read_text(encoding="utf-8")
        if ":TRIGger:I2C" not in text:
            self.skipTest("docs/scpi.md has no I2C trigger yet")
        for word in ("TYPE", "PATTern:ADDRess", "DIRection", "PATTern:DATA", "PATTern:DATa2", "QUALifier", "BYTE", "ACKNowledge", "STATus"):
            self.assertIn(f":TRIGger:I2C:{word}", text)


if __name__ == "__main__":
    unittest.main()
