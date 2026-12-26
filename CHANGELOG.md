# Changelog

All notable changes to the Quirewise PDF library are recorded here. The
library version is independent of the PDF SDK product version.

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

## Earlier versions

- **0.18.0** - previous library version paired with PDF SDK 0.65.0 /
  `native-v0.2.7` (commit `3ccee3b`). No standalone CHANGELOG was maintained
  before 0.19.0; see the SDK 0.65.0 changelog and repository history.
