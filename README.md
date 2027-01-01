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
| Stream filters | `FlateDecode`, `LZWDecode` (with `/EarlyChange`), `RunLengthDecode`, `ASCIIHexDecode`, `ASCII85Decode`, filter chains (`/Filter [...]` with aligned `/DecodeParms`), PNG/TIFF predictors for 8-bit data |
| Text | `BT/ET`, `Tf`, `Td/TD/Tm/T*`, `TL`, `Tc/Tw/Tz/Ts`, `Tj/TJ/'/"`; simple-font encodings (WinAnsi, MacRoman, Standard, `/Differences`) with `/ToUnicode` CMaps; Type0 fonts with `/ToUnicode` |
| Images | image XObjects (page /Rotate is carried into the Fixed view; mirrored image CTMs are flipped while the image payload is emitted) and inline images (BI/ID/EI) including inline /D decode arrays, /DP dictionaries, filter arrays, inline /Indexed colour spaces, /Mask colour keys and stencils painted with the current fill colour (name, pixel size, box); `DCTDecode` payloads are kept as `image/jpeg` bytes unless the image carries an `/SMask` or a mirrored CTM, in which case the built-in baseline JPEG decoder composites/flips them and emits PNG (a `/Decode` array is applied through the same
decoder); `JPXDecode` payloads are kept as `image/jp2` bytes, and are decoded
through the base JPEG 2000 decoder when the image carries a `/Decode` array, a
soft mask or a mirrored CTM (the result is emitted as PNG) (single filter or filter chain with wrappers); `CCITTFaxDecode` (Group 4 and one-dimensional/two-dimensional Group 3, with dict or array `DecodeParms`, decoded bits treated as ink like ImageMagick and MuPDF) and `JBIG2Decode` (generic MQ/MMR, plus arithmetic symbol dictionaries and text regions) are decoded and carried as 8-bit grayscale `image/png` payloads; raw and losslessly compressed samples (1/2/4/8/16 bits, with ASCIIHex, ASCII85, RunLength, LZW and Flate/PNG-predictor image filters) in DeviceGray, DeviceRGB, DeviceCMYK and `/Indexed` palettes, including `/Decode` inversion, `/Indexed` palettes with string or stream lookup tables, `/Indexed` palettes with Lab base spaces (their colour-key masks are
           evaluated in the palette's base colour space), are wrapped in `image/png` payloads; calibrated `/Lab`, `/CalRGB` and `/CalGray` spaces are converted through Bradford adaptation to sRGB, `/Separation` and `/DeviceN` spot colours are evaluated through their type 2, type 0 or type 4 tint transforms, `/SMask` alpha (1/2/4/8-bit raw samples or a DCTDecode JPEG mask, including its own `/Decode`) is composited over white, `/Mask` colour-key ranges are keyed out, `/ImageMask` stencils are rendered as black-on-white masks, and
           type 2 (axial) / type 3 (radial) `/Shading` dictionaries painted with
           the `sh` operator are rasterised into a full-page image block
           (approximation: the current clip path is not applied and the sampling
           grid can differ from other rasterisers by up to about 10 levels);
           solid-colour path fills (`m`/`l`/`re`/`h` followed by `f`, `F` or
           `f*`) are rasterised into image blocks with 4x supersampling; `/W`
           and `/W*` clips restrict fills, strokes and shadings to the clip
           path's bounding box (PNG images are cropped to the clip rectangle), and a
           fill paints its bounding box background white, so later content
           inside that box is covered; stroked paths
           (`S`, `s`, `B`, `B*`, `b`, `b*`) are approximated by thick segment
           quads with square joint patches, unioned rather than wound so that
           joins never cancel, honouring the `d` dash pattern and phase;
           tiling patterns (`PatternType 1`, coloured) are painted by
           extracting the pattern's content stream into an RGB tile and
           sampling it in device space (the test pattern matches
           Ghostscript's render, with the tile phase possibly a pixel off);
           Type3 text is rendered by extracting each glyph's CharProc stream
           and painting it through the same path machinery; text in an
           embedded TrueType font is rendered from its glyf outlines
           (quadratic curves flattened into 8 line segments per step); CFF
           text is rendered through a Type2 charstring interpreter: its
           outlines match fontTools glyph by glyph and the rendered page agrees
           with MuPDF to within anti-aliasing; non-embedded fonts are not
           rasterised;
           cubic Bezier segments (`c`/`v`/`y`) are flattened into 16 straight
           pieces (differences from MuPDF stay within the antialiasing and
           flattening tolerance); `JPXDecode` copies match MuPDF's rendering (ImageMagick's PDF renderer differs from its own JP2 reader on 16-bit JPX data) |
| Boxes | `MediaBox`, `CropBox` (content clipped to it), inherited `/Resources`, `/Rotate` |
| Metadata | `/Info` title, author, subject, keywords, creator, producer, created/modified (PDFDocEncoding, UTF-16BE, UTF-8) |
| Encryption | Standard Security Handler: RC4 40–128 (R2/R3), AES-128 (R4), AES-256 (R5/R6, ISO 32000-2 algorithm 2.B); user and owner password paths; missing/wrong password → `SECURITY` (`pdf/password`) |
| Page range | `--pages A-B` selects pages before building the IR |
| Repair | R1 rebuilds a missing or damaged xref by scanning objects; R2 keeps pages/content that still parse; R3 rebuilds the page tree from orphan `/Type /Page` objects (also used for nested CAJ/CEB/PDZ PDFs) |
| Pass-through | with no repair and no page range the reader keeps the original bytes; `PDF → PDF` writes them back byte-identically when no `--profile` is requested. An explicit `pdf/a-*` profile on this raw/Fixed path is not silently accepted: the writer returns **Unsupported** with `pdf/pdfa_passthrough_unsupported` and writes nothing. Use `--view flow` (or a non-raw source) to generate real PDF/A |

### Encryption facts and print permission

The parser contract (`quirewise/pdf/internal/pdf_internal.h`) records which
password slot authenticated the session and the effective print permission.
`qw_pdf_crypt_session()` reports none/user/owner; `qw_pdf_crypt_print_permission()`
reports unknown/allowed/reduced-quality/denied. A locked or wrong-password
document has no session and therefore an unknown permission; an owner session
is allowed; a user session follows `/P` bit 3 and, for R3 and later, bit 12
(low-quality-only printing). An empty supplied password is tried only as the
user password. The permission is unknown when `/P` or the revision cannot be
interpreted, and unknown must not be treated as allowed. `/PrintScaling` is a
viewer preference, not a permission bit.

## Writer

| Target | ID | Views | Tier | Quality | Preserves |
|---|---|---|---|---|---|
| PDF | `pdf` | Flow + Fixed | T1 | B | text, style, table, image, link, metadata |

- **Layout**: A4, 72 pt margins, word-wrapped paragraphs, sized headings, list
  markers, tables with rules, fenced code, quotes, rules, page breaks.
- **Fonts**: base-14 Helvetica/Courier for WinAnsi text; an embedded TrueType
  subset (F8, Noto Sans Regular, OFL-1.1) for other Latin text; an embedded
  Type0/CIDFontType2 subset (F9, Noto Sans SC Thin common-character subset,
  OFL-1.1) with `/W`, `/ToUnicode` and `/Identity-H` for CJK. When the bundled
  CJK subset is unavailable the writer falls back to the non-embedded
  `/STSong-Light` CID font (F7) and reports `pdf/cjk_font_substitution`.
  Flow text missing from F9 can use a separate CID encoding of Noto Sans
  (F10) or the bundled Noto Sans Arabic face (F11). The default build
  uses nominal glyphs and reports `pdf/basic_glyph_placement`. Enable
  `QUIREWISE_PDF_USE_FONT`, `QUIREWISE_PDF_USE_LAYOUT` and
  `QUIREWISE_PDF_USE_SHAPING` together with a Shaping build providing
  `qws_shape_truetype_run` for contextual forms. Mark positioning and
  mixed-script fallback within one word remain limited. The original
  logical text is recorded in ActualText for these runs. Arabic word
  placement handles a single style run on a line. It does not implement
  the full Unicode bidirectional algorithm across runs. Extractors that
  infer lines from glyph positions can insert breaks at script boundaries
  or collapse repeated combining marks even when ActualText is intact.
  Bundled font provenance, license notices, real cmap coverage and the
  read-side font source policy are recorded in
  [`docs/font-assets.md`](docs/font-assets.md).
- **PDF/A**: `--profile pdf/a-1b`, `pdf/a-2b` and `pdf/a-3b` emit a real
  archive profile **from the Flow layout**: embedded fonts only, sRGB ICC `/OutputIntents`
  `/GTS_PDFA1`, XMP metadata whose `dc:`/`pdf:`/`xmp:` properties mirror the
  `/Info` dictionary, annotation flags that satisfy the archive rules, and a
  PDF 1.4 header for PDF/A-1b. Characters missing from the embedded face are
  replaced with `?` (never `.notdef`).
  Verified with veraPDF 1.30.4: 1b/2b/3b pass on DOCX, HTML (CJK and links),
  PPTX, EPUB and CCITT-scanned input; see
  [`docs/reports/V0.8_PDF_SCOPE.md`](../../docs/reports/V0.8_PDF_SCOPE.md).
  Raw/Fixed **passthrough is not PDF/A generation**: when a raw source would
  otherwise be copied byte for byte and a `pdf/a-*` profile is requested, the
  writer returns `QW_STATUS_ERR_UNSUPPORTED` with the stable
  `pdf/pdfa_passthrough_unsupported` report error and leaves the sink empty
  (the CLI exits 3 and leaves no output artifact). The default no-profile
  passthrough remains byte-identical. Use `--view flow` to let the Flow layout
  generate a real archive profile.
- **Bookmarks**: Flow heading blocks (levels 1–6) are emitted as nested
  `/Outlines` items rooted in the catalog, with `/Title`, `/Parent`,
  `/First`/`/Last`, `/Prev`/`/Next`, positive descendant `/Count`, and
  `/Dest [page /Fit]` destinations. ASCII titles use escaped PDF literal
  strings; titles containing non-ASCII UTF-8 are encoded as UTF-16BE hex
  strings with a BOM (`<FEFF...>`). Up to 4096 headings are recorded; the
  positioned PDF dialect has no Flow headings and therefore no outlines.
- **Images**: JPEG is embedded as `/DCTDecode` (DeviceGray/DeviceRGB, and
  four-component CMYK as `/DeviceCMYK` with the Adobe `/Decode` inversion); PNG is
  decoded with core DEFLATE (gray/RGB/palette/RGBA at 8 or 16 bits, alpha
  composited on white). 16-bit gray/RGB PNGs are embedded losslessly as
  16-bit samples (`/BitsPerComponent 16`); 16-bit RGBA is composited over
  white; 1/2/4-bit gray and palette PNGs are expanded to 8-bit samples;
  gray+alpha PNGs are composited (16-bit inputs stay 16-bit and lossless);
  Adam7 interlaced PNGs are de-interlaced before embedding (including
  1/2/4-bit packed samples).
  BMP decoding is delegated to the standalone `quirewise-bmp` package through
  its strict PDF compatibility profile (`QW_BMP_DECODE_MODE_PDF`), which
  preserves the accept/reject set and output bytes described here. The PDF
  writer never encodes BMP; "write" here means embedding decoded RGB into the
  PDF image XObject.
  Uncompressed BI_RGB BMP images at 1/4/8/24/32 bits (bottom-up or top-down,
  with 4-byte-padded rows) are converted to raw `/DeviceRGB` samples;
  1/4/8-bit palettes expand BGR0 entries, and 32-bit samples with any nonzero
  alpha are composited over white while an all-zero alpha plane is treated as
  opaque BGR. 8-bit BI_RLE8 and 4-bit BI_RLE4 BMP streams (encoded/absolute
  runs, nibble-packed RLE4, EOL, delta and end-of-bitmap commands;
  16-million-pixel cap, bottom-up only) are expanded through their BGR0
  palette. BI_BITFIELDS 16/32-bit images with non-overlapping RGB masks
  (masks after a 40-byte DIB or in a V2+ header) scale each masked channel
  to 8-bit DeviceRGB in bottom-up or top-down rows; an alpha bitfield mask
  is rejected. Other
  encodings use the placeholder path with `pdf/image_not_embedded`.
  A bilevel PNG (every sample 0 or 255) is encoded both as ITU-T T.6
  `/CCITTFaxDecode` and as a JBIG2 generic-region stream, and the smaller one
  is written (`/BlackIs1 true` for both); that turns a scan from 24 bits/pixel
  into roughly 0.5-1 bit/pixel. PDF/A output keeps CCITT. Other PNGs are
  written as uncompressed DeviceRGB. Unsupported encodings fall back to a
  placeholder box and report `pdf/image_not_embedded`.
- **Links**: `/Link` annotations with `/URI` for hyperlinks.
- **Fixed**: a document whose selected view is Fixed is written page by page
  (this is what makes `convert in.pdf --to pdf` byte-identical when no profile
  is requested). Fixed/raw plus an explicit PDF/A profile is rejected as
  described above; it never returns the original non-PDF/A bytes as if they
  were archived.
- Output is deterministic: two writes are byte-identical.

## Optional positioned-page IR dialect (`Quirewise::PdfIr`)

`QUIREWISE_PDF_BUILD_IR` (default **OFF**) adds an opt-in QWIR dialect and a
positioned one-page writer for the M2 PDF/Image exchange. With the option off,
this library's sources, headers, symbols and ABI are unchanged.

```cmake
# source-tree host (or add quirewise-ir via find_package first)
add_subdirectory(path/to/quirewise-ir "${CMAKE_BINARY_DIR}/ir" EXCLUDE_FROM_ALL)
set(QUIREWISE_PDF_BUILD_IR ON CACHE BOOL "" FORCE)
add_subdirectory(path/to/quirewise-pdf "${CMAKE_BINARY_DIR}/pdf" EXCLUDE_FROM_ALL)
target_link_libraries(host PRIVATE Quirewise::PdfIr Quirewise::Ir)
```

Standalone configuration uses `-DQUIREWISE_PDF_BUILD_IR=ON` with either
`-DQUIREWISE_IR_SOURCE_DIR=<quirewise-ir checkout>` or an installed
`QuirewiseIr` package on `CMAKE_PREFIX_PATH`. The installed export contains
`Quirewise::PdfIr`, and `include/quirewise/pdf/pdf_ir.h` is installed only when
the option is on.

The public header exposes only `QwirPdfDialectIds`,
`qwir_pdf_register_dialect()` and `qwir_pdf_write_snapshot()`; no PDF native
model enters the IR headers. Namespace `org.quirewise.pdf` version 1 declares
`Page`, `ListItem`, `ImageResource` and `ImagePlacement` in the canonical
host module `page`:

| Type | Required properties |
|---|---|
| `Page` | `width`/`height` (Length), `title` (String), `title_x`/`title_y`/`title_size` (Length) |
| `ListItem` | `page` (ObjectRef Page), `marker`/`text` (String), `marker_x`/`baseline_y`/`text_x`/`font_size` (Length), `order` (Int) |
| `ImageResource` | `width`/`height` (Pixels), `rgba` (Bytes; tight RGBA8, top-down, A=255 only) |
| `ImagePlacement` | `page` (ObjectRef Page), `image` (ObjectRef ImageResource), `x`/`y` (Length), `order` (Int) |

Coordinates are PDF points with a lower-left origin; `title_x`/`title_y`,
`marker_x`/`text_x`/`baseline_y` are left anchors/baselines for horizontal LTR
text. Images are placed one pixel per point, unscaled and integer-aligned;
`ListItem` and `ImagePlacement` are drawn in ascending `order`, and all
placements share one XObject per distinct pixel payload. Title and list text
are real embedded text (Noto Sans / Noto Sans SC subsets, OFL-1.1), never a
page raster. A snapshot must contain exactly one `Page`; multiple pages,
unknown object types, wrong property kinds, duplicate orders, non-integer
pixels, non-opaque pixels, byte-size mismatches, out-of-page images/text and
characters without a glyph in the selected embedded face are rejected with a
specific `pdf/ir_*` diagnostic in `QwReport` (for example
`pdf/ir_image_alpha`, `pdf/ir_text_unrepresentable`, `pdf/ir_duplicate_order`,
`pdf/ir_multiple_pages`, `pdf/ir_unknown_object`) and no bytes written to the
sink.

The dialect registration cache is process-local and bounded (128 contexts,
LRU recycling); registering a fresh context at a reused address re-probes the
type declarations, and `qwir_pdf_write_snapshot` checks the cached ids against
the live snapshot's object types and property shapes. A stale entry is
reported as `pdf/ir_not_registered` instead of being used to accept an
unrelated snapshot. Like the rest of the PDF writer, the cache/writer are not
thread-safe; use one context per thread.

## Optional PDF editing model (`Quirewise::PdfEdit`)

`QUIREWISE_PDF_BUILD_EDIT` (default **OFF**) compiles the optional M3 editing
model into the PDF library and installs `include/quirewise/pdf/pdf_edit.h` plus
the `Quirewise::PdfEdit` interface target (linking `Quirewise::Pdf`). With the
option off, the default library's public headers, exported symbols and ABI are
unchanged (still 142 exported `qw_pdf_*` symbols in a shared build, and
`pdf_edit.h` is not installed); turning it on adds fifty-one `qw_pdf_edit_*`
exports (ten image-edit D1 symbols, nine text-provenance D2 symbols, nine
replace/delete/history D3A symbols, two D3B project save/open symbols, two
ALG3 rotation symbols, two Gray alpha/resize symbols, one RGBA alpha symbol,
one image8 rewrite symbol and fifteen scan symbols (eligibility, Gray/RGB
detect/preview/apply, expanded canvas, page-box reframe, quad perspective,
column dewarp and rectangle crop); 193 `qw_pdf_*` total).

```c
#include "quirewise/pdf/pdf_edit.h"

QwPdfEdit *edit;
QwPdfEditDraw draw;
QwPdfEditChange change;
QwReport *report = qw_report_create();

if (qw_pdf_edit_open(bytes, size, NULL, report, &edit) == QW_STATUS_OK &&
    qw_pdf_edit_draw_at(edit, 0, &draw) == QW_STATUS_OK) {
    /* draw.instance_id is stable (page index + per-page image draw order). */
    qw_pdf_edit_grayscale(edit, draw.instance_id, &change, report);
    qw_pdf_edit_write(edit, sink, report);
}
qw_pdf_edit_close(edit);
qw_report_destroy(report);
```

The editor opens an unencrypted PDF from memory (copied into the editor;
encrypted or malformed input fails at open), enumerates direct page-content
`/Name Do` image draws, and records per-draw provenance: page, page dict,
`/Contents` container and stream object, resource and `/XObject` dictionary
objects, image XObject object number, decoded resource name, decoded byte
offsets of the name token and `Do` operator, image dimensions/bits/components/
colour space, and sharing counts by image object number (draws and distinct
pages). Form XObject contents are not recursed into, inline images (`BI..EI`)
are skipped and non-image/missing `Do` operands are ignored. `read_pixels()`
returns tight 8-bit DeviceRGB or DeviceGray samples for supported images;
DCTDecode (JPEG) images whose declared colour space is DeviceGray or
DeviceRGB, /BitsPerComponent 8, with no `/SMask`, `/Mask` or `/Decode` and
whose filter chain is zero or more supported lossless wrappers followed by
DCTDecode are editable: `read_pixels()` strips the wrapper stages and decodes
the JPEG payload through the standalone quirewise-jpeg package
(`qwjpeg_decode_image`), and a structurally editable DCT image whose payload
is invalid or whose decoded shape disagrees with the dictionary fails with
`pdf/edit_decode_failed`.  1/2/4-bit DeviceGray images are also editable as an
expanded 8-bit Gray view: packed rows are unpacked (MSB first, byte-aligned
rows) and samples scale linearly onto 0..255 (1-bit 0/255, 2-bit
0/85/170/255, 4-bit multiples of 17).  The draw descriptor reports
`bits_per_component = 8`, `components = 1`; the original packed stream is
untouched until a replacement commits an 8-bit image.

`CCITTFaxDecode` (CCF) is also editable as a 1-bit DeviceGray source: the
filter may be the final stage after supported lossless wrappers, the image
must be `/ColorSpace /DeviceGray /BitsPerComponent 1` without `/ImageMask`,
`/SMask`, `/Mask` or `/Decode`, and `/DecodeParms` are mapped to the public
quirewise-ccitt package: `/K` selects Group 4 (`K < 0`), Group 3
one-dimensional (`K == 0`, the default) or Group 3 two-dimensional (`K > 0`);
`/Columns` (default: the image width) must equal the image width; `/Rows`
(default 0, the image height) must be 0 or the image height; `/EndOfLine` is
tolerated; `/BlackIs1` true/false is accepted without flipping the editor's
view; `/EncodedByteAlign true` and `/DamagedRowsBeforeError > 0` are rejected
with their own unsupported reasons.  The decoded bits are treated as ink
(1 = black) and the image is presented as the expanded 8-bit Gray view
(ink 0, paper 255), matching the IR CCITT decoder; `/ImageMask` stencils
remain non-editable.  Fixtures `scan-ccitt-{g4,g3-1d,g3-2d,g4-flate}-gray.pdf`
and the reject corpus `scan-reject-ccitt-{align,damaged,columns,imagemask}.pdf`
pin the mapping; writes are conventional 8-bit Gray replacements (no CCITT
re-encoding) and undo restores the CCITT baseline bytes.

`/Indexed` images (1/2/4/8-bit samples) whose `/ColorSpace` is
`[/Indexed /DeviceRGB hival lookup]` with a valid PLTE lookup (string or
stream) and no sample index above `hival` are editable as an expanded 8-bit
RGB view: the packed 1/2/4-bit index rows (MSB first, byte-aligned rows) or
8-bit index samples are looked up in the `4*(hival+1)`-byte palette and
expanded to RGB24; reads, replacements, image8, and every scan consumer use
that RGB view.  Draw descriptors report `editable=1`,
`bits_per_component=8`, `components=3`; writes are conventional 8-bit
DeviceRGB images (image8 event 13; the R2 wrapper when dimensions change) and
undo restores the packed Indexed baseline bytes.  `/ImageMask`, `/SMask`,
`/Mask`, `/Decode`, DCT/JPX/CCITT/JBIG2 filters, non-DeviceRGB base colour
spaces, 16-bit samples, missing/short/undecodable PLTE and any index above
`hival` keep the rejection contract (`editable=0` with a concrete
`unsupported_reason`).  PDF Indexed palettes have no alpha channel of their
own: palette transparency expressed by `/SMask` or `/Mask` is therefore
rejected.  Fixtures `scan-indexed-gray{1,2,4,8}.pdf`,
`scan-indexed-rgb8-flate.pdf` (PLTE as a Flate stream, image samples Flate)
and rejects `scan-reject-indexed-{noplte,shortplte,graybase,smask,decode,dct,16bit}.pdf`
plus the historical `scan-reject-indexed.pdf` (indices above hival) pin this
matrix.

Other complex images (JPX/JBIG2, masks, `/Decode`, 16-bit samples, low-bit
non-Gray colour, ICC/CMYK colour spaces, Indexed outside the RGB-PLTE rule,
CCITT outside the 1-bit DeviceGray rule) remain enumerated with
`editable == 0` and a concrete `unsupported_reason`, and editing/reading them
returns `pdf/edit_image_unsupported` without changing the editor.

`qw_pdf_edit_replace_draw_image8()` replaces one direct draw with opaque 8-bit
DeviceGray or DeviceRGB samples.  `encoding == LOSSLESS` writes the existing
unfiltered image representation; `encoding == JPEG` is an explicitly lossy
operation: it is rejected with `pdf/edit_lossy_not_allowed`
(QW_STATUS_ERR_UNSUPPORTED) unless `allow_lossy != 0`, and when allowed it
encodes a baseline JFIF JPEG at the JPEG package's fixed quality 85 through
`qwjpeg_encode_rgb8` (literally `/Filter /DCTDecode` in the written image
stream, which the compose writer now preserves for in-memory streams).  The
selected draw is copy-on-write isolated like every other replacement: the old
image object and every other shared draw/page reference stay untouched; a
target carrying an existing `/SMask` is accepted and replaced by the opaque
image (the old SMask no longer applies to the target).  One history revision
and journal event 13 are recorded; undo/redo and project replay reproduce the
replacement (JPEG encoding is deterministic for identical samples).  Encoder
failures report `pdf/edit_encode_failed` and all failures leave the editor,
the original image and output unchanged.

`qw_pdf_edit_grayscale()` edits one draw with the integer formula
`(77*R + 150*G + 29*B + 128) >> 8` for DeviceRGB and preserves DeviceGray
samples. Copy-on-write creates a new image XObject, a cloned page dictionary,
resources/XObject dictionaries and only the content stream(s) containing the
draw; the target `/Name Do` token is renamed to a fresh resource bound to the
new image while all other content bytes and resource entries stay as they
were. Unselected draws on the same page and every unselected page keep their
original image, content and resource objects, so sharing is preserved rather
than flattened. Editing an array `/Contents` clones only the affected stream
and the array. Grayscale/replace/replace-all keep draw ids and enumeration
order; deletion removes only the target slot (remaining draws keep their ids,
so gaps are possible) and undo restores the original slot/id. A rejected edit
leaves the editor, history and its future output unchanged.

When the original `/Name` token is a plain PDF name, the fresh resource name is
always chosen at the same byte length (for example `/Im1` becomes `/AAA`),
because candidates are deterministic base-62 regular names. One-character
names are supported (all 62 A-Za-z0-9 characters are tried); longer lengths
enumerate the full short-name space and up to 1,000,000 candidates. If no
fresh same-length name exists (all candidates occupied, or a decoded token
name longer than 159 characters), the COW edit rejects before any mutation
with `pdf/edit_resource_name_unavailable`; it never falls back to a different
length and never shifts content bytes or text-source offsets.

`qw_pdf_edit_page_rotate(edit, page_index, degrees, report)` rotates one page
clockwise by a multiple of 90 degrees (negative and >= 360 values are
normalized). The current effective `/Rotate`, including a value inherited from
the page tree, is combined with the delta and written as an explicit `/Rotate`
on a clone of that page dictionary only. `/Contents`, `/Resources`, image
streams, page boxes and `/UserUnit` are shared without change, so the page is
not rasterized and no image is re-encoded; other pages are untouched. The
rotation is one undoable revision (undo restores the previous page dictionary,
including inherited rotation without an explicit entry) and is replayed when a
saved project is reopened. Draw ids, enumeration order and content offsets are
preserved.

`qw_pdf_edit_rotate_draw(edit, instance_id, degrees, out_change, report)`
rotates one drawn image instance clockwise about the center of its placed quad
by a multiple of 90 degrees. A copy-on-write clone of the content stream
wrapping that draw's `/Name Do` as `q <matrix> cm /Name Do Q` carries a
rotation-about-(0.5,0.5) matrix; when the CTM at the `Do` has a negative
determinant (a mirrored placement) the local matrix is reversed so the visual
rotation stays clockwise. The image XObject and its compressed stream are not
decoded or re-encoded, resources and clipping operators stay unchanged, and
other draws/pages are untouched. The stable slot registry is stored in each
history revision and migrates to the shifted token offsets, so instance ids
survive the rotation, later edits, undo/redo and project save/reopen; image
sharing counts and resource names are preserved.

`qw_pdf_edit_write()` serializes the whole document deterministically through
the package's object-level writer (renumbering all reachable objects) into one
in-memory buffer before writing the sink. Like merge/split, it preserves
page-level objects, resources, content, annotations and metadata, but does
**not** copy root `/Outlines`, `/AcroForm` form fields or `/StructTreeRoot`
tagged structure; when present it reports the warning
`pdf/compose_structure_dropped`. It is not a full-fidelity editor. Sources
must be unencrypted; content must be a stream or an array of streams. The
editor and writer are not thread-safe.

### Page text layout and PDF-native source mapping (D2)

`qw_pdf_edit_text_snapshot(edit, page_index, &snapshot, report)` runs the
package's existing `qw_pdf_layout_extract_page()` producer over the current
editor page and returns an independent `QwPdfEditTextSnapshot` that owns the
complete `QwPdfLayoutSnapshot` (scopes, fonts, sources, glyphs, clusters,
Unicode, geometry, flags, mapping sources/confidence and decoded content).
Query the layout through `qw_pdf_edit_text_snapshot_layout()` with the normal
`qw_pdf_layout_*` accessors and `qw_pdf_layout_snapshot_validate()`. Snapshots
are self-contained: they stay readable after later image edits, write-back or
newer snapshots; a new call reflects the editor's current revision. Release
them with `qw_pdf_edit_text_snapshot_release()`.

The snapshot adds native provenance around that layout:

- `qw_pdf_edit_text_scope_map()` maps every layout scope to its page object,
  `/Contents` stream or array container (with per-stream count), Form XObject
  object/generation/name, Form `/Matrix` source and the resources dictionary
  actually used (direct, page-tree inherited or Form-inherited) with separate
  `content_mapped`, `resources_known` and `form_matrix_present` states and
  concrete reasons when a link is unresolved.
- `qw_pdf_edit_text_locate()` maps a logical byte offset in a scope's decoded
  content to the concrete `/Contents` stream index + object and in-stream
  offset. Root page content is the producer's decoded concatenation with one
  LF separator after each stream; separators and content end are reported with
  `is_data == 0` and `in_separator` / `at_content_end` flags. Form scopes map to
  their Form stream. Arrays subtract the preceding decoded stream lengths plus
  separators.
- `qw_pdf_edit_text_font_map()` resolves each layout font to the Font
  dictionary from the scope resources that produced it (resource-name and
  scope identity matter: two scopes may both define `/F1` with different
  fonts). It reports the actual Font `/BaseFont`, Type0 DescendantFont and its
  base name, `/ToUnicode` stream, `/FontDescriptor` (with whether it came from
  the descendant) and the resolved `/FontFile`, `/FontFile2` or `/FontFile3`
  stream object. Non-embedded standard fonts leave the font-program object 0
  with `font_file_reason`; a missing/unresolvable font has `resolved == 0`, a
  concrete `unresolved_reason` and only zero object numbers (never a guessed
  object).

A page with no text returns `QW_STATUS_OK` and an **EMPTY** snapshot
(`status == QW_PDF_EDIT_TEXT_STATUS_EMPTY`, NULL layout, all counts 0, warning
`pdf/edit_text_empty`) rather than fabricated glyph/source/cluster records.
Extraction failures return a non-OK status, `*out_snapshot == NULL` and a
report error; bad arguments/out-of-range pages fail with
`pdf/edit_invalid_argument` / `pdf/edit_page_out_of_range` without touching the
editor. Producer warnings (including
`pdf/layout_extract/complex_fallback` for base-layout fallback) are preserved
in the caller report and copied into the snapshot together with a flags bit.

`tests/pdf_edit_text_test.c` checks the M2-generated Chinese title/list page
(`tests/fixtures/edit/m2-chinese-list.pdf`, a saved M2 FIR artifact with real
embedded CID/TrueType fonts and two shared image draws): CID/GID/ToUnicode/
FontFile2 object chains, `•` U+2022 mapping, full source/glyph/cluster
partition and native stream bytes. After a D1 grayscale edit of one image
draw it asserts every scope/font/source/glyph/cluster record and raw text span
is unchanged, all text operator/string/font/coordinate bytes are untouched
(only the same-length image token differs), font dict/descendant/ToUnicode/
descriptor/program objects are the same, write/reopen preserves all text
records and geometry. A separate old ABI3 CLI readback of the written output
reproduced identical text runs and geometry and unchanged text-region pixels
(only the target image block differs). It also covers a `/Contents` text array,
Form scope/resources/Matrix mapping,
page-tree inherited resources, missing-font unknown mapping with warnings,
EMPTY pages, complex-layout fallback warnings, and the W3C dummy and RFC 2616
historical PDFs. Review-fix coverage adds self-authored direct and nested Form
fixtures where a Form has no own `/Resources`: the direct Form resolves its
Helvetica `/F1` via scope 1 with `resources_inherited=1` from the page
dictionary, and the nested Fm1 (inside Fm0 whose own `/F1` is Courier object
11, while the page `/F1` is Helvetica object 10) resolves Courier object 11
via scope 2 inheriting Fm0's resource dictionary object 6. The scope maps
assert parent-resource propagation, actual `scope_index`, resources object and
inheritance flags; sources locate to the concrete Form streams.

### Replace/delete draws, shared replace-all and bounded undo/redo (D3A)

`qw_pdf_edit_replace_draw_rgba8()` accepts a `QwPdfEditRgba8` block
(`width`, `height`, top-down tight `RGBA8` bytes, exact byte length) and
replaces one draw with a caller-owned opaque image. Width/height must equal
the draw's image dimensions and every alpha byte must be 255; mismatches,
non-opaque pixels and `width*height*4` overflow are rejected before mutation
(`pdf/edit_size_mismatch`, `pdf/edit_alpha_not_opaque`,
`pdf/edit_rgba_overflow`). No alpha is dropped, no soft mask is synthesized
and no JPEG is created: the new image is an unfiltered 8-bit DeviceRGB XObject
(also when the original was DeviceGray). Only the target draw is rebound via
a fresh same-length resource name; the old image object, unselected draws/pages
and all text/font bytes stay intact.

`qw_pdf_edit_replace_draw_rgba8_alpha()` accepts any alpha: opaque blocks
behave as above; non-opaque blocks create a DeviceRGB image plus an unfiltered
8-bit DeviceGray `/SMask` from the straight alpha bytes, keep the same
dimension/same-length resource-name/COW rules, and record journal event 10 for
undo/redo/project replay.  Existing `/SMask` target images are accepted by the
alpha API (complete new RGB+alpha supplied by the caller; opaque input removes
the SMask); the old APIs still reject them.  Colour-space/codec/CTM/compression
coverage is still open.

`qw_pdf_edit_replace_draw_gray8_alpha()` is the Gray-preserving counterpart:
it writes unfiltered DeviceGray plus an optional DeviceGray `/SMask` and
records journal event 11 (gray bytes, optionally followed by alpha bytes), so
Gray targets stay DeviceGray through undo/redo/project replay.

`qw_pdf_edit_scan_eligibility()` is the read-only S0 scan foundation: it
classifies a page via the page-analysis module and returns `scan.eligible`
or a stable rejection reason for the conservative IMAGE_ONLY / covering-image
/ no visible text / no annotations / single editable direct-draw policy.
Scan preview/confirm/apply and dimension/CTM rewriting are not implemented
yet.

With `QUIREWISE_PDF_BUILD_SCAN=ON` (which requires `BUILD_EDIT` and links the
standalone ImgProc/Vision packages), the scan deskew S0 surface (8-bit
DeviceGray and DeviceRGB targets) is:

- `qw_pdf_edit_scan_detect()` — eligibility + Vision skew estimate
  (`qwv_estimate_skew`) on the single editable DeviceGray or DeviceRGB draw
  (for RGB a per-pixel 8-bit luminance proxy `(77*R + 150*G + 29*B + 128) >> 8`
  feeds the single-channel Vision view); read-only;
- `qw_pdf_edit_scan_preview()` — ImgProc `qwimg_scan_rotate_u8` bilinear
  rotation with fill 255 and center crop back to the source pixel dimensions,
  returning malloc-owned pixels and the rotated/crop geometry without
  changing the PDF (`width*height` Gray bytes or `width*height*3` RGB bytes;
  RGB rotates each channel independently with the same parameters, then
  interleaves); `qw_pdf_edit_scan_preview_destroy()` frees it;
- `qw_pdf_edit_scan_apply()` — commits exactly one
  `qw_pdf_edit_replace_draw_gray8_alpha()` edit (alpha NULL, same dimensions,
  journal event 11); a DeviceRGB draw commits one lossless
  `qw_pdf_edit_replace_draw_image8()` replacement instead (journal event 13);
  both participate in undo/redo/project replay.

Low-confidence or absent detection, ineligible pages, unsupported-colour draws and
budget/cleanup failures never modify the editor.  This S0 slice keeps the
source pixel size and does not rewrite CTM/page dimensions, does not flatten
mixed pages, and does not yet cover /SMask targets, ICCBased/DeviceCMYK
colour spaces, 16-bit samples, Indexed outside the RGB-PLTE rule, CCITT
outside 1-bit DeviceGray, or codec (JPX/JBIG2) scan imagery.

Scan targets are the edit model's readable draws: 8-bit DeviceGray/DeviceRGB
with a lossless wrapper chain or a final DCTDecode (JPEG) or CCITTFaxDecode
(1-bit DeviceGray, G4/G3 1D/G3 2D via the public ccitt package) stage, plus
1/2/4-bit DeviceGray sources expanded to 8-bit Gray and 1/2/4/8-bit Indexed
RGB-PLTE sources expanded to 8-bit RGB (fixtures `scan-lowbit-gray{1,2,4,4-flate}.pdf`,
`scan-indexed-gray{1,2,4,8}.pdf`, `scan-indexed-rgb8-flate.pdf`,
`scan-ccitt-{g4,g3-1d,g3-2d,g4-flate}-gray.pdf`; the applied replacement is a
conventional 8-bit Gray/RGB image and undo restores the packed/Indexed/CCITT
baseline).  DCT scan fixtures (`scan-skew-dct-gray/rgb.pdf`) cover
detect/preview/apply/undo end to end.  SMask/Mask/`/Decode` targets, 16-bit
gray, non-Gray low-bit colour, Indexed outside the RGB-PLTE rule, ICCBased,
DeviceCMYK, CCITT outside 1-bit DeviceGray and JPX/JBIG2 payloads remain
non-editable: eligibility
reports `scan.draw_unsupported`, preview/apply reject with
`pdf/scan_not_eligible` and leave the editor/history/bytes unchanged (corpus
`scan-reject-*.pdf`).  Scan apply always writes lossless unfiltered samples;
lossy re-encoding is only available through an explicit
`qw_pdf_edit_replace_draw_image8()` JPEG request with `allow_lossy`.
A scan build without the feature keeps the API symbols but returns
`pdf/scan_not_built`.

Capture-correction applicability: implemented PDF corrections are the S0
centre crop (`scan_preview`), the expanded rotated canvas
(`scan_preview_expanded`), the page-box reframe (`scan_reframe_expanded`),
document-quad perspective rectification (`scan_detect_quad`,
`scan_preview_perspective`, `scan_apply_perspective`), column dewarp
(`scan_preview_dewarp`, `scan_apply_dewarp`) and an arbitrary rectangle crop
(`scan_preview_crop`, `scan_apply_crop`).  Perspective uses Vision
`qwv_detect_document_quad` (default `QwvQuadParams`) followed by ImgProc
`qwimg_scan_perspective_u8` with the returned canonical-rect -> source
homography (bilinear, CONTINUOUS, fill 255); dewarp uses Vision
`qwv_estimate_dewarp` (default `QwvDewarpParams`) followed by ImgProc
`qwimg_scan_remap_columns_u8` (same dimensions; source y = y + shift[x]).
Vision only estimates: preview/apply are refused with
`pdf/scan_quad_low_confidence` / `pdf/scan_quad_not_detected` or
`pdf/scan_dewarp_low_confidence` / `pdf/scan_dewarp_not_detected` unless
`state == QWV_DETECTION_FOUND` (Vision `THRESHOLDS.md` gate); a non-FOUND
result is never applied and never deletes a page.  Such correction is
applicable only to IMAGE_ONLY single-editable-raster pages (8-bit Gray/RGB;
RGB is rectified per channel); pages with vector text, annotations or
multiple draws are refused at eligibility and preview/apply return
`pdf/scan_not_eligible` without changing editor, history or bytes - there is
no flattening, lossy re-encode or silent fallback.  Apply commits one lossless
replacement (Gray event 11, RGB image8 event 13; R2 centred wrapper when
dimensions change); crop bounds errors use `pdf/scan_crop_out_of_range`.

`qw_pdf_edit_replace_draw_gray8_alpha_resized()` is the R2 dimension-changing
Gray replacement.  It shares the Gray/SMask and event 11 rules with the
same-size API, but when the new pixel dimensions differ it wraps only the
target `/Name Do` with a scale-about-centre matrix
(`q sx 0 0 sy (1-sx)/2 (1-sy)/2 cm /name Do Q`), preserving the original
page-space pixel scale and placement centre without touching page boxes,
`/Rotate`, resources or other draws.  Draw-slot offsets migrate across the
wrapper and event 11 stores the new dimensions/payload for deterministic
undo/redo/project replay; old readers fail closed on the resized replay.
The original scan S0 preview/apply API still center-crops to the source
dimensions; /SMask and codec scan targets remain open.  The explicit page-box
expansion companion is `qw_pdf_edit_scan_reframe_expanded()` below.

`qw_pdf_edit_scan_preview_expanded()` / `qw_pdf_edit_scan_apply_expanded()`
are the expanded-canvas variants: preview returns the complete rotated canvas
(no crop; Gray or RGB layout), and apply writes it through the R2 resized
Gray or lossless image8 API with a draw-local centered scale wrapper.  The
original page boxes, `/Rotate` and
`/UserUnit` stay unchanged, so display is still clipped by the page frame
when the rotated canvas is larger; /SMask and codec scan targets
remain open.

`qw_pdf_edit_scan_reframe_expanded()` is the page-box companion of the
expanded-canvas apply: it expands the effective `/MediaBox` (and an explicit
or inherited `/CropBox`) so the complete placed rectangle of the single
eligible direct image draw fits the page frame.  The placed rectangle is the
image unit square through the full CTM at the draw, including the R2 centred
scale wrapper and any user `q`/`Q`/`cm` state resolved from the current page
content; `/Rotate` and `/UserUnit` are untouched.  It uses the same scan
eligibility gate (no flattening of text/vector pages), commits at most one
history revision and journal event 12 (page index, flags and the two explicit
boxes; older readers fail closed on the unknown event).  A placed rectangle
that already fits is a no-op (`scan.reframe_unchanged`, no revision/event); a page
without a CropBox keeps the implicit default (CropBox = MediaBox) and gets only
the grown MediaBox.  The geometry-only API is also available when
`QUIREWISE_PDF_BUILD_SCAN=OFF`.

Orientation and interpolation semantics: `read_pixels()` and every
replacement work in the image XObject's own top-down row order.  Orientation
is placement-driven (`/Contents` CTM, page `/Rotate`, `rotate_draw`, scan
per-channel rotation); no implicit EXIF rotation (JPEG APP markers are
ignored for PDF image XObjects) or `/Decode` flip is applied, and `/Decode`
arrays stay non-editable.  A target image's `/Interpolate` viewer hint is
preserved on the replacement image XObject (image8 and the RGBA/Gray alpha
paths); an absent hint stays absent.  A replacement draw with a flipped CTM
keeps the original `q ... cm` placement bytes and only renames the draw
token, so the samples are not flipped behind the caller's back.
The EXIF-tagged baseline JPEG fixture `scan-exif-gray.pdf` (APP1 Exif
Orientation = 6, rotate 90 CW) reads byte-identically to its untagged
reference `scan-skew-dct-gray.pdf` (160x120 stored orientation), and
`quirewise_pdf_edit_scan_exif` pins detect/preview/apply/undo and image8
replacement on it.

`qw_pdf_edit_delete_draw()` removes one draw's visible painting for any
enumerated direct draw (including unsupported image kinds — no image decode is
needed). Only the target `/Name Do` bytes are replaced by equal-length spaces,
so all other content bytes, q/Q state, text operators, source offsets and
resources remain unchanged; page/resources/XObject/content objects are cloned
COW and no XObject entry is pruned. In-session, surviving draws keep their
`instance_id`/`draw_index` (gaps are allowed after deletion; `draw_at()` is
dense over live draws, `find_draw()` rejects the removed id until undo). A
written/reopened editor recomputes dense slots from the remaining draws,
because PDF stores no editor-slot ids.

`qw_pdf_edit_replace_all_rgba8()` locates the target draw's image object and
rebinds **every** enumerated direct draw in the document referencing that
object, with the same RGBA8/dimension/opacity rules applied to all affected
draws before anything is mutated. One new shared DeviceRGB image object is
created; no per-draw image copies are made. Each affected page is cloned COW
and every affected `/Name` token is rewritten to a fresh same-length resource
name bound to that one new image. Old resource entries stay bound to the old
image object, so old image bytes and any non-enumerated users (for example
Form XObjects) are preserved. All affected pages commit atomically as one
history revision; a failure on any reference changes nothing.

History is bounded linear in-memory undo/redo:
`qw_pdf_edit_undo()`, `qw_pdf_edit_redo()`, `qw_pdf_edit_can_undo()`,
`qw_pdf_edit_can_redo()`, `qw_pdf_edit_history_info()` and
`qw_pdf_edit_set_history_limit()` (default 8 undoable steps, hard maximum 64;
0 disables undo). Every successful grayscale/replace/delete/replace-all adds
one revision; failed operations never advance history or clear redo. The
initial state is revision 0; new edits get monotonically increasing revision
ids, undo/redo restore a previous/next state's revision id, and a new edit
after undo clears the redo branch. At the bound the oldest state is reclaimed,
the caller report gets warning `pdf/edit_history_truncated`, and
`history_info.dropped_state_count` increases. Empty undo/redo returns
`QW_STATUS_ERR_EMPTY` with `pdf/edit_history_empty` and changes nothing.
Restoring a revision restores page dictionaries/resources/content bytes, draw
enumeration and D2 text semantics; already-returned independent text snapshots
remain readable.

**Persistence gap in plain PDF output:** a PDF written by
`qw_pdf_edit_write()` reopens as the current image/text/edit state and remains
editable, but its history starts at revision 0 because PDF has no editor
journal. PDF-D3B's separate project save/open API below persists the base PDF
plus the edit journal and restores undo/redo/revision state across process
restarts.

`tests/pdf_edit_d3_test.c` exercises every operation on the M2 Chinese/list
page (two shared image draws), including exact D2 text-record/glyph/cluster/
font fidelity, token-only byte changes, write/reopen, stable slots, bounded
undo/redo and failure no-pollution; multipage replace-all uses the
self-authored `two-pages-shared` fixture, gray replace and array delete use
self-authored D1 fixtures, and unsupported-image behavior uses the
self-authored `unsupported-and-nested` fixture. A separate old ABI3 CLI run on
the written outputs confirms identical text/geometry and pixel changes only in
the intended image blocks (the target block for replace/delete, both shared
blocks for replace-all, and undo/redo byte-identical to the corresponding
states). Review-fix regression coverage in the same target uses the
self-authored `/X Do` + trailing-text fixture: one-character names are replaced
by a fresh one-character name so all D2 offsets stay fixed for grayscale,
replace and shared replace-all; when all 62 one-character names are occupied,
the three COW operations reject with `pdf/edit_resource_name_unavailable`
before any page/history/output mutation. New objects are batched and registered
only by the commit helper after content capture and history/object-table
capacity reservation, so failed operations leave no unreachable object-table
entries.

### Self-contained versioned edit projects (D3B)

`qw_pdf_edit_save_project(edit, &out_project, report)` serializes the retained
base PDF, the canonical edit-event journal and a fixed footer into one
self-contained little-endian blob. `qw_pdf_edit_open_project(data, size,
limits, report, &out_edit)` validates the blob, opens the base PDF under the
caller's `QwLimits`, then replays the journal through the same public
operations. It restores not only the current pages, draws and D2 text/native
maps but also the complete in-memory history state: current undo/redo cursor
(including a save made after undo with a live redo branch), revision and
next-revision ids, history limit, state count, dropped-state count and
cleared-redo count. `save_project` is `const` and byte-deterministic; saving
immediately after opening reproduces the exact blob. The blob is independent of
the caller's input buffers, editor and paths (the open editor copies all base
and event data it needs; the caller may overwrite/free the blob, original
input and original editor immediately after a successful open). A failed open
returns `*out_edit == NULL`, never mutates the borrowed input and reports a
stable error; a failed save clears `out_project`.

Project format v1 (all integers little-endian, fixed offsets, no external
data): an 80-byte header (`QWPED3B\0` magic, version 1, endian marker
`0x01020304`, header size 80, flags 0, total size, base size, event count,
payload size, footer size 64, ABI word bits, IEEE CRC-32 over the whole blob
with the CRC field treated as zero, reserved zeros); base PDF bytes; 32-byte
event headers (`type`, `width`, `height`, reserved, `instance_id`,
`data_size`) with event types grayscale=1, replace=2, delete=3, replace-all=4,
undo=5, redo=6, history-limit=7, page-rotate=8, draw-rotate=9,
replace-alpha=10, replace-gray-alpha=11, page-boxes=12 and
replace-image8=13; a page-boxes event
carries 72 data bytes (u32 page index, u32 flags, f64 MediaBox[4], f64
CropBox[4]) replayed through the same COW page-box helper; a replace-image8
event carries `width*height*components` sample bytes prefixed by two bytes
`[components, encoding]` (data_size = 2 + width*height*components) and is
replayed through the same image8 replacement API, and RGBA replace events carry
`width*height*4` raw RGBA bytes, history-limit events carry the new bound in
`data_size`, and all other event fields are canonical zeros. A 64-byte footer
of eight u64 values stores limit, undo depth, redo depth, state count,
revision, next revision, dropped states and cleared redo states. Open checks
magic/version/endian/ABI, header/footer sizes, exact total/payload lengths,
reserved/canonical fields, CRC, per-event bounds and overflow, replay success,
exact journal consumption, event count and every footer field against the
replayed `history_info`. Bounds are 1 GiB blob size and 1,000,000 events.
Stable codes: `pdf/edit_project_bad_magic`, `...unsupported_version`,
`...unsupported_abi`, `...truncated`, `...corrupt`, `...limit`,
`...invalid_event`, plus normal base-open errors; allocation failures report
`internal/out_of_memory`. The base PDF is embedded uncompressed in the project,
so a project is self-contained but larger than the written PDF.

`tests/pdf_edit_project_test.c` covers initial/base-only round trips,
grayscale/replace/delete/replace-all across a four-edit sequence with exact D2
text/glyph/font/native map equality at every undo/redo revision, output and
state byte-identity, save-after-undo with preserved redo, new edit after reopen
undo clearing redo at the next monotonic revision, history-limit bounds and
runtime lowering (dropped-state retention, undo availability, redo cursor),
deterministic double-save/resave, self-contained blobs after source release,
and a failure matrix (bad magic/version/endian/ABI/flags/header/footer sizes,
CRC tamper, truncated at many offsets, trailing bytes, tampered lengths/counts/
event fields/footer state, corrupt base with valid CRC, tiny limits, NULL/in-
valid arguments, input immutability and output clearing). It reuses the M2
self-authored M3 fixture and the D2/D3 helper checks; it does not edit or claim
W3C/RFC documents.


## Optional on-demand page project (`Quirewise::PdfPaged`)

`QUIREWISE_PDF_BUILD_PAGED` (default **OFF**) adds the on-demand page
project. It compiles `src/pdf_paged.c` into `quirewise_pdf`, installs
`include/quirewise/pdf/pdf_paged.h` and exports the `Quirewise::PdfPaged`
interface target linking `Quirewise::Pdf` and `Quirewise::Ir`. With the option
off, the default public headers, exports and ABI are unchanged. Turning it on
adds eighteen `qw_pdf_paged_*` symbols shared through the same map/def
mechanism as `PdfIr` and `PdfEdit`. The optional target requires the installed
`QuirewiseIr` package (or `QUIREWISE_IR_SOURCE_DIR`); IR has no dependency on
PDF. The optional paged ABI is now **3**.

The package is a QWP 1.0 container whose independently checksummed page
payloads use schema **`QPDFPG02` 2.0**, documented byte-for-byte in
`pdf_paged.h`. A 112-byte header stores page index, geometry, rotation, and
total/text/image run counts. Runs preserve legacy extraction order: text runs
have a 56-byte prefix plus optional font name and UTF-8 text; image runs have a
72-byte prefix plus optional image name and media type, and reference a QWP
resource id. Encoded image payloads (PNG/JPEG/JP2 and other extractor-emitted
formats) are opaque bytes stored as QWP resource type 2. `qw_pdf_paged_build()`
calls QWP's add-resource operation for every image placement, so identical
`(type, bytes)` payloads are stored once across all placements/pages while
geometry and order remain per run. The legacy `QPDFPG01` 1.0 text-only pages
remain readable; new builds emit 2.0.

An image run for which the legacy extractor produced no media type or bytes
cannot be represented. Instead of dropping it or exposing a partial page,
`qw_pdf_paged_build()` writes one whole-page fallback marker (zero runs, flag
bit 1, UTF-8 reason), records one `pdf/paged_page_fallback` warning with the
page location, and increments `fallback_pages`. Reading it returns an empty
snapshot with `is_fallback` set and a non-NULL
`qw_pdf_paged_page_fallback_reason()`; callers must route that whole page to
their existing PDF path. The legacy extractor already turns vector/shading/
pattern paint into raster image runs and includes image/glyph-image resources;
this is still positioned-content fidelity, not a native content-stream or
font-embedding replacement. Annotations, optional content, structure and
native vector reconstruction remain outside this project.

ABI 3 adds an optional **captured full-page raster**, still on the same
`QPDFPG02` page payload. A caller that already has a trusted rasterizer (for
example the PDF SDK, which this library does not depend on) can pass a
top-down RGBA8 surface, its pixel dimensions, finite positive pixels-per-point
scale and purpose (unspecified/view/print) to `qw_pdf_paged_attach_render()`.
It is stored as QWP resource type 3 with a 40-byte `QPDFRD01` header plus raw
pixels, and becomes an extra dependency of that page (even a fallback page).
The page is replaced COW, positioned runs/schema are unchanged, and identical
captures deduplicate. `read_page()` loads/copies that resource through the
bounded resource cache; `qw_pdf_paged_page_render()` returns it without
requiring PDF/SDK decode. Captures are optional: ABI 2 packages/pages without
one read exactly as before. This is an opaque captured render payload, not a
font/vector re-rasterization from positioned text; without an attached capture
the library does not promise pixel render. The default capture budget is
256 MiB per surface.

```c
#include "quirewise/pdf/pdf_paged.h"

QwBuffer project;
QwReport *report = qw_report_create();
QwStatus status = qw_pdf_paged_build(pdf_bytes, pdf_size, NULL,
                                     &project, NULL, report);
if (status == QW_STATUS_OK) {
    QwPdfPagedPackage *package = NULL;
    QwPdfPagedOpenOptions options = QW_PDF_PAGED_OPEN_OPTIONS_INIT;
    options.on_page_decoded = on_decoded;      /* optional observer */
    options.decode_user_data = &decode_log;
    if (qw_pdf_paged_open_file("rfc2616.qwp", &options, &package, report) ==
        QW_STATUS_OK) {
        uint32_t pages = qw_pdf_paged_page_count(package); /* no page decode */
        QwPdfPagedPage *page = NULL;
        if (qw_pdf_paged_read_page(package, 0, &page, report) == QW_STATUS_OK) {
            QwPdfPagedPageInfo info;
            const QwPdfPagedRunRef *order;
            size_t order_count = 0;
            qw_pdf_paged_page_info(page, &info);
            order = qw_pdf_paged_page_order(page, &order_count);
            /* order item -> page_run(text) or page_image(image) */
            if (info.image_run_count > 0) {
                status = qw_pdf_paged_replace_image(
                    package, 0, 0, "image/png", new_png, new_png_size, report);
            }
            /* ABI 3, optional: attach/supply exact RGBA capture from a rasterizer. */
            if (status == QW_STATUS_OK && have_capture) {
                status = qw_pdf_paged_attach_render(
                    package, 0, width, height, rgba_pixels, rgba_bytes, scale,
                    QW_PDF_PAGED_RENDER_PURPOSE_VIEW, report);
            }
            qw_pdf_paged_page_destroy(page); /* old snapshot never changes */
        }
        if (status == QW_STATUS_OK &&
            qw_pdf_paged_save(package, &saved_project, report) == QW_STATUS_OK) {
            /* saved_project is deterministic; qw_buffer_free when done */
        }
        qw_pdf_paged_close(package);
    }
    qw_buffer_free(&project);
}
qw_report_destroy(report);
```

`open_memory()` borrows caller bytes until close; `open_file()` owns its
handle. Open reads only header+index; `page_count()` is pure metadata.
`read_page()` loads/checksums only that page, copies its referenced resource
bytes through QWP's bounded resource cache, builds the text/image run order,
and invokes the callback only after full validation. Page snapshots own all
runs/strings/image bytes and survive later reads, edits, failures and package
close until `page_destroy()`.

`replace_image()` adds/deduplicates one encoded resource in the QWP document
and replaces only the selected page with revision+1 and updated dependencies;
QWP invalidates only that page. Other pages keep original bytes/revision.
`save()` copies clean pages raw from the reader and re-encodes only dirty
pages; repeated saves are byte-identical. Old snapshots never change. The QWP
defaults are 8 MiB/64 entries per page/resource cache. `max_page_bytes` is
checked against index metadata before payload read; budget, out-of-range,
corrupt payload/resource and truncated package errors remain explicit. The
package is single-threaded; independent packages are independent.

`tests/pdf_paged_test.c` covers page locality/failure isolation, claim order and
image resources, RFC 2616 all 114 pages (109,421 text runs + 115 image runs;
two unique payloads, 113 duplicate additions, exact run/byte comparison to
legacy), whole-page fallback warning/marker, shared-image COW
edit, revision/cache isolation, deterministic save, old snapshot lifetime and
reopen of untouched pages.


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
- Merge/split preserve the first source's root `/Outlines` object (including
  nested bookmark items and actions) when every page of that source is in the
  selection, with destination page references remapped. A catalog `/Dests`
  dictionary (indirect or inline) or an indirect/inline `/Names /Dests`
  dictionary tree is copied with page destinations remapped when those
  outlines are retained; other sources'
  outlines, outlines from partially selected first sources, form fields and
  tagged structure are not copied and report `pdf/compose_structure_dropped`
  once.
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
- Raw image samples (DeviceGray/RGB/CMYK, Indexed, Lab/CalRGB/CalGray, with
  /Mask or /SMask) are decoded and wrapped as PNG image blocks, including
  FlateDecode streams with PNG predictors (10–15) and TIFF predictor 2 for
  1/2/4/8/16-bit samples; other predictor modes remain unsupported.
  DCT/JPX/CCITT/JBIG2 payloads are preserved/extracted as documented, and
  JPEG, PNG, uncompressed 1/4/8/24/32-bit BI_RGB BMP, 8-bit BI_RLE8 /
  4-bit BI_RLE4 BMP and RGB-masked 16/32-bit BI_BITFIELDS BMP can be
  embedded (alpha bitfield masks/OS-2 DIB remain unsupported).
- Merge/split are page-level: the first source's outlines are retained only
  when all of its pages are selected (page destinations remapped, together
  with a `/Dests` dictionary or `/Names /Dests` destination tree whether
  indirect or inline); forms and tagged structure are always dropped,
  encrypted sources must be decrypted first.
- CID font `/W` widths are approximated for text-box sizing; complex vertical
  writing and non-BMP CJK fall back to U+FFFD in the UCS-2 fallback path.
- Public-key (certificate) encryption is not supported; only the Standard
  Security Handler is.
- Forms, XFA, outlines/bookmarks and annotation types other than links are not
  modelled.
- Very large documents are parse-fast but serialization-heavy: a 194-page
  RFC PDF produces a ~223 MB IR JSON (the reader itself runs at ~5–8 ms/page).

## Reading order

`include/quirewise/pdf/pdf_reading_order.h` adds a logical reading order for
papers, multi-column pages and mixed-direction text: structure-tree/MCID order
when a valid tree maps, geometric multi-column, vertical, RTL, table and
formula inference otherwise, with explicit uncertainty on conflicts and
ambiguous gutters. It returns ordered blocks, paragraphs, lines, formula spans
and copy text (full, body-only and paragraph-broken) while preserving paint
order and geometry. See [docs/reading-order.md](docs/reading-order.md).

The view snapshot in the SDK consumes the same order through
`QW_PDF_VIEW_TEXT_SNAPSHOT_FLAG_READING_ORDER`; hit testing, selection, copy
and search then follow reading order, while the default snapshot keeps the
visual-line order.

## Read views: Fixed and Flow

`qw_read` for PDF emits the **Fixed** view (fidelity projection: positioned
text runs, real source images and synthetic glyph images gated by `text_only`
/ `skip_glyph_images`). When the caller requests the **Flow** view through
`QwReadOptions.view_hints` containing `QW_VIEW_FLOW` (the CLI `read` and
single-file `convert` set `FIXED|FLOW`), the provider also emits a Flow view
built from page analysis, reading order and the legacy text runs: roles
(headings, paragraphs, tables, formulas, figures), logical order and loss
records. For compatibility, `view_hints == 0` keeps PDF **Fixed-only**: `0`
means the provider default, and for PDF that default is Fixed-only rather than
all views. Callers that need Flow must ask for it explicitly; direct `qw_read`
/ `qw_convert` consumers that do not set hints observe unchanged Fixed output.

Content the IR cannot express is recorded on the report under
`formula/{content,structural}`, `text/{content,structural}`,
`layout/{structural,content}` and `style/structural`, with warnings such as
`pdf/provider/order_uncertain`, `pdf/provider/text_fallback` and
`pdf/provider/image_projection_fallback`. Page-analysis caps (scope/Form depth,
operand or record limits) set `QW_PDF_PAGE_FLAG2_ANALYSIS_INCOMPLETE`; resource
limits that abort analysis report `pdf/page/limit` with status
`RESOURCE_LIMIT` rather than an out-of-memory token.

PNG decoding for 8-bit-and-below images is delegated to `quirewise-png`
(16-bit PNG components, tRNS/alpha compositing over white, CCITT/JBIG2
bilevel images and JPEG pass-through remain in the PDF writer). BMP files
are decoded by `quirewise-bmp` in its strict PDF profile; the page layout,
object numbering/deduplication, white compositing and placeholder fallback
remain in the PDF writer.

## Unified layout, page analysis and font policy

The public `pdf_layout.h` contract (layout model 1.0.0 / ABI 1) stores one
positioned-text snapshot per page: glyphs grouped into clusters, logical and
paint order, source/code/Unicode mapping, geometry, visibility, semantic
spans, inline images and structure markers. `pdf_layout_extract.h` is the
page-to-layout bridge: it runs the horizontal/vertical layout producer and the
complex-text refinement, returning the base layout plus the stable warning
`pdf/layout_extract/complex_fallback` when refinement is not applicable.
`pdf_semantic.h`, `pdf_page_analysis.h` and `pdf_reading_order.h` consume the
snapshot without changing its geometry; page analysis is opt-in and separate
from content flags/page info.

`pdf_font_render.h` is now ABI 2. `QwPdfFontRenderOptions` selects user
directories, system directories and deterministic mode (default:
`ALLOW_USER_DIRS`, no configured directories, system off).
`qw_pdf_font_renderer_create_ex()` creates a resolver for a layout snapshot;
`qw_pdf_font_renderer_diagnostics()` resolves every glyph and returns
source/selection diagnostics (source, conflict, substitution, mapped built-in/
user/system/embedded, missing glyph, real whitespace, opaque program). The
historical `qw_pdf_font_renderer_create()` remains a deterministic wrapper.
Diagnostics and their strings are malloc-owned and released with
`qw_pdf_font_renderer_diagnostics_free()`.

## Optional Unicode NFC normalization

`QUIREWISE_PDF_USE_UNICODE_NORMALIZATION` (default `OFF`) links the standalone
`Quirewise::Unicode` package and writes generated Flow prose, table-cell text,
figure alternative text and captions, and `/Info` plus XMP `title`/`author`/
`subject` metadata in Unicode NFC. Composed and canonically decomposed inputs
then produce byte-identical PDFs. Code blocks, links, list markers, images and
the raw/Fixed byte-exact pass-through path stay unchanged; invalid UTF-8 or
a failed per-string allocation retains the original bytes. The option adds no
public symbols and leaves the default build unchanged. Configuration and
install details are in [docs/usage.md](docs/usage.md), section 7.

## Optional UAX #14 line break opportunities

`QUIREWISE_PDF_USE_UAX14_LINE_BREAK` (default `OFF`; requires
`QUIREWISE_PDF_USE_LAYOUT=ON` and `QUIREWISE_PDF_USE_UNICODE=ON`) makes the
Flow paragraph composer split each space-free prose run at the default
Unicode 18.0.0 UAX #14 opportunities from `qwu_line_break_offsets` (in the
standalone `Quirewise::Unicode` package). The measured pieces become a
`QWL_WRAP_WORD` followed by `QWL_WRAP_CONTINUATION` items from
`Quirewise::Layout`, so they stay adjacent without space-width gaps but may
wrap between any two opportunities. This enables hyphenated compounds and
CJK text to break inside a previously indivisible word (ASCII spaces keep
their existing explicit SPACE items) while the same strict fit rule,
line height, pagination and text emission stay unchanged. ASCII spaces and
hard newlines keep their existing explicit SPACE/HARD_BREAK item handling;
the splitter covers the paragraph loop used by Flow headings, paragraphs,
quotes, list bodies, captions and footnotes, the plain table-cell wrap path,
and the unsupported-image placeholder alt-text wrap; code blocks remain
unchanged. Invalid UTF-8 or an OOM while allocating temporary
arrays/items falls back or fails as documented; temporary arrays are freed
after each run. Pure ASCII alphanumeric runs use the legacy single-word fast
path because the default rules forbid internal breaks there (LB23/LB25/LB28);
short runs use fixed 64-element stack scratch for scalars/offsets and only
longer runs allocate temporary arrays. The default build and the
Layout-on/non-UAX14 output are
unchanged, no public symbols are added, and the installed package declares
both `find_dependency(QuirewiseUnicode CONFIG)` and
`find_dependency(QuirewiseLayout CONFIG)`. See
[docs/usage.md](docs/usage.md), section 8.

## Shared library and exports

`QUIREWISE_BUILD_SHARED=ON` builds `quirewise_pdf` as a shared library. Its
Windows `.def` and Linux version-script export lists are generated from the
public headers (`cmake/quirewise_pdf.def`, `cmake/quirewise_pdf.map`): 142
public `qw_pdf_*` symbols are exported, while internal prefixes such as
`t13_*` and `qwpl_*` are hidden. With `QUIREWISE_PDF_BUILD_EDIT=ON` the shared
library exports 172 `qw_pdf_*` symbols (142 default + 30 edit, including the
D3B project save/open APIs); `QUIREWISE_PDF_BUILD_PAGED=ON` adds eighteen
`qw_pdf_paged_*` symbols. Internal edit and paged helpers remain hidden. The
package version is 0.19.0.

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
- `quirewise_pdf_edit` — shared-image and shared-content/resource two-page
  fixtures, DeviceRGB grayscale and DeviceGray preservation, copied content
  arrays, Form/inline/unsupported image boundaries, explicit structure
  warnings, independent W3C/RFC opening, and no-pollution on rejected edits.
- `quirewise_pdf_edit_text` — M2 Chinese/list `•` + two shared image draws
  through a D1 edit with text/glyph/cluster/font-byte invariance and reopen;
  `/Contents` text array, Form and inherited-resource provenance, missing-font
  unknowns, direct/nested Form inherited-Resources mapping (parent resource
  propagation to the actual `scope_index`, resources object and
  `resources_inherited` flag, Helvetica/Courier object identity), EMPTY/
  bad-argument behavior, complex-layout fallback warnings, and independent
  W3C/RFC text mapping.
- `quirewise_pdf_edit_d3` — replace one draw with opaque RGBA8 (pattern bytes,
  alpha/size/overflow rejection), delete a shared-image draw (target block
  gone, sibling/text unchanged, slot gaps and undo restore), replace-all with
  one shared image object on M2 and on the two-page shared fixture, exact D2
  text/font records and content-token checks, write/reopen, history bounds,
  redo clearing, revision monotonicity and failed-operation isolation;
  self-authored `/X Do` + trailing-text coverage for fresh one-character names
  preserving every D2 offset across grayscale/replace/replace-all plus
  all-62-names-occupied rejection with no mutation.
- `quirewise_pdf_edit_project` - self-contained versioned project save/open:
  base-only and multi-edit/replace-all/grayscale/delete round trips, exact D2
  text/font/native-map and serialized-output equality at every undo/redo state,
  saved redo cursors and branches, new-edit-after-reopen revision/redo
  clearing, bounded/lowered history and dropped-state retention, deterministic
  resave, self-contained blobs after source release, and malformed/truncated/
  tampered/oversized/limit/NULL failure isolation.
- `quirewise_pdf_paged` — optional QWP project build/open, no-decode metadata,
  requested-page decode callback, legacy text/image/order/geometry equality on
  RFC 2616 (114 pages, 115 image placements, two deduplicated payloads),
  whole-page fallback reporting, shared-image COW edit/save/reopen, explicit
  range/budget/corrupt/truncated failures, old snapshot survival, and ABI 3
  captured RGBA render attach/dedup/COW/reopen on normal and fallback pages.
- `quirewise_pdf_ccitt` — Group 4 fixture decoding, PNG payload equality and
  the CCITT image round trip.
- `quirewise_pdf_jbig2` — JBIG2 image embedded in a PDF decoded back to PNG
  pixels.
- `quirewise_pdf_reading_order` — self-made papers/multi-column/spanning
  figure/vertical/RTL/tagged structure/conflict/table/formula/multipage
  fixtures: reading order, paragraph boundaries, copy streams, formula spans,
  cluster permutation and API contract.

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
