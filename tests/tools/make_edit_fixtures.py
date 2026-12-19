#!/usr/bin/env python3
"""Generate self-authored PDF fixtures for the M3 PDF-D1 editing tests.

All fixtures here are synthesized by this script (no third-party PDF bytes).
They deliberately exercise object sharing that ordinary page-generation tools
rarely emit: one image XObject painted twice, two pages sharing one /Contents
stream and one resource dictionary, and non-image Do operands (Form XObject,
inline image data, missing resource) alongside unsupported image kinds.

Usage: make_edit_fixtures.py OUTPUT_DIR
"""

import os
import sys
import zlib


def stream_body(dictionary, data):
    entries = dictionary.strip()
    if not entries.startswith(b"<<"):
        entries = b"<<\n" + entries + b"\n>>"
    # /Length is always the final entry we add, matching the byte count.
    return entries + b"\nstream\n" + data + b"\nendstream"


def build_pdf(objects):
    """objects: list of bytes bodies; object numbers are 1..len(objects)."""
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


def rgb_samples(width, height):
    special = [
        (10, 20, 30),
        (255, 0, 0),
        (0, 255, 0),
        (0, 0, 255),
        (255, 255, 255),
        (0, 0, 0),
        (128, 64, 32),
        (1, 2, 3),
    ]
    out = bytearray()
    for y in range(height):
        for x in range(width):
            index = y * width + x
            if index < len(special):
                r, g, b = special[index]
            else:
                r = (x * 17 + y * 3 + 5) % 256
                g = (y * 19 + x * 5 + 20) % 256
                b = (x * 7 + y * 29 + 40) % 256
            out += bytes((r, g, b))
    return bytes(out)


def gray_samples(width, height):
    return bytes(((x * 13 + y * 7 + (x + y) * 3) % 256)
                 for y in range(height) for x in range(width))


def image_body(width, height, color_space, samples, extra=b""):
    dictionary = (
        "<< /Type /XObject /Subtype /Image /Width %d /Height %d "
        "/ColorSpace %s /BitsPerComponent 8 /Length %d%s >>" %
        (width, height, color_space.decode("ascii"), len(samples),
         extra.decode("ascii"))
    ).encode("ascii")
    return stream_body(dictionary, samples)


def one_page_two_draws():
    rgb = rgb_samples(16, 16)
    content = (b"q 16 0 0 16 10 50 cm /Im0 Do Q\n"
               b"q 16 0 0 16 60 50 cm /Im0 Do Q\n")
    objects = [
        b"<< /Type /Catalog /Pages 2 0 R >>",
        b"<< /Type /Pages /Count 1 /Kids [3 0 R] >>",
        b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] "
        b"/Resources 4 0 R /Contents 5 0 R >>",
        b"<< /XObject 7 0 R >>",
        stream_body(b"<< /Length %d >>" % len(content), content),
        image_body(16, 16, b"/DeviceRGB", rgb),
        b"<< /Im0 6 0 R >>",
    ]
    return build_pdf(objects)


def two_pages_shared():
    rgb = rgb_samples(16, 16)
    compressed = zlib.compress(rgb)
    content = (b"q 16 0 0 16 10 50 cm /Im0 Do Q\n"
               b"q 16 0 0 16 60 50 cm /Im0 Do Q\n")
    objects = [
        b"<< /Type /Catalog /Pages 2 0 R >>",
        b"<< /Type /Pages /Count 2 /Kids [3 0 R 4 0 R] >>",
        b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] "
        b"/Resources 6 0 R /Contents 5 0 R >>",
        b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] "
        b"/Resources 6 0 R /Contents 5 0 R >>",
        stream_body(b"<< /Length %d >>" % len(content), content),
        b"<< /XObject 8 0 R >>",
        image_body(16, 16, b"/DeviceRGB", compressed,
                   b" /Filter /FlateDecode"),
        b"<< /Im0 7 0 R >>",
    ]
    return build_pdf(objects)


def rgb_and_gray():
    rgb = rgb_samples(16, 16)
    gray = gray_samples(8, 8)
    content = (b"q 16 0 0 16 10 50 cm /ImRGB Do Q\n"
               b"q 8 0 0 8 60 50 cm /ImG Do Q\n")
    objects = [
        b"<< /Type /Catalog /Pages 2 0 R >>",
        b"<< /Type /Pages /Count 1 /Kids [3 0 R] >>",
        b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] "
        b"/Resources 4 0 R /Contents 5 0 R >>",
        b"<< /XObject 8 0 R >>",
        stream_body(b"<< /Length %d >>" % len(content), content),
        image_body(16, 16, b"/DeviceRGB", rgb),
        image_body(8, 8, b"/DeviceGray", gray),
        b"<< /ImRGB 6 0 R /ImG 7 0 R >>",
    ]
    return build_pdf(objects)


def unsupported_and_nested():
    rgb = rgb_samples(8, 8)
    cmyk = bytes(((x * 11 + y * 5 + i * 7) % 256)
                 for y in range(4) for x in range(4) for i in range(4))
    jpeg_like = b"\xff\xd8\xff\xe0QuirewiseDCTplaceholder\xff\xd9"
    form_content = b"q 8 0 0 8 0 0 cm /Im0 Do Q\n"
    # The inline image payload deliberately contains the bytes `/Im0 Do` so a
    # scanner that fails to skip BI..EI would report a phantom direct draw.
    content = (
        b"q 8 0 0 8 10 10 cm /Im0 Do Q\n"
        b"BI /W 7 /H 1 /BPC 8 /CS /RGB ID /Im0 Do EI\n"
        b"q 8 0 0 8 30 10 cm /ImDCT Do Q\n"
        b"q 8 0 0 8 50 10 cm /Fm1 Do Q\n"
        b"q 8 0 0 8 70 10 cm /ImCMYK Do Q\n"
        b"q 8 0 0 8 10 70 cm /Missing Do Q\n"
    )
    form_dict = (
        b"<< /Type /XObject /Subtype /Form /BBox [0 0 8 8] "
        b"/Resources << /XObject << /Im0 7 0 R >> >> /Length %d >>" %
        len(form_content)
    )
    objects = [
        b"<< /Type /Catalog /Pages 2 0 R >>",
        b"<< /Type /Pages /Count 1 /Kids [3 0 R] >>",
        b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] "
        b"/Resources 4 0 R /Contents 6 0 R >>",
        b"<< /XObject 5 0 R >>",
        b"<< /Im0 7 0 R /ImDCT 8 0 R /Fm1 9 0 R /ImCMYK 10 0 R >>",
        stream_body(b"<< /Length %d >>" % len(content), content),
        image_body(8, 8, b"/DeviceRGB", rgb),
        image_body(8, 8, b"/DeviceRGB", jpeg_like,
                   b" /Filter /DCTDecode"),
        stream_body(form_dict, form_content),
        image_body(4, 4, b"/DeviceCMYK", cmyk),
    ]
    return build_pdf(objects)


def with_structure():
    """A page with image draw plus root outline/form/tagged-structure entries.

    Composition does not carry those root structures; the editor must report
    the existing composition limitation as a warning while still editing and
    serializing the page.
    """
    rgb = rgb_samples(8, 8)
    content = b"q 8 0 0 8 10 10 cm /Im0 Do Q\n"
    objects = [
        b"<< /Type /Catalog /Pages 2 0 R /Outlines 8 0 R /AcroForm 9 0 R "
        b"/StructTreeRoot 10 0 R >>",
        b"<< /Type /Pages /Count 1 /Kids [3 0 R] >>",
        b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] "
        b"/Resources 4 0 R /Contents 5 0 R >>",
        b"<< /XObject 7 0 R >>",
        stream_body(b"<< /Length %d >>" % len(content), content),
        image_body(8, 8, b"/DeviceRGB", rgb),
        b"<< /Im0 6 0 R >>",
        b"<< /Type /Outlines /Count 0 >>",
        b"<< /Fields [] >>",
        b"<< /Type /StructTreeRoot /K [] >>",
    ]
    return build_pdf(objects)


def array_contents():
    """One page whose /Contents is an indirect array of two streams.

    Each stream paints the same shared image once. Editing the draw in the
    second stream should clone only that stream and the /Contents array, not
    the first stream.
    """
    rgb = rgb_samples(8, 8)
    content0 = b"q 8 0 0 8 10 10 cm /Im0 Do Q\n"
    content1 = b"q 8 0 0 8 30 10 cm /Im0 Do Q\n"
    objects = [
        b"<< /Type /Catalog /Pages 2 0 R >>",
        b"<< /Type /Pages /Count 1 /Kids [3 0 R] >>",
        b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] "
        b"/Resources 4 0 R /Contents 5 0 R >>",
        b"<< /XObject 8 0 R >>",
        b"[6 0 R 7 0 R]",
        stream_body(b"<< /Length %d >>" % len(content0), content0),
        stream_body(b"<< /Length %d >>" % len(content1), content1),
        b"<< /Im0 9 0 R >>",
        image_body(8, 8, b"/DeviceRGB", rgb),
    ]
    return build_pdf(objects)


def text_array_contents():
    """One page, two text streams in an indirect /Contents array.

    The layout producer concatenates decoded streams with one LF separator;
    PDF-D2's locator maps each source offset back to the correct stream and
    in-stream offset. Helvetica/WinAnsi is a real non-embedded standard font,
    so font mapping resolves the Font dict but reports that no font program
    object exists.
    """
    content0 = b"BT /F1 12 Tf 72 700 Td (Hello ) Tj ET\n"
    content1 = b"BT /F1 12 Tf 72 680 Td (World) Tj ET\n"
    objects = [
        b"<< /Type /Catalog /Pages 2 0 R >>",
        b"<< /Type /Pages /Count 1 /Kids [3 0 R] >>",
        b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 300 800] "
        b"/Resources 4 0 R /Contents 5 0 R >>",
        b"<< /Font << /F1 6 0 R >> >>",
        b"[7 0 R 8 0 R]",
        b"<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica "
        b"/Encoding /WinAnsiEncoding >>",
        stream_body(b"<< /Length %d >>" % len(content0), content0),
        stream_body(b"<< /Length %d >>" % len(content1), content1),
    ]
    return build_pdf(objects)


def text_inherited_resources():
    """One text page whose /Resources is inherited from the /Pages node.

    The page dictionary has no /Resources entry; the parent /Pages dictionary
    owns an indirect resource dictionary with the Helvetica font. PDF-D2
    must report resources_inherited=1 and the inherited dict object number,
    not a guessed page-local object.
    """
    content = b"BT /F1 12 Tf 10 50 Td (Inherited) Tj ET\n"
    objects = [
        b"<< /Type /Catalog /Pages 2 0 R >>",
        b"<< /Type /Pages /Count 1 /Kids [3 0 R] /MediaBox [0 0 200 100] "
        b"/Resources 4 0 R >>",
        b"<< /Type /Page /Parent 2 0 R /Contents 5 0 R >>",
        b"<< /Font << /F1 6 0 R >> >>",
        stream_body(b"<< /Length %d >>" % len(content), content),
        b"<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica "
        b"/Encoding /WinAnsiEncoding >>",
    ]
    return build_pdf(objects)


FIXTURES = {
    "one-page-two-draws.pdf": one_page_two_draws,
    "two-pages-shared.pdf": two_pages_shared,
    "rgb-and-gray.pdf": rgb_and_gray,
    "unsupported-and-nested.pdf": unsupported_and_nested,
    "with-structure.pdf": with_structure,
    "array-contents.pdf": array_contents,
    "text-array-contents.pdf": text_array_contents,
    "text-inherited-resources.pdf": text_inherited_resources,
}


def main(argv):
    if len(argv) != 2:
        sys.stderr.write("usage: make_edit_fixtures.py OUTPUT_DIR\n")
        return 2
    out_dir = argv[1]
    os.makedirs(out_dir, exist_ok=True)
    for name, builder in FIXTURES.items():
        path = os.path.join(out_dir, name)
        with open(path, "wb") as handle:
            handle.write(builder())
        sys.stdout.write("wrote %s\n" % path)
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
