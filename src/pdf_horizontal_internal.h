#ifndef QUIREWISE_PDF_HORIZONTAL_INTERNAL_H
#define QUIREWISE_PDF_HORIZONTAL_INTERNAL_H

/*
 * Shared state of the T07/T09 K1 layout producer (pdf_horizontal_layout.c,
 * pdf_horizontal_emit.c, pdf_horizontal_ink.c, pdf_vertical_layout.c).
 * Package-private, not installed.  Horizontal and vertical (WMode 1) text are
 * both produced here; see pdf_horizontal_layout.h for the K1 conventions.
 */

#include <stddef.h>
#include <stdint.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf_layout.h"
#include "quirewise/pdf/pdf_model.h"
#include "pdf_font_mapping.h"
#include "pdf_horizontal_metrics.h"
#include "pdf_horizontal_layout.h"
#include "pdf_text_state.h"
#include "pdf_vertical_layout.h"
#include "pdf_vertical_metrics.h"

/* One character code in the form emit code needs: either a T04 mapped code or
 * a raw fallback byte when the font mapping could not be created. */
typedef struct QwPdfEmitCode {
    const QwPdfMappedCode *mapped; /* T04 record, NULL for a raw fallback byte */
    uint32_t code;
    uint8_t code_bytes[4];
    uint8_t byte_length;
    uint64_t source_offset;
    uint32_t source_span;
    uint32_t cid;
    uint32_t gid;
    uint32_t unicode[QW_PDF_T04_CMAP_MAX_UNICODE_PER_CODE];
    uint32_t unicode_count;
    QwPdfLayoutMappingSource mapping_source;
    QwPdfLayoutConfidence confidence;
    uint32_t source_flags;
} QwPdfEmitCode;

/* Per-font cache entry.  One entry exists per (font dictionary, resources,
 * resource name) seen by Tf; entries live in the caller's arena. */
typedef struct QwPdfHorizontalFont {
    QwPdfObj *font_dict;   /* resolved font dictionary; NULL when unresolved */
    QwPdfObj *resources;   /* resources used to resolve the font/CMaps */
    const char *resource_name; /* borrowed from the content arena; NULL for no Tf */
    uint32_t k1_font;      /* K1 font id */
    int unresolved;        /* font resource could not be resolved */
    int mapping_failed;    /* T04 mapping create failed */
    int metrics_loaded;
    int warned_estimate;
    int vertical_metrics_loaded; /* T09: lazy /W2, /DW2 load attempted */
    int warned_vertical_metrics;
    QwPdfFontMapping *mapping; /* NULL when mapping_failed/unresolved */
    QwPdfMappingFontInfo info;
    QwPdfHorizontalMetrics metrics;
    QwPdfVerticalMetrics vertical_metrics; /* T09: W2/DW2 for WMode 1 */
} QwPdfHorizontalFont;

typedef struct QwPdfHorizontalContext {
    QwPdfDocument *document;
    const QwPdfPage *page;
    QwArena *arena;
    QwReport *report;
    QwPdfLayoutBuilder *builder;
    const QwPdfLayoutBuildOptions *options;
    QwPdfTextTraceFn trace;
    void *trace_user;

    QwPdfTextState state;
    QwPdfTextState stack[32];
    size_t stack_depth;

    QwPdfObj *resources; /* resources of the current scope */
    uint32_t scope;      /* current K1 scope id */
    uint32_t depth;      /* current Form depth (root = 0) */

    QwPdfHorizontalFont **fonts;
    size_t font_count;
    size_t font_capacity;

    uint32_t source_count;
    uint32_t glyph_count;
    uint32_t cluster_count;

    int failed;
    QwStatus failed_status;
    QwError error;
    uint32_t warning_bits; /* module-level one-shot warnings */
} QwPdfHorizontalContext;

/* pdf_horizontal_layout.c */
QwPdfHorizontalFont *qw_pdf_horizontal_font_lookup(
    QwPdfHorizontalContext *ctx, const char *name);
/* pdf_horizontal_interp.c */
void qw_pdf_horizontal_interpret(QwPdfHorizontalContext *ctx,
                                 const uint8_t *data, size_t size);
void qw_pdf_horizontal_warn(QwPdfHorizontalContext *ctx, uint32_t bit,
                            const char *code, const char *message,
                            const char *detail);
void qw_pdf_horizontal_fail(QwPdfHorizontalContext *ctx, QwStatus status,
                            const char *code, const char *message);
void qw_pdf_horizontal_fail_error(QwPdfHorizontalContext *ctx, QwStatus status,
                                  const QwError *error);
void qw_pdf_horizontal_trace(QwPdfHorizontalContext *ctx,
                             QwPdfTextTraceEvent *event);

/* pdf_horizontal_emit.c */
void qw_pdf_horizontal_emit_string(QwPdfHorizontalContext *ctx,
                                   const uint8_t *raw, size_t raw_size,
                                   uint64_t token_offset);
void qw_pdf_horizontal_emit_tj_adjust(QwPdfHorizontalContext *ctx,
                                      double number);

/* pdf_horizontal_ink.c */
void qw_pdf_horizontal_ink(const QwPdfHorizontalMetrics *metrics,
                           uint32_t gid, const QwPdfLayoutMatrix *matrix,
                           int is_whitespace, uint32_t visibility,
                           double width_1000, QwPdfLayoutRect *out_bounds,
                           uint32_t *out_flags, QwPdfInkSource *out_source);

#endif /* QUIREWISE_PDF_HORIZONTAL_INTERNAL_H */
