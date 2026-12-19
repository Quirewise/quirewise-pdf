/*
 * T13 content-re-walk paint state: optional-content visibility (default /D
 * configuration, OCMD policies), colour and ExtGState state, path/clip
 * tracking, rectangle fills and image paints. See pdf_page_scan_internal.h.
 */

#include "pdf_page_scan_internal.h"

#include <string.h>

/* ------------------------------------------------------ optional content --- */

static int scan_obj_in_array(QwPdfDocument *document, QwPdfObj *array,
                             QwPdfObj *target) {
    size_t count;
    size_t index;
    if (array == NULL || array->kind != QW_PDF_ARRAY || target == NULL) {
        return 0;
    }
    count = array->value.array.count;
    for (index = 0u; index < count; ++index) {
        QwPdfObj *entry = qw_pdf_resolve(
            document, qw_pdf_array_get(document, array, index));
        if (entry == target) {
            return 1;
        }
        if (entry != NULL && target->object_number != 0 &&
            entry->object_number == target->object_number &&
            entry->generation == target->generation) {
            return 1;
        }
    }
    return 0;
}

void scan_load_oc(T13ScanCtx *ctx) {
    QwPdfDocument *document = ctx->document;
    QwPdfObj *root = qw_pdf_resolve(document, document->root);
    QwPdfObj *oc_props;
    QwPdfObj *config;
    QwPdfObj *as;
    const char *base;

    oc_props = qw_pdf_resolve(document,
                              scan_dict_get(document, root, "OCProperties"));
    if (oc_props == NULL || oc_props->kind != QW_PDF_DICT) {
        return;
    }
    config = qw_pdf_resolve(document,
                            scan_dict_get(document, oc_props, "D"));
    if (config == NULL || config->kind != QW_PDF_DICT) {
        return;
    }
    ctx->oc_config = config;
    ctx->oc_on = qw_pdf_resolve(document, scan_dict_get(document, config, "ON"));
    ctx->oc_off =
        qw_pdf_resolve(document, scan_dict_get(document, config, "OFF"));
    base = qw_pdf_obj_name(document, scan_dict_get(document, config, "BaseState"));
    ctx->oc_base_off = base != NULL && strcmp(base, "OFF") == 0;
    as = qw_pdf_resolve(document, scan_dict_get(document, config, "AS"));
    if (as != NULL && as->kind == QW_PDF_ARRAY && as->value.array.count > 0u) {
        ctx->oc_has_as = 1;
    }
}

int scan_oc_obj_visible(T13ScanCtx *ctx, QwPdfObj *oc, int depth) {
    QwPdfDocument *document = ctx->document;
    const char *type;
    QwPdfObj *members;
    QwPdfObj *ve;
    int state;

    oc = qw_pdf_resolve(document, oc);
    if (oc == NULL || oc->kind != QW_PDF_DICT || depth > 8) {
        return 1;
    }
    type = qw_pdf_obj_name(document, scan_dict_get(document, oc, "Type"));
    members = qw_pdf_resolve(document, scan_dict_get(document, oc, "OCGs"));
    ve = qw_pdf_resolve(document, scan_dict_get(document, oc, "VE"));
    if (ve != NULL) {
        ctx->scan->oc_partial = 1;
        return 1;
    }
    if ((type != NULL && strcmp(type, "OCMD") == 0) ||
        (members != NULL && members->kind == QW_PDF_ARRAY)) {
        const char *policy;
        size_t count = 0u;
        size_t index;
        int any_on = 0;
        int all_on = 1;
        int any_off = 0;
        int all_off = 1;

        if (members == NULL || members->kind != QW_PDF_ARRAY) {
            return 1;
        }
        for (index = 0u; index < members->value.array.count; ++index) {
            QwPdfObj *member = qw_pdf_resolve(
                document, qw_pdf_array_get(document, members, index));
            int value;
            if (member == NULL) {
                continue;
            }
            value = scan_oc_obj_visible(ctx, member, depth + 1);
            count++;
            if (value) {
                any_on = 1;
                all_off = 0;
            } else {
                any_off = 1;
                all_on = 0;
            }
        }
        if (count == 0u) {
            return 1;
        }
        policy = qw_pdf_obj_name(document, scan_dict_get(document, oc, "P"));
        if (policy != NULL && strcmp(policy, "AllOn") == 0) {
            return all_on;
        }
        if (policy != NULL && strcmp(policy, "AnyOff") == 0) {
            return any_off;
        }
        if (policy != NULL && strcmp(policy, "AllOff") == 0) {
            return all_off;
        }
        return any_on;
    }
    state = ctx->oc_base_off ? 0 : 1;
    if (ctx->oc_off != NULL && scan_obj_in_array(document, ctx->oc_off, oc)) {
        state = 0;
    } else if (ctx->oc_on != NULL &&
               scan_obj_in_array(document, ctx->oc_on, oc)) {
        state = 1;
    }
    if (ctx->oc_has_as) {
        ctx->scan->oc_partial = 1;
    }
    return state;
}

void scan_record_fill(T13ScanCtx *ctx, const T13PathState *path) {
    T13Scan *scan = ctx->scan;
    T13FillPaint *fill;
    int failed = 0;
    int known;

    known = ctx->state.fill_known && !path->has_nonrect &&
            path->rect_count == 1u && path->bbox_valid;
    if (!known || ctx->state.fill_alpha <= 0.0 || scan_oc_hidden_now(ctx)) {
        return;
    }
    scan->fills = (T13FillPaint *)t13_arena_grow(
        ctx->arena, scan->fills, &scan->fill_cap, sizeof(*fill),
        scan->fill_count + 1u, &failed);
    if (failed) {
        scan_fail(ctx, QW_STATUS_ERR_OUT_OF_MEMORY,
                  QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                  "cannot record filled rectangle");
        return;
    }
    fill = &scan->fills[scan->fill_count++];
    fill->paint_seq = ++scan->paint_seq;
    fill->bbox = path->bbox;
    fill->rgb = scan_rgb_pack(ctx->state.fill_rgb);
    fill->known = 1u;
    fill->alpha = ctx->state.fill_alpha;
}

void scan_record_image_paint(T13ScanCtx *ctx, int visible) {
    T13Scan *scan = ctx->scan;
    T13ImagePaint *paint;
    int failed = 0;
    QwPdfLayoutPoint p;
    static const double unit[4][2] = {{0.0, 0.0},
                                      {1.0, 0.0},
                                      {1.0, 1.0},
                                      {0.0, 1.0}};
    size_t index;

    scan->images = (T13ImagePaint *)t13_arena_grow(
        ctx->arena, scan->images, &scan->image_cap, sizeof(*paint),
        scan->image_count + 1u, &failed);
    if (failed) {
        scan_fail(ctx, QW_STATUS_ERR_OUT_OF_MEMORY,
                  QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                  "cannot record image paint");
        return;
    }
    paint = &scan->images[scan->image_count++];
    memset(paint, 0, sizeof(*paint));
    paint->paint_seq = ++scan->paint_seq;
    paint->alpha = ctx->state.fill_alpha;
    paint->visible = visible ? 1u : 0u;
    for (index = 0u; index < 4u; ++index) {
        p = scan_apply(&ctx->state.ctm, unit[index][0], unit[index][1]);
        if (index == 0u) {
            paint->bbox.x0 = paint->bbox.x1 = p.x;
            paint->bbox.y0 = paint->bbox.y1 = p.y;
        } else {
            if (p.x < paint->bbox.x0) paint->bbox.x0 = p.x;
            if (p.x > paint->bbox.x1) paint->bbox.x1 = p.x;
            if (p.y < paint->bbox.y0) paint->bbox.y0 = p.y;
            if (p.y > paint->bbox.y1) paint->bbox.y1 = p.y;
        }
    }
}

/* --------------------------------------------------------- paths & colors --- */

void scan_path_reset(T13PathState *path) {
    memset(path, 0, sizeof(*path));
    scan_rect_reset(&path->bbox);
}

void scan_path_add_point(T13ScanCtx *ctx, T13PathState *path, double x,
                                double y) {
    QwPdfLayoutPoint p = scan_apply(&ctx->state.ctm, x, y);
    scan_rect_add_point(&path->bbox, &path->bbox_valid, p.x, p.y);
}

void scan_handle_re(T13ScanCtx *ctx, T13PathState *path,
                           const T13Operand *operands, size_t count) {
    double x, y, w, h;
    QwPdfLayoutPoint corners[4];
    int valid = 0;
    QwPdfLayoutRect rect;
    size_t index;
    if (count < 4u) {
        return;
    }
    x = operands[count - 4u].number;
    y = operands[count - 3u].number;
    w = operands[count - 2u].number;
    h = operands[count - 1u].number;
    corners[0] = scan_apply(&ctx->state.ctm, x, y);
    corners[1] = scan_apply(&ctx->state.ctm, x + w, y);
    corners[2] = scan_apply(&ctx->state.ctm, x + w, y + h);
    corners[3] = scan_apply(&ctx->state.ctm, x, y + h);
    memset(&rect, 0, sizeof(rect));
    for (index = 0u; index < 4u; ++index) {
        scan_rect_add_point(&rect, &valid, corners[index].x, corners[index].y);
    }
    if (!valid) {
        return;
    }
    if (path->bbox_valid) {
        scan_rect_union(&path->bbox, &rect);
    } else {
        path->bbox = rect;
        path->bbox_valid = 1;
    }
    path->any = 1;
    path->rect_count++;
}

static void scan_apply_clip(T13ScanCtx *ctx, T13PathState *path) {
    if (!path->pending_clip) {
        return;
    }
    path->pending_clip = 0;
    if (!path->any || path->pending_rect.x1 <= path->pending_rect.x0 ||
        path->pending_rect.y1 <= path->pending_rect.y0) {
        if (path->any && path->pending_approx) {
            ctx->state.clip_approx = 1;
            ctx->scan->clip_approx_seen = 1;
            return;
        }
        if (path->any) {
            /* Empty clipping path: nothing is visible afterwards. */
            ctx->state.clip_valid = 1;
            ctx->state.clip_x0 = 0.0;
            ctx->state.clip_y0 = 0.0;
            ctx->state.clip_x1 = 0.0;
            ctx->state.clip_y1 = 0.0;
        }
        return;
    }
    if (path->pending_approx) {
        ctx->state.clip_approx = 1;
        ctx->scan->clip_approx_seen = 1;
    }
    if (!ctx->state.clip_valid) {
        ctx->state.clip_valid = 1;
        ctx->state.clip_x0 = path->pending_rect.x0;
        ctx->state.clip_y0 = path->pending_rect.y0;
        ctx->state.clip_x1 = path->pending_rect.x1;
        ctx->state.clip_y1 = path->pending_rect.y1;
        return;
    }
    if (path->pending_rect.x0 > ctx->state.clip_x0)
        ctx->state.clip_x0 = path->pending_rect.x0;
    if (path->pending_rect.y0 > ctx->state.clip_y0)
        ctx->state.clip_y0 = path->pending_rect.y0;
    if (path->pending_rect.x1 < ctx->state.clip_x1)
        ctx->state.clip_x1 = path->pending_rect.x1;
    if (path->pending_rect.y1 < ctx->state.clip_y1)
        ctx->state.clip_y1 = path->pending_rect.y1;
}

void scan_handle_path_paint(T13ScanCtx *ctx, T13PathState *path,
                                   const char *token) {
    int has_fill = strcmp(token, "f") == 0 || strcmp(token, "F") == 0 ||
                   strcmp(token, "f*") == 0 || strcmp(token, "B") == 0 ||
                   strcmp(token, "B*") == 0 || strcmp(token, "b") == 0 ||
                   strcmp(token, "b*") == 0;
    int has_stroke = strcmp(token, "S") == 0 || strcmp(token, "s") == 0 ||
                     strcmp(token, "B") == 0 || strcmp(token, "B*") == 0 ||
                     strcmp(token, "b") == 0 || strcmp(token, "b*") == 0;
    if (strcmp(token, "n") == 0) {
        scan_apply_clip(ctx, path);
        scan_path_reset(path);
        return;
    }
    if ((has_fill && ctx->state.fill_alpha > 0.0) ||
        (has_stroke && ctx->state.stroke_alpha > 0.0)) {
        ctx->scan->vector_paint = 1;
    }
    if (has_fill) {
        scan_record_fill(ctx, path);
    }
    scan_apply_clip(ctx, path);
    scan_path_reset(path);
}

void scan_handle_color(T13ScanCtx *ctx, const char *token,
                              const T13Operand *operands, size_t count) {
    int stroke = token[0] == 'G' || token[0] == 'R' || token[0] == 'K' ||
                 strcmp(token, "SC") == 0 || strcmp(token, "SCN") == 0 ||
                 strcmp(token, "CS") == 0;
    if (strcmp(token, "g") == 0 || strcmp(token, "G") == 0) {
        if (count >= 1u) {
            scan_rgb_gray(operands[count - 1u].number,
                          stroke ? ctx->state.stroke_rgb : ctx->state.fill_rgb);
            if (stroke) {
                ctx->state.stroke_known = 1;
                ctx->state.stroke_cs = 1;
            } else {
                ctx->state.fill_known = 1;
                ctx->state.fill_cs = 1;
            }
        }
        return;
    }
    if (strcmp(token, "rg") == 0 || strcmp(token, "RG") == 0) {
        if (count >= 3u) {
            double *rgb = stroke ? ctx->state.stroke_rgb : ctx->state.fill_rgb;
            rgb[0] = scan_clamp01(operands[count - 3u].number);
            rgb[1] = scan_clamp01(operands[count - 2u].number);
            rgb[2] = scan_clamp01(operands[count - 1u].number);
            if (stroke) {
                ctx->state.stroke_known = 1;
                ctx->state.stroke_cs = 3;
            } else {
                ctx->state.fill_known = 1;
                ctx->state.fill_cs = 3;
            }
        }
        return;
    }
    if (strcmp(token, "k") == 0 || strcmp(token, "K") == 0) {
        if (count >= 4u) {
            double cmyk[4];
            cmyk[0] = operands[count - 4u].number;
            cmyk[1] = operands[count - 3u].number;
            cmyk[2] = operands[count - 2u].number;
            cmyk[3] = operands[count - 1u].number;
            scan_rgb_cmyk(cmyk, stroke ? ctx->state.stroke_rgb
                                       : ctx->state.fill_rgb);
            if (stroke) {
                ctx->state.stroke_known = 1;
                ctx->state.stroke_cs = 4;
            } else {
                ctx->state.fill_known = 1;
                ctx->state.fill_cs = 4;
            }
        }
        return;
    }
    if (strcmp(token, "cs") == 0 || strcmp(token, "CS") == 0) {
        const char *name = count >= 1u && operands[count - 1u].kind == T13_OP_NAME
                               ? operands[count - 1u].name
                               : NULL;
        int kind = 0;
        if (name != NULL) {
            if (strcmp(name, "DeviceGray") == 0 || strcmp(name, "G") == 0 ||
                strcmp(name, "CalGray") == 0) {
                kind = 1;
            } else if (strcmp(name, "DeviceRGB") == 0 ||
                       strcmp(name, "RGB") == 0 ||
                       strcmp(name, "CalRGB") == 0) {
                kind = 3;
            } else if (strcmp(name, "DeviceCMYK") == 0 ||
                       strcmp(name, "CMYK") == 0) {
                kind = 4;
            }
        }
        if (stroke) {
            ctx->state.stroke_cs = kind;
            ctx->state.stroke_known = kind != 0;
            if (kind != 0) {
                scan_rgb_gray(0.0, ctx->state.stroke_rgb);
            }
        } else {
            ctx->state.fill_cs = kind;
            ctx->state.fill_known = kind != 0;
            if (kind != 0) {
                scan_rgb_gray(0.0, ctx->state.fill_rgb);
            }
        }
        return;
    }
    if (strcmp(token, "sc") == 0 || strcmp(token, "scn") == 0 ||
        strcmp(token, "SC") == 0 || strcmp(token, "SCN") == 0) {
        int cs = stroke ? ctx->state.stroke_cs : ctx->state.fill_cs;
        double *rgb = stroke ? ctx->state.stroke_rgb : ctx->state.fill_rgb;
        int known = 0;
        size_t index;
        int all_numbers = count > 0u;
        for (index = 0u; index < count; ++index) {
            if (operands[index].kind != T13_OP_NUMBER) {
                all_numbers = 0;
                break;
            }
        }
        (void)index;
        if (all_numbers && cs == 1 && count == 1u) {
            scan_rgb_gray(operands[0].number, rgb);
            known = 1;
        } else if (all_numbers && cs == 3 && count == 3u) {
            rgb[0] = scan_clamp01(operands[0].number);
            rgb[1] = scan_clamp01(operands[1].number);
            rgb[2] = scan_clamp01(operands[2].number);
            known = 1;
        } else if (all_numbers && cs == 4 && count == 4u) {
            double cmyk[4];
            cmyk[0] = operands[0].number;
            cmyk[1] = operands[1].number;
            cmyk[2] = operands[2].number;
            cmyk[3] = operands[3].number;
            scan_rgb_cmyk(cmyk, rgb);
            known = 1;
        }
        if (stroke) {
            ctx->state.stroke_known = known;
        } else {
            ctx->state.fill_known = known;
        }
        return;
    }
}

void scan_handle_extgstate(T13ScanCtx *ctx, const char *name) {
    QwPdfObj *table;
    QwPdfObj *gs;
    QwPdfObj *value;

    if (name == NULL || ctx->resources == NULL) {
        return;
    }
    table = qw_pdf_resolve(
        ctx->document, scan_dict_get(ctx->document, ctx->resources, "ExtGState"));
    if (table == NULL || table->kind != QW_PDF_DICT) {
        return;
    }
    gs = qw_pdf_resolve(ctx->document,
                        qw_pdf_dict_get(ctx->document, table, name));
    if (gs == NULL || gs->kind != QW_PDF_DICT) {
        return;
    }
    value = qw_pdf_resolve(ctx->document, scan_dict_get(ctx->document, gs, "ca"));
    if (value != NULL && (value->kind == QW_PDF_INT || value->kind == QW_PDF_REAL)) {
        ctx->state.fill_alpha =
            scan_clamp01(qw_pdf_obj_number(ctx->document, value,
                                           ctx->state.fill_alpha));
    }
    value = qw_pdf_resolve(ctx->document, scan_dict_get(ctx->document, gs, "CA"));
    if (value != NULL && (value->kind == QW_PDF_INT || value->kind == QW_PDF_REAL)) {
        ctx->state.stroke_alpha =
            scan_clamp01(qw_pdf_obj_number(ctx->document, value,
                                           ctx->state.stroke_alpha));
    }
    value = scan_dict_get(ctx->document, gs, "OC");
    if (value != NULL) {
        T13Props props;
        memset(&props, 0, sizeof(props));
        scan_apply_oc_object(ctx, value, &props);
        ctx->state.gs_oc_off = props.oc_off;
    }
}

