#!/usr/bin/env python3
"""Generate CCITTFaxDecode scan fixtures (Group 4, Group 3 1D/2D).

The encoded streams in tools/data/ccitt-stream-{g4,g3-1d,g3-2d}.b64 were
produced by tests/tools/ccitt_stream_tool.c from the deterministic
160x120 bilevel quantization of scan-lowbit-gray.orig.raw (1 = black ink where
the gray sample is < 128) through the public quirewise-ccitt encoders.
This wrapper rebuilds the same 160x120 DeviceGray 1-bit pages with
CCITTFaxDecode:

- scan-ccitt-g4-gray.pdf:          K=-1, Columns 160, Rows 120;
- scan-ccitt-g3-1d-gray.pdf:       K=0,  Columns 160, Rows 120;
- scan-ccitt-g3-2d-gray.pdf:       K=1,  Columns 160, Rows 120, EndOfLine,
                                   BlackIs1 true (accepted, no visual flip);
- scan-ccitt-g4-flate-gray.pdf:    Filter [/FlateDecode /CCITTFaxDecode] with
                                   DecodeParms [null <<...>>];
- scan-reject-ccitt-align.pdf:     EncodedByteAlign true (unsupported);
- scan-reject-ccitt-damaged.pdf:   DamagedRowsBeforeError 1 (unsupported);
- scan-reject-ccitt-columns.pdf:   Columns 200 != image width 160;
- scan-reject-ccitt-imagemask.pdf: ImageMask true (stencils remain rejected).

Usage: make_scan_ccitt_fixtures.py [EDIT_FIXTURE_DIR]
"""
import base64
import os
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
DATA = os.path.join(HERE, "data")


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


def stream_bytes(name):
    with open(os.path.join(DATA, name), "r", encoding="ascii") as f:
        return base64.b64decode(f.read().strip())


def ccitt_page(width, height, image_dict_prefix, data):
    content = ("q %d 0 0 %d 0 0 cm /Im0 Do Q" % (width, height)).encode("ascii")
    image_dict = (b"<< /Type /XObject /Subtype /Image /Width " +
                  str(width).encode("ascii") + b" /Height " +
                  str(height).encode("ascii") + b" " + image_dict_prefix +
                  b" /Length " + str(len(data)).encode("ascii") + b" >>")
    objects = [
        b"<< /Type /Catalog /Pages 2 0 R >>",
        ("<< /Type /Pages /Kids [3 0 R] /Count 1 /MediaBox [0 0 %d %d] >>"
         % (width, height)).encode("ascii"),
        b"<< /Type /Page /Parent 2 0 R /Resources << /XObject << /Im0 5 0 R >> >> "
        b"/Contents 4 0 R >>",
        b"<< /Length " + str(len(content)).encode("ascii") + b" >>\nstream\n" +
        content + b"\nendstream",
        image_dict + b"\nstream\n" + data + b"\nendstream",
    ]
    return build_pdf(objects)


def main():
    fixtures = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, "..", "fixtures", "edit")
    fixtures = os.path.abspath(fixtures)
    w, h = 160, 120
    base = b"/ColorSpace /DeviceGray /BitsPerComponent 1 /Filter /CCITTFaxDecode"
    g4 = stream_bytes("ccitt-stream-g4.b64")
    g31 = stream_bytes("ccitt-stream-g3-1d.b64")
    g32 = stream_bytes("ccitt-stream-g3-2d.b64")
    outputs = {
        "scan-ccitt-g4-gray.pdf": (base +
            b" /DecodeParms << /K -1 /Columns 160 /Rows 120 >>", g4),
        "scan-ccitt-g3-1d-gray.pdf": (base +
            b" /DecodeParms << /K 0 /Columns 160 /Rows 120 >>", g31),
        "scan-ccitt-g3-2d-gray.pdf": (base +
            b" /DecodeParms << /K 1 /Columns 160 /Rows 120 /EndOfLine true /BlackIs1 true >>", g32),
        "scan-ccitt-g4-flate-gray.pdf": (
            b"/ColorSpace /DeviceGray /BitsPerComponent 1 "
            b"/Filter [/FlateDecode /CCITTFaxDecode] "
            b"/DecodeParms [null << /K -1 /Columns 160 /Rows 120 >>]",
            zlib.compress(g4, 9)),
        "scan-reject-ccitt-align.pdf": (base +
            b" /DecodeParms << /K -1 /Columns 160 /Rows 120 /EncodedByteAlign true >>", g4),
        "scan-reject-ccitt-damaged.pdf": (base +
            b" /DecodeParms << /K -1 /Columns 160 /Rows 120 /DamagedRowsBeforeError 1 >>", g4),
        "scan-reject-ccitt-columns.pdf": (base +
            b" /DecodeParms << /K -1 /Columns 200 /Rows 120 >>", g4),
        "scan-reject-ccitt-imagemask.pdf": (
            b"/ImageMask true /ColorSpace /DeviceGray /BitsPerComponent 1 "
            b"/Filter /CCITTFaxDecode /DecodeParms << /K -1 /Columns 160 /Rows 120 >>",
            g4),
    }
    for name, (prefix, data) in outputs.items():
        pdf = ccitt_page(w, h, prefix, data)
        with open(os.path.join(fixtures, name), "wb") as f:
            f.write(pdf)
        print(name, len(pdf))


if __name__ == "__main__":
    main()
