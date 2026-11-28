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
| Images | image XObjects (name, pixel size, box); `DCTDecode`/`JPXDecode` payloads are kept as `image/jpeg` / `image/jp2` bytes; Flate-compressed raw pixels remain placeholder blocks (no PNG encoder for raw samples) |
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
- **PDF/A**: `--profile pdf/a-2b` and `pdf/a-3b` emit a real archive profile:
  embedded fonts only, sRGB ICC `/OutputIntents` `/GTS_PDFA1`, XMP metadata
  (`pdfaid:part`/`pdfaid:conformance`), `/MarkInfo`, `/Lang`, deterministic
  `/ID`. PDF/A-1b is rejected. Verified with veraPDF 1.30.4 (text, image-only
  and CJK outputs compliant; see `docs/reports/P0_CJK_2026-11-23.md`).
- **Images**: JPEG is embedded as `/DCTDecode` (DeviceGray/DeviceRGB); PNG is
  decoded with core DEFLATE (gray/RGB/palette/RGBA, alpha composited on white)
  and written as an uncompressed DeviceRGB image XObject. Unsupported encodings
  fall back to a placeholder box and report `pdf/image_not_embedded`.
- **Links**: `/Link` annotations with `/URI` for hyperlinks.
- **Fixed**: a document whose selected view is Fixed is written page by page
  (this is what makes `convert in.pdf --to pdf` byte-identical).
- Output is deterministic: two writes are byte-identical.

## Known limitations

- No OCR: a scanned PDF without a text layer only exposes images.
- Flate-compressed raw image XObjects are placeholders; only DCT/JPX payloads
  are preserved and only JPEG/PNG can be embedded.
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
