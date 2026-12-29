#!/usr/bin/env python3
"""Writes a small display profile of the matrix/shaper kind (sRGB's primaries, parametric and table curves, calibration
curves), a seed for tests/fuzz/fuzz_icc.cpp.

usage: make_icc_seed.py OUTPUT.icc
"""

import struct
import sys


def fixed(value):
    return struct.pack(">i", int(round(value * 65536)))


def tag(kind, body):
    data = kind.encode() + b"\0\0\0\0" + body
    return data + b"\0" * (-len(data) % 4)


def main():
    srgb = [[0.4360747, 0.3850649, 0.1430804], [0.2225045, 0.7168786, 0.0606169], [0.0139322, 0.0971045, 0.7141733]]
    tags = []
    for c, name in enumerate(["r", "g", "b"]):
        tags.append((name + "XYZ", tag("XYZ ", b"".join(fixed(srgb[r][c]) for r in range(3)))))
    # red: the sRGB curve (parametric type 3), green: gamma 2.2, blue: a table
    tags.append(("rTRC", tag("para", struct.pack(">HH", 3, 0) + b"".join(fixed(p) for p in (2.4, 1 / 1.055, 0.055 / 1.055, 1 / 12.92, 0.04045)))))
    tags.append(("gTRC", tag("curv", struct.pack(">IH", 1, int(2.2 * 256)))))
    table = [int(65535 * (i / 15) ** 2.2) for i in range(16)]
    tags.append(("bTRC", tag("curv", struct.pack(">I", len(table)) + struct.pack(">16H", *table))))
    # calibration: a table of 3 channels, 8 entries of 2 bytes
    entries = [int(65535 * i / 7 * 0.9) for i in range(8)]
    tags.append(("vcgt", tag("vcgt", struct.pack(">IHHH", 0, 3, 8, 2) + struct.pack(">24H", *(entries * 3)))))
    tags.append(("desc", tag("desc", struct.pack(">I", 5) + b"seed\0")))

    header = bytearray(128)
    header[8] = 2
    header[12:16] = b"mntr"
    header[16:20] = b"RGB "
    header[20:24] = b"XYZ "
    header[36:40] = b"acsp"
    offset = 128 + 4 + 12 * len(tags)
    table_bytes = struct.pack(">I", len(tags))
    data = b""
    for name, body in tags:
        table_bytes += name.encode() + struct.pack(">II", offset + len(data), len(body))
        data += body
    profile = bytes(header) + table_bytes + data
    profile = struct.pack(">I", len(profile)) + profile[4:]
    with open(sys.argv[1], "wb") as out:
        out.write(profile)


if __name__ == "__main__":
    main()
