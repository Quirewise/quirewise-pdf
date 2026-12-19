#ifndef QUIREWISE_PDF_PDF_READING_ORDER_H
#define QUIREWISE_PDF_PDF_READING_ORDER_H

/*
 * Quirewise::Pdf - logical reading order for papers, multi-column pages and
 * mixed-direction text.
 *
 * This is the logical reading-order extension of the layout snapshot
 * (pdf_layout.h) and the page analysis (pdf_page_analysis.h). It is an
 * additive public contract: it does not change the layout model, the PDF
 * model, the semantic extraction declarations, the page-analysis declarations
 * or the legacy qw_pdf_extract_text* entry points.
 *
 * What the reading order is
 * -------------------------
 * The content stream order (paint order) and layout logical order are preserved
 * and always exposed next to the inferred reading order; the reading order
 * never rewrites paint order, glyph geometry or source bytes. The unit answers
 * three questions for one page:
 *
 *   - order:   which line/block/paragraph comes first when a reader reads the
 *              page (for example left column before right column, title and
 *              abstract before both columns, right-to-left vertical columns,
 *              RTL runs in logical order);
 *   - boundaries: paragraph and block boundaries (title, author, abstract,
 *              heading, body paragraph, list item, caption, table, formula,
 *              footnote, reference, running header/footer, marked artifact);
 *   - text:    the copyable UTF-8 stream for each block/paragraph/line, with
 *              the paragraph and artifact boundaries available both as records
 *              and as text formats.
 *
 * Priority and sources
 * -------------------
 * 1. Structure tree, MCIDs and /ActualText. When the page analysis reports
 *    a valid structure tree (PAGE_TAGGED + STRUCTURE_VALID and no
 *    STRUCTURE_CONFLICT) and its structure elements cover the page's text
 *    blocks, the structure-tree order (element DFS order, then the /K order of
 *    MCIDs inside an element) is preferred and verified against the geometry.
 *    The structure tag also refines block kinds (/Title, /H1../H6, /P, /L,
 *    /LI, /Table, /Caption, /Note, /Reference, ...). /ActualText is applied
 *    once per span, in reading order, exactly like the page-analysis copy model. Structure
 *    ordering is only used when the structure-tree cluster mapping can be
 *    verified against the layout snapshot the order is built on; otherwise the
 *    page is marked STRUCTURE_UNMAPPED and geometric inference is used.
 * 2. Untagged or conflicting pages. A structure conflict (STRUCTURE_CONFLICT,
 *    duplicate/missing MCIDs, parent mismatch, ...) is never trusted as a
 *    reading order: the page falls back to geometric inference and keeps the
 *    uncertainty in its flags and confidence. Untagged pages are inferred
 *    geometrically and marked UNTAGGED.
 * 3. Geometric inference. Clusters are grouped into visual lines on parallel
 *    baselines; a raw line is split where the gap along the baseline direction
 *    is a column gutter, a table cell gap or a similar layout gap. A vertical
 *    gutter (for horizontal text) is accepted only when narrow lines lie on
 *    both sides and only full-width (spanning) lines cross it; a span divides
 *    the page into vertical bands that are read top to bottom, and inside a
 *    band columns are read in the page direction (left to right for LTR, right
 *    to left for RTL). Vertical writing is read in columns right to left for
 *    the CJK TTB convention and top to bottom inside a column; mixed pages
 *    order items top to bottom with horizontal items before vertical columns
 *    at the same top edge. When the inference is not clear (ambiguous gutter,
 *    unaligned columns, mixed orientations, competing orders) the page keeps
 *    an AMBIGUOUS / ORDER_UNCERTAIN flag and a reduced confidence instead of
 *    pretending certainty. Without a usable structure tree or columns the
 *    reading order falls back to top-to-bottom visual order (paint order is
 *    the last tie-break) and is marked GEOMETRY. When column information is
 *    ambiguous, the original content-stream (paint) order is preserved, no
 *    reordering is claimed, and the page keeps PAINT + AMBIGUOUS /
 *    ORDER_UNCERTAIN with reduced confidence.
 *
 * Paragraphs and blocks
 * ---------------------
 * A block is the top-level reading unit (PARAGRAPH, HEADING, TITLE, AUTHOR,
 * ABSTRACT, LIST_ITEM, CAPTION, TABLE, FORMULA, FOOTNOTE, REFERENCE, HEADER,
 * FOOTER, ARTIFACT, UNKNOWN). A paragraph is a run of lines inside a block;
 * PARAGRAPH/ABSTRACT/HEADING/TITLE/AUTHOR/CAPTION/FOOTNOTE/REFERENCE/HEADER/
 * FOOTER/ARTIFACT blocks hold one paragraph, a TABLE block holds one paragraph
 * per row (the row's cells are its lines), and a FORMULA block holds one
 * paragraph. Paragraph breaks are inferred from a blank-line gap (baseline
 * distance clearly larger than the region's median leading), a first-line
 * indent, a short previous line, a size/role change, or a structure boundary.
 * Header/footer candidates are lines in the top/bottom page band that are
 * separated from the body and are smaller than body text or look like a page
 * number. Footnote candidates are small lines near the bottom of the body or
 * a column that carry a footnote marker or are clearly smaller than body text.
 * Footnotes are read after the body text, before the running footer. Marked
 * artifacts (ARTIFACT clusters, for example /Artifact BMC ... EMC) are
 * kept as an ARTIFACT block at the end of the page order. Header, footer and
 * artifact blocks are excluded from the "body only" copy text; they stay in
 * the full order and text, and every cluster remains selectable/searchable.
 *
 * Tables, formulas and scripts
 * ----------------------------
 * A table is a group of two or more consecutive multi-cell rows whose cell
 * starts align across rows; rows are read top to bottom and cells left to
 * right, even when the producer painted column by column. A formula is
 * detected from math fonts (CM/AMS/STIX/Latin Modern-style base or family
 * names), unmapped glyphs, centering and isolation. A display formula is its
 * own FORMULA block; an inline formula is a span inside a text line. Formula
 * clusters keep their original (layout logical/paint) order and geometry. No LaTeX
 * or other text is ever synthesised from glyph shapes: a formula with reliable
 * text (mapped Unicode or /ActualText) exposes exactly that text; a formula
 * without reliable text is marked GEOMETRY_ONLY / nested "unmapped", is not
 * copyable, and contributes no characters to the text streams (its geometry,
 * cluster ids and formula span remain available). Inline formulas inside body
 * text are marked by formula spans; their mapped text is kept in place and
 * unmapped glyphs contribute nothing.
 *
 * Formatting of text streams
 * --------------------------
 * A line's text is the concatenation of its clusters' effective UTF-8 text in
 * reading order (spaces are the document's own space clusters; no synthetic
 * spaces are inserted). A paragraph's text joins its line texts with U+000A.
 * A block's text joins its paragraphs with U+000A. The page text buffer joins
 * the lines of its blocks with U+000A by default; with
 * QW_PDF_READING_ORDER_TEXT_PARAGRAPH_BREAKS a blank line (an extra U+000A) is
 * inserted between paragraphs. Geometry-only formula paragraphs contribute no
 * characters and no line breaks to the text streams. Text is never invented
 * for unmapped glyphs; ActualText is emitted once per span at the position of
 * the span's first cluster in reading order.
 *
 * Coordinates
 * -----------
 * All geometry is layout page user space (points, y up, before /Rotate, /CropBox
 * and /UserUnit). Bounding boxes are the union of the selection quads of the
 * line/block; ink boxes are the union of known ink envelopes and fall back to
 * the bounding box when no cluster has a known ink envelope.
 *
 * Ownership and lifetime
 * ----------------------
 * - qw_pdf_build_reading_order() is the self-contained page entry: it runs
 *   the page analysis and the semantic extraction (with the complex-text
 *   refinement when possible) and owns both results. `arena` is scratch
 *   for the duration of the call. `report` is optional; warnings from both
 *   sub-analyses are appended to it and copied into the order's diagnostics.
 * - qw_pdf_reading_order_build() builds an order from an existing layout
 *   snapshot and an optional page analysis (for callers such as the view
 *   already own a refined snapshot). The analysis is only used for structure,
 *   MCID, /ActualText, artifact and copy-class hints when its cluster mapping
 *   matches `layout`; otherwise structure hints are reported as unmapped and
 *   geometry is used. The order borrows `layout`/`analysis` only during the
 *   call; it copies everything it returns.
 * - Release with qw_pdf_reading_order_destroy() (NULL is safe). Accessors
 *   return borrowed pointers valid until the order is destroyed.
 * - Failure is atomic: *out_order is NULL and `error` (when given) carries the
 *   first stable token. Pages with no text still succeed with zero clusters,
 *   lines, blocks and paragraphs and an empty text (scan-only and blank pages
 *   are normal states, not errors).
 *
 * Versioning: this module has its own model/ABI below (model 1.0.0, ABI 1).
 * The layout model (1.0.0/ABI 1), the PDF model (2.0.0/ABI 2), the semantic
 * extraction contract (1.0.0/ABI 1), the page analysis (1.0.0/ABI 1) and the
 * legacy extraction declarations are unchanged. Final header consolidation
 * and exported-symbol lists are owned by the integration and ABI cards.
 */

#include <stddef.h>
#include <stdint.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf_layout.h"
#include "quirewise/pdf/pdf_model.h"
#include "quirewise/pdf/pdf_page_analysis.h"
#include "quirewise/pdf/pdf_semantic.h"

#ifdef __cplusplus
extern "C" {
#endif

#define QW_PDF_READING_ORDER_MODEL_VERSION_MAJOR 1u
#define QW_PDF_READING_ORDER_MODEL_VERSION_MINOR 0u
#define QW_PDF_READING_ORDER_MODEL_VERSION_PATCH 0u
#define QW_PDF_READING_ORDER_ABI_VERSION 1u

/* Error tokens owned by this module (layout, semantic and page-analysis error tokens are propagated). */
#define QW_PDF_READING_ORDER_ERROR_INVALID_ARGUMENT "pdf/reading/invalid_argument"
#define QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY "pdf/reading/out_of_memory"
#define QW_PDF_READING_ORDER_ERROR_LIMIT "pdf/reading/limit"
#define QW_PDF_READING_ORDER_ERROR_INTERNAL "pdf/reading/internal"

/* Build flags accepted by the entry points. */
#define QW_PDF_READING_ORDER_FLAG_SKIP_GLYPH_IMAGES (1u << 0)
#define QW_PDF_READING_ORDER_FLAG_IGNORE_STRUCTURE (1u << 1)
#define QW_PDF_READING_ORDER_FLAG_KNOWN \
    (QW_PDF_READING_ORDER_FLAG_SKIP_GLYPH_IMAGES | \
     QW_PDF_READING_ORDER_FLAG_IGNORE_STRUCTURE)

/* Which source determined the order (bitmask; more than one bit may be set
 * when structure ordering was verified against geometry or when a fallback
 * was used). */
#define QW_PDF_READING_ORDER_SOURCE_STRUCTURE (1u << 0)
#define QW_PDF_READING_ORDER_SOURCE_GEOMETRY (1u << 1)
#define QW_PDF_READING_ORDER_SOURCE_PAINT (1u << 2)

/* Page-level reading-order flags. */
#define QW_PDF_READING_ORDER_FLAG_COLUMNS_DETECTED (1u << 0)
#define QW_PDF_READING_ORDER_FLAG_AMBIGUOUS_COLUMNS (1u << 1)
#define QW_PDF_READING_ORDER_FLAG_SPANNING_ELEMENTS (1u << 2)
#define QW_PDF_READING_ORDER_FLAG_HEADER_DETECTED (1u << 3)
#define QW_PDF_READING_ORDER_FLAG_FOOTER_DETECTED (1u << 4)
#define QW_PDF_READING_ORDER_FLAG_FOOTNOTE_DETECTED (1u << 5)
#define QW_PDF_READING_ORDER_FLAG_TABLE_DETECTED (1u << 6)
#define QW_PDF_READING_ORDER_FLAG_FORMULA_DETECTED (1u << 7)
#define QW_PDF_READING_ORDER_FLAG_STRUCTURE_VERIFIED (1u << 8)
#define QW_PDF_READING_ORDER_FLAG_STRUCTURE_CONFLICT (1u << 9)
#define QW_PDF_READING_ORDER_FLAG_UNTAGGED (1u << 10)
#define QW_PDF_READING_ORDER_FLAG_STRUCTURE_UNMAPPED (1u << 11)
#define QW_PDF_READING_ORDER_FLAG_GEOMETRY_FALLBACK (1u << 12)
#define QW_PDF_READING_ORDER_FLAG_ORDER_UNCERTAIN (1u << 13)
#define QW_PDF_READING_ORDER_FLAG_REORDERED (1u << 14)
#define QW_PDF_READING_ORDER_FLAG_MIXED_DIRECTION (1u << 15)
#define QW_PDF_READING_ORDER_FLAG_RTL_COLUMNS (1u << 16)
#define QW_PDF_READING_ORDER_FLAG_PAGE_CONTINUATION (1u << 17)
#define QW_PDF_READING_ORDER_FLAG_ARTIFACTS_PRESENT (1u << 18)
#define QW_PDF_READING_ORDER_FLAG_STRUCTURE_PARTIAL (1u << 19)

/* Appointment of a line/cluster to a formula. */
#define QW_PDF_READING_FORMULA_FLAG_INLINE (1u << 0)
#define QW_PDF_READING_FORMULA_FLAG_DISPLAY (1u << 1)
#define QW_PDF_READING_FORMULA_FLAG_GEOMETRY_ONLY (1u << 2)
#define QW_PDF_READING_FORMULA_FLAG_ACTUAL_TEXT (1u << 3)
#define QW_PDF_READING_FORMULA_FLAG_UNMAPPED (1u << 4)

/* Per-line flags. */
#define QW_PDF_READING_LINE_FLAG_RTL (1u << 0)
#define QW_PDF_READING_LINE_FLAG_VERTICAL (1u << 1)
#define QW_PDF_READING_LINE_FLAG_ARTIFACT (1u << 2)
#define QW_PDF_READING_LINE_FLAG_FORMULA_INLINE (1u << 3)
#define QW_PDF_READING_LINE_FLAG_FORMULA_DISPLAY (1u << 4)
#define QW_PDF_READING_LINE_FLAG_SPANNING (1u << 5)
#define QW_PDF_READING_LINE_FLAG_HYPHEN_END (1u << 6)
#define QW_PDF_READING_LINE_FLAG_AMBIGUOUS (1u << 7)
#define QW_PDF_READING_LINE_FLAG_MIXED_DIRECTION (1u << 8)

/* Per-block flags. Kind already names the role; these bits keep provenance. */
#define QW_PDF_READING_BLOCK_FLAG_STRUCTURE_ORDERED (1u << 0)
#define QW_PDF_READING_BLOCK_FLAG_STRUCTURE_TAGGED (1u << 1)
#define QW_PDF_READING_BLOCK_FLAG_STRUCTURE_ROLE (1u << 2)
#define QW_PDF_READING_BLOCK_FLAG_REORDERED (1u << 3)
#define QW_PDF_READING_BLOCK_FLAG_SPANNING (1u << 4)
#define QW_PDF_READING_BLOCK_FLAG_AMBIGUOUS (1u << 5)
#define QW_PDF_READING_BLOCK_FLAG_GEOMETRY_ONLY_FORMULA (1u << 6)
#define QW_PDF_READING_BLOCK_FLAG_ACTUAL_TEXT_FORMULA (1u << 7)
#define QW_PDF_READING_BLOCK_FLAG_UNMAPPED_FORMULA (1u << 8)
#define QW_PDF_READING_BLOCK_FLAG_CONTINUES_PREVIOUS_PAGE (1u << 9)
#define QW_PDF_READING_BLOCK_FLAG_CONTINUES_NEXT_PAGE (1u << 10)
#define QW_PDF_READING_BLOCK_FLAG_ARTIFACT (1u << 11)

/* Per-paragraph flags (paragraph records mirror block flags where useful). */
#define QW_PDF_READING_PARA_FLAG_CONTINUES_PREVIOUS_PAGE (1u << 0)
#define QW_PDF_READING_PARA_FLAG_CONTINUES_NEXT_PAGE (1u << 1)
#define QW_PDF_READING_PARA_FLAG_HYPHENATED_END (1u << 2)
#define QW_PDF_READING_PARA_FLAG_INDENTED (1u << 3)
#define QW_PDF_READING_PARA_FLAG_BLANK_LINE_BEFORE (1u << 4)
#define QW_PDF_READING_PARA_FLAG_ARTIFACT (1u << 5)
#define QW_PDF_READING_PARA_FLAG_AMBIGUOUS (1u << 6)

/* Text stream formats for qw_pdf_reading_order_text(). */
#define QW_PDF_READING_ORDER_TEXT_PARAGRAPH_BREAKS (1u << 0)
#define QW_PDF_READING_ORDER_TEXT_BODY_ONLY (1u << 1)
#define QW_PDF_READING_ORDER_TEXT_KNOWN \
    (QW_PDF_READING_ORDER_TEXT_PARAGRAPH_BREAKS | \
     QW_PDF_READING_ORDER_TEXT_BODY_ONLY)

/* Confidence of a page order, block, line or paragraph. */
typedef enum QwPdfReadingConfidence {
    QW_PDF_READING_CONFIDENCE_LOW = 1,
    QW_PDF_READING_CONFIDENCE_MEDIUM = 2,
    QW_PDF_READING_CONFIDENCE_HIGH = 3
} QwPdfReadingConfidence;

/* Semantic role of a reading-order block. */
typedef enum QwPdfReadingBlockKind {
    QW_PDF_READING_BLOCK_PARAGRAPH = 1,
    QW_PDF_READING_BLOCK_HEADING = 2,
    QW_PDF_READING_BLOCK_TITLE = 3,
    QW_PDF_READING_BLOCK_AUTHOR = 4,
    QW_PDF_READING_BLOCK_ABSTRACT = 5,
    QW_PDF_READING_BLOCK_LIST_ITEM = 6,
    QW_PDF_READING_BLOCK_CAPTION = 7,
    QW_PDF_READING_BLOCK_TABLE = 8,
    QW_PDF_READING_BLOCK_FORMULA = 9,
    QW_PDF_READING_BLOCK_FOOTNOTE = 10,
    QW_PDF_READING_BLOCK_REFERENCE = 11,
    QW_PDF_READING_BLOCK_HEADER = 12,
    QW_PDF_READING_BLOCK_FOOTER = 13,
    QW_PDF_READING_BLOCK_ARTIFACT = 14,
    QW_PDF_READING_BLOCK_UNKNOWN = 15
} QwPdfReadingBlockKind;

/* ---- Records ------------------------------------------------------------- */

/* One reading-order line (a run of clusters on one baseline; a table cell or
 * a vertical column is also a line). `cluster_first` indexes the flat
 * reading-order cluster array (qw_pdf_reading_order_cluster()). */
typedef struct QwPdfReadingLine {
    size_t line_index;        /* 0-based reading-order line ordinal */
    size_t block;             /* 0-based block index */
    size_t paragraph;         /* 0-based paragraph index */
    size_t cluster_first;     /* into reading-order cluster array */
    size_t cluster_count;
    QwPdfLayoutRect bbox;     /* union of selection quads, user space */
    QwPdfLayoutRect ink_bbox; /* union of known ink envelopes (else bbox) */
    double origin_x;          /* first cluster selection-quad start */
    double origin_y;
    double direction_x;       /* unit baseline direction */
    double direction_y;
    uint32_t flags;           /* QW_PDF_READING_LINE_FLAG_* */
    uint32_t writing_mode;    /* QwPdfLayoutWritingMode */
    uint32_t direction;       /* QwPdfLayoutDirection */
    uint32_t paint_first;     /* first layout paint index on the line */
    uint32_t paint_last;      /* last layout paint index on the line */
    const char *text;         /* UTF-8, NUL-terminated, owned; never NULL */
    size_t text_bytes;
} QwPdfReadingLine;

/* One reading-order block. */
typedef struct QwPdfReadingBlock {
    QwPdfReadingBlockKind kind;
    uint32_t flags;           /* QW_PDF_READING_BLOCK_FLAG_* */
    uint32_t confidence;      /* QwPdfReadingConfidence */
    uint32_t order_source;    /* QW_PDF_READING_ORDER_SOURCE_* */
    size_t block_index;       /* 0-based reading-order block ordinal */
    size_t line_first;        /* into lines */
    size_t line_count;
    size_t paragraph_first;   /* into paragraphs */
    size_t paragraph_count;
    size_t cluster_first;     /* into reading-order cluster array */
    size_t cluster_count;
    QwPdfLayoutRect bbox;
    QwPdfLayoutRect ink_bbox;
    const char *text;         /* lines joined by U+000A; never NULL */
    size_t text_bytes;
    int copyable;             /* 0 for geometry-only formulas */
    uint32_t column;          /* 0-based column index, NO_INDEX when none */
    uint32_t reserved;
} QwPdfReadingBlock;

/* One paragraph (a block holds one, except a table which holds one per row). */
typedef struct QwPdfReadingParagraph {
    QwPdfReadingBlockKind kind;
    uint32_t flags;           /* QW_PDF_READING_PARA_FLAG_* */
    uint32_t confidence;
    size_t paragraph_index;   /* 0-based */
    size_t block;             /* owning block index */
    size_t line_first;        /* into lines */
    size_t line_count;
    size_t cluster_first;     /* into reading-order cluster array */
    size_t cluster_count;
    QwPdfLayoutRect bbox;
    const char *text;         /* lines joined by U+000A; never NULL */
    size_t text_bytes;
} QwPdfReadingParagraph;

/* One formula span: a display formula block or an inline run inside a line. */
typedef struct QwPdfReadingFormulaSpan {
    uint32_t flags;           /* QW_PDF_READING_FORMULA_FLAG_* */
    uint32_t copyable;        /* 1 when the span has reliable text */
    size_t formula_index;     /* 0-based */
    size_t block;             /* block index (display block or containing line) */
    size_t line;              /* line index for inline spans; NO_INDEX display */
    size_t cluster_first;     /* into reading-order cluster array */
    size_t cluster_count;
    QwPdfLayoutRect bbox;
    QwPdfLayoutRect ink_bbox;
    const char *text;         /* mapped Unicode / ActualText only; never NULL */
    size_t text_bytes;
} QwPdfReadingFormulaSpan;

typedef struct QwPdfReadingOrderInfo {
    size_t struct_size;       /* input: sizeof(QwPdfReadingOrderInfo) */
    uint32_t model_version_major;
    uint32_t model_version_minor;
    uint32_t model_version_patch;
    uint32_t abi_version;
    uint32_t page_index;
    uint32_t page_count;
    uint32_t flags;           /* QW_PDF_READING_ORDER_FLAG_* */
    uint32_t order_source;    /* QW_PDF_READING_ORDER_SOURCE_* */
    uint32_t confidence;      /* QwPdfReadingConfidence */
    uint32_t column_count;    /* 0 for no horizontal columns */
    uint32_t line_count;
    uint32_t block_count;
    uint32_t paragraph_count;
    uint32_t cluster_count;
    uint32_t formula_span_count;
    uint32_t structure_element_count;
    uint32_t diagnostic_count;
    uint32_t reserved;
    QwPdfLayoutRect crop_box; /* visible page frame, user space */
    double page_width;
    double page_height;
    int32_t rotation;
    double user_unit;
} QwPdfReadingOrderInfo;

#define QW_PDF_READING_ORDER_NO_INDEX ((size_t)-1)

typedef struct QwPdfReadingOrder QwPdfReadingOrder;

/* ---- Entry points and lifecycle ----------------------------------------- */

/*
 * Builds the reading order of one page of `document`. This is the
 * self-contained entry: it runs the page analysis and the semantic
 * extraction (requesting the complex-text refinement and falling back to the
 * base layout snapshot for vertical/mixed pages), then infers the order.
 *
 * `flags` accepts 0 or QW_PDF_READING_ORDER_FLAG_*; unknown bits are rejected
 * with QW_STATUS_ERR_INVALID_ARGUMENT. `report` is optional. On failure
 * *out_order is NULL and `error` (when given) holds the first stable token.
 */
QW_API QwStatus qw_pdf_build_reading_order(
    QwPdfDocument *document, const QwPdfPage *page, QwArena *arena,
    unsigned flags, QwReport *report, QwPdfReadingOrder **out_order,
    QwError *error);

/*
 * Builds a reading order from an existing layout snapshot and an optional
 * analysis (either may be NULL; both NULL yields an empty order). `analysis`
 * is used for structure/MCID/ActualText/artifact/classification hints only
 * when its cluster mapping can be verified against `layout`; see the header
 * comment. `layout` is borrowed for the duration of the call only. `flags`
 * accepts 0 or QW_PDF_READING_ORDER_FLAG_*; the semantic-extraction flag is
 * accepted and ignored here.
 */
QW_API QwStatus qw_pdf_reading_order_build(
    const QwPdfLayoutSnapshot *layout, const QwPdfPageAnalysis *analysis,
    unsigned flags, QwPdfReadingOrder **out_order, QwError *error);

/* Releases the order and everything it owns; NULL is safe. */
QW_API void qw_pdf_reading_order_destroy(QwPdfReadingOrder *order);

/* Fills *out_info. Returns QW_STATUS_ERR_INVALID_ARGUMENT for NULL args. */
QW_API QwStatus qw_pdf_reading_order_info(
    const QwPdfReadingOrder *order, QwPdfReadingOrderInfo *out_info);

/* Borrowed layout snapshot the order was built on (NULL for a page with no text
 * built via qw_pdf_reading_order_build(NULL, ...)); borrowed page analysis when
 * the self-contained entry was used (NULL otherwise). */
QW_API const QwPdfLayoutSnapshot *qw_pdf_reading_order_layout(
    const QwPdfReadingOrder *order);
QW_API const QwPdfPageAnalysis *qw_pdf_reading_order_analysis(
    const QwPdfReadingOrder *order);

/* Reading-order cluster permutation: position -> layout cluster id; and the
 * inverse (layout cluster id -> position in reading order). Out-of-range returns
 * QW_PDF_LAYOUT_NO_INDEX. Original layout logical/paint order stays available
 * through qw_pdf_reading_order_original_index(). */
QW_API size_t qw_pdf_reading_order_cluster_count(
    const QwPdfReadingOrder *order);
QW_API uint32_t qw_pdf_reading_order_cluster(
    const QwPdfReadingOrder *order, size_t index);
QW_API uint32_t qw_pdf_reading_order_original_index(
    const QwPdfReadingOrder *order, uint32_t cluster);

/* Lines, blocks, paragraphs and formula spans in reading order. */
QW_API size_t qw_pdf_reading_order_line_count(
    const QwPdfReadingOrder *order);
QW_API const QwPdfReadingLine *qw_pdf_reading_order_line(
    const QwPdfReadingOrder *order, size_t index);
QW_API size_t qw_pdf_reading_order_block_count(
    const QwPdfReadingOrder *order);
QW_API const QwPdfReadingBlock *qw_pdf_reading_order_block(
    const QwPdfReadingOrder *order, size_t index);
QW_API size_t qw_pdf_reading_order_paragraph_count(
    const QwPdfReadingOrder *order);
QW_API const QwPdfReadingParagraph *qw_pdf_reading_order_paragraph(
    const QwPdfReadingOrder *order, size_t index);
QW_API size_t qw_pdf_reading_order_formula_span_count(
    const QwPdfReadingOrder *order);
QW_API const QwPdfReadingFormulaSpan *qw_pdf_reading_order_formula_span(
    const QwPdfReadingOrder *order, size_t index);

/*
 * Page text in reading order. `text_flags` accepts 0 or
 * QW_PDF_READING_ORDER_TEXT_*; unknown bits are rejected with
 * QW_STATUS_ERR_INVALID_ARGUMENT. Returns a borrowed NUL-terminated UTF-8
 * buffer (valid until the order is destroyed) and its byte length excluding
 * the NUL. Lines are joined by U+000A; with PARAGRAPH_BREAKS an extra U+000A
 * separates paragraphs; with BODY_ONLY header/footer/artifact blocks are
 * omitted. Geometry-only formula paragraphs contribute nothing. *out_text is
 * never NULL on success.
 */
QW_API QwStatus qw_pdf_reading_order_text(
    const QwPdfReadingOrder *order, unsigned text_flags,
    const char **out_text, size_t *out_bytes);

/* Diagnostics copied from the page analysis and the semantic extraction
 * (page-analysis and semantic warnings), in emission order. */
QW_API size_t qw_pdf_reading_order_diagnostic_count(
    const QwPdfReadingOrder *order);
QW_API const QwWarning *qw_pdf_reading_order_diagnostic(
    const QwPdfReadingOrder *order, size_t index);

/* Runtime version queries. */
QW_API uint32_t qw_pdf_reading_order_abi_version(void);
QW_API const char *qw_pdf_reading_order_model_version_string(void);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_PDF_PDF_READING_ORDER_H */
