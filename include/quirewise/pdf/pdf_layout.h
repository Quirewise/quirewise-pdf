#ifndef QUIREWISE_PDF_PDF_LAYOUT_H
#define QUIREWISE_PDF_PDF_LAYOUT_H

/*
 * Quirewise::Pdf - unified glyph layout model (PDF model 2.0.0).
 *
 * This header is the single public contract for positioned PDF text: which
 * source bytes produced which code, CID, GID and Unicode scalar, how the
 * glyphs are grouped into logical clusters, where they are painted, and which
 * part of the page is selectable and which part carries ink.
 *
 * Scope of this contract (layout model)
 * - Data model, immutable snapshot, builder, structural validation, ownership
 *   and versioning. No PDF parsing, encoding/CMap decoding, font selection,
 *   text advance computation or reading-order algorithm lives here: font
 *   reading, geometry, semantic extraction and reading-order modules produce
 *   records through the builder below.
 * - Only the layout model changes declarations in include/quirewise/pdf/.
 *   Other components send a field request (module implementation + sample +
 *   expected values) instead of editing this header; see "Field request
 *   rules" at the end.
 *
 * Coordinates and units
 * - Every geometry value (point, vector, matrix, quad, ink bounds) is in page
 *   user space: the PDF default user space of the page content stream, after
 *   the content-stream CTM and any Form XObject / pattern / annotation local
 *   matrix have been applied, and before /Rotate, /CropBox and /UserUnit are
 *   applied by a viewer. One unit is one PDF point (1/72 inch before
 *   /UserUnit). y grows upward as in PDF. Page /Rotate and /CropBox are
 *   reported in page_info but are never baked into layout geometry.
 * - A glyph `matrix` maps em-normalized glyph space (1.0 = one em, glyph
 *   origin at (0,0), y up) to page user space:
 *     page = (a*x + c*y + e, b*x + d*y + f).
 *   The translation (e, f) is the glyph's baseline origin `origin`, and the
 *   linear part maps the baseline and "up" directions. Rotation, mirroring and
 *   shear are therefore fully expressed by the matrix; `writing_mode` and
 *   `direction` keep the authored logical direction (vertical layout and
 *   complex layout).
 * - `advance` is the pen displacement attributed to the glyph or cluster, in
 *   page user space: origin + advance is the pen position for the next glyph
 *   (for a cluster: the next cluster in paint order). A zero-advance glyph,
 *   e.g. a combining mark, has advance (0, 0) and the next pen origin equals
 *   its origin.
 * - `baseline` is the unit vector along which the baseline runs. For simple
 *   horizontal text it is (1, 0); for 90 degree counter-clockwise rotated text
 *   it is (0, 1); for vertical writing it is normally (0, -1). It must have
 *   length 1 within QW_PDF_LAYOUT_UNIT_EPSILON.
 * - `selection_quad.corner[4]` is the logical selection region, a
 *   parallelogram in page user space with the conventional corner order
 *   (baseline start, baseline end, baseline end + up, baseline start + up).
 *   It is derived from text geometry and does NOT include ink overhang; a
 *   zero-advance cluster may have a degenerate (zero-width) selection quad.
 * - `ink_bounds` is the axis-aligned ink envelope in page user space and is
 *   independent of the selection region; `ink_flags` says whether it is known
 *   (VALID), known-empty (EMPTY) or unknown. A visible glyph may extend outside
 *   its selection quad (overhang) and a zero-advance mark has ink even though
 *   its selection quad is degenerate.
 * - Source byte ranges: each scope owns a copy of the decoded content-stream
 *   bytes it was decoded from (the bytes after stream filters, i.e. the input
 *   to the content interpreter). A source record's `offset`/`span` is the byte
 *   interval in that scope's content stream that covers the code's source
 *   representation, and `code_bytes`/`byte_length` are the decoded character
 *   code bytes (1-4) and the big-endian numeric `code`. For literal strings
 *   without escapes/hex, span == byte_length and the content bytes equal
 *   code_bytes. Hex strings or escaped literal bytes are represented by the
 *   text reader with span >= byte_length (the raw bytes covering the code);
 *   the text reader may add finer token mapping through the field request
 *   process.
 *
 * Ordering and mapping
 * - Records are stored in three arrays whose positions are meaningful:
 *     sources[]  in content/source order;
 *     glyphs[]   in paint order (index == paint_index);
 *     clusters[] in an unspecified order; each cluster carries logical_index
 *                (reading order) and paint_index (paint order).
 *   logical_index and paint_index are permutations of 0..cluster_count-1.
 *   Glyphs of a cluster occupy a contiguous paint range; sources of a cluster
 *   occupy a contiguous source range. Clusters partition glyphs and sources.
 * - One character code may produce several glyphs and/or several Unicode
 *   scalars (one-to-many), and several codes may produce one glyph / one
 *   cluster (many-to-one, e.g. a ligature or a base plus combining mark).
 *   Mapping is a bipartite relation: glyph g belongs to source s iff
 *   g is in s.glyph range iff s is in g.source range; each side's range must
 *   stay inside its cluster's range.
 * - Glyphless text is expressed by source records and a cluster with
 *   glyph_count == 0 (blank/whitespace, invisible text or semantic-only text
 *   such as /ActualText); no glyph record is fabricated.
 * - A drawable/positionable glyph without a Unicode mapping is expressed by
 *   glyph/source/cluster records with unicode_count == 0,
 *   mapping_source == QW_PDF_LAYOUT_MAP_NONE and confidence == UNKNOWN. Its
 *   code, CID, GID and geometry stay valid so it can be painted and located.
 * - mapping_source records where the Unicode sequence came from and
 *   confidence how trustworthy it is. A non-empty Unicode sequence always has
 *   mapping_source != NONE and confidence != UNKNOWN; an empty sequence always
 *   has mapping_source == NONE and confidence == UNKNOWN. Unknown mappings
 *   are never reported as exact text.
 * - Visibility is recorded per glyph and per cluster. An empty glyph list may
 *   only be BLANK, SEMANTIC_ONLY, INVISIBLE or UNKNOWN. For a non-empty glyph
 *   list, cluster visibility is the aggregate of its glyphs (see
 *   qw_pdf_layout_visibility_aggregate() in the implementation): VISIBLE wins
 *   over INVISIBLE, then SEMANTIC_ONLY, BLANK and finally UNKNOWN.
 *
 * Snapshot ownership and lifetime
 * - A snapshot is immutable after creation and self-contained: it owns copies
 *   of every record, string, Unicode scalar and content byte. It does not
 *   reference the QwPdfDocument, its arena or any caller buffer. The caller
 *   may free all inputs immediately after qw_pdf_layout_builder_add_*()
 *   returns (and must not free the snapshot before the last release).
 * - A builder borrows its input on the call only; strings, content bytes and
 *   Unicode arrays are copied. The builder owns its growing state and latches
 *   the first failure: after any failed add/finish it is in the failed state,
 *   every later operation returns the latched error, and the only valid call
 *   is qw_pdf_layout_builder_destroy(). A failed add never leaks and never
 *   produces a partial snapshot.
 * - qw_pdf_layout_builder_finish() consumes the builder on both success and
 *   failure: on success it returns a snapshot with reference count 1 and
 *   marks the builder finished; on failure it frees any partial result and
 *   marks the builder failed. qw_pdf_layout_builder_destroy() is always safe.
 * - Snapshot handles are reference counted. qw_pdf_layout_snapshot_retain()
 *   returns the same pointer with an incremented count;
 *   qw_pdf_layout_snapshot_release() decrements and frees at zero and is a
 *   no-op for NULL. qw_pdf_layout_snapshot_destroy(&slot) releases *slot and
 *   sets *slot to NULL, so calling it twice on the same slot is safe and
 *   releasing a NULL slot is a no-op. Accessors reject a NULL handle and
 *   out-of-range indices without touching memory; the error code is
 *   QW_PDF_LAYOUT_ERROR_INVALID_HANDLE / QW_PDF_LAYOUT_ERROR_RANGE where a
 *   status is returned. Using a copied pointer after its last release, or
 *   releasing a copied pointer twice, is a caller lifetime bug (undefined
 *   behaviour); the supported invalidation pattern is destroy(&slot).
 * - Threading: a snapshot is immutable and may be read concurrently from
 *   several threads once its creation is published; retain/release and the
 *   builder are not synchronized and must be externally serialized. One
 *   builder belongs to one thread.
 *
 * Failure state, limits and sentinels
 * - Builder limits are checked while records are added and again on finish.
 *   Exceeding a limit returns QW_STATUS_ERR_RESOURCE_LIMIT with
 *   QW_PDF_LAYOUT_ERROR_LIMIT and never truncates silently. An empty page has
 *   no layout snapshot: finishing with zero clusters, sources and glyphs
 *   returns QW_STATUS_ERR_EMPTY (QW_PDF_LAYOUT_ERROR_EMPTY); callers treat
 *   that as "zero text on the page".
 * - Every operation takes an optional QwError*; on failure it is filled with
 *   a stable code token (QW_PDF_LAYOUT_ERROR_* below), a message and a
 *   location such as "sources[3]" or "clusters[2]". On success it is cleared.
 * - Index sentinels: QW_PDF_LAYOUT_NO_INDEX (UINT32_MAX) for absent
 *   scope/font/CID/GID/cluster references. In inputs, a source's or glyph's
 *   `cluster` may be NO_INDEX to derive membership from the cluster ranges;
 *   a glyph's logical_index/paint_index may be NO_INDEX to derive
 *   cluster.logical_index / glyph index. For zero counts, *_first is
 *   normalized to 0. A synthetic glyph (source_count == 0) may have
 *   byte_length == 0 and scope NO_SCOPE.
 * - Record id fields always equal the array index. Producers must not set
 *   them in inputs (desc structs have no id field).
 *
 * Versioning and ABI
 * - QW_PDF_MODEL_VERSION_* / QW_PDF_MODEL_ABI_VERSION are declared in
 *   pdf_model.h; QW_PDF_LAYOUT_MODEL_VERSION_* / QW_PDF_LAYOUT_ABI_VERSION
 *   below describe this layout model (first release: model 1.0.0, ABI 1).
 * - All records below are pointer-free, fixed-width value types, so their
 *   layout is identical on every 64-bit target even though size_t appears in
 *   the page/limits/info structs. Every public struct has compile-time
 *   _Static_assert checks for size and key offsets; changing any field,
 *   field meaning or offset requires bumping QW_PDF_LAYOUT_ABI_VERSION and
 *   updating the public ABI change list in docs/layout-model.md. Adding a new
 *   function or a new enum value without changing struct layouts is an
 *   additive change that bumps the model minor version only. No compatibility
 *   shims, field aliases or dual representations are added: the migrated
 *   layout contract replaces the legacy QwPdfTextRun extraction model.
 * - Header boundary: this header may include only C standard headers and
 *   public Quirewise headers; it never includes the private
 *   quirewise/pdf/internal/ headers or src/ implementation headers.
 *   Consumers include quirewise/pdf/pdf.h (or pdf_model.h /
 *   pdf_layout.h) and never an internal directory. The legacy text-run
 *   extraction declarations in pdf_model.h remain for the current N0
 *   view/raster consumers only; they are frozen (no new fields), are not part
 *   of the layout model and will be deleted when the snapshot and display-list
 *   consumers switch to this model.
 */

#include <stddef.h>
#include <stdint.h>

#include "quirewise/core/core.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Version contract ---------------------------------------------------- */

#define QW_PDF_LAYOUT_MODEL_VERSION_MAJOR 1u
#define QW_PDF_LAYOUT_MODEL_VERSION_MINOR 0u
#define QW_PDF_LAYOUT_MODEL_VERSION_PATCH 0u
/* Bumped only for binary-incompatible changes to the structs or enums below. */
#define QW_PDF_LAYOUT_ABI_VERSION 1u

/* ---- Sentinels, limits and error tokens ---------------------------------- */

#define QW_PDF_LAYOUT_NO_INDEX UINT32_C(0xFFFFFFFF)
#define QW_PDF_LAYOUT_NO_SCOPE QW_PDF_LAYOUT_NO_INDEX
#define QW_PDF_LAYOUT_NO_FONT QW_PDF_LAYOUT_NO_INDEX
#define QW_PDF_LAYOUT_NO_CID QW_PDF_LAYOUT_NO_INDEX
#define QW_PDF_LAYOUT_NO_GID QW_PDF_LAYOUT_NO_INDEX
#define QW_PDF_LAYOUT_NO_CLUSTER QW_PDF_LAYOUT_NO_INDEX

#define QW_PDF_LAYOUT_UNIT_EPSILON 1e-6
#define QW_PDF_LAYOUT_AGGREGATE_EPSILON 1e-6

#define QW_PDF_LAYOUT_DEFAULT_MAX_SCOPES 1024u
#define QW_PDF_LAYOUT_DEFAULT_MAX_FONTS 1024u
#define QW_PDF_LAYOUT_DEFAULT_MAX_SOURCES 131072u
#define QW_PDF_LAYOUT_DEFAULT_MAX_GLYPHS 131072u
#define QW_PDF_LAYOUT_DEFAULT_MAX_CLUSTERS 131072u
#define QW_PDF_LAYOUT_DEFAULT_MAX_UNICODE 524288u
#define QW_PDF_LAYOUT_DEFAULT_MAX_FORM_DEPTH 32u
#define QW_PDF_LAYOUT_DEFAULT_MAX_CONTENT_BYTES (64ull * 1024ull * 1024ull)
#define QW_PDF_LAYOUT_DEFAULT_MAX_STRING_BYTES (4ull * 1024ull * 1024ull)

/* Stable QwError.code tokens for layout API failures. */
#define QW_PDF_LAYOUT_ERROR_INVALID_ARGUMENT "pdf/layout/invalid_argument"
#define QW_PDF_LAYOUT_ERROR_INVALID_HANDLE "pdf/layout/invalid_handle"
#define QW_PDF_LAYOUT_ERROR_VERSION "pdf/layout/version"
#define QW_PDF_LAYOUT_ERROR_EMPTY "pdf/layout/empty"
#define QW_PDF_LAYOUT_ERROR_RANGE "pdf/layout/range"
#define QW_PDF_LAYOUT_ERROR_SCOPE "pdf/layout/scope"
#define QW_PDF_LAYOUT_ERROR_TRUNCATED_SOURCE "pdf/layout/truncated_source"
#define QW_PDF_LAYOUT_ERROR_SOURCE_BYTES "pdf/layout/source_bytes"
#define QW_PDF_LAYOUT_ERROR_INVALID_UNICODE "pdf/layout/invalid_unicode"
#define QW_PDF_LAYOUT_ERROR_INVALID_GEOMETRY "pdf/layout/invalid_geometry"
#define QW_PDF_LAYOUT_ERROR_INVALID_ENUM "pdf/layout/invalid_enum"
#define QW_PDF_LAYOUT_ERROR_INVALID_FLAGS "pdf/layout/invalid_flags"
#define QW_PDF_LAYOUT_ERROR_CLUSTER "pdf/layout/cluster"
#define QW_PDF_LAYOUT_ERROR_MAPPING "pdf/layout/mapping"
#define QW_PDF_LAYOUT_ERROR_LIMIT "pdf/layout/limit"
#define QW_PDF_LAYOUT_ERROR_OUT_OF_MEMORY "pdf/layout/out_of_memory"
#define QW_PDF_LAYOUT_ERROR_BUILDER_STATE "pdf/layout/builder_state"
#define QW_PDF_LAYOUT_ERROR_INTERNAL "pdf/layout/internal"

/* ---- Enumerations -------------------------------------------------------- */

typedef enum QwPdfLayoutScopeKind {
    QW_PDF_LAYOUT_SCOPE_UNKNOWN = 0,
    QW_PDF_LAYOUT_SCOPE_PAGE_CONTENT = 1,
    QW_PDF_LAYOUT_SCOPE_FORM_XOBJECT = 2,
    QW_PDF_LAYOUT_SCOPE_ANNOTATION_APPEARANCE = 3,
    QW_PDF_LAYOUT_SCOPE_PATTERN = 4,
    QW_PDF_LAYOUT_SCOPE_TYPE3_CHARPROC = 5
} QwPdfLayoutScopeKind;

typedef enum QwPdfLayoutFontKind {
    QW_PDF_LAYOUT_FONT_UNKNOWN = 0,
    QW_PDF_LAYOUT_FONT_TYPE1 = 1,
    QW_PDF_LAYOUT_FONT_TRUETYPE = 2,
    QW_PDF_LAYOUT_FONT_TYPE3 = 3,
    QW_PDF_LAYOUT_FONT_TYPE0_CID = 4,
    QW_PDF_LAYOUT_FONT_MMTYPE1 = 5,
    QW_PDF_LAYOUT_FONT_OTHER = 6
} QwPdfLayoutFontKind;

typedef enum QwPdfLayoutFontEmbedding {
    QW_PDF_LAYOUT_FONT_EMBEDDING_UNKNOWN = 0,
    QW_PDF_LAYOUT_FONT_EMBEDDING_EMBEDDED = 1,
    QW_PDF_LAYOUT_FONT_EMBEDDING_NOT_EMBEDDED = 2,
    QW_PDF_LAYOUT_FONT_EMBEDDING_PARTIAL = 3
} QwPdfLayoutFontEmbedding;

typedef enum QwPdfLayoutFontSource {
    QW_PDF_LAYOUT_FONT_SOURCE_UNRESOLVED = 0,
    QW_PDF_LAYOUT_FONT_SOURCE_EMBEDDED = 1,
    QW_PDF_LAYOUT_FONT_SOURCE_USER_DIRECTORY = 2,
    QW_PDF_LAYOUT_FONT_SOURCE_SYSTEM = 3,
    QW_PDF_LAYOUT_FONT_SOURCE_BUILTIN = 4,
    QW_PDF_LAYOUT_FONT_SOURCE_SUBSTITUTE = 5
} QwPdfLayoutFontSource;

typedef enum QwPdfLayoutMappingSource {
    QW_PDF_LAYOUT_MAP_NONE = 0,
    QW_PDF_LAYOUT_MAP_TO_UNICODE = 1,
    QW_PDF_LAYOUT_MAP_ENCODING_BASE = 2,
    QW_PDF_LAYOUT_MAP_ENCODING_DIFFERENCES = 3,
    QW_PDF_LAYOUT_MAP_GLYPH_NAME = 4,
    QW_PDF_LAYOUT_MAP_FONT_CMAP = 5,
    QW_PDF_LAYOUT_MAP_ACTUAL_TEXT = 6,
    QW_PDF_LAYOUT_MAP_BUILTIN = 7,
    QW_PDF_LAYOUT_MAP_HEURISTIC = 8
} QwPdfLayoutMappingSource;

typedef enum QwPdfLayoutConfidence {
    QW_PDF_LAYOUT_CONFIDENCE_UNKNOWN = 0,
    QW_PDF_LAYOUT_CONFIDENCE_FALLBACK = 1,
    QW_PDF_LAYOUT_CONFIDENCE_DERIVED = 2,
    QW_PDF_LAYOUT_CONFIDENCE_EXACT = 3
} QwPdfLayoutConfidence;

/* UNSPECIFIED is valid only in cluster input (auto-aggregate from glyphs). */
typedef enum QwPdfLayoutVisibility {
    QW_PDF_LAYOUT_VISIBILITY_UNSPECIFIED = 0,
    QW_PDF_LAYOUT_VISIBILITY_UNKNOWN = 1,
    QW_PDF_LAYOUT_VISIBILITY_VISIBLE = 2,
    QW_PDF_LAYOUT_VISIBILITY_INVISIBLE = 3,
    QW_PDF_LAYOUT_VISIBILITY_BLANK = 4,
    QW_PDF_LAYOUT_VISIBILITY_SEMANTIC_ONLY = 5
} QwPdfLayoutVisibility;

typedef enum QwPdfLayoutWritingMode {
    QW_PDF_LAYOUT_WRITING_UNKNOWN = 0,
    QW_PDF_LAYOUT_WRITING_HORIZONTAL = 1,
    QW_PDF_LAYOUT_WRITING_VERTICAL = 2
} QwPdfLayoutWritingMode;

typedef enum QwPdfLayoutDirection {
    QW_PDF_LAYOUT_DIRECTION_UNKNOWN = 0,
    QW_PDF_LAYOUT_DIRECTION_LTR = 1,
    QW_PDF_LAYOUT_DIRECTION_RTL = 2,
    QW_PDF_LAYOUT_DIRECTION_TTB = 3,
    QW_PDF_LAYOUT_DIRECTION_BTT = 4
} QwPdfLayoutDirection;

/* ---- Flags --------------------------------------------------------------- */

#define QW_PDF_LAYOUT_FONT_FLAG_SUBSET (1u << 0)
#define QW_PDF_LAYOUT_FONT_FLAG_COMPOSITE (1u << 1)
#define QW_PDF_LAYOUT_FONT_FLAG_SYMBOLIC (1u << 2)
#define QW_PDF_LAYOUT_FONT_FLAG_VERTICAL (1u << 3)
#define QW_PDF_LAYOUT_FONT_FLAG_FALLBACK (1u << 4)
#define QW_PDF_LAYOUT_FONT_FLAG_KNOWN \
    (QW_PDF_LAYOUT_FONT_FLAG_SUBSET | QW_PDF_LAYOUT_FONT_FLAG_COMPOSITE | \
     QW_PDF_LAYOUT_FONT_FLAG_SYMBOLIC | QW_PDF_LAYOUT_FONT_FLAG_VERTICAL | \
     QW_PDF_LAYOUT_FONT_FLAG_FALLBACK)

#define QW_PDF_LAYOUT_SOURCE_FLAG_ACTUAL_TEXT (1u << 0)
#define QW_PDF_LAYOUT_SOURCE_FLAG_GLYPHLESS (1u << 1)
#define QW_PDF_LAYOUT_SOURCE_FLAG_WHITESPACE (1u << 2)
#define QW_PDF_LAYOUT_SOURCE_FLAG_UNMAPPED (1u << 3)
#define QW_PDF_LAYOUT_SOURCE_FLAG_SYNTHETIC (1u << 4)
#define QW_PDF_LAYOUT_SOURCE_FLAG_KNOWN \
    (QW_PDF_LAYOUT_SOURCE_FLAG_ACTUAL_TEXT | \
     QW_PDF_LAYOUT_SOURCE_FLAG_GLYPHLESS | \
     QW_PDF_LAYOUT_SOURCE_FLAG_WHITESPACE | \
     QW_PDF_LAYOUT_SOURCE_FLAG_UNMAPPED | \
     QW_PDF_LAYOUT_SOURCE_FLAG_SYNTHETIC)

#define QW_PDF_LAYOUT_GLYPH_FLAG_NO_INK (1u << 0)
#define QW_PDF_LAYOUT_GLYPH_FLAG_CLIPPED (1u << 1)
#define QW_PDF_LAYOUT_GLYPH_FLAG_COMBINING (1u << 2)
#define QW_PDF_LAYOUT_GLYPH_FLAG_LIGATURE (1u << 3)
#define QW_PDF_LAYOUT_GLYPH_FLAG_ZERO_ADVANCE (1u << 4)
#define QW_PDF_LAYOUT_GLYPH_FLAG_UNMAPPED (1u << 5)
#define QW_PDF_LAYOUT_GLYPH_FLAG_SYNTHETIC (1u << 6)
#define QW_PDF_LAYOUT_GLYPH_FLAG_KNOWN \
    (QW_PDF_LAYOUT_GLYPH_FLAG_NO_INK | QW_PDF_LAYOUT_GLYPH_FLAG_CLIPPED | \
     QW_PDF_LAYOUT_GLYPH_FLAG_COMBINING | QW_PDF_LAYOUT_GLYPH_FLAG_LIGATURE | \
     QW_PDF_LAYOUT_GLYPH_FLAG_ZERO_ADVANCE | \
     QW_PDF_LAYOUT_GLYPH_FLAG_UNMAPPED | QW_PDF_LAYOUT_GLYPH_FLAG_SYNTHETIC)

#define QW_PDF_LAYOUT_CLUSTER_FLAG_WHITESPACE (1u << 0)
#define QW_PDF_LAYOUT_CLUSTER_FLAG_LIGATURE (1u << 1)
#define QW_PDF_LAYOUT_CLUSTER_FLAG_COMBINING (1u << 2)
#define QW_PDF_LAYOUT_CLUSTER_FLAG_RTL (1u << 3)
#define QW_PDF_LAYOUT_CLUSTER_FLAG_VERTICAL (1u << 4)
#define QW_PDF_LAYOUT_CLUSTER_FLAG_ACTUAL_TEXT (1u << 5)
#define QW_PDF_LAYOUT_CLUSTER_FLAG_GLYPHLESS (1u << 6)
#define QW_PDF_LAYOUT_CLUSTER_FLAG_UNMAPPED (1u << 7)
#define QW_PDF_LAYOUT_CLUSTER_FLAG_SEMANTIC_ONLY (1u << 8)
#define QW_PDF_LAYOUT_CLUSTER_FLAG_SYNTHETIC (1u << 9)
#define QW_PDF_LAYOUT_CLUSTER_FLAG_KNOWN \
    (QW_PDF_LAYOUT_CLUSTER_FLAG_WHITESPACE | \
     QW_PDF_LAYOUT_CLUSTER_FLAG_LIGATURE | \
     QW_PDF_LAYOUT_CLUSTER_FLAG_COMBINING | \
     QW_PDF_LAYOUT_CLUSTER_FLAG_RTL | \
     QW_PDF_LAYOUT_CLUSTER_FLAG_VERTICAL | \
     QW_PDF_LAYOUT_CLUSTER_FLAG_ACTUAL_TEXT | \
     QW_PDF_LAYOUT_CLUSTER_FLAG_GLYPHLESS | \
     QW_PDF_LAYOUT_CLUSTER_FLAG_UNMAPPED | \
     QW_PDF_LAYOUT_CLUSTER_FLAG_SEMANTIC_ONLY | \
     QW_PDF_LAYOUT_CLUSTER_FLAG_SYNTHETIC)

#define QW_PDF_LAYOUT_INK_UNKNOWN 0u
#define QW_PDF_LAYOUT_INK_EMPTY (1u << 0)
#define QW_PDF_LAYOUT_INK_VALID (1u << 1)
#define QW_PDF_LAYOUT_INK_KNOWN \
    (QW_PDF_LAYOUT_INK_EMPTY | QW_PDF_LAYOUT_INK_VALID)

/* ---- Geometry value types ------------------------------------------------ */

typedef struct QwPdfLayoutPoint {
    double x;
    double y;
} QwPdfLayoutPoint;

typedef struct QwPdfLayoutVector {
    double dx;
    double dy;
} QwPdfLayoutVector;

typedef struct QwPdfLayoutRect {
    double x0;
    double y0;
    double x1;
    double y1;
} QwPdfLayoutRect;

/* PDF six-value affine matrix: x' = a*x + c*y + e, y' = b*x + d*y + f. */
typedef struct QwPdfLayoutMatrix {
    double a;
    double b;
    double c;
    double d;
    double e;
    double f;
} QwPdfLayoutMatrix;

/* Corner order: baseline start, baseline end, baseline end + up, start + up. */
typedef struct QwPdfLayoutQuad {
    QwPdfLayoutPoint corner[4];
} QwPdfLayoutQuad;

/* ---- Configuration and page context -------------------------------------- */

typedef struct QwPdfLayoutPageInfo {
    size_t struct_size;       /* input: sizeof(QwPdfLayoutPageInfo) */
    uint32_t page_index;      /* 0-based */
    uint32_t page_count;
    QwPdfLayoutRect media_box; /* page user space, points */
    QwPdfLayoutRect crop_box;  /* equals media_box when absent */
    int32_t rotation;          /* authored /Rotate: 0, 90, 180 or 270 */
    uint32_t flags;            /* must be 0 */
    double user_unit;          /* /UserUnit, 1.0 by default; not applied here */
} QwPdfLayoutPageInfo;

typedef struct QwPdfLayoutLimits {
    size_t struct_size;       /* zero: defaults; else sizeof(QwPdfLayoutLimits) */
    uint32_t max_scopes;
    uint32_t max_fonts;
    uint32_t max_sources;
    uint32_t max_glyphs;
    uint32_t max_clusters;
    uint32_t max_unicode;
    uint32_t max_form_depth;  /* root scope is depth 0 */
    uint32_t reserved;        /* must be 0 */
    uint64_t max_content_bytes; /* sum over all scopes */
    uint64_t max_string_bytes;  /* sum over all copied names */
} QwPdfLayoutLimits;

/* ---- Immutable snapshot records (pointer-free, fixed width) -------------- */

typedef struct QwPdfLayoutScope {
    uint32_t id;              /* == array index */
    uint32_t parent;          /* NO_SCOPE for the root page content scope */
    QwPdfLayoutScopeKind kind;
    uint32_t depth;           /* 0 for page content, parent.depth + 1 otherwise */
    int64_t object_number;    /* Form XObject stream object; 0 when unknown */
    int64_t generation;
    uint32_t name_offset;     /* into string pool; length 0 means absent */
    uint32_t name_length;
    uint32_t flags;           /* must be 0 */
    uint32_t reserved;
    QwPdfLayoutMatrix form_matrix; /* form/annotation local matrix; identity for page */
    uint64_t content_offset;  /* into snapshot content pool */
    uint64_t content_size;    /* decoded content-stream bytes */
} QwPdfLayoutScope;

typedef struct QwPdfLayoutFont {
    uint32_t id;              /* == array index */
    QwPdfLayoutFontKind kind;
    QwPdfLayoutFontEmbedding embedding;
    QwPdfLayoutFontSource source;
    uint32_t units_per_em;    /* 0 when unknown */
    uint32_t flags;           /* QW_PDF_LAYOUT_FONT_FLAG_* */
    uint32_t resource_name_offset;
    uint32_t resource_name_length;
    uint32_t base_name_offset;
    uint32_t base_name_length;
    uint32_t family_name_offset;
    uint32_t family_name_length;
} QwPdfLayoutFont;

typedef struct QwPdfLayoutSourceChar {
    uint64_t offset;          /* byte offset in scope content */
    uint32_t id;              /* == array index */
    uint32_t scope;           /* NO_SCOPE only for synthetic sources without bytes */
    uint32_t font;            /* NO_FONT when unknown */
    uint32_t code;            /* big-endian numeric code, 0..0xFFFFFFFF */
    uint32_t cid;             /* NO_CID when not applicable */
    uint32_t cluster;         /* owning cluster (derived or validated) */
    uint32_t glyph_first;     /* 0 when glyph_count == 0 */
    uint32_t glyph_count;     /* 0 = glyphless text */
    uint32_t unicode_offset;
    uint32_t unicode_count;   /* 0 = no Unicode mapping */
    uint32_t flags;           /* QW_PDF_LAYOUT_SOURCE_FLAG_* */
    uint32_t span;            /* raw bytes in scope content covering this code */
    QwPdfLayoutMappingSource mapping_source;
    QwPdfLayoutConfidence confidence;
    uint8_t code_bytes[4];    /* decoded code bytes, stream order */
    uint8_t byte_length;      /* 1..4 */
    uint8_t reserved[3];
} QwPdfLayoutSourceChar;

typedef struct QwPdfLayoutGlyph {
    QwPdfLayoutMatrix matrix;       /* em-normalized glyph space -> page space */
    QwPdfLayoutPoint origin;        /* baseline origin in page space */
    QwPdfLayoutVector baseline;     /* unit baseline direction */
    QwPdfLayoutVector advance;      /* pen displacement in page space */
    QwPdfLayoutQuad selection_quad; /* logical selection quad */
    QwPdfLayoutRect ink_bounds;     /* ink envelope; see ink_flags */
    uint64_t offset;                /* == first source offset; 0 if synthetic */
    uint32_t id;                    /* == array index == paint_index */
    uint32_t scope;                 /* == first source scope; NO_SCOPE if synthetic */
    uint32_t font;
    uint32_t code;                  /* code of the first source; 0 if synthetic */
    uint32_t cid;                   /* from the first source; NO_CID if none */
    uint32_t gid;                   /* glyph id in font; NO_GID when unresolved */
    uint32_t cluster;               /* owning cluster */
    uint32_t logical_index;         /* == owning cluster.logical_index */
    uint32_t paint_index;           /* == array index */
    uint32_t source_first;
    uint32_t source_count;          /* 0 = synthetic glyph */
    uint32_t unicode_offset;
    uint32_t unicode_count;
    uint32_t flags;                 /* QW_PDF_LAYOUT_GLYPH_FLAG_* */
    uint32_t ink_flags;             /* QW_PDF_LAYOUT_INK_* */
    uint32_t span;                  /* == first source span; 0 if synthetic */
    QwPdfLayoutMappingSource mapping_source;
    QwPdfLayoutConfidence confidence;
    QwPdfLayoutVisibility visibility;
    QwPdfLayoutWritingMode writing_mode;
    QwPdfLayoutDirection direction;
    uint8_t code_bytes[4];
    uint8_t byte_length;            /* 0 only for synthetic glyph */
    uint8_t reserved[3];
} QwPdfLayoutGlyph;

typedef struct QwPdfLayoutCluster {
    QwPdfLayoutQuad selection_quad;
    QwPdfLayoutRect ink_bounds;
    QwPdfLayoutPoint origin;        /* first glyph origin, or explicit for glyphless */
    QwPdfLayoutVector baseline;
    QwPdfLayoutVector advance;      /* sum of glyph advances, or explicit */
    uint32_t id;                    /* == array index */
    uint32_t logical_index;         /* reading-order ordinal */
    uint32_t paint_index;           /* paint-order ordinal */
    uint32_t unicode_offset;
    uint32_t unicode_count;
    uint32_t source_first;          /* 0 when source_count == 0 */
    uint32_t source_count;
    uint32_t glyph_first;           /* 0 when glyph_count == 0 */
    uint32_t glyph_count;           /* 0 = glyphless text */
    uint32_t flags;                 /* QW_PDF_LAYOUT_CLUSTER_FLAG_* */
    uint32_t ink_flags;
    QwPdfLayoutVisibility visibility;
    QwPdfLayoutWritingMode writing_mode;
    QwPdfLayoutDirection direction;
    QwPdfLayoutMappingSource mapping_source;
    QwPdfLayoutConfidence confidence;
    uint32_t reserved[2];
} QwPdfLayoutCluster;

typedef struct QwPdfLayoutInfo {
    size_t struct_size;       /* filled by qw_pdf_layout_snapshot_info() */
    uint32_t model_version_major;
    uint32_t model_version_minor;
    uint32_t model_version_patch;
    uint32_t abi_version;
    QwPdfLayoutPageInfo page;
    uint32_t scope_count;
    uint32_t font_count;
    uint32_t source_count;
    uint32_t glyph_count;
    uint32_t cluster_count;
    uint32_t unicode_count;
    uint32_t logical_order_count;
    uint32_t paint_order_count;
    uint64_t content_bytes;
    uint64_t string_bytes;
} QwPdfLayoutInfo;

/* ---- Builder inputs ------------------------------------------------------ */

typedef struct QwPdfLayoutScopeDesc {
    QwPdfLayoutScopeKind kind;
    uint32_t parent;          /* NO_SCOPE for the root; else an earlier scope id */
    int64_t object_number;    /* 0 when unknown */
    int64_t generation;
    const char *name;         /* borrowed; copied; NULL for none */
    const uint8_t *content;   /* borrowed; copied; NULL iff content_size == 0 */
    uint64_t content_size;
    QwPdfLayoutMatrix form_matrix;
    uint32_t flags;           /* must be 0 */
    uint32_t reserved;        /* must be 0 */
} QwPdfLayoutScopeDesc;

typedef struct QwPdfLayoutFontDesc {
    QwPdfLayoutFontKind kind;
    QwPdfLayoutFontEmbedding embedding;
    QwPdfLayoutFontSource source;
    uint32_t units_per_em;
    uint32_t flags;
    uint32_t reserved;        /* must be 0 */
    const char *resource_name; /* borrowed; copied; NULL for none */
    const char *base_name;
    const char *family_name;
} QwPdfLayoutFontDesc;

typedef struct QwPdfLayoutSourceDesc {
    uint64_t offset;          /* byte offset in scope content */
    uint32_t scope;
    uint32_t font;
    uint32_t cid;             /* NO_CID when not applicable */
    uint32_t flags;
    uint32_t span;            /* raw bytes covered; >= byte_length; >= 1 */
    uint32_t byte_length;     /* decoded code bytes: 1..4 */
    uint8_t code_bytes[4];    /* decoded bytes, stream order */
    QwPdfLayoutMappingSource mapping_source;
    QwPdfLayoutConfidence confidence;
    const uint32_t *unicode;  /* borrowed; copied */
    uint32_t unicode_count;
    uint32_t cluster;         /* NO_CLUSTER = derive from cluster ranges */
    uint32_t glyph_first;
    uint32_t glyph_count;
} QwPdfLayoutSourceDesc;

typedef struct QwPdfLayoutGlyphDesc {
    QwPdfLayoutMatrix matrix;
    QwPdfLayoutPoint origin;
    QwPdfLayoutVector baseline;
    QwPdfLayoutVector advance;
    QwPdfLayoutQuad selection_quad;
    QwPdfLayoutRect ink_bounds;
    uint64_t offset;          /* source_count == 0 only; else must be 0 */
    uint32_t scope;           /* source_count == 0 only; else must be 0 */
    uint32_t font;
    uint32_t cid;             /* source_count == 0 only; else from first source */
    uint32_t gid;
    uint32_t cluster;         /* NO_CLUSTER = derive from cluster ranges */
    uint32_t logical_index;   /* NO_INDEX = derive from cluster */
    uint32_t paint_index;     /* NO_INDEX = glyph index */
    uint32_t source_first;
    uint32_t source_count;
    uint32_t flags;
    uint32_t ink_flags;
    uint32_t span;            /* source_count == 0 only; else must be 0 */
    uint32_t byte_length;     /* source_count == 0 only; else must be 0 */
    QwPdfLayoutMappingSource mapping_source;
    QwPdfLayoutConfidence confidence;
    QwPdfLayoutVisibility visibility;
    QwPdfLayoutWritingMode writing_mode;
    QwPdfLayoutDirection direction;
    uint8_t code_bytes[4];    /* source_count == 0 only; else ignored */
    const uint32_t *unicode;
    uint32_t unicode_count;
    uint32_t reserved;        /* must be 0 */
} QwPdfLayoutGlyphDesc;

typedef struct QwPdfLayoutClusterDesc {
    QwPdfLayoutQuad selection_quad;
    QwPdfLayoutRect ink_bounds;
    QwPdfLayoutPoint origin;
    QwPdfLayoutVector baseline;
    QwPdfLayoutVector advance;
    uint32_t logical_index;   /* NO_INDEX = cluster index */
    uint32_t paint_index;     /* NO_INDEX = cluster index */
    uint32_t source_first;
    uint32_t source_count;
    uint32_t glyph_first;
    uint32_t glyph_count;
    uint32_t flags;
    uint32_t ink_flags;
    QwPdfLayoutVisibility visibility; /* UNSPECIFIED = aggregate from glyphs */
    QwPdfLayoutWritingMode writing_mode;
    QwPdfLayoutDirection direction;
    QwPdfLayoutMappingSource mapping_source;
    QwPdfLayoutConfidence confidence;
    uint32_t unicode_count;
    uint32_t reserved;        /* must be 0 */
    const uint32_t *unicode;
} QwPdfLayoutClusterDesc;

/* ---- Opaque handles ------------------------------------------------------ */

typedef struct QwPdfLayoutSnapshot QwPdfLayoutSnapshot;
typedef struct QwPdfLayoutBuilder QwPdfLayoutBuilder;

/* ---- Runtime version queries --------------------------------------------- */

QW_API uint32_t qw_pdf_layout_abi_version(void);
QW_API const char *qw_pdf_layout_model_version_string(void);

/* ---- Builder lifecycle --------------------------------------------------- */

/* Fills defaults; NULL returns QW_STATUS_ERR_INVALID_ARGUMENT. */
QW_API QwStatus qw_pdf_layout_limits_init(QwPdfLayoutLimits *limits);

/* Creates a builder for one page. page->struct_size must be sizeof(*page).
 * limits == NULL or limits->struct_size == 0 selects the defaults.
 * On failure *out_builder is NULL and error (when non-NULL) is filled. */
QW_API QwStatus qw_pdf_layout_builder_create(
    const QwPdfLayoutPageInfo *page, const QwPdfLayoutLimits *limits,
    QwPdfLayoutBuilder **out_builder, QwError *error);

/* Safe on NULL. Frees partial state; never returns an error. */
QW_API void qw_pdf_layout_builder_destroy(QwPdfLayoutBuilder *builder);

/* Append one record. out_id may be NULL. On failure the builder latches the
 * error; no partial record is kept. References (scope parent, font ids,
 * source/glyph/cluster indices) must point to records added earlier. */
QW_API QwStatus qw_pdf_layout_builder_add_scope(
    QwPdfLayoutBuilder *builder, const QwPdfLayoutScopeDesc *desc,
    uint32_t *out_id, QwError *error);
QW_API QwStatus qw_pdf_layout_builder_add_font(
    QwPdfLayoutBuilder *builder, const QwPdfLayoutFontDesc *desc,
    uint32_t *out_id, QwError *error);
QW_API QwStatus qw_pdf_layout_builder_add_source(
    QwPdfLayoutBuilder *builder, const QwPdfLayoutSourceDesc *desc,
    uint32_t *out_id, QwError *error);
QW_API QwStatus qw_pdf_layout_builder_add_glyph(
    QwPdfLayoutBuilder *builder, const QwPdfLayoutGlyphDesc *desc,
    uint32_t *out_id, QwError *error);
QW_API QwStatus qw_pdf_layout_builder_add_cluster(
    QwPdfLayoutBuilder *builder, const QwPdfLayoutClusterDesc *desc,
    uint32_t *out_id, QwError *error);

/* Validates cross-record invariants and freezes the immutable snapshot.
 * Consumes the builder on both success and failure. *out_snapshot must be
 * NULL on entry; on failure it stays NULL. Requires at least one cluster
 * (otherwise QW_STATUS_ERR_EMPTY). */
QW_API QwStatus qw_pdf_layout_builder_finish(
    QwPdfLayoutBuilder *builder, QwPdfLayoutSnapshot **out_snapshot,
    QwError *error);

/* ---- Snapshot lifecycle and queries -------------------------------------- */

/* Reference counting; retain(NULL) returns NULL; release(NULL) is a no-op. */
QW_API QwPdfLayoutSnapshot *qw_pdf_layout_snapshot_retain(
    QwPdfLayoutSnapshot *snapshot);
QW_API void qw_pdf_layout_snapshot_release(QwPdfLayoutSnapshot *snapshot);
/* Releases *slot and sets *slot = NULL. Safe for NULL slot or *slot == NULL. */
QW_API void qw_pdf_layout_snapshot_destroy(QwPdfLayoutSnapshot **slot);
/* Current reference count; 0 for NULL. */
QW_API uint32_t qw_pdf_layout_snapshot_refcount(
    const QwPdfLayoutSnapshot *snapshot);

/* Copies version/counts/page context. NULL snapshot or info returns
 * QW_STATUS_ERR_INVALID_ARGUMENT (error code invalid_handle when error given). */
QW_API QwStatus qw_pdf_layout_snapshot_info(
    const QwPdfLayoutSnapshot *snapshot, QwPdfLayoutInfo *out_info);
/* Re-checks the handle and the structural invariants. */
QW_API QwStatus qw_pdf_layout_snapshot_validate(
    const QwPdfLayoutSnapshot *snapshot, QwError *error);

/* All accessors return NULL for a NULL handle or out-of-range index and never
 * return a dangling pointer. Pointers refer to snapshot-owned storage. */
QW_API const QwPdfLayoutPageInfo *qw_pdf_layout_page_info(
    const QwPdfLayoutSnapshot *snapshot);
QW_API const QwPdfLayoutScope *qw_pdf_layout_scope(
    const QwPdfLayoutSnapshot *snapshot, uint32_t index);
QW_API const QwPdfLayoutFont *qw_pdf_layout_font(
    const QwPdfLayoutSnapshot *snapshot, uint32_t index);
QW_API const QwPdfLayoutSourceChar *qw_pdf_layout_source(
    const QwPdfLayoutSnapshot *snapshot, uint32_t index);
QW_API const QwPdfLayoutGlyph *qw_pdf_layout_glyph(
    const QwPdfLayoutSnapshot *snapshot, uint32_t index);
QW_API const QwPdfLayoutCluster *qw_pdf_layout_cluster(
    const QwPdfLayoutSnapshot *snapshot, uint32_t index);

/* Unicode scalar pool / subrange; count may be 0. NULL when out of bounds. */
QW_API const uint32_t *qw_pdf_layout_unicode_pool(
    const QwPdfLayoutSnapshot *snapshot, uint32_t *out_count);
QW_API const uint32_t *qw_pdf_layout_unicode(
    const QwPdfLayoutSnapshot *snapshot, uint32_t offset, uint32_t count);

/* Decoded content bytes of a scope (copied into the snapshot). */
QW_API const uint8_t *qw_pdf_layout_scope_content(
    const QwPdfLayoutSnapshot *snapshot, uint32_t scope, size_t *out_size);
/* Raw source bytes covering a source record: content[offset..offset+span). */
QW_API const uint8_t *qw_pdf_layout_source_bytes(
    const QwPdfLayoutSnapshot *snapshot, uint32_t source, size_t *out_size);

/* NUL-terminated names from the snapshot string pool; NULL when absent.
 * out_length (optional) receives the byte length excluding the NUL. */
QW_API const char *qw_pdf_layout_scope_name(
    const QwPdfLayoutSnapshot *snapshot, uint32_t scope, size_t *out_length);
QW_API const char *qw_pdf_layout_font_resource_name(
    const QwPdfLayoutSnapshot *snapshot, uint32_t font, size_t *out_length);
QW_API const char *qw_pdf_layout_font_base_name(
    const QwPdfLayoutSnapshot *snapshot, uint32_t font, size_t *out_length);
QW_API const char *qw_pdf_layout_font_family_name(
    const QwPdfLayoutSnapshot *snapshot, uint32_t font, size_t *out_length);

/* Order tables: ordinal -> cluster id, or NO_INDEX when out of range. */
QW_API uint32_t qw_pdf_layout_cluster_for_logical(
    const QwPdfLayoutSnapshot *snapshot, uint32_t logical_index);
QW_API uint32_t qw_pdf_layout_cluster_for_paint(
    const QwPdfLayoutSnapshot *snapshot, uint32_t paint_index);

/* ---- Compile-time ABI assertions ----------------------------------------- */

#if defined(__cplusplus)
#define QW_PDF_LAYOUT_STATIC_ASSERT(cond, msg) static_assert(cond, msg)
#define QW_PDF_LAYOUT_ALIGNOF(type) alignof(type)
#else
#define QW_PDF_LAYOUT_STATIC_ASSERT(cond, msg) _Static_assert(cond, msg)
#define QW_PDF_LAYOUT_ALIGNOF(type) _Alignof(type)
#endif

/* Enum representation is fixed to 32 bits (size and alignment) on all
 * supported targets. */
QW_PDF_LAYOUT_STATIC_ASSERT(QW_PDF_LAYOUT_ALIGNOF(QwPdfLayoutScopeKind) == 4u,
                            "QwPdfLayoutScopeKind alignment");
QW_PDF_LAYOUT_STATIC_ASSERT(QW_PDF_LAYOUT_ALIGNOF(QwPdfLayoutFontKind) == 4u,
                            "QwPdfLayoutFontKind alignment");
QW_PDF_LAYOUT_STATIC_ASSERT(
    QW_PDF_LAYOUT_ALIGNOF(QwPdfLayoutFontEmbedding) == 4u,
    "QwPdfLayoutFontEmbedding alignment");
QW_PDF_LAYOUT_STATIC_ASSERT(QW_PDF_LAYOUT_ALIGNOF(QwPdfLayoutFontSource) == 4u,
                            "QwPdfLayoutFontSource alignment");
QW_PDF_LAYOUT_STATIC_ASSERT(
    QW_PDF_LAYOUT_ALIGNOF(QwPdfLayoutMappingSource) == 4u,
    "QwPdfLayoutMappingSource alignment");
QW_PDF_LAYOUT_STATIC_ASSERT(QW_PDF_LAYOUT_ALIGNOF(QwPdfLayoutConfidence) == 4u,
                            "QwPdfLayoutConfidence alignment");
QW_PDF_LAYOUT_STATIC_ASSERT(QW_PDF_LAYOUT_ALIGNOF(QwPdfLayoutVisibility) == 4u,
                            "QwPdfLayoutVisibility alignment");
QW_PDF_LAYOUT_STATIC_ASSERT(QW_PDF_LAYOUT_ALIGNOF(QwPdfLayoutWritingMode) == 4u,
                            "QwPdfLayoutWritingMode alignment");
QW_PDF_LAYOUT_STATIC_ASSERT(QW_PDF_LAYOUT_ALIGNOF(QwPdfLayoutDirection) == 4u,
                            "QwPdfLayoutDirection alignment");
QW_PDF_LAYOUT_STATIC_ASSERT(sizeof(QwPdfLayoutScopeKind) == 4u,
                            "QwPdfLayoutScopeKind must be 4 bytes");
QW_PDF_LAYOUT_STATIC_ASSERT(sizeof(QwPdfLayoutFontKind) == 4u,
                            "QwPdfLayoutFontKind must be 4 bytes");
QW_PDF_LAYOUT_STATIC_ASSERT(sizeof(QwPdfLayoutFontEmbedding) == 4u,
                            "QwPdfLayoutFontEmbedding must be 4 bytes");
QW_PDF_LAYOUT_STATIC_ASSERT(sizeof(QwPdfLayoutFontSource) == 4u,
                            "QwPdfLayoutFontSource must be 4 bytes");
QW_PDF_LAYOUT_STATIC_ASSERT(sizeof(QwPdfLayoutMappingSource) == 4u,
                            "QwPdfLayoutMappingSource must be 4 bytes");
QW_PDF_LAYOUT_STATIC_ASSERT(sizeof(QwPdfLayoutConfidence) == 4u,
                            "QwPdfLayoutConfidence must be 4 bytes");
QW_PDF_LAYOUT_STATIC_ASSERT(sizeof(QwPdfLayoutVisibility) == 4u,
                            "QwPdfLayoutVisibility must be 4 bytes");
QW_PDF_LAYOUT_STATIC_ASSERT(sizeof(QwPdfLayoutWritingMode) == 4u,
                            "QwPdfLayoutWritingMode must be 4 bytes");
QW_PDF_LAYOUT_STATIC_ASSERT(sizeof(QwPdfLayoutDirection) == 4u,
                            "QwPdfLayoutDirection must be 4 bytes");

QW_PDF_LAYOUT_STATIC_ASSERT(sizeof(QwPdfLayoutPoint) == 16u,
                            "QwPdfLayoutPoint ABI");
QW_PDF_LAYOUT_STATIC_ASSERT(sizeof(QwPdfLayoutVector) == 16u,
                            "QwPdfLayoutVector ABI");
QW_PDF_LAYOUT_STATIC_ASSERT(sizeof(QwPdfLayoutRect) == 32u,
                            "QwPdfLayoutRect ABI");
QW_PDF_LAYOUT_STATIC_ASSERT(sizeof(QwPdfLayoutMatrix) == 48u,
                            "QwPdfLayoutMatrix ABI");
QW_PDF_LAYOUT_STATIC_ASSERT(sizeof(QwPdfLayoutQuad) == 64u,
                            "QwPdfLayoutQuad ABI");
QW_PDF_LAYOUT_STATIC_ASSERT(QW_PDF_LAYOUT_ALIGNOF(QwPdfLayoutPoint) == 8u,
                            "QwPdfLayoutPoint alignment");
QW_PDF_LAYOUT_STATIC_ASSERT(QW_PDF_LAYOUT_ALIGNOF(QwPdfLayoutVector) == 8u,
                            "QwPdfLayoutVector alignment");
QW_PDF_LAYOUT_STATIC_ASSERT(QW_PDF_LAYOUT_ALIGNOF(QwPdfLayoutRect) == 8u,
                            "QwPdfLayoutRect alignment");
QW_PDF_LAYOUT_STATIC_ASSERT(QW_PDF_LAYOUT_ALIGNOF(QwPdfLayoutMatrix) == 8u,
                            "QwPdfLayoutMatrix alignment");
QW_PDF_LAYOUT_STATIC_ASSERT(QW_PDF_LAYOUT_ALIGNOF(QwPdfLayoutQuad) == 8u,
                            "QwPdfLayoutQuad alignment");

QW_PDF_LAYOUT_STATIC_ASSERT(sizeof(QwPdfLayoutScope) == 112u,
                            "QwPdfLayoutScope ABI size");
QW_PDF_LAYOUT_STATIC_ASSERT(QW_PDF_LAYOUT_ALIGNOF(QwPdfLayoutScope) == 8u,
                            "QwPdfLayoutScope alignment");
QW_PDF_LAYOUT_STATIC_ASSERT(offsetof(QwPdfLayoutScope, parent) == 4u,
                            "QwPdfLayoutScope.parent ABI offset");
QW_PDF_LAYOUT_STATIC_ASSERT(offsetof(QwPdfLayoutScope, kind) == 8u,
                            "QwPdfLayoutScope.kind ABI offset");
QW_PDF_LAYOUT_STATIC_ASSERT(offsetof(QwPdfLayoutScope, object_number) == 16u,
                            "QwPdfLayoutScope.object_number ABI offset");
QW_PDF_LAYOUT_STATIC_ASSERT(offsetof(QwPdfLayoutScope, form_matrix) == 48u,
                            "QwPdfLayoutScope.form_matrix ABI offset");
QW_PDF_LAYOUT_STATIC_ASSERT(offsetof(QwPdfLayoutScope, content_offset) == 96u,
                            "QwPdfLayoutScope.content_offset ABI offset");
QW_PDF_LAYOUT_STATIC_ASSERT(offsetof(QwPdfLayoutScope, content_size) == 104u,
                            "QwPdfLayoutScope.content_size ABI offset");

QW_PDF_LAYOUT_STATIC_ASSERT(sizeof(QwPdfLayoutFont) == 48u,
                            "QwPdfLayoutFont ABI size");
QW_PDF_LAYOUT_STATIC_ASSERT(QW_PDF_LAYOUT_ALIGNOF(QwPdfLayoutFont) == 4u,
                            "QwPdfLayoutFont alignment");
QW_PDF_LAYOUT_STATIC_ASSERT(offsetof(QwPdfLayoutFont, base_name_offset) == 32u,
                            "QwPdfLayoutFont.base_name_offset ABI offset");

QW_PDF_LAYOUT_STATIC_ASSERT(sizeof(QwPdfLayoutSourceChar) == 72u,
                            "QwPdfLayoutSourceChar ABI size");
QW_PDF_LAYOUT_STATIC_ASSERT(QW_PDF_LAYOUT_ALIGNOF(QwPdfLayoutSourceChar) == 8u,
                            "QwPdfLayoutSourceChar alignment");
QW_PDF_LAYOUT_STATIC_ASSERT(offsetof(QwPdfLayoutSourceChar, id) == 8u,
                            "QwPdfLayoutSourceChar.id ABI offset");
QW_PDF_LAYOUT_STATIC_ASSERT(offsetof(QwPdfLayoutSourceChar, code) == 20u,
                            "QwPdfLayoutSourceChar.code ABI offset");
QW_PDF_LAYOUT_STATIC_ASSERT(
    offsetof(QwPdfLayoutSourceChar, mapping_source) == 56u,
    "QwPdfLayoutSourceChar.mapping_source ABI offset");
QW_PDF_LAYOUT_STATIC_ASSERT(offsetof(QwPdfLayoutSourceChar, code_bytes) == 64u,
                            "QwPdfLayoutSourceChar.code_bytes ABI offset");

QW_PDF_LAYOUT_STATIC_ASSERT(sizeof(QwPdfLayoutGlyph) == 296u,
                            "QwPdfLayoutGlyph ABI size");
QW_PDF_LAYOUT_STATIC_ASSERT(QW_PDF_LAYOUT_ALIGNOF(QwPdfLayoutGlyph) == 8u,
                            "QwPdfLayoutGlyph alignment");
QW_PDF_LAYOUT_STATIC_ASSERT(offsetof(QwPdfLayoutGlyph, origin) == 48u,
                            "QwPdfLayoutGlyph.origin ABI offset");
QW_PDF_LAYOUT_STATIC_ASSERT(offsetof(QwPdfLayoutGlyph, selection_quad) == 96u,
                            "QwPdfLayoutGlyph.selection_quad ABI offset");
QW_PDF_LAYOUT_STATIC_ASSERT(offsetof(QwPdfLayoutGlyph, offset) == 192u,
                            "QwPdfLayoutGlyph.offset ABI offset");
QW_PDF_LAYOUT_STATIC_ASSERT(offsetof(QwPdfLayoutGlyph, code_bytes) == 284u,
                            "QwPdfLayoutGlyph.code_bytes ABI offset");

QW_PDF_LAYOUT_STATIC_ASSERT(sizeof(QwPdfLayoutCluster) == 216u,
                            "QwPdfLayoutCluster ABI size");
QW_PDF_LAYOUT_STATIC_ASSERT(QW_PDF_LAYOUT_ALIGNOF(QwPdfLayoutCluster) == 8u,
                            "QwPdfLayoutCluster alignment");
QW_PDF_LAYOUT_STATIC_ASSERT(offsetof(QwPdfLayoutCluster, origin) == 96u,
                            "QwPdfLayoutCluster.origin ABI offset");
QW_PDF_LAYOUT_STATIC_ASSERT(offsetof(QwPdfLayoutCluster, id) == 144u,
                            "QwPdfLayoutCluster.id ABI offset");
QW_PDF_LAYOUT_STATIC_ASSERT(offsetof(QwPdfLayoutCluster, visibility) == 188u,
                            "QwPdfLayoutCluster.visibility ABI offset");

#if defined(_WIN64) || defined(_M_X64) || defined(__x86_64__) || \
    defined(__aarch64__) || defined(_M_ARM64)
/* Structs carrying size_t / pointers: asserted for the supported 64-bit ABI. */
QW_PDF_LAYOUT_STATIC_ASSERT(sizeof(void *) == 8u,
                            "layout ABI assumes 64-bit pointers");
QW_PDF_LAYOUT_STATIC_ASSERT(sizeof(QwPdfLayoutPageInfo) == 96u,
                            "QwPdfLayoutPageInfo ABI size");
QW_PDF_LAYOUT_STATIC_ASSERT(QW_PDF_LAYOUT_ALIGNOF(QwPdfLayoutPageInfo) == 8u,
                            "QwPdfLayoutPageInfo alignment");
QW_PDF_LAYOUT_STATIC_ASSERT(offsetof(QwPdfLayoutPageInfo, media_box) == 16u,
                            "QwPdfLayoutPageInfo.media_box ABI offset");
QW_PDF_LAYOUT_STATIC_ASSERT(offsetof(QwPdfLayoutPageInfo, rotation) == 80u,
                            "QwPdfLayoutPageInfo.rotation ABI offset");
QW_PDF_LAYOUT_STATIC_ASSERT(offsetof(QwPdfLayoutPageInfo, user_unit) == 88u,
                            "QwPdfLayoutPageInfo.user_unit ABI offset");
QW_PDF_LAYOUT_STATIC_ASSERT(sizeof(QwPdfLayoutLimits) == 56u,
                            "QwPdfLayoutLimits ABI size");
QW_PDF_LAYOUT_STATIC_ASSERT(QW_PDF_LAYOUT_ALIGNOF(QwPdfLayoutLimits) == 8u,
                            "QwPdfLayoutLimits alignment");
QW_PDF_LAYOUT_STATIC_ASSERT(offsetof(QwPdfLayoutLimits, max_content_bytes) == 40u,
                            "QwPdfLayoutLimits.max_content_bytes ABI offset");
QW_PDF_LAYOUT_STATIC_ASSERT(offsetof(QwPdfLayoutLimits, max_string_bytes) == 48u,
                            "QwPdfLayoutLimits.max_string_bytes ABI offset");
QW_PDF_LAYOUT_STATIC_ASSERT(sizeof(QwPdfLayoutInfo) == 168u,
                            "QwPdfLayoutInfo ABI size");
QW_PDF_LAYOUT_STATIC_ASSERT(QW_PDF_LAYOUT_ALIGNOF(QwPdfLayoutInfo) == 8u,
                            "QwPdfLayoutInfo alignment");
QW_PDF_LAYOUT_STATIC_ASSERT(offsetof(QwPdfLayoutInfo, page) == 24u,
                            "QwPdfLayoutInfo.page ABI offset");
QW_PDF_LAYOUT_STATIC_ASSERT(offsetof(QwPdfLayoutInfo, scope_count) == 120u,
                            "QwPdfLayoutInfo.scope_count ABI offset");
QW_PDF_LAYOUT_STATIC_ASSERT(offsetof(QwPdfLayoutInfo, content_bytes) == 152u,
                            "QwPdfLayoutInfo.content_bytes ABI offset");
QW_PDF_LAYOUT_STATIC_ASSERT(offsetof(QwPdfLayoutInfo, string_bytes) == 160u,
                            "QwPdfLayoutInfo.string_bytes ABI offset");
QW_PDF_LAYOUT_STATIC_ASSERT(sizeof(QwPdfLayoutScopeDesc) == 104u,
                            "QwPdfLayoutScopeDesc ABI size");
QW_PDF_LAYOUT_STATIC_ASSERT(QW_PDF_LAYOUT_ALIGNOF(QwPdfLayoutScopeDesc) == 8u,
                            "QwPdfLayoutScopeDesc alignment");
QW_PDF_LAYOUT_STATIC_ASSERT(offsetof(QwPdfLayoutScopeDesc, content) == 32u,
                            "QwPdfLayoutScopeDesc.content ABI offset");
QW_PDF_LAYOUT_STATIC_ASSERT(sizeof(QwPdfLayoutFontDesc) == 48u,
                            "QwPdfLayoutFontDesc ABI size");
QW_PDF_LAYOUT_STATIC_ASSERT(QW_PDF_LAYOUT_ALIGNOF(QwPdfLayoutFontDesc) == 8u,
                            "QwPdfLayoutFontDesc alignment");
QW_PDF_LAYOUT_STATIC_ASSERT(offsetof(QwPdfLayoutFontDesc, resource_name) == 24u,
                            "QwPdfLayoutFontDesc.resource_name ABI offset");
QW_PDF_LAYOUT_STATIC_ASSERT(sizeof(QwPdfLayoutSourceDesc) == 72u,
                            "QwPdfLayoutSourceDesc ABI size");
QW_PDF_LAYOUT_STATIC_ASSERT(QW_PDF_LAYOUT_ALIGNOF(QwPdfLayoutSourceDesc) == 8u,
                            "QwPdfLayoutSourceDesc alignment");
QW_PDF_LAYOUT_STATIC_ASSERT(offsetof(QwPdfLayoutSourceDesc, unicode) == 48u,
                            "QwPdfLayoutSourceDesc.unicode ABI offset");
QW_PDF_LAYOUT_STATIC_ASSERT(sizeof(QwPdfLayoutGlyphDesc) == 296u,
                            "QwPdfLayoutGlyphDesc ABI size");
QW_PDF_LAYOUT_STATIC_ASSERT(QW_PDF_LAYOUT_ALIGNOF(QwPdfLayoutGlyphDesc) == 8u,
                            "QwPdfLayoutGlyphDesc alignment");
QW_PDF_LAYOUT_STATIC_ASSERT(offsetof(QwPdfLayoutGlyphDesc, offset) == 192u,
                            "QwPdfLayoutGlyphDesc.offset ABI offset");
QW_PDF_LAYOUT_STATIC_ASSERT(offsetof(QwPdfLayoutGlyphDesc, unicode) == 280u,
                            "QwPdfLayoutGlyphDesc.unicode ABI offset");
QW_PDF_LAYOUT_STATIC_ASSERT(sizeof(QwPdfLayoutClusterDesc) == 216u,
                            "QwPdfLayoutClusterDesc ABI size");
QW_PDF_LAYOUT_STATIC_ASSERT(QW_PDF_LAYOUT_ALIGNOF(QwPdfLayoutClusterDesc) == 8u,
                            "QwPdfLayoutClusterDesc alignment");
QW_PDF_LAYOUT_STATIC_ASSERT(
    offsetof(QwPdfLayoutClusterDesc, logical_index) == 144u,
    "QwPdfLayoutClusterDesc.logical_index ABI offset");
QW_PDF_LAYOUT_STATIC_ASSERT(offsetof(QwPdfLayoutClusterDesc, unicode) == 208u,
                            "QwPdfLayoutClusterDesc.unicode ABI offset");
#endif

#undef QW_PDF_LAYOUT_STATIC_ASSERT
#undef QW_PDF_LAYOUT_ALIGNOF

/* ---- Field request rules (layout) -------------------------------------------- */

/*
 * Only the layout model edits declarations in include/quirewise/pdf/. Producer
 * modules and later consumers request fields as follows:
 *  1. Send the layout-model maintainer a concrete module implementation branch
 *     (or patch) that needs the field, plus a machine-readable sample (same
 *     schema as tests/data/layout/page-sample.json), the expected values and
 *     the hand-computable derivation. Do not edit the public headers yourself.
 *  2. The layout model checks whether existing fields already express the need
 *     (for example source offsets/spans, mapping_source/confidence, ink_flags,
 *     visibility or flags). If a new field is required, the layout model owns
 *     the declaration, validation rule, ABI assertion, sample and version bump.
 *  3. Additive API functions or new enum values that do not change any
 *     struct layout bump QW_PDF_LAYOUT_MODEL_VERSION_MINOR only. Any change
 *     to a public struct field/offset/size or to a field's meaning bumps
 *     QW_PDF_LAYOUT_ABI_VERSION and QW_PDF_LAYOUT_MODEL_VERSION_MAJOR and is
 *     recorded in the public ABI change list in docs/layout-model.md.
 *  4. Until accepted, the module keeps private data outside the public model.
 *     No compatibility layer, alias field or dual representation is added.
 */

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_PDF_PDF_LAYOUT_H */
