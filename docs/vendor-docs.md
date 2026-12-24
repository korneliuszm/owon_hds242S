# Vendor documents

Kept in `vendor/` (git-ignored). Downloaded by hand; record the source of each here.

| File | Source | Status |
|---|---|---|
| HDS25/HDS25S user manual | owon.com.hk downloads (also manualslib.com/manual/3635906) | not yet in `vendor/` |
| HDS200-family SCPI programming manual | owon.com.hk downloads | not yet in `vendor/`; needed for the meter commands |
| `DS300_Eagle_Datasheet_en.pdf` | Anlogic, provided by the owner 2026-11-29 (PDF dated 2024-08-28, 136 pages) | in `vendor/`. Covers the EG4X20BG256 on the main board: ball map (section 4.3, p.106), configuration modes incl. SPI flash and JTAG |
| `DS301_EG4S20_Datasheet_en.pdf`, `DS302_EG4D20_Datasheet_en.pdf` | Anlogic, owner 2026-11-29 | in `vendor/`. Sister parts (EG4S20 adds SDRAM); mostly refer back to DS300 |
| `DS303_EAGEL_FamilyOverview_en.pdf` | Anlogic, owner 2026-11-29 | in `vendor/`. Family table: EG4X20BG256 = 19,600 LUTs, 1088 Kbit block RAM, 193 user I/O |
| `GD32F303xx Datasheet_Rev3.5.pdf` | GigaDevice (gd32mcu.com), owner 2026-11-29 | in `vendor/`. Covers the GD32F303VET6: pinout, electrical limits |
| `GD32F30x_User_Manual_Rev3.4.pdf` | GigaDevice (gd32mcu.com), owner 2026-11-29, dated 2025-03-13 | in `vendor/`. Register reference |
| `GD32F30x_User_Manual_Rev3.5.pdf` | GigaDevice, owner 2026-12-17 | in `vendor/`. Newer revision of the above; EXMC timing modes: section 21, p.609-613 |
| `GD32F303xB_Datasheet_Rev1.3.pdf` | GigaDevice, owner 2026-12-17 | in `vendor/`. The smaller GD32F303xB parts, not the scope's VET6 |
| `GD32F30x_Firmware_Library-feat-imu-test.zip` | A third party's project branch (JJZBQA/GD32F30x_Firmware_Library: IMU/Kalman notes, lwESP), not GigaDevice | in `vendor/`. Its `Firmware/` tree (V3.0.3) matches GigaDevice-GD32-MCU/GD32F30x_Firmware_Library at `c66ff9a` file for file, except `system_gd32f30x.c` (reformatted only: identical ignoring whitespace and line continuations) and the Keil startup file (stack 0x1000 instead of 0x400). Checked 2026-11-29. Not used by our build: no GigaDevice library code goes into this repo (AGENTS.md) |
| `MS9708-MS9714_Datasheet_V1.4.pdf` | Ruimeng (relmon.com), owner 2026-11-29, Chinese, V1.4 2026-03-03, 30 pages (renamed from a hash file name) | in `vendor/`. Generator DAC (U53): 14-bit, 125 MS/s, internal 1.2 V reference, 2-20 mA complementary current outputs, TSSOP-28, AD9764 pinout |
| `MXT2088.pdf` | Mxtronics (北京时代民芯), owner 2026-11-29, Chinese, Ver 1.0 | in `vendor/`. The ADC (U10): dual 8-bit 100 MS/s, 1 Vp-p input, two's complement or offset binary (DFS). No test pattern (read 2026-12-18): S1/S2 give standby (outputs and clock input high-Z, 15 clocks to recover) or B's output half a clock late; 4 clocks of pipeline, data valid 3.0 ns and settled 4.5 ns after the clock's rise |
| `GD25Q64C_Datasheet.pdf` | GigaDevice, owner 2026-11-30, 61 pages | in `vendor/`. SPI NOR, 64 Mbit: commands, status registers. The data flash (U12, SPI0) is marked `25Q64ESIG` = **GD25Q64E** (SOP8), a later revision: same commands and JEDEC `C8 40 17`; timings from the E datasheet below |
| `GD25Q64E_Datasheet.pdf` | GigaDevice, owner 2026-11-30, 64 pages | in `vendor/`. The data flash's own part. Worst case over the temperature grades: page program 0.5 ms typ, 4 ms max; 4 KB sector erase 45 ms typ, 800 ms max; 32/64 KB block 1.6/3.0 s max; read (03h) up to 80 MHz; 1.8 ms from VCC to operation (tVSL); 20 µs out of deep power-down (tRES1) |
| `esp32-c3_datasheet_en.pdf` | Espressif (espressif.com), owner 2026-12-04, v2.5 | in `vendor/`. The BLE bridge's chip: RC_SLOW "typically about 136 kHz", RC_FAST 17.5 MHz, both "adjustable" (p.37), no accuracy or drift figure; deep sleep 5 µA typ with RTC timer and memory (Table 5-9, p.58); 32 kHz crystal on GPIO0/GPIO1 (p.21) |
| `esp32-c3_technical_reference_manual_en.pdf` | Espressif (espressif.com), owner 2026-12-04, v1.4 | in `vendor/`. Slow clock select `RTC_CNTL_ANA_CLK_RTC_SEL` (p.248), RC_FAST kept on in sleep by `RTC_CNTL_FOSC_FORCE_PU` (p.221), slow clock calibration against XTAL (s.11.2.5, p.291); no current figure for RC_FAST in deep sleep |
