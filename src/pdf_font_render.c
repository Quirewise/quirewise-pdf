/*
 * Font selection/outline bridge for the display-list text layout (public contract in
 * include/quirewise/pdf/pdf_font_render.h).
 *
 * The bridge resolves each K1 glyph through the T04 mapping and T06
 * selection/fallback engine; the renderer keeps private T06 handles behind an
 * opaque object and public callers only see stable public structs.
 */

#include "quirewise/pdf/pdf_font_render.h"

#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include "font/pdf_font_select.h"
#include "font/pdf_font_source.h"
#include "pdf_font_mapping.h"
#include "pdf_font_program.h"
#include "pdf_object_private.h"

typedef struct FontSlot {
    int state; /* 0 = uninitialised, 1 = ready, -1 = unavailable */
    QwPdfFontMapping *mapping;
    QwPdfFontSelection *selection;
    const uint8_t *program; /* embedded program bytes, borrowed from arena */
    size_t program_size;
    QwPdfFontDrawProgram program_kind;
    uint32_t units_per_em;
} FontSlot;

struct QwPdfFontRenderer {
    QwPdfDocument *document;
    const QwPdfLayoutSnapshot *layout;
    QwArena *arena;
    QwReport *report;
    QwPdfFontSourceProvider *provider;
    QwPdfLayoutInfo info;
    uint32_t font_count;
    FontSlot *fonts;
    int deterministic;
    int prefer_host_style;
};

static uint32_t draw_flags(uint32_t source) {
    uint32_t flags = 0u;
    if ((source & QW_PDF_FONT_SEL_FLAG_SUBSTITUTED) != 0u)
        flags |= QW_PDF_FONT_DRAW_FLAG_SUBSTITUTED;
    if ((source & QW_PDF_FONT_SEL_FLAG_FALLBACK) != 0u)
        flags |= QW_PDF_FONT_DRAW_FLAG_FALLBACK;
    if ((source & QW_PDF_FONT_SEL_FLAG_STYLE_SUBSTITUTED) != 0u)
        flags |= QW_PDF_FONT_DRAW_FLAG_STYLE_SUBSTITUTED;
    if ((source & QW_PDF_FONT_SEL_FLAG_SYMBOL_MAPPED) != 0u)
        flags |= QW_PDF_FONT_DRAW_FLAG_SYMBOL_MAPPED;
    if ((source & QW_PDF_FONT_SEL_FLAG_SYMBOL_SELF) != 0u)
        flags |= QW_PDF_FONT_DRAW_FLAG_SYMBOL_SELF;
    if ((source & QW_PDF_FONT_SEL_FLAG_COVERAGE_FALLBACK) != 0u)
        flags |= QW_PDF_FONT_DRAW_FLAG_COVERAGE_FALLBACK;
    if ((source & QW_PDF_FONT_SEL_FLAG_EMBEDDED_PARTIAL) != 0u)
        flags |= QW_PDF_FONT_DRAW_FLAG_EMBEDDED_PARTIAL;
    if ((source & QW_PDF_FONT_SEL_FLAG_UNMAPPED_SOURCE) != 0u)
        flags |= QW_PDF_FONT_DRAW_FLAG_UNMAPPED_SOURCE;
    if ((source & QW_PDF_FONT_SEL_FLAG_SYSTEM_DISABLED) != 0u)
        flags |= QW_PDF_FONT_DRAW_FLAG_SYSTEM_DISABLED;
    if ((source & QW_PDF_FONT_SEL_FLAG_DETERMINISTIC) != 0u)
        flags |= QW_PDF_FONT_DRAW_FLAG_DETERMINISTIC;
    if ((source & QW_PDF_FONT_SEL_FLAG_NO_FALLBACK_FACE) != 0u)
        flags |= QW_PDF_FONT_DRAW_FLAG_NO_FALLBACK_FACE;
    return flags;
}

static QwPdfFontDrawProgram program_kind(QwPdfFontOutlineFormat outline) {
    switch (outline) {
    case QW_PDF_FONT_OUTLINE_TRUETYPE:
        return QW_PDF_FONT_PROGRAM_TRUETYPE;
    case QW_PDF_FONT_OUTLINE_CFF:
        return QW_PDF_FONT_PROGRAM_CFF;
    case QW_PDF_FONT_OUTLINE_CFF2:
        return QW_PDF_FONT_PROGRAM_CFF2;
    case QW_PDF_FONT_OUTLINE_OPAQUE_EMBEDDED:
        return QW_PDF_FONT_PROGRAM_OPAQUE;
    default:
        return QW_PDF_FONT_PROGRAM_NONE;
    }
}

/* Opaque embedded programs are bare CFF or Type 1 bytes; recognize a bare
 * CFF header (major 1, minor 0, header size 4) so the caller picks the CFF
 * outline reader instead of probing it as TrueType. */
static QwPdfFontDrawProgram sniff_program(const uint8_t *bytes, size_t size,
                                          QwPdfFontOutlineFormat outline) {
    QwPdfFontDrawProgram kind = program_kind(outline);
    if (kind == QW_PDF_FONT_PROGRAM_OPAQUE && bytes != NULL && size >= 4u &&
        bytes[0] == 1u && bytes[1] == 0u && bytes[2] == 4u)
        return QW_PDF_FONT_PROGRAM_CFF;
    return kind;
}

/* First source/glyph that uses `font_id` identifies the scope whose resource
 * dictionary holds the font resource name. */
static uint32_t font_scope(const QwPdfFontRenderer *renderer,
                           uint32_t font_id) {
    uint32_t i;
    for (i = 0u; i < renderer->info.source_count; ++i) {
        const QwPdfLayoutSourceChar *source =
            qw_pdf_layout_source(renderer->layout, i);
        if (source != NULL && source->font == font_id)
            return source->scope;
    }
    for (i = 0u; i < renderer->info.glyph_count; ++i) {
        const QwPdfLayoutGlyph *glyph =
            qw_pdf_layout_glyph(renderer->layout, i);
        if (glyph != NULL && glyph->font == font_id)
            return glyph->scope;
    }
    return QW_PDF_LAYOUT_NO_SCOPE;
}

static QwPdfObj *object_at(QwPdfDocument *document, long long number) {
    if (number <= 0)
        return NULL;
    if (number > 2000000)
        return NULL;
    if (!qw_pdf_ensure_object(document, (size_t)number))
        return NULL;
    if ((size_t)number >= document->object_capacity)
        return NULL;
    return document->objects[number];
}

/* Resolves the /Resources dictionary of a K1 scope, inheriting from parents
 * when a Form XObject has no /Resources of its own (PDF 32000 8.10.1). */
static QwPdfObj *scope_resources(QwPdfFontRenderer *renderer,
                                 uint32_t scope_id) {
    uint32_t guard = 0u;
    while (scope_id != QW_PDF_LAYOUT_NO_SCOPE && guard++ < 64u) {
        const QwPdfLayoutScope *scope =
            qw_pdf_layout_scope(renderer->layout, scope_id);
        QwPdfObj *resources = NULL;
        if (scope == NULL)
            return NULL;
        if (scope->kind == QW_PDF_LAYOUT_SCOPE_PAGE_CONTENT) {
            const QwPdfPage *page = qw_pdf_page(
                renderer->document, (size_t)renderer->info.page.page_index);
            if (page != NULL && page->resources != NULL)
                resources = qw_pdf_resolve(renderer->document,
                                           page->resources);
        } else if (scope->object_number > 0) {
            QwPdfObj *object =
                object_at(renderer->document, scope->object_number);
            if (object != NULL) {
                QwPdfObj *entry = qw_pdf_dict_get(renderer->document, object,
                                                  "Resources");
                if (entry != NULL)
                    resources = qw_pdf_resolve(renderer->document, entry);
            }
        }
        if (resources != NULL && resources->kind == QW_PDF_DICT)
            return resources;
        scope_id = scope->parent;
    }
    return NULL;
}

static int slot_prepare(QwPdfFontRenderer *renderer, uint32_t font_id) {
    FontSlot *slot;
    const QwPdfLayoutFont *font;
    const char *name;
    QwPdfObj *resources;
    QwPdfObj *font_dict;
    QwPdfObj *fonts;
    QwPdfMappingOptions mapping_options;
    QwPdfFontSelectionOptions selection_options;
    QwError error;
    uint32_t scope;

    if (font_id >= renderer->font_count)
        return 0;
    slot = &renderer->fonts[font_id];
    if (slot->state != 0)
        return slot->state > 0;
    slot->state = -1;
    font = qw_pdf_layout_font(renderer->layout, font_id);
    if (font == NULL)
        return 0;
    scope = font_scope(renderer, font_id);
    resources = scope_resources(renderer, scope);
    if (resources == NULL) {
        return 0;
    }
    fonts = qw_pdf_resolve(renderer->document,
                           qw_pdf_dict_get(renderer->document, resources,
                                           "Font"));
    if (fonts == NULL || fonts->kind != QW_PDF_DICT) {
        return 0;
    }
    name = qw_pdf_layout_font_resource_name(renderer->layout, font_id, NULL);
    if (name == NULL || name[0] == '\0') {
        return 0;
    }
    font_dict = qw_pdf_resolve(renderer->document,
                               qw_pdf_dict_get(renderer->document, fonts,
                                               name));
    if (font_dict == NULL ||
        (font_dict->kind != QW_PDF_DICT &&
         font_dict->kind != QW_PDF_STREAM)) {
        return 0;
    }
    memset(&mapping_options, 0, sizeof(mapping_options));
    mapping_options.struct_size = sizeof(mapping_options);
    qw_error_clear(&error);
    if (qw_pdf_font_mapping_create(renderer->document, resources, font_dict,
                                   renderer->arena, &mapping_options,
                                   renderer->report, &slot->mapping,
                                   &error) != QW_STATUS_OK)
        return 0;
    qw_pdf_font_selection_options_init(&selection_options);
    selection_options.prefer_host_style = renderer->prefer_host_style;
    qw_error_clear(&error);
    if (qw_pdf_font_selection_create(renderer->document, resources, font_dict,
                                     slot->mapping, renderer->provider,
                                     &selection_options, renderer->report,
                                     &slot->selection,
                                     &error) != QW_STATUS_OK)
        return 0;
    /* T06 resolves the embedded T05 face for simple fonts; Type 0 wrappers
     * need the descendant CIDFont for program loading. Load the program here
     * so MAPPED_EMBEDDED always has outline bytes available. */
    {
        QwPdfObj *target = font_dict;
        QwPdfProgram program;
        QwError program_error;
        if (font->kind == QW_PDF_LAYOUT_FONT_TYPE0_CID) {
            QwPdfObj *descendants = qw_pdf_resolve(
                renderer->document,
                qw_pdf_dict_get(renderer->document, font_dict,
                                "DescendantFonts"));
            if (descendants != NULL && descendants->kind == QW_PDF_ARRAY &&
                descendants->value.array.count > 0u)
                target = qw_pdf_resolve(
                    renderer->document, descendants->value.array.items[0]);
        }
        qw_error_clear(&program_error);
        memset(&program, 0, sizeof(program));
        if (target != NULL &&
            qw_pdf_font_program_load(renderer->document, target,
                                     renderer->arena, &program,
                                     &program_error) == QW_STATUS_OK &&
            program.data != NULL && program.size > 0u &&
            program.kind != QW_PDF_PROGRAM_UNUSABLE) {
            if (program.kind == QW_PDF_PROGRAM_CFF && program.cff != NULL &&
                program.cff_size > 0u) {
                slot->program = program.cff;
                slot->program_size = program.cff_size;
                slot->program_kind = QW_PDF_FONT_PROGRAM_CFF;
            } else {
                slot->program = program.data;
                slot->program_size = program.size;
                slot->program_kind =
                    program.kind == QW_PDF_PROGRAM_TRUETYPE
                        ? QW_PDF_FONT_PROGRAM_TRUETYPE
                        : (program.kind == QW_PDF_PROGRAM_CFF
                               ? QW_PDF_FONT_PROGRAM_CFF
                               : QW_PDF_FONT_PROGRAM_OPAQUE);
            }
            slot->units_per_em = program.units_per_em != 0u
                                     ? program.units_per_em
                                     : (program.kind == QW_PDF_PROGRAM_TYPE1
                                            ? 1000u
                                            : 0u);
        }
    }
    slot->state = 1;
    return 1;
}

void qw_pdf_font_render_options_init(QwPdfFontRenderOptions *options) {
    if (options == NULL)
        return;
    memset(options, 0, sizeof(*options));
    options->struct_size = sizeof(*options);
    options->flags = QW_PDF_FONT_RENDER_ALLOW_USER_DIRS;
}

int qw_pdf_font_renderer_create_ex(
    QwPdfDocument *document, const QwPdfLayoutSnapshot *layout,
    const QwPdfFontRenderOptions *options, QwArena *arena, QwReport *report,
    QwPdfFontRenderer **out_renderer, QwError *error) {
    QwPdfFontSourcePolicy policy;
    QwPdfFontRenderer *renderer;
    QwError local_error;
    uint32_t flags;
    size_t index;
    int allow_system;
    int deterministic;

    if (out_renderer == NULL || document == NULL || layout == NULL ||
        arena == NULL) {
        if (error != NULL) {
            qw_error_set(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                         QW_PDF_FONT_RENDER_ERROR_INVALID_ARGUMENT,
                         "font renderer needs a document, layout, arena and "
                         "output slot");
        }
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    *out_renderer = NULL;
    if (options != NULL) {
        if (options->struct_size != sizeof(*options) ||
            (options->flags & ~QW_PDF_FONT_RENDER_FLAGS_KNOWN) != 0u ||
            options->reserved != 0u ||
            (options->user_dir_count != 0u && options->user_dirs == NULL) ||
            (options->system_dir_count != 0u && options->system_dirs == NULL)) {
            if (error != NULL)
                qw_error_set(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                             QW_PDF_FONT_RENDER_ERROR_INVALID_ARGUMENT,
                             "invalid font render options");
            return QW_STATUS_ERR_INVALID_ARGUMENT;
        }
        flags = options->flags;
    } else {
        flags = QW_PDF_FONT_RENDER_DETERMINISTIC;
    }
    allow_system = (flags & QW_PDF_FONT_RENDER_ALLOW_SYSTEM) != 0;
    deterministic =
        (flags & QW_PDF_FONT_RENDER_DETERMINISTIC) != 0 ||
        (!allow_system &&
         (options == NULL || options->user_dir_count == 0u));

    renderer = (QwPdfFontRenderer *)calloc(1u, sizeof(*renderer));
    if (renderer == NULL) {
        if (error != NULL) {
            qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                         QW_PDF_FONT_RENDER_ERROR_OUT_OF_MEMORY,
                         "cannot allocate the font renderer");
        }
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    renderer->document = document;
    renderer->layout = layout;
    renderer->arena = arena;
    renderer->report = report;
    renderer->deterministic = deterministic;
    renderer->prefer_host_style = deterministic ? 0 : 1;
    memset(&renderer->info, 0, sizeof(renderer->info));
    renderer->info.struct_size = sizeof(renderer->info);
    if (qw_pdf_layout_snapshot_info(layout, &renderer->info) !=
            QW_STATUS_OK ||
        renderer->info.font_count > 1000000u) {
        free(renderer);
        if (error != NULL) {
            qw_error_set(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                         QW_PDF_FONT_RENDER_ERROR_INVALID_ARGUMENT,
                         "invalid K1 layout snapshot");
        }
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    renderer->font_count = renderer->info.font_count;
    if (renderer->font_count > 0u) {
        renderer->fonts = (FontSlot *)calloc((size_t)renderer->font_count,
                                             sizeof(FontSlot));
        if (renderer->fonts == NULL) {
            free(renderer);
            if (error != NULL) {
                qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                             QW_PDF_FONT_RENDER_ERROR_OUT_OF_MEMORY,
                             "cannot allocate font slots");
            }
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
    }
    qw_pdf_font_source_policy_init(&policy);
    if (deterministic) {
        policy.flags = QW_PDF_FONT_POLICY_DETERMINISTIC;
    } else {
        policy.flags = QW_PDF_FONT_POLICY_ALLOW_USER_DIRS |
                       (allow_system ? QW_PDF_FONT_POLICY_ALLOW_SYSTEM : 0u);
    }
    qw_error_clear(&local_error);
    if (qw_pdf_font_source_create(&policy, &renderer->provider,
                                  &local_error) != QW_STATUS_OK) {
        free(renderer->fonts);
        free(renderer);
        if (error != NULL) {
            qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                         QW_PDF_FONT_RENDER_ERROR_OUT_OF_MEMORY,
                         "cannot create the font source provider");
        }
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    if (options != NULL && !deterministic) {
        for (index = 0u; index < options->user_dir_count; ++index) {
            qw_error_clear(&local_error);
            if (qw_pdf_font_source_add_user_dir(renderer->provider,
                                                options->user_dirs[index],
                                                &local_error) !=
                QW_STATUS_OK) {
                qw_pdf_font_renderer_destroy(&renderer);
                if (error != NULL)
                    *error = local_error;
                return local_error.status != QW_STATUS_OK
                           ? (int)local_error.status
                           : QW_STATUS_ERR_INVALID_ARGUMENT;
            }
        }
        for (index = 0u; index < options->system_dir_count; ++index) {
            qw_error_clear(&local_error);
            if (qw_pdf_font_source_add_system_dir(renderer->provider,
                                                  options->system_dirs[index],
                                                  &local_error) !=
                QW_STATUS_OK) {
                qw_pdf_font_renderer_destroy(&renderer);
                if (error != NULL)
                    *error = local_error;
                return local_error.status != QW_STATUS_OK
                           ? (int)local_error.status
                           : QW_STATUS_ERR_INVALID_ARGUMENT;
            }
        }
    }
    *out_renderer = renderer;
    return QW_STATUS_OK;
}

int qw_pdf_font_renderer_create(QwPdfDocument *document,
                                const QwPdfLayoutSnapshot *layout,
                                int deterministic, QwArena *arena,
                                QwReport *report,
                                QwPdfFontRenderer **out_renderer,
                                QwError *error) {
    QwPdfFontRenderOptions options;
    qw_pdf_font_render_options_init(&options);
    if (deterministic != 0)
        options.flags = QW_PDF_FONT_RENDER_DETERMINISTIC;
    return qw_pdf_font_renderer_create_ex(document, layout, &options, arena,
                                          report, out_renderer, error);
}

void qw_pdf_font_renderer_destroy(QwPdfFontRenderer **renderer) {
    uint32_t i;
    if (renderer == NULL || *renderer == NULL)
        return;
    for (i = 0u; i < (*renderer)->font_count; ++i) {
        FontSlot *slot = &(*renderer)->fonts[i];
        if (slot->selection != NULL)
            qw_pdf_font_selection_destroy(&slot->selection);
        /* The mapping handle is arena-owned; the arena outlives the
         * renderer, so only the selection needs an explicit destroy. */
    }
    free((*renderer)->fonts);
    qw_pdf_font_source_destroy(&(*renderer)->provider);
    free(*renderer);
    *renderer = NULL;
}

static void fill_face(QwPdfFontDrawGlyph *out,
                      const QwPdfFontSelectionResult *result,
                      const FontSlot *slot) {
    const QwPdfFontSourceFace *face = result->face;
    out->gid = result->gid;
    if (face != NULL && face->bytes != NULL && face->bytes_size > 0u) {
        out->kind = QW_PDF_FONT_DRAW_FACE;
        out->program = face->bytes;
        out->program_size = face->bytes_size;
        out->program_kind =
            sniff_program(face->bytes, face->bytes_size, face->outline);
        out->units_per_em = face->units_per_em;
        out->face_index = face->face_index;
    } else if (slot != NULL && slot->program != NULL &&
               slot->program_size > 0u) {
        /* Embedded program without a T05 face record (Type 0 wrappers). */
        out->kind = QW_PDF_FONT_DRAW_FACE;
        out->program = slot->program;
        out->program_size = slot->program_size;
        out->program_kind = slot->program_kind;
        out->units_per_em = slot->units_per_em;
        out->face_index = 0u;
    } else {
        /* A mapped code without a usable face/outline must not be reported
         * as a missing glyph: it is an opaque embedded program. */
        out->kind = QW_PDF_FONT_DRAW_UNKNOWN_OPAQUE;
    }
}

static void fill_self(QwPdfFontDrawGlyph *out,
                      const QwPdfFontSelectionResult *result) {
    QwPdfSelftypeGlyph glyph;
    memset(&glyph, 0, sizeof(glyph));
    out->kind = QW_PDF_FONT_DRAW_SELF;
    out->from_self_glyph = 1;
    if (qw_pdf_font_selection_self_outline(result, &glyph)) {
        out->self_outline.xs = glyph.xs;
        out->self_outline.ys = glyph.ys;
        out->self_outline.contour_counts = glyph.contour_counts;
        out->self_outline.contour_count = (uint32_t)glyph.contour_count;
        out->self_outline.point_count = (uint32_t)glyph.point_count;
        out->self_outline.advance = glyph.advance;
    } else {
        out->kind = QW_PDF_FONT_DRAW_NONE;
    }
}

int qw_pdf_font_renderer_glyph(QwPdfFontRenderer *renderer, uint32_t glyph_id,
                               QwPdfFontDrawGlyph *out_glyph,
                               QwError *error) {
    const QwPdfLayoutGlyph *glyph;
    const QwPdfLayoutFont *font;
    const QwPdfLayoutSourceChar *source;
    QwPdfMappedCode code;
    QwPdfFontSelectionResult result;
    QwError local_error;
    uint32_t i;
    size_t scale_limit;

    if (out_glyph == NULL || renderer == NULL) {
        if (error != NULL)
            qw_error_set(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                         QW_PDF_FONT_RENDER_ERROR_INVALID_ARGUMENT,
                         "glyph lookup needs a renderer and an output slot");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (out_glyph->struct_size != 0u &&
        out_glyph->struct_size != sizeof(*out_glyph)) {
        if (error != NULL)
            qw_error_set(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                         QW_PDF_FONT_RENDER_ERROR_INVALID_ARGUMENT,
                         "unexpected QwPdfFontDrawGlyph.struct_size");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    memset(out_glyph, 0, sizeof(*out_glyph));
    out_glyph->struct_size = sizeof(*out_glyph);
    out_glyph->kind = QW_PDF_FONT_DRAW_NONE;
    glyph = qw_pdf_layout_glyph(renderer->layout, glyph_id);
    if (glyph == NULL) {
        if (error != NULL)
            qw_error_set(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                         QW_PDF_FONT_RENDER_ERROR_INVALID_ARGUMENT,
                         "glyph id is out of range");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    font = glyph->font != QW_PDF_LAYOUT_NO_FONT
               ? qw_pdf_layout_font(renderer->layout, glyph->font)
               : NULL;
    if (font != NULL && font->kind == QW_PDF_LAYOUT_FONT_TYPE3) {
        out_glyph->kind = QW_PDF_FONT_DRAW_TYPE3;
        out_glyph->diagnostic = "pdf/select/type3_glyph";
        return QW_STATUS_OK;
    }
    if (glyph->font == QW_PDF_LAYOUT_NO_FONT || font == NULL ||
        !slot_prepare(renderer, glyph->font)) {
        out_glyph->kind = QW_PDF_FONT_DRAW_UNKNOWN_OPAQUE;
        out_glyph->diagnostic = "pdf/select/unknown_opaque";
        return QW_STATUS_OK;
    }
    source = glyph->source_count > 0u
                 ? qw_pdf_layout_source(renderer->layout, glyph->source_first)
                 : NULL;
    memset(&code, 0, sizeof(code));
    code.code = glyph->code;
    memcpy(code.code_bytes, glyph->code_bytes, sizeof(code.code_bytes));
    code.byte_length = glyph->byte_length;
    code.cid = glyph->cid;
    code.gid = glyph->gid;
    scale_limit = sizeof(code.unicode) / sizeof(code.unicode[0]);
    code.unicode_count = glyph->unicode_count < (uint32_t)scale_limit
                             ? glyph->unicode_count
                             : (uint32_t)scale_limit;
    {
        const uint32_t *scalars = qw_pdf_layout_unicode(
            renderer->layout, glyph->unicode_offset, code.unicode_count);
        if (scalars != NULL)
            for (i = 0u; i < code.unicode_count; ++i)
                code.unicode[i] = scalars[i];
    }
    code.mapping_source = glyph->mapping_source;
    code.confidence = glyph->confidence;
    if (source != NULL &&
        (source->flags & QW_PDF_LAYOUT_SOURCE_FLAG_UNMAPPED) != 0u)
        code.flags |= QW_PDF_LAYOUT_SOURCE_FLAG_UNMAPPED;
    qw_error_clear(&local_error);
    memset(&result, 0, sizeof(result));
    result.struct_size = sizeof(result);
    if (qw_pdf_font_selection_select_code(
            renderer->fonts[glyph->font].selection, &code, &result,
            &local_error) != QW_STATUS_OK) {
        out_glyph->kind = QW_PDF_FONT_DRAW_UNKNOWN_OPAQUE;
        out_glyph->diagnostic = "pdf/select/unknown_opaque";
        return QW_STATUS_OK;
    }
    out_glyph->flags = draw_flags(result.flags);
    out_glyph->origin = result.origin;
    out_glyph->family = result.face_family;
    out_glyph->diagnostic = result.diagnostic;
    out_glyph->unicode = result.unicode;
    out_glyph->symbol_code = result.symbol_code;
    out_glyph->is_whitespace = result.is_whitespace;
    out_glyph->from_self_glyph = result.from_self_glyph;
    switch (result.status) {
    case QW_PDF_FONT_SEL_MAPPED_EMBEDDED:
    case QW_PDF_FONT_SEL_MAPPED_BUILTIN:
    case QW_PDF_FONT_SEL_MAPPED_USER:
    case QW_PDF_FONT_SEL_MAPPED_SYSTEM:
        fill_face(out_glyph, &result, &renderer->fonts[glyph->font]);
        break;
    case QW_PDF_FONT_SEL_MAPPED_SELFTYPE:
        fill_self(out_glyph, &result);
        break;
    case QW_PDF_FONT_SEL_WHITESPACE_MAPPED:
    case QW_PDF_FONT_SEL_WHITESPACE_UNMAPPED:
        out_glyph->kind = QW_PDF_FONT_DRAW_WHITESPACE;
        out_glyph->is_whitespace = 1;
        break;
    case QW_PDF_FONT_SEL_MISSING_UNMAPPED:
        out_glyph->kind = QW_PDF_FONT_DRAW_MISSING_UNMAPPED;
        break;
    case QW_PDF_FONT_SEL_MISSING_NO_GLYPH:
        out_glyph->kind = QW_PDF_FONT_DRAW_MISSING_NO_GLYPH;
        break;
    case QW_PDF_FONT_SEL_TYPE3_GLYPH:
        out_glyph->kind = QW_PDF_FONT_DRAW_TYPE3;
        break;
    case QW_PDF_FONT_SEL_UNKNOWN_OPAQUE:
        out_glyph->kind = QW_PDF_FONT_DRAW_UNKNOWN_OPAQUE;
        if (result.face != NULL && result.face->bytes != NULL &&
            result.face->bytes_size > 0u) {
            out_glyph->program = result.face->bytes;
            out_glyph->program_size = result.face->bytes_size;
            out_glyph->program_kind = program_kind(result.face->outline);
            out_glyph->units_per_em = result.face->units_per_em;
            out_glyph->face_index = result.face->face_index;
        }
        break;
    default:
        out_glyph->kind = QW_PDF_FONT_DRAW_NONE;
        break;
    }
    return QW_STATUS_OK;
}

static char *render_diag_strdup(const char *text) {
    size_t length;
    char *copy;
    if (text == NULL)
        return NULL;
    length = strlen(text) + 1u;
    copy = (char *)malloc(length);
    if (copy != NULL)
        memcpy(copy, text, length);
    return copy;
}

static int render_diag_push(QwPdfFontRenderDiagnostic **items, size_t *count,
                            size_t *capacity, uint32_t severity, uint32_t stage,
                            uint32_t codepoint, const char *code,
                            const char *message, const char *path) {
    QwPdfFontRenderDiagnostic *grown;
    QwPdfFontRenderDiagnostic *item;
    char *code_copy;
    char *message_copy;
    char *path_copy;

    if (*count == *capacity) {
        size_t next = *capacity == 0u ? 8u : *capacity * 2u;
        grown = (QwPdfFontRenderDiagnostic *)realloc(
            *items, next * sizeof(**items));
        if (grown == NULL)
            return 0;
        *items = grown;
        *capacity = next;
    }
    code_copy = render_diag_strdup(code != NULL ? code : "pdf/font/unknown");
    message_copy = render_diag_strdup(message != NULL ? message : "");
    path_copy = render_diag_strdup(path);
    if (code_copy == NULL || message_copy == NULL ||
        (path != NULL && path_copy == NULL)) {
        free(code_copy);
        free(message_copy);
        free(path_copy);
        return 0;
    }
    item = &(*items)[*count];
    memset(item, 0, sizeof(*item));
    item->severity = severity;
    item->stage = stage;
    item->codepoint = codepoint;
    item->code = code_copy;
    item->message = message_copy;
    item->path = path_copy;
    *count += 1u;
    return 1;
}

static int render_diag_seen(const QwPdfFontRenderDiagnostic *items,
                            size_t count, uint32_t severity, uint32_t stage,
                            uint32_t codepoint, const char *code,
                            const char *message) {
    size_t i;
    for (i = 0u; i < count; ++i) {
        const QwPdfFontRenderDiagnostic *item = &items[i];
        if (item->severity == severity && item->codepoint == codepoint &&
            strcmp(item->code, code != NULL ? code : "") == 0 &&
            strcmp(item->message, message != NULL ? message : "") == 0) {
            (void)stage;
            return 1;
        }
    }
    return 0;
}

int qw_pdf_font_renderer_diagnostics(
    QwPdfFontRenderer *renderer, QwPdfFontRenderDiagnostic **out_items,
    size_t *out_count) {
    QwPdfFontRenderDiagnostic *items = NULL;
    size_t count = 0u;
    size_t capacity = 0u;
    size_t i;
    uint32_t glyph_id;

    if (renderer == NULL || out_items == NULL || out_count == NULL) {
        if (out_items != NULL)
            *out_items = NULL;
        if (out_count != NULL)
            *out_count = 0u;
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    *out_items = NULL;
    *out_count = 0u;

    /* Resolve every glyph so lazy font selections (and their diagnostic
     * streams) exist before collection. */
    for (glyph_id = 0u; glyph_id < renderer->info.glyph_count; ++glyph_id) {
        QwPdfFontDrawGlyph glyph;
        memset(&glyph, 0, sizeof(glyph));
        glyph.struct_size = sizeof(glyph);
        (void)qw_pdf_font_renderer_glyph(renderer, glyph_id, &glyph, NULL);
    }

    for (i = 0u; i < renderer->font_count; ++i) {
        const QwPdfFontSelection *selection = renderer->fonts[i].selection;
        size_t diag_index;
        size_t diag_count;
        if (selection == NULL)
            continue;
        diag_count = qw_pdf_font_selection_diagnostic_count(selection);
        for (diag_index = 0u; diag_index < diag_count; ++diag_index) {
            const QwPdfFontSelDiag *diag =
                qw_pdf_font_selection_diagnostic(selection, diag_index);
            if (diag == NULL || diag->code == NULL ||
                diag->message == NULL)
                continue;
            if (render_diag_seen(items, count, (uint32_t)diag->severity, 1u,
                                 diag->codepoint, diag->code,
                                 diag->message))
                continue;
            if (!render_diag_push(&items, &count, &capacity,
                                  (uint32_t)diag->severity, 1u,
                                  diag->codepoint, diag->code, diag->message,
                                  NULL)) {
                qw_pdf_font_renderer_diagnostics_free(items, count);
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
        }
    }

    (void)qw_pdf_font_source_prepare(renderer->provider, NULL);
    {
        size_t provider_count =
            qw_pdf_font_source_diagnostic_count(renderer->provider);
        size_t provider_index;
        for (provider_index = 0u; provider_index < provider_count;
             ++provider_index) {
            const QwPdfFontDiagnostic *diag =
                qw_pdf_font_source_diagnostic(renderer->provider,
                                              provider_index);
            if (diag == NULL || diag->code == NULL ||
                diag->message == NULL)
                continue;
            if (render_diag_seen(items, count, (uint32_t)diag->severity, 0u,
                                 0u, diag->code, diag->message))
                continue;
            if (!render_diag_push(&items, &count, &capacity,
                                  (uint32_t)diag->severity, 0u, 0u,
                                  diag->code, diag->message, diag->path)) {
                qw_pdf_font_renderer_diagnostics_free(items, count);
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
        }
    }
    *out_items = items;
    *out_count = count;
    return QW_STATUS_OK;
}

void qw_pdf_font_renderer_diagnostics_free(
    QwPdfFontRenderDiagnostic *items, size_t count) {
    size_t i;
    if (items == NULL)
        return;
    for (i = 0u; i < count; ++i) {
        free(items[i].code);
        free(items[i].message);
        free(items[i].path);
    }
    free(items);
}
