/* M3 PDF-D2: retained page text layout plus PDF-native source mapping.
 *
 * The layout semantics (scopes, fonts, sources, glyphs, clusters, geometry,
 * Unicode, complex-layout fallback) are produced by the existing public
 * qw_pdf_layout_extract_page() bridge. This file adds only the native object
 * provenance around that snapshot: page/Contents/Form scope mapping, offset
 * mapping into decoded streams, Font -> DescendantFont -> ToUnicode /
 * FontDescriptor / FontFile* chains, and independent snapshot ownership.
 *
 * Compiled into quirewise_pdf only when QUIREWISE_PDF_BUILD_EDIT=ON. */

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf.h"
#include "quirewise/pdf/pdf_edit.h"
#include "quirewise/pdf/pdf_layout.h"
#include "quirewise/pdf/pdf_layout_extract.h"
#include "pdf_edit_private.h"

/* -------------------------------------------------------------- private --- */

typedef struct QwPeTextLocator {
    int mapped;
    int is_form;
    int is_array;
    size_t stream_count;
    size_t *starts;      /* logical start of each stream in scope content */
    size_t *sizes;       /* decoded byte size of each stream */
    long long *objects;  /* stream object number of each element */
    long long contents_object; /* root /Contents container; 0 for direct/Form */
} QwPeTextLocator;

struct QwPdfEditTextSnapshot {
    QwArena *arena;
    QwPdfLayoutSnapshot *layout; /* NULL for an EMPTY snapshot */
    QwPdfEditTextInfo info;
    QwPdfEditTextScopeMap *scopes;
    QwPdfEditTextFontMap *fonts;
    QwPeTextLocator *locators;
    QwPdfEditTextWarning *warnings;
};

/* --------------------------------------------------------------- helpers --- */

static QwStatus qw_pe_text_fail(QwReport *report, QwStatus status,
                                const char *code, const char *message) {
    if (report != NULL) {
        qw_report_add_error(report, status, code, message);
    }
    return status;
}

static const char *qw_pe_text_const(QwArena *arena, const char *text,
                                    int *out_ok) {
    char *copy;
    if (text == NULL) {
        return NULL;
    }
    copy = qw_arena_strdup(arena, text);
    if (copy == NULL) {
        *out_ok = 0;
        return NULL;
    }
    return copy;
}

static QwPdfObj *qw_pe_text_object(QwPdfDocument *document, long long number) {
    QwPdfObj ref;
    if (document == NULL || number <= 0 || number > 2000000) {
        return NULL;
    }
    memset(&ref, 0, sizeof(ref));
    ref.kind = QW_PDF_REF;
    ref.value.ref.number = number;
    ref.value.ref.generation = 0;
    return qw_pdf_resolve(document, &ref);
}

/* Decoded byte size of a stream. In-memory streams created by a D1 edit use
 * stream_data directly; parsed streams go through the public full filter
 * chain (including predictors). */
static QwStatus qw_pe_text_stream_size(QwPdfDocument *document,
                                       QwPdfObj *stream, size_t *out_size) {
    QwBuffer decoded;
    QwError error;
    QwStatus status;
    if (stream == NULL || stream->kind != QW_PDF_STREAM) {
        return QW_STATUS_ERR_FORMAT;
    }
    if (stream->stream_offset == 0u && stream->stream_decoded) {
        *out_size = stream->stream_size;
        return QW_STATUS_OK;
    }
    qw_buffer_init(&decoded);
    qw_error_clear(&error);
    status = (QwStatus)qw_pdf_stream_decode(document, stream, &decoded,
                                            &error);
    if (status == QW_STATUS_OK) {
        *out_size = decoded.size;
    }
    qw_buffer_free(&decoded);
    return status;
}

static const char *qw_pe_text_obj_name(QwPdfDocument *document,
                                       QwPdfObj *dict, const char *key) {
    return qw_pdf_obj_name(document, qw_pdf_dict_get(document, dict, key));
}

/* ------------------------------------------------------------ font chain --- */

/*
 * Fills everything after the resources/scope fields of a font map from an
 * already-resolved Font dictionary. Object numbers are set only when the
 * resolved value has the expected kind; absent links stay 0 and get an
 * explicit reason where relevant.
 */
static int qw_pe_text_font_chain(QwArena *arena, QwPdfDocument *document,
                                 QwPdfObj *font,
                                 QwPdfEditTextFontMap *map) {
    const char *subtype = qw_pe_text_obj_name(document, font, "Subtype");
    const char *base = qw_pe_text_obj_name(document, font, "BaseFont");
    QwPdfObj *descriptor_owner = font;
    int type0 = subtype != NULL && strcmp(subtype, "Type0") == 0;
    int have_owner = 1;
    int ok = 1;

    map->font_dict_object = font->object_number;
    map->font_dict_base_font = qw_pe_text_const(arena, base, &ok);
    if (!ok) {
        return 0;
    }
    map->font_file_kind = 0;
    map->font_file_key = NULL;
    map->font_file_object = 0;
    map->font_file_reason = NULL;
    map->tounicode_object = 0;
    map->font_descriptor_object = 0;
    map->font_descriptor_on_descendant = 0;
    map->descendant_object = 0;
    map->descendant_base_font = NULL;

    if (type0) {
        QwPdfObj *descendants =
            qw_pdf_resolve(document,
                           qw_pdf_dict_get(document, font, "DescendantFonts"));
        QwPdfObj *descendant = NULL;
        if (descendants != NULL && descendants->kind == QW_PDF_ARRAY) {
            descendant = qw_pdf_array_get(document, descendants, 0u);
        }
        descendant = qw_pdf_resolve(document, descendant);
        if (descendant != NULL && descendant->kind == QW_PDF_DICT) {
            const char *desc_base =
                qw_pe_text_obj_name(document, descendant, "BaseFont");
            map->descendant_object = descendant->object_number;
            map->descendant_base_font =
                qw_pe_text_const(arena, desc_base, &ok);
            if (!ok) {
                return 0;
            }
            descriptor_owner = descendant;
        } else {
            have_owner = 0;
            map->font_file_reason = qw_pe_text_const(
                arena,
                "Type0 font has no resolvable /DescendantFonts entry; no "
                "font descriptor/program chain could be resolved",
                &ok);
            if (!ok) {
                return 0;
            }
        }
    }

    {
        QwPdfObj *tounicode =
            qw_pdf_resolve(document,
                           qw_pdf_dict_get(document, font, "ToUnicode"));
        if (tounicode != NULL && tounicode->kind == QW_PDF_STREAM) {
            map->tounicode_object = tounicode->object_number;
        }
    }

    if (have_owner) {
        QwPdfObj *descriptor =
            qw_pdf_resolve(document,
                           qw_pdf_dict_get(document, descriptor_owner,
                                           "FontDescriptor"));
        if (descriptor != NULL && descriptor->kind == QW_PDF_DICT) {
            static const char *const file_keys[3] = {"FontFile", "FontFile2",
                                                     "FontFile3"};
            int found = 0;
            size_t index;
            map->font_descriptor_object = descriptor->object_number;
            map->font_descriptor_on_descendant =
                descriptor_owner != font ? 1 : 0;
            for (index = 0u; index < 3u && !found; index++) {
                QwPdfObj *file =
                    qw_pdf_resolve(
                        document,
                        qw_pdf_dict_get(document, descriptor,
                                        file_keys[index]));
                if (file == NULL) {
                    continue;
                }
                if (file->kind == QW_PDF_STREAM) {
                    map->font_file_object = file->object_number;
                    map->font_file_kind = (int)index + 1;
                    map->font_file_key =
                        qw_pe_text_const(arena, file_keys[index], &ok);
                    if (!ok) {
                        return 0;
                    }
                    found = 1;
                } else {
                    map->font_file_reason = qw_pe_text_const(
                        arena,
                        "the FontDescriptor /FontFile entry does not resolve "
                        "to a stream font program",
                        &ok);
                    if (!ok) {
                        return 0;
                    }
                    found = 2;
                }
            }
            if (!found) {
                map->font_file_reason = qw_pe_text_const(
                    arena,
                    "font descriptor has no /FontFile, /FontFile2 or "
                    "/FontFile3 entry; the font program is not embedded",
                    &ok);
                if (!ok) {
                    return 0;
                }
            }
        } else {
            map->font_file_reason = qw_pe_text_const(
                arena,
                "font dictionary has no /FontDescriptor; no embedded font "
                "program object is available",
                &ok);
            if (!ok) {
                return 0;
            }
        }
    }
    return 1;
}

/* Looks a font resource name up in one resources dictionary. Returns the
 * resolved Font dictionary or NULL with a static/arena reason. */
static QwPdfObj *qw_pe_text_lookup_font(QwArena *arena,
                                        QwPdfDocument *document,
                                        QwPdfObj *resources,
                                        const char *resource_name,
                                        const char **out_reason) {
    QwPdfObj *fonts;
    QwPdfObj *font;
    int ok = 1;
    if (resources == NULL || resources->kind != QW_PDF_DICT) {
        *out_reason = qw_pe_text_const(
            arena, "the scope resources dictionary is unavailable", &ok);
        return NULL;
    }
    fonts = qw_pdf_resolve(document,
                           qw_pdf_dict_get(document, resources, "Font"));
    if (fonts == NULL || fonts->kind != QW_PDF_DICT) {
        *out_reason = qw_pe_text_const(
            arena, "the resources dictionary has no /Font dictionary", &ok);
        return NULL;
    }
    font = qw_pdf_resolve(document,
                          qw_pdf_dict_get(document, fonts, resource_name));
    if (font == NULL || font->kind != QW_PDF_DICT) {
        *out_reason = qw_pe_text_const(
            arena,
            "the font resource name is missing from the /Font dictionary or "
            "does not resolve to a dictionary",
            &ok);
        return NULL;
    }
    return font;
}

/* ------------------------------------------------------- scope resources --- */

static void qw_pe_text_fill_resources(QwPdfEditTextScopeMap *map,
                                      QwPdfObj *resources, int inherited,
                                      int known, QwArena *arena,
                                      int *ok) {
    map->resources_known = known;
    map->resources_inherited = inherited;
    map->resources_reason = NULL;
    if (known && resources != NULL) {
        map->resources_object = resources->object_number;
        map->resources_direct = resources->object_number == 0 ? 1 : 0;
    } else {
        map->resources_object = 0;
        map->resources_direct = 0;
    }
    (void)arena;
    (void)ok;
}

static void qw_pe_text_build_scope_maps_root(
    QwPdfEditTextSnapshot *snapshot, QwPdfDocument *document,
    const QwPdfPage *page, QwPdfObj **scope_resources, uint32_t scope_index) {
    QwPdfEditTextScopeMap *map = &snapshot->scopes[scope_index];
    QwPeTextLocator *locator = &snapshot->locators[scope_index];
    const QwPdfLayoutScope *scope =
        qw_pdf_layout_scope(snapshot->layout, scope_index);
    QwPdfObj *contents;
    QwPdfObj **streams = NULL;
    size_t count = 0u;
    size_t index;
    size_t *starts = NULL;
    size_t *sizes = NULL;
    long long *objects = NULL;
    size_t position = 0u;
    int ok = 1;
    int failed = 0;

    map->contents_object = 0;
    map->contents_is_array = 0;
    map->content_stream_count = 0u;
    map->content_mapped = 0;
    map->content_reason = NULL;
    if (scope == NULL) {
        map->content_reason = qw_pe_text_const(
            snapshot->arena, "layout scope record is unavailable", &ok);
        return;
    }

    /* ---- root resources: direct, page-tree inherited or missing ---- */
    scope_resources[scope_index] = NULL;
    {
        QwPdfObj *root_resources =
            qw_pdf_resolve(document, page->resources);
        QwPdfObj *own =
            qw_pdf_dict_get(document, page->dict, "Resources");
        int known = root_resources != NULL &&
                    root_resources->kind == QW_PDF_DICT;
        int inherited = known && own == NULL ? 1 : 0;
        if (known) {
            qw_pe_text_fill_resources(map, root_resources, inherited, 1,
                                       snapshot->arena, &ok);
            scope_resources[scope_index] = root_resources;
        } else {
            qw_pe_text_fill_resources(map, NULL, inherited, 0,
                                       snapshot->arena, &ok);
            map->resources_reason = qw_pe_text_const(
                snapshot->arena,
                root_resources == NULL
                    ? "the page has no resolvable /Resources dictionary "
                      "(neither direct nor page-tree inherited)"
                    : "the page /Resources value is not a dictionary",
                &ok);
        }
    }
    /* ---- root /Contents: stream, array-safe, or unsupported shape ---- */
    contents = qw_pdf_dict_get(document, page->dict, "Contents");
    contents = qw_pdf_resolve(document, contents);
    if (contents == NULL) {
        map->content_reason = qw_pe_text_const(
            snapshot->arena, "the page has no /Contents stream", &ok);
        return;
    }
    if (contents->kind == QW_PDF_STREAM) {
        count = 1u;
        streams = (QwPdfObj **)qw_arena_zalloc(
            snapshot->arena, sizeof(QwPdfObj *), sizeof(void *));
        if (streams == NULL) {
            return;
        }
        streams[0] = contents;
        map->contents_is_array = 0;
        map->contents_object = contents->object_number;
    } else if (contents->kind == QW_PDF_ARRAY) {
        count = contents->value.array.count;
        map->contents_is_array = 1;
        map->contents_object = contents->object_number;
        if (count > 0u) {
            streams = (QwPdfObj **)qw_arena_zalloc(
                snapshot->arena, count * sizeof(QwPdfObj *), sizeof(void *));
            if (streams == NULL) {
                return;
            }
        }
        for (index = 0u; index < count; index++) {
            QwPdfObj *item =
                qw_pdf_array_get(document, contents, index);
            if (item == NULL || item->kind != QW_PDF_STREAM) {
                map->content_reason = qw_pe_text_const(
                    snapshot->arena,
                    "the /Contents array contains an element that is not a "
                    "stream; offset mapping is unavailable",
                    &ok);
                map->content_stream_count = count;
                return;
            }
            streams[index] = item;
        }
    } else {
        map->content_reason = qw_pe_text_const(
            snapshot->arena,
            "the page /Contents value is neither a stream nor an array of "
            "streams",
            &ok);
        return;
    }
    map->content_stream_count = count;
    starts = (size_t *)qw_arena_zalloc(snapshot->arena,
                                       (count != 0u ? count : 1u) *
                                           sizeof(size_t),
                                       sizeof(size_t));
    sizes = (size_t *)qw_arena_zalloc(snapshot->arena,
                                      (count != 0u ? count : 1u) *
                                          sizeof(size_t),
                                      sizeof(size_t));
    objects = (long long *)qw_arena_zalloc(
        snapshot->arena,
        (count != 0u ? count : 1u) * sizeof(long long), sizeof(void *));
    if (starts == NULL || sizes == NULL || objects == NULL) {
        return;
    }
    for (index = 0u; index < count; index++) {
        size_t stream_size = 0u;
        if (qw_pe_text_stream_size(document, streams[index], &stream_size) !=
            QW_STATUS_OK) {
            map->content_reason = qw_pe_text_const(
                snapshot->arena,
                "a /Contents stream could not be decoded for offset mapping",
                &ok);
            failed = 1;
            break;
        }
        starts[index] = position;
        sizes[index] = stream_size;
        objects[index] = streams[index]->object_number;
        position += stream_size;
        position += 1u; /* producer appends one LF after every stream */
    }
    if (failed) {
        return;
    }
    if ((uint64_t)position != scope->content_size) {
        map->content_reason = qw_pe_text_const(
            snapshot->arena,
            "the decoded /Contents stream sizes plus producer separators do "
            "not equal the layout scope's decoded content size",
            &ok);
        return;
    }
    locator->mapped = 1;
    locator->is_form = 0;
    locator->is_array = map->contents_is_array;
    locator->stream_count = count;
    locator->starts = starts;
    locator->sizes = sizes;
    locator->objects = objects;
    locator->contents_object = map->contents_object;
    map->content_mapped = 1;
}

/* ------------------------------------------------------------ form mapping --- */

static void qw_pe_text_build_scope_maps_form(
    QwPdfEditTextSnapshot *snapshot, QwPdfDocument *document,
    QwPdfObj **scope_resources, uint32_t scope_index) {
    QwPdfEditTextScopeMap *map = &snapshot->scopes[scope_index];
    QwPeTextLocator *locator = &snapshot->locators[scope_index];
    const QwPdfLayoutScope *scope =
        qw_pdf_layout_scope(snapshot->layout, scope_index);
    QwPdfObj *form = NULL;
    QwPdfObj *own_resources;
    QwPdfObj *matrix;
    const char *name;
    int ok = 1;

    map->contents_object = 0;
    map->contents_is_array = 0;
    map->content_stream_count = 0u;
    map->content_mapped = 0;
    map->content_reason = NULL;
    map->resources_known = 0;
    map->resources_inherited = 0;
    map->resources_direct = 0;
    map->resources_object = 0;
    map->resources_reason = NULL;
    map->form_matrix_present = -1;
    map->form_matrix_direct = 0;
    map->form_matrix_object = 0;
    map->form_reason = NULL;
    scope_resources[scope_index] = NULL;
    if (scope == NULL) {
        map->content_reason = qw_pe_text_const(
            snapshot->arena, "layout scope record is unavailable", &ok);
        map->form_reason = map->content_reason;
        return;
    }
    map->form_object = scope->object_number;
    map->form_generation = scope->generation;
    map->form_matrix = scope->form_matrix;
    name = qw_pdf_layout_scope_name(snapshot->layout, scope_index, NULL);
    map->form_name = qw_pe_text_const(snapshot->arena, name, &ok);
    if (scope->object_number > 0) {
        form = qw_pe_text_object(document, scope->object_number);
    }
    if (form == NULL) {
        map->form_reason = qw_pe_text_const(
            snapshot->arena,
            "the Form XObject object number could not be resolved to a "
            "stream or dictionary",
            &ok);
        map->content_reason = map->form_reason;
        map->resources_reason = qw_pe_text_const(
            snapshot->arena,
            "the Form XObject could not be resolved, so its /Resources "
            "dictionary cannot be determined",
            &ok);
        return;
    }
    map->form_object = form->object_number;

    /* Content: the Form stream itself (there is no /Contents array). */
    if (form->kind == QW_PDF_STREAM) {
        size_t stream_size = 0u;
        if (qw_pe_text_stream_size(document, form, &stream_size) ==
            QW_STATUS_OK) {
            if ((uint64_t)stream_size == scope->content_size) {
                size_t *starts = (size_t *)qw_arena_zalloc(
                    snapshot->arena, sizeof(size_t), sizeof(size_t));
                size_t *sizes = (size_t *)qw_arena_zalloc(
                    snapshot->arena, sizeof(size_t), sizeof(size_t));
                long long *objects = (long long *)qw_arena_zalloc(
                    snapshot->arena, sizeof(long long), sizeof(void *));
                if (starts == NULL || sizes == NULL || objects == NULL) {
                    return;
                }
                starts[0] = 0u;
                sizes[0] = stream_size;
                objects[0] = form->object_number;
                locator->mapped = 1;
                locator->is_form = 1;
                locator->stream_count = 1u;
                locator->starts = starts;
                locator->sizes = sizes;
                locator->objects = objects;
                locator->contents_object = 0;
                map->content_mapped = 1;
                map->content_stream_count = 1u;
            } else {
                map->content_reason = qw_pe_text_const(
                    snapshot->arena,
                    "the decoded Form content size does not equal the layout "
                    "scope's decoded content size",
                    &ok);
            }
        } else {
            map->content_reason = qw_pe_text_const(
                snapshot->arena,
                "the Form XObject content could not be decoded for offset "
                "mapping",
                &ok);
        }
    } else {
        map->content_reason = qw_pe_text_const(
            snapshot->arena,
            "the Form XObject object is not a stream; content offset mapping "
            "is unavailable",
            &ok);
    }

    /* /Resources: own dictionary, else inherit the parent scope's resources. */
    own_resources = qw_pdf_dict_get(document, form, "Resources");
    own_resources = qw_pdf_resolve(document, own_resources);
    if (own_resources != NULL) {
        if (own_resources->kind == QW_PDF_DICT) {
            qw_pe_text_fill_resources(map, own_resources, 0, 1,
                                       snapshot->arena, &ok);
            scope_resources[scope_index] = own_resources;
        } else {
            map->resources_reason = qw_pe_text_const(
                snapshot->arena, "the Form /Resources value is not a dictionary",
                &ok);
        }
    } else if (scope->parent != QW_PDF_LAYOUT_NO_SCOPE &&
               scope->parent < snapshot->info.scope_count) {
        QwPdfEditTextScopeMap *parent = &snapshot->scopes[scope->parent];
        if (parent->resources_known) {
            qw_pe_text_fill_resources(map, scope_resources[scope->parent], 1,
                                       1, snapshot->arena, &ok);
            /* Propagate the dictionaries actually used by ancestors so a
             * child Form with no /Resources of its own can inherit this
             * parent's resolved dictionary (including page-tree-inherited
             * resources). Parents precede children in layout scope order. */
            scope_resources[scope_index] = scope_resources[scope->parent];
        } else {
            map->resources_reason = qw_pe_text_const(
                snapshot->arena,
                "the Form has no /Resources and the parent scope's resources "
                "are unavailable",
                &ok);
        }
    } else {
        map->resources_reason = qw_pe_text_const(
            snapshot->arena,
            "the Form has no /Resources and no parent scope to inherit from",
            &ok);
    }

    /* /Matrix provenance. The layout matrix is always copied from the scope;
     * absent means the identity default. */
    matrix = qw_pdf_dict_get(document, form, "Matrix");
    matrix = qw_pdf_resolve(document, matrix);
    if (matrix == NULL) {
        map->form_matrix_present = 0;
        map->form_matrix_direct = 1;
        map->form_matrix_object = 0;
    } else if (matrix->kind == QW_PDF_ARRAY &&
               matrix->value.array.count == 6u) {
        map->form_matrix_present = 1;
        map->form_matrix_direct = matrix->object_number == 0 ? 1 : 0;
        map->form_matrix_object = matrix->object_number;
    } else {
        map->form_matrix_present = -1;
        map->form_reason = qw_pe_text_const(
            snapshot->arena,
            "the Form /Matrix value is not a six-number array; the layout "
            "scope matrix is retained but its source is unresolved",
            &ok);
    }
}

/* ----------------------------------------------------------- build maps --- */

static QwStatus qw_pe_text_build_maps(QwPdfEditTextSnapshot *snapshot,
                                      QwPdfDocument *document,
                                      const QwPdfPage *page,
                                      QwReport *report) {
    QwPdfLayoutInfo info;
    QwPdfObj **scope_resources = NULL;
    uint32_t scope_index;
    uint32_t font_index;
    int ok = 1;

    memset(&info, 0, sizeof(info));
    info.struct_size = sizeof(info);
    if (qw_pdf_layout_snapshot_info(snapshot->layout, &info) != QW_STATUS_OK) {
        return qw_pe_text_fail(report, QW_STATUS_ERR_INTERNAL,
                               "pdf/edit_text_extract_failed",
                               "cannot read counts from the layout snapshot");
    }
    snapshot->info.scope_count = info.scope_count;
    snapshot->info.font_count = info.font_count;
    snapshot->info.source_count = info.source_count;
    snapshot->info.glyph_count = info.glyph_count;
    snapshot->info.cluster_count = info.cluster_count;
    snapshot->info.unicode_count = info.unicode_count;
    snapshot->info.status = QW_PDF_EDIT_TEXT_STATUS_OK;
    snapshot->info.page_object =
        page != NULL && page->dict != NULL ? page->dict->object_number : 0;

    if (info.scope_count > 0u) {
        snapshot->scopes = (QwPdfEditTextScopeMap *)qw_arena_zalloc(
            snapshot->arena,
            (size_t)info.scope_count * sizeof(QwPdfEditTextScopeMap),
            sizeof(void *));
        snapshot->locators = (QwPeTextLocator *)qw_arena_zalloc(
            snapshot->arena,
            (size_t)info.scope_count * sizeof(QwPeTextLocator), sizeof(void *));
        scope_resources = (QwPdfObj **)qw_arena_zalloc(
            snapshot->arena, (size_t)info.scope_count * sizeof(QwPdfObj *),
            sizeof(void *));
        if (snapshot->scopes == NULL || snapshot->locators == NULL ||
            scope_resources == NULL) {
            return qw_pe_text_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                                   "internal/out_of_memory",
                                   "cannot allocate text scope maps");
        }
    }
    if (info.font_count > 0u) {
        snapshot->fonts = (QwPdfEditTextFontMap *)qw_arena_zalloc(
            snapshot->arena,
            (size_t)info.font_count * sizeof(QwPdfEditTextFontMap),
            sizeof(void *));
        if (snapshot->fonts == NULL) {
            return qw_pe_text_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                                   "internal/out_of_memory",
                                   "cannot allocate text font maps");
        }
    }

    for (scope_index = 0u; scope_index < info.scope_count; scope_index++) {
        const QwPdfLayoutScope *scope =
            qw_pdf_layout_scope(snapshot->layout, scope_index);
        QwPdfEditTextScopeMap *map = &snapshot->scopes[scope_index];
        memset(map, 0, sizeof(*map));
        map->scope_index = scope_index;
        map->parent_scope = QW_PDF_LAYOUT_NO_SCOPE;
        map->page_index = snapshot->info.page_index;
        map->page_object = snapshot->info.page_object;
        if (scope == NULL) {
            map->content_reason = qw_pe_text_const(
                snapshot->arena, "layout scope record is unavailable", &ok);
            continue;
        }
        map->kind = scope->kind;
        map->parent_scope = scope->parent;
        map->depth = scope->depth;
        map->form_matrix = scope->form_matrix;
        if (scope->kind == QW_PDF_LAYOUT_SCOPE_PAGE_CONTENT) {
            qw_pe_text_build_scope_maps_root(snapshot, document, page,
                                             scope_resources, scope_index);
        } else if (scope->kind == QW_PDF_LAYOUT_SCOPE_FORM_XOBJECT) {
            qw_pe_text_build_scope_maps_form(snapshot, document,
                                             scope_resources, scope_index);
        } else {
            map->content_reason = qw_pe_text_const(
                snapshot->arena,
                "layout scope kind is not page content or a Form XObject; no "
                "native content mapping is defined",
                &ok);
            map->resources_reason = qw_pe_text_const(
                snapshot->arena,
                "layout scope kind is not page content or a Form XObject; no "
                "native resources mapping is defined",
                &ok);
            map->form_matrix_present = -1;
        }
    }

    /* Fonts: tie each layout font to the resources dictionary that actually
     * produced it. The producer deduplicates fonts by (resources pointer,
     * resource name), so a source/glyph scope identifies the dictionary. */
    for (font_index = 0u; font_index < info.font_count; font_index++) {
        const QwPdfLayoutFont *font =
            qw_pdf_layout_font(snapshot->layout, font_index);
        QwPdfEditTextFontMap *map = &snapshot->fonts[font_index];
        const char *resource_name =
            qw_pdf_layout_font_resource_name(snapshot->layout, font_index,
                                             NULL);
        QwPdfObj *chosen = NULL;
        uint32_t chosen_scope = QW_PDF_LAYOUT_NO_FONT;
        const char *first_reason = NULL;
        QwPdfObj *first_candidate_font = NULL;
        int distinct_objects = 0;
        uint32_t first_scope = QW_PDF_LAYOUT_NO_SCOPE;
        uint32_t i;

        memset(map, 0, sizeof(*map));
        map->font_index = font_index;
        map->scope_index = QW_PDF_LAYOUT_NO_INDEX;
        if (font == NULL) {
            map->unresolved_reason = qw_pe_text_const(
                snapshot->arena, "layout font record is unavailable", &ok);
            continue;
        }
        if (resource_name == NULL) {
            map->unresolved_reason = qw_pe_text_const(
                snapshot->arena, "the layout font has no resource name", &ok);
            continue;
        }

#define QW_PE_TEXT_TRY_SCOPE(candidate_scope)                                 \
    do {                                                                       \
        uint32_t qw_try_scope = (candidate_scope);                             \
        if (qm_chosen_missing && qw_try_scope < info.scope_count &&            \
            scope_resources[qw_try_scope] != NULL) {                           \
            const char *qw_try_reason = NULL;                                  \
            QwPdfObj *qw_try_font = qw_pe_text_lookup_font(                    \
                snapshot->arena, document, scope_resources[qw_try_scope],      \
                resource_name, &qw_try_reason);                                \
            if (qw_try_font != NULL) {                                         \
                chosen = qw_try_font;                                          \
                chosen_scope = qw_try_scope;                                   \
                qm_chosen_missing = 0;                                         \
            } else if (first_reason == NULL) {                                 \
                first_reason = qw_try_reason;                                  \
            }                                                                  \
        }                                                                      \
    } while (0)
        int qm_chosen_missing = 1;
        (void)first_candidate_font;
        (void)distinct_objects;
        (void)first_scope;
        (void)i;
        for (i = 0u; i < info.source_count && chosen == NULL; i++) {
            const QwPdfLayoutSourceChar *source =
                qw_pdf_layout_source(snapshot->layout, i);
            if (source != NULL && source->font == font_index) {
                QW_PE_TEXT_TRY_SCOPE(source->scope);
            }
        }
        for (i = 0u; i < info.glyph_count && chosen == NULL; i++) {
            const QwPdfLayoutGlyph *glyph =
                qw_pdf_layout_glyph(snapshot->layout, i);
            if (glyph != NULL && glyph->font == font_index &&
                glyph->scope != QW_PDF_LAYOUT_NO_SCOPE) {
                QW_PE_TEXT_TRY_SCOPE(glyph->scope);
            }
        }
        if (chosen == NULL) {
            /* Fonts declared by Tf but never used have no source/glyph scope.
             * Map only when exactly one scope defines the resource name. */
            for (i = 0u; i < info.scope_count; i++) {
                const char *qw_try_reason = NULL;
                QwPdfObj *qw_try_font;
                if (scope_resources[i] == NULL) {
                    continue;
                }
                qw_try_font = qw_pe_text_lookup_font(
                    snapshot->arena, document, scope_resources[i],
                    resource_name, &qw_try_reason);
                if (qw_try_font != NULL) {
                    if (first_candidate_font == NULL) {
                        first_candidate_font = qw_try_font;
                        first_scope = i;
                    }
                    if (qw_try_font != first_candidate_font) {
                        distinct_objects = 1;
                    }
                } else if (first_reason == NULL) {
                    first_reason = qw_try_reason;
                }
            }
            if (first_candidate_font != NULL && !distinct_objects) {
                chosen = first_candidate_font;
                chosen_scope = first_scope;
            }
        }
#undef QW_PE_TEXT_TRY_SCOPE
        if (chosen == NULL) {
            if (first_candidate_font != NULL && distinct_objects) {
                map->unresolved_reason = qw_pe_text_const(
                    snapshot->arena,
                    "the font resource name is defined by multiple scope "
                    "resources and the layout font is not referenced by any "
                    "source or glyph; mapping is ambiguous",
                    &ok);
            } else if (first_reason != NULL) {
                map->unresolved_reason = first_reason;
            } else {
                map->unresolved_reason = qw_pe_text_const(
                    snapshot->arena,
                    "the font is not referenced by any source or glyph and no "
                    "scope defines its resource name",
                    &ok);
            }
            continue;
        }
        map->scope_index = chosen_scope;
        map->resources_object =
            snapshot->scopes[chosen_scope].resources_object;
        map->resources_direct =
            snapshot->scopes[chosen_scope].resources_direct;
        map->resources_inherited =
            snapshot->scopes[chosen_scope].resources_inherited;
        map->resolved = 1;
        if (!qw_pe_text_font_chain(snapshot->arena, document, chosen, map)) {
            return qw_pe_text_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                                   "internal/out_of_memory",
                                   "cannot copy font source mapping strings");
        }
    }
    if (!ok) {
        return qw_pe_text_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                               "internal/out_of_memory",
                               "cannot allocate text mapping strings");
    }
    return QW_STATUS_OK;
}

/* --------------------------------------------------- snapshot lifecycle --- */

static QwPdfEditTextSnapshot *qw_pe_text_new_snapshot(QwArena *arena) {
    QwPdfEditTextSnapshot *snapshot =
        (QwPdfEditTextSnapshot *)qw_arena_zalloc(arena, sizeof(*snapshot),
                                                 sizeof(void *));
    if (snapshot != NULL) {
        snapshot->arena = arena;
    }
    return snapshot;
}

static QwStatus qw_pe_text_copy_warnings(QwPdfEditTextSnapshot *snapshot,
                                        QwReport *capture,
                                        size_t first_warning) {
    size_t total = qw_report_warning_count(capture);
    size_t count = total > first_warning ? total - first_warning : 0u;
    size_t index;
    int ok = 1;
    if (count == 0u) {
        snapshot->info.warning_count = 0u;
        return QW_STATUS_OK;
    }
    snapshot->warnings = (QwPdfEditTextWarning *)qw_arena_zalloc(
        snapshot->arena, count * sizeof(QwPdfEditTextWarning), sizeof(void *));
    if (snapshot->warnings == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    for (index = 0u; index < count; index++) {
        const QwWarning *warning =
            qw_report_warning(capture, first_warning + index);
        if (warning == NULL) {
            continue;
        }
        snapshot->warnings[index].code =
            qw_pe_text_const(snapshot->arena, warning->code, &ok);
        snapshot->warnings[index].message =
            qw_pe_text_const(snapshot->arena, warning->message, &ok);
        snapshot->warnings[index].location =
            qw_pe_text_const(snapshot->arena, warning->location, &ok);
        if (warning->code != NULL &&
            strcmp(warning->code,
                   QW_PDF_LAYOUT_EXTRACT_WARNING_COMPLEX_FALLBACK) == 0) {
            snapshot->info.flags |= QW_PDF_EDIT_TEXT_FLAG_COMPLEX_FALLBACK;
        }
        if (!ok) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
    }
    snapshot->info.warning_count = count;
    snapshot->info.flags |= QW_PDF_EDIT_TEXT_FLAG_WARNINGS;
    return QW_STATUS_OK;
}

QwStatus qw_pdf_edit_text_snapshot(const QwPdfEdit *edit, size_t page_index,
                                   QwPdfEditTextSnapshot **out_snapshot,
                                   QwReport *report) {
    QwPdfDocument *document;
    const QwPdfPage *page;
    QwArena *scratch = NULL;
    QwArena *arena = NULL;
    QwReport *capture = NULL;
    QwReport *owned_capture = NULL;
    QwPdfLayoutSnapshot *layout = NULL;
    QwPdfEditTextSnapshot *snapshot = NULL;
    QwError error;
    QwError validate_error;
    QwStatus status;
    size_t first_warning;
    size_t page_object = 0;

    if (out_snapshot != NULL) {
        *out_snapshot = NULL;
    }
    if (edit == NULL || out_snapshot == NULL) {
        return qw_pe_text_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                               "pdf/edit_invalid_argument",
                               "edit and out_snapshot must be non-NULL");
    }
    document = qw_pe_edit_document(edit);
    if (document == NULL) {
        return qw_pe_text_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                               "pdf/edit_invalid_argument",
                               "the editor has no document");
    }
    if (page_index >= qw_pdf_page_count(document)) {
        return qw_pe_text_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                               QW_PDF_EDIT_TEXT_ERROR_PAGE_RANGE,
                               "page_index is outside the document");
    }
    page = qw_pdf_page(document, page_index);
    if (page == NULL) {
        return qw_pe_text_fail(report, QW_STATUS_ERR_INTERNAL,
                               "pdf/edit_text_extract_failed",
                               "the page is unavailable");
    }
    if (page->dict != NULL) {
        page_object = (size_t)page->dict->object_number;
    }
    capture = report != NULL ? report : qw_report_create();
    if (capture == NULL) {
        return qw_pe_text_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                               "internal/out_of_memory",
                               "cannot create a warning capture report");
    }
    if (report == NULL) {
        owned_capture = capture;
    }
    first_warning = qw_report_warning_count(capture);

    arena = qw_arena_create(8192);
    scratch = qw_arena_create(65536);
    if (arena == NULL || scratch == NULL) {
        qw_arena_destroy(arena);
        qw_arena_destroy(scratch);
        if (owned_capture != NULL) {
            qw_report_destroy(owned_capture);
        }
        return qw_pe_text_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                               "internal/out_of_memory",
                               "cannot allocate text snapshot arenas");
    }
    qw_error_clear(&error);
    status = (QwStatus)qw_pdf_layout_extract_page(document, page, scratch,
                                                  capture, &layout, &error);
    qw_arena_destroy(scratch);
    scratch = NULL;

    if (status == QW_STATUS_ERR_EMPTY) {
        snapshot = qw_pe_text_new_snapshot(arena);
        if (snapshot == NULL) {
            qw_arena_destroy(arena);
            if (owned_capture != NULL) {
                qw_report_destroy(owned_capture);
            }
            return qw_pe_text_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                                   "internal/out_of_memory",
                                   "cannot allocate the text snapshot");
        }
        snapshot->layout = NULL;
        snapshot->info.status = QW_PDF_EDIT_TEXT_STATUS_EMPTY;
        snapshot->info.flags = QW_PDF_EDIT_TEXT_FLAG_EMPTY;
        snapshot->info.page_index = page_index;
        snapshot->info.page_object = (long long)page_object;
        (void)qw_report_add_warning(
            capture, QW_PDF_EDIT_TEXT_WARNING_EMPTY,
            "the page has no text layout records; the snapshot is EMPTY", NULL);
        if (qw_pe_text_copy_warnings(snapshot, capture, first_warning) !=
            QW_STATUS_OK) {
            qw_arena_destroy(arena);
            if (owned_capture != NULL) {
                qw_report_destroy(owned_capture);
            }
            return qw_pe_text_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                                   "internal/out_of_memory",
                                   "cannot copy text warnings");
        }
        *out_snapshot = snapshot;
        if (owned_capture != NULL) {
            qw_report_destroy(owned_capture);
        }
        return QW_STATUS_OK;
    }
    if (status != QW_STATUS_OK || layout == NULL) {
        if (layout != NULL) {
            qw_pdf_layout_snapshot_destroy(&layout);
        }
        if (status == QW_STATUS_OK) {
            status = QW_STATUS_ERR_INTERNAL;
        }
        qw_report_add_error(
            capture, status,
            error.code[0] != '\0' ? error.code
                                  : QW_PDF_EDIT_TEXT_ERROR_EXTRACT_FAILED,
            error.message[0] != '\0' ? error.message
                                     : "page text layout extraction failed");
        qw_arena_destroy(arena);
        if (owned_capture != NULL) {
            qw_report_destroy(owned_capture);
        }
        return status;
    }
    qw_error_clear(&validate_error);
    status = (QwStatus)qw_pdf_layout_snapshot_validate(layout, &validate_error);
    if (status != QW_STATUS_OK) {
        qw_pdf_layout_snapshot_destroy(&layout);
        qw_report_add_error(capture,
                            status != QW_STATUS_OK ? status
                                                   : QW_STATUS_ERR_INTERNAL,
                            QW_PDF_EDIT_TEXT_ERROR_VALIDATE_FAILED,
                            validate_error.message[0] != '\0'
                                ? validate_error.message
                                : "the producer layout snapshot failed "
                                  "structural validation");
        qw_arena_destroy(arena);
        if (owned_capture != NULL) {
            qw_report_destroy(owned_capture);
        }
        return status != QW_STATUS_OK ? status : QW_STATUS_ERR_INTERNAL;
    }
    snapshot = qw_pe_text_new_snapshot(arena);
    if (snapshot == NULL) {
        qw_pdf_layout_snapshot_destroy(&layout);
        qw_arena_destroy(arena);
        if (owned_capture != NULL) {
            qw_report_destroy(owned_capture);
        }
        return qw_pe_text_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                               "internal/out_of_memory",
                               "cannot allocate the text snapshot");
    }
    snapshot->layout = layout;
    snapshot->info.status = QW_PDF_EDIT_TEXT_STATUS_OK;
    snapshot->info.page_index = page_index;
    snapshot->info.page_object = (long long)page_object;
    snapshot->info.flags = 0;
    if (qw_pe_text_copy_warnings(snapshot, capture, first_warning) !=
        QW_STATUS_OK) {
        qw_pdf_layout_snapshot_destroy(&layout);
        snapshot->layout = NULL;
        qw_arena_destroy(arena);
        if (owned_capture != NULL) {
            qw_report_destroy(owned_capture);
        }
        return qw_pe_text_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                               "internal/out_of_memory",
                               "cannot copy text warnings");
    }
    status = qw_pe_text_build_maps(snapshot, document, page, report);
    if (status != QW_STATUS_OK) {
        qw_pdf_layout_snapshot_destroy(&snapshot->layout);
        qw_arena_destroy(arena);
        if (owned_capture != NULL) {
            qw_report_destroy(owned_capture);
        }
        return status;
    }
    *out_snapshot = snapshot;
    if (owned_capture != NULL) {
        qw_report_destroy(owned_capture);
    }
    return QW_STATUS_OK;
}

void qw_pdf_edit_text_snapshot_release(QwPdfEditTextSnapshot *snapshot) {
    if (snapshot == NULL) {
        return;
    }
    if (snapshot->layout != NULL) {
        qw_pdf_layout_snapshot_release(snapshot->layout);
        snapshot->layout = NULL;
    }
    if (snapshot->arena != NULL) {
        QwArena *arena = snapshot->arena;
        snapshot->arena = NULL;
        qw_arena_destroy(arena);
    }
}

const QwPdfLayoutSnapshot *qw_pdf_edit_text_snapshot_layout(
    const QwPdfEditTextSnapshot *snapshot) {
    return snapshot != NULL ? snapshot->layout : NULL;
}

QwStatus qw_pdf_edit_text_snapshot_info(
    const QwPdfEditTextSnapshot *snapshot, QwPdfEditTextInfo *out_info) {
    if (snapshot == NULL || out_info == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    *out_info = snapshot->info;
    return QW_STATUS_OK;
}

size_t qw_pdf_edit_text_warning_count(
    const QwPdfEditTextSnapshot *snapshot) {
    return snapshot != NULL ? snapshot->info.warning_count : 0u;
}

QwStatus qw_pdf_edit_text_warning(const QwPdfEditTextSnapshot *snapshot,
                                  size_t index,
                                  QwPdfEditTextWarning *out_warning) {
    if (snapshot == NULL || out_warning == NULL ||
        index >= snapshot->info.warning_count || snapshot->warnings == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    *out_warning = snapshot->warnings[index];
    return QW_STATUS_OK;
}

QwStatus qw_pdf_edit_text_scope_map(const QwPdfEditTextSnapshot *snapshot,
                                    uint32_t scope_index,
                                    QwPdfEditTextScopeMap *out_map) {
    if (snapshot == NULL || out_map == NULL ||
        snapshot->info.status == QW_PDF_EDIT_TEXT_STATUS_EMPTY ||
        scope_index >= snapshot->info.scope_count || snapshot->scopes == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    *out_map = snapshot->scopes[scope_index];
    return QW_STATUS_OK;
}

QwStatus qw_pdf_edit_text_font_map(const QwPdfEditTextSnapshot *snapshot,
                                   uint32_t font_index,
                                   QwPdfEditTextFontMap *out_map) {
    if (snapshot == NULL || out_map == NULL ||
        snapshot->info.status == QW_PDF_EDIT_TEXT_STATUS_EMPTY ||
        font_index >= snapshot->info.font_count || snapshot->fonts == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    *out_map = snapshot->fonts[font_index];
    return QW_STATUS_OK;
}

static QwStatus qw_pe_text_locate_report(QwReport *report, QwStatus status,
                                         const char *code,
                                         const char *message) {
    if (report != NULL) {
        qw_report_add_error(report, status, code, message);
    }
    return status;
}

QwStatus qw_pdf_edit_text_locate(const QwPdfEditTextSnapshot *snapshot,
                                 uint32_t scope_index, size_t logical_offset,
                                 QwPdfEditTextLocation *out_location,
                                 QwReport *report) {
    const QwPdfLayoutScope *scope;
    const QwPeTextLocator *locator;
    size_t index;

    if (out_location != NULL) {
        memset(out_location, 0, sizeof(*out_location));
    }
    if (snapshot == NULL || out_location == NULL) {
        return qw_pe_text_locate_report(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                                        "pdf/edit_invalid_argument",
                                        "snapshot and out_location must be "
                                        "non-NULL");
    }
    if (snapshot->info.status == QW_PDF_EDIT_TEXT_STATUS_EMPTY ||
        scope_index >= snapshot->info.scope_count || snapshot->scopes == NULL) {
        return qw_pe_text_locate_report(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                                        "pdf/edit_invalid_argument",
                                        "scope_index is not a layout scope of "
                                        "this text snapshot");
    }
    scope = qw_pdf_layout_scope(snapshot->layout, scope_index);
    locator = &snapshot->locators[scope_index];
    if (scope == NULL) {
        return qw_pe_text_locate_report(report, QW_STATUS_ERR_UNSUPPORTED,
                                        QW_PDF_EDIT_TEXT_ERROR_OFFSET_UNMAPPED,
                                        "the layout scope record is unavailable");
    }
    if ((uint64_t)logical_offset > scope->content_size) {
        return qw_pe_text_locate_report(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                                        QW_PDF_EDIT_TEXT_ERROR_OFFSET_UNMAPPED,
                                        "logical offset is beyond the scope's "
                                        "decoded content");
    }
    if (!locator->mapped) {
        return qw_pe_text_locate_report(
            report, QW_STATUS_ERR_UNSUPPORTED,
            QW_PDF_EDIT_TEXT_ERROR_OFFSET_UNMAPPED,
            snapshot->scopes[scope_index].content_reason != NULL
                ? snapshot->scopes[scope_index].content_reason
                : "the scope content has no native stream mapping");
    }
    out_location->scope_index = scope_index;
    out_location->logical_offset = logical_offset;
    if (locator->is_form) {
        if (logical_offset == (size_t)scope->content_size) {
            out_location->at_content_end = 1;
            return QW_STATUS_OK;
        }
        if (locator->stream_count == 0u || locator->sizes == NULL ||
            locator->objects == NULL ||
            logical_offset >= locator->sizes[0]) {
            return qw_pe_text_locate_report(
                report, QW_STATUS_ERR_UNSUPPORTED,
                QW_PDF_EDIT_TEXT_ERROR_OFFSET_UNMAPPED,
                "the Form content offset is outside the mapped stream");
        }
        out_location->is_data = 1;
        out_location->stream_index = 0u;
        out_location->stream_object = locator->objects[0];
        out_location->stream_offset = logical_offset;
        out_location->stream_size = locator->sizes[0];
        out_location->contents_object = 0;
        return QW_STATUS_OK;
    }
    if (logical_offset == (size_t)scope->content_size) {
        out_location->at_content_end = 1;
        return QW_STATUS_OK;
    }
    for (index = 0u; index < locator->stream_count; index++) {
        size_t start = locator->starts[index];
        size_t end = start + locator->sizes[index];
        if (logical_offset < start) {
            break;
        }
        if (logical_offset < end) {
            out_location->is_data = 1;
            out_location->stream_index = index;
            out_location->stream_object = locator->objects[index];
            out_location->stream_offset = logical_offset - start;
            out_location->stream_size = locator->sizes[index];
            out_location->contents_object = locator->contents_object;
            return QW_STATUS_OK;
        }
        if (logical_offset == end) {
            out_location->in_separator = 1;
            return QW_STATUS_OK;
        }
    }
    return qw_pe_text_locate_report(
        report, QW_STATUS_ERR_UNSUPPORTED, QW_PDF_EDIT_TEXT_ERROR_OFFSET_UNMAPPED,
        "the logical offset does not fall inside a mapped content stream");
}
