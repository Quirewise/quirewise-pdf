#!/usr/bin/env python3
"""Generate low-bit DeviceGray scan fixtures (1/2/4 bits per component).

Reads the self-authored 160x120 DeviceGray 8-bit skew fixture
(scan-skew-gray.pdf) and rebuilds the same page with the samples quantized to
1, 2 or 4 bits per component, packed MSB-first with byte-aligned rows.  The
expanded 8-bit view of such a page is exactly round(quantized * 255 / max);
the original 8-bit samples are stored in tools/data/scan-lowbit-gray.orig.raw
so tests can recompute that expected expansion independently.

Also writes two negative fixtures for the documented rejection matrix:
- scan-reject-rgb4.pdf: 4-bit DeviceRGB (only DeviceGray low-bit is expanded);
- scan-reject-gray1-decode.pdf: 1-bit DeviceGray with a /Decode array.

Usage: make_scan_lowbit_fixtures.py [EDIT_FIXTURE_DIR]
"""
import os
import re
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))


def build_pdf(objects):
    out = bytearray(b"%PDF-1.7\n%\xe2\xe3\xcf\xd3\n")
    offsets = [0]
    for number, body in enumerate(objects, 1):
        offsets.append(len(out))
        out += ("%d 0 obj\n" % number).encode("ascii") + body + b"\nendobj\n"
    xref = len(out)
    out += ("xref\n0 %d\n" % (len(objects) + 1)).encode("ascii")
    out += b"0000000000 65535 f \n"
    for offset in offsets[1:]:
        out += ("%010d 00000 n \n" % offset).encode("ascii")
    out += ("trailer\n<< /Size %d /Root 1 0 R >>\nstartxref\n%d\n%%%%EOF\n" %
            (len(objects) + 1, xref)).encode("ascii")
    return bytes(out)


def scan_page(width, height, image_dict, image_data):
    content = ("q %d 0 0 %d 0 0 cm /Im0 Do Q" % (width, height)).encode("ascii")
    objects = [
        b"<< /Type /Catalog /Pages 2 0 R >>",
        ("<< /Type /Pages /Kids [3 0 R] /Count 1 /MediaBox [0 0 %d %d] >>"
         % (width, height)).encode("ascii"),
        b"<< /Type /Page /Parent 2 0 R /Resources << /XObject << /Im0 5 0 R >> >> "
        b"/Contents 4 0 R >>",
        b"<< /Length " + str(len(content)).encode("ascii") + b" >>\nstream\n" +
        content + b"\nendstream",
        b"<< /Type /XObject /Subtype /Image /Width " + str(width).encode("ascii") +
        b" /Height " + str(height).encode("ascii") + b" " + image_dict +
        b" /Length " + str(len(image_data)).encode("ascii") + b" >>\nstream\n" +
        image_data + b"\nendstream",
    ]
    return build_pdf(objects)


def pack_lowbit(gray, width, height, bits):
    shift = 8 - bits
    row_bytes = (width * bits + 7) // 8
    out = bytearray(row_bytes * height)
    for y in range(height):
        base = y * row_bytes
        for x in range(width):
            sample = gray[y * width + x] >> shift
            bit = x * bits
            out[base + (bit >> 3)] |= sample << (8 - bits - (bit & 7))
    return bytes(out)


def main():
    fixtures = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, "..", "fixtures", "edit")
    fixtures = os.path.abspath(fixtures)
    src = open(os.path.join(fixtures, "scan-skew-gray.pdf"), "rb").read()
    m = re.search(rb"/Subtype\s*/Image.*?/Length\s+19200\s*>>\s*stream\r?\n", src, re.S)
    if not m:
        raise SystemExit("gray scan image stream not found")
    gray = src[m.end():m.end() + 19200]
    if len(gray) != 19200 or not re.search(rb"/Width\s+160\b", m.group(0)) or \
       not re.search(rb"/Height\s+120\b", m.group(0)):
        raise SystemExit("unexpected gray scan fixture layout")
    data_dir = os.path.join(HERE, "data")
    with open(os.path.join(data_dir, "scan-lowbit-gray.orig.raw"), "wb") as f:
        f.write(gray)
    for bits in (1, 2, 4):
        packed = pack_lowbit(gray, 160, 120, bits)
        pdf = scan_page(160, 120,
                        b"/ColorSpace /DeviceGray /BitsPerComponent " + str(bits).encode("ascii"),
                        packed)
        name = "scan-lowbit-gray%d.pdf" % bits
        with open(os.path.join(fixtures, name), "wb") as f:
            f.write(pdf)
        print(name, len(pdf), "packed", len(packed))
    packed4 = pack_lowbit(gray, 160, 120, 4)
    pdf = scan_page(160, 120,
                    b"/ColorSpace /DeviceGray /BitsPerComponent 4 /Filter /FlateDecode",
                    zlib.compress(packed4, 9))
    name = "scan-lowbit-gray4-flate.pdf"
    with open(os.path.join(fixtures, name), "wb") as f:
        f.write(pdf)
    print(name, len(pdf))
    rgb4 = bytes((i * 29 + 3) & 0xFF for i in range(8 * 12))
    pdf = scan_page(8, 8, b"/ColorSpace /DeviceRGB /BitsPerComponent 4", rgb4)
    with open(os.path.join(fixtures, "scan-reject-rgb4.pdf"), "wb") as f:
        f.write(pdf)
    print("scan-reject-rgb4.pdf", len(pdf))
    gray1_decode = bytes((i * 53 + 17) & 0xFF for i in range(8))
    pdf = scan_page(8, 8, b"/ColorSpace /DeviceGray /BitsPerComponent 1 /Decode [1 0]", gray1_decode)
    with open(os.path.join(fixtures, "scan-reject-gray1-decode.pdf"), "wb") as f:
        f.write(pdf)
    print("scan-reject-gray1-decode.pdf", len(pdf))


if __name__ == "__main__":
    main()
