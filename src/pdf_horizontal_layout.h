#ifndef QUIREWISE_PDF_HORIZONTAL_LAYOUT_H
#define QUIREWISE_PDF_HORIZONTAL_LAYOUT_H

/*
 * T07/T09 K1 layout producer: text advance and geometry (private).
 *
 * qw_pdf_layout_build_page() interprets one page's decoded content stream and
 * every Form XObject it paints (local /Matrix, own /Resources) with the K3
 * horizontal text state machine (pdf_text_state.h), T04's source-character
 * mapping engine (decode_token: codes, CIDs/GIDs, Unicode, raw source spans)
 * and T07's effective width resolution (pdf_horizontal_metrics.h).  It emits a
 * complete K1 snapshot through the public builder in pdf_layout.h:
 *
 *   - one source per decoded code (raw offset/span, code bytes, CID, Unicode,
 *     mapping source/confidence, glyph range);
 *   - one glyph per non-whitespace code (em-normalized matrix, origin, unit
 *     baseline, page advance, selection quad, ink envelope, GID, visibility);
 *   - one cluster per code (glyphless BLANK for Unicode whitespace; T10 will
 *     merge ligatures/marks and T14 will reorder reading order).
 *
 * Geometry (K1 coordinates) is page user space, y up, after the content CTM
 * and Form local matrices; /Rotate, /CropBox and /UserUnit are reported in
 * page_info and never baked into glyph matrices (T09/T11 own them).
 *
 * Each character code is advanced exactly once, by
 * qw_pdf_text_state_advance(); rendering/branch decisions never move the pen.
 * The legacy qw_pdf_extract_text* implementation in pdf_text_font.c uses the
 * same advance and width helpers, so there is one horizontal advance model.
 *
 * Ownership: `arena` is scratch for T04 mapping handles and decoded tokens and
 * must outlive the call; the returned snapshot is self-contained and owns
 * copies of every record/byte/string.  A page with no text yields
 * QW_STATUS_ERR_EMPTY (error code pdf/layout/empty) and *out_snapshot == NULL,
 * matching qw_pdf_layout_builder_finish().
 *
 * Vertical writing (T09, WMode 1 / Identity-V / embedded WMode-1 CMap):
 * the text rendering matrix still maps em glyph space to page user space
 * with translation at the glyph's horizontal (outline) origin; the vertical
 * origin (pen) is the trace origin and the pen advances along the text-space
 * y axis by ty = (w1y/1000)*Tfs + Tc + Tw (no Th).  W2/DW2 supply w1y and the
 * position vector (v1x, v1y); see pdf_vertical_layout.h and the handoff.
 * A vertical glyph/cluster has writing_mode=VERTICAL, direction=TTB or BTT;
 * its selection_quad is the glyph's vertical cell and is authoritative (it
 * is NOT anchored at `origin`, which remains the matrix translation).  Fonts
 * keep QW_PDF_LAYOUT_FONT_FLAG_VERTICAL from T04.  Mixed horizontal and
 * vertical runs on one page are produced in content paint order; T14 owns
 * right-to-left column reading order and T10/T12 own complex text/selection.
 *
 * Scope limits: T06 font substitution/fallback and T05 source policy are not
 * wired (the document's own font data and the standard-14 ASCII fallback are
 * used, and missing metrics are reported); T10 owns clusters/ligatures/bidi;
 * T11 owns colour/clipping/visibility refinements and exact ink; T12 owns
 * reader interaction; T09 owns page/display/device geometry in
 * pdf_geometry.h (not baked into K1 user-space records).
 */

#include <stddef.h>
#include <stdint.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf_layout.h"
#include "quirewise/pdf/pdf_model.h"
#include "pdf_font_mapping.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The K1 producer entry points below are package-internal: they are exported
 * as qwpl_* symbols with hidden visibility in non-Windows shared builds, in
 * line with the T02 pdf_layout_internal.h helpers, so the library exports no
 * undeclared qw_pdf_layout_* symbol.  Callers keep using the descriptive
 * names; the macros map them to the internal symbols.
 */
#if defined(__GNUC__) && !defined(_WIN32)
#define QW_PDF_HORIZONTAL_LOCAL __attribute__((visibility("hidden")))
#else
#define QW_PDF_HORIZONTAL_LOCAL
#endif

#define qw_pdf_layout_build_page qwpl_build_page
#define qw_pdf_layout_build_options_init qwpl_build_options_init

/* Warning/error tokens owned by this module. */
#define QW_PDF_TEXT_WARN_FONT_UNRESOLVED "pdf/text/font_unresolved"
#define QW_PDF_TEXT_WARN_NO_FONT "pdf/text/no_font"
#define QW_PDF_TEXT_WARN_MAPPING_FAILED "pdf/text/mapping_failed"
#define QW_PDF_TEXT_WARN_MAPPING_TOLERANT "pdf/text/mapping_tolerant"
#define QW_PDF_TEXT_WARN_DECODE_FAILED "pdf/text/decode_failed"
#define QW_PDF_TEXT_WARN_STRING_FAILED "pdf/text/string_failed"
#define QW_PDF_TEXT_WARN_METRIC_ESTIMATE "pdf/text/metric_estimate"
#define QW_PDF_TEXT_WARN_VERTICAL_METRICS "pdf/text/vertical_metrics_fallback"
#define QW_PDF_TEXT_WARN_FORM_DECODE "pdf/text/form_decode"
#define QW_PDF_TEXT_WARN_FORM_DEPTH "pdf/text/form_depth"
#define QW_PDF_TEXT_WARN_PAGE_ROTATE "pdf/text/page_rotation"
#define QW_PDF_TEXT_WARN_STACK_OVERFLOW "pdf/text/state_stack_overflow"

#define QW_PDF_TEXT_ERROR_INVALID_ARGUMENT "pdf/text/invalid_argument"
#define QW_PDF_TEXT_ERROR_OUT_OF_MEMORY "pdf/text/out_of_memory"
#define QW_PDF_TEXT_ERROR_DEPTH "pdf/text/form_depth"
#define QW_PDF_TEXT_ERROR_LIMIT "pdf/text/limit"

typedef enum QwPdfTextTraceKind {
    QW_PDF_TEXT_TRACE_SHOW_BEGIN = 1,
    QW_PDF_TEXT_TRACE_GLYPH = 2,
    QW_PDF_TEXT_TRACE_SHOW_END = 3,
    QW_PDF_TEXT_TRACE_LINE = 4,
    QW_PDF_TEXT_TRACE_TJ_ADJUST = 5,
    QW_PDF_TEXT_TRACE_FORM_ENTER = 6,
    QW_PDF_TEXT_TRACE_FORM_EXIT = 7
} QwPdfTextTraceKind;

/* Where a glyph ink envelope came from (T07 trace/evidence provenance). */
typedef enum QwPdfInkSource {
    QW_PDF_INK_SOURCE_NONE = 0,
    QW_PDF_INK_SOURCE_EMPTY = 1,
    QW_PDF_INK_SOURCE_TTF_OUTLINE = 2,
    QW_PDF_INK_SOURCE_CFF_OUTLINE = 3,
    QW_PDF_INK_SOURCE_TYPE1_OUTLINE = 4,
    QW_PDF_INK_SOURCE_FONT_BBOX = 5,
    QW_PDF_INK_SOURCE_BASE14_BBOX = 6,
    QW_PDF_INK_SOURCE_ASCENT_DESCENT = 7,
    QW_PDF_INK_SOURCE_TYPE3_BBOX = 8
} QwPdfInkSource;

typedef struct QwPdfTextTraceEvent {
    QwPdfTextTraceKind kind;
    uint32_t scope;         /* current K1 scope */
    uint32_t font;          /* K1 font id, or NO_FONT */
    uint32_t source;        /* K1 source id for GLYPH, else NO_INDEX */
    uint32_t op;            /* LINE op: 'm','d','D','*','\'','"' */
    uint32_t code;          /* source code for GLYPH */
    uint32_t metric_source; /* QwPdfMetricSource */
    uint32_t ink_source;    /* QwPdfInkSource */
    double width_1000;      /* effective width used for GLYPH */
    double advance_text;    /* tx in unscaled text space */
    double rise;            /* text rise Ts at the event */
    QwPdfLayoutMatrix before; /* Tm before (CTM for FORM events) */
    QwPdfLayoutMatrix after;  /* Tm after  (CTM for FORM events) */
    QwPdfLayoutMatrix ctm;    /* CTM at the event */
    QwPdfLayoutPoint origin;  /* pen position in page space */
    QwPdfLayoutVector advance; /* page advance for GLYPH/TJ_ADJUST */
    /* T09 vertical-writing provenance (all zero for horizontal events).
     * For a vertical GLYPH, `origin` above is the vertical origin (pen) and
     * `advance` is the page advance; the values below record the W2/DW2
     * inputs and the resolved vertical metrics source. */
    double vertical_origin_x;   /* pen on the vertical baseline (page space) */
    double vertical_origin_y;
    double vertical_w1y;        /* /W2 or /DW2 vertical displacement */
    double vertical_v1x;        /* /W2 position vector x (or w0/2 default) */
    double vertical_v1y;        /* /W2 or /DW2 position vector y */
    uint32_t vertical_metric_source; /* QwPdfVerticalMetricSource */
    uint32_t vertical_v1x_from_width; /* 1 when v1x defaulted to w0/2 */
} QwPdfTextTraceEvent;

typedef void (*QwPdfTextTraceFn)(void *user, const QwPdfTextTraceEvent *event);

typedef struct QwPdfLayoutBuildOptions {
    size_t struct_size;   /* zero: defaults; else sizeof(QwPdfLayoutBuildOptions) */
    uint32_t flags;       /* must be 0 */
    uint32_t reserved;    /* must be 0 */
    QwPdfMappingOptions mapping; /* forwarded to T04 mapping creation */
    QwPdfTextTraceFn trace;      /* optional diagnostic trace; no snapshot effect */
    void *trace_user;
} QwPdfLayoutBuildOptions;

QW_PDF_HORIZONTAL_LOCAL void
qw_pdf_layout_build_options_init(QwPdfLayoutBuildOptions *options);

/*
 * Builds the K1 layout snapshot for `page` (which must belong to `document`).
 * Returns QW_STATUS_OK with *out_snapshot set (refcount 1), QW_STATUS_ERR_EMPTY
 * (pdf/layout/empty) with *out_snapshot NULL when the page has no text, or a
 * stable error token (pdf/... including latched pdf/layout builder errors).
 * `report` (optional) receives warnings; `error` (optional) is filled on
 * failure.  *out_snapshot must be NULL on entry.
 */
QW_PDF_HORIZONTAL_LOCAL int
qw_pdf_layout_build_page(QwPdfDocument *document, const QwPdfPage *page,
                         QwArena *arena,
                         const QwPdfLayoutBuildOptions *options,
                         QwReport *report,
                         QwPdfLayoutSnapshot **out_snapshot, QwError *error);

const char *qw_pdf_ink_source_name(QwPdfInkSource source);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_PDF_HORIZONTAL_LAYOUT_H */
