# Unified glyph layout model (K1)

`include/quirewise/pdf/pdf_layout.h` is the public contract for positioned PDF
text. It was introduced with PDF model 2.0.0 / ABI 2 and layout model 1.0.0 /
ABI 1, and replaces the legacy run-based text extraction model in
`pdf_model.h`.

Scope split:

| Module | Owner | Responsibility |
|---|---|---|
| `src/pdf_layout*.c` | Layout model | Snapshot storage, builder lifetime, structural validation, ownership, versions/ABI. No parsing, encoding, font selection, advance or reading-order algorithms. |
| Source bytes, codes, CID/GID/Unicode, mapping source/confidence | Text and font reader | Reads content streams and encodings/CMaps; emits sources and glyph codes; adds mapping fields only through the layout model. |
| Font identity, embedding/source policy | Font identity and selection | Fills `QwPdfLayoutFont`; requests extra policy fields through the layout model. |
| Matrix, origin, advance, baseline, selection quad, ink | Layout producers (horizontal, vertical and complex layout; view text layer for interaction) | Fills glyph/cluster geometry; one shared advance calculation. |
| Semantic extraction, visibility, reading order | Semantic extraction, page analysis and reading order | Separate entry points; fill visibility/order fields; never fabricate glyph images. |
| View text snapshot, selection, search, quads | View text layer | Consumes the immutable snapshot; owns hit-testing/copy rules. |
| Display list, coverage, diagnostics | Display list | Reads K1 geometry for drawing; owns K5. |

## Coordinates, units, geometry

- All geometry is page user space in PDF points (1/72 in before `/UserUnit`),
  after the content-stream CTM and Form/pattern/annotation local matrices,
  before `/Rotate`, `/CropBox` and `/UserUnit`. Page `/Rotate` and box values
  are reported in `QwPdfLayoutPageInfo` and are not baked into glyph geometry.
- `QwPdfLayoutMatrix` uses the PDF six-value form (`x' = a*x + c*y + e`,
  `y' = b*x + d*y + f`) and maps **em-normalised glyph space** (1.0 = one em,
  origin (0,0), y up) to page user space. It is the text rendering matrix
  `CTM o Tm o scale(font_size)` (with horizontal scaling/vertical metrics
  folded in by the horizontal and vertical layout producers).
- `origin` is the baseline start; `baseline` is a unit vector; `advance` is
  the pen displacement to the next glyph/cluster. `origin + advance` is the
  next pen position, so a zero-advance glyph has `advance = (0,0)`.
- `selection_quad.corner[4]` is `[origin, origin+advance, origin+advance+up,
  origin+up]` (logical selection region). `ink_bounds` is a separate
  axis-aligned ink envelope with `ink_flags` UNKNOWN/EMPTY/VALID. A zero
  advance mark has a degenerate selection quad and non-empty ink; a glyph may
  overhang its selection region.

## Records

`QwPdfLayoutSnapshot` is an opaque, immutable, reference-counted object. All
records are pointer-free fixed-width value types (layout and sizes asserted in
the header):

- `QwPdfLayoutScope[]` — decoded content-stream/Form scope: kind, parent,
  depth, object number/generation, resource name, form matrix, owned content
  bytes. Root scope is PAGE_CONTENT; Forms/annotations/patterns are nested
  with depth = parent.depth + 1 (limit `max_form_depth`).
- `QwPdfLayoutFont[]` — font identity/policy: kind, embedding, source,
  units_per_em, flags, resource/base/family names.
- `QwPdfLayoutSourceChar[]` — one decoded character code: scope + byte
  interval (`offset`/`span` in the scope's content bytes), decoded
  `code_bytes`/`byte_length`/`code`, CID, font, Unicode sequence, mapping
  source/confidence, owning cluster, glyph range. A glyphless source has
  `glyph_count = 0`.
- `QwPdfLayoutGlyph[]` — one painted glyph event, in paint order
  (`paint_index == index`): first source byte range (or explicit bytes for a
  synthetic glyph), font/CID/GID, Unicode, mapping, cluster/logical/paint
  order, writing mode/direction, matrix, origin, baseline, advance, selection
  quad, ink flags/bounds, visibility. `source_count = 0` marks a synthetic
  glyph; `unicode_count = 0` with `MAP_NONE`/`UNKNOWN` marks a drawable glyph
  without Unicode.
- `QwPdfLayoutCluster[]` — logical text unit: contiguous source range and
  contiguous glyph range (either may be empty), Unicode sequence, mapping,
  visibility, writing mode/direction, origin/baseline/advance, selection quad,
  ink, logical and paint order. Clusters partition sources and glyphs.
- Ordering: `logical_index` is reading order, `paint_index` is paint order;
  both are permutations of `0..cluster_count-1`, exposed through
  `qw_pdf_layout_cluster_for_logical()` / `..._for_paint()`. Glyph/cluster
  paint order must agree with glyph array order.

Mapping rules:

- One code can produce several glyphs and/or several Unicode scalars; several
  codes can produce one glyph/cluster. The mapping is a bipartite relation:
  glyph `g` belongs to source `s` iff `g` is in `s.glyph` range iff `s` is in
  `g.source` range. Each side's range stays inside its cluster's range.
- A non-empty Unicode sequence requires `mapping_source != NONE` and
  `confidence != UNKNOWN`; an empty sequence requires `NONE`/`UNKNOWN`.
  Mapping sources: ToUnicode, base/Differences encoding, glyph name, font
  cmap, ActualText, builtin, heuristic. Confidence: EXACT, DERIVED, FALLBACK,
  UNKNOWN. Unknown mappings are never reported as exact.
- Visibility: VISIBLE, INVISIBLE (painted/selectable but not visible, e.g.
  Tr 3/7 or hidden layer), BLANK (no ink, e.g. space), SEMANTIC_ONLY (no paint
  glyph; /ActualText, marked content), UNKNOWN. For clusters with glyphs the
  value is the aggregate of its glyphs (VISIBLE > INVISIBLE > SEMANTIC_ONLY >
  BLANK > UNKNOWN). A glyphless cluster must be explicitly non-VISIBLE.

## Ownership and lifetime

- A snapshot owns copies of every record, string, Unicode scalar and content
  byte. It never references the `QwPdfDocument`, its arena or caller buffers.
- `qw_pdf_layout_builder_add_*()` borrow inputs only for the call; strings,
  content bytes and Unicode arrays are copied. References must point to
  records added earlier (scope parent, source/glyph first ranges, cluster
  ranges; source glyph ranges are validated at finish). A failed add latches
  the first error: the builder becomes failed, no partial snapshot exists and
  later calls return the latched error. Only `qw_pdf_layout_builder_destroy()`
  is valid afterwards.
- `qw_pdf_layout_builder_finish()` consumes the builder on success and failure.
  It returns a snapshot with reference count 1 or leaves `*out_snapshot` NULL.
  An empty page (no clusters/sources/glyphs) returns `QW_STATUS_ERR_EMPTY`;
  callers treat that as "zero text".
- `qw_pdf_layout_snapshot_retain()` / `..._release()` manage the reference
  count. `qw_pdf_layout_snapshot_destroy(&slot)` releases `*slot` and writes
  NULL, so double destroy/release of a NULL slot is safe. All accessors reject
  NULL handles and out-of-range indices (NULL / `QW_PDF_LAYOUT_NO_INDEX`); a
  copied pointer used after its last release is a caller lifetime bug.
- Threading: a published snapshot is immutable and may be read concurrently;
  builder and refcount operations are not synchronized and need external
  serialization.

## Limits and failures

`QwPdfLayoutLimits` (defaults via `qw_pdf_layout_limits_init`) caps scopes,
fonts, sources, glyphs, clusters, Unicode scalars, form depth, total content
bytes and total string bytes. Exceeding a limit fails with
`QW_STATUS_ERR_RESOURCE_LIMIT` and `pdf/layout/limit`; nothing is silently
truncated. Other failures use `QW_STATUS_ERR_INVALID_ARGUMENT`,
`QW_STATUS_ERR_FORMAT` (truncated source range, invalid scalar, literal byte
mismatch) or `QW_STATUS_ERR_OUT_OF_MEMORY`, with stable
`QW_PDF_LAYOUT_ERROR_*` tokens and a location such as `sources[3]`.

## Versioning and ABI

- `QW_PDF_MODEL_VERSION_*` / `QW_PDF_MODEL_ABI_VERSION` in `pdf_model.h`
  (2.0.0 / ABI 2, runtime `qw_pdf_model_abi_version()`).
- `QW_PDF_LAYOUT_MODEL_VERSION_*` / `QW_PDF_LAYOUT_ABI_VERSION` in
  `pdf_layout.h` (1.0.0 / ABI 1, runtime `qw_pdf_layout_abi_version()`).
- Compile-time `_Static_assert`s in `pdf_layout.h` pin enum sizes, record
  sizes and key offsets for the 64-bit ABI (Windows x64 / Linux x64); input
  desc structs with pointers/`size_t` are asserted for 64-bit targets. Every
  public function is in the installed `quirewise/pdf/pdf.h` include graph.
- Any public struct field/offset/meaning change bumps layout ABI and the model
  major version, updates the assertions and the ABI change list below, and
  is a deliberate breaking change: no
  compatibility shims, aliases or dual representations are kept. Additive
  functions or enum values without struct changes bump the model minor only.
- Header boundary: public headers include only C standard and public
  Quirewise headers, never `quirewise/pdf/internal/` or `src/`. Consumers
  include `quirewise/pdf/pdf.h` (or `pdf_model.h` / `pdf_layout.h`).

ABI change list:

| Revision | Change |
|---|---|
| Layout 1.0.0 / ABI 1; PDF model 2.0.0 / ABI 2 | New `pdf_layout.h` types, builder, snapshot and accessors. `pdf_model.h` includes it and adds model version macros/queries. Legacy text-run extraction frozen (no new fields, no compatibility mapping); layout model never falls back to it. |
| Planned next incompatible revision | Delete legacy `QwPdfTextRun` / `QwPdfPageText` / `qw_pdf_extract_text*` / `QW_PDF_TEXT_SKIP_GLYPH_IMAGES` when the snapshot and display-list consumers switch view/raster to the snapshot; coordinated with the shared-library ABI work for qwv/Dart/PDF versions. |

## Legacy extraction replacement and migration

The legacy declarations at the end of `pdf_model.h` remain only so the N0
view/raster consumer compiles and its tests pass until K4 switches. They are
not extended, not produced by the layout model and carry no compatibility
layer.

| Legacy (frozen, to delete) | New K1 model | Notes |
|---|---|---|
| `QwPdfTextRun.bbox`, `origin_x/y`, `tm_a..d` | cluster/glyph `origin`, `baseline`, `advance`, `matrix`, `selection_quad` | Per-glyph and per-cluster geometry with a single advance calculation. |
| `QwPdfTextRun.text` (UTF-8 string) | source/glyph/cluster Unicode scalar sequences + mapping/confidence | Logical copy/search is per cluster (view text layer); no flattened UTF-8 in K1. |
| `QwPdfTextRun.font_name`, `font_size` | `QwPdfLayoutFont` identity/source + glyph matrix (em scale) | Source/embedding/policy are explicit (font identity and font selection). |
| `QwPdfTextRun.is_image`, `image_*`, `flip_x/y`, `image_name` | Not K1; real images stay K4/object identity (semantic extraction/page analysis); synthetic glyph images are removed (semantic extraction) | K1 never fabricates glyph images. |
| `QwPdfTextRun.color` | Not K1; text state/display list K5 | Colour is a paint-state concern. |
| `QwPdfPageText.runs/run_count` | `QwPdfLayoutSnapshot` arrays + logical/paint order tables | View text snapshot is rebuilt by the view text layer from K1. |
| `qw_pdf_extract_text[_ex]`, `QW_PDF_TEXT_SKIP_GLYPH_IMAGES` | Builder API + semantic extraction entry | Old entry removed with K4 switch; no dual path. |
| `qw_pdf_font_code_unicode`, `qw_pdf_font_code_glyph_name` | Kept as font read helpers; the text and font reader owns their behavior | Not part of the layout snapshot. |

## Field request rules (K1)

Only the layout model edits declarations under `include/quirewise/pdf/`. Producer modules and later consumers send:

1. a module branch/patch that needs the field;
2. a machine-readable sample (same schema as `tests/data/layout/page-sample.json`)
   with expected values and hand derivations;
3. the proposed validation/ownership/limit semantics.

The layout model first checks whether existing fields express the need (source
`offset/span`, mapping/confidence, flags, ink flags, visibility, orders).
If a new field is required, the layout model owns the declaration, validation, ABI
assertions, sample, test and version bump. Until accepted, the module keeps
the data private and no temporary field/alias is added to the public model.

## Reference material

- `tests/data/layout/page-sample.json` + `README.md`: hand-computed single
  page covering one-to-many, many-to-one, zero-advance, rotation/Form scope,
  glyphless blank, drawable glyph without Unicode and semantic-only
  `/ActualText`.
- `tests/pdf_layout_test.c`, `tests/pdf_layout_negative_test.c`: CTest positive
  and failure contract (87th/88th tests in the N0 SDK tree).
- Tracked text is UTF-8 without BOM and LF; JSON data is pinned to LF
  (`*.json text eol=lf`). Sample source offsets refer to the decoded content
  streams in `content_hex`, not to line or byte offsets in the JSON file, so
  CRLF checkouts/archives do not change the layout or its derivation.
- The hand-checked derivation, the minimal public-header consumer and the
  independent verifier are review material kept outside the installed
  package; the public contract is fully described by the installed header,
  this document and the public tests.
