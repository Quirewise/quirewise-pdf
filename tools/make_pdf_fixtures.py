#!/usr/bin/env python3
"""Generates the deterministic PDF fixtures used by quirewise-pdf tests.

The fixtures are synthesized here (no third-party PDFs) so the tests can be
redistributed freely. Run from the package root:

    python tools/make_pdf_fixtures.py

It rewrites tests/pdf_fixtures.h.
"""

import pathlib
import zlib

HEADER = "%PDF-1.4\n%\xe2\xe3\xcf\xd3\n"


def stream_object(dictionary, data, compress=False):
    if compress:
        payload = zlib.compress(data)
        dictionary = dictionary + " /Filter /FlateDecode"
    body = data if not compress else payload
    return (("<< " + dictionary.strip() + " /Length %d >>\nstream\n" % len(body)).encode("latin-1")
            + body + b"\nendstream")


def build_classic(objects, root=1, info=None, extra_trailer=""):
    """objects: dict number -> bytes body (without 'n 0 obj'). Returns bytes."""
    out = bytearray(HEADER.encode("latin-1"))
    offsets = {}
    for number in sorted(objects):
        offsets[number] = len(out)
        out += ("%d 0 obj\n" % number).encode("latin-1")
        out += objects[number]
        out += b"\nendobj\n"
    xref_offset = len(out)
    size = max(objects) + 1
    out += b"xref\n"
    out += ("0 %d\n" % size).encode("latin-1")
    for number in range(size):
        if number in offsets:
            out += ("%010d 00000 n \n" % offsets[number]).encode("latin-1")
        else:
            out += b"0000000000 65535 f \n"
    trailer = "<< /Size %d /Root %d 0 R" % (size, root)
    if info is not None:
        trailer += " /Info %d 0 R" % info
    trailer += extra_trailer + " >>"
    out += ("trailer\n%s\nstartxref\n%d\n%%%%EOF\n" % (trailer, xref_offset)).encode("latin-1")
    return bytes(out)


def minimal(compress=False):
    content = b"BT /F1 24 Tf 72 700 Td (Hello PDF) Tj ET\n"
    objects = {
        1: b"<< /Type /Catalog /Pages 2 0 R >>",
        2: b"<< /Type /Pages /Count 1 /Kids [3 0 R] >>",
        3: b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] "
           b"/Resources << /Font << /F1 5 0 R >> >> /Contents 4 0 R >>",
        4: stream_object("", content, compress),
        5: b"<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica "
           b"/Encoding /WinAnsiEncoding >>",
    }
    return build_classic(objects)


def compressed_two_pages():
    objects = {
        1: b"<< /Type /Catalog /Pages 2 0 R >>",
        2: b"<< /Type /Pages /Count 2 /Kids [3 0 R 4 0 R] >>",
        3: b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] "
           b"/Resources << /Font << /F1 7 0 R >> >> /Contents 5 0 R >>",
        4: b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] "
           b"/Resources << /Font << /F1 7 0 R >> >> /Contents 6 0 R >>",
        5: stream_object("", b"BT /F1 18 Tf 72 700 Td (Page one) Tj ET\n", True),
        6: stream_object("", b"BT /F1 18 Tf 72 700 Td (Page two caf\\351) Tj ET\n", True),
        7: b"<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica "
           b"/Encoding /WinAnsiEncoding >>",
        8: b"<< /Title (Compressed sample) /Author (Quirewise) "
           b"/CreationDate (D:20260101000000Z) >>",
    }
    return build_classic(objects, info=8)


def two_columns():
    content = (
        b"BT /F1 12 Tf 72 700 Td (Left one) Tj 72 686 Td (Left two) Tj ET\n"
        b"BT /F1 12 Tf 320 700 Td (Right one) Tj 320 686 Td (Right two) Tj ET\n"
    )
    objects = {
        1: b"<< /Type /Catalog /Pages 2 0 R >>",
        2: b"<< /Type /Pages /Count 1 /Kids [3 0 R] >>",
        3: b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] "
           b"/Resources << /Font << /F1 5 0 R >> >> /Contents 4 0 R >>",
        4: stream_object("", content, True),
        5: b"<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica "
           b"/Encoding /WinAnsiEncoding >>",
    }
    return build_classic(objects)


def tounicode():
    cmap = (
        b"/CIDInit /ProcSet findresource begin\n"
        b"12 dict begin\nbegincmap\n"
        b"/CMapName /Test def\n"
        b"1 begincodespacerange\n<0000> <FFFF>\nendcodespacerange\n"
        b"3 beginbfchar\n<0001> <0048>\n<0002> <0069>\n<0003> <0021>\nendbfchar\n"
        b"endcmap\nCMapName currentdict /CMap defineresource pop\nend\nend\n"
    )
    content = b"BT /F1 24 Tf 72 700 Td <000100020003> Tj ET\n"
    objects = {
        1: b"<< /Type /Catalog /Pages 2 0 R >>",
        2: b"<< /Type /Pages /Count 1 /Kids [3 0 R] >>",
        3: b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] "
           b"/Resources << /Font << /F1 6 0 R >> >> /Contents 4 0 R >>",
        4: stream_object("", content, True),
        5: stream_object("", cmap, True),
        6: b"<< /Type /Font /Subtype /Type0 /BaseFont /Fake /Encoding /Identity-H "
           b"/DescendantFonts [7 0 R] /ToUnicode 5 0 R >>",
        7: b"<< /Type /Font /Subtype /CIDFontType2 /BaseFont /Fake "
           b"/CIDSystemInfo << /Registry (Adobe) /Ordering (Identity) /Supplement 0 >> "
           b"/DW 1000 >>",
    }
    return build_classic(objects)


def xref_stream():
    """PDF 1.5: objects 1..3 live in an object stream, xref is a stream."""
    out = bytearray(HEADER.encode("latin-1"))
    offsets = {}

    def add(number, body):
        offsets[number] = len(out)
        out.extend(("%d 0 obj\n" % number).encode("latin-1"))
        out.extend(body)
        out.extend(b"\nendobj\n")

    content = b"BT /F1 24 Tf 72 700 Td (Xref stream) Tj ET\n"
    add(4, stream_object("", content, True))
    add(5, b"<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica "
            b"/Encoding /WinAnsiEncoding >>")
    # Object stream with Catalog(1), Pages(2), Page(3).
    bodies = [
        b"<< /Type /Catalog /Pages 2 0 R >>",
        b"<< /Type /Pages /Count 1 /Kids [3 0 R] >>",
        b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] "
        b"/Resources << /Font << /F1 5 0 R >> >> /Contents 4 0 R >>",
    ]
    header_parts = []
    offset = 0
    payload = bytearray()
    for index, body in enumerate(bodies):
        number = index + 1
        header_parts.append("%d %d" % (number, offset))
        payload.extend(body)
        payload.extend(b"\n")
        offset = len(payload)
    header = (" ".join(header_parts) + "\n").encode("latin-1")
    objstm_data = header + bytes(payload)
    add(6, stream_object("/Type /ObjStm /N 3 /First %d" % len(header), objstm_data, True))
    # Xref stream object 7.
    xref_number = 7
    entries = []
    entries.append((0, 0, 0))  # free object 0
    for number in (1, 2, 3):
        entries.append((2, 6, number - 1))  # in object stream 6
    for number in (4, 5, 6):
        entries.append((1, offsets[number], 0))
    xref_offset = len(out)
    entries.append((1, xref_offset, 0))  # object 7 itself
    rows = bytearray()
    for entry_type, field2, field3 in entries:
        rows += bytes([entry_type])
        rows += field2.to_bytes(4, "big")
        rows += field3.to_bytes(2, "big")
    compressed = zlib.compress(bytes(rows))
    out.extend(b"7 0 obj\n")
    out.extend(("<< /Type /XRef /Size 8 /W [1 4 2] /Root 1 0 R /Length %d "
                "/Filter /FlateDecode >>\nstream\n" % len(compressed)).encode("latin-1"))
    out.extend(compressed)
    out.extend(b"\nendstream\nendobj\n")
    out.extend(("startxref\n%d\n%%%%EOF\n" % xref_offset).encode("latin-1"))
    return bytes(out)


def damaged_xref(pdf):
    """Points startxref at 0 so only object scanning can recover the file."""
    marker = b"startxref\n"
    index = pdf.rfind(marker)
    end = pdf.rfind(b"\n%%EOF")
    return pdf[: index + len(marker)] + b"0" + pdf[end:]


def encrypted():
    objects = {
        1: b"<< /Type /Catalog /Pages 2 0 R >>",
        2: b"<< /Type /Pages /Count 1 /Kids [3 0 R] >>",
        3: b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] "
           b"/Resources << >> /Contents 4 0 R >>",
        4: stream_object("", b"BT (Secret) Tj ET\n"),
        5: b"<< /Filter /Standard /V 1 /R 2 /O <00> /U <00> /P -4 >>",
    }
    return build_classic(objects, extra_trailer=" /Encrypt 5 0 R")


def emit(name, data, out):
    out.write("static const unsigned char %s[] = {\n" % name)
    for index in range(0, len(data), 12):
        chunk = data[index:index + 12]
        out.write("    " + ", ".join("0x%02x" % byte for byte in chunk) + ",\n")
    out.write("};\n")
    out.write("static const size_t %s_size = %d;\n\n" % (name, len(data)))


def main():
    root = pathlib.Path(__file__).resolve().parent.parent
    fixtures = {
        "qw_pdf_fixture_minimal": minimal(False),
        "qw_pdf_fixture_compressed": compressed_two_pages(),
        "qw_pdf_fixture_two_columns": two_columns(),
        "qw_pdf_fixture_tounicode": tounicode(),
        "qw_pdf_fixture_xrefstream": xref_stream(),
        "qw_pdf_fixture_damaged_xref": damaged_xref(minimal(False)),
        "qw_pdf_fixture_encrypted": encrypted(),
    }
    fixtures_dir = root / "tests" / "fixtures"
    fixtures_dir.mkdir(exist_ok=True)
    for name, data in fixtures.items():
        (fixtures_dir / (name.replace("qw_pdf_fixture_", "") + ".pdf")).write_bytes(data)
    target = root / "tests" / "pdf_fixtures.h"
    with open(target, "w", encoding="utf-8", newline="\n") as out:
        out.write("/* Generated by tools/make_pdf_fixtures.py - do not edit. */\n")
        out.write("#ifndef QUIREWISE_PDF_FIXTURES_H\n#define QUIREWISE_PDF_FIXTURES_H\n\n")
        out.write("#include <stddef.h>\n\n")
        for name, data in fixtures.items():
            emit(name, data, out)
        out.write("#endif /* QUIREWISE_PDF_FIXTURES_H */\n")
    print("wrote", target, "entries", len(fixtures))


if __name__ == "__main__":
    main()
