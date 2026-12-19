@ RAM routine for the HDS25S GD32F303: one SPI flash transaction (CS low, send, receive, CS high), then BKPT.
@ In: r0 = tx buffer, r1 = tx count, r2 = rx buffer, r3 = rx count (0x00 is clocked out while receiving).
@ Assemble with --defsym SPI=<base> GPIO=<CS port base> CSMASK=<CS pin bit> (tools/re/spiflash.py).
    .syntax unified
    .cpu cortex-m4
    .thumb
    .text
    .global _start
    .thumb_func
_start:
    ldr  r4, =SPI
    ldr  r5, =GPIO
    ldr  r10, =0x40003000       @ FWDGT_CTL
    ldr  r11, =0xAAAA           @ watchdog reload key
    ldr  r6, =CSMASK
    str  r6, [r5, #0x10]        @ BOP: CS high
    movs r7, #0
    str  r7, [r4, #0]           @ SPI off before reconfiguring
    ldr  r7, =0x354             @ master, mode 0, PCLK/8, software NSS, enabled
    str  r7, [r4, #0]
    ldr  r7, [r4, #0x0c]        @ drop any stale byte
    str  r6, [r5, #0x14]        @ BC: CS low
send:
    cbz  r1, recv
    ldrb r7, [r0], #1
    bl   xfer
    subs r1, r1, #1
    b    send
recv:
    cbz  r3, done
    str  r11, [r10]             @ keep the watchdog fed
    movs r7, #0
    bl   xfer
    strb r7, [r2], #1
    subs r3, r3, #1
    b    recv
done:
    str  r6, [r5, #0x10]        @ CS high
    bkpt #0

xfer:                           @ send r7, return the received byte in r7
    ldr  r9, [r4, #8]
    tst  r9, #2                 @ TBE
    beq  xfer
    str  r7, [r4, #0x0c]
1:  ldr  r9, [r4, #8]
    tst  r9, #1                 @ RBNE
    beq  1b
    ldr  r7, [r4, #0x0c]
    bx   lr
    .ltorg
