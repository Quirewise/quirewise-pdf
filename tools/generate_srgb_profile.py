#!/usr/bin/env python3
"""Generate the self-authored sRGB display profile bundled by Quirewise PDF.

Only standard colourimetry constants/formulas are used; no third-party ICC
profile, lookup table or source file is read. Output follows ICC.1:2001-04
(v2 matrix/shaper display profile, PCS D50) with the sRGB primaries and
encoding curve evaluated by this script.
"""
import argparse
import math
import struct


def s15fixed16(value):
    return int(round(value * 65536.0)) & 0xFFFFFFFF


def xyz_type(x, y, z):
    return b"XYZ " + b"\0" * 4 + struct.pack(">III", s15fixed16(x),
                                              s15fixed16(y),
                                              s15fixed16(z))


def text_type(text):
    return b"text" + b"\0" * 4 + text.encode("ascii") + b"\0"


def desc_type(text):
    raw = text.encode("ascii") + b"\0"
    out = b"desc" + b"\0" * 4 + struct.pack(">I", len(raw)) + raw
    while len(out) % 4:
        out += b"\0"
    return out + struct.pack(">IIHB", 0, 0, 0, 0) + b"\0" * 67


def curve_type(samples=1024):
    table = []
    for i in range(samples):
        device = i / (samples - 1)
        if device <= 0.04045:
            linear = device / 12.92
        else:
            linear = ((device + 0.055) / 1.055) ** 2.4
        table.append(max(0, min(65535, int(round(linear * 65535.0)))))
    return b"curv" + b"\0" * 4 + struct.pack(">I", samples) + \
        struct.pack(">" + "H" * samples, *table)


def mat_mul(a, b):
    return [[sum(a[i][k] * b[k][j] for k in range(3))
             for j in range(3)] for i in range(3)]


def mat_vec(a, v):
    return [sum(a[i][k] * v[k] for k in range(3)) for i in range(3)]


def inverse(m):
    a, b, c = m[0]
    d, e, f = m[1]
    g, h, i = m[2]
    det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g)
    return [
        [(e * i - f * h) / det, (c * h - b * i) / det,
         (b * f - c * e) / det],
        [(f * g - d * i) / det, (a * i - c * g) / det,
         (c * d - a * f) / det],
        [(d * h - e * g) / det, (b * g - a * h) / det,
         (a * e - b * d) / det],
    ]


def srgb_to_d50():
    # sRGB primaries (IEC 61966-2-1) and D65 white as standard xy facts.
    primaries = [(0.64, 0.33), (0.30, 0.60), (0.15, 0.06)]
    columns = [[x / y, 1.0, (1.0 - x - y) / y] for x, y in primaries]
    m = [[columns[j][i] for j in range(3)] for i in range(3)]
    d65_xy = (0.3127, 0.3290)
    white = [d65_xy[0] / d65_xy[1], 1.0,
             (1.0 - d65_xy[0] - d65_xy[1]) / d65_xy[1]]
    scale = mat_vec(inverse(m), white)
    rgb_to_xyz_d65 = [[m[i][j] * scale[j] for j in range(3)]
                     for i in range(3)]
    # Bradford chromatic adaptation D65 -> ICC PCS D50.
    bradford = [[0.8951, 0.2664, -0.1614],
                [-0.7502, 1.7135, 0.0367],
                [0.0389, -0.0685, 1.0296]]
    inv_bradford = inverse(bradford)
    src = mat_vec(bradford, white)
    dst = mat_vec(bradford, [0.9642, 1.0, 0.8249])
    diag = [[dst[i] / src[i] if i == j else 0.0 for j in range(3)]
            for i in range(3)]
    adaptation = mat_mul(inv_bradford, mat_mul(diag, bradford))
    return mat_mul(adaptation, rgb_to_xyz_d65)


def build_profile():
    matrix = srgb_to_d50()
    r_xyz = [matrix[0][0], matrix[1][0], matrix[2][0]]
    g_xyz = [matrix[0][1], matrix[1][1], matrix[2][1]]
    b_xyz = [matrix[0][2], matrix[1][2], matrix[2][2]]
    trc = curve_type()
    tags = [
        (b"desc", desc_type("Quirewise self-authored sRGB display profile")),
        (b"cprt", text_type("Copyright (c) 2026 Quirewise contributors; "
                            "Apache-2.0; no third-party profile data")),
        (b"wtpt", xyz_type(0.9642, 1.0, 0.8249)),
        (b"rXYZ", xyz_type(*r_xyz)),
        (b"gXYZ", xyz_type(*g_xyz)),
        (b"bXYZ", xyz_type(*b_xyz)),
        (b"rTRC", trc),
        (b"gTRC", trc),
        (b"bTRC", trc),
    ]
    # Tags are written in ascending signature order; identical TRC payloads
    # share one offset (ICC permits shared tag data).
    tags.sort(key=lambda item: item[0])
    offset = 128 + 4 + 12 * len(tags)
    table = b""
    payload = b""
    offsets = {}
    for signature, data in tags:
        if data in offsets:
            at = offsets[data]
        else:
            at = offset + len(payload)
            offsets[data] = at
            payload += data
            while len(payload) % 4:
                payload += b"\0"
        table += struct.pack(">4sII", signature, at, len(data))
    total = offset + len(payload)
    header = bytearray(128)
    struct.pack_into(">I", header, 0, total)
    struct.pack_into(">I", header, 8, 0x02100000)  # ICC 2.1.0
    header[12:16] = b"mntr"
    header[16:20] = b"RGB "
    header[20:24] = b"XYZ "
    struct.pack_into(">HHHHHH", header, 24, 2026, 12, 24, 0, 0, 0)
    header[36:40] = b"acsp"
    header[40:44] = b"MSFT"
    header[44:48] = b"QW  "
    header[48:52] = b"sRGB"
    # attributes[0]=device, [1]=illuminant source; rendering intent
    struct.pack_into(">Q", header, 56, 0)
    struct.pack_into(">I", header, 64, 0)
    struct.pack_into(">III", header, 68, s15fixed16(0.9642),
                     s15fixed16(1.0), s15fixed16(0.8249))
    header[80:84] = b"QW  "
    return bytes(header) + struct.pack(">I", len(tags)) + table + payload


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("-o", "--output", required=True)
    args = parser.parse_args()
    profile = build_profile()
    with open(args.output, "wb") as handle:
        handle.write(profile)
    print("wrote %s (%d bytes)" % (args.output, len(profile)))


if __name__ == "__main__":
    main()
