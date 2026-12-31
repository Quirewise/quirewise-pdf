#!/usr/bin/env python3
"""Generate self-authored PDF fixtures for the ALG3 page-box reframe tests.

Usage: make_scan_reframe_fixtures.py OUTPUT_DIR

Both fixtures are single IMAGE_ONLY pages whose page tree carries an inherited
/MediaBox; one also carries an inherited /CropBox.  The page paints one 8x8
DeviceGray image scaled by the content CTM so the placed unit-square rectangle
crosses the page boxes:

- reframe-inherited-crop.pdf: MediaBox [0 0 100 100], CropBox [10 10 90 90],
  content `q 100 0 0 100 5 5 cm /Im0 Do Q` -> placed rect [5 5 105 105];
  both boxes must grow (flags 3).
- reframe-crop-only.pdf: MediaBox [0 0 100 100], CropBox [20 20 80 80],
  content `q 100 0 0 100 0 0 cm /Im0 Do Q` -> placed rect [0 0 100 100];
  only the explicit CropBox must grow (flags 2).
"""
import os
import sys

IMAGE_SIDE = 8
IMAGE_DATA = bytes(((x * 29 + y * 53 + 17) & 0xFF)
                   for y in range(IMAGE_SIDE) for x in range(IMAGE_SIDE))


def stream_body(dictionary, data):
    return dictionary + b"\nstream\n" + data + b"\nendstream"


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


def make(media, crop, content, image_bytes):
    image = b"<< /Type /XObject /Subtype /Image /Width 8 /Height 8 " \
            b"/ColorSpace /DeviceGray /BitsPerComponent 8 /Length " + \
            str(len(image_bytes)).encode("ascii") + b" >>"
    objects = [
        b"<< /Type /Catalog /Pages 2 0 R >>",
        ("<< /Type /Pages /Kids [3 0 R] /Count 1 /MediaBox [%s] "
         "/CropBox [%s] >>" % (media, crop)).encode("ascii"),
        b"<< /Type /Page /Parent 2 0 R /Resources << /XObject << /Im0 5 0 R "
        b">> >> /Contents 4 0 R >>",
        stream_body(b"<< /Length %d >>" % len(content), content),
        stream_body(image, image_bytes),
    ]
    return build_pdf(objects)


def main():
    outdir = sys.argv[1] if len(sys.argv) > 1 else "."
    os.makedirs(outdir, exist_ok=True)
    fixtures = {
        "reframe-inherited-crop.pdf": make(
            "0 0 100 100", "10 10 90 90",
            b"q 100 0 0 100 5 5 cm /Im0 Do Q", IMAGE_DATA),
        "reframe-crop-only.pdf": make(
            "0 0 100 100", "20 20 80 80",
            b"q 100 0 0 100 0 0 cm /Im0 Do Q", IMAGE_DATA),
    }
    for name, data in fixtures.items():
        path = os.path.join(outdir, name)
        with open(path, "wb") as f:
            f.write(data)
        print(name, len(data))


if __name__ == "__main__":
    main()
