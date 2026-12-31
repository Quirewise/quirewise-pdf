#!/usr/bin/env python3
"""Generate the /Interpolate flag fixtures for image rewrite tests.

interpolate-true.pdf / interpolate-false.pdf are self-authored 8x8 DeviceRGB
image-only pages whose image XObject carries `/Interpolate true|false`.  A
replacement image must keep the flag (viewer rendering hint), while the
placement CTM (content stream / /Rotate / rotate_draw) carries orientation.

Usage: make_edit_flags_fixtures.py [EDIT_FIXTURE_DIR]
"""
import os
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


def make(flag):
    content = b"q 8 0 0 8 0 0 cm /Im0 Do Q"
    rgb = bytes(((i * 29 + 7) & 0xFF) for i in range(8 * 8 * 3))
    objects = [
        b"<< /Type /Catalog /Pages 2 0 R >>",
        b"<< /Type /Pages /Kids [3 0 R] /Count 1 /MediaBox [0 0 8 8] >>",
        b"<< /Type /Page /Parent 2 0 R /Resources << /XObject << /Im0 5 0 R >> >> "
        b"/Contents 4 0 R >>",
        b"<< /Length " + str(len(content)).encode("ascii") + b" >>\nstream\n" +
        content + b"\nendstream",
        (b"<< /Type /XObject /Subtype /Image /Width 8 /Height 8 "
         b"/ColorSpace /DeviceRGB /BitsPerComponent 8 /Interpolate " +
         (b"true" if flag else b"false") + b" /Length " +
         str(len(rgb)).encode("ascii") + b" >>\nstream\n" + rgb +
         b"\nendstream"),
    ]
    return build_pdf(objects)


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    fixtures = sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, "..", "fixtures", "edit")
    fixtures = os.path.abspath(fixtures)
    for name, flag in (("interpolate-true.pdf", True),
                       ("interpolate-false.pdf", False)):
        data = make(flag)
        with open(os.path.join(fixtures, name), "wb") as f:
            f.write(data)
        print(name, len(data))


if __name__ == "__main__":
    main()
