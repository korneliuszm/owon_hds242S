# What every OpenOCD session with this scope starts and ends with; mcuflash.py, backup.py, spiflash.py and meterlink.py
# put it before `init`, the commands in docs/hardware/README.md load it with -f. flasher/src/swd/gd32.ts keeps the same rules.
#   contact          right after init, before any halt
#   right_chip       then, inside reading: refuses any MCU but the board's, before anything is halted or written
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

# Owon's newer HDS242S (V11, V12) has the model string of the old one, but its MCU has 1 MB, with the app and the
# calibration at other addresses (docs/models.md): each board's session refuses the other's MCU. mcuflash.py sets the
# board's: board_id its device ID, board_kb its flash size (0: not compared), board_app stage 0's page, board_end the
# flash's end. Twice, as one garbled transfer must not refuse the right one
set other_chip 0
proc chip_id {} { return [list [expr {[rd32 0xE0042000] & 0xfff}] [expr {[lindex [read_memory 0x1FFFF7E0 16 1] 0] + 0}]] }
proc chip_fits {id kb} { global board_id board_kb; return [expr {$id == $board_id && ($board_kb == 0 || $kb == $board_kb)}] }
proc right_chip {} {
  global other_chip board_name
  if {![catch {chip_id} is] && [chip_fits {*}$is]} { return }
  foreach {id kb} [chip_id] {}
  if {[chip_fits $id $kb]} { return }
  set other_chip 1
  error "refused: this MCU has $kb KB of flash (device ID [format 0x%x $id]), not the one of board $board_name"
}

# A core that ran at contact may run on. One found halted may not in an unfinished write (the bootloader's entry with
# interrupts masked), in a tool's code in RAM, or without an app: the bootloader would then drop the power hold (PA1)
proc may_run {} {
  global found_halted other_chip board_app board_end
  if {!$found_halted || $other_chip} { return 1 }  ;# nothing of ours was ever on another board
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
  if {[may_run]} { resume } else { echo "left halted, as found: an unfinished write; write-app or restore-app finishes it" }
}

proc reading {body} {
  if {![catch {uplevel #0 $body} why]} {
    if {$why ne ""} { echo $why }  ;# the last command's output: OpenOCD prints it only at top level
    return
  }
  catch {let_go}
  error $why
}
