#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
#
# Signs a firmware image and uploads it over the TCP service console (FR-C5, task FW-19).
#
#   python3 firmware/scripts/ota_upload.py <host> [--image .pio/build/stamplc/firmware.bin]
#
# The console password comes from AQUALINK_CONSOLE_PASSWORD or a prompt. The controller
# checks the signature before it switches slots, boots the image on trial, and rolls back if
# the image doesn't reach the broker. An update is a maintenance event: in `manual` mode UV
# and the valve wait for a command after the reboot (FR-C5, FR-V9).
#
# Needs the `cryptography` package.

import argparse
import getpass
import hashlib
import os
import socket
import sys
import time
from pathlib import Path

from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec, utils

PORT = 2323
FW_DIR = Path(__file__).resolve().parent.parent
DEFAULT_IMAGE = FW_DIR / ".pio" / "build" / "stamplc" / "firmware.bin"
DEFAULT_KEY = Path.home() / ".aqualink" / "ota_signing_key.pem"


def sign(image: bytes, key_path: Path) -> bytes:
    """ECDSA P-256 over SHA-256 of the image, as 64 bytes r||s."""
    key = serialization.load_pem_private_key(key_path.read_bytes(), password=None)
    if not isinstance(key, ec.EllipticCurvePrivateKey) or key.curve.name != "secp256r1":
        raise SystemExit(f"{key_path}: not a P-256 key")
    der = key.sign(image, ec.ECDSA(hashes.SHA256()))
    r, s = utils.decode_dss_signature(der)
    sig = r.to_bytes(32, "big") + s.to_bytes(32, "big")
    # Check it the way the controller will, before sending anything.
    key.public_key().verify(
        utils.encode_dss_signature(r, s), image, ec.ECDSA(hashes.SHA256())
    )
    return sig


class Session:
    def __init__(self, host: str, port: int):
        self.sock = socket.create_connection((host, port), timeout=30)
        self.buf = b""

    def line(self, timeout: float = 30) -> str:
        self.sock.settimeout(timeout)
        while b"\n" not in self.buf:
            chunk = self.sock.recv(4096)
            if not chunk:
                raise SystemExit("connection closed: " + self.buf.decode(errors="replace"))
            self.buf += chunk
        out, self.buf = self.buf.split(b"\n", 1)
        return out.decode(errors="replace")

    def until(self, prefixes, timeout: float = 60) -> str:
        """Reads lines until one starts with any of `prefixes`."""
        end = time.monotonic() + timeout
        while True:
            left = end - time.monotonic()
            if left <= 0:
                raise SystemExit(f"timed out waiting for {prefixes}")
            ln = self.line(left)
            print("  " + ln)
            if ln.startswith(tuple(prefixes)):
                return ln

    def send(self, text: str):
        self.sock.sendall(text.encode() + b"\n")


def main() -> int:
    ap = argparse.ArgumentParser(description="Sign and upload AquaLink firmware over OTA")
    ap.add_argument("host")
    ap.add_argument("--port", type=int, default=PORT)
    ap.add_argument("--image", type=Path, default=DEFAULT_IMAGE)
    ap.add_argument("--key", type=Path, default=DEFAULT_KEY)
    ap.add_argument(
        "--tamper", action="store_true",
        help="bench test: flip one byte after signing; the controller must refuse it",
    )
    args = ap.parse_args()

    image = args.image.read_bytes()
    sig = sign(image, args.key)
    if args.tamper:
        b = bytearray(image)
        b[len(b) // 2] ^= 0x01
        image = bytes(b)
        print("TAMPERED: one byte changed after signing")
    print(f"image {args.image} {len(image)} bytes sha256={hashlib.sha256(image).hexdigest()}")

    password = os.environ.get("AQUALINK_CONSOLE_PASSWORD") or getpass.getpass("Console password: ")
    s = Session(args.host, args.port)
    print("  " + s.line())
    s.send(password)
    ok = s.line()
    print("  " + ok)
    if not ok.startswith("ok"):
        return 1

    s.send(f"ota begin {len(image)} {sig.hex()} confirm")
    ready = s.until(["> ota ready", "> ota rejected", "> rejected"], timeout=60)
    if not ready.startswith("> ota ready"):
        return 1

    sent = 0
    s.sock.settimeout(60)
    while sent < len(image):
        n = s.sock.send(image[sent : sent + 4096])
        sent += n
        print(f"\r  sent {sent}/{len(image)}", end="", flush=True)
    print()
    result = s.until(["> ota ok", "> ota failed"], timeout=120)
    if not result.startswith("> ota ok"):
        return 1
    print("rebooting into the new image; it marks itself good once it reaches the broker")
    return 0


if __name__ == "__main__":
    sys.exit(main())
