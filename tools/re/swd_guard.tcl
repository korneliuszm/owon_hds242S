# What every OpenOCD session with this scope starts and ends with; mcuflash.py, backup.py, spiflash.py and meterlink.py
# put it before `init`, the commands in docs/hardware/README.md load it with -f. flasher/src/swd/gd32.ts keeps the same rules.
#   contact          right after init, before any halt
#   right_chip       then, inside reading: tells the board by its MCU, and refuses any other and a read-protected one, before
#                    anything is halted or written (left out by the commands in docs/hardware/README.md: they only read)
#   reading {...}    read-only commands; a failure lets the core go before it ends the session
#   let_go           at the end of a read-only session
set found_halted 0
proc rd32 {a} { return [lindex [read_memory $a 32 1] 0] }
proc feed {} { mww 0x40003000 0xAAAA }
proc core_halted {} { return [expr {([rd32 0xE000EDF0] & 0x20000) != 0}] }
proc core_reg {n} { mww 0xE000EDF4 $n; return [rd32 0xE000EDF8] }

# The bootloader's watchdog runs on while the core is halted, and its reset switches the scope off after about 19 s:
# hold it for a halted core (DBG_CTL0 bit 8) and fill it up. A probe may have stopped the core by itself (yapicoprobe)
proc contact {} { if {[catch {contact_once}]} { contact_once } }
proc contact_once {} {
  global found_halted
  mww 0xE0042004 [expr {[rd32 0xE0042004] | 0x100}]
  feed
  set found_halted [core_halted]
  if {$found_halted} { echo "the core was found halted; the watchdog is held" }
}

# Two boards (docs/models.md): the GD32F303 with 512 KB, and the newer HDS242S's (V11, V12) with 1 MB, which has the same
# model string but the app and the calibration at other addresses. board_app: the app's first page; board_end: the flash's
# end; the 512 KB board's until the MCU is told. board_want: the KB of the board a tool's file is for, 0 for either
set other_chip 0; set board_known 0; set board_want 0; set board_app 0x0800C800; set board_end 0x08080000
proc board_is {kb} {
  global board_known board_app board_end
  if {$kb == 1024} { set board_app 0x0800D000; set board_end 0x08100000 } else { set board_app 0x0800C800; set board_end 0x08080000 }
  set board_known 1
}
# Device ID and flash size, both as read on a unit of each board (docs/models.md): only the two together name a board
proc chip_id {} { return [list [expr {[rd32 0xE0042000] & 0xfff}] [expr {[lindex [read_memory 0x1FFFF7E0 16 1] 0] + 0}]] }
proc chip_board {id kb} {
  if {$id == 0x414 && $kb == 512} { return 512 }
  if {$id == 0x430 && $kb == 1024} { return 1024 }
  return 0
}
proc obstat {} { if {[catch {rd32 0x4002201C} ob]} { set ob [rd32 0x4002201C] }; return $ob }
# Only when two reads agree: one garbled transfer must not start an unfinished write
proc read_protected {} { return [expr {([obstat] & 2) != 0 && ([obstat] & 2) != 0}] }
# The MCU is read twice where it does not fit at first, as one garbled transfer must not refuse the right one
proc right_chip {} {
  global other_chip board_want
  # First, as on such an MCU the flash size can't be read either (an HDS272S, issue #15). FMC_OBSTAT's SPC: a debugger
  # can't read the flash, and taking the protection off wipes all of it
  if {[read_protected]} { set other_chip 1; error "refused: this MCU is read-protected (FMC_OBSTAT [format 0x%08x [rd32 0x4002201C]])" }
  if {[catch {chip_id} is] || [chip_board [lindex $is 0] [lindex $is 1]] == 0} { set is [chip_id] }
  set id [lindex $is 0]; set kb [lindex $is 1]; set board [chip_board $id $kb]
  if {$board != 0 && $board_want != 0 && $board != $board_want} { set is [chip_id]; set id [lindex $is 0]; set kb [lindex $is 1]; set board [chip_board $id $kb] }
  set said "this MCU has $kb KB of flash (device ID [format 0x%x $id])"
  if {$board == 0} { set other_chip 1; error "refused: $said, on no board FreeHDS runs on" }
  board_is $board
  if {$board_want != 0 && $board != $board_want} { error "refused: $said, but this is for the board with $board_want KB" }
}

# A core that ran at contact may run on. One found halted may not in an unfinished write (the bootloader's entry with
# interrupts masked), in a tool's code in RAM, or without an app: the bootloader would then drop the power hold (PA1)
proc may_run {} {
  global found_halted other_chip board_known board_app board_end
  if {!$found_halted || $other_chip} { return 1 }  ;# nothing of ours was ever on another board, or on a read-protected one
  if {[read_protected]} { return 1 }  ;# mcuflash.py resume, which asks nothing else first
  if {!$board_known} { catch { set is [chip_id]; set b [chip_board [lindex $is 0] [lindex $is 1]]; if {$b != 0} { board_is $b } } }
  set pc [core_reg 15]
  if {$pc < 0x08000000 || $pc >= $board_end} { return 0 }
  if {([core_reg 20] & 1) && $pc == ([rd32 0x08000004] & ~1)} { return 0 }
  return [expr {[rd32 $board_app] != 0xffffffff}]
}

# Twice, as contact: one garbled transfer must not leave the core halted
proc let_go {} {
  if {[catch {let_go_once}] && [catch {let_go_once} e]} {
    echo "THE CORE MAY STILL BE HALTED ($e): mcuflash.py resume, or switch the scope off and on"
    error "the core was not started again"
  }
}
proc let_go_once {} {
  if {![core_halted]} { return }
  halt
  if {[may_run]} { resume } else { echo "left halted, as found: an unfinished write; write-app or restore-app finishes it (a cut-short spiflash.py or backup.py: run it again)" }
}

proc reading {body} {
  if {![catch {uplevel #0 $body} why]} {
    if {$why ne ""} { echo $why }  ;# the last command's output: OpenOCD prints it only at top level
    return
  }
  catch {let_go}
  error $why
}
