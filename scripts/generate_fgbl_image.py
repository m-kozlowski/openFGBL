"""Pad the linked boot image to one sector and append a big-endian CCITT CRC."""
from binascii import crc_hqx
from pathlib import Path
import sys

boot, sector = map(Path, sys.argv[1:])
image = boot.read_bytes()
if not 0x4030 < len(image) <= 0x1fffe or image[0x4024:0x402c] != b"OpenFGBL":
    raise SystemExit("invalid OpenFGBL image or no space for sector CRC")
payload = image.ljust(0x1fffe, b"\xff")
sector.write_bytes(payload + crc_hqx(payload, 0xffff).to_bytes(2, "big"))
