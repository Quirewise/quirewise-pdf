#!/usr/bin/env python3
"""Generate an EXIF-oriented DCT scan fixture.

The self-authored baseline grayscale JPEG payload used by
scan-skew-dct-gray.pdf gets a standard APP1 Exif segment inserted directly
after SOI with IFD0 Orientation = 6 (rotate 90 degrees clockwise).  The PDF
page declares the same 160x120 DeviceGray DCTDecode image, so an editor that
(incorrectly) honoured EXIF orientation would rotate/flip the samples and
change the decoded dimensions relative to the untagged reference fixture.

CAREFUL: constants published for JPEG eXIf (CIPA DC-008) are not needed; PDF
image XObjects have no EXIF semantics, so the stored sample orientation is
the only orientation.  The sample exists to pin that contract.

Usage: make_scan_exif_fixtures.py [EDIT_FIXTURE_DIR]
"""
import base64
import os
import struct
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


def exif_app1(orientation):
    tiff = bytearray()
    tiff += b"II" + struct.pack("<H", 42) + struct.pack("<I", 8)
    tiff += struct.pack("<H", 1)
    tiff += struct.pack("<HHI", 0x0112, 3, 1)
    tiff += struct.pack("<HH", orientation, 0)
    tiff += struct.pack("<I", 0)
    payload = b"Exif\x00\x00" + bytes(tiff)
    return b"\xff\xe1" + struct.pack(">H", len(payload) + 2) + payload


def main():
    fixtures = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, "..", "fixtures", "edit")
    fixtures = os.path.abspath(fixtures)
    with open(os.path.join(HERE, "data", "scan-skew-gray.q85.b64"), "r", encoding="ascii") as f:
        jpeg = base64.b64decode(f.read().strip())
    if jpeg[:2] != b"\xff\xd8":
        raise SystemExit("unexpected JPEG payload")
    tagged = jpeg[:2] + exif_app1(6) + jpeg[2:]
    content = b"q 160 0 0 120 0 0 cm /Im0 Do Q"
    image_dict = (b"<< /Type /XObject /Subtype /Image /Width 160 /Height 120 "
                  b"/ColorSpace /DeviceGray /BitsPerComponent 8 /Filter /DCTDecode "
                  b"/Length " + str(len(tagged)).encode("ascii") + b" >>")
    objects = [
        b"<< /Type /Catalog /Pages 2 0 R >>",
        b"<< /Type /Pages /Kids [3 0 R] /Count 1 /MediaBox [0 0 160 120] >>",
        b"<< /Type /Page /Parent 2 0 R /Resources << /XObject << /Im0 5 0 R >> >> "
        b"/Contents 4 0 R >>",
        b"<< /Length " + str(len(content)).encode("ascii") + b" >>\nstream\n" +
        content + b"\nendstream",
        image_dict + b"\nstream\n" + tagged + b"\nendstream",
    ]
    out = build_pdf(objects)
    dst = os.path.join(fixtures, "scan-exif-gray.pdf")
    with open(dst, "wb") as f:
        f.write(out)
    print(os.path.basename(dst), len(out), "jpeg", len(jpeg), "tagged", len(tagged))


if __name__ == "__main__":
    main()
