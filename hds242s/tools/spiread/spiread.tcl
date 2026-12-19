# OpenOCD script: read the 2 MB FPGA flash (GD25Q16 on SPI1) through the running MCU.
# The core is halted (watchdogs held), a small stub runs from RAM, then the RAM it
# used and the core registers are put back and the core resumes. No reset.
# Variables from the command line: outdir, pass.

set STUB     0x20010000
set BUF      0x20010400
set CHUNK    0x4000
set STACK    0x20014800
set SAVE_LEN 0x4800
set TOTAL    0x200000

proc rd32 {a} { return [lindex [read_memory $a 32 1] 0] }
proc getreg {n} {
    set s [reg $n]
    regexp {: (0x[0-9a-fA-F]+)} $s -> v
    return $v
}

init
# hold FWDGT and WWDGT while the core is halted (GD32 DBG_CTL0)
mww 0xE0042004 [expr {[rd32 0xE0042004] | 0x300}]
halt
wait_halt 2000

set regs {r0 r1 r2 r3 r4 r5 r6 r7 r8 r9 r10 r11 r12 sp lr pc xPSR msp psp primask}
set saved {}
foreach r $regs { dict set saved $r [getreg $r] }
dump_image $outdir/ram_save.bin $STUB $SAVE_LEN

load_image spiread.bin $STUB bin
reg primask 1
for {set off 0} {$off < $TOTAL} {incr off $CHUNK} {
    reg r0 $off
    reg r1 $BUF
    reg r2 $CHUNK
    reg sp $STACK
    reg xPSR 0x01000000
    reg pc $STUB
    resume
    wait_halt 5000
    dump_image [format "%s/p%d_%07x.bin" $outdir $pass $off] $BUF $CHUNK
}

# put everything back and let the scope carry on
load_image $outdir/ram_save.bin $STUB bin
foreach r $regs { reg $r [dict get $saved $r] }
resume
shutdown
