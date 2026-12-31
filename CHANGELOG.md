# Changelog

All notable changes to the Quirewise PDF library are recorded here. The
library version is independent of the PDF SDK product version.

## Unreleased - ALG3 /Indexed (DeviceRGB PLTE) RGB8 expansion

- 1/2/4/8-bit `/Indexed` images whose colour space is
  `[/Indexed /DeviceRGB hival lookup]` with a valid PLTE lookup (string or
  stream, at least `3*(hival+1)` decoded bytes) and no sample index above
  `hival` are now editable as an expanded 8-bit RGB view: packed 1/2/4-bit
  index rows (MSB first, byte aligned) or 8-bit index samples are looked up
  in the palette and expanded to tight RGB24.  Draw descriptors report
  `editable=1`, `bits_per_component=8`, `components=3`; Draws keep their
  original stream until a replacement, and `read_pixels`, replacements,
  `image8` and all scan consumers operate on the RGB view.  Writes are
  conventional 8-bit DeviceRGB images (image8 event 13; R2 wrapper when
  dimensions change) and undo restores the packed Indexed baseline bytes.
  Rejections keep their existing reason/error: missing or short/undecodable
  PLTE, non-DeviceRGB base colour space, `/ImageMask`, `/SMask`, `/Mask`,
  `/Decode`, DCT or other unsupported filters, 16-bit samples and any sample
  index above `hival`.  New fixtures `scan-indexed-gray{1,2,4,8}.pdf`,
  `scan-indexed-rgb8-flate.pdf` (PLTE stream + Flate samples) and
  `scan-reject-indexed-{noplte,shortplte,graybase,smask,decode,dct,16bit}.pdf`;
  the pre-existing `scan-reject-indexed.pdf` now uses the out-of-range-index
  reason; new CTest `quirewise_pdf_edit_scan_indexed`.

## Unreleased - ALG3 CCITTFaxDecode 1-bit DeviceGray editing (G4, G3 1D/2D)

- `CCITTFaxDecode` (CCF) as the final filter stage of a 1-bit DeviceGray image
  (no /ImageMask, /SMask, /Mask or /Decode; supported lossless wrappers may
  precede it) is now editable through the public `quirewise-ccitt` package:
  `/K` selects Group 4 (<0), Group 3 one-dimensional (0, default) or Group 3
  two-dimensional (>0); `/Columns` (default image width) must equal the image
  width; `/Rows` (default image height) must be 0 or the image height;
  `/EndOfLine` is tolerated; `/BlackIs1` is accepted without flipping the
  editor view; `/EncodedByteAlign true` and `/DamagedRowsBeforeError > 0`
  are rejected with specific unsupported reasons.  Decoded bits are treated
  as ink (1 = black) and presented as the expanded 8-bit Gray view (ink 0,
  paper 255), matching the IR CCITT decoder; `/ImageMask` stencils stay
  rejected.  Reads, scan detect/preview/apply/expanded, image8 replacements
  and undo all use the expanded view; writes are conventional 8-bit Gray
  replacements (no CCITT re-encoding) and undo restores the CCITT baseline.
  New fixtures `scan-ccitt-{g4,g3-1d,g3-2d,g4-flate}-gray.pdf`,
  `scan-reject-ccitt-{align,damaged,columns,imagemask}.pdf`, the stream data
  `tools/data/ccitt-stream-*.b64`, `tools/ccitt_stream_tool.c`,
  `tools/make_scan_ccitt_fixtures.py` and CTest
  `quirewise_pdf_edit_scan_ccitt`.

## Unreleased - ALG3 EXIF-tagged DCT sample (orientation ignored)

- Test-only slice: new fixture `scan-exif-gray.pdf` (the self-authored
  baseline grayscale JPEG payload with an APP1 Exif segment carrying
  Orientation = 6, rotate 90 CW) and generator
  `tests/tools/make_scan_exif_fixtures.py`.  PDF image XObjects have no EXIF
  semantics: `read_pixels()` returns the stored 160x120 grid byte-identically
  to the untagged `scan-skew-dct-gray.pdf` reference, scan detect/preview/
  apply use the stored orientation, image8 lossless replacement and undo
  restore the EXIF-bearing baseline bytes.  No library code change.

## Unreleased - ALG3 1/2/4-bit DeviceGray expansion (edit + scan)

- 1/2/4-bit DeviceGray image XObjects (no /SMask, /Mask or /Decode, supported
  lossless filter chain) are now editable as an expanded 8-bit Gray view:
  packed rows are unpacked (MSB first, byte-aligned rows) and samples scale
  linearly to 0..255 (1-bit 0/255, 2-bit 0/85/170/255, 4-bit multiples of 17).
  The draw descriptor reports `editable=1`, `bits_per_component=8`,
  `components=1`; `read_pixels`, the Gray/RGB/alpha replacements, `image8`
  and every scan consumer operate on the expanded pixels, while the packed
  source stream stays byte-identical until a replacement commits a
  conventional 8-bit image (undo restores the packed baseline).
- Scan pages whose only draw is such a low-bit DeviceGray image become
  eligible: detect/preview/apply and expanded apply work on the expanded
  8-bit Gray samples; apply writes an 8-bit unfiltered DeviceGray image with
  event 11 (dimension-changing expanded apply uses the R2 wrapper).  16-bit
  Gray, 1/2/4-bit non-Gray colour, Indexed/ICCBased/DeviceCMYK, /SMask,
  /Mask, /Decode and JPX/CCITT/JBIG2 payloads keep their existing rejection
  contracts.  New fixtures `scan-lowbit-gray{1,2,4,4-flate}.pdf`,
  `scan-reject-rgb4.pdf`, `scan-reject-gray1-decode.pdf` and CTest
  `quirewise_pdf_edit_scan_lowbit`; the codec/colour rejection corpus drops
  the now-supported 4-bit Gray case.

## Unreleased — ALG3 perspective quad, column dewarp and rectangle crop scan APIs

- Seven additive PDF Edit scan symbols (51 `qw_pdf_edit_*`, 193 `qw_pdf_*`
  with EDIT on): `qw_pdf_edit_scan_detect_quad`, `scan_preview_perspective`,
  `scan_apply_perspective`, `scan_preview_dewarp`, `scan_apply_dewarp`,
  `scan_preview_crop`, `scan_apply_crop`.  New source TU
  `src/pdf_edit_scan_geom.c`; ImgProc/Vision call sites exist only with
  `QUIREWISE_PDF_BUILD_SCAN=ON` (otherwise `pdf/scan_not_built`).
- Perspective: Vision `qwv_detect_document_quad` (default params) reports
  corners/homography/state on the eligible Gray or RGB draw (luminance proxy
  for RGB); `scan_preview_perspective`/`apply_perspective` warp with ImgProc
  `qwimg_scan_perspective_u8` into `rect_width x rect_height`, per channel for
  RGB, and only when `state == QWV_DETECTION_FOUND`; non-FOUND states reject
  with `pdf/scan_quad_low_confidence`/`pdf/scan_quad_not_detected`.
- Dewarp: Vision `qwv_estimate_dewarp` + ImgProc
  `qwimg_scan_remap_columns_u8` (column shifts, same dimensions, per channel
  for RGB) with the same strict FOUND gate
  (`pdf/scan_dewarp_low_confidence`/`pdf/scan_dewarp_not_detected`).
- Rectangle crop: arbitrary `(x, y, width, height)` extraction with bounds
  checks (`pdf/scan_crop_out_of_range`), tight top-down samples; apply commits
  the cropped raster through the lossless R2 wrapper (event 11/13).
- All entry points use the existing scan eligibility gate, never mutate on
  preview/rejection, keep multi-draw/vector/annotation pages refused with
  `pdf/scan_not_eligible` (no flattening), and apply adds one undoable
  revision.  New fixtures `scan-quad-gray/rgb.pdf` (rotated page on dark
  photo background, quad FOUND), `scan-dewarp-*.pdf` (wave rows; Vision
  returns NONE -> rejection), generator `make_scan_geom_fixtures.py`, and CTest
  `quirewise_pdf_edit_scan_geom`.  Scan test targets moved to
  `cmake/scan_tests.cmake` to keep `CMakeLists.txt` within 1500 lines.

## Unreleased — ALG3 orientation/interpolation and crop/perspective/dewarp applicability

- Replacement image XObjects now preserve the target image's `/Interpolate`
  viewer hint (image8 lossless/JPEG and the RGBA/Gray alpha paths; absence
  stays absence) via the shared COW replacement.  Orientation remains
  placement-driven (content CTM, /Rotate, rotate_draw, scan per-channel
  rotation); EXIF markers are not applied and /Decode arrays stay rejected.
  Two self-authored fixtures (`interpolate-true/false.pdf`) and CTest
  `quirewise_pdf_edit_image_flags` pin the flag across image8, alpha/SMask
  and second-generation rewrites plus a flipped-CTM draw whose placement
  bytes stay unchanged.
- Documented capture-correction applicability: centre crop / expanded canvas
  / page-box reframe are implemented; perspective rectification and dewarping
  are not wired into the PDF scan API (intended Vision quad/dewarp + ImgProc
  perspective/remap channels, strict QWV_DETECTION_FOUND gate).  Non-eligible
  pages (vector text, annotations, multiple draws) refuse every scan entry
  point with pdf/scan_not_eligible and unchanged state/bytes; no flattening or
  silent fallback.  New test also checks refusals on the two-draw fixture.

## Unreleased — ALG3 scan codec/colour corpus

- DCTDecode (JPEG) 8-bit DeviceGray/DeviceRGB scan pages are covered end to
  end by new fixtures `scan-skew-dct-gray.pdf` / `scan-skew-dct-rgb.pdf` and
  CTests `quirewise_pdf_edit_scan_codec_color` (detect FOUND, cropped and
  expanded preview, apply, readback, undo baseline).  Rejection semantics are
  pinned with `scan-reject-*.pdf` fixtures: DeviceGray+/SMask, 16-bit and
  4-bit Gray, Indexed RGB, ICCBased RGB, DeviceCMYK, /Decode array,
  JPXDecode, CCITTFaxDecode and JBIG2Decode draws stay non-editable with
  concrete `unsupported_reason` tokens; eligibility reports
  `scan.draw_unsupported`; preview/preview_expanded/apply/apply_expanded
  return `pdf/scan_not_eligible` with zeroed outputs; history and written
  bytes are unchanged; image8 rejects all except the existing-SMask target
  (accepted as opaque replacement, undo restores).  Scan apply stays
  lossless; JPEG output requires an explicit image8 `allow_lossy` request.

## Unreleased — ALG3 RGB scan targets

- PDF scan deskew now accepts 8-bit DeviceRGB draws in addition to
  DeviceGray: `qw_pdf_edit_scan_detect()` feeds Vision an 8-bit luminance
  proxy `(77*R + 150*G + 29*B + 128) >> 8`; preview / preview_expanded rotate
  each RGB channel independently through ImgProc `qwimg_scan_rotate_u8`
  (bilinear, fill 255, CONTINUOUS) and return interleaved
  `width*height*3` samples (centre window equals the cropped preview);
  apply / apply_expanded commit one lossless
  `qw_pdf_edit_replace_draw_image8()` RGB replacement (journal event 13, R2
  centred wrapper for expanded dimensions) instead of the Gray event-11 path.
  Low-confidence/absent detections, unsupported colours and budget failures
  still leave the editor/history/output unchanged.  New fixture
  `tests/fixtures/edit/scan-skew-rgb.pdf` and `quirewise_pdf_edit_scan_rgb`
  test; existing scan-deskew/expanded tests adapted to the supported RGB
  target.  SMask, non-8-bit/Indexed/ICC/CMYK and codec scan targets remain
  open.

## Unreleased — ALG3 embedded-image image8 rewrite and DCT editing

- **DCTDecode (JPEG) editing**: 8-bit DeviceGray/DeviceRGB images with no
  /SMask, /Mask or /Decode and a filter chain of supported lossless wrappers
  followed by DCTDecode are editable.  `qw_pdf_edit_read_pixels()` decodes
  the payload through the standalone quirewise-jpeg package; malformed or
  shape-mismatched JPEG payloads fail with `pdf/edit_decode_failed`.
- **`qw_pdf_edit_replace_draw_image8()`** (optional PDF Edit surface):
  replaces one draw with opaque 8-bit DeviceGray or DeviceRGB samples.
  `QW_PDF_EDIT_IMAGE_ENCODING_LOSSLESS` writes the existing unfiltered
  representation; `QW_PDF_EDIT_IMAGE_ENCODING_JPEG` is explicitly lossy
  (rejected with `pdf/edit_lossy_not_allowed` unless `allow_lossy != 0`) and
  writes a baseline JFIF JPEG through `qwjpeg_encode_rgb8` with
  `/Filter /DCTDecode`.  The compose writer now keeps an explicit /Filter on
  in-memory streams so the encoded image stream round-trips.  One COW history
  revision and journal event 13 (payload `[components, encoding, samples]`)
  are recorded; undo/redo and project replay reproduce the replacement, and
  existing-SMask targets are accepted as opaque replacements.  Shared image
  references (other draws/pages) stay intact.  The export list adds
  `qw_pdf_edit_replace_draw_image8` (44 `qw_pdf_edit_*`, 186 `qw_pdf_*` with
  EDIT on).

## Unreleased — ALG3 PDF scan page-box reframe slice

- **`qw_pdf_edit_scan_reframe_expanded()`** (optional PDF Edit surface; also
  built with `QUIREWISE_PDF_BUILD_SCAN=OFF`): expands the effective
  `/MediaBox` and an explicit or inherited `/CropBox` so the complete placed
  rectangle of the single scan-eligible direct image draw fits the page
  frame.  The rectangle is the image unit square through the full CTM at the
  draw (R2 centred scale wrapper and user `q`/`Q`/`cm` state included);
  `/Rotate` and `/UserUnit` are unchanged and no page is flattened or
  re-encoded.  One COW page-dictionary revision and journal event 12
  (`page_index` u32, flags u32, MediaBox f64[4], CropBox f64[4] = 72 payload
  bytes) are committed only when a box grows; otherwise the call is a no-op
  (`scan.reframe_unchanged`).  Undo/redo refresh the effective page boxes, and
  project save/open replays event 12; older readers fail closed on the
  unknown event.  The shared export count grows by one (43 `qw_pdf_edit_*`,
  185 `qw_pdf_*` with EDIT on).
- **PDF P01 size split** (no API or behaviour change): `src/pdf_edit.c` is
  divided into core helpers, state/history, replacement/scan eligibility,
  CTM/draw rotation, delete/replace-all and project TUs behind the private
  `pdf_edit_internal.h`; `tests/pdf_edit_test.c` keeps the same checks and
  order across a shared support unit and extension/rotation TUs.  Every file
  is within 1500 lines and 96 KiB; public headers, export lists and the
  `quirewise_pdf_edit_test` result are unchanged.

## Unreleased — ALG3 embedded-image alpha/SMask slice

- **`qw_pdf_edit_replace_draw_rgba8_alpha()`** (optional PDF Edit surface):
  replaces one draw with an RGBA8 block accepting any alpha.  Opaque input
  behaves like `qw_pdf_edit_replace_draw_rgba8()` (DeviceRGB, no SMask).
  Non-opaque input writes an unfiltered 8-bit DeviceRGB image plus an
  unfiltered 8-bit DeviceGray `/SMask` holding the straight alpha bytes;
  same-dimension/same-length resource-name/COW page/resource/content rules
  as the opaque API; one history revision and project-journal event 10 are
  recorded so undo/redo/save/reopen replay preserve the soft mask.  The old
  opaque-only API and its `pdf/edit_alpha_not_opaque` rejection are
  unchanged.  Targets that already carry `/SMask` are accepted by this alpha
  API (the caller supplies the complete new RGB+alpha pixels); opaque input
  through the alpha API removes the SMask and records event 10, while the old
  APIs keep rejecting existing-SMask targets.  Colour-space preservation, DCT/JPX/CCITT/JBIG2,
  CTM/dimension changes and compression options are still open.
- **`qw_pdf_edit_replace_draw_gray8_alpha()`** (R1 Gray-preserving slice):
  writes an unfiltered 8-bit DeviceGray image and, when alpha is non-NULL and
  not all 255, an unfiltered DeviceGray `/SMask`; opaque input removes a
  target SMask.  Existing `/SMask` targets are accepted with caller-supplied
  gray+alpha; old opaque/gray APIs still reject them.  Journal event 11
  stores gray bytes with optional alpha bytes for undo/redo/project replay.
  Input sizes must equal width*height (gray and optional alpha).
- **Scan eligibility foundation (S0, read-only).**
  `qw_pdf_edit_scan_eligibility(edit, page_index, out, report)` runs the
  existing PDF page analysis and reports whether a page is a conservative
  scan candidate: IMAGE_ONLY page class, scan-candidate/real-image/
  page-covering-image flags, zero visible text bytes, no `/Annots`, exactly
  one direct image draw and that draw editable.  It returns a stable reason
  token (`scan.eligible` or a specific rejection), metrics and the eligible
  direct draw id; it never mutates the page, history or output bytes.
  This is only the eligibility/preview prerequisite for the later scan
  preview/confirm/apply work; no scan deskew apply or PDF SDK/CLI/Dart
  consumer is implemented yet.
- **ALG3 PDF scan deskew S0 (optional `QUIREWISE_PDF_BUILD_SCAN=ON`, requires
  `BUILD_EDIT` and ImgProc/Vision).**  New `qw_pdf_edit_scan_detect()`,
  `qw_pdf_edit_scan_preview()` / `scan_preview_destroy()` and
  `qw_pdf_edit_scan_apply()` operate on an eligible IMAGE_ONLY page with one
  editable 8-bit DeviceGray direct draw.  Detect runs Vision
  `qwv_estimate_skew` read-only and reports state/confidence/angles;
  preview rotates with ImgProc `qwimg_scan_rotate_u8` (bilinear, fill 255,
  clockwise correction) and center-crops back to the source pixel size,
  returning malloc-owned Gray pixels without mutating the PDF; apply commits
  one Gray replacement (`replace_draw_gray8_alpha`, alpha NULL, same
  dimensions, event 11 1x payload) with undo/redo/save/reopen replay.
  Low-confidence/absent detection, ineligible pages, RGB/color draws and
  budget/allocation failures leave the editor unchanged.  CTM/dimension
  expansion, RGB/colour/SMask scan, DCT/JPX/CCITT/JBIG2 scan targets and
  PDF SDK/CLI/Dart consumers are still open.  When scan support is not
  built, the API symbols remain exported and return
  `pdf/scan_not_built`.
- **ALG3 R2 resized Gray replacement.**  New
  `qw_pdf_edit_replace_draw_gray8_alpha_resized()` keeps the same Gray/SMask
  and event 11 rules as the same-size API but accepts different pixel
  dimensions.  When dimensions differ, the cloned content wraps only the
  selected `/Name Do` as `q sx 0 0 sy tx ty cm /name Do Q`, where
  `sx = new_width/old_width`, `sy = new_height/old_height` and
  `tx = (1-sx)/2`, `ty = (1-sy)/2`; the new pixels therefore keep the
  original page-space pixel scale and stay centred on the original placement.
  MediaBox/CropBox/Rotate/UserUnit, other draws and pages are unchanged; no
  page is flattened.  Stable draw-slot offsets migrate across the inserted
  wrapper.  Event 11 stores the new width/height and payload; project replay
  calls the resized path, while older same-size-only readers fail closed on
  replay.  The same-size API still rejects different dimensions with
`pdf/edit_size_mismatch`.  The original scan S0 detect/preview/apply API
keeps its accepted same-size center-crop behavior; richer RGB/colour/codec
scan targets remain open.
- **ALG3 expanded-canvas scan variants.**  New
  `qw_pdf_edit_scan_preview_expanded()` and
  `qw_pdf_edit_scan_apply_expanded()` keep the full rotated Gray8 canvas
  instead of center-cropping to the source dimensions.  Preview returns
  `rotated_width x rotated_height` pixels with zero crop and reason
  `scan.preview_expanded_ready`; apply commits through the R2 resized Gray
  replacement and its centered scale wrapper, so page-space pixel scale and
  placement centre are preserved.  `/MediaBox`, `/CropBox`, `/Rotate` and
  `/UserUnit` are unchanged, so rendering still clips to the page frame when
  the expanded placement is larger (page-box expansion is a separate
  contract); mixed pages remain rejected and are never flattened.  Event 11
  stores the expanded dimensions and replays through the resized path; older
  same-size-only readers fail closed.  The original cropped preview/apply
  APIs are unchanged.

## 0.19.0

The default build keeps the existing public ABI. Paged projects are opt-in.
This version adopts Apache-2.0. Earlier MIT terms are in LICENSES/MIT.txt.

- **On-demand paged PDF projects (`Quirewise::PdfPaged`, optional).** New public
  header `include/quirewise/pdf/pdf_paged.h`, enabled by
  `QUIREWISE_PDF_BUILD_PAGED=ON` (default OFF). Builds and opens QWP 1.0
  packages with a CRC-protected index, independently checksummed pages and
  typed resources, bounded page/resource caches, copy-on-write page edits and
  deterministic save. Pages can carry encoded images/resources and optional
  captured page rasters; whole-page fallback is explicit for unsupported
  pages. Shared builds export the eighteen `qw_pdf_paged_*` symbols and
  install the `Quirewise::PdfPaged` package; the optional paged ABI is 3.
- **Flow writer pagination and typography.** Paragraphs wrap and split across
  pages at line boundaries; table rows split with wrapped cells, continuation
  pages repeat header rows, headings stay with following content, and long
  heading chains/short pages are handled. Adds footnote and caption blocks,
  quote rules spanning pages, list-marker indentation, code-block tab/CR
  handling, wrapped figure alt text and table cell text, and hard line breaks.
  Flow headings emit nested PDF outlines, including UTF-16BE bookmark titles.
- **Unicode and layout options (default OFF).** Opt-in UAX #14 line breaking
  for Flow text and table/figure alt text (`QUIREWISE_PDF_USE_UAX14_LINE_BREAK`,
  needs Layout+Unicode), opt-in Unicode NFC normalization for the Flow writer
  (`QUIREWISE_PDF_USE_UNICODE_NORMALIZATION`), ASCII bidi bracket-pair
  handling, and optional standalone Geometry/Unicode/Shaping/Font/Layout
  adapters for extraction, shaping and text placement. Defaults and existing
  output paths are unchanged.
- **Composition and images.** Composing all pages preserves first-source
  outlines/named destinations, remaps nested outlines and keeps inline
  catalog `/Dests`. The image writer adds uncompressed 24-bit BMP, paletted
  BMP, RLE4/RLE8 BMP and 32-bit BI_BITFIELDS alpha/top-down BMP embedding,
  TIFF predictor 2, packed TIFF predictor samples, 16-bit TIFF predictors,
  PNG predictor filters/16-bit samples and raw-Flate predictor extraction,
  with width overflow guards. ASCII85 group/tail validation and CMap decoded
  code-length bounds now fail closed.
- **Shared exports and robustness.** The default shared map now also exports
  the public `quirewise_pdf_provider` and `quirewise_pdf_register` entry
  points. Embedded-font scratch files use exclusive `mkstemp`/Win32 creation;
  allocation-wrapper and shared-build test classification were hardened.
- **Project saves.** A read-only nibble table accelerates edit-project CRC
  computation while preserving the polynomial and stored bytes.
- **Builds and compatibility.** MSVC builds use C11 atomics and UTF-8.
  Shared libraries link the Windows export list. A single installation now
  includes embedded dependencies.
- **Writer fixes.** Unordered Markdown and DOCX lists keep their bullet
  markers. The BMP writer supports top-down BI_BITFIELDS inputs.
- **ALG3 rotation (optional edit model).** Adds
  `qw_pdf_edit_page_rotate()` to the `Quirewise::PdfEdit` surface. It rotates
  one page clockwise by a multiple of 90 degrees through copy-on-write page
  dictionary `/Rotate` (preserving inherited rotation semantics, page boxes,
  `/UserUnit`, content and image streams), with undo/redo and project
  save/reopen replay; no page rasterization or image re-encoding. Adds
  `qw_pdf_edit_rotate_draw()` to rotate one drawn image instance clockwise
  about its placed center by wrapping that `/Name Do` in a cloned content
  stream (`q <matrix> cm ... Q`), including mirrored placement CTMs, while
  preserving the image stream, resources, sharing, draw ids and undo/redo.
  Default builds and installed headers/ABI without
  `QUIREWISE_PDF_BUILD_EDIT=ON` are unchanged.

## Earlier versions

- **0.18.0** - previous library version paired with PDF SDK 0.65.0 /
  `native-v0.2.7` (commit `3ccee3b`). No standalone CHANGELOG was maintained
  before 0.19.0; see the SDK 0.65.0 changelog and repository history.
