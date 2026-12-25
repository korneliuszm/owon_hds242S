"""FreeHDS V12 passive Modbus RTU diagnostics over USB or BLE. Configure Modbus on the scope first."""
import argparse
import csv
import sys
from pathlib import Path

from hds25s import HDS25S

COLUMNS = {
    "devices": "id frames valid crc checked exceptions requests replies uncertain first_ms seen_ms",
    "timing": "id pairs min_us avg_us max_us last_us",
    "errors": "ms flags length received_crc calculated_crc offset quantity b0 b1 b2 b3 b4 b5 b6 b7",
    "map": "id input offset value previous min max reads changes last_us source write baseline write_source",
}


def rows(scope, table):
    if table == "errors":
        yield from scope.mbdiag_rows("errors")
        return
    ids = scope.mbdiag("LIST?")
    if ids == "NONE":
        return
    for device in map(int, ids.split(",")):
        if table == "devices":
            yield scope.mbdiag(f"DEV? {device}").split(",")
        elif table == "timing":
            yield [device, *scope.mbdiag(f"TIM? {device}").split(",")]
        else:
            for kind in ("holding", "input"):
                yield from scope.mbdiag_rows(kind, device)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = {"start": "STAT 1", "stop": "STAT 0", "hold": "HOLD 1",
                "resume": "HOLD 0", "baseline": "BASE", "reset": "RES"}
    parser.add_argument("action", choices=["status", *commands, *COLUMNS])
    parser.add_argument("--ble", help="bridge name or address")
    parser.add_argument("--out", type=Path, help="new CSV file for a table (default stdout)")
    args = parser.parse_args()
    if args.out and args.action not in COLUMNS:
        parser.error("--out requires devices, timing, errors or map")
    with HDS25S(ble=args.ble) as scope:
        if args.action in commands:
            print(scope.mbdiag(commands[args.action]))
        elif args.action == "status":
            for query in ("STAT", "SUMM"):
                print(query, scope.mbdiag(query + "?"))
        else:
            if scope.mbdiag("STAT?") in ("RUN", "WAIT"):
                print("Live table may change between pages. Use hold for a stable export.", file=sys.stderr)
            stream = args.out.open("x", newline="", encoding="utf-8") if args.out else sys.stdout
            try:
                writer = csv.writer(stream)
                writer.writerow(COLUMNS[args.action].split())
                writer.writerows(rows(scope, args.action))
            finally:
                if args.out:
                    stream.close()


if __name__ == "__main__":
    main()
