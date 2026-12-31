#!/usr/bin/env python3
"""Generate perspective-quad and dewarp scan fixtures.

- scan-quad-gray/rgb.pdf: 260x220 photo-style page (dark background 35 with a
  white 160x120 text page rotated 5 degrees, so Vision document-quad can find
  four corners -> rect about 159x119).
- scan-dewarp-gray/rgb.pdf: 160x120 copy of the scan-skew-gray page whose
  rows were shifted by 3*sin(2*pi*x/80) pixels (band-correlation dewarp input).
- RGB variants derive R=G=gray and B=(3*gray/4 + 20) so per-channel warps
  keep R==G and differ in B.

The raw gray payloads are the deterministic base64 files under tools/data;
this generator is stdlib-only and reproducible.

Usage: make_scan_geom_fixtures.py [EDIT_FIXTURE_DIR]
"""
import base64
import os
import sys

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


def gray_payload(name):
    with open(os.path.join(HERE, "data", name), "r", encoding="ascii") as f:
        return base64.b64decode(f.read().strip())


def rgb_from_gray(gray):
    out = bytearray(len(gray) * 3)
    for i, value in enumerate(gray):
        out[i * 3] = value
        out[i * 3 + 1] = value
        out[i * 3 + 2] = (value * 3 // 4 + 20) & 0xFF
    return bytes(out)


def page_pdf(width, height, colorspace, image_bytes):
    content = ("q %d 0 0 %d 0 0 cm /Im0 Do Q" % (width, height)).encode()
    image_dict = ("<< /Type /XObject /Subtype /Image /Width %d /Height %d "
                  "/ColorSpace /%s /BitsPerComponent 8 /Length %d >>"
                  % (width, height, colorspace, len(image_bytes))).encode()
    objects = [
        b"<< /Type /Catalog /Pages 2 0 R >>",
        ("<< /Type /Pages /Kids [3 0 R] /Count 1 /MediaBox [0 0 %d %d] >>"
         % (width, height)).encode(),
        b"<< /Type /Page /Parent 2 0 R /Resources << /XObject << /Im0 5 0 R >> >> "
        b"/Contents 4 0 R >>",
        (b"<< /Length " + str(len(content)).encode("ascii") + b" >>\nstream\n" +
         content + b"\nendstream"),
        image_dict + b"\nstream\n" + image_bytes + b"\nendstream",
    ]
    return build_pdf(objects)


def main():
    fixtures = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, "..", "fixtures", "edit")
    fixtures = os.path.abspath(fixtures)
    quad = gray_payload("scan-quad-gray.gray.b64")
    wave = gray_payload("scan-dewarp-gray.gray.b64")
    assert len(quad) == 260 * 220 and len(wave) == 160 * 120
    outputs = {
        "scan-quad-gray.pdf": page_pdf(260, 220, "DeviceGray", quad),
        "scan-quad-rgb.pdf": page_pdf(260, 220, "DeviceRGB", rgb_from_gray(quad)),
        "scan-dewarp-gray.pdf": page_pdf(160, 120, "DeviceGray", wave),
        "scan-dewarp-rgb.pdf": page_pdf(160, 120, "DeviceRGB", rgb_from_gray(wave)),
    }
    for name, data in outputs.items():
        with open(os.path.join(fixtures, name), "wb") as f:
            f.write(data)
        print(name, len(data))


if __name__ == "__main__":
    main()
