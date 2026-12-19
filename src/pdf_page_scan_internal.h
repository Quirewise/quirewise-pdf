#ifndef QW_PDF_PAGE_SCAN_INTERNAL_H
#define QW_PDF_PAGE_SCAN_INTERNAL_H

/*
 * T13 content re-walk internals shared by the scan translation units.
 *
 * The scan is split by responsibility:
 *   - pdf_page_scan.c        shared helpers, text/MCID/ActualText records,
 *                            Form traversal, operator dispatch, walk and entry;
 *   - pdf_page_scan_lex.c    content lexing, inline property parsing and
 *                            text-string decoding;
 *   - pdf_page_scan_paint.c  optional-content state, colour/path/clip state,
 *                            rectangle fills, image paints and ExtGState.
 *
 * The walk mirrors the K1/T07 traversal order (page content, then each invoked
 * Form XObject, scope ids assigned in entry order) so that recorded scope
 * content and byte offsets line up with the K1 snapshot. It never produces
 * text or geometry records; those stay owned by K1. It records, per show token,
 * scope, raw byte span, paint order, render mode, fill/stroke colour and alpha,
 * optional-content state, MCID, /ActualText span, artifact flag and clip; it
 * also records rectangle fills, image paints, marked content and Form scopes.
 *
 * Known approximations (reported through page flags/diagnostics): clipping is
 * exact only for a single axis-aligned `re` rectangle; background/overpaint
 * only consider single-rectangle fills; optional content follows the default
 * configuration (/D ON/OFF/BaseState and OCMD policy) while /AS and /VE are
 * flagged partial; marked-content state does not propagate into an invoked
 * Form XObject; tiling patterns and Type 3 CharProcs are not entered; inline
 * images are skipped with the package's ID/EI heuristic.
 */

#include <stddef.h>
#include <stdint.h>

#include "pdf_page_analysis_internal.h"
#include "pdf_text_private.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    T13_OP_NUMBER = 0,
    T13_OP_NAME = 1,
    T13_OP_STRING = 2,
    T13_OP_ARRAY = 3,
    T13_OP_DICT = 4,
    T13_OP_OTHER = 5
};

typedef struct T13ArrayItem {
    int is_string;
    double number;
    uint64_t raw_start;
    uint64_t raw_end;
} T13ArrayItem;

typedef struct T13Operand {
    int kind;
    double number;
    const char *name;
    uint64_t raw_start;
    uint64_t raw_end;
    T13ArrayItem *items;
    size_t item_count;
} T13Operand;

typedef struct T13GState {
    QwPdfLayoutMatrix ctm;
    double fill_rgb[3];
    double stroke_rgb[3];
    int fill_known;
    int stroke_known;
    int fill_cs; /* 0 unknown, 1 gray, 3 rgb, 4 cmyk */
    int stroke_cs;
    double fill_alpha;
    double stroke_alpha;
    uint32_t render_mode;
    int clip_valid;
    int clip_approx;
    double clip_x0, clip_y0, clip_x1, clip_y1;
    int gs_oc_off;
    int oc_hidden_inherited;
} T13GState;

typedef struct T13McEntry {
    const char *tag;
    uint32_t mcid;
    uint32_t actual_span; /* 1-based T13Scan.actuals index, 0 none */
    uint32_t occ_index;   /* T13Scan.mcids index, T13_NO_INDEX none */
    uint32_t oc_hidden;
    uint32_t artifact;
} T13McEntry;

typedef struct T13PathState {
    int any;
    int has_nonrect;
    uint32_t rect_count;
    int bbox_valid;
    QwPdfLayoutRect bbox;
    int pending_clip;
    int pending_approx;
    QwPdfLayoutRect pending_rect;
} T13PathState;

typedef struct T13Props {
    int has_mcid;
    uint32_t mcid;
    int has_actual;
    int actual_valid;
    char *actual_text; /* arena */
    int has_oc;
    int oc_off;
} T13Props;

typedef struct T13ScanCtx {
    QwPdfDocument *document;
    const QwPdfPage *page;
    QwArena *arena;
    T13Scan *scan;
    QwReport *report;
    T13GState state;
    T13GState stack[T13_MAX_GFX_STACK];
    size_t stack_depth;
    QwPdfObj *resources;
    uint32_t scope;
    uint32_t depth;
    T13McEntry mc[T13_MAX_MARKED_DEPTH];
    size_t mc_depth;
    int mc_overflow;
    QwPdfObj *oc_config;
    QwPdfObj *oc_on;
    QwPdfObj *oc_off;
    int oc_base_off;
    int oc_has_as;
    int failed;
    QwStatus status;
    QwError error;
} T13ScanCtx;

/* ---- Shared helpers (pdf_page_scan.c) ----------------------------------- */

QwPdfLayoutMatrix scan_identity(void);
QwPdfLayoutMatrix scan_concat(const QwPdfLayoutMatrix *first,
                              const QwPdfLayoutMatrix *second);
QwPdfLayoutPoint scan_apply(const QwPdfLayoutMatrix *m, double x, double y);
double scan_clamp01(double value);
uint32_t scan_rgb_pack(const double rgb[3]);
void scan_rgb_gray(double g, double rgb[3]);
void scan_rgb_cmyk(const double c[4], double rgb[3]);
void scan_rect_reset(QwPdfLayoutRect *rect);
void scan_rect_add_point(QwPdfLayoutRect *rect, int *valid, double x, double y);
void scan_rect_union(QwPdfLayoutRect *dst, const QwPdfLayoutRect *src);
void scan_fail(T13ScanCtx *ctx, QwStatus status, const char *code,
               const char *message);
void scan_warn(T13ScanCtx *ctx, const char *code, const char *message,
               const char *detail);
int scan_oc_hidden_now(const T13ScanCtx *ctx);
QwPdfObj *scan_dict_get(QwPdfDocument *document, QwPdfObj *object,
                        const char *key);

/* ---- Lexer / property helpers (pdf_page_scan_lex.c) --------------------- */

void scan_skip_space(QwPdfContentLexer *lexer);
int scan_skip_dict(QwPdfContentLexer *lexer, int depth);
int scan_skip_array(QwPdfContentLexer *lexer, int depth);
void scan_parse_array_items(T13ScanCtx *ctx, QwPdfContentLexer *lexer,
                            T13Operand *out);
void scan_skip_inline_image(QwPdfContentLexer *lexer);
QwPdfObj *scan_lookup_property(T13ScanCtx *ctx, const char *name);
void scan_apply_oc_object(T13ScanCtx *ctx, QwPdfObj *oc, T13Props *props);
void scan_parse_obj_props(T13ScanCtx *ctx, QwPdfObj *obj, T13Props *props);
void scan_parse_inline_props(T13ScanCtx *ctx, const uint8_t *raw, size_t size,
                             T13Props *props);

/* ---- Paint state (pdf_page_scan_paint.c) -------------------------------- */

void scan_load_oc(T13ScanCtx *ctx);
int scan_oc_obj_visible(T13ScanCtx *ctx, QwPdfObj *oc, int depth);
void scan_record_fill(T13ScanCtx *ctx, const T13PathState *path);
void scan_record_image_paint(T13ScanCtx *ctx, int visible);
void scan_path_reset(T13PathState *path);
void scan_path_add_point(T13ScanCtx *ctx, T13PathState *path, double x,
                         double y);
void scan_handle_re(T13ScanCtx *ctx, T13PathState *path,
                    const T13Operand *operands, size_t count);
void scan_handle_path_paint(T13ScanCtx *ctx, T13PathState *path,
                            const char *token);
void scan_handle_color(T13ScanCtx *ctx, const char *token,
                       const T13Operand *operands, size_t count);
void scan_handle_extgstate(T13ScanCtx *ctx, const char *name);

#ifdef __cplusplus
}
#endif

#endif /* QW_PDF_PAGE_SCAN_INTERNAL_H */
