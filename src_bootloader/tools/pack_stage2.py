#!/usr/bin/env python3
"""
Pack & sign (CRC32) StratosNX Stage 2 DRAM binary (bootmenu.bin).
Patches image_size (offset 0x10) and payload_crc32 (offset 0x14) in the 64-byte SNX2 header.
"""
import struct
import sys
import zlib

STAGE2_MAGIC = 0x32584E53  # "SNX2"
HDR_SIZE = 64


def main() -> int:
    if len(sys.argv) != 2:
        print(f"Usage: {sys.argv[0]} <bootmenu.bin>")
        return 1

    path = sys.argv[1]
    with open(path, "rb") as f:
        data = bytearray(f.read())

    if len(data) < HDR_SIZE + 64:
        print(f"ERROR: Stage 2 binary too small ({len(data)} B)")
        return 1

    magic, ver, load_addr, entry_addr, _, _, bss_end, flags = struct.unpack_from("<8I", data, 0)
    if magic != STAGE2_MAGIC:
        print(f"ERROR: Invalid Stage 2 magic 0x{magic:08X} (expected 0x{STAGE2_MAGIC:08X})")
        return 1

    # Pad to 16-byte boundary
    while len(data) % 16 != 0:
        data.append(0)

    image_size = len(data)
    payload_crc = zlib.crc32(data[HDR_SIZE:]) & 0xFFFFFFFF

    struct.pack_into("<II", data, 0x10, image_size, payload_crc)

    with open(path, "wb") as f:
        f.write(data)

    print(
        f"[PACK] {path}: size={image_size} B (0x{image_size:X}), "
        f"load=0x{load_addr:08X}, entry=0x{entry_addr:08X}, "
        f"bss_end=0x{bss_end:08X}, crc32=0x{payload_crc:08X}, flags=0x{flags:X}"
    )
    if bss_end >= 0x81F00000:
        print(f"ERROR: bss_end 0x{bss_end:08X} exceeds Stage 2 DRAM limit 0x81F00000!")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
