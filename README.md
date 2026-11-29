# quirewise-pdf

`Quirewise::Pdf` is the PDF provider for Quirewise v0.4. It reads PDF into the
**Fixed view** of the Document IR: one fixed page per PDF page, positioned text
runs, image XObjects and document metadata. The core layout projection turns
that into the Flow view when a writer needs text (`quirewise convert in.pdf --to
txt`). The `pdf` writer lays a Flow view out on A4 pages or writes a Fixed view
through.

Part of the v0.4 contract:

- static `QwProvider` descriptor with format `pdf`, extension `.pdf`, magic
  `%PDF-`, tier **T1**, quality **A**, read view `fixed`, repair `R1 | R2 | R3`;
- writes the `pdf` target (`accepts` = Flow + Fixed), tier **T1**, quality **B**;
- no third-party runtime dependencies: DEFLATE lives in `quirewise-core`
  (`qw_inflate`), hashing in core, fonts are compiled in as data;
- deterministic output: no timestamps, no random values, fixed xref and `/ID`;
- every recovered defect is reported as a warning plus a repair action; the
  reader never fabricates structure.

## Reader

| Area | Support |
|---|---|
| Cross-reference | classic tables with `/Prev` chains, cross-reference streams (`/Type /XRef`), object streams (`/ObjStm`); lazy object parsing (objects are parsed on demand) |
| Stream filters | `FlateDecode`, `ASCIIHexDecode`, `ASCII85Decode`, PNG/TIFF predictors for 8-bit data |
| Text | `BT/ET`, `Tf`, `Td/TD/Tm/T*`, `TL`, `Tc/Tw/Tz/Ts`, `Tj/TJ/'/"`; simple-font encodings (WinAnsi, MacRoman, Standard, `/Differences`) with `/ToUnicode` CMaps; Type0 fonts with `/ToUnicode` |
| Images | image XObjects (name, pixel size, box); `DCTDecode`/`JPXDecode` payloads are kept as `image/jpeg` / `image/jp2` bytes; `CCITTFaxDecode` (Group 4 and one-dimensional Group 3) and `JBIG2Decode` (generic MQ/MMR, plus arithmetic symbol dictionaries and text regions) are decoded and carried as 8-bit grayscale `image/png` payloads; Flate-compressed raw pixels stay placeholder blocks |
| Boxes | `MediaBox`, inherited `/Resources`, `/Rotate` |
| Metadata | `/Info` title, author, subject, keywords, creator, producer, created/modified (PDFDocEncoding, UTF-16BE, UTF-8) |
| Encryption | Standard Security Handler: RC4 40–128 (R2/R3), AES-128 (R4), AES-256 (R5/R6, ISO 32000-2 algorithm 2.B); user and owner password paths; missing/wrong password → `SECURITY` (`pdf/password`) |
| Page range | `--pages A-B` selects pages before building the IR |
| Repair | R1 rebuilds a missing or damaged xref by scanning objects; R2 keeps pages/content that still parse; R3 rebuilds the page tree from orphan `/Type /Page` objects (also used for nested CAJ/CEB/PDZ PDFs) |
| Pass-through | with no repair and no page range the reader keeps the original bytes; `PDF → PDF` writes them back byte-identically |

## Writer

| Target | ID | Views | Tier | Quality | Preserves |
|---|---|---|---|---|---|
| PDF | `pdf` | Flow + Fixed | T1 | B | text, style, table, image, link, metadata |

- **Layout**: A4, 72 pt margins, word-wrapped paragraphs, sized headings, list
  markers, tables with rules, fenced code, quotes, rules, page breaks.
- **Fonts**: base-14 Helvetica/Courier for WinAnsi text; an embedded TrueType
  subset (F8, Noto Sans, OFL-1.1) for other Latin text; an embedded Type0 /
  CIDFontType2 subset (F9, Noto Sans SC) with `/W`, `/ToUnicode` and
  `/Identity-H` for CJK. When the bundled CJK subset is unavailable the writer
  falls back to the non-embedded `/STSong-Light` CID font (F7) and reports
  `pdf/cjk_font_substitution`.
- **PDF/A**: `--profile pdf/a-1b`, `pdf/a-2b` and `pdf/a-3b` emit a real
  archive profile: embedded fonts only, sRGB ICC `/OutputIntents`
  `/GTS_PDFA1`, XMP metadata whose `dc:`/`pdf:`/`xmp:` properties mirror the
  `/Info` dictionary, annotation flags that satisfy the archive rules, and a
  PDF 1.4 header for PDF/A-1b. Characters missing from the embedded face are
  replaced with `?` (never `.notdef`).
  Verified with veraPDF 1.30.4: 1b/2b/3b pass on DOCX, HTML (CJK and links),
  PPTX, EPUB and CCITT-scanned input; see
  [`docs/reports/V0.8_PDF_SCOPE.md`](../../docs/reports/V0.8_PDF_SCOPE.md).
- **Images**: JPEG is embedded as `/DCTDecode` (DeviceGray/DeviceRGB); PNG is
  decoded with core DEFLATE (gray/RGB/palette/RGBA, alpha composited on white).
  A bilevel PNG (every sample 0 or 255) is encoded both as ITU-T T.6
  `/CCITTFaxDecode` and as a JBIG2 generic-region stream, and the smaller one
  is written (`/BlackIs1 true` for both); that turns a scan from 24 bits/pixel
  into roughly 0.5-1 bit/pixel. PDF/A output keeps CCITT. Other PNGs are
  written as uncompressed DeviceRGB. Unsupported encodings fall back to a
  placeholder box and report `pdf/image_not_embedded`.
- **Links**: `/Link` annotations with `/URI` for hyperlinks.
- **Fixed**: a document whose selected view is Fixed is written page by page
  (this is what makes `convert in.pdf --to pdf` byte-identical).
- Output is deterministic: two writes are byte-identical.


## Composition: merge and split

Object-level composition copies page dictionaries, content streams, resources,
fonts and annotations into a new file; it never re-lays-out or re-encodes page
content, so text stays selectable and layout is preserved byte for byte.

```powershell
quirewise merge a.pdf b.pdf c.pdf -o combined.pdf
quirewise split in.pdf --pages 2-4 -o part.pdf
```

```c
#include "quirewise/pdf/pdf.h"

QwPdfComposeOptions options;
qw_pdf_compose_options_init(&options);
qw_pdf_merge(paths, path_count, &options, sink, report);
qw_pdf_split("in.pdf", 2, 4, &options, sink, report);   /* 1-based, inclusive */
```

- Page objects are renumbered in page order; referenced objects follow in
  discovery order, `/Parent` is rebuilt, `/Annots` `/P` references are
  remapped, and references to pages outside the selection become `null`.
- Encrypted sources are rejected with `SECURITY`
  (`pdf/compose_encrypted`): decrypt first, then compose.
- Outlines, form fields and tagged structure are not copied; the report carries
  `pdf/compose_structure_dropped` once.
- Output is deterministic: no timestamp, random value or file id is written.
- `merge` and `split` write `-o -` to stdout when no output is given.

## Known limitations

- No OCR: a scanned PDF without a text layer only exposes images.
- JBIG2 support covers generic-region streams (MQ templates 0-3, custom AT,
  TPGDON or MMR), striped pages with an initially unknown height, unknown
  final segment lengths, arithmetic symbol dictionaries (`SDHUFF = 0`,
  `SDREFAGG = 0`, including imported symbols and retained bitmap coding
  statistics), text regions (`SBHUFF = 0`, `SBREFINE = 0`, all four
  reference corners, transposed text, combination operators), refinement
  regions, text/symbol refinement (SBREFINE, SDREFAGG aggregates), Huffman
  symbol dictionaries/text regions, halftone/pattern dictionaries and
  `/JBIG2Globals` streams (concatenated with the page stream before decode).
  Code table segments, custom Huffman tables and MMR-coded halftone gray
  planes fall back to placeholder blocks with
  `pdf/image_jbig2_unsupported`.
- JBIG2 bits are rendered with 1 = black regardless of `/BlackIs1`, matching
  Ghostscript, MuPDF, PDFBox and PDF.js (all of which ignore the flag for
  `JBIG2Decode`); this is covered by a PDF-level polarity regression test.
- Flate-compressed raw image XObjects are placeholders; only DCT/JPX/CCITT
  payloads are preserved and only JPEG/PNG can be embedded.
- Merge/split are page-level: outlines, forms and tagged structure are
  dropped, and encrypted sources must be decrypted first.
- CID font `/W` widths are approximated for text-box sizing; complex vertical
  writing and non-BMP CJK fall back to U+FFFD in the UCS-2 fallback path.
- Public-key (certificate) encryption is not supported; only the Standard
  Security Handler is.
- Forms, XFA, outlines/bookmarks and annotation types other than links are not
  modelled.
- Very large documents are parse-fast but serialization-heavy: a 194-page
  RFC PDF produces a ~223 MB IR JSON (the reader itself runs at ~5–8 ms/page).

## Tests

- `quirewise_pdf` — classic xref, Flate content, two columns, Type0 + ToUnicode,
  xref streams, object streams, damaged xref, encryption rejection, determinism.
- `quirewise_pdf_encoding` — encodings, glyph names, PDFDocEncoding, ToUnicode.
- `quirewise_pdf_write` — writer layout, fonts, images, links, PDF/A resources,
  pass-through byte identity.
- `quirewise_pdf_encrypt` — RC4-128, AES-128, AES-256 R5/R6 with `secret`;
  missing/wrong password rejected.
- `quirewise_pdf_font` — font parsing and subset embedding.
- `quirewise_pdf_real` — real corpus PDFs (RFC 2616, W3C dummy, simple ToUnicode).
- `quirewise_pdf_compose` — merge/split page counts, content preservation,
  determinism, out-of-range and encrypted rejection.
- `quirewise_pdf_ccitt` — Group 4 fixture decoding, PNG payload equality and
  the CCITT image round trip.
- `quirewise_pdf_jbig2` — JBIG2 image embedded in a PDF decoded back to PNG
  pixels.

## Build

```powershell
cmake -S libraries/quirewise-pdf -B build -G Ninja -DCMAKE_BUILD_TYPE=Release `
      -DQUIREWISE_CORE_SOURCE_DIR="$PWD/libraries/quirewise-core"
cmake --build build
ctest --test-dir build --output-on-failure
```

## Register

```c
#include "quirewise/pdf/pdf.h"

QwError error;
quirewise_pdf_register(&error);   /* idempotent; registry takes the descriptor */
```
