# HDS242S V12: USB hardware, and a unit whose USB was dead

On the owner's unit (PCB V2.0) the PC saw nothing when the cable went in, with stock V12.1 and with FreeHDS. The cause,
found with a multimeter on 2026-12-20, was U25, the ESD protection of the data lines: it pulled D+ down to 0.89 V. With
U25 removed the PC sees the scope.

## The circuit

| Part | What |
|---|---|
| PA12 (pin 71), PA11 (pin 70) | D+ and D- at the MCU |
| PB1, R103, Q9 (PNP, marked Y2), R102 (1 k) | the D+ pull-up: PB1 low switches it on |
| two resistors marked 390 (39 Ohm) | in series with D+ and D-, between the MCU side and U25 with the connector |
| U25 (SOT-143, marked E5R) | ESD diodes from both data lines to ground and 5 V. The marking is that of DOWO's and Born's PRTR5V0U2X |
| R22, R219 (5.1 k) | by value and place the CC1 and CC2 pull-downs (not traced) |

![Pull-up and MCU pins](img/usb-pullup-points.jpg)

![Connector pads, labelled from the standard 16-pin layout](img/usb-connector-pads.jpg)

![Under the connector: U25 and the 39 Ohm resistors](img/usb-u25-points.jpg)

## The readings (scope on)

| Point | Reading | Meaning |
|---|---|---|
| Q9 emitter, base, collector | 3.2 V, 2.6 V, 3.2 V | PB1 and Q9 work, the pull-up is on |
| R102, D+ side | 0.89 V | about 3 V expected |
| D+ and D- to ground, scope off | about 15 MOhm | no plain short |
| U25 pin 4 | 4.5 V | U25 has its supply, so it should not clamp D+ this low |
| across the D+ 39 Ohm (F) | 90 mV, higher on the MCU side (F1) | about 2.4 mA flows toward U25 and the connector, not into PA12 |
| across the D- 39 Ohm (G) | 0 V | nothing flows |

Two traps:

- With no 5 V on pin 4, a good U25 also holds D+ at about one diode drop. Measure pin 4 before blaming it.
- The sign across F decides between U25 and the MCU. Note which probe is on which end, or measure F1 and F2 to ground.

## After removing U25

- The PC lists `1209:0002`, with the serial port and the `FREEHDS` drive.
- 200 of 200 `*IDN?` replies were good (`tools/usb_check.py`).
- `CAL.BIN` read from the drive equals the same flash pages in the backup taken before FreeHDS.
- The battery icon shows the charging bolt.

Still to do: fit a new PRTR5V0U2X (SOT-143B). Without it USB works, but the data lines have no ESD protection.

## Likely cause

The owner had once measured mains phase with the scope connected to a USB charger, and the RCD tripped. The inputs'
ground is the USB ground, so the fault current probably ran through the USB cable. This fits the damage but is not proven.

**Never measure mains with USB or a debug probe connected.**

## Also seen

`SETTINGS.TXT` on the USB drive is cut at 1024 bytes (`VFAT_SETTINGS_SIZE`, `src/vfat.h`): its last line ends
`colours=standar`. The settings themselves are not affected. Not fixed yet.
