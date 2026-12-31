#!/usr/bin/env python3
"""Generate the coloured scan fixture for the RGB scan-target tests.

Reads the self-authored 160x120 DeviceGray skew fixture (scan-skew-gray.pdf),
takes its uncompressed Gray8 image samples and rebuilds the same skewed page
with a DeviceRGB image: R=G=gray, B=(3*gray/4 + 20).  The R and G channels stay
identical so a per-channel rotation must keep R==G byte-for-byte, while B is
different and exercises the third channel.

Usage: make_scan_rgb_fixtures.py [EDIT_FIXTURE_DIR]
"""
import os
import re
import sys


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


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    fixtures = sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, "..", "fixtures", "edit")
    fixtures = os.path.abspath(fixtures)
    src = open(os.path.join(fixtures, "scan-skew-gray.pdf"), "rb").read()
    m = re.search(rb"/Subtype\s*/Image.*?/Length\s+19200\s*>>\s*stream\r?\n", src, re.S)
    if not m:
        raise SystemExit("gray scan image stream not found")
    start = m.end()
    gray = src[start:start + 19200]
    if len(gray) != 19200 or not re.search(rb"/Width\s+160\b", m.group(0)) or \
       not re.search(rb"/Height\s+120\b", m.group(0)):
        raise SystemExit("unexpected gray scan fixture layout")
    rgb = bytearray(160 * 120 * 3)
    for i, value in enumerate(gray):
        rgb[i * 3] = value
        rgb[i * 3 + 1] = value
        rgb[i * 3 + 2] = (value * 3 // 4 + 20) & 0xFF
    content = b"q 160 0 0 120 0 0 cm /Im0 Do Q"
    image_dict = (b"<< /Type /XObject /Subtype /Image /Width 160 /Height 120 "
                  b"/ColorSpace /DeviceRGB /BitsPerComponent 8 /Length " +
                  str(len(rgb)).encode("ascii") + b" >>")
    objects = [
        b"<< /Type /Catalog /Pages 2 0 R >>",
        b"<< /Type /Pages /Kids [3 0 R] /Count 1 /MediaBox [0 0 160 120] >>",
        b"<< /Type /Page /Parent 2 0 R /Resources << /XObject << /Im0 5 0 R >> >> "
        b"/Contents 4 0 R >>",
        b"<< /Length " + str(len(content)).encode("ascii") + b" >>\nstream\n" +
        content + b"\nendstream",
        image_dict + b"\nstream\n" + bytes(rgb) + b"\nendstream",
    ]
    out = build_pdf(objects)
    dst = os.path.join(fixtures, "scan-skew-rgb.pdf")
    with open(dst, "wb") as f:
        f.write(out)
    print(os.path.basename(dst), len(out))


if __name__ == "__main__":
    main()
