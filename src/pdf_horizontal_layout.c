/*
 * K1 layout producer: horizontal content interpreter, Form XObject scopes
 * and the qw_pdf_layout_build_page() entry point.  See
 * pdf_horizontal_layout.h for the contract and ownership.
 *
 * The interpreter handles the text-state operators that affect horizontal
 * position and geometry (q, Q, cm, BT, ET, Tf, Tm, Td, TD, T*, TL, Tc, Tw, Tz,
 * Ts, Tr, Tj, TJ, ', "), recurses into Form XObjects with their local /Matrix
 * and /Resources, and skips images, marked content and unrelated operators.
 * Every other operator is ignored with its operands, so page content that
 * mixes text with paths, images and colour does not disturb the text state.
 */

#include "pdf_horizontal_internal.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "pdf_string_source.h"
#include "pdf_text_private.h"

/* ---------------------------------------------------------------- options */

void qw_pdf_layout_build_options_init(QwPdfLayoutBuildOptions *options) {
    if (options == NULL) {
        return;
    }
    memset(options, 0, sizeof(*options));
    options->struct_size = sizeof(*options);
    options->mapping.struct_size = sizeof(options->mapping);
}

/* ------------------------------------------------------------- diagnostics */

void qw_pdf_horizontal_warn(QwPdfHorizontalContext *ctx, uint32_t bit,
                            const char *code, const char *message,
                            const char *detail) {
    if (ctx == NULL) {
        return;
    }
    if (bit != 0u) {
        if ((ctx->warning_bits & bit) != 0u) {
            return;
        }
        ctx->warning_bits |= bit;
    }
    if (ctx->report != NULL) {
        qw_report_add_warning(ctx->report, code, message, detail);
    }
}

void qw_pdf_horizontal_fail(QwPdfHorizontalContext *ctx, QwStatus status,
                            const char *code, const char *message) {
    if (ctx == NULL || ctx->failed) {
        return;
    }
    ctx->failed = 1;
    ctx->failed_status = status;
    qw_error_set(&ctx->error, status, code, message);
    qw_error_set_location(&ctx->error, "content");
}

void qw_pdf_horizontal_fail_error(QwPdfHorizontalContext *ctx, QwStatus status,
                                  const QwError *error) {
    if (ctx == NULL || ctx->failed) {
        return;
    }
    ctx->failed = 1;
    ctx->failed_status = status;
    if (error != NULL) {
        ctx->error = *error;
    } else {
        qw_error_set(&ctx->error, status, "pdf/text/internal",
                     "layout producer failed");
    }
}

void qw_pdf_horizontal_trace(QwPdfHorizontalContext *ctx,
                             QwPdfTextTraceEvent *event) {
    if (ctx == NULL || event == NULL || ctx->trace == NULL) {
        return;
    }
    ctx->trace(ctx->trace_user, event);
}

/* --------------------------------------------------------------- geometry */

static QwPdfLayoutMatrix layout_identity(void) {
    QwPdfLayoutMatrix m;
    m.a = 1.0;
    m.b = 0.0;
    m.c = 0.0;
    m.d = 1.0;
    m.e = 0.0;
    m.f = 0.0;
    return m;
}

/* ------------------------------------------------------------- font cache */

static QwPdfHorizontalFont *font_alloc(QwPdfHorizontalContext *ctx) {
    QwPdfHorizontalFont *font;
    if (ctx->font_count == ctx->font_capacity) {
        size_t capacity = ctx->font_capacity ? ctx->font_capacity * 2u : 8u;
        QwPdfHorizontalFont **grown = (QwPdfHorizontalFont **)qw_arena_alloc(
            ctx->arena, capacity * sizeof(QwPdfHorizontalFont *),
            sizeof(void *));
        if (grown == NULL) {
            qw_pdf_horizontal_fail(ctx, QW_STATUS_ERR_OUT_OF_MEMORY,
                                   QW_PDF_TEXT_ERROR_OUT_OF_MEMORY,
                                   "cannot grow the layout font cache");
            return NULL;
        }
        if (ctx->fonts != NULL) {
            memcpy(grown, ctx->fonts,
                   ctx->font_count * sizeof(QwPdfHorizontalFont *));
        }
        ctx->fonts = grown;
        ctx->font_capacity = capacity;
    }
    font = (QwPdfHorizontalFont *)qw_arena_zalloc(ctx->arena, sizeof(*font),
                                                  sizeof(void *));
    if (font == NULL) {
        qw_pdf_horizontal_fail(ctx, QW_STATUS_ERR_OUT_OF_MEMORY,
                               QW_PDF_TEXT_ERROR_OUT_OF_MEMORY,
                               "cannot allocate a layout font entry");
        return NULL;
    }
    return font;
}

static int font_name_equal(const char *a, const char *b) {
    if (a == NULL || b == NULL) {
        return a == b;
    }
    return strcmp(a, b) == 0;
}

static int font_add_k1(QwPdfHorizontalContext *ctx,
                       QwPdfHorizontalFont *font) {
    QwPdfLayoutFontDesc desc;
    QwError error;
    QwStatus status;
    uint32_t id = QW_PDF_LAYOUT_NO_FONT;
    memset(&desc, 0, sizeof(desc));
    if (font->mapping != NULL) {
        desc.kind = font->info.kind;
        desc.embedding = font->info.embedding;
        desc.source = font->info.source;
        desc.units_per_em = font->info.units_per_em;
        desc.flags = font->info.flags;
        desc.resource_name = font->resource_name != NULL
                                 ? font->resource_name
                                 : font->info.resource_name;
        desc.base_name = font->info.base_name;
    } else {
        desc.kind = QW_PDF_LAYOUT_FONT_UNKNOWN;
        desc.embedding = QW_PDF_LAYOUT_FONT_EMBEDDING_UNKNOWN;
        desc.source = QW_PDF_LAYOUT_FONT_SOURCE_UNRESOLVED;
        desc.units_per_em = font->metrics_loaded ? font->metrics.units_per_em
                                                 : 0u;
        desc.flags = 0u;
        desc.resource_name = font->resource_name;
        desc.base_name = font->resource_name;
    }
    desc.family_name = NULL;
    qw_error_clear(&error);
    status = qw_pdf_layout_builder_add_font(ctx->builder, &desc, &id, &error);
    if (status != QW_STATUS_OK) {
        qw_pdf_horizontal_fail_error(ctx, status, &error);
        return 0;
    }
    font->k1_font = id;
    return 1;
}

QwPdfHorizontalFont *qw_pdf_horizontal_font_lookup(
    QwPdfHorizontalContext *ctx, const char *name) {
    size_t index;
    QwPdfHorizontalFont *font;
    QwPdfObj *font_dict = NULL;
    QwPdfObj *resources;
    QwPdfObj *fonts_dict;

    if (ctx == NULL || ctx->failed) {
        return NULL;
    }
    for (index = 0u; index < ctx->font_count; ++index) {
        font = ctx->fonts[index];
        if (font->resources == ctx->resources &&
            font_name_equal(font->resource_name, name)) {
            return font;
        }
    }
    font = font_alloc(ctx);
    if (font == NULL) {
        return NULL;
    }
    font->resource_name = name;
    font->resources = ctx->resources;
    font->k1_font = QW_PDF_LAYOUT_NO_FONT;

    resources = ctx->resources;
    fonts_dict = resources != NULL
                     ? qw_pdf_resolve(ctx->document,
                                      qw_pdf_dict_get(ctx->document, resources,
                                                      "Font"))
                     : NULL;
    if (name != NULL && fonts_dict != NULL &&
        fonts_dict->kind == QW_PDF_DICT) {
        font_dict = qw_pdf_resolve(ctx->document,
                                   qw_pdf_dict_get(ctx->document, fonts_dict,
                                                   name));
    }
    if (name == NULL || font_dict == NULL ||
        (font_dict->kind != QW_PDF_DICT && font_dict->kind != QW_PDF_STREAM)) {
        char detail[160];
        font->unresolved = 1;
        snprintf(detail, sizeof(detail), "%s",
                 name != NULL ? name : "(no font selected)");
        qw_pdf_horizontal_warn(ctx, 0u,
                               name != NULL
                                   ? QW_PDF_TEXT_WARN_FONT_UNRESOLVED
                                   : QW_PDF_TEXT_WARN_NO_FONT,
                               name != NULL
                                   ? "font resource not found; codes stay "
                                     "unmapped and use an estimated 500/1000 em "
                                     "advance"
                                   : "text shown without a selected font; codes "
                                     "stay unmapped and use an estimated "
                                     "500/1000 em advance",
                               detail);
    } else {
        QwPdfMappingOptions options;
        QwError error;
        int status;
        font->font_dict = font_dict;
        if (qw_pdf_horizontal_metrics_load(ctx->document, font_dict, ctx->arena,
                                           &font->metrics, &error) ==
            QW_STATUS_OK) {
            font->metrics_loaded = 1;
        }
        if (ctx->options != NULL) {
            options = ctx->options->mapping;
            if (options.struct_size == 0u) {
                memset(&options, 0, sizeof(options));
            }
            options.struct_size = sizeof(options);
        } else {
            memset(&options, 0, sizeof(options));
            options.struct_size = sizeof(options);
        }
        qw_error_clear(&error);
        status = qw_pdf_font_mapping_create(ctx->document, resources,
                                            font_dict, ctx->arena, &options,
                                            ctx->report, &font->mapping,
                                            &error);
        if (status != QW_STATUS_OK && status != QW_STATUS_ERR_OUT_OF_MEMORY &&
            status != QW_STATUS_ERR_INVALID_ARGUMENT &&
            (options.flags &
             QW_PDF_MAPPING_OPTION_TOLERATE_BAD_TOUNICODE) == 0u) {
            QwPdfMappingOptions tolerant = options;
            QwError retry_error;
            tolerant.flags |= QW_PDF_MAPPING_OPTION_TOLERATE_BAD_TOUNICODE;
            qw_error_clear(&retry_error);
            if (qw_pdf_font_mapping_create(ctx->document, resources, font_dict,
                                           ctx->arena, &tolerant, ctx->report,
                                           &font->mapping,
                                           &retry_error) == QW_STATUS_OK) {
                qw_pdf_horizontal_warn(
                    ctx, 0u, QW_PDF_TEXT_WARN_MAPPING_TOLERANT,
                    "font mapping succeeded only with tolerant ToUnicode; "
                    "the bad ToUnicode was ignored",
                    name != NULL ? name : "(unnamed)");
            }
        }
        if (font->mapping != NULL) {
            qw_pdf_font_mapping_info(font->mapping, &font->info);
        } else {
            char detail[160];
            font->mapping_failed = 1;
            snprintf(detail, sizeof(detail), "%s",
                     name != NULL ? name : "(unnamed)");
            qw_pdf_horizontal_warn(
                ctx, 0u, QW_PDF_TEXT_WARN_MAPPING_FAILED,
                "character mapping could not be created; text falls back "
                "to raw single-byte codes with unknown mapping",
                detail);
            if (font->metrics_loaded) {
                QwPdfObj *base = qw_pdf_dict_get(ctx->document, font_dict,
                                                 "BaseFont");
                const char *base_name = qw_pdf_obj_name(ctx->document, base);
                if (base_name != NULL) {
                    font->info.base_name =
                        qw_arena_strdup(ctx->arena, base_name);
                }
            }
        }
    }
    if (!font_add_k1(ctx, font)) {
        return NULL;
    }
    ctx->fonts[ctx->font_count++] = font;
    return font;
}

/* ------------------------------------------------------------ entry point */

static double layout_page_user_unit(QwPdfDocument *document,
                                    const QwPdfPage *page) {
    QwPdfObj *unit = qw_pdf_resolve(
        document, qw_pdf_dict_get(document, page->dict, "UserUnit"));
    if (unit != NULL && (unit->kind == QW_PDF_INT || unit->kind == QW_PDF_REAL)) {
        double value = qw_pdf_obj_number(document, unit, 1.0);
        if (value > 0.0 && value < 1e6) {
            return value;
        }
    }
    return 1.0;
}

int qw_pdf_layout_build_page(QwPdfDocument *document, const QwPdfPage *page,
                             QwArena *arena,
                             const QwPdfLayoutBuildOptions *options,
                             QwReport *report,
                             QwPdfLayoutSnapshot **out_snapshot, QwError *error) {
    QwPdfHorizontalContext ctx;
    QwPdfLayoutPageInfo page_info;
    QwPdfLayoutScopeDesc root_scope;
    uint32_t root_id = QW_PDF_LAYOUT_NO_SCOPE;
    size_t page_index = 0u;
    size_t page_count;
    int found = 0;
    QwStatus status;
    QwError local_error;
    int rotate_invalid = 0;

    if (out_snapshot == NULL) {
        if (error != NULL) {
            qw_error_set(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                         QW_PDF_TEXT_ERROR_INVALID_ARGUMENT,
                         "missing snapshot output");
        }
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    *out_snapshot = NULL;
    if (document == NULL || page == NULL || arena == NULL) {
        if (error != NULL) {
            qw_error_set(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                         QW_PDF_TEXT_ERROR_INVALID_ARGUMENT,
                         "document, page and arena are required");
        }
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    page_count = qw_pdf_page_count(document);
    {
        size_t index;
        for (index = 0u; index < page_count; ++index) {
            if (qw_pdf_page(document, index) == page) {
                page_index = index;
                found = 1;
                break;
            }
        }
    }
    if (!found) {
        if (error != NULL) {
            qw_error_set(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                         QW_PDF_TEXT_ERROR_INVALID_ARGUMENT,
                         "page does not belong to the document");
        }
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (options != NULL) {
        if ((options->struct_size != 0u &&
             options->struct_size != sizeof(*options)) ||
            options->flags != 0u || options->reserved != 0u ||
            (options->mapping.struct_size != 0u &&
             options->mapping.struct_size != sizeof(options->mapping))) {
            if (error != NULL) {
                qw_error_set(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                             QW_PDF_TEXT_ERROR_INVALID_ARGUMENT,
                             "invalid layout build options");
            }
            return QW_STATUS_ERR_INVALID_ARGUMENT;
        }
    }

    memset(&page_info, 0, sizeof(page_info));
    page_info.struct_size = sizeof(page_info);
    page_info.page_index = (uint32_t)page_index;
    page_info.page_count = (uint32_t)page_count;
    page_info.media_box.x0 = page->media_x0;
    page_info.media_box.y0 = page->media_y0;
    page_info.media_box.x1 = page->media_x1;
    page_info.media_box.y1 = page->media_y1;
    if (page->has_crop && page->crop_x1 > page->crop_x0 &&
        page->crop_y1 > page->crop_y0) {
        page_info.crop_box.x0 = page->crop_x0;
        page_info.crop_box.y0 = page->crop_y0;
        page_info.crop_box.x1 = page->crop_x1;
        page_info.crop_box.y1 = page->crop_y1;
    } else {
        page_info.crop_box = page_info.media_box;
    }
    {
        int rotate = page->rotate % 360;
        if (rotate < 0) {
            rotate += 360;
        }
        if (rotate != 0 && rotate != 90 && rotate != 180 && rotate != 270) {
            rotate_invalid = 1;
            rotate = 0;
        }
        page_info.rotation = rotate;
    }
    page_info.user_unit = layout_page_user_unit(document, page);
    page_info.flags = 0u;

    memset(&ctx, 0, sizeof(ctx));
    ctx.document = document;
    ctx.page = page;
    ctx.arena = arena;
    ctx.report = report;
    ctx.options = options;
    if (options != NULL) {
        ctx.trace = options->trace;
        ctx.trace_user = options->trace_user;
    }
    if (rotate_invalid) {
        qw_pdf_horizontal_warn(&ctx, 0u, QW_PDF_TEXT_WARN_PAGE_ROTATE,
                               "page /Rotate is not a multiple of 90; it is "
                               "reported as 0",
                               NULL);
    }

    qw_error_clear(&local_error);
    status = qw_pdf_layout_builder_create(&page_info, NULL, &ctx.builder,
                                          &local_error);
    if (status != QW_STATUS_OK) {
        if (error != NULL) {
            *error = local_error;
        }
        return status;
    }
    memset(&root_scope, 0, sizeof(root_scope));
    root_scope.kind = QW_PDF_LAYOUT_SCOPE_PAGE_CONTENT;
    root_scope.parent = QW_PDF_LAYOUT_NO_SCOPE;
    root_scope.object_number = 0;
    root_scope.generation = 0;
    root_scope.name = NULL;
    root_scope.content = page->content.size > 0u ? page->content.data : NULL;
    root_scope.content_size = (uint64_t)page->content.size;
    root_scope.form_matrix = layout_identity();
    qw_error_clear(&local_error);
    status = qw_pdf_layout_builder_add_scope(ctx.builder, &root_scope, &root_id,
                                             &local_error);
    if (status != QW_STATUS_OK) {
        qw_pdf_layout_builder_destroy(ctx.builder);
        if (error != NULL) {
            *error = local_error;
        }
        return status;
    }
    ctx.resources = page->resources;
    ctx.scope = root_id;
    ctx.depth = 0u;
    qw_pdf_text_state_init(&ctx.state);
    ctx.state.font = NULL;
    qw_pdf_horizontal_interpret(&ctx, page->content.data,
                                page->content.size);
    if (ctx.failed) {
        qw_pdf_layout_builder_destroy(ctx.builder);
        if (error != NULL) {
            *error = ctx.error;
        }
        return ctx.failed_status;
    }
    qw_error_clear(&local_error);
    status = qw_pdf_layout_builder_finish(ctx.builder, out_snapshot,
                                          &local_error);
    /* finish consumes the builder's data (moved into the snapshot on
     * success, still owned on failure). The builder API keeps the handle for
     * a later destroy(), so finish cannot free it; the producer owns the
     * handle and must release it here or every page build leaks the builder
     * (1304 B, plus its data on EMPTY). No layout/advance semantics change. */
    qw_pdf_layout_builder_destroy(ctx.builder);
    if (status != QW_STATUS_OK) {
        if (error != NULL) {
            *error = local_error;
        }
        return status;
    }
    return QW_STATUS_OK;
}
