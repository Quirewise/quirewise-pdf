#!/usr/bin/env python3
"""Generate the scan codec/colour fixture corpus.

- scan-skew-dct-gray.pdf / scan-skew-dct-rgb.pdf: the 160x120 skew scan
  images encoded as baseline JPEG (quality 85) from the deterministic base64
  payloads in tools/data/*.q85.b64 and wrapped as /Filter /DCTDecode image
  XObjects on the same page geometry as scan-skew-gray/rgb.pdf.
- scan-reject-*.pdf: small single-image pages that are structurally
  image-only but whose direct draw is outside the editable/scan colour-codec
  contract: DeviceGray+/SMask, 16-bit and 4-bit Gray, Indexed RGB,
  ICCBased RGB, DeviceCMYK, /Decode array, JPXDecode, CCITTFaxDecode and
  JBIG2Decode payloads.

Usage: make_scan_codec_fixtures.py [EDIT_FIXTURE_DIR]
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


def stream(data, extra=b""):
    return (b"<< /Length " + str(len(data)).encode("ascii") + extra +
            b" >>\nstream\n" + data + b"\nendstream")


def jpeg_bytes(name):
    with open(os.path.join(HERE, "data", name), "r", encoding="ascii") as f:
        return base64.b64decode(f.read().strip())


def dct_page(width, height, colorspace, jpeg):
    content = ("q %d 0 0 %d 0 0 cm /Im0 Do Q" % (width, height)).encode()
    image_dict = ("<< /Type /XObject /Subtype /Image /Width %d /Height %d "
                  "/ColorSpace /%s /BitsPerComponent 8 /Filter /DCTDecode /Length %d >>"
                  % (width, height, colorspace, len(jpeg))).encode()
    objects = [
        b"<< /Type /Catalog /Pages 2 0 R >>",
        ("<< /Type /Pages /Kids [3 0 R] /Count 1 /MediaBox [0 0 %d %d] >>"
         % (width, height)).encode(),
        b"<< /Type /Page /Parent 2 0 R /Resources << /XObject << /Im0 5 0 R >> >> "
        b"/Contents 4 0 R >>",
        stream(content),
        image_dict + b"\nstream\n" + jpeg + b"\nendstream",
    ]
    return build_pdf(objects)


def reject_page(image_dict, image_data, extras=(), side=8, media=100):
    content = ("q %d 0 0 %d 0 0 cm /Im0 Do Q" % (media, media)).encode()
    objects = [
        b"<< /Type /Catalog /Pages 2 0 R >>",
        ("<< /Type /Pages /Kids [3 0 R] /Count 1 /MediaBox [0 0 %d %d] >>"
         % (media, media)).encode(),
        b"<< /Type /Page /Parent 2 0 R /Resources << /XObject << /Im0 5 0 R >> >> "
        b"/Contents 4 0 R >>",
        stream(content),
        (b"<< /Type /XObject /Subtype /Image /Width " +
         str(side).encode() + b" /Height " + str(side).encode() + b" " +
         image_dict + b" /Length " + str(len(image_data)).encode() + b" >>\nstream\n" +
         image_data + b"\nendstream"),
    ]
    objects.extend(extras)
    return build_pdf(objects)


def main():
    fixtures = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, "..", "fixtures", "edit")
    fixtures = os.path.abspath(fixtures)
    gray = jpeg_bytes("scan-skew-gray.q85.b64")
    rgb = jpeg_bytes("scan-skew-rgb.q85.b64")
    out = {
        "scan-skew-dct-gray.pdf": dct_page(160, 120, "DeviceGray", gray),
        "scan-skew-dct-rgb.pdf": dct_page(160, 120, "DeviceRGB", rgb),
    }
    side = 8
    px = side * side
    smask = stream(bytes([0xFF]) * px)
    smask_dict = (b"<< /Type /XObject /Subtype /Image /Width 8 /Height 8 "
                  b"/ColorSpace /DeviceGray /BitsPerComponent 8 /Length 64 >>")
    out["scan-reject-gray-smask.pdf"] = reject_page(
        b"/ColorSpace /DeviceGray /BitsPerComponent 8 /SMask 6 0 R",
        bytes((i * 37 + 11) & 0xFF for i in range(px)),
        extras=(smask_dict + b"\nstream\n" + bytes([0xFF]) * px + b"\nendstream",))
    out["scan-reject-gray16.pdf"] = reject_page(
        b"/ColorSpace /DeviceGray /BitsPerComponent 16",
        bytes((i * 13 + 7) & 0xFF for i in range(px * 2)))
    out["scan-reject-gray4.pdf"] = reject_page(
        b"/ColorSpace /DeviceGray /BitsPerComponent 4",
        bytes((i * 5 + 3) & 0xFF for i in range(px // 2)))
    out["scan-reject-indexed.pdf"] = reject_page(
        b"/ColorSpace [/Indexed /DeviceRGB 1 <FF00000000FF>] /BitsPerComponent 8",
        bytes((i * 7) & 0xFF for i in range(px)))
    out["scan-reject-icc.pdf"] = reject_page(
        b"/ColorSpace [/ICCBased 6 0 R] /BitsPerComponent 8",
        bytes((i * 11 + 5) & 0xFF for i in range(px * 3)),
        extras=(b"<< /N 3 /Length 128 >>\nstream\n" + bytes(128) + b"\nendstream",))
    out["scan-reject-cmyk.pdf"] = reject_page(
        b"/ColorSpace /DeviceCMYK /BitsPerComponent 8",
        bytes((i * 17 + 2) & 0xFF for i in range(px * 4)))
    out["scan-reject-decode.pdf"] = reject_page(
        b"/ColorSpace /DeviceRGB /BitsPerComponent 8 /Decode [1 0 1 0 1 0]",
        bytes((i * 19 + 1) & 0xFF for i in range(px * 3)))
    out["scan-reject-jpx.pdf"] = reject_page(
        b"/ColorSpace /DeviceRGB /BitsPerComponent 8 /Filter /JPXDecode",
        bytes(range(64)))
    out["scan-reject-ccitt.pdf"] = reject_page(
        b"/ColorSpace /DeviceGray /BitsPerComponent 8 /Filter /CCITTFaxDecode "
        b"/DecodeParms << /K 0 /Columns 8 /Rows 8 >>",
        bytes([0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55]))
    out["scan-reject-jbig2.pdf"] = reject_page(
        b"/ColorSpace /DeviceGray /BitsPerComponent 8 /Filter /JBIG2Decode",
        bytes([0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07]))
    for name, data in out.items():
        with open(os.path.join(fixtures, name), "wb") as f:
            f.write(data)
        print(name, len(data))
    del smask


if __name__ == "__main__":
    main()
