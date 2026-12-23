"""tools/gw_build.py's check of a pin file: it must refuse every way a ball could be driven against the board."""
import hashlib
import re
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import gw_build  # noqa: E402


class Pins(unittest.TestCase):
    def setUp(self):
        self.good = gw_build.pin_file()

    def bad(self, text, why):
        self.assertIn(why, " ".join(gw_build.check_pins(text)))

    def test_traced_file(self):
        self.assertEqual(gw_build.check_pins(self.good), [])
        self.assertGreater(len(gw_build.ports()), 70)

    def test_pins_adc(self):
        """constraints/pins.adc is balls.csv with stock's settings, line for line."""
        text = (gw_build.GW / "constraints/pins.adc").read_text()
        self.assertEqual("".join(x for x in text.splitlines(True) if not x.startswith("#")), self.good)
        self.assertEqual(gw_build.check_pins(text), [])

    def test_only_a_stage_gets_a_bitstream(self):
        """pins.adc names every ball, so what may be loaded hangs on the top: one that may drive any group never is."""
        for top, t in gw_build.TOPS.items():
            self.assertEqual(t["stage"] is None, t["drive"] is None, f"{top}: a stage's top names the ports it drives")
        tcl = (gw_build.GW / "build.tcl").read_text()
        self.assertIn("set pins [expr {[file exists constraints/pins.adc] && $loadable}]", tcl)
        self.assertIn("if {$pins} {\n    bitgen ", tcl)
        self.assertEqual(tcl.count("bitgen"), 1)
        keep = gw_build.OUT, gw_build.TOP, gw_build.LEVELS
        with tempfile.TemporaryDirectory() as d:
            try:
                gw_build.OUT, gw_build.TOP = Path(d), "fh_top"
                work, _ = gw_build.stage(0)
                self.assertIn("\nset loadable 0\n", (work / "sources.tcl").read_text())
            finally:
                gw_build.OUT, gw_build.TOP, gw_build.LEVELS = keep

    def test_refusals(self):
        line = next(x for x in self.good.splitlines(True) if "{ fe_att[0] }" in x)
        self.bad(self.good.replace(line, ""), "fe_att[0]: no ball")
        self.bad(self.good + line, "port fe_att[0] twice")
        self.bad(self.good.replace("LOCATION = K3;", "LOCATION = H1;"), "ball H1 twice")
        self.bad(self.good.replace("LOCATION = K3;", "LOCATION = J4;"), "on J4, where stock has out adc_route[0]")
        self.bad(self.good.replace("LOCATION = K3;", "LOCATION = R3;"), "on R3, where stock has nothing")
        self.bad(self.good + "set_pin_assignment { more } { LOCATION = J4; }\n", "more: no such port")
        self.bad(self.good + "set_pin_assignment broken\n", "isn't understood")

    def test_bench_top(self):
        """The later stages' top drives the open groups' outputs and the bus's data, keeps stock's settings on them and
        takes stock's levels as pulls elsewhere; drivers.py, which gateware.py write asks, opens the same groups."""
        sys.path.insert(0, str(gw_build.ROOT / "tools/re/fabric"))
        import drivers
        gw_build.TOP = "fh_bench_top"
        try:
            drive = gw_build.TOPS["fh_bench_top"]["drive"]
            self.assertEqual(sorted(drive), sorted(("bus_d", *drivers.OPENED)))
            out = {p for p, way in gw_build.ports().items() if way == "out"}
            self.assertEqual({p.split("[")[0] for p in out}, set(drivers.OPENED))
            self.assertEqual({r["ball"] for r in gw_build.traced() if r["signal"] in out},
                             drivers.signal_balls(drivers.OPENED))
            own = gw_build.own_lines(self.good)
            self.assertEqual(own, self.good)
            self.assertEqual(gw_build.check_pins(own), [])
            levels = {r["ball"]: {"signal": r["signal"], "stock": r["direction"], "level": "1", "pull": "PULLUP"}
                      for r in gw_build.traced()}
            text, bad = gw_build.with_pulls(own, levels)
            self.assertEqual(bad, [])
            line = {x.split()[2]: x for x in text.splitlines() if x.startswith("set_pin")}
            self.assertIn(line["lcd_clk"] + "\n", own)
            gw_build.TOPS["fh_bench_top"]["drive"] = ("bus_d",)
            self.bad(own, "lcd_clk: fh_bench_top drives only")
        finally:
            gw_build.TOPS["fh_bench_top"]["drive"] = ("bus_d", *gw_build.PANEL, *gw_build.SOUND, *gw_build.ADC,
                                                         *gw_build.FRONT, *gw_build.RELAYS, *gw_build.ROUTE,
                                                         *gw_build.GEN)
            gw_build.TOP = "fh_top"

    def test_bus_top(self):
        """Stage 2's top takes its own ports' lines of the full file, and drives only the bus's data."""
        full = self.good
        gw_build.TOP = "fh_bus_top"
        try:
            own = gw_build.own_lines(full)
            self.assertEqual(gw_build.check_pins(own), [])
            self.assertEqual(own.count("set_pin_assignment"), len(gw_build.ports()))
            self.assertEqual({w for p, w in gw_build.ports().items() if not p.startswith("bus_d")}, {"in"})
            # every ball stock uses has a port here, so none is left to TD's pull-up; stock's outputs are inputs.
            # fh_top has the same ports, so the full file's lines are all taken
            self.assertEqual(own, full)
            self.assertEqual(own.count("{ meter["), 2)
            self.bad(full.replace(next(x for x in full.splitlines(True) if "{ meter[0] }" in x), ""),
                     "meter[0]: no ball")
            self.bad(full + "set_pin_assignment { more } { LOCATION = R3; }\n", "more: no such port")
            swapped = own.replace("= K3;", "= @;").replace("= C3;", "= K3;").replace("= @;", "= C3;")
            self.bad(swapped, "fe_att[0] (in) on C3, where stock has out fe_att[1]")
            gw_build.TOPS["fh_bus_top"]["drive"] = ()
            self.bad(own, "bus_d[0]: fh_bus_top drives only")
        finally:
            gw_build.TOPS["fh_bus_top"]["drive"] = ("bus_d",)
            gw_build.TOP = "fh_top"


# Balls stock's gateware uses that fh_top may leave without a port, each with its reason. Empty on purpose: a ball
# without one takes TD's pull-up, not stock's level or signal (T13 and T14, the meter's, were missing until 2026-12-18)
NO_PORT = {}
LEVELS = Path(__file__).resolve().parents[1] / "out/fabric/stock-levels.csv"
STOCK_IMAGE = Path(__file__).resolve().parents[1] / "out/pinmap/fpga-V8.bin"


class StockBalls(unittest.TestCase):
    """fh_top has a port, in stock's direction, on every ball stock's gateware uses (balls.csv, from the trace)."""

    def test_every_ball_has_a_port(self):
        ports = gw_build.ports()
        missing = [f"{r['ball']} ({r['direction']} {r['signal']}): " +
                   (f"fh_top's port is {ports[r['signal']]}" if r["signal"] in ports else "no port in fh_top")
                   for r in gw_build.traced() if r["ball"] not in NO_PORT and ports.get(r["signal"]) != r["direction"]]
        self.assertEqual(missing, [], "stock uses these balls; give fh_top a port or NO_PORT a reason")

    def test_exceptions_hold(self):
        """Each exception is a ball of balls.csv that still has no port, and says why."""
        ports, rows = gw_build.ports(), {r["ball"]: r for r in gw_build.traced()}
        for ball, why in NO_PORT.items():
            self.assertIn(ball, rows)
            self.assertNotIn(rows[ball]["signal"], ports, f"{ball} has a port now: drop its exception")
            self.assertGreater(len(why), 20)

    def test_trace_has_no_other_ball(self):
        """With the trace's levels file (out/, not in git): balls.csv holds every ball stock uses but configuration."""
        if not LEVELS.exists():
            self.skipTest(f"{LEVELS} not made (tools/re/fabric/stocklevels.py)")
        sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "gateware/pinmap"))
        import balls
        rows = {r["ball"]: r for r in gw_build.traced()}
        used = gw_build.read_levels(LEVELS)
        self.assertEqual(sorted(b for b in used if b not in rows and b not in balls.CONFIG), [])
        self.assertEqual([b for b, r in used.items() if b in rows and r["stock"] != rows[b]["direction"]], [])

    def test_stock_io_from_image(self):
        """gw_build's table of stock's pads is what fpgaio reads from stock's V8 image (out/, not in git)."""
        if not STOCK_IMAGE.exists():
            self.skipTest(f"{STOCK_IMAGE} not there (docs/gateware-pinmap.md)")
        self.assertEqual(hashlib.sha256(STOCK_IMAGE.read_bytes()).hexdigest(), gw_build.REF_SHA)
        balls = gw_build.read_image(STOCK_IMAGE)
        wrong = []
        for r in gw_build.traced():
            got, io = balls[r["ball"]], gw_build.stock_io(r["ball"], r["direction"])
            if got["direction"] != gw_build.IMAGE_WAY[r["direction"]] or got["pull"] != io["pull"]:
                wrong.append(f"{r['ball']}: {got['direction']} {got['pull']}")
            wrong += [f"{r['ball']} {k}: {got[k]}" for k in ("standard", "drive", "slew")
                      if set(got[k]) != (io[k] or set())]
        self.assertEqual(wrong, [])


def area_row(port, way, ball, drive="8", pull="NONE", std="LVCMOS33"):
    """A line of route.area's detailed IO report."""
    return f"  {port:>12}  {way:>9}  {ball:>6}  {std:>10}  PAD  {drive:>6}  {pull:>8}  NONE  NONE  \n"


def fake_area(pins):
    """route.area as TD writes it for a pin file whose settings it kept."""
    way = gw_build.ports()
    rows = ""
    for port, a in gw_build.pin_attrs(pins).items():
        kind = {"in": "INPUT", "out": "OUTPUT", "inout": "INOUT"}[way[port]]
        rows += area_row(port, kind, a["LOCATION"], "N/A" if kind == "INPUT" else a.get("DRIVESTRENGTH", "8"),
                         a.get("PULLTYPE", "PULLUP"), a["IOSTANDARD"])
    return "Detailed IO Report\n\n     Name  Direction  Location  IOStandard  IOType  DriveStrength  PullType  " \
           "PackReg  DiffResistor\n" + rows


class ImageIO(unittest.TestCase):
    """The image's I/O against stock's: route.area on every build, the bitstream read back when there is one."""

    def setUp(self):
        self.pins = gw_build.pin_file()
        self.area = fake_area(self.pins)

    def bad(self, why, area=None, pins=None):
        self.assertIn(why, " | ".join(gw_build.io_checks(self.area if area is None else area,
                                                         self.pins if pins is None else pins)))

    def test_traced_file(self):
        self.assertEqual(len(gw_build.area_pads(self.area)), len(gw_build.ports()))
        self.assertEqual(gw_build.io_checks(self.area, self.pins), [])
        self.assertIn("SLEWRATE = FAST", next(x for x in self.pins.splitlines() if "{ adc_clk_a }" in x))

    def test_route_report_refusals(self):
        def edit(port, **change):
            line = next(x for x in self.area.splitlines(True) if re.match(rf"\s+{re.escape(port)}\s", x))
            old = gw_build.area_pads(line)[port]
            kind = {"in": "INPUT", "out": "OUTPUT", "inout": "INOUT"}[change.get("way", old["way"])]
            return self.area.replace(line, area_row(port, kind, change.get("ball", old["ball"]),
                                                    change.get("drive", old["drive"]), change.get("pull", old["pull"]),
                                                    change.get("std", old["standard"])))
        self.bad("fe_att[0] on K3: drive 4, stock's 8", edit("fe_att[0]", drive="4"))
        self.bad("gen_off on E6: LVCMOS25, stock's LVCMOS33/LVTTL33", edit("gen_off", std="LVCMOS25"))
        self.bad("gen_off on E6: pull PULLDOWN, stock's NONE", edit("gen_off", pull="PULLDOWN"))
        self.bad("adc_a[0] on H1: out after routing, stock's is in", edit("adc_a[0]", way="out"))
        self.bad("buzzer on R3: a configuration or JTAG ball", edit("buzzer", ball="R3"))
        self.bad("buzzer on R3: a ball stock doesn't use", edit("buzzer", ball="R3"))
        self.bad("buzzer on K3: stock's fe_att[0]", edit("buzzer", ball="K3"))
        self.bad("buzzer: no pad in route.area", self.area.replace(
            next(x for x in self.area.splitlines(True) if " buzzer " in x), ""))
        self.bad("odd: a pad in route.area, but no port", self.area + area_row("odd", "INPUT", "T3", "N/A", "PULLUP"))
        self.bad("odd on T3: a configuration or JTAG ball", self.area + area_row("odd", "INPUT", "T3", "N/A"))

    def test_slew_refusals(self):
        line = next(x for x in self.pins.splitlines(True) if "{ buzzer }" in x)
        self.bad("buzzer on R12: slew FAST in the pin file, stock's SLOW",
                 pins=self.pins.replace(line, line.replace("SLOW", "FAST")))
        line = next(x for x in self.pins.splitlines(True) if "{ bus_d[3] }" in x)
        self.bad("bus_d[3] on F15: slew not set", pins=self.pins.replace(line, line.replace(" SLEWRATE = SLOW;", "")))
        line = next(x for x in self.pins.splitlines(True) if "{ adc_clk_b }" in x)
        self.assertEqual(gw_build.io_checks(self.area, self.pins.replace(line, line.replace("FAST", "MED"))), [])

    def test_bus_top(self):
        """Stage 2's image listens on stock's outputs: inputs there pass, its pulls are check_pulls' job."""
        gw_build.TOP = "fh_bus_top"
        try:
            levels = {r["ball"]: level(r["ball"], r["direction"], "0" if r["direction"] == "out" else "-", "PULLUP")
                      for r in gw_build.traced()}
            pins, bad = gw_build.with_pulls(gw_build.own_lines(self.pins), levels)
            self.assertEqual(bad, [])
            self.assertEqual(gw_build.io_checks(fake_area(pins), pins), [])
            self.assertIn("bus_d[0] on C15: in after routing, stock's is inout", " ".join(gw_build.io_checks(
                fake_area(pins).replace("INOUT", "INPUT"), pins)))
        finally:
            gw_build.TOP = "fh_top"

    def image(self):
        """fpgaio.decode's reading of a bitstream made from the traced pin file as written."""
        way = {"in": "in", "out": "out", "inout": "in/out"}
        balls = {b: dict(direction="unused", pull="PULLUP", standard=[], drive=[], slew=[])
                 for b in ("A1", "R3", "T3", "P10")}
        for port, a in gw_build.pin_attrs(self.pins).items():
            balls[a["LOCATION"]] = dict(direction=way[gw_build.ports()[port]], pull=a["PULLTYPE"],
                                        standard=["LVCMOS33", "LVTTL33"], drive=[a.get("DRIVESTRENGTH", "")][:1],
                                        slew=[a.get("SLEWRATE", "")][:1])
        return balls

    def test_bitstream(self):
        balls = self.image()
        self.assertEqual(gw_build.image_io(balls, self.pins), [])
        self.assertEqual(gw_build.bit_checks_balls(balls, self.pins, None), [])

        def bad(why, ball, **change):
            changed = dict(balls, **{ball: dict(balls[ball], **change)})
            got = gw_build.image_io(changed, self.pins) + gw_build.bit_checks_balls(changed, self.pins, None)
            self.assertIn(why, " | ".join(got))
        bad("gen_off on E6: in/out in the bitstream, not out", "E6", direction="in/out")
        bad("gen_off on E6: drive 4 in the bitstream, stock's 8", "E6", drive=["4"])
        bad("gen_off on E6: slew FAST in the bitstream, stock's SLOW", "E6", slew=["FAST"])
        bad("adc_clk_a on H3: slew SLOW in the bitstream, stock's FAST/MED", "H3", slew=["SLOW"])
        bad("gen_off on E6: standard LVCMOS18 in the bitstream", "E6", standard=["LVCMOS18"])
        bad("T3: in, though the pin file doesn't name it", "T3", direction="in")
        bad("R3 (unused): pull NONE in the bitstream, not PULLUP", "R3", pull="NONE")
        bad("E6 (gen_off): pull PULLUP in the bitstream, not NONE", "E6", pull="PULLUP")


def level(ball, stock, level, pull="NONE", how="steady"):
    return {"ball": ball, "signal": "", "stock": stock, "pull": pull, "level": level, "how": how, "high": "",
            "note": ""}


def line(port, ball, pull="PULLUP"):
    return f"set_pin_assignment {{ {port} }} {{ LOCATION = {ball}; IOSTANDARD = LVCMOS33; PULLTYPE = {pull}; }}\n"


class Pulls(unittest.TestCase):
    """Stage 2's image gives each ball it only listens to the pull of the level stock's gateware gives it."""

    def setUp(self):
        self.levels = {r["ball"]: r for r in (
            level("A1", "out", "1"), level("A2", "out", "0"), level("A3", "out", "float", "NONE", "tri-stated"),
            level("A4", "in", "-", "PULLUP", "input"), level("A5", "out", "0", how="clock"),
            level("A6", "inout", "-", "PULLUP", "input"), level("A7", "out", "0", how="write"),
            level("B1", "in", "-", "PULLUP", "input"))}
        self.text = (line("high", "A1") + line("low", "A2") + line("floating", "A3", "PULLDOWN") +
                     line("adc_a[0]", "A4", "NONE") + line("clock", "A5") + line("bus_d[0]", "A6", "PULLUP") +
                     line("bus_ne", "A2", "PULLUP").replace("A2", "A7") + "# a comment\n")

    def pulls(self, text=None, levels=None):
        out, bad = gw_build.with_pulls(self.text if text is None else text, levels or self.levels)
        return gw_build.pin_pulls(out), bad

    def test_selection(self):
        got, bad = self.pulls()
        self.assertEqual(bad, [])
        self.assertEqual(got, {"high": "PULLUP", "low": "PULLDOWN", "floating": "NONE", "adc_a[0]": "PULLUP",
                               "clock": "PULLDOWN", "bus_d[0]": "PULLUP", "bus_ne": "PULLUP"})

    def test_bus_top(self):
        """The whole traced file: each ball of a levels table of balls.csv's gets its pull, the bus keeps its own."""
        levels = {r["ball"]: level(r["ball"], r["direction"], "0" if r["direction"] == "out" else "-", "PULLUP")
                  for r in gw_build.traced()}
        gw_build.TOP = "fh_bus_top"
        try:
            got, bad = self.pulls(gw_build.own_lines(gw_build.pin_file()), levels)
            self.assertEqual(bad, [])
            self.assertEqual(set(got), set(gw_build.ports()))
            self.assertEqual({p for p, w in got.items() if w == "PULLUP"},
                             {p for p in got if p.split("[")[0] in gw_build.OWN_PULL + ("adc_a", "adc_b")})
        finally:
            gw_build.TOP = "fh_top"

    def test_refusals(self):
        _, bad = self.pulls(self.text + line("odd", "C9"))
        self.assertIn("odd on C9: stock's levels file doesn't have this ball", bad)
        levels = dict(self.levels, A1=level("A1", "out", "?"))
        self.assertIn("high on A1: no pull for stock's level '?' (steady)", self.pulls(levels=levels)[1])
        _, bad = self.pulls(self.text.replace(line("low", "A2"), ""))
        self.assertEqual(len(bad), 1)
        self.assertIn("A2 (not in balls.csv): stock gives it 0 (out), but no port", bad[0])
        self.assertEqual(gw_build.bus_pulls(self.text), [])
        self.assertEqual(gw_build.bus_pulls(line("bus_ne", "A7", "PULLDOWN") + line("clk_10m", "A8", "NONE")),
                         ["bus_ne: the bus is pulled up, not PULLDOWN"])   # the clock keeps its own
        # a ball stock pulls up may stay unused: TD's default pull-up is the same
        self.assertEqual(self.pulls(self.text.replace(line("adc_a[0]", "A4", "NONE"), ""))[1], [])

    def test_levels_file(self):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / "levels.csv"
            with self.assertRaises(SystemExit) as e:
                gw_build.read_levels(path)
            self.assertIn("stocklevels.py", str(e.exception))
            body = "ball,signal,stock,pull,level,how,high,note\nA1,x,out,NONE,1,steady,,\n"
            path.write_text(f"# fpga-V8.bin sha256 {gw_build.STOCK_SHA}: by hand\n" + body)
            self.assertEqual(gw_build.read_levels(path)["A1"]["level"], "1")
            for head in ("# fpga-V6.1.0.bin sha256 " + "0" * 64 + "\n", ""):   # another image's levels, or no header
                path.write_text(head + body)
                with self.assertRaises(SystemExit) as e:
                    gw_build.read_levels(path)
                self.assertIn(f"not made from stock's {gw_build.STOCK} image", str(e.exception))
            path.write_text("ball,level\nA1,1\n")
            with self.assertRaises(SystemExit):
                gw_build.read_levels(path)

    def test_route_report(self):
        """TD's pad report against the pin file: a pad with another pull, or none at all, fails the build."""
        area = ("     Name        Direction    Location    IOStandard    IOType    DriveStrength    PullType"
                "     PackReg     DiffResistor  \n"
                "   adc_a[0]        INPUT         A4        LVCMOS33      PAD           N/A          PULLUP       DDRX1"
                "          NONE      \n"
                "     high          INPUT         A1        LVCMOS33      PAD           N/A          PULLUP       NONE"
                "           NONE      \n"
                "     low           INPUT         A2        LVCMOS33      PAD           N/A          PULLUP       NONE"
                "           NONE      \n"
                "   bus_d[0]        INOUT         A6        LVCMOS33      PAD            8           PULLUP"
                "       IREG;OREG      NONE      \n")
        got = gw_build.pad_pulls(area)
        self.assertEqual(got, {"adc_a[0]": "PULLUP", "high": "PULLUP", "low": "PULLUP", "bus_d[0]": "PULLUP"})
        want = {"adc_a[0]": "PULLUP", "high": "PULLUP", "low": "PULLDOWN", "bus_d[0]": "PULLUP", "clock": "PULLDOWN"}
        self.assertEqual(gw_build.check_pulls(want, got), ["clock: pull missing: no pad in route.area, not PULLDOWN",
                                                           "low: pull PULLUP in route.area, not PULLDOWN"])
        self.assertEqual(gw_build.check_pulls({}, got), ["the pin file asks for no pull at all"])


class PinmapPulls(unittest.TestCase):
    """The pin mapping gateware (gateware/pinmap/balls.py): every ball it doesn't drive pulled as stock holds it."""

    def setUp(self):
        sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "gateware/pinmap"))
        import balls
        self.b = balls
        names = balls.balls()
        self.bus, self.high, self.low, self.free = names[0], names[40], names[41], names[42]
        self.levels = {r["ball"]: r for r in (
            level(self.bus, "inout", "-", "PULLUP", "input"), level(self.high, "out", "1"),
            level(self.low, "out", "0", how="clock"), level(self.free, "out", "float", "NONE", "tri-stated"),
            level("M14", "out", "0"))}
        for r in gw_build.traced():   # every traced ball needs a row: the rest as inputs stock pulls up
            self.levels.setdefault(r["ball"], level(r["ball"], "in", "-", "PULLUP", "input"))

    def test_selection(self):
        pull, bad = self.b.pulls(self.levels)
        self.assertEqual(bad, [])
        at = dict(zip(self.b.balls(), pull))
        self.assertEqual([at[x] for x in (self.bus, self.high, self.low, self.free)],
                         ["PULLUP", "PULLUP", "PULLDOWN", "NONE"])
        self.assertEqual({p for x, p in at.items() if x not in self.levels}, {"PULLUP"}, "unused by stock: pulled up")
        self.assertEqual(self.b.rests(pull)[40:43], "UDF")
        pins = self.b.pin_file(pull, self.levels)
        self.assertIn("{ held } { LOCATION = M14; IOSTANDARD = LVCMOS33; PULLTYPE = PULLDOWN; }", pins)
        self.assertEqual(pins.count("set_pin_assignment"), len(self.b.balls()) + 1)
        self.assertIn(f"LOCATION = {self.low}; IOSTANDARD = LVCMOS33; PULLTYPE = PULLDOWN;", pins)

    def test_refusals(self):
        short = {b: x for b, x in self.levels.items() if b != "T14"}
        self.assertIn("T14: a traced ball (constraints/balls.csv) with no levels row", self.b.pulls(short)[1])
        bad = self.b.pulls(dict(self.levels, **{self.bus: level(self.bus, "out", "0")}))[1]
        self.assertIn(f"{self.bus}: a likely bus ball, but stock gives it PULLDOWN rather than a pull-up", bad)
        bad = self.b.pulls(dict(self.levels, T3=level("T3", "out", "0")))[1]
        self.assertIn("T3: stock gives it 0, but it is a configuration or JTAG ball", bad)
        self.assertIn("2 balls stock holds that the map leaves out (M14 T3), not 1", " ".join(bad))
        levels = dict(self.levels)
        del levels["M14"]
        self.assertIn("0 balls stock holds that the map leaves out", " ".join(self.b.pulls(levels)[1]))
        bad = self.b.pulls(dict(self.levels, **{self.high: level(self.high, "out", "?")}))[1]
        self.assertIn(f"{self.high}: no pull for stock's level '?' (steady)", bad)


class Judge(unittest.TestCase):
    """stocklevels.py's reading of a ball's levels over the run."""

    def test_judge(self):
        sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools/re/fabric"))
        import stocklevels
        j = stocklevels.judge
        self.assertEqual(j([1] * 8)[:2], (1, "steady"))
        self.assertEqual(j([0, 0, 1, 1, 1, 1, 1, 1])[:2], (1, "settles"))
        self.assertEqual(j(([1] * 7 + [0]) * 4)[:2], (1, "mostly"))
        self.assertEqual(j([0, 1] * 8)[:2], (0, "clock"))
        self.assertEqual(j([0.5] * 8)[:2], (0, "clock"))     # a DDR pad giving both levels each clock


if __name__ == "__main__":
    unittest.main()
