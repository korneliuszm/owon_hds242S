#!/usr/bin/env tclsh
# A stand-in for `openocd` in test_swd_guard.py: runs the -c scripts against a small GD32F303. FAKE_FLASH: the MCU's flash, 512 KB or 1 MB;
# FAKE_CHIP, FAKE_KB: its device ID and flash size; FAKE_OBSTAT: 0x03fffffe is a read-protected MCU (a list: one value a read, the last stays); FAKE_CTL1: GPIOB's upper pins; FAKE_HALTED, FAKE_PC, FAKE_PRIMASK: the core as the probe finds it; FAKE_RAM: the words at its start; FAKE_FAIL "<command>:<n>": that call fails.
# Writes what happened and the state at the end to FAKE_LOG, and the flash back when the FMC changed it (page erases and
# half-word programs, which only clear bits; `flash erase_address` and `write_bank` are noted, not stored).
proc env_or {k d} { global env; return [expr {[info exists env($k)] ? $env($k) : $d}] }
set f [open $env(FAKE_FLASH) rb]; set flash [read $f]; close $f
set flash_end [expr {0x08000000 + [string length $flash]}]
set halted [env_or FAKE_HALTED 0]; set known 0; set pc [env_or FAKE_PC 0x08012344]; set primask [env_or FAKE_PRIMASK 0]
array set mem {0xe0042004 0 0x40021018 0 0x40010800 0x44444444 0x40010c04 0x44444444 0x4002101c 0 0x4002200c 0 0x40022010 0x80}
set obstat [env_or FAKE_OBSTAT 0x03fffffc]; set mem(0x4002201c) [lindex $obstat end]
if {[info exists env(FAKE_CTL1)]} { set mem(0x40010c04) $env(FAKE_CTL1) }
set i 0; foreach w [env_or FAKE_RAM ""] { set mem([format 0x%08x [expr {0x20000000 + 4 * $i}]]) $w; incr i }
set mem(0xe0042000) [env_or FAKE_CHIP 0x25040414]; set mem(0x1ffff7e0) [env_or FAKE_KB 512]
array set calls {}
set events {}; set selected 0; set pa1 0
proc note {e} { global events; if {[lindex $events end] ne $e} { lappend events $e } }
proc call {what} {
  global calls
  set n [incr calls($what)]
  if {[env_or FAKE_FAIL ""] eq "$what:$n"} { error "$what: injected failure" }
}
array set programmed {}; set changed 0
proc page_put {p bytes} { global flash changed; set flash [string replace $flash $p [expr {$p + 2047}] $bytes]; set changed 1 }
proc settle {} {  ;# the half-words programmed since the last read, into FLASH
  global flash programmed
  foreach o [array names programmed] { lappend pages([expr {$o & ~2047}]) $o }
  foreach p [array names pages] {
    binary scan [string range $flash $p [expr {$p + 2047}]] su* h
    foreach o $pages($p) { set i [expr {($o - $p) / 2}]; lset h $i [expr {[lindex $h $i] & $programmed($o)}] }
    page_put $p [binary format s* $h]
  }
  array unset programmed
}
proc finish {code} {
  global env events halted mem pa1 flash changed
  settle
  if {$changed} { set f [open $env(FAKE_FLASH) wb]; puts -nonewline $f $flash; close $f }
  set f [open $env(FAKE_LOG) a]
  puts $f "events $events\nctl1 [expr {$mem(0x40010c04)}] halted $halted hold [expr {($mem(0xe0042004) >> 8) & 1}] pa1 $pa1"
  close $f
  exit $code
}
foreach c {transport adapter swd dap target cortex_m gdb_port tcl_port telnet_port wait_halt load_image write_memory sleep} { proc $c args {} }
proc init {} { call init }
proc echo {s} { puts $s }
proc shutdown {} { finish 0 }
proc flash args {
  global halted
  if {[lindex $args 0] in {bank probe}} { return }
  if {!$halted} { error "flash while running" }
  switch [lindex $args 0] { erase_address { note erase; call erase } write_bank { note write; call write } }
}
proc halt {} {
  global halted mem known
  call halt
  if {!$halted && !($mem(0xe0042004) & 0x100)} { note UNHELD }
  if {!$halted} { note halt }
  set halted 1; set known 1
}
proc resume args {
  global halted known
  call resume
  if {!$known} { error "target not halted" }
  if {[llength $args]} { note xfer; return }  ;# spi_xfer.S runs and stops at its breakpoint
  set halted 0; set known 0; note resume
}
proc reset {how} {
  global halted primask pc
  call reset
  set primask 0; set pc 0x08000144; set halted [expr {$how eq "halt"}]; note reset-$how
}
proc reg args { global primask; if {[lindex $args 0] eq "primask" && [llength $args] > 1} { set primask [lindex $args 1] } }
proc mwh {a v} {
  global programmed
  call mwh; note write
  if {$a < 0x08000000 || $a >= 0x08080000 || $a & 1} { error "half-word write to [format 0x%x $a]" }
  set o [expr {$a - 0x08000000}]
  set programmed($o) [expr {[info exists programmed($o)] ? $programmed($o) & $v : $v}]
}
proc mww {a v} {
  global mem selected pa1 flash
  set a [format 0x%08x $a]; call mww
  switch $a {
    0x40003000 { if {$v != 0xAAAA} { error "watchdog: not a reload" }; note feed; return }
    0xe000ed0c { error "AIRCR: reset requests are OpenOCD's to make" }
    0xe000edf0 { error "DHCSR written by hand" }
    0xe000edf4 { set selected $v; return }
    0x40010810 { if {$v & 2 && (($mem(0x40010800) >> 4) & 15) == 3 && $mem(0x40021018) & 4} { set pa1 1; note pa1 }; return }
    0x4002200c { return }  ;# STAT0: ones clear its bits, and none is ever set here
    0x40022010 { if {$v == 0x42} { note erase; settle; page_put [expr {($mem(0x40022014) - 0x08000000) & ~2047}] [string repeat \xff 2048] } elseif {$v == 0x80} { set v 0x80 } else { set v [expr {$v & ~0x80}] } }
    0x40022004 { set mem(0x40022010) 0; return }
  }
  set mem($a) [expr {$v}]
  if {$a eq "0xe0042004" && $v & 0x100} { note hold }
}
proc word {a w} {
  global flash_end mem flash halted selected pc primask obstat
  if {$a >= 0x08000000 && $a < $flash_end} {
    if {$mem(0x4002201c) & 2} { error "read-protected: the flash faults" }
    set o [expr {$a - 0x08000000}]; set n [expr {$w / 8}]
    binary scan [string range $flash $o [expr {$o + $n - 1}]] [dict get {8 cu 16 su 32 iu} $w] v
    return [format 0x%x $v]
  }
  set a [format 0x%08x $a]
  switch $a {
    0x1ffff7e0 { if {$mem(0x4002201c) & 2} { error "read-protected: the flash size faults as the flash does (issue #15)" } }
    0x4002201c { set v [lindex $obstat 0]; if {[llength $obstat] > 1} { set obstat [lrange $obstat 1 end] }; return [format 0x%x $v] }
    0xe000edf0 { return [format 0x%x [expr {0x00010001 | ($halted ? 0x20002 : 0)}]] }
    0xe000edf8 { if {!$halted} { error "core register while running" }; return [expr {$selected == 15 ? $pc : $primask}] }
  }
  return [format 0x%x [expr {[info exists mem($a)] ? $mem($a) : 1}]]
}
proc read_memory {a w n} {
  call read_memory
  settle
  if {$a == 0x20000400} { return [lrange [concat {0xc8 0x40 0x15} [lrepeat $n 0x0]] 0 [expr {$n - 1}]] }
  set out {}
  for {set i 0} {$i < $n} {incr i} { lappend out [word [expr {$a + $i * $w / 8}] $w] }
  return $out
}
proc dump_image {file a n} {
  global flash mem
  note dump; call dump_image
  if {$mem(0x4002201c) & 2 && $a >= 0x08000000 && $a < 0x08100000} { error "read-protected: the flash faults" }
  settle
  set o [expr {$a - 0x08000000}]
  set f [open $file wb]
  puts -nonewline $f [expr {$o >= 0 && $o + $n <= [string length $flash] ? [string range $flash $o [expr {$o + $n - 1}]] : [string repeat \xff [expr {$n}]]}]
  close $f
}
foreach {opt val} $argv {
  if {$opt eq "-c" && [catch {uplevel #0 $val} e]} { puts "Error: $e"; finish 1 }
}
finish 0
