#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
#
# Downloads a high-rate capture as CSV over the TCP service console (FR-DX3, task FW-17).
#
#   python3 firmware/scripts/capture_get.py <host> [<id>] [-o capture-7.csv]
#
# Without an id it lists the captures. The console password comes from
# AQUALINK_CONSOLE_PASSWORD or a prompt. Reading changes nothing on the controller.

import argparse
import getpass
import os
import socket
import sys
from pathlib import Path

PORT = 2323


def main() -> int:
    ap = argparse.ArgumentParser(description="Download an AquaLink capture as CSV")
    ap.add_argument("host")
    ap.add_argument("id", type=int, nargs="?")
    ap.add_argument("--port", type=int, default=PORT)
    ap.add_argument("-o", "--out", type=Path)
    args = ap.parse_args()

    password = os.environ.get("AQUALINK_CONSOLE_PASSWORD") or getpass.getpass("Console password: ")
    with socket.create_connection((args.host, args.port), timeout=30) as sock:
        f = sock.makefile("rw", encoding="ascii", errors="replace", newline="\n")

        def send(text: str) -> None:
            f.write(text + "\n")
            f.flush()

        def line() -> str:
            ln = f.readline()
            if not ln:
                raise SystemExit("connection closed")
            return ln.rstrip("\n")

        print(line())
        send(password)
        if not (answer := line()).startswith("ok"):
            print(answer)
            return 1

        if args.id is None:
            send("capture list")
            while not (ln := line()).startswith("> captures="):
                if ln.startswith("> "):
                    print(ln[2:])
            print(ln[2:])
            return 0

        send(f"capture get {args.id}")
        rows, kept = 0, []
        while True:
            ln = line()
            if ln.startswith("> ") and not kept:  # a refusal
                print(ln[2:])
                return 1
            if not (ln.startswith(("#", "t_ms,")) or ln[:1].isdigit()):
                continue  # a reply to another console, or a log line
            kept.append(ln)
            if ln.startswith("#end "):
                break
            rows += ln[:1].isdigit()
        said = int(ln.split("rows=")[1].split()[0])
        out = args.out or Path(f"capture-{args.id}.csv")
        out.write_text("\n".join(kept) + "\n")
        print(f"{kept[0]}\n{ln}\nwrote {rows} rows to {out}")
        if rows != said:
            print(f"INCOMPLETE: the controller sent {said}")
            return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
