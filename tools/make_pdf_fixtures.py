#!/usr/bin/env python3
"""Generates the deterministic PDF fixtures used by quirewise-pdf tests.

The fixtures are synthesized here (no third-party PDFs) so the tests can be
redistributed freely. Run from the package root:

    python tools/make_pdf_fixtures.py

It rewrites tests/pdf_fixtures.h.
"""

import base64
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


def stream_object_filtered(dictionary, data, filter_expression):
    return (("<< " + dictionary.strip() + " /Length %d /Filter %s >>\nstream\n"
             % (len(data), filter_expression)).encode("latin-1")
            + data + b"\nendstream")


def lzw_encode(data, early_change=1):
    """PDF LZWDecode stream (7.4.4.2): MSB-first codes, Clear 256, EOD 257.

    The code stream is built first, then packed with the decoder's own
    code-length schedule so both sides widen at exactly the same code.
    """
    table = {bytes([value]): value for value in range(256)}
    codes = [256]
    next_code = 258
    pending = b""
    for byte in data:
        combined = pending + bytes([byte])
        if combined in table:
            pending = combined
            continue
        codes.append(table[pending])
        if next_code < 4095:
            table[combined] = next_code
            next_code += 1
        else:
            codes.append(256)
            table = {bytes([value]): value for value in range(256)}
            next_code = 258
        pending = bytes([byte])
    if pending:
        codes.append(table[pending])
    codes.append(257)

    out = bytearray()
    bit_buffer = 0
    bit_count = 0
    width = 9
    decoder_next = 258
    decoder_previous = -1
    for code in codes:
        bit_buffer = (bit_buffer << width) | code
        bit_count += width
        while bit_count >= 8:
            bit_count -= 8
            out.append((bit_buffer >> bit_count) & 0xFF)
        bit_buffer &= (1 << bit_count) - 1
        if code == 256:
            width, decoder_next, decoder_previous = 9, 258, -1
        elif code == 257:
            decoder_previous = -1
        elif decoder_previous == -1:
            decoder_previous = code
        else:
            if decoder_next < 4096:
                decoder_next += 1
                if width < 12 and decoder_next + early_change == (1 << width):
                    width += 1
            decoder_previous = code
    if bit_count:
        out.append((bit_buffer << (8 - bit_count)) & 0xFF)
    return bytes(out)


def runlength_encode(data):
    """PDF RunLengthDecode stream (7.4.5)."""
    out = bytearray()
    i = 0
    n = len(data)
    while i < n:
        run = 1
        while i + run < n and data[i + run] == data[i] and run < 128:
            run += 1
        if run >= 3:
            out.append(257 - run)
            out.append(data[i])
            i += run
            continue
        start = i
        i += 1
        while i < n and i - start < 128:
            run = 1
            while i + run < n and data[i + run] == data[i] and run < 3:
                run += 1
            if run >= 3:
                break
            i += 1
        chunk = data[start:i]
        out.append(len(chunk) - 1)
        out.extend(chunk)
    out.append(128)
    return bytes(out)


def _page_objects(content_stream):
    return {
        1: b"<< /Type /Catalog /Pages 2 0 R >>",
        2: b"<< /Type /Pages /Count 1 /Kids [3 0 R] >>",
        3: b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] "
           b"/Resources << /Font << /F1 5 0 R >> >> /Contents 4 0 R >>",
        4: content_stream,
        5: b"<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica "
           b"/Encoding /WinAnsiEncoding >>",
    }


def lzw_filtered(early_change=1):
    text = " ".join("w%04d" % index for index in range(200)).encode("latin-1")
    content = b"BT /F1 8 Tf 72 720 Td (" + text + b") Tj ET\n"
    dictionary = ""
    expression = "/LZWDecode"
    if early_change != 1:
        dictionary = "/DecodeParms << /EarlyChange %d >>" % early_change
    return build_classic(_page_objects(stream_object_filtered(
        dictionary, lzw_encode(content, early_change), expression)))


def runlength_filtered():
    content = (b"BT /F1 12 Tf 72 700 Td (" + b"-" * 200
               + b" RunLength works) Tj ET\n")
    return build_classic(_page_objects(stream_object_filtered(
        "", runlength_encode(content), "/RunLengthDecode")))


def filter_chain():
    content = b"BT /F1 12 Tf 72 700 Td (Chain works) Tj ET\n"
    payload = base64.a85encode(zlib.compress(content), adobe=False)
    return build_classic(_page_objects(stream_object_filtered(
        "", payload, "[/ASCII85Decode /FlateDecode]")))


def scaled_text():
    """Distiller style: Tf 1 with a x10 Tm; Td/TD move in scaled text space."""
    content = (b"BT /F1 1 Tf 10 0 0 10 72 700 Tm (Scaled) Tj 0 -12 TD"
               b" (Second) Tj ET\n")
    return build_classic(_page_objects(stream_object("", content)))


def kerned_text():
    content = b"BT /F1 12 Tf 72 700 Td [(Ker)-500(ning)] TJ ET\n"
    return build_classic(_page_objects(stream_object("", content)))


def tex_words():
    """TeX-style interword glue: a -333/1000 em TJ displacement."""
    content = b"BT /F1 10 Tf 1 0 0 1 72 700 Tm [(Hello)-333(World)] TJ ET\n"
    return build_classic(_page_objects(stream_object("", content)))


def tex_kerning():
    """Small negative and positive adjustments must stay inside the word."""
    content = (
        b"BT /F1 10 Tf 1 0 0 1 72 700 Tm [(Ker)-50(ning)] TJ "
        b"0 -14 Td [(A)120(V)] TJ ET\n"
    )
    return build_classic(_page_objects(stream_object("", content)))


def tex_explicit():
    """Explicit spaces and a space glyph inside a TJ array: no doubling."""
    content = (
        b"BT /F1 10 Tf 1 0 0 1 72 700 Tm (Hello World) Tj "
        b"0 -14 Td (Already spaced) Tj "
        b"0 -14 Td [(One)-333( )-333(Two)] TJ ET\n"
    )
    return build_classic(_page_objects(stream_object("", content)))


def tex_scaled():
    """Distiller-style Tf 1 with a x10 Tm: the gap is still 0.333 em."""
    content = (
        b"BT /F1 1 Tf 10 0 0 10 72 700 Tm [(Scaled)-333(Words)] TJ ET\n"
    )
    return build_classic(_page_objects(stream_object("", content)))


def tex_hscale():
    """Tz 50 halves the pen and the glyphs; the gap is still 0.333 em."""
    content = (
        b"BT /F1 10 Tf 50 Tz 1 0 0 1 72 700 Tm [(Scaled)-333(Words)] TJ ET\n"
    )
    return build_classic(_page_objects(stream_object("", content)))


def tex_sizes():
    """Word gaps at 6 pt and 20 pt on two lines of one paragraph."""
    content = (
        b"BT /F1 6 Tf 1 0 0 1 72 700 Tm [(Tiny)-333(Words)] TJ "
        b"/F1 20 Tf 0 -30 Td [(Big)-333(Words)] TJ ET\n"
    )
    return build_classic(_page_objects(stream_object("", content)))


def tex_lines():
    """A line break inside a paragraph and a larger paragraph gap."""
    content = (
        b"BT /F1 10 Tf 1 0 0 1 72 700 Tm (First line) Tj "
        b"0 -14 Td (Second line) Tj "
        b"0 -40 Td (Third line) Tj ET\n"
    )
    return build_classic(_page_objects(stream_object("", content)))


def tex_cjk():
    """Continuous CJK glyphs (one Tj and one TJ with a small gap)."""
    cmap = (
        b"/CIDInit /ProcSet findresource begin\n"
        b"12 dict begin\nbegincmap\n"
        b"/CMapName /TestCJK def\n"
        b"1 begincodespacerange\n<0000> <FFFF>\nendcodespacerange\n"
        b"3 beginbfchar\n<0001> <4F60>\n<0002> <597D>\n<0003> <4E16>\n"
        b"endbfchar\n"
        b"endcmap\nCMapName currentdict /CMap defineresource pop\nend\nend\n"
    )
    content = (
        b"BT /F1 12 Tf 1 0 0 1 72 700 Tm [<00010002>-60<0003>] TJ ET\n"
    )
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


def _tex_widths_font(space_width):
    widths = [500] * 95
    widths[0] = space_width
    table = b" ".join(str(value).encode("latin-1") for value in widths)
    return (b"<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica "
            b"/Encoding /WinAnsiEncoding /FirstChar 32 /LastChar 126 "
            b"/Widths [" + table + b"] >>")


def tex_widths():
    """Font metrics matter: 0.25 em is a space for a 0.25 em space glyph."""
    content = (
        b"BT /F1 10 Tf 1 0 0 1 72 700 Tm [(Hello)-250(World)] TJ "
        b"0 -14 Td [(A)-150(V)] TJ ET\n"
    )
    objects = _page_objects(stream_object("", content))
    objects[5] = _tex_widths_font(250)
    return build_classic(objects)


def tex_wide_space():
    """A wide-space font: 0.333 em is kerning, 0.6 em (the space) is a space."""
    content = (
        b"BT /F1 10 Tf 1 0 0 1 72 700 Tm [(A)-333(B)] TJ "
        b"0 -14 Td [(A)-600(B)] TJ ET\n"
    )
    objects = _page_objects(stream_object("", content))
    objects[5] = _tex_widths_font(600)
    return build_classic(objects)


def tex_large_gap():
    """A tab/column-sized displacement on one baseline is not a word space."""
    content = (
        b"BT /F1 10 Tf 1 0 0 1 72 700 Tm (Left) Tj 150 0 Td (Right) Tj ET\n"
    )
    return build_classic(_page_objects(stream_object("", content)))


def tex_tm():
    """Separate text objects on one baseline: a word gap in the text matrix."""
    content = (
        b"BT /F1 10 Tf 1 0 0 1 72 700 Tm (Hello) Tj ET\n"
        b"BT /F1 10 Tf 1 0 0 1 100.33 700 Tm (World) Tj ET\n"
    )
    return build_classic(_page_objects(stream_object("", content)))


def tex_type3():
    """A synthetic Type3 font: each glyph paints an image while the run is
    shown, so the word-gap tail must survive glyph-image blocks."""
    names = [b"H", b"e", b"l", b"o", b"W", b"r", b"d"]
    codes = [72, 101, 108, 111, 87, 114, 100]
    charprocs = b" ".join(b"/%s 6 0 R" % name for name in names)
    differences = b" ".join(b"%d /%s" % (code, name)
                            for code, name in zip(codes, names))
    widths = b" ".join(b"500" for _ in range(72, 115))
    font = (
        b"<< /Type /Font /Subtype /Type3 /FontBBox [0 0 1000 1000] "
        b"/FontMatrix [0.001 0 0 0.001 0 0] "
        b"/CharProcs << " + charprocs + b" >> "
        b"/Encoding << /Type /Encoding /Differences [" + differences + b"] >> "
        b"/FirstChar 72 /LastChar 114 /Widths [" + widths + b"] >>"
    )
    glyph = b"1000 0 d0 0 0 1000 1000 re f"
    content = (
        b"BT /F1 10 Tf 1 0 0 1 72 700 Tm [(Hello)-333(World)] TJ ET\n"
    )
    objects = _page_objects(stream_object("", content))
    objects[3] = (b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 260 80] "
                  b"/Resources << /Font << /F1 5 0 R >> >> /Contents 4 0 R >>")
    objects[5] = font
    objects[6] = stream_object("", glyph)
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
        "qw_pdf_fixture_lzw": lzw_filtered(),
        "qw_pdf_fixture_lzw_early_zero": lzw_filtered(0),
        "qw_pdf_fixture_runlength": runlength_filtered(),
        "qw_pdf_fixture_filter_chain": filter_chain(),
        "qw_pdf_fixture_scaled_text": scaled_text(),
        "qw_pdf_fixture_kerned_text": kerned_text(),
    }
    # TeX spacing fixtures are read from disk by pdf_tex_spacing_test.c; they
    # are deliberately not embedded in pdf_fixtures.h because that header is
    # already near the package file-size limit.
    file_only = {
        "tex_words": tex_words(),
        "tex_kerning": tex_kerning(),
        "tex_explicit": tex_explicit(),
        "tex_scaled": tex_scaled(),
        "tex_hscale": tex_hscale(),
        "tex_sizes": tex_sizes(),
        "tex_lines": tex_lines(),
        "tex_cjk": tex_cjk(),
        "tex_widths": tex_widths(),
        "tex_wide_space": tex_wide_space(),
        "tex_large_gap": tex_large_gap(),
        "tex_tm": tex_tm(),
        "tex_type3": tex_type3(),
    }
    fixtures_dir = root / "tests" / "fixtures"
    fixtures_dir.mkdir(exist_ok=True)
    for name, data in fixtures.items():
        (fixtures_dir / (name.replace("qw_pdf_fixture_", "") + ".pdf")).write_bytes(data)
    for name, data in file_only.items():
        (fixtures_dir / (name + ".pdf")).write_bytes(data)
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
