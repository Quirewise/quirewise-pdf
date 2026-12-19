#ifndef QW_PDF_PAGE_ANALYSIS_INTERNAL_H
#define QW_PDF_PAGE_ANALYSIS_INTERNAL_H

/*
 * T13 page analysis internals: shared scratch records, the opaque result
 * layout and the module entry points. Not installed API.
 *
 * Pipeline:
 *   1. qw_pdf_extract_semantic()  T08 semantic layer (K1 text snapshot + real
 *                                 source image inventory; no synthetic glyph
 *                                 images, no image pixel decoding).
 *   2. t13_scan_page()            re-walks page + Form content; records per-show
 *                                 text paint state, clip, background fills,
 *                                 image paints, marked content, /ActualText and
 *                                 MCIDs.
 *   3. t13_structure_analyze()    parses StructTreeRoot /ParentTree, appends
 *                                 page structure elements, structure ActualText
 *                                 and structural conflicts; compares content
 *                                 MCIDs.
 *   4. t13_classify_clusters()    refines K1 visibility per cluster (render
 *                                 mode, alpha, colour/background, geometry,
 *                                 layers, coverage), links MCID/element/ActualText.
 *   5. t13_finalize_mcids()       builds the MCID table and tagged-hidden
 *                                 conflicts.
 *   6. t13_detect_duplicates()    same-text/same-place groups; double layers and
 *                                 visible overlaps, without deleting anything.
 *   7. t13_build_summary()        page class/flags, copy masks and info.
 */

#include <stddef.h>
#include <stdint.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf_model.h"
#include "quirewise/pdf/pdf_page_analysis.h"
#include "quirewise/pdf/pdf_semantic.h"

#ifdef __cplusplus
extern "C" {
#endif

#define T13_MAX_FORM_DEPTH 32u
#define T13_MAX_SCOPE_COUNT (T13_MAX_FORM_DEPTH + 1u)
#define T13_MAX_OPERANDS 64u
#define T13_MAX_MARKED_DEPTH 64u
#define T13_MAX_GFX_STACK 32u
#define T13_MAX_STRUCT_DEPTH 64u
#define T13_MAX_STRUCT_VISITS 4096u
#define T13_MAX_MCID 65535u
#define T13_MAX_CONFLICTS 4096u
#define T13_MAX_ACTUAL 4096u
#define T13_MAX_DUPLICATE_GROUPS 4096u

#define T13_NO_MCID QW_PDF_PAGE_ANALYSIS_NO_MCID
#define T13_NO_INDEX QW_PDF_PAGE_ANALYSIS_NO_INDEX

/* Heuristic thresholds (documented in the public header / evidence). */
#define T13_TINY_EM_PT 0.5      /* em size below this -> TINY_SIZE (LIKELY) */
#define T13_EM_ZERO_EPS 1e-6    /* em size at/below this -> ZERO_SIZE */
#define T13_BG_MATCH_EPS 0.08   /* per-channel distance treated as background */
#define T13_BG_MATCH_BYTE 20    /* 0.08 * 255 = 20.4, rounded down */
#define T13_SCAN_COVERAGE 0.80  /* page-covering image heuristic */
#define T13_COVER_PARTIAL 0.5   /* coverage flagged as partial cover */
#define T13_COVER_FULL 0.99     /* coverage treated as fully covered */
#define T13_ALPHA_OPAQUE 0.99   /* alpha treated as opaque */
#define T13_GEO_EPS 1e-9
#define T13_DUP_ORIGIN_PT 0.5   /* same-place origin tolerance */
#define T13_DUP_CORNER_PT 1.0   /* same-place quad corner tolerance */

/* ---- Scan-time scratch records (arena-owned) ----------------------------- */

typedef struct T13TextSpan {
    uint32_t scope;          /* K1 scope index */
    uint64_t start;          /* raw string-token span in scope content */
    uint64_t end;
    uint32_t paint_seq;      /* global paint order at the show operator */
    uint32_t render_mode;    /* Tr 0..7 (T13_NO_INDEX when out of range) */
    uint32_t fill_rgb;       /* 0x00RRGGBB */
    uint32_t stroke_rgb;
    uint32_t fill_known;     /* 1 when the fill colour space was evaluated */
    uint32_t stroke_known;
    uint32_t oc_hidden;      /* 1 when the active /OC state hides the text */
    uint32_t mcid;           /* innermost MCID or T13_NO_MCID */
    uint32_t actual_span;    /* 1-based innermost BDC ActualText span, 0 none */
    uint32_t artifact;       /* 1 inside an /Artifact marked-content sequence */
    int32_t clip_valid;      /* 1 when a clipping path is active */
    int32_t clip_approx;     /* 1 when the clip rectangle over-approximates */
    double clip_x0, clip_y0, clip_x1, clip_y1;
    double fill_alpha;
    double stroke_alpha;
} T13TextSpan;

typedef struct T13ActualSpan {
    uint32_t scope;
    uint32_t mcid;
    uint32_t source_flags;   /* QW_PDF_ACTUAL_TEXT_FLAG_MARKED_CONTENT */
    uint64_t content_start;
    uint64_t content_end;
    char *tag;               /* arena string or NULL */
    char *text;              /* arena string (never NULL) */
} T13ActualSpan;

typedef struct T13McidOcc {
    uint32_t scope;
    uint32_t mcid;
    uint64_t start;
    uint64_t end;
    char *tag;               /* arena string or NULL */
} T13McidOcc;

typedef struct T13FillPaint {
    uint32_t paint_seq;
    QwPdfLayoutRect bbox;    /* page space axis-aligned box of the filled path */
    uint32_t rgb;            /* 0x00RRGGBB */
    uint32_t known;
    double alpha;
} T13FillPaint;

typedef struct T13ImagePaint {
    uint32_t paint_seq;
    QwPdfLayoutRect bbox;    /* page space envelope of the image unit square */
    double alpha;
    uint32_t visible;        /* 0 when painted inside a hidden /OC layer */
} T13ImagePaint;

typedef struct T13ScanScope {
    const uint8_t *content;
    size_t size;
    int64_t object_number;
    int64_t generation;
} T13ScanScope;

typedef struct T13Scan {
    QwPdfDocument *document;
    const QwPdfPage *page;
    QwArena *arena;
    T13ScanScope scopes[T13_MAX_SCOPE_COUNT];
    uint32_t scope_count;
    T13TextSpan *texts;
    size_t text_count;
    size_t text_cap;
    T13ActualSpan *actuals;
    size_t actual_count;
    size_t actual_cap;
    T13McidOcc *mcids;
    size_t mcid_count;
    size_t mcid_cap;
    T13FillPaint *fills;
    size_t fill_count;
    size_t fill_cap;
    T13ImagePaint *images;
    size_t image_count;
    size_t image_cap;
    uint32_t paint_seq;
    uint32_t marked_content_count;
    uint32_t actual_invalid;
    int vector_paint;
    int incomplete;
    int clip_approx_seen;
    int oc_partial;
} T13Scan;

/* ---- Opaque result layout (malloc-owned) --------------------------------- */

struct QwPdfPageAnalysis {
    QwPdfPageAnalysisInfo info;
    QwPdfSemanticResult *semantic;
    const QwPdfLayoutSnapshot *layout;
    QwPdfClusterAnalysis *clusters;
    size_t cluster_count;
    QwPdfActualTextSpan *actual;
    size_t actual_count;
    size_t actual_cap;
    QwPdfStructElement *elements;
    size_t element_count;
    size_t element_cap;
    uint32_t *element_mcids;
    size_t element_mcid_count;
    size_t element_mcid_cap;
    uint32_t *element_actual_span; /* 1-based actual span index, 0 = none */
    uint8_t *mcid_parent_mismatch; /* indexed by MCID (0..T13_MAX_MCID) */
    QwPdfMcidInfo *mcids;
    size_t mcid_count;
    size_t mcid_cap;
    QwPdfStructConflict *conflicts;
    size_t conflict_count;
    size_t conflict_cap;
    QwPdfDuplicateGroup *groups;
    size_t group_count;
    size_t group_cap;
    char **strings;          /* every malloc-owned string, freed on destroy */
    size_t string_count;
    size_t string_cap;
    char *copy_text[32];
    size_t copy_bytes[32];
    QwWarning *diagnostics;
    size_t diagnostic_count;
    /* Internal per-cluster links (not public). */
    uint32_t *cluster_actual;        /* 1-based result ActualText span */
    uint32_t *cluster_scan_span;     /* index into T13Scan.texts or NO_INDEX */
    uint8_t *cluster_effective_class; /* copy class incl. inherited blank class */
    /* Page-level geometry and structure summary. */
    QwPdfLayoutRect media_box;
    QwPdfLayoutRect crop_box;
    double view_area;
    int media_valid;
    int structure_tree;
    int page_tagged;
    int structure_truncated;
};

/* ---- Shared helpers (pdf_page_analysis.c) -------------------------------- */

char *t13_result_strdup(QwPdfPageAnalysis *result, const char *text);
int t13_result_add_actual(QwPdfPageAnalysis *result,
                          const QwPdfActualTextSpan *span);
int t13_result_add_element(QwPdfPageAnalysis *result,
                           const QwPdfStructElement *element,
                           uint32_t *out_index);
int t13_result_add_element_mcid(QwPdfPageAnalysis *result, uint32_t mcid);
int t13_result_add_mcid(QwPdfPageAnalysis *result,
                        const QwPdfMcidInfo *info);
int t13_result_add_conflict(QwPdfPageAnalysis *result,
                            const QwPdfStructConflict *conflict,
                            const char *detail);
int t13_result_add_group(QwPdfPageAnalysis *result,
                         const QwPdfDuplicateGroup *group);
void t13_result_destroy_internal(QwPdfPageAnalysis *result);

/* Arena helpers used by the scan and structure modules. */
void *t13_arena_grow(QwArena *arena, void *old, size_t *capacity,
                     size_t element_size, size_t count, int *failed);
char *t13_arena_strdup(QwArena *arena, const char *text);

/* Decodes one PDF text string (already unescaped bytes): UTF-16BE with BOM,
 * UTF-8 with BOM, or PDFDocEncoding. Invalid UTF-16BE/UTF-8 is rejected and
 * *out_valid is 0. */
char *t13_decode_text(QwArena *arena, const uint8_t *data, size_t size,
                      int *out_valid);

/* Geometry: clip a convex quad against an axis-aligned rectangle and return
 * the intersection area. */
double t13_quad_rect_area(const QwPdfLayoutQuad *quad,
                          const QwPdfLayoutRect *rect);
double t13_quad_area(const QwPdfLayoutQuad *quad);
void t13_quad_bounds(const QwPdfLayoutQuad *quad, QwPdfLayoutRect *out);
int t13_rect_valid(const QwPdfLayoutRect *rect);
int t13_rect_contains_point(const QwPdfLayoutRect *rect, double x, double y);
double t13_rect_intersection_area(const QwPdfLayoutRect *a,
                                  const QwPdfLayoutRect *b);

/* ---- Module entry points ------------------------------------------------- */

int t13_scan_page(QwPdfDocument *document, const QwPdfPage *page,
                  QwArena *arena, T13Scan *scan, QwReport *report,
                  QwError *error);
void t13_scan_init(T13Scan *scan, QwPdfDocument *document,
                   const QwPdfPage *page, QwArena *arena);

int t13_structure_analyze(QwPdfPageAnalysis *result, QwPdfDocument *document,
                          const QwPdfPage *page, uint32_t page_index,
                          QwArena *arena, QwReport *report,
                          const T13Scan *scan, QwError *error);

int t13_classify_clusters(QwPdfPageAnalysis *result, const T13Scan *scan,
                          QwArena *arena, QwReport *report, QwError *error);

int t13_finalize_mcids(QwPdfPageAnalysis *result, const T13Scan *scan,
                       QwArena *arena, uint32_t page_index, QwError *error);

int t13_detect_duplicates(QwPdfPageAnalysis *result, const T13Scan *scan,
                          QwArena *arena, QwError *error);

int t13_build_summary(QwPdfPageAnalysis *result, const T13Scan *scan,
                      QwArena *arena, QwError *error);
int t13_build_copy(QwPdfPageAnalysis *result, QwArena *arena, QwError *error);

#ifdef __cplusplus
}
#endif

#endif /* QW_PDF_PAGE_ANALYSIS_INTERNAL_H */
