# quirewise-pdf usage

Read PDF documents into the v0.4 Document IR.

## 1. Register and read

```c
#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf.h"

QwError error;
QwReport *report = qw_report_create();
quirewise_pdf_register(&error);

QwSource source;
qw_source_file("in.pdf", &source, &error);

QwReadOptions options;
qw_read_options_init(&options);
options.format_hint = "pdf";      /* magic "%PDF-" is detected anyway */
options.repair_level = QW_REPAIR_R1;

QwDocument *document = NULL;
int status = qw_read(&source, &options, &document, report);
qw_source_close(&source);
```

`qw_read` stores the page range (`has_page_range`, `page_first`, `page_last` are
zero-based), the password (`password`, currently rejected) and the limits
(`max_bytes`, `max_pages`, `max_blocks`).

Read documents expose:

- `qw_document_fixed` – pages with `width`, `height`, `rotation` (normalised to
  0), blocks with `bbox`, text runs (`text`, `bbox`, `font_name`, `font_size`,
  `color`) and image placeholders (`image.href`, `pixel_width`,
  `pixel_height`);
- `qw_document_metadata` – the `/Info` strings;
- `qw_document_provenance` – reader `pdf`, version `1`, confidence `0.80`;
- the Fixed view by default; a Flow view is emitted when
  `QwReadOptions.view_hints` contains `QW_VIEW_FLOW` (the CLI sets
  `FIXED|FLOW`; `0` means the provider default, which is Fixed-only for PDF).
  See README "Read views: Fixed and Flow".

## 2. Convert to a Flow target

```c
QwConvertOptions convert;
qw_convert_options_init(&convert);
convert.format_hint = "pdf";

QwSink sink;
qw_sink_file("out.txt", 0, &sink, &error);
status = qw_convert(&source, "txt", &convert, &sink, report);
qw_sink_close(&sink);
```

The core projects the Fixed view through the layout engine (line clustering,
paragraph merging, column-aware reading order) and reports
`layout/structural: fixed layout is reflowed into a flow document`.

## 3. Repair

```c
options.repair_level = QW_REPAIR_R1;   /* rebuild xref by scanning objects */
options.repair_level = QW_REPAIR_R2;   /* also salvage pages/text after R1 */
```

Recovered defects appear in the report:

- warning `pdf/xref_rebuilt` with the number of scanned objects;
- repair action `pdf/rebuild_xref` (R1, structure, confidence `0.9`);
- page/text salvage only keeps what parsed; nothing is invented.

Without repair, a damaged xref fails with `pdf/xref` (FORMAT, exit code 4) and a
remediation hint to retry with R1.

## 4. Limitations

- encrypted PDFs: `pdf/encrypted`, SECURITY (exit 9), no password support yet;
- unsupported image filters are placeholders; text is still extracted;
- text boxes use font widths when present, otherwise 0.5 em per glyph, so
  reading order is approximate for exotic fonts (confidence `0.80`);
- pages are normalised to rotation 0; rotation 90/270 swaps the page size;
- the writer is documented in README; see README "Known limitations" for
  remaining fidelity limits.

## 5. Errors

| Code | Category | Meaning |
|---|---|---|
| `pdf/header` | FORMAT | input does not start with `%PDF-` |
| `pdf/xref` | FORMAT | xref missing/damaged and repair is off |
| `pdf/root` | FORMAT | document catalog not found |
| `pdf/no_pages` | FORMAT | page tree yielded no pages |
| `pdf/encrypted` | SECURITY | encryption dictionary present |
| `pdf/page_budget` | RESOURCE | `max_pages` exceeded |
| `pdf/filter` | UNSUPPORTED | unknown stream filter |
| `pdf/no_tounicode` | warning | composite font without a usable CMap (U+FFFD) |
| `pdf/content_filter` | warning | content stream skipped (unsupported filter) |

## 6. Flow writer paragraph layout (optional Layout library)

When the library is configured with `QUIREWISE_PDF_USE_LAYOUT=ON`, the flow
writer's paragraph loop (`qw_pdfw_paragraph`, shared by headings, paragraphs,
quotes and list body text) composes its measured word items with
`qwl_layout_paragraph` from the standalone Layout library. Word widths are
still measured by the writer's embedded-font metrics; every inter-word space
becomes a `QWL_WRAP_SPACE` item; soft/hard line breaks, line y and paragraph
height come from the composer, while text operations are emitted with the
same coordinates and order as the default (Layout-off) loop.

For a composed paragraph with no hard-break-only blank lines, page
boundaries now come from `qwl_paginate_lines_from`: the first page gets the
whole lines that still fit above the bottom margin, later pages use
`PAGE_HEIGHT - 2*MARGIN`, and each slice start calls the writer's new-page
path. Paragraphs containing blank lines keep the historical per-line rule,
because those lines never trigger a page break in the writer. A Layout-on
before/after run over the 27-document harness produced byte-identical PDFs
for every file, including the long/overflow paragraphs that cross pages.

The optional path is output-preserving: the `para_layout_diff` harness writes
the same twenty-seven flow documents through a Layout-off and a Layout-on build and
compares sha256 (simple mixed-style paragraph, explicit double/leading/
trailing spaces and hard breaks in paragraphs/quotes/code, list items, long
paragraphs, an overflow paragraph spanning three pages, a table with a cell
that wraps, a code block with a long space-less line that wraps, a 61-row
table with a repeated header on page two, a level-6 heading whose first
body line must stay with it, a heading kept with the table row after it, two
consecutive headings kept with their body, a long heading that wraps to two
lines, a single table row about 84 wrapped lines tall split across two pages
with a repeated header, a 10-line row split 4 lines here / 6 lines on the
next page, a 10-line row moved whole by the two-line orphan guard, a table
cell with a hard break after its first word, a table cell with a blank
hard-break line, a paragraph/heading/code document using CRLF and lone-CR
line endings, ordered-list markers from "1." to "1000." plus a bullet,
a code block with tabs, a lone-CR line and a CRLF line, a three-line quote
whose rule spans all three lines, a 60-line quote spanning two pages with a
rule segment on each page, an unsupported-image placeholder whose 12-word alt
text wraps to four lines, a placeholder whose 40-word alt text wraps to
fourteen lines and grows the box, a placeholder alt text with LF/CRLF/lone-CR
hard breaks, a code block whose tab stops count UTF-8 scalars, PDF/A-2b). Both
paths move a paragraph line to a new page when its first word would cross
the bottom margin (previously only the paragraph's starting y was compared,
so a long paragraph ran below the margin); blank hard-break lines never
trigger a page. In paragraph, heading, quote and list body text (both the
Layout-on measured-item path and the Layout-off loop), in the heading line
estimate and in table cell text, a `\r\n` pair is one hard line break and a
lone `\r` is a hard line break just like `\n`; the `\r` is never measured or
drawn. Code lines end at `\n`, `\r\n` or a lone `\r` (the `\r` of a CRLF pair
is not drawn). Within a code line each tab expands to spaces up to the next
4-column stop, with columns counted in **UTF-8 scalar values** from the line
start: an ASCII byte or a multi-byte lead byte takes one column, continuation
bytes take none (wide CJK scalars still count as one column, not two).
Expansion happens before width measuring/wrapping, so a tabbed line wraps on
its expanded text. Table cells whose text is wider than the column (column width
minus the 8 pt padding) are word-wrapped with the embedded-font metrics into
lines `line height` apart; a cell that fits stays a single text operation.
A `\n` in the cell text is a hard break between wrapped lines: the row height
counts those lines, a blank hard-break line counts as a line, and a trailing
`\n` at the very end of the text is only a line terminator (no empty line).
Cell text containing `\n` is always drawn word by word on its lines, never as
one text operation.
A cell's text is `cell->text` when non-NULL; otherwise the texts of **all**
runs are concatenated in order (a run with NULL text contributes nothing),
so a multi-run cell no longer shows only its first run; a `\n` inside any run
still forces a hard break in the joined text. The joined string is allocated
in the writer arena for each measuring/drawing pass (if that allocation
fails, only the first run's text is used). The whole cell is drawn with one
style: bold for header cells OR the first run's style flags; styling changes
between runs (or mixed run styles) are not rendered and the cell's horizontal
extent/line count comes from the joined text measured with the first run's
flags.
A table whose `has_header` flag is set repeats its first row (text and grid
lines, using the same wrapped row height) at the top of every continuation
page when a row would otherwise cross the bottom margin; a table without the
flag, or one that fits on its page, draws its first row only once. A row
that does not fit the remaining page space is split between its wrapped
text lines whenever at least two of its lines fit below the current position
and at least two lines remain for the next page(s); a row that would leave
fewer than two lines here or fewer than two for the next page moves whole to
the next page instead. A row taller than a fresh page is always split. Each
slice draws the row's grid box for its own height, and every new page
opened while a data row is being placed repeats the header row
(`has_header`) above the slice, including pages that continue a split row.
Rows placed whole at the top of their page are unchanged.
Before a heading is drawn the writer measures the whole consecutive heading
chain plus the first line of what follows: each heading contributes its top
offset, its estimated wrapped-line count times the `1.35*size_pt` leading,
and `0.6*size_pt` gap. The estimate wraps the heading words greedily using
bold word widths and one nominal `0.278*size_pt` space between words (runs
of spaces collapse to one gap, `\n` is a hard break, mixed-run kerning is
not modelled). A paragraph, quote or list body contributes one 11 pt line, a
code block one 11.25 pt line, a table its measured first-row height, a page
break nothing, and a figure/rule or the end of the section one 11 pt body
line. If that total would cross the bottom margin the first heading starts a
new page, so headings are not left alone at the bottom while their first
body line, table row, next heading or second wrapped heading line moves on
(the old check reserved only `2*size_pt`; a heading whose real line breaks
differ from the estimate, or a figure that needs more than one body line,
can still be separated).
A quote paragraph (`QW_BLOCK_QUOTE`: text indented to x=96, right edge 511)
gets a 1.5 pt, 70% grey rule at x=72 drawn **after** the paragraph (so it no
longer has the fixed 12 pt stub from the first line only): on one page it
runs from the quote's first baseline y down to the end of its last line
(`lines * 14.85` pt tall for a quote starting the section); when the quote
breaks across pages each page gets its own segment — the start page from the
first baseline to the bottom margin (y=770), middle pages from the top
margin (y=72) to the bottom margin, and the last page from the top margin to
the last line's end. A segment with no height is not drawn. The rule never
overlaps the quote text (x=72..72.75 vs text at x>=96) and is emitted into
each page's content stream directly.
An unsupported image draws a placeholder box at x=72 (`120 x 120` pt by
default, 0.8 pt 60% grey stroke) and its alt text is
drawn **word-wrapped** at 10 pt inside the box's padded text area
x=80..184 (8 pt padding on each side). The text is `alt` when it is non-NULL
and non-empty, otherwise `href` when that is non-NULL and non-empty, otherwise
the literal `"image"`: words are split on ASCII spaces and tabs,
`\n`, `\r\n` or a lone `\r` (each terminator sequence is a hard line break;
a terminator at the very end of the text adds no empty line; runs of spaces
and tabs collapse and leading ones are skipped; a tab is only a separator and
is never drawn or expanded to a tab stop), measured with `qw_pdfw_measure`,
and a nominal space is `10*0.278` pt; a word
that does not fit continues on the next line 12 pt lower (first baseline at
box top + 18 pt). A single word wider than the text area stays whole and may
overflow the box. If the wrapped text needs more than the default height the
box grows to `18 + lines*12 + 6` pt where `lines` counts wrapped and hard-broken
lines (so eight or fewer lines keep 120 pt;
ten lines give 144 pt); the page break is decided after that growth and the
following block starts after `height + 8` pt. Each word is a separate text
operation now (previously the whole alt text was one operation that did not
wrap). Embedded images are unaffected.
Captions are now drawn as well: a figure's `block->figure.caption`, when
non-NULL and non-empty, follows the figure or placeholder as an italic 9.5 pt
paragraph word-wrapped by the normal paragraph engine from x=84.00 (margin
+12) to x=511.28 (right margin −12). A standalone `QW_BLOCK_CAPTION` block
draws its `runs` the same way (the figure-caption string takes precedence
when both are present, which is the only case for figures). After the caption
`y` advances by its height plus 4 pt, so the following block starts below it.
Captions are left-aligned at the 12 pt indent (not centered), carry no
automatic "Figure N" numbering or list-of-figures entry, and an absent/empty
figure caption or a caption block with no runs draws nothing.
A `QW_BLOCK_FOOTNOTE` block is drawn as a small 8.5 pt regular paragraph from
x=84.00 to x=511.28 with the normal paragraph word-wrap/hard-break logic,
**inline in block order** rather than at a page bottom; no footnote number,
marker or superscript link is added, and no page-backreference is produced.
After the paragraph y advances by 2 pt. A footnote block with no runs draws
nothing and leaves y unchanged.
Code-block source lines wider than the code area (x=84..511 pt) continue on
the following line split between UTF-8 scalars only (never inside one);
short lines are unchanged. A list item draws its marker at the item's left
edge (indented 18 pt per level beyond the first) and starts its body at
`left + max(16 pt, measured marker width + 6 pt)`: bullets and one-digit
ordered markers keep the historical 16 pt indent, while wide markers such as
"10." or "1000." push the body right instead of overlapping it. List marker
text, table cell layout decisions and code-block page/line rules are still
writer-owned. A non-NULL, non-empty `block->list.marker` is drawn **verbatim**
in place of the synthesized marker (any length; its glyphs are collected for
the subset like text), measured the same way so wide custom markers also
push the body right; a NULL or empty marker keeps the synthesized "•" /
"<ordinal>." form. For unordered lists the single-character Markdown/DOCX
syntax marker "-" is treated as the ordinary bullet token and still produces
the synthesized "•"; use another marker for a literal hyphen.

## 7. Optional Unicode NFC normalization of generated output

`QUIREWISE_PDF_USE_UNICODE_NORMALIZATION=ON` (default `OFF`) makes every
generated PDF flow write canonical-equivalent text in Unicode NFC through the
standalone `Quirewise::Unicode` package. It applies to generated prose runs in
headings, paragraphs, lists, quotes, captions and footnotes, to table cell
plain text and cell runs, to a figure's alternative text and caption, and to
the `/Info` and XMP `title`, `author` and `subject` metadata fields. Widths,
wrapping, glyph collection and emitted PDF text all observe the same
normalized strings, so a decomposed input and its precomposed equivalent
produce identical Flow output.

Code blocks are not normalized: their bytes and spacing are preserved.
Generated links, list markers, table topology, images and the raw/Fixed
byte-exact pass-through path are also unchanged. A string with invalid UTF-8
or a per-string allocation failure keeps its original bytes, matching the
historical lenient writer fallback. This option adds no public C symbols and
does not change the default build's output.

```sh
cmake -S libraries/quirewise-pdf -B build-pdf-nfc \
  -DQUIREWISE_PDF_USE_UNICODE_NORMALIZATION=ON \
  -DQUIREWISE_UNICODE_SOURCE_DIR=libraries/quirewise-unicode
cmake --build build-pdf-nfc --parallel
ctest --test-dir build-pdf-nfc --output-on-failure
```

An installed package built with this option declares
`find_dependency(QuirewiseUnicode CONFIG)` in `QuirewisePdfConfig.cmake`.

## 8. Optional UAX #14 break opportunities in Flow paragraphs

`QUIREWISE_PDF_USE_UAX14_LINE_BREAK=ON` (default `OFF`) requires both
`QUIREWISE_PDF_USE_LAYOUT=ON` and `QUIREWISE_PDF_USE_UNICODE=ON` (a configure
otherwise fails). For each space-free text run handled by the Flow paragraph
loop (headings, paragraphs, quotes, list bodies, captions and footnotes), the writer decodes the
run as UTF-8, asks `Quirewise::Unicode` for
`qwu_line_break_offsets` (default Unicode 18.0.0 UAX #14 LB1-LB31), measures
each piece with the existing font metrics, and emits the first piece as
`QWL_WRAP_WORD` followed by `QWL_WRAP_CONTINUATION` items to
`Quirewise::Layout`. Continuation items have no inter-word space gap but are
valid break positions, so greedy wrapping can break after a hyphen or between
CJK ideographs; a piece that still exceeds the full line stays whole and
starts at the left margin, as before. Existing explicit SPACE items and
HARD_BREAK markers keep their historical meaning.

The option applies to `qw_pdfw_paragraph_layout` (paragraph loop; its
allocation failure remains the writer's OOM error), the plain table-cell
wrap function `qw_pdfw_cell_text` (overflow path; a cell whose whole text
fits keeps its original one-operation drawing) and the unsupported-image
placeholder alt-text wrap in `qw_pdfw_figure`. The table-cell and figure-alt
splitters fall back to the legacy whole word on allocation failure; code
blocks keep their own path. Caption text is already drawn through the
paragraph loop, so it receives the same opportunities automatically.
Invalid UTF-8 runs (and a non-usable offset result) fall back to one legacy
word item; allocation failure returns the writer's existing out-of-memory
status. Pure ASCII alphanumeric runs take the same one-word path directly:
the default UAX #14 rules (LB23/LB25/LB28) allow no internal break in an
ASCII letter/digit run. Up to 64 scalars/offsets are kept on the function's
stack; only longer runs allocate temporary arrays, which are freed before
returning. No public PDF symbols or default output change. The installed package config
already declares `QuirewiseUnicode` and `QuirewiseLayout` because those
options are prerequisites.

```sh
cmake -S libraries/quirewise-pdf -B build-pdf-uax14 \
  -DQUIREWISE_PDF_USE_LAYOUT=ON -DQUIREWISE_LAYOUT_SOURCE_DIR=libraries/quirewise-layout \
  -DQUIREWISE_PDF_USE_UNICODE=ON -DQUIREWISE_UNICODE_SOURCE_DIR=libraries/quirewise-unicode \
  -DQUIREWISE_PDF_USE_UAX14_LINE_BREAK=ON
cmake --build build-pdf-uax14 --parallel
ctest --test-dir build-pdf-uax14 --output-on-failure
```

## 9. Two-column Flow output

Build with `QUIREWISE_PDF_USE_LAYOUT=ON` and select the two-column profile
when writing a document with a Flow view.

```c
QwWriteOptions options;
qw_write_options_init(&options);
options.view = QW_VIEW_FLOW;
options.profile = "pdf/flow-2col";
int status = qw_write(document, "pdf", &options, &sink, report);
```

The profile writes A4 pages with 72 pt margins, two 216.5 pt columns and
an 18 pt gutter. Adjacent body paragraphs in each section flow down the
left column, down the right column, then onto the next page. The writer
uses 11 pt body text, 14.85 pt leading and a blank row between paragraphs.
At a column or page break it tries to keep two lines of the split paragraph
on each side. Explicit blank lines count as rows. Paragraphs with no
measured items occupy no rows.

Headings, tables, figures, lists, quotes, footnotes and other blocks span
the full text area. They start below the deepest occupied row of the
preceding columns. A heading before body text reserves two body lines
when possible. Tables keep their existing repeated-header and split-row
rules. The next paragraph group starts below the full-width block and
regains the full text height on subsequent pages.

If an indivisible word exceeds one column, the entire adjacent group of
body paragraphs uses the regular full-width writer. A supplied report
receives `pdf/column_overflow`. The regular writer allows a word wider than
the full text area to overflow. Enable the optional Unicode line breaks
above to offer additional break positions.

The profile always regenerates from Flow, including when the view selector
is automatic. A build without Layout, a document without Flow or an explicit
non-Flow selection returns `QW_STATUS_ERR_UNSUPPORTED`. The profile cannot
be combined with PDF/A. Omit the profile to keep the standard single-column
and passthrough behavior.
