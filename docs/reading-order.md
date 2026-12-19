# Logical reading order (public contract)

`include/quirewise/pdf/pdf_reading_order.h` adds a logical reading-order view
on top of the layout snapshot (`pdf_layout.h`) and the page analysis
(`pdf_page_analysis.h`). It is an additive contract: the layout model
(1.0.0/ABI 1), the PDF model (2.0.0/ABI 2), semantic extraction, page analysis
and the legacy `qw_pdf_extract_text*` entry points are unchanged.

| Item | Value |
|---|---|
| Model version | `1.0.0` (`qw_pdf_reading_order_model_version_string()`) |
| ABI version | `1` (`qw_pdf_reading_order_abi_version()`) |
| Entry points | `qw_pdf_build_reading_order()`, `qw_pdf_reading_order_build()`, `qw_pdf_reading_order_text()`, record accessors |
| Ownership | order owns its records and text, borrows the layout/analysis during the call; release with `qw_pdf_reading_order_destroy()` |
| Failure | atomic (`*out_order == NULL`), stable `pdf/reading/*` error tokens; empty pages succeed with zero records and empty text |

## What it answers

For one page the order provides:

- **Order**: lines, blocks and paragraphs in the sequence a reader traverses
  the page (left column before right column, title/author/abstract before the
  columns, right-to-left vertical columns, RTL runs in logical order, table
  rows top to bottom with cells left to right).
- **Boundaries**: blocks (`PARAGRAPH`, `HEADING`, `TITLE`, `AUTHOR`,
  `ABSTRACT`, `LIST_ITEM`, `CAPTION`, `TABLE`, `FORMULA`, `FOOTNOTE`,
  `REFERENCE`, `HEADER`, `FOOTER`, `ARTIFACT`, `UNKNOWN`) and paragraphs,
  including table rows (one paragraph per row) and multi-line body paragraphs.
- **Copyable text**: full, body-only, paragraph-broken and body-only +
  paragraph-broken UTF-8 streams, plus text on every line, paragraph and
  block, and copyable formula text.

The content-stream (paint) order, cluster geometry and source bytes are never
rewritten. `qw_pdf_reading_order_cluster()` and
`qw_pdf_reading_order_original_index()` expose the reading-order permutation
and its inverse; every layout cluster appears exactly once.

## Priority of sources

1. **Structure tree, MCIDs and `/ActualText`.** When the page analysis reports
   a valid, tagged structure tree without conflicts and its elements map to the
   text clusters, the structure-tree order (element depth-first order, then the
   `/K` order of MCIDs inside an element) is used. Structure tags refine block
   kinds (`/Title`, `/H1`–`/H6`, `/P`, `/L`, `/LI`, `/Table`, `/Caption`,
   `/Note`, `/Reference`, `/Abstract`, `/Author`, `/Formula`, ...). An explicit
   tag overrides a geometric role guess (an all-caps `/P` paragraph stays a
   paragraph). `/ActualText` is emitted once per span at the span's first
   cluster in reading order.
2. **Conflicts and untagged pages.** A structure conflict (duplicate or missing
   MCIDs, parent mismatch, invalid structure, ...) is never trusted as a
   reading order. The page falls back to geometric inference and keeps
   `STRUCTURE_CONFLICT`, `GEOMETRY_FALLBACK`, `ORDER_UNCERTAIN` and a reduced
   confidence. Untagged pages are inferred geometrically and marked `UNTAGGED`.
3. **Geometric inference.**
   - Horizontal text is grouped into lines on parallel baselines; a gutter is
     accepted only when narrow lines sit on both sides and only spanning lines
     cross it. Spanning elements (wide headings, figures, captions, centered
     author lines) divide the page into horizontal bands read top to bottom;
     inside a band columns are read left to right (right to left when RTL
     dominates). A line centered inside a gutter is treated as centered page
     matter, not as a column fragment.
   - Vertical writing is read in columns right to left and top to bottom inside
     a column; mixed pages order items top to bottom with horizontal items
     before vertical columns at the same top edge.
   - Tables are detected from aligned multi-cell rows; rows are read top to
     bottom and cells left to right even when the producer painted column by
     column.
   - Header/footer candidates live in the top/bottom page band, are separated
     from the body and are smaller or page-number-like; footnotes are small
     lines near the bottom of the body or a column with a footnote marker.
     Reading order is: header, body, footnotes, footer, marked artifacts.
   - Paragraph breaks come from blank-line gaps, first-line indents, short
     previous lines, size/role changes and structure boundaries.
   - A paragraph that ends a page without terminal punctuation and has a
     visible continuation mark (a hyphen/dash or a multi-line body ending in a
     plain word or comma) is flagged `CONTINUES_NEXT_PAGE` and sets
     `PAGE_CONTINUATION`; a following page whose first body paragraph starts
     lowercase or with a continuation mark is flagged `CONTINUES_PREVIOUS_PAGE`
     and also sets `PAGE_CONTINUATION`. A one-line block ending in a plain word
     is not treated as a continuation on its own.
   - When the column information is ambiguous (for example a narrow left block and
     a long line crossing the candidate gutter), the original content-stream
     (paint) order is preserved, no reordering is claimed, and the page keeps
     `AMBIGUOUS_COLUMNS`, `ORDER_UNCERTAIN` and `confidence = MEDIUM` instead
     of inventing a column order. Pages without a usable structure tree or
     columns fall back to top-to-bottom order with paint order as the last
     tie-break (`order_source = GEOMETRY`).

`order_source` reports the deciding source: `PAINT`, `GEOMETRY`, `STRUCTURE`
or `STRUCTURE | GEOMETRY`; `confidence` is `LOW`/`MEDIUM`/`HIGH`.

## Formulas and scripts

Formula detection uses math font names (Computer Modern/AMS/STIX/Latin
Modern-style), unmapped glyphs, centering and isolation. A display formula is
its own `FORMULA` block; an inline formula is a formula span inside a text
line.

- Formula clusters keep their original layout order and geometry.
- If a formula has reliable text (mapped Unicode or `/ActualText`), that text
  is exposed and copyable exactly once.
- If it has no reliable mapping, the formula span is `GEOMETRY_ONLY` and
  `UNMAPPED`, is not copyable, and contributes no characters and no line break
  to the text streams (its geometry, cluster ids and span remain available).
- No LaTeX or other text is ever synthesised from glyph shapes.
- Superscript and subscript clusters remain part of their line's text in
  logical order; no synthetic operators are inserted.

## Copy text formats

`qw_pdf_reading_order_text(order, flags, &text, &bytes)` accepts:

- `QW_PDF_READING_ORDER_TEXT_BODY_ONLY`: drop `HEADER`, `FOOTER` and `ARTIFACT`
  blocks from the text (they stay in the order and remain selectable).
- `QW_PDF_READING_ORDER_TEXT_PARAGRAPH_BREAKS`: separate paragraphs with a
  blank line (an extra U+000A).
- `QW_PDF_READING_ORDER_TEXT_KNOWN`: both bits set.

Formatting: a line's text joins its clusters' effective UTF-8 text without
synthetic spaces; a paragraph joins its lines with U+000A; a block joins its
lines with U+000A; the page joins its (copyable) lines with U+000A.
Geometry-only formula lines are omitted. Unmapped glyphs contribute no
characters. `/ActualText` is emitted once per span. Text is always
NUL-terminated (the byte count excludes the NUL) and is empty (not `NULL`) for
an empty page.

Accessor rules: `qw_pdf_reading_order_layout()` returns the borrowed layout
snapshot, `qw_pdf_reading_order_analysis()` the borrowed page analysis (when
built with one), and record accessors return borrowed pointers valid until
destroy. `qw_pdf_reading_order_original_index(order, cluster_id)` returns the
cluster's original layout logical index; out-of-range ids return
`QW_PDF_LAYOUT_NO_INDEX`.

## Using it from the view layer

`view/include/quirewise/pdf_view/pdf_view_semantic.h` adds the snapshot flag
`QW_PDF_VIEW_TEXT_SNAPSHOT_FLAG_READING_ORDER`. With that flag the view text
snapshot builds the page reading order and rebuilds its line view, logical
source text, normalized text, hit-test caret mapping, selection, copy and
search in reading order. The line view then has one line per reading-order line
(table cells and columns are separate lines), and
`qw_pdf_view_text_reading_order_mode()` / `qw_pdf_view_text_reading_order_flags()`
report the mode and the page flags. The default snapshot (flag 0, or
`QW_PDF_TEXT_SKIP_GLYPH_IMAGES` only) keeps visual-line order unchanged.

## Notes and limits

- Structure support is a practical subset of tagged PDF: role maps, object
  references to non-text structure elements and cross-page parent trees are
  only partially covered; unknown tags leave the geometric kind.
- Column/band inference is geometric with explicit uncertainty; an
  ambiguous page deliberately keeps paint order instead of guessing.
- Formula detection is heuristic; an unmapped formula is never given guessed
  text.
- Coordinates are page user space in points, y up, before `/Rotate`, `/CropBox`
  and `/UserUnit` (same convention as the layout snapshot).
- Deterministic output: repeated builds of the same page produce identical
  records and text.
