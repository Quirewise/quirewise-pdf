/*
 * T07/T09 K1 record emission for horizontal and vertical text
 * (pdf_horizontal_internal.h).
 *
 * One decoded character code becomes:
 *   source  - raw byte interval + code/CID/GID/Unicode/mapping provenance;
 *   glyph   - only for non-blank codes: em matrix, origin, unit baseline,
 *             page advance, selection quad, ink envelope and visibility;
 *   cluster - one per code: glyphless BLANK for whitespace, otherwise the
 *             glyph's geometry and mapping (T10 may merge/reorder later).
 *
 * The pen is moved exactly once per code, by qw_pdf_text_state_advance()
 * (horizontal) or qw_pdf_text_state_advance_vertical() (WMode 1), after the
 * placement was computed; rendering branches do not touch it.  Vertical
 * glyph placement (vertical origin / W2 position vector / vertical cell) is
 * computed by pdf_vertical_layout.h; the advance formulas live in
 * pdf_text_state.h.
 */

#include "pdf_horizontal_internal.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "pdf_string_source.h"

static int emit_scalar_whitespace(uint32_t cp) {
    switch (cp) {
    case 0x0009u:
    case 0x000Au:
    case 0x000Bu:
    case 0x000Cu:
    case 0x000Du:
    case 0x0020u:
    case 0x0085u:
    case 0x00A0u:
    case 0x1680u:
    case 0x2028u:
    case 0x2029u:
    case 0x202Fu:
    case 0x205Fu:
    case 0x3000u:
        return 1;
    default:
        break;
    }
    return cp >= 0x2000u && cp <= 0x200Au;
}

/* A code is glyphless blank when its mapped Unicode is all whitespace, or
 * when an unmapped single-byte word-space code (0x20) has no glyph mapping.
 * Unmapped non-space codes stay drawable/positionable. */
static int emit_code_is_blank(const QwPdfEmitCode *code, int is_word_space) {
    uint32_t index;
    if (code->unicode_count == 0u) {
        return is_word_space;
    }
    for (index = 0u; index < code->unicode_count; ++index) {
        if (!emit_scalar_whitespace(code->unicode[index])) {
            return 0;
        }
    }
    return 1;
}

static QwPdfLayoutMatrix emit_combined(const QwPdfTextState *state) {
    QwPdfLayoutMatrix c;
    /* Tm x CTM (row-vector composition). */
    c.a = state->text_matrix.a * state->ctm.a +
          state->text_matrix.b * state->ctm.c;
    c.b = state->text_matrix.a * state->ctm.b +
          state->text_matrix.b * state->ctm.d;
    c.c = state->text_matrix.c * state->ctm.a +
          state->text_matrix.d * state->ctm.c;
    c.d = state->text_matrix.c * state->ctm.b +
          state->text_matrix.d * state->ctm.d;
    c.e = state->text_matrix.e * state->ctm.a +
          state->text_matrix.f * state->ctm.c + state->ctm.e;
    c.f = state->text_matrix.e * state->ctm.b +
          state->text_matrix.f * state->ctm.d + state->ctm.f;
    return c;
}

static QwPdfLayoutPoint emit_pen(const QwPdfTextState *state) {
    QwPdfLayoutMatrix c = emit_combined(state);
    QwPdfLayoutPoint p;
    /* Tm x CTM applied to (0, rise). */
    p.x = c.c * state->rise + c.e;
    p.y = c.d * state->rise + c.f;
    return p;
}

static void emit_trace_glyph(QwPdfHorizontalContext *ctx,
                             const QwPdfTextState *before,
                             const QwPdfTextState *after,
                             const QwPdfTextPlacement *place,
                             const QwPdfVerticalPlacement *vertical_place,
                             const QwPdfVerticalGlyphMetric *vertical_metric,
                             uint32_t source_id,
                             const QwPdfEmitCode *code,
                             QwPdfMetricSource metric_source,
                             QwPdfInkSource ink_source,
                             uint32_t font_id, uint32_t scope) {
    QwPdfTextTraceEvent event;
    if (ctx->trace == NULL) {
        return;
    }
    memset(&event, 0, sizeof(event));
    event.kind = QW_PDF_TEXT_TRACE_GLYPH;
    event.scope = scope;
    event.font = font_id;
    event.source = source_id;
    event.code = code->code;
    event.metric_source = (uint32_t)metric_source;
    event.ink_source = (uint32_t)ink_source;
    event.width_1000 = place->width_1000;
    event.advance_text = place->advance_text;
    event.rise = before->rise;
    event.before = before->text_matrix;
    event.after = after->text_matrix;
    event.ctm = before->ctm;
    if (vertical_place != NULL) {
        event.origin = vertical_place->vertical_origin;
        event.vertical_origin_x = vertical_place->vertical_origin.x;
        event.vertical_origin_y = vertical_place->vertical_origin.y;
        if (vertical_metric != NULL) {
            event.vertical_w1y = vertical_metric->w1y;
            event.vertical_v1x = vertical_metric->v1x;
            event.vertical_v1y = vertical_metric->v1y;
            event.vertical_metric_source = (uint32_t)vertical_metric->source;
            event.vertical_v1x_from_width =
                vertical_metric->v1x_from_width != 0 ? 1u : 0u;
        }
    } else {
        event.origin = place->origin;
    }
    event.advance = place->advance;
    qw_pdf_horizontal_trace(ctx, &event);
}

static int emit_builder_failed(QwPdfHorizontalContext *ctx, QwStatus status,
                               const QwError *error) {
    if (ctx->failed) {
        return 0;
    }
    qw_pdf_horizontal_fail_error(ctx, status, error);
    return 0;
}

static int emit_add_source(QwPdfHorizontalContext *ctx,
                           const QwPdfEmitCode *code,
                           QwPdfHorizontalFont *font, uint32_t glyph_first,
                           uint32_t glyph_count, int is_blank,
                           uint32_t *out_source) {
    QwPdfLayoutSourceDesc desc;
    QwError error;
    QwStatus status;
    if (code->mapped != NULL) {
        qw_pdf_mapped_code_fill_source_desc(code->mapped, ctx->scope,
                                            font->k1_font, glyph_first,
                                            glyph_count, &desc);
    } else {
        memset(&desc, 0, sizeof(desc));
        desc.offset = code->source_offset;
        desc.scope = ctx->scope;
        desc.font = font->k1_font;
        desc.cid = code->cid;
        desc.flags = code->source_flags;
        desc.span = code->source_span;
        desc.byte_length = code->byte_length;
        memcpy(desc.code_bytes, code->code_bytes, sizeof(desc.code_bytes));
        desc.mapping_source = code->mapping_source;
        desc.confidence = code->confidence;
        desc.unicode = code->unicode_count > 0u ? code->unicode : NULL;
        desc.unicode_count = code->unicode_count;
        desc.cluster = QW_PDF_LAYOUT_NO_CLUSTER;
        desc.glyph_first = glyph_first;
        desc.glyph_count = glyph_count;
    }
    if (is_blank) {
        desc.flags |= QW_PDF_LAYOUT_SOURCE_FLAG_GLYPHLESS |
                      QW_PDF_LAYOUT_SOURCE_FLAG_WHITESPACE;
    }
    qw_error_clear(&error);
    status = qw_pdf_layout_builder_add_source(ctx->builder, &desc, out_source,
                                              &error);
    if (status != QW_STATUS_OK) {
        return emit_builder_failed(ctx, status, &error);
    }
    return 1;
}

static int emit_add_cluster(QwPdfHorizontalContext *ctx,
                            const QwPdfEmitCode *code,
                            const QwPdfTextPlacement *place,
                            QwPdfLayoutWritingMode writing_mode,
                            QwPdfLayoutDirection direction,
                            uint32_t visibility, uint32_t source_id,
                            uint32_t glyph_first, uint32_t glyph_count,
                            const QwPdfLayoutRect *ink_bounds,
                            uint32_t ink_flags, int is_blank,
                            uint32_t *out_cluster) {
    QwPdfLayoutClusterDesc desc;
    QwError error;
    QwStatus status;
    memset(&desc, 0, sizeof(desc));
    desc.selection_quad = place->selection_quad;
    desc.ink_bounds = *ink_bounds;
    desc.origin = place->origin;
    desc.baseline = place->baseline;
    desc.advance = place->advance;
    desc.logical_index = QW_PDF_LAYOUT_NO_INDEX;
    desc.paint_index = QW_PDF_LAYOUT_NO_INDEX;
    desc.source_first = source_id;
    desc.source_count = 1u;
    desc.glyph_first = glyph_first;
    desc.glyph_count = glyph_count;
    desc.ink_flags = ink_flags;
    desc.visibility = visibility;
    desc.writing_mode = writing_mode;
    desc.direction = direction;
    desc.mapping_source = code->mapping_source;
    desc.confidence = code->confidence;
    desc.unicode_count = code->unicode_count;
    desc.unicode = code->unicode_count > 0u ? code->unicode : NULL;
    if (is_blank) {
        desc.flags |= QW_PDF_LAYOUT_CLUSTER_FLAG_GLYPHLESS |
                      QW_PDF_LAYOUT_CLUSTER_FLAG_WHITESPACE;
    }
    if (writing_mode == QW_PDF_LAYOUT_WRITING_VERTICAL) {
        desc.flags |= QW_PDF_LAYOUT_CLUSTER_FLAG_VERTICAL;
    }
    if ((code->source_flags & QW_PDF_LAYOUT_SOURCE_FLAG_UNMAPPED) != 0u) {
        desc.flags |= QW_PDF_LAYOUT_CLUSTER_FLAG_UNMAPPED;
    }
    qw_error_clear(&error);
    status = qw_pdf_layout_builder_add_cluster(ctx->builder, &desc,
                                               out_cluster, &error);
    if (status != QW_STATUS_OK) {
        return emit_builder_failed(ctx, status, &error);
    }
    return 1;
}

/* True for a WMode 1 (Identity-V or embedded /WMode 1 CMap) font selected by
 * T04's mapping engine. */
static int emit_font_is_vertical(const QwPdfHorizontalFont *font) {
    return font->mapping != NULL &&
           font->info.writing_mode == QW_PDF_LAYOUT_WRITING_VERTICAL;
}

/* Loads /W2 and /DW2 once for a vertical font.  Returns 1 when the page build
 * must stop (allocation failure latched into the context), 0 otherwise. */
static int emit_ensure_vertical_metrics(QwPdfHorizontalContext *ctx,
                                        QwPdfHorizontalFont *font) {
    QwError error;
    int status;
    if (font->vertical_metrics_loaded) {
        return 0;
    }
    font->vertical_metrics_loaded = 1;
    qw_error_clear(&error);
    if (font->font_dict != NULL) {
        status = qw_pdf_vertical_metrics_load(ctx->document, font->font_dict,
                                              ctx->arena,
                                              &font->vertical_metrics,
                                              &error);
        if (status == QW_STATUS_OK) {
            goto loaded;
        }
        if (status == QW_STATUS_ERR_OUT_OF_MEMORY) {
            qw_pdf_horizontal_fail_error(ctx, (QwStatus)status, &error);
            return 1;
        }
        /* Unusable optional data (invalid argument) falls through to the
         * documented PDF defaults below. */
    }
    memset(&font->vertical_metrics, 0, sizeof(font->vertical_metrics));
    font->vertical_metrics.dw2_v1y = 880.0;
    font->vertical_metrics.dw2_w1y = -1000.0;
    font->vertical_metrics.fallback_defaults = 1;
loaded:
    if (font->vertical_metrics.fallback_defaults &&
        !font->warned_vertical_metrics) {
        font->warned_vertical_metrics = 1;
        qw_pdf_horizontal_warn(
            ctx, 0u, QW_PDF_TEXT_WARN_VERTICAL_METRICS,
            "vertical metrics unavailable (not a composite font or no "
            "CIDFont); using the PDF defaults DW2 [880 -1000] and w0/2",
            font->resource_name != NULL ? font->resource_name : "(unnamed)");
    }
    return 0;
}

static void emit_code(QwPdfHorizontalContext *ctx, const QwPdfEmitCode *code,
                      QwPdfHorizontalFont *font, int is_type0) {
    QwPdfTextPlacement place;
    QwPdfVerticalPlacement vertical_place;
    QwPdfVerticalGlyphMetric vertical_metric;
    const QwPdfVerticalPlacement *vplace_ptr = NULL;
    const QwPdfVerticalGlyphMetric *vmetric_ptr = NULL;
    QwPdfLayoutRect ink_bounds;
    QwPdfInkSource ink_source = QW_PDF_INK_SOURCE_NONE;
    uint32_t ink_flags = QW_PDF_LAYOUT_INK_UNKNOWN;
    QwPdfMetricSource metric_source = QW_PDF_METRIC_ESTIMATE;
    QwPdfLayoutWritingMode writing_mode = QW_PDF_LAYOUT_WRITING_HORIZONTAL;
    QwPdfLayoutDirection direction = QW_PDF_LAYOUT_DIRECTION_LTR;
    uint32_t visibility;
    uint32_t source_id = 0u;
    uint32_t glyph_id = 0u;
    uint32_t cluster_id = 0u;
    uint32_t glyph_first;
    uint32_t glyph_count;
    int is_word_space;
    int is_blank;
    int estimate = 0;
    int vertical;
    double width;
    QwPdfTextState before;
    QwPdfTextState after;

    if (ctx->failed) {
        return;
    }
    vertical = emit_font_is_vertical(font);
    is_word_space = (!is_type0 && code->code == 0x20u) ? 1 : 0;
    is_blank = emit_code_is_blank(code, is_word_space);
    width = vertical ? 1000.0 : 500.0;
    if (font->metrics_loaded) {
        width = qw_pdf_horizontal_width(&font->metrics, code->code, code->cid,
                                        &metric_source, &estimate);
    } else {
        metric_source = QW_PDF_METRIC_ESTIMATE;
        estimate = 1;
    }
    if (estimate && !font->warned_estimate) {
        font->warned_estimate = 1;
        {
            char detail[160];
            snprintf(detail, sizeof(detail), "%s",
                     font->resource_name != NULL ? font->resource_name
                                                 : "(unnamed)");
            qw_pdf_horizontal_warn(ctx, 0u, QW_PDF_TEXT_WARN_METRIC_ESTIMATE,
                                   vertical
                                       ? "glyph width estimated at 1000/1000 "
                                         "em; the default v1x is w0/2"
                                       : "glyph width estimated at 500/1000 "
                                         "em; no PDF width or standard-14 "
                                         "metric available",
                                   detail);
        }
    }
    if (vertical) {
        if (emit_ensure_vertical_metrics(ctx, font)) {
            return;
        }
        memset(&vertical_metric, 0, sizeof(vertical_metric));
        qw_pdf_vertical_metric_lookup(&font->vertical_metrics, code->cid,
                                      code->code, width, &vertical_metric);
        qw_pdf_vertical_place(&ctx->state, width, is_word_space,
                              &vertical_metric, &vertical_place);
        place = vertical_place.placement;
        writing_mode = QW_PDF_LAYOUT_WRITING_VERTICAL;
        direction = vertical_place.direction;
        vplace_ptr = &vertical_place;
        vmetric_ptr = &vertical_metric;
    } else {
        qw_pdf_text_state_place(&ctx->state, width, is_word_space, &place);
    }
    {
        uint32_t ink = QW_PDF_LAYOUT_INK_UNKNOWN;
        if (ctx->state.render_mode == 3u || ctx->state.render_mode == 7u) {
            visibility = QW_PDF_LAYOUT_VISIBILITY_INVISIBLE;
        } else if (font->unresolved) {
            visibility = QW_PDF_LAYOUT_VISIBILITY_UNKNOWN;
        } else {
            visibility = QW_PDF_LAYOUT_VISIBILITY_VISIBLE;
        }
        qw_pdf_horizontal_ink(font->metrics_loaded ? &font->metrics : NULL,
                              code->gid, &place.matrix, is_blank, visibility,
                              width, &ink_bounds, &ink, &ink_source);
        ink_flags = ink;
    }
    before = ctx->state;
    after = ctx->state;
    if (vertical) {
        qw_pdf_text_state_advance_vertical(&after, place.advance_text);
    } else {
        qw_pdf_text_state_advance(&after, place.advance_text);
    }

    glyph_first = is_blank ? 0u : ctx->glyph_count;
    glyph_count = is_blank ? 0u : 1u;
    if (!emit_add_source(ctx, code, font, glyph_first, glyph_count, is_blank,
                         &source_id)) {
        return;
    }
    ctx->source_count = source_id + 1u;

    if (is_blank) {
        if (!emit_add_cluster(ctx, code, &place, writing_mode, direction,
                              QW_PDF_LAYOUT_VISIBILITY_BLANK, source_id, 0u,
                              0u, &ink_bounds, ink_flags, 1, &cluster_id)) {
            return;
        }
        ctx->cluster_count++;
        emit_trace_glyph(ctx, &before, &after, &place, vplace_ptr,
                         vmetric_ptr, source_id, code, metric_source,
                         ink_source, font->k1_font, ctx->scope);
        ctx->state = after;
        return;
    }

    {
        QwPdfLayoutGlyphDesc glyph;
        QwError error;
        QwStatus status;
        memset(&glyph, 0, sizeof(glyph));
        if (code->mapped != NULL) {
            qw_pdf_mapped_code_fill_glyph_desc(code->mapped, font->k1_font,
                                               &glyph);
        } else {
            glyph.font = font->k1_font;
            glyph.cid = QW_PDF_LAYOUT_NO_CID;
            glyph.gid = QW_PDF_LAYOUT_NO_GID;
            glyph.mapping_source = QW_PDF_LAYOUT_MAP_NONE;
            glyph.confidence = QW_PDF_LAYOUT_CONFIDENCE_UNKNOWN;
            glyph.unicode = NULL;
            glyph.unicode_count = 0u;
            glyph.flags = QW_PDF_LAYOUT_GLYPH_FLAG_UNMAPPED;
        }
        glyph.matrix = place.matrix;
        glyph.origin = place.origin;
        glyph.baseline = place.baseline;
        glyph.advance = place.advance;
        glyph.selection_quad = place.selection_quad;
        glyph.ink_bounds = ink_bounds;
        glyph.ink_flags = ink_flags;
        glyph.visibility = visibility;
        glyph.writing_mode = writing_mode;
        glyph.direction = direction;
        glyph.source_first = source_id;
        glyph.source_count = 1u;
        glyph.cluster = QW_PDF_LAYOUT_NO_CLUSTER;
        glyph.logical_index = QW_PDF_LAYOUT_NO_INDEX;
        glyph.paint_index = QW_PDF_LAYOUT_NO_INDEX;
        glyph.offset = 0u;
        glyph.scope = 0u;
        glyph.span = 0u;
        glyph.byte_length = 0u;
        if (fabs(place.advance.dx) < 1e-12 && fabs(place.advance.dy) < 1e-12) {
            glyph.flags |= QW_PDF_LAYOUT_GLYPH_FLAG_ZERO_ADVANCE;
        }
        qw_error_clear(&error);
        status = qw_pdf_layout_builder_add_glyph(ctx->builder, &glyph,
                                                 &glyph_id, &error);
        if (status != QW_STATUS_OK) {
            emit_builder_failed(ctx, status, &error);
            return;
        }
        ctx->glyph_count = glyph_id + 1u;
    }
    if (!emit_add_cluster(ctx, code, &place, writing_mode, direction,
                          visibility, source_id, glyph_id, 1u, &ink_bounds,
                          ink_flags, 0, &cluster_id)) {
        return;
    }
    ctx->cluster_count++;
    emit_trace_glyph(ctx, &before, &after, &place, vplace_ptr, vmetric_ptr,
                     source_id, code, metric_source, ink_source,
                     font->k1_font, ctx->scope);
    ctx->state = after;
}

static void emit_fallback_bytes(QwPdfHorizontalContext *ctx,
                                const uint8_t *raw, size_t raw_size,
                                uint64_t token_offset,
                                QwPdfHorizontalFont *font) {
    QwPdfStringSource source;
    QwError error;
    size_t index;
    if (qw_pdf_source_string_decode(ctx->arena, raw, raw_size, &source,
                                    &error) != QW_STATUS_OK) {
        qw_pdf_horizontal_warn(ctx, 0u, QW_PDF_TEXT_WARN_STRING_FAILED,
                               "could not decode a text string token; "
                               "the show operation was skipped",
                               font->resource_name != NULL
                                   ? font->resource_name
                                   : "(unnamed)");
        return;
    }
    for (index = 0u; index < source.count && !ctx->failed; ++index) {
        QwPdfEmitCode code;
        memset(&code, 0, sizeof(code));
        code.code = source.bytes[index];
        code.code_bytes[0] = source.bytes[index];
        code.byte_length = 1u;
        code.source_offset = token_offset + (uint64_t)source.raw_offsets[index];
        code.source_span = (uint32_t)source.raw_spans[index];
        code.cid = QW_PDF_LAYOUT_NO_CID;
        code.gid = QW_PDF_LAYOUT_NO_GID;
        code.mapping_source = QW_PDF_LAYOUT_MAP_NONE;
        code.confidence = QW_PDF_LAYOUT_CONFIDENCE_UNKNOWN;
        code.source_flags = QW_PDF_LAYOUT_SOURCE_FLAG_UNMAPPED;
        emit_code(ctx, &code, font, 0);
    }
}

void qw_pdf_horizontal_emit_string(QwPdfHorizontalContext *ctx,
                                   const uint8_t *raw, size_t raw_size,
                                   uint64_t token_offset) {
    QwPdfHorizontalFont *font = (QwPdfHorizontalFont *)ctx->state.font;
    QwPdfDecodedString decoded;
    QwError error;
    QwPdfTextTraceEvent event;
    QwPdfLayoutMatrix start_tm;
    QwPdfLayoutPoint start_pen;
    int is_type0 = 0;

    if (ctx->failed) {
        return;
    }
    if (font == NULL) {
        font = qw_pdf_horizontal_font_lookup(ctx, NULL);
        if (font == NULL) {
            return;
        }
        ctx->state.font = font;
    }
    start_tm = ctx->state.text_matrix;
    start_pen = emit_pen(&ctx->state);
    if (ctx->trace != NULL) {
        memset(&event, 0, sizeof(event));
        event.kind = QW_PDF_TEXT_TRACE_SHOW_BEGIN;
        event.scope = ctx->scope;
        event.font = font->k1_font;
        event.source = QW_PDF_LAYOUT_NO_INDEX;
        event.before = start_tm;
        event.after = start_tm;
        event.ctm = ctx->state.ctm;
        event.rise = ctx->state.rise;
        event.origin = start_pen;
        qw_pdf_horizontal_trace(ctx, &event);
    }
    is_type0 = font->metrics_loaded ? font->metrics.is_type0
                                    : (font->mapping != NULL &&
                                       font->info.has_cid);
    if (font->mapping != NULL) {
        qw_error_clear(&error);
        memset(&decoded, 0, sizeof(decoded));
        if (qw_pdf_font_mapping_decode_token(font->mapping, raw, raw_size,
                                             token_offset, ctx->arena, &decoded,
                                             &error) == QW_STATUS_OK) {
            size_t index;
            for (index = 0u; index < decoded.count && !ctx->failed; ++index) {
                const QwPdfMappedCode *mapped = &decoded.codes[index];
                QwPdfEmitCode code;
                memset(&code, 0, sizeof(code));
                code.mapped = mapped;
                code.code = mapped->code;
                memcpy(code.code_bytes, mapped->code_bytes,
                       sizeof(code.code_bytes));
                code.byte_length = mapped->byte_length;
                code.source_offset = mapped->source_offset;
                code.source_span = mapped->source_span;
                code.cid = mapped->cid;
                code.gid = mapped->gid;
                memcpy(code.unicode, mapped->unicode,
                       sizeof(code.unicode));
                code.unicode_count = mapped->unicode_count;
                code.mapping_source = mapped->mapping_source;
                code.confidence = mapped->confidence;
                code.source_flags = mapped->flags;
                emit_code(ctx, &code, font, is_type0);
            }
        } else {
            qw_pdf_horizontal_warn(ctx, 0u, QW_PDF_TEXT_WARN_DECODE_FAILED,
                                   "T04 mapping decode failed; falling back to "
                                   "raw single-byte codes with unknown mapping",
                                   font->resource_name != NULL
                                       ? font->resource_name
                                       : "(unnamed)");
            emit_fallback_bytes(ctx, raw, raw_size, token_offset, font);
        }
    } else {
        emit_fallback_bytes(ctx, raw, raw_size, token_offset, font);
    }
    if (ctx->trace != NULL && !ctx->failed) {
        memset(&event, 0, sizeof(event));
        event.kind = QW_PDF_TEXT_TRACE_SHOW_END;
        event.scope = ctx->scope;
        event.font = font->k1_font;
        event.source = QW_PDF_LAYOUT_NO_INDEX;
        event.before = start_tm;
        event.after = ctx->state.text_matrix;
        event.ctm = ctx->state.ctm;
        event.rise = ctx->state.rise;
        event.origin = emit_pen(&ctx->state);
        qw_pdf_horizontal_trace(ctx, &event);
    }
}

void qw_pdf_horizontal_emit_tj_adjust(QwPdfHorizontalContext *ctx,
                                      double number) {
    QwPdfTextState before;
    QwPdfTextState after;
    QwPdfTextPlacement place;
    QwPdfTextTraceEvent event;
    QwPdfHorizontalFont *font;
    int vertical;
    double tx;
    if (ctx->failed) {
        return;
    }
    font = ctx->state.font != NULL
               ? (QwPdfHorizontalFont *)ctx->state.font
               : NULL;
    vertical = font != NULL && emit_font_is_vertical(font);
    if (vertical) {
        tx = qw_pdf_text_tj_adjust_vertical_text(number,
                                                 ctx->state.font_size);
    } else {
        tx = qw_pdf_text_tj_adjust_text(number, ctx->state.font_size,
                                        ctx->state.horizontal_scale);
    }
    before = ctx->state;
    after = ctx->state;
    if (vertical) {
        qw_pdf_text_state_advance_vertical(&after, tx);
    } else {
        qw_pdf_text_state_advance(&after, tx);
    }
    if (ctx->trace != NULL) {
        QwPdfLayoutMatrix combined = emit_combined(&before);
        memset(&event, 0, sizeof(event));
        event.kind = QW_PDF_TEXT_TRACE_TJ_ADJUST;
        event.scope = ctx->scope;
        event.font = font != NULL
                         ? font->k1_font
                         : QW_PDF_LAYOUT_NO_FONT;
        event.source = QW_PDF_LAYOUT_NO_INDEX;
        event.advance_text = tx;
        event.before = before.text_matrix;
        event.after = after.text_matrix;
        event.ctm = before.ctm;
        event.rise = before.rise;
        if (vertical) {
            event.origin = emit_pen(&before);
            event.advance.dx = combined.c * tx;
            event.advance.dy = combined.d * tx;
        } else {
            qw_pdf_text_place_parts(&before.text_matrix, &before.ctm,
                                    before.font_size, before.horizontal_scale,
                                    before.rise, tx, 0.0, &place);
            event.origin = place.origin;
            event.advance = place.advance;
        }
        qw_pdf_horizontal_trace(ctx, &event);
    }
    ctx->state = after;
}
