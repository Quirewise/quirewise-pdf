/*
 * T13 content re-walk: shared helpers, text/marked-content/ActualText records,
 * Form traversal, operator dispatch, walk and entry point.
 *
 * The lexer/property parsing lives in pdf_page_scan_lex.c and the optional-
 * content/paint state in pdf_page_scan_paint.c; see pdf_page_scan_internal.h.
 */

#include "pdf_page_scan_internal.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "pdf_encoding.h"

/* -------------------------------------------------------------- helpers --- */

QwPdfLayoutMatrix scan_identity(void) {
    QwPdfLayoutMatrix m;
    m.a = 1.0;
    m.b = 0.0;
    m.c = 0.0;
    m.d = 1.0;
    m.e = 0.0;
    m.f = 0.0;
    return m;
}

QwPdfLayoutMatrix scan_concat(const QwPdfLayoutMatrix *first,
                                     const QwPdfLayoutMatrix *second) {
    QwPdfLayoutMatrix r;
    r.a = first->a * second->a + first->b * second->c;
    r.b = first->a * second->b + first->b * second->d;
    r.c = first->c * second->a + first->d * second->c;
    r.d = first->c * second->b + first->d * second->d;
    r.e = first->e * second->a + first->f * second->c + second->e;
    r.f = first->e * second->b + first->f * second->d + second->f;
    return r;
}

QwPdfLayoutPoint scan_apply(const QwPdfLayoutMatrix *m, double x,
                                   double y) {
    QwPdfLayoutPoint p;
    p.x = m->a * x + m->c * y + m->e;
    p.y = m->b * x + m->d * y + m->f;
    return p;
}

double scan_clamp01(double value) {
    if (!(value >= 0.0)) {
        return 0.0;
    }
    if (value > 1.0) {
        return 1.0;
    }
    return value;
}

uint32_t scan_rgb_pack(const double rgb[3]) {
    uint32_t r = (uint32_t)(scan_clamp01(rgb[0]) * 255.0 + 0.5);
    uint32_t g = (uint32_t)(scan_clamp01(rgb[1]) * 255.0 + 0.5);
    uint32_t b = (uint32_t)(scan_clamp01(rgb[2]) * 255.0 + 0.5);
    return (r << 16) | (g << 8) | b;
}

void scan_rgb_gray(double g, double rgb[3]) {
    double v = scan_clamp01(g);
    rgb[0] = v;
    rgb[1] = v;
    rgb[2] = v;
}

void scan_rgb_cmyk(const double c[4], double rgb[3]) {
    double k = scan_clamp01(c[3]);
    rgb[0] = (1.0 - scan_clamp01(c[0])) * (1.0 - k);
    rgb[1] = (1.0 - scan_clamp01(c[1])) * (1.0 - k);
    rgb[2] = (1.0 - scan_clamp01(c[2])) * (1.0 - k);
}

void scan_rect_reset(QwPdfLayoutRect *rect) {
    rect->x0 = rect->x1 = 0.0;
    rect->y0 = rect->y1 = 0.0;
}

void scan_rect_add_point(QwPdfLayoutRect *rect, int *valid, double x,
                                double y) {
    if (!*valid) {
        rect->x0 = rect->x1 = x;
        rect->y0 = rect->y1 = y;
        *valid = 1;
        return;
    }
    if (x < rect->x0) rect->x0 = x;
    if (x > rect->x1) rect->x1 = x;
    if (y < rect->y0) rect->y0 = y;
    if (y > rect->y1) rect->y1 = y;
}

void scan_rect_union(QwPdfLayoutRect *dst, const QwPdfLayoutRect *src) {
    if (src->x0 < dst->x0) dst->x0 = src->x0;
    if (src->y0 < dst->y0) dst->y0 = src->y0;
    if (src->x1 > dst->x1) dst->x1 = src->x1;
    if (src->y1 > dst->y1) dst->y1 = src->y1;
}

void scan_fail(T13ScanCtx *ctx, QwStatus status, const char *code,
                      const char *message) {
    if (ctx->failed) {
        return;
    }
    ctx->failed = 1;
    ctx->status = status;
    qw_error_set(&ctx->error, status, code, message);
}

void scan_warn(T13ScanCtx *ctx, const char *code, const char *message,
                      const char *detail) {
    if (ctx->report != NULL) {
        qw_report_add_warning(ctx->report, code, message, detail);
    }
    ctx->scan->incomplete = 1;
}

/* Current effective optional-content hidden state: an ExtGState /OC switch, an
 * inherited Form /OC layer, or any enclosing marked-content sequence. */
int scan_oc_hidden_now(const T13ScanCtx *ctx) {
    size_t index;
    if (ctx->state.gs_oc_off || ctx->state.oc_hidden_inherited) {
        return 1;
    }
    for (index = 0u; index < ctx->mc_depth; ++index) {
        if (ctx->mc[index].oc_hidden) {
            return 1;
        }
    }
    return 0;
}

QwPdfObj *scan_dict_get(QwPdfDocument *document, QwPdfObj *object,
                               const char *key) {
    if (object == NULL) {
        return NULL;
    }
    if (object->kind == QW_PDF_STREAM) {
        return qw_pdf_stream_dict_get(document, object, key);
    }
    if (object->kind == QW_PDF_DICT) {
        return qw_pdf_dict_get(document, object, key);
    }
    return NULL;
}

/* ---------------------------------------------------------- scan records --- */

static void scan_record_actual(T13ScanCtx *ctx, const T13Props *props,
                               const char *tag, uint64_t content_start,
                               uint32_t *out_span) {
    T13Scan *scan = ctx->scan;
    T13ActualSpan *span;
    int failed = 0;

    *out_span = 0u;
    if (!props->has_actual || !props->actual_valid ||
        props->actual_text == NULL) {
        return;
    }
    scan->actuals = (T13ActualSpan *)t13_arena_grow(
        ctx->arena, scan->actuals, &scan->actual_cap, sizeof(*span),
        scan->actual_count + 1u, &failed);
    if (failed) {
        scan_fail(ctx, QW_STATUS_ERR_OUT_OF_MEMORY,
                  QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                  "cannot record /ActualText span");
        return;
    }
    span = &scan->actuals[scan->actual_count];
    memset(span, 0, sizeof(*span));
    span->scope = ctx->scope;
    span->mcid = props->has_mcid ? props->mcid : T13_NO_MCID;
    span->source_flags = QW_PDF_ACTUAL_TEXT_FLAG_MARKED_CONTENT;
    span->content_start = content_start;
    span->content_end = content_start;
    span->tag = t13_arena_strdup(ctx->arena, tag);
    span->text = t13_arena_strdup(ctx->arena, props->actual_text);
    if ((tag != NULL && span->tag == NULL) || span->text == NULL) {
        scan_fail(ctx, QW_STATUS_ERR_OUT_OF_MEMORY,
                  QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                  "cannot copy /ActualText span strings");
        return;
    }
    scan->actual_count++;
    *out_span = (uint32_t)scan->actual_count;
}

static void scan_record_mcid_occ(T13ScanCtx *ctx, uint32_t mcid,
                                 uint64_t start, const char *tag,
                                 uint32_t *out_index) {
    T13Scan *scan = ctx->scan;
    T13McidOcc *occ;
    int failed = 0;

    *out_index = T13_NO_INDEX;
    scan->mcids = (T13McidOcc *)t13_arena_grow(
        ctx->arena, scan->mcids, &scan->mcid_cap, sizeof(*occ),
        scan->mcid_count + 1u, &failed);
    if (failed) {
        scan_fail(ctx, QW_STATUS_ERR_OUT_OF_MEMORY,
                  QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                  "cannot record marked-content ID");
        return;
    }
    occ = &scan->mcids[scan->mcid_count];
    memset(occ, 0, sizeof(*occ));
    occ->scope = ctx->scope;
    occ->mcid = mcid;
    occ->start = start;
    occ->end = start;
    occ->tag = t13_arena_strdup(ctx->arena, tag);
    if (tag != NULL && occ->tag == NULL) {
        scan_fail(ctx, QW_STATUS_ERR_OUT_OF_MEMORY,
                  QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                  "cannot copy marked-content tag");
        return;
    }
    *out_index = (uint32_t)scan->mcid_count;
    scan->mcid_count++;
}

static void scan_push_mc(T13ScanCtx *ctx, const char *tag, uint32_t mcid,
                         uint32_t actual_span, uint32_t occ_index,
                         uint32_t oc_hidden, int artifact) {
    T13McEntry *entry;
    if (ctx->mc_depth >= T13_MAX_MARKED_DEPTH) {
        ctx->mc_overflow++;
        scan_warn(ctx, QW_PDF_PAGE_ANALYSIS_WARN_CONTENT_INCOMPLETE,
                  "marked-content nesting exceeds the analysis limit",
                  tag != NULL ? tag : "(unnamed)");
        return;
    }
    entry = &ctx->mc[ctx->mc_depth++];
    entry->tag = tag != NULL ? tag : "?";
    entry->mcid = mcid;
    entry->actual_span = actual_span;
    entry->occ_index = occ_index;
    entry->oc_hidden = oc_hidden;
    entry->artifact = artifact ? 1u : 0u;
}

static void scan_handle_bdc(T13ScanCtx *ctx, const T13Operand *operands,
                            size_t count, const uint8_t *data,
                            uint64_t token_end) {
    const char *tag = "?";
    const T13Operand *props_operand = NULL;
    T13Props props;
    uint32_t actual_span = 0u;
    uint32_t occ_index = T13_NO_INDEX;
    int oc_hidden = 0;
    int artifact;

    ctx->scan->marked_content_count++;
    if (count >= 2u && operands[count - 2u].kind == T13_OP_NAME &&
        operands[count - 2u].name != NULL) {
        tag = operands[count - 2u].name;
        props_operand = &operands[count - 1u];
    } else if (count >= 1u &&
               (operands[count - 1u].kind == T13_OP_NAME ||
                operands[count - 1u].kind == T13_OP_DICT)) {
        props_operand = &operands[count - 1u];
    }
    memset(&props, 0, sizeof(props));
    if (props_operand != NULL) {
        if (props_operand->kind == T13_OP_DICT) {
            if (data != NULL && props_operand->raw_end >
                                    props_operand->raw_start) {
                scan_parse_inline_props(
                    ctx, data + props_operand->raw_start,
                    (size_t)(props_operand->raw_end -
                             props_operand->raw_start),
                    &props);
            }
        } else if (props_operand->kind == T13_OP_NAME &&
                   props_operand->name != NULL) {
            QwPdfObj *obj = scan_lookup_property(ctx, props_operand->name);
            if (obj != NULL) {
                if (strcmp(tag, "OC") == 0) {
                    T13Props keys;
                    memset(&keys, 0, sizeof(keys));
                    scan_parse_obj_props(ctx, obj, &keys);
                    if (!keys.has_mcid && !keys.has_actual && !keys.has_oc) {
                        scan_apply_oc_object(ctx, obj, &props);
                    } else {
                        props = keys;
                        if (!props.has_oc) {
                            /* An /OC-tagged sequence with a property list
                             * that names an OCG is still optional content. */
                            props.has_oc = 1;
                            props.oc_off = 0;
                        }
                    }
                } else {
                    scan_parse_obj_props(ctx, obj, &props);
                }
            }
        }
    }
    artifact = strcmp(tag, "Artifact") == 0;
    if (props.has_actual && !props.actual_valid) {
        ctx->scan->actual_invalid++;
        char detail[64];
        snprintf(detail, sizeof(detail), "%s", tag);
        scan_warn(ctx, QW_PDF_PAGE_ANALYSIS_WARN_ACTUALTEXT_INVALID,
                  "/ActualText is not a decodable text string; it was not used",
                  detail);
    }
    scan_record_actual(ctx, &props, tag, token_end, &actual_span);
    if (props.has_mcid) {
        scan_record_mcid_occ(ctx, props.mcid, token_end, tag, &occ_index);
    }
    oc_hidden = props.has_oc && props.oc_off;
    scan_push_mc(ctx, tag, props.has_mcid ? props.mcid : T13_NO_MCID,
                 actual_span, occ_index, (uint32_t)oc_hidden, artifact);
}

static void scan_handle_bmc(T13ScanCtx *ctx, const T13Operand *operands,
                            size_t count) {
    const char *tag = "?";
    int artifact;
    ctx->scan->marked_content_count++;
    if (count >= 1u && operands[count - 1u].kind == T13_OP_NAME &&
        operands[count - 1u].name != NULL) {
        tag = operands[count - 1u].name;
    }
    artifact = strcmp(tag, "Artifact") == 0;
    scan_push_mc(ctx, tag, T13_NO_MCID, 0u, T13_NO_INDEX, 0u, artifact);
}

static void scan_handle_emc(T13ScanCtx *ctx, uint64_t token_start) {
    T13McEntry entry;
    if (ctx->mc_overflow > 0) {
        ctx->mc_overflow--;
        return;
    }
    if (ctx->mc_depth == 0u) {
        scan_warn(ctx, QW_PDF_PAGE_ANALYSIS_WARN_MARKED_UNBALANCED,
                  "unmatched EMC in page content", NULL);
        return;
    }
    entry = ctx->mc[--ctx->mc_depth];
    if (entry.actual_span > 0u && entry.actual_span <= ctx->scan->actual_count) {
        ctx->scan->actuals[entry.actual_span - 1u].content_end = token_start;
    }
    if (entry.occ_index != T13_NO_INDEX &&
        entry.occ_index < ctx->scan->mcid_count) {
        ctx->scan->mcids[entry.occ_index].end = token_start;
    }
}

static void scan_close_mc(T13ScanCtx *ctx, size_t size) {
    if (ctx->mc_depth == 0u && ctx->mc_overflow == 0) {
        return;
    }
    scan_warn(ctx, QW_PDF_PAGE_ANALYSIS_WARN_MARKED_UNBALANCED,
              "marked-content sequence is not closed before the end of the "
              "content stream",
              NULL);
    while (ctx->mc_depth > 0u) {
        T13McEntry entry = ctx->mc[--ctx->mc_depth];
        if (entry.actual_span > 0u &&
            entry.actual_span <= ctx->scan->actual_count) {
            ctx->scan->actuals[entry.actual_span - 1u].content_end = size;
        }
        if (entry.occ_index != T13_NO_INDEX &&
            entry.occ_index < ctx->scan->mcid_count) {
            ctx->scan->mcids[entry.occ_index].end = size;
        }
    }
    ctx->mc_overflow = 0;
}

static void scan_record_text(T13ScanCtx *ctx, uint64_t raw_start,
                             uint64_t raw_end) {
    T13Scan *scan = ctx->scan;
    T13TextSpan *span;
    int failed = 0;
    size_t index;
    uint32_t mcid = T13_NO_MCID;
    uint32_t actual_span = 0u;
    uint32_t oc_hidden;
    uint32_t artifact = 0u;

    scan->texts = (T13TextSpan *)t13_arena_grow(
        ctx->arena, scan->texts, &scan->text_cap, sizeof(*span),
        scan->text_count + 1u, &failed);
    if (failed) {
        scan_fail(ctx, QW_STATUS_ERR_OUT_OF_MEMORY,
                  QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                  "cannot record text paint state");
        return;
    }
    span = &scan->texts[scan->text_count++];
    memset(span, 0, sizeof(*span));
    span->scope = ctx->scope;
    span->start = raw_start;
    span->end = raw_end;
    span->paint_seq = ++scan->paint_seq;
    span->render_mode =
        ctx->state.render_mode <= 7u ? ctx->state.render_mode : T13_NO_INDEX;
    span->fill_rgb = scan_rgb_pack(ctx->state.fill_rgb);
    span->stroke_rgb = scan_rgb_pack(ctx->state.stroke_rgb);
    span->fill_known = (uint32_t)ctx->state.fill_known;
    span->stroke_known = (uint32_t)ctx->state.stroke_known;
    span->fill_alpha = ctx->state.fill_alpha;
    span->stroke_alpha = ctx->state.stroke_alpha;
    oc_hidden = scan_oc_hidden_now(ctx) ? 1u : 0u;
    for (index = 0u; index < ctx->mc_depth; ++index) {
        const T13McEntry *entry = &ctx->mc[index];
        if (entry->mcid != T13_NO_MCID) {
            mcid = entry->mcid;
        }
        if (entry->actual_span != 0u) {
            actual_span = entry->actual_span;
        }
        if (entry->oc_hidden) {
            oc_hidden = 1u;
        }
        if (entry->artifact) {
            artifact = 1u;
        }
    }
    span->oc_hidden = oc_hidden;
    span->mcid = mcid;
    span->actual_span = actual_span;
    span->artifact = artifact;
    span->clip_valid = ctx->state.clip_valid;
    span->clip_approx = ctx->state.clip_approx;
    span->clip_x0 = ctx->state.clip_x0;
    span->clip_y0 = ctx->state.clip_y0;
    span->clip_x1 = ctx->state.clip_x1;
    span->clip_y1 = ctx->state.clip_y1;
}

/* --------------------------------------------------------- form handling --- */

static void scan_walk(T13ScanCtx *ctx, const uint8_t *data, size_t size,
                      int root_scope);

static void scan_handle_form(T13ScanCtx *ctx, const char *name, QwPdfObj *form) {
    QwPdfDocument *document = ctx->document;
    QwPdfLayoutMatrix form_matrix = scan_identity();
    QwPdfObj *matrix;
    QwPdfObj *resources;
    QwBuffer decoded;
    QwError error;
    uint8_t *content;
    size_t content_size;
    T13GState saved_state;
    QwPdfObj *saved_resources;
    uint32_t saved_scope;
    uint32_t saved_depth;
    size_t saved_mc_depth;
    int saved_mc_overflow;
    T13McEntry saved_mc[T13_MAX_MARKED_DEPTH];
    uint32_t new_scope;
    int outer_hidden;
    T13Props form_props;
    int index;

    if (ctx->failed || name == NULL || form == NULL) {
        return;
    }
    if (ctx->depth >= T13_MAX_FORM_DEPTH) {
        scan_warn(ctx, QW_PDF_PAGE_ANALYSIS_WARN_CONTENT_INCOMPLETE,
                  "Form XObject nesting exceeds the analysis limit",
                  name);
        return; /* K1 reports pdf/text/form_depth for the same limit */
    }
    qw_buffer_init(&decoded);
    qw_error_clear(&error);
    if (qw_pdf_stream_decode(document, form, &decoded, &error) !=
        QW_STATUS_OK) {
        qw_buffer_free(&decoded);
        scan_warn(ctx, QW_PDF_PAGE_ANALYSIS_WARN_CONTENT_INCOMPLETE,
                  "Form XObject content could not be decoded",
                  name);
        return;
    }
    content_size = decoded.size;
    content = (uint8_t *)qw_arena_alloc(ctx->arena,
                                        content_size > 0u ? content_size : 1u,
                                        1);
    if (content == NULL) {
        qw_buffer_free(&decoded);
        scan_fail(ctx, QW_STATUS_ERR_OUT_OF_MEMORY,
                  QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                  "cannot allocate decoded Form content");
        return;
    }
    if (content_size > 0u) {
        memcpy(content, decoded.data, content_size);
    }
    qw_buffer_free(&decoded);
    if (content_size == 0u) {
        content = NULL;
    }
    matrix = qw_pdf_resolve(document, scan_dict_get(document, form, "Matrix"));
    if (matrix != NULL && matrix->kind == QW_PDF_ARRAY &&
        matrix->value.array.count == 6u) {
        for (index = 0; index < 6; ++index) {
            double value = qw_pdf_obj_number(
                document,
                qw_pdf_array_get(document, matrix, (size_t)index),
                index == 0 || index == 3 ? 1.0 : 0.0);
            switch (index) {
            case 0: form_matrix.a = value; break;
            case 1: form_matrix.b = value; break;
            case 2: form_matrix.c = value; break;
            case 3: form_matrix.d = value; break;
            case 4: form_matrix.e = value; break;
            default: form_matrix.f = value; break;
            }
        }
    }
    if (ctx->scan->scope_count >= T13_MAX_SCOPE_COUNT) {
        scan_warn(ctx, QW_PDF_PAGE_ANALYSIS_WARN_CONTENT_INCOMPLETE,
                  "too many Form XObject scopes for the analysis",
                  name);
        return;
    }
    outer_hidden = scan_oc_hidden_now(ctx);
    memset(&form_props, 0, sizeof(form_props));
    scan_parse_obj_props(ctx, form, &form_props);
    new_scope = ctx->scan->scope_count++;
    ctx->scan->scopes[new_scope].content = content;
    ctx->scan->scopes[new_scope].size = content_size;
    ctx->scan->scopes[new_scope].object_number = form->object_number;
    ctx->scan->scopes[new_scope].generation = form->generation;

    resources = qw_pdf_resolve(document, scan_dict_get(document, form, "Resources"));
    if (resources == NULL) {
        resources = ctx->resources;
    }
    saved_state = ctx->state;
    saved_resources = ctx->resources;
    saved_scope = ctx->scope;
    saved_depth = ctx->depth;
    saved_mc_depth = ctx->mc_depth;
    saved_mc_overflow = ctx->mc_overflow;
    if (saved_mc_depth > 0u) {
        memcpy(saved_mc, ctx->mc, saved_mc_depth * sizeof(T13McEntry));
    }
    ctx->mc_depth = 0u;
    ctx->mc_overflow = 0;
    ctx->resources = resources;
    ctx->scope = new_scope;
    ctx->depth = saved_depth + 1u;
    ctx->state = saved_state;
    ctx->state.ctm = scan_concat(&form_matrix, &saved_state.ctm);
    ctx->state.oc_hidden_inherited =
        (outer_hidden || (form_props.has_oc && form_props.oc_off)) ? 1 : 0;
    scan_walk(ctx, content, content_size, 0);
    ctx->state = saved_state;
    ctx->resources = saved_resources;
    ctx->scope = saved_scope;
    ctx->depth = saved_depth;
    ctx->mc_depth = saved_mc_depth;
    ctx->mc_overflow = saved_mc_overflow;
    if (saved_mc_depth > 0u) {
        memcpy(ctx->mc, saved_mc, saved_mc_depth * sizeof(T13McEntry));
    }
}

static void scan_handle_do(T13ScanCtx *ctx, const char *name) {
    QwPdfDocument *document = ctx->document;
    QwPdfObj *xobjects;
    QwPdfObj *object;
    const char *subtype;

    if (ctx->failed || name == NULL || ctx->resources == NULL) {
        return;
    }
    xobjects = qw_pdf_resolve(
        document, scan_dict_get(document, ctx->resources, "XObject"));
    if (xobjects == NULL || xobjects->kind != QW_PDF_DICT) {
        return;
    }
    object = qw_pdf_resolve(document,
                            qw_pdf_dict_get(document, xobjects, name));
    if (object == NULL ||
        (object->kind != QW_PDF_DICT && object->kind != QW_PDF_STREAM)) {
        return;
    }
    subtype = qw_pdf_obj_name(document, scan_dict_get(document, object, "Subtype"));
    if (subtype == NULL) {
        return;
    }
    if (strcmp(subtype, "Image") == 0) {
        T13Props props;
        int visible;
        memset(&props, 0, sizeof(props));
        scan_parse_obj_props(ctx, object, &props);
        visible = !scan_oc_hidden_now(ctx) &&
                  !(props.has_oc && props.oc_off);
        scan_record_image_paint(ctx, visible);
    } else if (strcmp(subtype, "Form") == 0) {
        scan_handle_form(ctx, name, object);
    }
}

/* ------------------------------------------------------------ dispatch --- */

static void scan_handle_show(T13ScanCtx *ctx, const T13Operand *operand) {
    if (operand == NULL) {
        return;
    }
    if (operand->kind == T13_OP_STRING) {
        if (operand->raw_end > operand->raw_start &&
            (uint64_t)(operand->raw_end - operand->raw_start) > 2u) {
            scan_record_text(ctx, operand->raw_start, operand->raw_end);
        }
    } else if (operand->kind == T13_OP_ARRAY) {
        size_t index;
        for (index = 0u; index < operand->item_count; ++index) {
            if (operand->items[index].is_string) {
                if (operand->items[index].raw_end >
                        operand->items[index].raw_start &&
                    (uint64_t)(operand->items[index].raw_end -
                               operand->items[index].raw_start) > 2u) {
                    scan_record_text(ctx, operand->items[index].raw_start,
                                     operand->items[index].raw_end);
                }
            }
        }
    }
}

static void scan_dispatch(T13ScanCtx *ctx, const char *token,
                          const T13Operand *operands, size_t count,
                          const uint8_t *data, uint64_t token_start,
                          uint64_t token_end, T13PathState *path) {
    if (ctx->failed) {
        return;
    }
    if (strcmp(token, "q") == 0) {
        if (ctx->stack_depth < T13_MAX_GFX_STACK) {
            ctx->stack[ctx->stack_depth++] = ctx->state;
        }
        return;
    }
    if (strcmp(token, "Q") == 0) {
        if (ctx->stack_depth > 0u) {
            ctx->state = ctx->stack[--ctx->stack_depth];
        }
        return;
    }
    if (strcmp(token, "cm") == 0 && count >= 6u) {
        QwPdfLayoutMatrix m;
        size_t base = count - 6u;
        m.a = operands[base].number;
        m.b = operands[base + 1u].number;
        m.c = operands[base + 2u].number;
        m.d = operands[base + 3u].number;
        m.e = operands[base + 4u].number;
        m.f = operands[base + 5u].number;
        ctx->state.ctm = scan_concat(&m, &ctx->state.ctm);
        return;
    }
    if (strcmp(token, "gs") == 0 && count >= 1u &&
        operands[count - 1u].kind == T13_OP_NAME) {
        scan_handle_extgstate(ctx, operands[count - 1u].name);
        return;
    }
    if (strcmp(token, "Do") == 0 && count >= 1u &&
        operands[count - 1u].kind == T13_OP_NAME) {
        scan_handle_do(ctx, operands[count - 1u].name);
        return;
    }
    if (strcmp(token, "Tr") == 0 && count >= 1u) {
        double value = operands[count - 1u].number;
        if (value >= 0.0 && value <= 7.0) {
            ctx->state.render_mode = (uint32_t)value;
        }
        return;
    }
    if (strcmp(token, "Tj") == 0 && count >= 1u) {
        scan_handle_show(ctx, &operands[count - 1u]);
        return;
    }
    if (strcmp(token, "'") == 0 && count >= 1u) {
        scan_handle_show(ctx, &operands[count - 1u]);
        return;
    }
    if (strcmp(token, "\"") == 0 && count >= 3u) {
        scan_handle_show(ctx, &operands[count - 1u]);
        return;
    }
    if (strcmp(token, "TJ") == 0 && count >= 1u) {
        scan_handle_show(ctx, &operands[count - 1u]);
        return;
    }
    if (strcmp(token, "g") == 0 || strcmp(token, "G") == 0 ||
        strcmp(token, "rg") == 0 || strcmp(token, "RG") == 0 ||
        strcmp(token, "k") == 0 || strcmp(token, "K") == 0 ||
        strcmp(token, "cs") == 0 || strcmp(token, "CS") == 0 ||
        strcmp(token, "sc") == 0 || strcmp(token, "scn") == 0 ||
        strcmp(token, "SC") == 0 || strcmp(token, "SCN") == 0) {
        scan_handle_color(ctx, token, operands, count);
        return;
    }
    if (strcmp(token, "re") == 0) {
        scan_handle_re(ctx, path, operands, count);
        return;
    }
    if (strcmp(token, "m") == 0 || strcmp(token, "l") == 0) {
        if (count >= 2u) {
            scan_path_add_point(ctx, path, operands[count - 2u].number,
                                operands[count - 1u].number);
            path->any = 1;
            path->has_nonrect = 1;
        }
        return;
    }
    if (strcmp(token, "c") == 0) {
        if (count >= 6u) {
            scan_path_add_point(ctx, path, operands[count - 6u].number,
                                operands[count - 5u].number);
            scan_path_add_point(ctx, path, operands[count - 4u].number,
                                operands[count - 3u].number);
            scan_path_add_point(ctx, path, operands[count - 2u].number,
                                operands[count - 1u].number);
            path->any = 1;
            path->has_nonrect = 1;
        }
        return;
    }
    if (strcmp(token, "v") == 0 || strcmp(token, "y") == 0) {
        if (count >= 4u) {
            scan_path_add_point(ctx, path, operands[count - 4u].number,
                                operands[count - 3u].number);
            scan_path_add_point(ctx, path, operands[count - 2u].number,
                                operands[count - 1u].number);
            path->any = 1;
            path->has_nonrect = 1;
        }
        return;
    }
    if (strcmp(token, "h") == 0) {
        return;
    }
    if (strcmp(token, "W") == 0 || strcmp(token, "W*") == 0) {
        path->pending_clip = 1;
        path->pending_approx = path->has_nonrect || path->rect_count != 1u ||
                               !path->bbox_valid;
        if (path->bbox_valid) {
            path->pending_rect = path->bbox;
        } else {
            scan_rect_reset(&path->pending_rect);
        }
        return;
    }
    if (strcmp(token, "f") == 0 || strcmp(token, "F") == 0 ||
        strcmp(token, "f*") == 0 || strcmp(token, "S") == 0 ||
        strcmp(token, "s") == 0 || strcmp(token, "B") == 0 ||
        strcmp(token, "B*") == 0 || strcmp(token, "b") == 0 ||
        strcmp(token, "b*") == 0 || strcmp(token, "n") == 0) {
        scan_handle_path_paint(ctx, path, token);
        return;
    }
    if (strcmp(token, "sh") == 0) {
        ctx->scan->vector_paint = 1;
        return;
    }
    if (strcmp(token, "BDC") == 0) {
        scan_handle_bdc(ctx, operands, count, data, token_end);
        return;
    }
    if (strcmp(token, "BMC") == 0) {
        scan_handle_bmc(ctx, operands, count);
        return;
    }
    if (strcmp(token, "EMC") == 0) {
        scan_handle_emc(ctx, token_start);
        return;
    }
}

static void scan_walk(T13ScanCtx *ctx, const uint8_t *data, size_t size,
                      int root_scope) {
    QwPdfContentLexer lexer;
    T13Operand operands[T13_MAX_OPERANDS];
    size_t operand_count = 0u;
    size_t guard = 0u;
    T13PathState path;

    (void)root_scope;
    scan_path_reset(&path);
    lexer.data = data;
    lexer.size = size;
    lexer.position = 0u;
    lexer.arena = ctx->arena;
    while (lexer.position < lexer.size && guard < 2000000u && !ctx->failed) {
        uint8_t c;
        guard++;
        scan_skip_space(&lexer);
        if (lexer.position >= lexer.size) {
            break;
        }
        c = lexer.data[lexer.position];
        if (c == '(' ||
            (c == '<' && !(lexer.position + 1u < lexer.size &&
                           lexer.data[lexer.position + 1u] == '<'))) {
            size_t start = lexer.position;
            uint8_t *decoded = NULL;
            size_t decoded_size = 0u;
            T13Operand operand;
            int ok = c == '('
                         ? qw_pdf_read_literal(&lexer, &decoded, &decoded_size)
                         : qw_pdf_read_hex(&lexer, &decoded, &decoded_size);
            if (!ok) {
                break;
            }
            memset(&operand, 0, sizeof(operand));
            operand.kind = T13_OP_STRING;
            operand.raw_start = (uint64_t)start;
            operand.raw_end = (uint64_t)lexer.position;
            if (operand_count < T13_MAX_OPERANDS) {
                operands[operand_count++] = operand;
            }
            continue;
        }
        if (c == '<' && lexer.position + 1u < lexer.size &&
            lexer.data[lexer.position + 1u] == '<') {
            size_t start = lexer.position;
            T13Operand operand;
            if (!scan_skip_dict(&lexer, 0)) {
                break;
            }
            memset(&operand, 0, sizeof(operand));
            operand.kind = T13_OP_DICT;
            operand.raw_start = (uint64_t)start;
            operand.raw_end = (uint64_t)lexer.position;
            if (operand_count < T13_MAX_OPERANDS) {
                operands[operand_count++] = operand;
            }
            continue;
        }
        if (c == '[') {
            T13Operand operand;
            memset(&operand, 0, sizeof(operand));
            scan_parse_array_items(ctx, &lexer, &operand);
            if (ctx->failed) {
                break;
            }
            operand.raw_start = 0u;
            operand.raw_end = (uint64_t)lexer.position;
            if (operand_count < T13_MAX_OPERANDS) {
                operands[operand_count++] = operand;
            }
            continue;
        }
        if (c == '/') {
            T13Operand operand;
            memset(&operand, 0, sizeof(operand));
            operand.kind = T13_OP_NAME;
            operand.name = qw_pdf_read_name(&lexer);
            if (operand_count < T13_MAX_OPERANDS) {
                operands[operand_count++] = operand;
            }
            continue;
        }
        if (c == '+' || c == '-' || c == '.' || (c >= '0' && c <= '9')) {
            double number = 0.0;
            T13Operand operand;
            if (!qw_pdf_read_number(&lexer, &number)) {
                lexer.position++;
                continue;
            }
            memset(&operand, 0, sizeof(operand));
            operand.kind = T13_OP_NUMBER;
            operand.number = number;
            if (operand_count < T13_MAX_OPERANDS) {
                operands[operand_count++] = operand;
            }
            continue;
        }
        {
            char token[32];
            uint64_t token_start = (uint64_t)lexer.position;
            uint64_t token_end;
            if (qw_pdf_read_token_text(&lexer, token, sizeof(token))) {
                token_end = (uint64_t)lexer.position;
                if (strcmp(token, "BI") == 0) {
                    scan_record_image_paint(ctx, !scan_oc_hidden_now(ctx));
                    scan_skip_inline_image(&lexer);
                    operand_count = 0u;
                    continue;
                }
                if (operand_count > 0u) {
                    operands[operand_count - 1u].raw_end = token_end;
                }
                scan_dispatch(ctx, token, operands, operand_count, data,
                              token_start, token_end, &path);
                operand_count = 0u;
            } else {
                lexer.position++;
            }
        }
    }
    if (guard >= 2000000u) {
        scan_warn(ctx, QW_PDF_PAGE_ANALYSIS_WARN_CONTENT_INCOMPLETE,
                  "content stream operator limit reached during the analysis",
                  NULL);
    }
    scan_close_mc(ctx, size);
}

/* ---------------------------------------------------------------- entry --- */

void t13_scan_init(T13Scan *scan, QwPdfDocument *document,
                   const QwPdfPage *page, QwArena *arena) {
    memset(scan, 0, sizeof(*scan));
    scan->document = document;
    scan->page = page;
    scan->arena = arena;
}

int t13_scan_page(QwPdfDocument *document, const QwPdfPage *page,
                  QwArena *arena, T13Scan *scan, QwReport *report,
                  QwError *error) {
    T13ScanCtx ctx;

    memset(&ctx, 0, sizeof(ctx));
    ctx.document = document;
    ctx.page = page;
    ctx.arena = arena;
    ctx.scan = scan;
    ctx.report = report;
    ctx.state.ctm = scan_identity();
    ctx.state.fill_rgb[0] = ctx.state.fill_rgb[1] = ctx.state.fill_rgb[2] = 0.0;
    ctx.state.stroke_rgb[0] = ctx.state.stroke_rgb[1] = ctx.state.stroke_rgb[2] = 0.0;
    ctx.state.fill_known = 1;
    ctx.state.stroke_known = 1;
    ctx.state.fill_cs = 1;
    ctx.state.stroke_cs = 1;
    ctx.state.fill_alpha = 1.0;
    ctx.state.stroke_alpha = 1.0;
    scan_load_oc(&ctx);

    scan->scopes[0].content =
        page->content.size > 0u ? page->content.data : NULL;
    scan->scopes[0].size = page->content.size;
    scan->scopes[0].object_number = 0;
    scan->scopes[0].generation = 0;
    scan->scope_count = 1u;
    ctx.resources = page->resources;
    ctx.scope = 0u;
    ctx.depth = 0u;

    scan_walk(&ctx, page->content.data, page->content.size, 1);
    if (ctx.failed) {
        if (error != NULL) {
            *error = ctx.error;
        }
        return ctx.status;
    }
    return QW_STATUS_OK;
}
