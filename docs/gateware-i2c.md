# I2C trigger

An I2C trigger in the FPGA, beside the UART one, and what it takes: tried on 2026-12-25 on branch `i2c-trial`, in the design since that day, with [CIC2](gateware-cic.md) beside it.
**It works on a scope** ([bench run](#on-a-scope), an HDS242S); no released image has it yet.

## What it triggers on

SDA and SCL on CH1 and CH2, either way round, sampled at 125 MS/s each whatever the timebase. 10 kHz to 1 MHz; 3.4 MHz came free (SCL high for 64 ns).

| Type | Triggers on | With |
|---|---|---|
| START | every START, repeated ones too | |
| STOP | every STOP | |
| Repeated START | a START with no STOP since the last one | |
| Address | an address byte | 7-bit address, any of its bits left open; read, write or either; acknowledged, not, or either |
| Data | a data byte | the address and direction before it; =, not =, < or > a value, with a mask; the Nth byte after the address or any; acknowledged or not; the byte before it too |
| Any byte | an address or a data byte | the acknowledge: "missing" is the usual use |

By setting alone that gives all thirteen types of Keysight's 4000X (programmer's guide 07.66, page 1017): an address nobody answers, write data refused, any missing acknowledge, address plus data,
an EEPROM's read (address `1010xxx`), two data bytes, and a write to a 10-bit address with its first data byte (address `11110xx`, then the low address and the data as the two bytes).

- **A missing acknowledge ends every read**: the master refuses the last byte on purpose. To see faults only, ask for the address's, or for writes'.
- **Left out:** data after a 10-bit read's address (only its two high bits can be asked for), longer patterns than two bytes, SMBus's checksum and time limit.

**It means what the decoder means** (`src/decode/i2c.c`): bits at SCL's rises, the first byte after any START is the address, SDA's edges while SCL is high are START and STOP, a START inside a byte
drops that byte. Three differences, all to the trigger's side: it leaves out spikes up to 40 ns on either line, it doesn't take a START or STOP when SCL falls within 56 ns of it (lines that fall
together; the I2C standard's shortest hold time is *likely* 160 ns, at 3.4 MHz: from memory, not looked up), and it sees 125 MS/s where the decoder has the record's points.

## The numbers

TD, the whole image (`fh_bench_top`), of 4,900 slices of a kind; the limit is 90 %, 4,410. Means of the builds.

| | v0.25.0 | CIC2 alone | I2C alone | I2C and CIC2 |
|---|---|---|---|---|
| Builds (seeds) | 3 (0-2) | 6 | 4 (0-3) | 6 (0-5) |
| LUTs | 14,537 | 14,666 | 14,662 | 14,812 |
| Registers | 10,852 | 10,989 | 10,891 | 11,046 |
| Slices | 4,245 (86.6 %) | 4,293 (87.6 %) | 4,274 (87.2 %) | 4,309 (87.9 %) |
| from, to | 4,229 to 4,273 | 4,249 to 4,341 | 4,235 to 4,307 | 4,293 to 4,337 |
| Left to 90 % | 165 | 117 | 136 | 101 |
| Setup slack, ns, by seed | 0.124, 0.137, 0.116 | 0.006, 0.132, 0.111 (0-2) | 0.026, 0.166, 0.117, 0.106 | **-0.012, -0.284**, 0.109, **-1.661, -0.131**, 0.105 |
| Met 125 MHz | 3 of 3 | 6 of 6 | 4 of 4 | **2 of 6** |

- **I2C costs about 125 LUTs and 30 slices**, a third of what UART took, as it shares UART's receiver. Seeds alone move the slices by 40 to 90, so 30 is a rough figure.
- **Both fit, with timing as the price.** The paths that miss are in the trace's columns (`trc/cols`), the capture's sample registers and the record's readout, none in the I2C receiver or the filter. Seeds 2 and 5
  met, and `gw_build.py` tries seeds 0 to 3 by itself, so an image can be had; but later changes will have to look for a seed more often.
- **What helped** is a stage more in the trace's columns and shorter conditions in four other places: [below](#the-timing-remedy).
- The table is form 2 (`FH_I2C`), all of the types above, which the design now has. Form 1, without the byte before, is about 5 LUTs smaller by Yosys and wasn't built by TD.

## The timing remedy

Branch `trace-timing`, the same day. The misses had few causes, all in older logic; each is shorter now:

| Where | What was too long | Change | Seen from outside |
|---|---|---|---|
| `trace_cols.v`, the worst (to -1.661 ns) | the last edge's value was chosen, compared in 16 bits and chosen again in one clock, four times over | a stage (W) between edge value and span: 64 registers more, the choice in front gone | a pass ends 8 ns later, so do its busy bit, the swap in the blanking and a capture that waited for it. The picture is the same |
| `acquire.v`, `first` and its neighbours (-0.131 ns) | whether a capture gives up the shown record hung on the address compare of the region it would write | that region is 0 whenever the answer matters, so it is compared as 0 | nothing: proven equal |
| `cic.v` (-0.427 ns once the columns were short) | "every word is written" gathered the filter's 16 stage bits | the filter looks its busy bit up a clock ahead, in a register | nothing: proven equal |
| `readout.v`, `bus_slave.v` (-0.012 and, before the trials' last sources, -0.276 ns) | the read address was decoded in the clock that uses it | decoded a clock ahead: the bus holds it since before | nothing: proven equal with the bus slave's pins free |
| `meas.v` (-0.348 ns, in today's image too) | the counters' millisecond and the gate's end in one clock | both looked up a clock ahead | FREQ_GATE written in the very clock before a millisecond ends counts from the next one |

| TD, seeds from 0 | Met | Slack by seed, ns | LUTs | Registers | Slices, from-to |
|---|---|---|---|---|---|
| I2C and CIC2 before | 2 of 6 | -0.012, -0.284, 0.109, -1.661, -0.131, 0.105 | 14,812 | 11,046 | 4,309, 4,293-4,337 |
| I2C and CIC2 with it | 5 of 6 | 0.164, 0.144, 0.147, 0.103, **-0.018**, 0.110 | 14,770 | 11,098 | 4,316, 4,283-4,353 |
| Neither, before (the CIC trial's sources) | 2 of 3 | 0.106, **-0.348**, 0.111 | 14,534 | 10,831 | 4,246, 4,205-4,270 |
| Neither, with it | 3 of 3 | 0.154, 0.175, 0.136 | 14,469 | 10,894 | 4,246, 4,220-4,292 |

The one miss left is a plain 16-bit compare, 72 % of it wiring: placement, not structure. The next paths lie at 0.10 to 0.2 ns in a dozen unrelated places (frame store, trigger's marks, points-left count, the pen's
rows), so a further fix would bring little.

## The image

`fh_bench_top-17`, built and run on an HDS242S on 2026-12-25: I2C (all types above) and CIC2, FEATURES `6FFF`. The firmware uses CIC2 [since that day](gateware-cic.md#the-firmwares-part), and it passed on the scope.

| Build ID | Commit, seed | Setup slack | LUTs | Registers | Slices |
|---|---|---|---|---|---|
| `88F7B640` | 88f7b64e, 0 | 0.118 ns | 14,828 | 11,118 | 4,353 (88.8 %) |

- Seed 1 met too: 0.153 ns, 4,313 slices. The image is the first seed that meets timing, as for a release.
- `gw_build.py` proved from the bitstream what it can drive and read its pins back; `gateware.py pack` proved the first again. Hashes and the way to rebuild it: [development.md](development.md#gateware).
- **Older firmware sees nothing new.** 0.25.0 reads the FEATURES bits it knows and ignores the rest, never sets TRG_SERIAL bit 15 and leaves ACQ_SHIFT's filter bits at 0, so High resolution is the mean.
  0.25.0's own 112 tests on the gateware's model pass with these sources in it, and `tb_mean` compares the mean word for word.

## How it is built

- **One receiver for both.** `trig_uart.v` keeps the comparator, the byte's shift register, its compare (=, <), the Nth counter and the way into the trigger; `trig_i2c.v` adds SCL's comparator, the two
  spike filters, START, STOP and the bit count. Only one serial trigger runs at a time. I2C by itself would take 191 LUTs, 144 adder bits and 125 registers; beside UART it adds
  about 110 LUTs, 67 adder bits and 60 registers (Yosys).
- **No condition is worth dropping.** Taken out one at a time (Yosys, the receiver alone): the Nth byte, the masks, the acknowledge, <, >, repeated START and the hold time each move the count by
  less than 10 LUTs, which is the tool's own scatter. The second data byte costs about 5.
- **The trigger's place** is a whole sample, 18 samples (144 ns) after the deciding edge crossed its threshold, for every type: SDA's edge, or SCL's rise at the acknowledge. The firmware takes
  the 18 off, as it does UART's 7.
- **It runs on between captures** as UART's does, and needs no silence to fall in step: the next START does it. A new address, mask, acknowledge or channel begins it afresh.

## Registers

FEATURES bit 13 (12 is taken: it means the HDS2202S's image). TRG_MODE kind 7 with TRG_SERIAL (`3F`) bit 15 set; the details are in [gateware-registers.md](gateware-registers.md#serial-triggers-i2c). No new register: the bit time and the burst's
silence hold the address, the masks and the byte before. Firmware up to 0.25.0 never sets bit 15 and works as before.

## The firmware's part

Written on 2026-12-25 (branch `i2c-trigger`): [gateware-firmware.md](gateware-firmware.md#i2c-trigger) says how it works, [scpi.md](scpi.md#i2c-trigger) has the commands, the
[user guide](user-guide.md#i2c-trigger) the menu. It takes 5.7 KB of flash, 1.1 KB of it fast (guessed
before: 2.5 to 3.5 KB, 200 to 300 bytes fast), and 156 bytes of RAM.

- **Names** (owner, 2026-12-25): `TRIG:MODE I2C` and `TRIG:I2C:*`, beside `TRIG:MODE UART` and `TRIG:UART:*`.
- **Provisional, for the owner to confirm:** the menu has rows for SDA and ACK, masks and the second byte stay with SCPI.
- **Test on hardware:** `tools/host/i2cbench.py` against a whole bus played by an RP2040-Zero debug probe ([bench/i2c-source](../bench/i2c-source/README.md)), passed ([bench run](#on-a-scope)).

## On a scope

2026-12-25, an HDS242S, image 88F7B640, the firmware of branch `i2c-all` (8e16cbd8), the bus from an RP2040-Zero (push-pull at 3.3 V, for slow edges its own pull-ups), 10X probes: `i2cbench.py` passed 167 of 167 in
100 s. Every condition triggered with its event at the trigger, and none that must wait triggered.

| Bus | The event's place |
|---|---|
| 100 kHz | -83 to +88 ns |
| 400 kHz | -48 to +32 ns |
| 1 MHz | -9 to +1 ns |
| 3.4 MHz | -8 to -2 ns |
| 50 kHz, slow edges | START +18, STOP -255, bytes about -280 ns (*likely* the edge's own slope) |

`featcheck.py` passed too, for what the timing remedy touched (168 of 169; the last was the check's own mistake, put right and passed).

## Checked, and not

- **Simulated:** `tb_i2c` (the receiver alone: 1,500 random conditions on a bus from 10 kHz to 3.4 MHz with slow edges, noise just inside the hysteresis, spikes up to 40 ns, stretched clocks, repeated
  STARTs, bytes cut short, wrong addresses, missing acknowledges, begun anywhere in traffic; every hit to the clock) and `tb_i2ccap` (the whole design over the MCU's bus: refusals, both ways round,
  SCL's level, the place in the record, UART before and after). 23 faults put in one at a time were all caught, the unchanged copy passed; a 24th
  changed nothing, as a second check does the same. For the timing remedy: the whole suite without either and with I2C and CIC2, 14 more faults, all caught, and formal proofs where the table says so.
- **Not proven:** a bus with real devices on it: their pull-ups and edges, long leads, crosstalk with them. The bench's noise stays inside the hysteresis; more than that gives false edges, as with
  every kind of trigger.
- **Limits by design:** both channels must be on (no 250 MS/s), no AC coupling. Both lines pass equal filters, so a bit's setup time needs only a sample or two.

## Recommendation

**Build both, the I2C trigger with all types and CIC2, on the sources with the timing remedy.** Done the same day: [the image](#the-image).

- I2C is cheap, met timing in every build, and does something the scope can't do today. No condition is worth leaving out.
- CIC2 fits beside it. With the remedy 5 builds of 6 met timing (2 before), and `gw_build.py` tries further seeds by itself. About 95 slices are left to 90 %: a further feature
  should have room made for it first.
- The remedy is worth taking without either: that form met timing at every seed, at today's size (v0.25.0: 4,245 slices, 0.124, 0.137 and 0.116 ns).
- Before a release: an image built from its commit. A run on a bus with real devices is welcome.
