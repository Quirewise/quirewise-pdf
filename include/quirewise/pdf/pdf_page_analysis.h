#ifndef QUIREWISE_PDF_PDF_PAGE_ANALYSIS_H
#define QUIREWISE_PDF_PDF_PAGE_ANALYSIS_H

/*
 * Quirewise::Pdf - page content analysis: hidden text, duplicates, optional
 * content, scan/mixed classification, structure-tree checks and logical copy.
 *
 * This is the page analysis extension of the semantic layer (pdf_semantic.h). It is
 * an additive public contract: it does not modify the layout model
 * (pdf_layout.h), the PDF model (pdf_model.h), the semantic declarations
 * (pdf_semantic.h) or the legacy qw_pdf_extract_text* entry points.
 *
 * What the analysis is
 * --------------------
 * qw_pdf_analyze_page() runs the semantic extraction (text snapshot plus
 * the real source-image inventory; no synthetic glyph images and no image
 * pixel decoding), then re-walks the page content and every invoked Form
 * XObject to attach paint state to each text cluster and to classify the page:
 *
 * - Text visibility: layout visibility (Tr 3/7 -> INVISIBLE, unresolved font ->
 *   UNKNOWN, whitespace -> BLANK) is refined with the effective paint state:
 *   text render mode, fill/stroke colours against the detected background,
 *   fill/stroke alpha, page/CropBox/clip geometry, hidden optional-content
 *   layers and later opaque paint that covers the text. Each hidden reason is
 *   recorded separately; a cluster that is only "unknown" is never reported as
 *   hidden and a hidden cluster is never folded into visible ink.
 * - Duplicate and overlay detection: non-blank clusters with the same
 *   effective text (including /ActualText) AND the same place are grouped.
 *   "Same place" means a nearby origin, overlapping selection-quad boxes and a
 *   compatible baseline direction, so identical text at different positions is
 *   not a duplicate. A group mixing visible and hidden members is a double text
 *   layer; a group of visible members is a real overlap and is kept; a group of
 *   hidden members is a hidden duplicate. Groups are per layout cluster (the layout pass emits
 *   one cluster per character for simple fonts), so a doubled word produces
 *   several two-member groups. Nothing is deleted from the layout snapshot or from
 *   the semantic extraction image inventory.
 * - Hidden OCR layer: hidden text on a page that also carries real source
 *   images (in particular a page-covering image) is reported as hidden OCR
 *   text. It stays searchable through the explicit copy masks and is never
 *   painted (the hidden text layer adds no ink; this is verified with pixels).
 *   No OCR engine is involved and no resolution or text is invented from
 *   image pixels.
 * - Page class: EMPTY, VECTOR_ONLY, IMAGE_ONLY, VISIBLE_TEXT_ONLY,
 *   VISIBLE_TEXT_AND_IMAGE, HIDDEN_TEXT_ONLY, HIDDEN_TEXT_AND_IMAGE,
 *   WHITESPACE_TEXT_ONLY or UNRECOGNIZED. "SCAN_CANDIDATE" is a geometric
 *   heuristic (a visible real image covers at least 80% of the visible page
 *   area); it does not claim that the image is a scan and never reads pixels.
 *   A page with only whitespace clusters and no visible image/vector paint is
 *   WHITESPACE_TEXT_ONLY; a page with a whitespace text layer and a visible
 *   image is IMAGE_ONLY (HAS_BLANK_TEXT is still set).
 * - Structure tree: the page's structure elements (plus their ancestors in
 *   the structure tree), marked-content IDs (MCIDs), ParentTree mapping the
 *   content order, and structure-level or marked-content /ActualText are
 *   compared with the page content. Untagged pages
 *   and conflicting structure trees are reported separately; conflicts are
 *   listed with stable tokens and MCID/object identity. Structural problems
 *   never abort the analysis and never remove text or images.
 * - Logical copy: copy masks select visible, hidden, OCR, unknown and blank
 *   text, plus the searchable and complete text layers. Copy follows layout
 *   logical order and applies /ActualText substitution once per span. Line
 *   breaks and reading order belong to the reading-order layer; this module
 *   provides the per-class text stream and the cluster/line geometry for text
 *   interaction and reading order.
 *
 * What the analysis is not
 * ------------------------
 * It does not rasterise, decode images, create synthetic glyph images, run an
 * OCR engine, invent Unicode for unmapped codes or rewrite layout clusters. It is
 * an explicit opt-in call: qw_pdf_view_page_info() and the SDK content-flag
 * fast path are untouched and never invoke it.
 *
 * Coordinates and units follow the layout model: page user space in PDF points, y up, after
 * the content CTM and Form local matrices; /Rotate, /CropBox and /UserUnit are
 * taken from the page_info. The visible page area is
 * MediaBox intersect CropBox (CropBox equals MediaBox when absent), further
 * intersected with the active clipping path when it can be determined.
 *
 * Ownership and lifetime
 * - `arena` is scratch for mapping handles, decoded Form streams and temporary
 *   tables; it may be destroyed after the call returns. The returned analysis
 *   owns the semantic result and copies of every record, string, conflict,
 *   duplicate group, copy buffer and diagnostic.
 * - Release with qw_pdf_page_analysis_destroy() (NULL is safe).
 * - Accessors return borrowed pointers valid until the analysis is destroyed.
 *   qw_pdf_page_analysis_semantic()/_layout() expose the owned semantic
 *   extraction result and layout snapshot; qw_pdf_page_analysis_layout() is NULL
 *   when the page has no text clusters.
 * - Failure is atomic: on error *out_analysis is NULL and `error` (when given)
 *   carries the first stable token. Pages with no text and no images succeed
 *   with an EMPTY classification.
 *
 * Versioning: add this module under its own version/ABI below. The semantic
 * extraction contract (1.0.0/ABI 1), the layout model (1.0.0/ABI 1), the PDF
 * model (2.0.0/ABI 2) and the legacy extraction declarations are unchanged.
 * The view text layer owns the final public-header consolidation; the
 * shared-library ABI work owns the final export/ABI list.
 */

#include <stddef.h>
#include <stdint.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf_layout.h"
#include "quirewise/pdf/pdf_model.h"
#include "quirewise/pdf/pdf_semantic.h"

#ifdef __cplusplus
extern "C" {
#endif

#define QW_PDF_PAGE_ANALYSIS_MODEL_VERSION_MAJOR 1u
#define QW_PDF_PAGE_ANALYSIS_MODEL_VERSION_MINOR 0u
#define QW_PDF_PAGE_ANALYSIS_MODEL_VERSION_PATCH 0u
#define QW_PDF_PAGE_ANALYSIS_ABI_VERSION 1u

/* Error tokens owned by this module (layout, reader and semantic tokens are
 * propagated). */
#define QW_PDF_PAGE_ANALYSIS_ERROR_INVALID_ARGUMENT "pdf/page/invalid_argument"
#define QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY "pdf/page/out_of_memory"
#define QW_PDF_PAGE_ANALYSIS_ERROR_LIMIT "pdf/page/limit"
#define QW_PDF_PAGE_ANALYSIS_ERROR_INTERNAL "pdf/page/internal"

/* Warning tokens emitted by this module (reader, layout and semantic warnings
 * are propagated into the analysis diagnostics as well). */
#define QW_PDF_PAGE_ANALYSIS_WARN_MARKED_UNBALANCED "pdf/page/marked_content_unbalanced"
#define QW_PDF_PAGE_ANALYSIS_WARN_ACTUALTEXT_INVALID "pdf/page/actualtext_invalid"
#define QW_PDF_PAGE_ANALYSIS_WARN_STRUCTURE_LIMIT "pdf/page/structure_limit"
#define QW_PDF_PAGE_ANALYSIS_WARN_SCOPE_MISMATCH "pdf/page/scope_mismatch"
#define QW_PDF_PAGE_ANALYSIS_WARN_CONTENT_INCOMPLETE "pdf/page/content_incomplete"

/* Sentinel for "no MCID" / "no structure element" / "no ActualText span". */
#define QW_PDF_PAGE_ANALYSIS_NO_MCID 0xFFFFFFFFu
#define QW_PDF_PAGE_ANALYSIS_NO_INDEX 0xFFFFFFFFu

/* ---- Primary page content class ----------------------------------------- */

typedef enum QwPdfPageClass {
    QW_PDF_PAGE_CLASS_EMPTY = 1,          /* no text, no images, no paint */
    QW_PDF_PAGE_CLASS_VECTOR_ONLY = 2,    /* no text/images; vector paint only */
    QW_PDF_PAGE_CLASS_IMAGE_ONLY = 3,     /* real images, no non-blank text */
    QW_PDF_PAGE_CLASS_VISIBLE_TEXT_ONLY = 4, /* visible text, no real images */
    QW_PDF_PAGE_CLASS_VISIBLE_TEXT_AND_IMAGE = 5, /* visible text + real image */
    QW_PDF_PAGE_CLASS_HIDDEN_TEXT_ONLY = 6, /* only hidden/unknown text, no images */
    QW_PDF_PAGE_CLASS_HIDDEN_TEXT_AND_IMAGE = 7, /* hidden text + real image */
    QW_PDF_PAGE_CLASS_WHITESPACE_TEXT_ONLY = 8, /* only whitespace clusters */
    QW_PDF_PAGE_CLASS_UNRECOGNIZED = 9    /* text layer that cannot be classified */
} QwPdfPageClass;

/* Page class confidence:
 *   HIGH    - class follows from deterministic evidence only;
 *   MEDIUM  - class depends on a heuristic (contrast, tiny size, covering
 *             paint, image coverage);
 *   LOW     - analysis was incomplete or unknown visibility dominates. */
typedef enum QwPdfPageClassConfidence {
    QW_PDF_PAGE_CONFIDENCE_HIGH = 1,
    QW_PDF_PAGE_CONFIDENCE_MEDIUM = 2,
    QW_PDF_PAGE_CONFIDENCE_LOW = 3
} QwPdfPageClassConfidence;

/* Effective cluster visibility (refines layout). */
typedef enum QwPdfAnalysisVisibility {
    QW_PDF_ANALYSIS_VISIBILITY_UNKNOWN = 1,
    QW_PDF_ANALYSIS_VISIBILITY_VISIBLE = 2,
    QW_PDF_ANALYSIS_VISIBILITY_HIDDEN = 3,
    QW_PDF_ANALYSIS_VISIBILITY_BLANK = 4
} QwPdfAnalysisVisibility;

/* Logical copy class of one cluster. Whitespace clusters inherit the class of
 * the nearest non-blank cluster so spaces travel with their text layer. */
typedef enum QwPdfCopyClass {
    QW_PDF_COPY_CLASS_BLANK = 0,   /* whitespace only */
    QW_PDF_COPY_CLASS_VISIBLE = 1, /* visible text */
    QW_PDF_COPY_CLASS_HIDDEN = 2,  /* hidden non-OCR text */
    QW_PDF_COPY_CLASS_OCR = 3,     /* hidden OCR text layer */
    QW_PDF_COPY_CLASS_UNKNOWN = 4  /* visibility unknown */
} QwPdfCopyClass;

/* Copy mask bits for qw_pdf_page_analysis_copy(). The mask selects clusters by
 * their copy class (and includes ActualText replacement for selected clusters).
 * QW_PDF_COPY_MASK_SEARCHABLE covers visible plus hidden OCR text.
 * QW_PDF_COPY_MASK_ALL covers every class including unknown and blank. */
#define QW_PDF_COPY_MASK_VISIBLE (1u << 0)
#define QW_PDF_COPY_MASK_HIDDEN (1u << 1)
#define QW_PDF_COPY_MASK_OCR (1u << 2)
#define QW_PDF_COPY_MASK_UNKNOWN (1u << 3)
#define QW_PDF_COPY_MASK_BLANK (1u << 4)
#define QW_PDF_COPY_MASK_SEARCHABLE \
    (QW_PDF_COPY_MASK_VISIBLE | QW_PDF_COPY_MASK_OCR)
#define QW_PDF_COPY_MASK_ALL (0x1Fu)

/* ---- Reasons recorded on a cluster (never folded into geometry) -------- */

#define QW_PDF_HIDDEN_REASON_RENDER_MODE (1u << 0) /* Tr 3 (invisible) or Tr 7 (clip) */
#define QW_PDF_HIDDEN_REASON_SEMANTIC_ONLY (1u << 1) /* SEMANTIC_ONLY (not painted) */
#define QW_PDF_HIDDEN_REASON_ALPHA_ZERO (1u << 2)   /* all active paint channels alpha 0 */
#define QW_PDF_HIDDEN_REASON_PAINT_MATCHES_BACKGROUND (1u << 3) /* white / near-bg */
#define QW_PDF_HIDDEN_REASON_OUT_OF_PAGE (1u << 4)  /* outside MediaBox */
#define QW_PDF_HIDDEN_REASON_OUTSIDE_CROP_BOX (1u << 5) /* outside CropBox */
#define QW_PDF_HIDDEN_REASON_CLIPPED_OUT (1u << 6)  /* outside active clip */
#define QW_PDF_HIDDEN_REASON_LAYER_OFF (1u << 7)    /* hidden /OC layer (default config) */
#define QW_PDF_HIDDEN_REASON_ZERO_SIZE (1u << 8)    /* degenerate text matrix */
#define QW_PDF_HIDDEN_REASON_TINY_SIZE (1u << 9)    /* em size below 0.5 pt */
#define QW_PDF_HIDDEN_REASON_COVERED (1u << 10)     /* later opaque paint covers text */
#define QW_PDF_HIDDEN_REASON_FONT_UNRESOLVED (1u << 11) /* UNKNOWN: no font */
#define QW_PDF_HIDDEN_REASON_COLOR_UNKNOWN (1u << 12)   /* colour space not evaluated */

/* Per-cluster analysis flags. */
#define QW_PDF_CLUSTER_FLAG_HAS_ACTUAL_TEXT (1u << 0)
#define QW_PDF_CLUSTER_FLAG_ARTIFACT (1u << 1)
#define QW_PDF_CLUSTER_FLAG_TAGGED (1u << 2)
#define QW_PDF_CLUSTER_FLAG_TAGGED_HIDDEN (1u << 3)
#define QW_PDF_CLUSTER_FLAG_DUPLICATE_MEMBER (1u << 4)
#define QW_PDF_CLUSTER_FLAG_OCR_CLASS (1u << 5)
#define QW_PDF_CLUSTER_FLAG_PARTIALLY_OUTSIDE_VIEW (1u << 6)
#define QW_PDF_CLUSTER_FLAG_PARTIALLY_CLIPPED (1u << 7)
#define QW_PDF_CLUSTER_FLAG_PARTIALLY_COVERED (1u << 8)
#define QW_PDF_CLUSTER_FLAG_COLOR_UNKNOWN (1u << 9)
#define QW_PDF_CLUSTER_FLAG_CLIP_APPROXIMATED (1u << 10)
#define QW_PDF_CLUSTER_FLAG_UNMAPPED (1u << 11)
#define QW_PDF_CLUSTER_FLAG_GLYPHLESS (1u << 12)
#define QW_PDF_CLUSTER_FLAG_BLANK (1u << 13)
#define QW_PDF_CLUSTER_FLAG_TYPE3 (1u << 14)
#define QW_PDF_CLUSTER_FLAG_UNTAGGED_CONTENT (1u << 15)

/* Page-level evidence flags. */
#define QW_PDF_PAGE_FLAG_HAS_TEXT_LAYER (1u << 0)
#define QW_PDF_PAGE_FLAG_HAS_VISIBLE_TEXT (1u << 1)
#define QW_PDF_PAGE_FLAG_HAS_HIDDEN_TEXT (1u << 2)
#define QW_PDF_PAGE_FLAG_HAS_UNKNOWN_TEXT (1u << 3)
#define QW_PDF_PAGE_FLAG_HAS_REAL_IMAGES (1u << 4)
#define QW_PDF_PAGE_FLAG_HAS_PAGE_COVERING_IMAGE (1u << 5)
#define QW_PDF_PAGE_FLAG_SCAN_CANDIDATE (1u << 6)
#define QW_PDF_PAGE_FLAG_HIDDEN_OCR_LAYER (1u << 7)
#define QW_PDF_PAGE_FLAG_DOUBLE_TEXT_LAYER (1u << 8)
#define QW_PDF_PAGE_FLAG_HAS_VISIBLE_OVERLAP (1u << 9)
#define QW_PDF_PAGE_FLAG_HAS_HIDDEN_DUPLICATE_GROUP (1u << 10)
#define QW_PDF_PAGE_FLAG_HAS_BLANK_TEXT (1u << 11)
#define QW_PDF_PAGE_FLAG_HAS_ACTUAL_TEXT (1u << 12)
#define QW_PDF_PAGE_FLAG_HAS_MARKED_CONTENT (1u << 13)
#define QW_PDF_PAGE_FLAG_HAS_STRUCTURE_TREE (1u << 14)
#define QW_PDF_PAGE_FLAG_PAGE_TAGGED (1u << 15)
#define QW_PDF_PAGE_FLAG_UNTAGGED (1u << 16)
#define QW_PDF_PAGE_FLAG_STRUCTURE_VALID (1u << 17)
#define QW_PDF_PAGE_FLAG_STRUCTURE_CONFLICT (1u << 18)
#define QW_PDF_PAGE_FLAG_HAS_ARTIFACTS (1u << 19)
#define QW_PDF_PAGE_FLAG_HAS_CLOSED_LAYER_TEXT (1u << 20)
#define QW_PDF_PAGE_FLAG_HAS_WHITE_OR_BG_TEXT (1u << 21)
#define QW_PDF_PAGE_FLAG_HAS_OUT_OF_PAGE_TEXT (1u << 22)
#define QW_PDF_PAGE_FLAG_HAS_OUTSIDE_CROP_TEXT (1u << 23)
#define QW_PDF_PAGE_FLAG_HAS_CLIPPED_TEXT (1u << 24)
#define QW_PDF_PAGE_FLAG_HAS_TINY_OR_ZERO_SIZE_TEXT (1u << 25)
#define QW_PDF_PAGE_FLAG_HAS_TRANSPARENT_TEXT (1u << 26)
#define QW_PDF_PAGE_FLAG_HAS_COVERED_TEXT (1u << 27)
#define QW_PDF_PAGE_FLAG_HAS_TYPE3_TEXT (1u << 28)
#define QW_PDF_PAGE_FLAG_HAS_UNMAPPED_TEXT (1u << 29)
#define QW_PDF_PAGE_FLAG_HAS_VECTOR_PAINT (1u << 30)

/* Secondary quality/limitation flags. */
#define QW_PDF_PAGE_FLAG2_ANALYSIS_INCOMPLETE (1u << 0)
#define QW_PDF_PAGE_FLAG2_CLASS_HEURISTIC (1u << 1)
#define QW_PDF_PAGE_FLAG2_STRUCTURE_TRUNCATED (1u << 2)
#define QW_PDF_PAGE_FLAG2_OC_PARTIAL (1u << 3)
#define QW_PDF_PAGE_FLAG2_COLOR_UNKNOWN_PRESENT (1u << 4)
#define QW_PDF_PAGE_FLAG2_CLIP_APPROXIMATED (1u << 5)

/* Certainty of a hidden/unknown classification on one cluster. */
typedef enum QwPdfAnalysisCertainty {
    QW_PDF_ANALYSIS_CERTAINTY_NONE = 0,
    QW_PDF_ANALYSIS_CERTAINTY_CERTAIN = 1,
    QW_PDF_ANALYSIS_CERTAINTY_LIKELY = 2
} QwPdfAnalysisCertainty;

/* Duplicate group kind. */
typedef enum QwPdfDuplicateKind {
    QW_PDF_DUPLICATE_NONE = 0,
    QW_PDF_DUPLICATE_HIDDEN_PAIR = 1,   /* same text/place: visible + hidden */
    QW_PDF_DUPLICATE_HIDDEN_ONLY = 2,   /* same text/place: all hidden */
    QW_PDF_DUPLICATE_VISIBLE_OVERLAP = 3 /* same text/place: all visible */
} QwPdfDuplicateKind;

/* Source of an ActualText span. */
#define QW_PDF_ACTUAL_TEXT_FLAG_MARKED_CONTENT (1u << 0)
#define QW_PDF_ACTUAL_TEXT_FLAG_STRUCTURE_ELEMENT (1u << 1)
#define QW_PDF_ACTUAL_TEXT_FLAG_ASSIGNED (1u << 2) /* covers >= 1 layout cluster */

/* ---- Records ------------------------------------------------------------- */

typedef struct QwPdfClusterAnalysis {
    uint32_t cluster_id;       /* layout cluster id */
    uint32_t paint_index;      /* layout paint index */
    uint32_t logical_index;    /* layout logical index */
    QwPdfLayoutVisibility layout_visibility; /* layout visibility, unchanged */
    QwPdfAnalysisVisibility visibility;      /* effective visibility */
    QwPdfCopyClass copy_class;               /* logical copy class */
    uint32_t visibility_reasons; /* QW_PDF_HIDDEN_REASON_* */
    uint32_t cluster_flags;      /* QW_PDF_CLUSTER_FLAG_* */
    uint32_t duplicate_group;    /* 1-based duplicate group, 0 = none */
    uint32_t duplicate_kind;     /* QwPdfDuplicateKind of that group */
    uint32_t render_mode;        /* Tr 0..7, or NO_INDEX when unknown */
    uint32_t mcid;               /* MCID or QW_PDF_PAGE_ANALYSIS_NO_MCID */
    uint32_t actual_text_span;   /* 1-based ActualText span, 0 = none */
    uint32_t struct_element;     /* 1-based structure element, 0 = none */
    uint32_t fill_rgb;           /* 0x00RRGGBB effective fill colour */
    uint32_t stroke_rgb;         /* 0x00RRGGBB effective stroke colour */
    uint32_t hidden_certainty;   /* QwPdfAnalysisCertainty */
    uint32_t reserved;
    double fill_alpha;           /* ExtGState /ca in effect (default 1) */
    double stroke_alpha;         /* ExtGState /CA in effect (default 1) */
    double effective_em_size;    /* page-space em size in points */
    double view_coverage;        /* 0..1 area inside view (crop/media/clip) */
    double media_coverage;       /* 0..1 area inside MediaBox */
    double clip_coverage;        /* 0..1 area inside active clip (0 if none) */
} QwPdfClusterAnalysis;

typedef struct QwPdfActualTextSpan {
    uint32_t scope;            /* layout scope of the marked-content sequence */
    uint32_t mcid;             /* QW_PDF_PAGE_ANALYSIS_NO_MCID when absent */
    uint32_t source_flags;     /* QW_PDF_ACTUAL_TEXT_FLAG_* */
    uint32_t cluster_count;    /* clusters whose substitution uses this span */
    uint32_t struct_element;   /* 1-based element for structure ActualText, else 0 */
    uint32_t reserved;
    uint64_t content_start;    /* scope content range (marked content only) */
    uint64_t content_end;
    const char *tag;           /* marked-content tag or structure /S; may be NULL */
    const char *text;          /* UTF-8 replacement text (never NULL) */
} QwPdfActualTextSpan;

typedef struct QwPdfStructElement {
    uint32_t ordinal;          /* 1-based, structure-tree DFS order */
    uint32_t parent;           /* 1-based parent ordinal, 0 = root */
    uint32_t depth;            /* 0 for direct children of StructTreeRoot */
    uint32_t flags;            /* QW_PDF_ELEMENT_FLAG_* */
    uint32_t mcid_offset;      /* into element_mcid flat array */
    uint32_t mcid_count;
    int64_t object_number;
    int64_t generation;
    const char *tag;           /* /S name; NULL when missing */
    const char *actual_text;   /* structure /ActualText; NULL when absent */
} QwPdfStructElement;

#define QW_PDF_ELEMENT_FLAG_FROM_PARENT_TREE (1u << 0)
#define QW_PDF_ELEMENT_FLAG_HAS_ACTUAL_TEXT (1u << 1)
#define QW_PDF_ELEMENT_FLAG_HIDDEN_CONTENT (1u << 2)
#define QW_PDF_ELEMENT_FLAG_MISSING_TAG (1u << 3)
#define QW_PDF_ELEMENT_FLAG_TAGGED_HIDDEN (1u << 4)

typedef struct QwPdfMcidInfo {
    uint32_t mcid;
    uint32_t content_occurrences; /* marked-content sequences with this MCID */
    uint32_t cluster_count;       /* layout clusters under this MCID (all scopes) */
    uint32_t visible_count;
    uint32_t hidden_count;
    uint32_t unknown_count;
    uint32_t struct_element;      /* 1-based element (first), 0 = none */
    uint32_t struct_element_count;
    uint32_t flags;               /* QW_PDF_MCID_FLAG_* */
} QwPdfMcidInfo;

#define QW_PDF_MCID_FLAG_IN_CONTENT (1u << 0)
#define QW_PDF_MCID_FLAG_IN_STRUCTURE (1u << 1)
#define QW_PDF_MCID_FLAG_DUPLICATE_CONTENT (1u << 2)
#define QW_PDF_MCID_FLAG_DUPLICATE_STRUCT (1u << 3)
#define QW_PDF_MCID_FLAG_MISSING_IN_CONTENT (1u << 4)
#define QW_PDF_MCID_FLAG_UNTAGGED (1u << 5)
#define QW_PDF_MCID_FLAG_PARENT_MISMATCH (1u << 6)
#define QW_PDF_MCID_FLAG_HIDDEN_CONTENT (1u << 7)
#define QW_PDF_MCID_FLAG_ACTUAL_TEXT (1u << 8)

typedef enum QwPdfStructConflictKind {
    QW_PDF_STRUCT_CONFLICT_MCID_DUPLICATE_STRUCT = 1,
    QW_PDF_STRUCT_CONFLICT_MCID_DUPLICATE_CONTENT = 2,
    QW_PDF_STRUCT_CONFLICT_MCID_MISSING_IN_CONTENT = 3,
    QW_PDF_STRUCT_CONFLICT_MCID_UNTAGGED = 4,
    QW_PDF_STRUCT_CONFLICT_PARENT_TREE_MISSING = 5,
    QW_PDF_STRUCT_CONFLICT_PARENT_ENTRY_MISSING = 6,
    QW_PDF_STRUCT_CONFLICT_PARENT_MISMATCH = 7,
    QW_PDF_STRUCT_CONFLICT_PAGE_STRUCT_PARENTS_MISSING = 8,
    QW_PDF_STRUCT_CONFLICT_MCID_WITHOUT_STRUCTURE = 9,
    QW_PDF_STRUCT_CONFLICT_ELEMENT_MISSING_TAG = 10,
    QW_PDF_STRUCT_CONFLICT_KID_INVALID = 11,
    QW_PDF_STRUCT_CONFLICT_CYCLE = 12,
    QW_PDF_STRUCT_CONFLICT_DEPTH_LIMIT = 13,
    QW_PDF_STRUCT_CONFLICT_TAGGED_HIDDEN_CONTENT = 14,
    QW_PDF_STRUCT_CONFLICT_ACTUALTEXT_CONFLICT = 15,
    QW_PDF_STRUCT_CONFLICT_ACTUALTEXT_INVALID = 16
} QwPdfStructConflictKind;

#define QW_PDF_STRUCT_CONFLICT_CODE_DUPLICATE_STRUCT "pdf/struct/mcid_duplicate_struct"
#define QW_PDF_STRUCT_CONFLICT_CODE_DUPLICATE_CONTENT "pdf/struct/mcid_duplicate_content"
#define QW_PDF_STRUCT_CONFLICT_CODE_MISSING_IN_CONTENT "pdf/struct/mcid_missing_in_content"
#define QW_PDF_STRUCT_CONFLICT_CODE_UNTAGGED "pdf/struct/mcid_untagged"
#define QW_PDF_STRUCT_CONFLICT_CODE_PARENT_TREE_MISSING "pdf/struct/parent_tree_missing"
#define QW_PDF_STRUCT_CONFLICT_CODE_PARENT_ENTRY_MISSING "pdf/struct/parent_entry_missing"
#define QW_PDF_STRUCT_CONFLICT_CODE_PARENT_MISMATCH "pdf/struct/parent_mismatch"
#define QW_PDF_STRUCT_CONFLICT_CODE_PAGE_STRUCT_PARENTS_MISSING "pdf/struct/page_struct_parents_missing"
#define QW_PDF_STRUCT_CONFLICT_CODE_MCID_WITHOUT_STRUCTURE "pdf/struct/mcid_without_structure"
#define QW_PDF_STRUCT_CONFLICT_CODE_ELEMENT_MISSING_TAG "pdf/struct/element_missing_tag"
#define QW_PDF_STRUCT_CONFLICT_CODE_KID_INVALID "pdf/struct/kid_invalid"
#define QW_PDF_STRUCT_CONFLICT_CODE_CYCLE "pdf/struct/cycle"
#define QW_PDF_STRUCT_CONFLICT_CODE_DEPTH_LIMIT "pdf/struct/depth_limit"
#define QW_PDF_STRUCT_CONFLICT_CODE_TAGGED_HIDDEN_CONTENT "pdf/struct/tagged_hidden_content"
#define QW_PDF_STRUCT_CONFLICT_CODE_ACTUALTEXT_CONFLICT "pdf/struct/actualtext_conflict"
#define QW_PDF_STRUCT_CONFLICT_CODE_ACTUALTEXT_INVALID "pdf/struct/actualtext_invalid"

typedef struct QwPdfStructConflict {
    QwPdfStructConflictKind kind;
    uint32_t page_index;
    uint32_t mcid;             /* QW_PDF_PAGE_ANALYSIS_NO_MCID when not MCID-specific */
    uint32_t scope;            /* layout scope when relevant */
    uint32_t reserved;
    int64_t object_number;     /* structure element / marked content object when known */
    const char *code;          /* stable token above */
    const char *detail;        /* human-readable, ASCII; never NULL */
} QwPdfStructConflict;

typedef struct QwPdfDuplicateGroup {
    uint32_t group_id;         /* 1-based */
    uint32_t kind;             /* QwPdfDuplicateKind */
    uint32_t member_count;
    uint32_t visible_count;
    uint32_t hidden_count;
    uint32_t first_cluster;    /* layout cluster id of the first member */
    uint32_t last_cluster;     /* layout cluster id of the last member */
    uint32_t reserved;
    QwPdfLayoutRect bbox;      /* envelope of member selection quads */
    const char *text;          /* UTF-8 text of the first member (may be "") */
} QwPdfDuplicateGroup;

typedef struct QwPdfPageAnalysisInfo {
    size_t struct_size;        /* input: sizeof(QwPdfPageAnalysisInfo) */
    uint32_t model_version_major;
    uint32_t model_version_minor;
    uint32_t model_version_patch;
    uint32_t abi_version;
    uint32_t page_index;
    uint32_t page_count;
    QwPdfPageClass page_class;
    QwPdfPageClassConfidence confidence;
    uint32_t flags;            /* QW_PDF_PAGE_FLAG_* */
    uint32_t flags2;           /* QW_PDF_PAGE_FLAG2_* */
    uint32_t cluster_count;
    uint32_t visible_cluster_count;
    uint32_t hidden_cluster_count;
    uint32_t unknown_cluster_count;
    uint32_t blank_cluster_count;
    uint32_t unmapped_cluster_count;
    uint32_t glyphless_cluster_count;
    uint32_t type3_cluster_count;
    uint32_t tr_hidden_cluster_count;
    uint32_t color_hidden_cluster_count;
    uint32_t alpha_hidden_cluster_count;
    uint32_t geometry_hidden_cluster_count;
    uint32_t layer_hidden_cluster_count;
    uint32_t covered_hidden_cluster_count;
    uint32_t tiny_or_zero_cluster_count;
    uint32_t visible_overlap_cluster_count; /* members of visible overlap groups */
    uint32_t hidden_duplicate_cluster_count; /* members of hidden duplicate groups */
    uint32_t duplicate_group_count;
    uint32_t actual_text_span_count;
    uint32_t marked_content_count;
    uint32_t mcid_count;
    uint32_t struct_element_count;
    uint32_t conflict_count;
    uint32_t image_count;      /* semantic extraction real source-image paints (all layers) */
    uint32_t page_covering_image_count; /* visible images covering >=80% view */
    uint32_t visible_text_bytes;    /* copy mask VISIBLE */
    uint32_t hidden_text_bytes;     /* copy mask HIDDEN (non-OCR hidden) */
    uint32_t ocr_text_bytes;        /* copy mask OCR */
    uint32_t unknown_text_bytes;    /* copy mask UNKNOWN */
    uint32_t searchable_text_bytes; /* copy mask SEARCHABLE (visible + OCR) */
    uint32_t all_text_bytes;        /* copy mask ALL */
    double page_image_coverage; /* 0..1, max visible image area inside view */
    uint32_t diagnostic_count; /* same as qw_pdf_page_analysis_diagnostic_count */
} QwPdfPageAnalysisInfo;

typedef struct QwPdfPageAnalysis QwPdfPageAnalysis;

/* ---- Entry point and lifecycle ------------------------------------------ */

/*
 * Analyzes one page of `document`. `flags` accepts 0 or
 * QW_PDF_TEXT_SKIP_GLYPH_IMAGES (forwarded to the semantic extraction, which
 * never creates synthetic glyph images); any other bit is rejected with
 * QW_STATUS_ERR_INVALID_ARGUMENT. `report` is optional: warnings from the
 * semantic extraction and from this module are appended to it and copied into
 * the analysis diagnostics.
 *
 * Returns QW_STATUS_OK with *out_analysis set for every readable page. On
 * failure *out_analysis is NULL and `error` (when given) holds the first
 * stable token.
 */
QW_API int qw_pdf_analyze_page(QwPdfDocument *document, const QwPdfPage *page,
                               QwArena *arena, unsigned flags, QwReport *report,
                               QwPdfPageAnalysis **out_analysis,
                               QwError *error);

/* Releases the analysis and everything it owns; NULL is safe. */
QW_API void qw_pdf_page_analysis_destroy(QwPdfPageAnalysis *analysis);

/* Fills *out_info. Returns QW_STATUS_ERR_INVALID_ARGUMENT for NULL args. */
QW_API QwStatus qw_pdf_page_analysis_info(
    const QwPdfPageAnalysis *analysis, QwPdfPageAnalysisInfo *out_info);

/* Borrowed semantic result / layout snapshot owned by the analysis. */
QW_API const QwPdfSemanticResult *qw_pdf_page_analysis_semantic(
    const QwPdfPageAnalysis *analysis);
QW_API const QwPdfLayoutSnapshot *qw_pdf_page_analysis_layout(
    const QwPdfPageAnalysis *analysis);
/* Borrowed real source images from the semantic result. */
QW_API size_t qw_pdf_page_analysis_image_count(
    const QwPdfPageAnalysis *analysis);
QW_API const QwPdfSemanticImage *qw_pdf_page_analysis_image(
    const QwPdfPageAnalysis *analysis, size_t index);

/* Per-cluster analysis in cluster-id order. */
QW_API size_t qw_pdf_page_analysis_cluster_count(
    const QwPdfPageAnalysis *analysis);
QW_API const QwPdfClusterAnalysis *qw_pdf_page_analysis_cluster(
    const QwPdfPageAnalysis *analysis, size_t index);

/* /ActualText spans in emission order; `text` is always non-NULL. */
QW_API size_t qw_pdf_page_analysis_actual_text_count(
    const QwPdfPageAnalysis *analysis);
QW_API const QwPdfActualTextSpan *qw_pdf_page_analysis_actual_text(
    const QwPdfPageAnalysis *analysis, size_t index);

/* Structure elements referencing this page, in structure-tree DFS order. */
QW_API size_t qw_pdf_page_analysis_struct_element_count(
    const QwPdfPageAnalysis *analysis);
QW_API const QwPdfStructElement *qw_pdf_page_analysis_struct_element(
    const QwPdfPageAnalysis *analysis, size_t index);
/* Referenced MCIDs of one element; NULL/0 when out of range. */
QW_API const uint32_t *qw_pdf_page_analysis_element_mcids(
    const QwPdfPageAnalysis *analysis, size_t element_index,
    uint32_t *out_count);

/* MCID table sorted by MCID. */
QW_API size_t qw_pdf_page_analysis_mcid_count(
    const QwPdfPageAnalysis *analysis);
QW_API const QwPdfMcidInfo *qw_pdf_page_analysis_mcid(
    const QwPdfPageAnalysis *analysis, size_t index);

/* Structure-tree conflicts in detection order. */
QW_API size_t qw_pdf_page_analysis_conflict_count(
    const QwPdfPageAnalysis *analysis);
QW_API const QwPdfStructConflict *qw_pdf_page_analysis_conflict(
    const QwPdfPageAnalysis *analysis, size_t index);

/* Duplicate/overlay groups (1-based group ids match cluster.duplicate_group). */
QW_API size_t qw_pdf_page_analysis_duplicate_group_count(
    const QwPdfPageAnalysis *analysis);
QW_API const QwPdfDuplicateGroup *qw_pdf_page_analysis_duplicate_group(
    const QwPdfPageAnalysis *analysis, size_t index);

/*
 * Logical copy for `copy_mask` (QW_PDF_COPY_MASK_*). Returns a borrowed UTF-8
 * buffer (NUL-terminated; *out_bytes receives the byte length excluding NUL)
 * valid until the analysis is destroyed. *out_text is never NULL on success;
 * an empty selection yields "". Unknown bits in `copy_mask` are ignored.
 * Order is layout logical order; /ActualText replaces its covered clusters once;
 * whitespace clusters contribute U+0020 when their inherited class is
 * selected; unmapped clusters contribute no characters.
 */
QW_API QwStatus qw_pdf_page_analysis_copy(
    const QwPdfPageAnalysis *analysis, unsigned copy_mask,
    const char **out_text, size_t *out_bytes);

/* Diagnostics (semantic warnings followed by page analysis warnings), emission order. */
QW_API size_t qw_pdf_page_analysis_diagnostic_count(
    const QwPdfPageAnalysis *analysis);
QW_API const QwWarning *qw_pdf_page_analysis_diagnostic(
    const QwPdfPageAnalysis *analysis, size_t index);

/* Runtime version queries. */
QW_API uint32_t qw_pdf_page_analysis_abi_version(void);
QW_API const char *qw_pdf_page_analysis_model_version_string(void);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_PDF_PDF_PAGE_ANALYSIS_H */
