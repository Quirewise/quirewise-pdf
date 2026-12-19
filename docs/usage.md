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
