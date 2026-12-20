#!/usr/bin/env python3
"""Ask *IDN? N times (default 200) over the scope's USB serial port and count the good replies. Linux, no packages.

Changes nothing on the scope. Usage: usb_check.py [N]
"""
import glob
import os
import select
import sys
import termios
import time
import tty


def ask(fd, query):
    os.write(fd, query + b"\n")
    reply, end = b"", time.time() + 2
    while b"\n" not in reply and time.time() < end:
        if select.select([fd], [], [], 0.2)[0]:
            reply += os.read(fd, 512)
    return reply.strip()


def main():
    n = int(sys.argv[1]) if len(sys.argv) > 1 else 200
    ports = glob.glob("/dev/serial/by-id/usb-FreeHDS_*")
    if len(ports) != 1:
        sys.exit(f"expected one FreeHDS serial port, found {len(ports)}")
    fd = os.open(ports[0], os.O_RDWR | os.O_NOCTTY)
    try:
        tty.setraw(fd)
        termios.tcflush(fd, termios.TCIOFLUSH)
        replies = [ask(fd, b"*IDN?") for _ in range(n)]
    finally:
        os.close(fd)
    good = sum(r == replies[0] and r.startswith(b"FreeHDS,") for r in replies)
    print(f"{good} of {n} replies good")
    sys.exit(good != n)


if __name__ == "__main__":
    main()
