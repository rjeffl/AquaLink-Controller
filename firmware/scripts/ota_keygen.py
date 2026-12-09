#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
#
# Makes the OTA signing key pair (FR-C5, task FW-19).
#
#   python3 firmware/scripts/ota_keygen.py [--key ~/.aqualink/ota_signing_key.pem]
#
# Writes the private key (ECDSA P-256, PEM, mode 600) outside the repo, and the public key
# into firmware/src/service/ota_pubkey.h, which is committed. Refuses to replace an existing
# private key: every installed controller trusts the old one, so a new key means a USB
# flash. Needs the `cryptography` package.

import argparse
import os
import sys
from pathlib import Path

from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric import ec

HEADER = Path(__file__).resolve().parent.parent / "src" / "service" / "ota_pubkey.h"
DEFAULT_KEY = Path.home() / ".aqualink" / "ota_signing_key.pem"


def header_text(point: bytes) -> str:
    rows = []
    for i in range(0, len(point), 12):
        rows.append("    " + ", ".join(f"0x{b:02x}" for b in point[i : i + 12]) + ",")
    body = "\n".join(rows)
    return f"""// SPDX-License-Identifier: MIT
//
// The OTA signing public key (FR-C5). Task FW-19.
//
// scripts/ota_keygen.py writes this file. The private key stays off the repo
// (~/.aqualink/ota_signing_key.pem by default). A public key is safe to commit, and the
// build needs it to accept any upload.

#pragma once

#include <cstdint>

namespace aqualink::ota {{

inline constexpr bool    kHasPubKey = true;
// ECDSA P-256, uncompressed point: 0x04 || X || Y.
inline constexpr uint8_t kPubKey[65] = {{
{body}
}};

}}  // namespace aqualink::ota
"""


def main() -> int:
    ap = argparse.ArgumentParser(description="Make the AquaLink OTA signing key pair")
    ap.add_argument("--key", type=Path, default=DEFAULT_KEY, help="private key path")
    args = ap.parse_args()

    if args.key.exists():
        print(f"{args.key} exists; not replacing it", file=sys.stderr)
        return 1
    args.key.parent.mkdir(parents=True, exist_ok=True, mode=0o700)
    priv = ec.generate_private_key(ec.SECP256R1())
    pem = priv.private_bytes(
        serialization.Encoding.PEM,
        serialization.PrivateFormat.PKCS8,
        serialization.NoEncryption(),
    )
    fd = os.open(args.key, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    with os.fdopen(fd, "wb") as f:
        f.write(pem)
    point = priv.public_key().public_bytes(
        serialization.Encoding.X962, serialization.PublicFormat.UncompressedPoint
    )
    HEADER.write_text(header_text(point))
    print(f"private key: {args.key} (back it up; never commit it)")
    print(f"public key:  {HEADER} (commit it, then flash once over USB)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
