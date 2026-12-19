#!/usr/bin/env python3
"""Behavioural stand-in for the HDS25S FPGA's registers, used by fpgaemu.py. Not a model of the bitstream.

It remembers what the firmware writes and answers reads with just enough to keep the stock app moving:
the ready flag, and whatever `answers` holds (register -> value or callable(model, site)). Everything
here is an assumption made to drive the firmware down its paths; docs/re/fpga-registers.md says which
answers were chosen and why. Register indexes are the FPGA's (0x00-0xFF), not table entries.
"""


import math


class Fpga:
    def __init__(self):
        self.regs = {}
        # 0x49 FPGA ready; 0x3B readout data ready; 0x4A display update done; 0x4E deep-read mode ready
        # 0x3E stopped: follows the run/stop command in 0x2D (a single capture ending is not modelled)
        self.answers = {0x49: 1, 0x3B: 1, 0x4A: 1, 0x4E: 1, 0x4B: self.sample, 0x4C: self.sample,
                        0x3E: self.stopped}
        self.reads = {}
        self.n = 0

    def write(self, reg, value):
        self.regs[reg] = value
        if reg == 0x3A and value == 1:  # readout request: restart the sample stream
            self.n = 0

    def stopped(self, model, site):
        return self.regs.get(0x2D, 0)

    def sample(self, model, site):
        """Test pattern on the sample registers: a sine, 100 counts peak, 150 reads per cycle."""
        self.n += 1
        return int(round(100 * math.sin(2 * math.pi * (self.n - 1) / 150))) & 0xFF

    def read(self, reg, site):
        self.reads[reg] = self.reads.get(reg, 0) + 1
        a = self.answers.get(reg, 0)
        return a(self, site) if callable(a) else a
