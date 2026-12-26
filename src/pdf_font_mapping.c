/*
 * T04 source-character mapping engine: simple fonts and Type0 fonts.
 * The authoritative contract and mapping rules live in pdf_font_mapping.h.
 */

#include "pdf_font_mapping.h"

#include <stdio.h>
#include <string.h>

#include "pdf_cmap_internal.h"
#include "pdf_font_mapping_internal.h"
#include "pdf_font_program.h"
#include "pdf_mapping_tables.h"
#include "quirewise/pdf/internal/pdf_internal.h"

/* ------------------------------------------------------------- helpers --- */

static int mapping_fail(QwError *error, QwStatus status, const char *code,
                        const char *message, const char *location) {
    if (error != NULL) {
        qw_error_set(error, status, code, message);
        if (location != NULL) {
            qw_error_set_location(error, location);
        }
    }
    return (int)status;
}

static void mapping_warn(QwPdfFontMapping *mapping, uint32_t bit,
                         const char *code, const char *message) {
    if ((mapping->warning_flags & bit) != 0u) {
        return;
    }
    mapping->warning_flags |= bit;
    if (mapping->report != NULL) {
        qw_report_add_warning(mapping->report, code, message,
                              mapping->base_name != NULL ? mapping->base_name
                                                         : "font");
    }
}

/* Decodes a stream into arena memory.  Returns 1 on success, 0 when the
 * stream is empty or failed to decode (decode_failed distinguishes), -1 on
 * out of memory. */
static int mapping_stream_bytes(QwPdfDocument *document, QwPdfObj *stream,
                                QwArena *arena, const uint8_t **out_data,
                                size_t *out_size, int *out_decode_failed) {
    QwBuffer decoded;
    QwError error;
    uint8_t *copy;
    int status;

    *out_data = NULL;
    *out_size = 0u;
    if (out_decode_failed != NULL) {
        *out_decode_failed = 0;
    }
    qw_error_clear(&error);
    qw_buffer_init(&decoded);
    status = qw_pdf_stream_decode(document, stream, &decoded, &error);
    if (status != QW_STATUS_OK) {
        qw_buffer_free(&decoded);
        if (out_decode_failed != NULL) {
            *out_decode_failed = 1;
        }
        return 0;
    }
    if (decoded.size == 0u) {
        qw_buffer_free(&decoded);
        return 0;
    }
    copy = (uint8_t *)qw_arena_alloc(arena, decoded.size, 1);
    if (copy == NULL) {
        qw_buffer_free(&decoded);
        return -1;
    }
    memcpy(copy, decoded.data, decoded.size);
    *out_data = copy;
    *out_size = decoded.size;
    qw_buffer_free(&decoded);
    return 1;
}

static char *mapping_find_resource_name(QwPdfDocument *document,
                                        QwPdfObj *resources, QwPdfObj *font,
                                        QwArena *arena) {
    QwPdfObj *fonts;
    size_t index;

    if (resources == NULL) {
        return NULL;
    }
    fonts = qw_pdf_dict_get(document, resources, "Font");
    if (fonts == NULL || fonts->kind != QW_PDF_DICT) {
        return NULL;
    }
    for (index = 0u; index < fonts->value.dict.count; index++) {
        QwPdfObj *resolved =
            qw_pdf_resolve(document, fonts->value.dict.entries[index].value);
        if (resolved == font) {
            return qw_arena_strdup(arena, fonts->value.dict.entries[index].key);
        }
    }
    return NULL;
}

static const char *mapping_subtype(QwPdfDocument *document, QwPdfObj *font) {
    return qw_pdf_obj_name(document,
                           qw_pdf_dict_get(document, font, "Subtype"));
}

static int mapping_has_subset_prefix(const char *name) {
    size_t index;

    if (name == NULL || strlen(name) <= 7u || name[6] != '+') {
        return 0;
    }
    for (index = 0u; index < 6u; index++) {
        if (name[index] < 'A' || name[index] > 'Z') {
            return 0;
        }
    }
    return 1;
}

static int mapping_is_standard14(const char *name) {
    static const char *const names[] = {
        "Courier", "Courier-Bold", "Courier-Oblique", "Courier-BoldOblique",
        "Helvetica", "Helvetica-Bold", "Helvetica-Oblique",
        "Helvetica-BoldOblique", "Times-Roman", "Times-Bold", "Times-Italic",
        "Times-BoldItalic", "Symbol", "ZapfDingbats"};
    size_t index;

    if (name == NULL) {
        return 0;
    }
    for (index = 0u; index < sizeof(names) / sizeof(names[0]); index++) {
        if (strcmp(name, names[index]) == 0) {
            return 1;
        }
    }
    return 0;
}

static int mapping_is_symbol_base(const char *name) {
    return name != NULL &&
           (strcmp(name, "Symbol") == 0 || strcmp(name, "ZapfDingbats") == 0);
}

static QwPdfLayoutFontKind mapping_kind_from_subtype(const char *subtype) {
    if (subtype == NULL) {
        return QW_PDF_LAYOUT_FONT_UNKNOWN;
    }
    if (strcmp(subtype, "Type1") == 0) {
        return QW_PDF_LAYOUT_FONT_TYPE1;
    }
    if (strcmp(subtype, "TrueType") == 0) {
        return QW_PDF_LAYOUT_FONT_TRUETYPE;
    }
    if (strcmp(subtype, "Type3") == 0) {
        return QW_PDF_LAYOUT_FONT_TYPE3;
    }
    if (strcmp(subtype, "Type0") == 0) {
        return QW_PDF_LAYOUT_FONT_TYPE0_CID;
    }
    if (strcmp(subtype, "MMType1") == 0) {
        return QW_PDF_LAYOUT_FONT_MMTYPE1;
    }
    return QW_PDF_LAYOUT_FONT_OTHER;
}

/* Extracts a /Differences name (or arbitrary string) with its byte length. */
static const char *mapping_item_name(QwPdfObj *item, size_t *out_length) {
    if (item == NULL) {
        return NULL;
    }
    if (item->kind == QW_PDF_NAME) {
        *out_length = strlen(item->value.name);
        return item->value.name;
    }
    if (item->kind == QW_PDF_STRING) {
        *out_length = item->value.string.size;
        return (const char *)item->value.string.data;
    }
    return NULL;
}

/* ----------------------------------------------------- stream resolver --- */

typedef struct QwPdfMappingResolverCtx {
    QwPdfDocument *document;
    QwPdfObj *resources;
    QwArena *arena;
} QwPdfMappingResolverCtx;

static int mapping_resolve_cmap(void *context, const char *name,
                                const uint8_t **out_data, size_t *out_size,
                                const void **out_identity) {
    QwPdfMappingResolverCtx *ctx = (QwPdfMappingResolverCtx *)context;
    QwPdfObj *cmaps;
    QwPdfObj *stream;
    const uint8_t *data = NULL;
    size_t size = 0u;
    int failed = 0;

    if (ctx == NULL || ctx->resources == NULL) {
        return 0;
    }
    cmaps = qw_pdf_dict_get(ctx->document, ctx->resources, "CMap");
    if (cmaps == NULL || cmaps->kind != QW_PDF_DICT) {
        return 0;
    }
    stream = qw_pdf_dict_get(ctx->document, cmaps, name);
    if (stream == NULL || stream->kind != QW_PDF_STREAM) {
        return 0;
    }
    if (mapping_stream_bytes(ctx->document, stream, ctx->arena, &data, &size,
                             &failed) != 1) {
        return 0;
    }
    *out_data = data;
    *out_size = size;
    *out_identity = stream;
    return 1;
}

/* ------------------------------------------------------- create helpers -- */

static int mapping_parse_tounicode(QwPdfFontMapping *mapping,
                                   QwPdfObj *font_dict,
                                   const QwPdfCMapUseResolver *resolver,
                                   uint32_t options, QwError *error) {
    QwPdfObj *to_unicode = qw_pdf_dict_get(mapping->document, font_dict,
                                           "ToUnicode");
    const uint8_t *data = NULL;
    size_t size = 0u;
    int failed = 0;
    QwPdfCMapParseOptions parse_options;
    int status;

    if (to_unicode == NULL || to_unicode->kind != QW_PDF_STREAM) {
        return QW_STATUS_OK;
    }
    status = mapping_stream_bytes(mapping->document, to_unicode,
                                  mapping->arena, &data, &size, &failed);
    if (status < 0) {
        return mapping_fail(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                            QW_PDF_MAPPING_ERROR_OUT_OF_MEMORY,
                            "cannot copy the ToUnicode stream",
                            mapping->base_name);
    }
    if (status == 0) {
        if (failed) {
            if ((options & QW_PDF_MAPPING_OPTION_TOLERATE_BAD_TOUNICODE) !=
                0u) {
                mapping_warn(mapping, QW_MAP_WARN_TOUNICODE,
                             QW_PDF_MAPPING_WARN_TOUNICODE_IGNORED,
                             "ToUnicode stream could not be decoded; ignored");
                return QW_STATUS_OK;
            }
            return mapping_fail(error, QW_STATUS_ERR_FORMAT,
                                QW_PDF_MAPPING_ERROR_TRUNCATED,
                                "ToUnicode stream could not be decoded",
                                mapping->base_name);
        }
        return QW_STATUS_OK; /* empty stream: no mappings */
    }
    memset(&parse_options, 0, sizeof(parse_options));
    parse_options.root_identity = to_unicode;
    parse_options.resolver = resolver;
    status = qw_pdf_t04_cmap_parse(mapping->arena, data, size, &parse_options,
                               &mapping->tounicode, error);
    if (status != QW_STATUS_OK) {
        if ((options & QW_PDF_MAPPING_OPTION_TOLERATE_BAD_TOUNICODE) != 0u) {
            mapping->tounicode = NULL;
            mapping_warn(mapping, QW_MAP_WARN_TOUNICODE,
                         QW_PDF_MAPPING_WARN_TOUNICODE_IGNORED,
                         "malformed ToUnicode CMap; ignored");
            if (error != NULL) {
                qw_error_clear(error);
            }
            return QW_STATUS_OK;
        }
        return status;
    }
    return QW_STATUS_OK;
}

static int mapping_load_program(QwPdfFontMapping *mapping,
                                QwPdfObj *program_dict, uint32_t options,
                                QwError *error) {
    QwPdfObj *descriptor = qw_pdf_dict_get(mapping->document, program_dict,
                                           "FontDescriptor");
    int has_descriptor =
        descriptor != NULL && descriptor->kind == QW_PDF_DICT;
    long long descriptor_flags = 0;
    int status;

    if (has_descriptor) {
        descriptor_flags = qw_pdf_obj_int(
            mapping->document,
            qw_pdf_dict_get(mapping->document, descriptor, "Flags"), 0);
        if ((descriptor_flags & 4) != 0) {
            mapping->flags |= QW_PDF_LAYOUT_FONT_FLAG_SYMBOLIC;
        }
    }
    if ((options & QW_PDF_MAPPING_OPTION_SKIP_FONT_PROGRAM) != 0u) {
        mapping->embedding = QW_PDF_LAYOUT_FONT_EMBEDDING_UNKNOWN;
        mapping->source = QW_PDF_LAYOUT_FONT_SOURCE_UNRESOLVED;
        return QW_STATUS_OK;
    }
    status = qw_pdf_font_program_load(mapping->document, program_dict,
                                      mapping->arena, &mapping->program,
                                      error);
    if (status != QW_STATUS_OK) {
        return status;
    }
    if (mapping->program.kind == QW_PDF_PROGRAM_NONE) {
        mapping->embedding = has_descriptor
                                 ? QW_PDF_LAYOUT_FONT_EMBEDDING_NOT_EMBEDDED
                                 : QW_PDF_LAYOUT_FONT_EMBEDDING_UNKNOWN;
        mapping->source = QW_PDF_LAYOUT_FONT_SOURCE_UNRESOLVED;
    } else if (mapping->program.kind == QW_PDF_PROGRAM_UNUSABLE) {
        mapping->embedding = QW_PDF_LAYOUT_FONT_EMBEDDING_EMBEDDED;
        mapping->source = QW_PDF_LAYOUT_FONT_SOURCE_UNRESOLVED;
        mapping->units_per_em = 0u;
        mapping_warn(mapping, QW_MAP_WARN_PROGRAM,
                     QW_PDF_MAPPING_WARN_FONT_PROGRAM,
                     "embedded font program is unreadable; GIDs unresolved");
    } else {
        mapping->embedding = QW_PDF_LAYOUT_FONT_EMBEDDING_EMBEDDED;
        mapping->source = QW_PDF_LAYOUT_FONT_SOURCE_EMBEDDED;
        mapping->units_per_em = mapping->program.units_per_em;
    }
    return QW_STATUS_OK;
}

static int mapping_parse_simple_base(QwPdfFontMapping *mapping,
                                     QwError *error) {
    QwPdfDocument *document = mapping->document;
    QwPdfObj *encoding = qw_pdf_dict_get(document, mapping->font_dict,
                                         "Encoding");
    QwPdfObj *dictionary = NULL;
    const char *base_name = NULL;

    mapping->base = QW_PDF_BASE_NONE;
    mapping->base_defaulted = 0;
    mapping->base_from_builtin_font_cmap = 0;
    mapping->base_confidence = QW_PDF_LAYOUT_CONFIDENCE_DERIVED;
    if (encoding != NULL) {
        if (encoding->kind == QW_PDF_NAME) {
            base_name = encoding->value.name;
        } else if (encoding->kind == QW_PDF_DICT) {
            QwPdfObj *base_object = qw_pdf_dict_get(document, encoding,
                                                    "BaseEncoding");
            dictionary = encoding;
            if (base_object != NULL) {
                base_name = qw_pdf_obj_name(document, base_object);
            }
        }
    }
    if (dictionary != NULL) {
        QwPdfObj *differences = qw_pdf_dict_get(document, dictionary,
                                                "Differences");
        if (differences != NULL && differences->kind == QW_PDF_ARRAY) {
            long long current = 0;
            size_t index;
            for (index = 0u; index < differences->value.array.count; index++) {
                QwPdfObj *item = qw_pdf_array_get(document, differences,
                                                  index);
                if (item == NULL) {
                    continue;
                }
                if (item->kind == QW_PDF_INT) {
                    current = item->value.integer;
                } else {
                    size_t length = 0u;
                    const char *name = mapping_item_name(item, &length);
                    if (name != NULL && current >= 0 && current <= 255) {
                        mapping->differences[(size_t)current] =
                            qw_arena_strndup(mapping->arena, name, length);
                    }
                    current++;
                }
            }
        }
    }
    if (base_name != NULL) {
        mapping->base = qw_pdf_base_encoding_from_name(base_name);
        mapping->base_defaulted = 0;
        mapping->base_confidence = QW_PDF_LAYOUT_CONFIDENCE_DERIVED;
        if (mapping->base == QW_PDF_BASE_NONE) {
            mapping_warn(mapping, QW_MAP_WARN_BASE_ENCODING,
                         QW_PDF_MAPPING_WARN_UNKNOWN_BASE_ENCODING,
                         "unsupported base encoding; codes stay unmapped "
                         "unless /ToUnicode or /Differences maps them");
        }
    } else if (mapping->kind == QW_PDF_LAYOUT_FONT_TRUETYPE &&
               mapping->program.kind == QW_PDF_PROGRAM_TRUETYPE &&
               qw_pdf_program_has_cmap(&mapping->program)) {
        mapping->base_from_builtin_font_cmap = 1;
    } else if (mapping_is_symbol_base(mapping->base_name)) {
        mapping_warn(mapping, QW_MAP_WARN_SYMBOL,
                     QW_PDF_MAPPING_WARN_SYMBOL_FONT,
                     "Symbol/ZapfDingbats built-in encoding is not mapped to "
                     "Latin text by T04; T06 owns symbol mapping");
    } else {
        mapping->base = QW_PDF_BASE_STANDARD;
        mapping->base_defaulted = 1;
        mapping->base_confidence =
            mapping_is_standard14(mapping->base_name)
                ? QW_PDF_LAYOUT_CONFIDENCE_DERIVED
                : QW_PDF_LAYOUT_CONFIDENCE_FALLBACK;
    }
    (void)error;
    return QW_STATUS_OK;
}

static int mapping_create_simple(QwPdfFontMapping *mapping, uint32_t options,
                                 const QwPdfCMapUseResolver *resolver,
                                 QwError *error) {
    int status;

    mapping->has_cid = 0;
    mapping->writing_mode = QW_PDF_LAYOUT_WRITING_HORIZONTAL;
    status = mapping_load_program(mapping, mapping->font_dict, options, error);
    if (status != QW_STATUS_OK) {
        return status;
    }
    if (mapping_is_symbol_base(mapping->base_name)) {
        mapping->flags |= QW_PDF_LAYOUT_FONT_FLAG_SYMBOLIC;
    }
    status = mapping_parse_simple_base(mapping, error);
    if (status != QW_STATUS_OK) {
        return status;
    }
    status = mapping_parse_tounicode(mapping, mapping->font_dict, resolver,
                                     options, error);
    if (status != QW_STATUS_OK) {
        return status;
    }
    return QW_STATUS_OK;
}

static int mapping_type0_encoding(QwPdfFontMapping *mapping,
                                  QwPdfObj *font_dict,
                                  const QwPdfCMapUseResolver *resolver,
                                  const QwPdfMappingResolverCtx *resolver_ctx,
                                  QwError *error) {
    QwPdfDocument *document = mapping->document;
    QwPdfObj *encoding = qw_pdf_dict_get(document, font_dict, "Encoding");
    QwPdfCMapParseOptions parse_options;
    const uint8_t *data = NULL;
    size_t size = 0u;
    int failed = 0;
    int status;
    int wmode;

    memset(&parse_options, 0, sizeof(parse_options));
    parse_options.resolver = resolver;
    if (encoding == NULL) {
        return mapping_fail(error, QW_STATUS_ERR_FORMAT,
                            QW_PDF_MAPPING_ERROR_FONT,
                            "Type0 font has no Encoding CMap",
                            mapping->base_name);
    }
    if (encoding->kind == QW_PDF_NAME) {
        const char *name = encoding->value.name;
        parse_options.root_name = name;
        if (strcmp(name, "Identity-H") == 0 ||
            strcmp(name, "Identity-V") == 0) {
            status = qw_pdf_cmap_create_identity(
                mapping->arena, strcmp(name, "Identity-V") == 0,
                &mapping->encoding_cmap, error);
            if (status != QW_STATUS_OK) {
                return status;
            }
        } else {
            QwPdfObj *cmaps = qw_pdf_dict_get(document, mapping->resources,
                                              "CMap");
            QwPdfObj *stream = NULL;
            if (cmaps != NULL && cmaps->kind == QW_PDF_DICT) {
                stream = qw_pdf_dict_get(document, cmaps, name);
            }
            if (stream == NULL || stream->kind != QW_PDF_STREAM) {
                return mapping_fail(
                    error, QW_STATUS_ERR_UNSUPPORTED,
                    QW_PDF_MAPPING_ERROR_UNSUPPORTED_BASE_CMAP,
                    "named Type0 encoding CMap is not resolvable; predefined "
                    "CJK CMaps are not bundled",
                    mapping->base_name);
            }
            status = mapping_stream_bytes(document, stream, mapping->arena,
                                          &data, &size, &failed);
            if (status < 0) {
                return mapping_fail(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                    QW_PDF_MAPPING_ERROR_OUT_OF_MEMORY,
                                    "cannot copy the encoding CMap stream",
                                    mapping->base_name);
            }
            if (status == 0) {
                return mapping_fail(error, QW_STATUS_ERR_FORMAT,
                                    QW_PDF_MAPPING_ERROR_CMAP_FORMAT,
                                    "encoding CMap stream is unreadable",
                                    mapping->base_name);
            }
            parse_options.root_identity = stream;
            status = qw_pdf_t04_cmap_parse(mapping->arena, data, size,
                                       &parse_options,
                                       &mapping->encoding_cmap, error);
            if (status != QW_STATUS_OK) {
                return status;
            }
        }
    } else if (encoding->kind == QW_PDF_STREAM) {
        parse_options.root_identity = encoding;
        status = mapping_stream_bytes(document, encoding, mapping->arena,
                                      &data, &size, &failed);
        if (status < 0) {
            return mapping_fail(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                QW_PDF_MAPPING_ERROR_OUT_OF_MEMORY,
                                "cannot copy the encoding CMap stream",
                                mapping->base_name);
        }
        if (status == 0) {
            return mapping_fail(error, QW_STATUS_ERR_FORMAT,
                                QW_PDF_MAPPING_ERROR_CMAP_FORMAT,
                                "encoding CMap stream is unreadable",
                                mapping->base_name);
        }
        status = qw_pdf_t04_cmap_parse(mapping->arena, data, size,
                                   &parse_options, &mapping->encoding_cmap,
                                   error);
        if (status != QW_STATUS_OK) {
            return status;
        }
    } else {
        return mapping_fail(error, QW_STATUS_ERR_FORMAT,
                            QW_PDF_MAPPING_ERROR_FONT,
                            "Type0 Encoding must be a CMap name or stream",
                            mapping->base_name);
    }
    wmode = qw_pdf_cmap_wmode(mapping->encoding_cmap);
    if (wmode == 1) {
        mapping->writing_mode = QW_PDF_LAYOUT_WRITING_VERTICAL;
        mapping->flags |= QW_PDF_LAYOUT_FONT_FLAG_VERTICAL;
    } else {
        mapping->writing_mode = QW_PDF_LAYOUT_WRITING_HORIZONTAL;
    }
    (void)resolver_ctx;
    return QW_STATUS_OK;
}

static int mapping_create_type0(QwPdfFontMapping *mapping, uint32_t options,
                                const QwPdfCMapUseResolver *resolver,
                                const QwPdfMappingResolverCtx *resolver_ctx,
                                QwError *error) {
    QwPdfDocument *document = mapping->document;
    QwPdfObj *descendants;
    QwPdfObj *descendant;
    const char *descendant_subtype;
    int status;

    mapping->has_cid = 1;
    mapping->cid_kind = -1;
    descendants = qw_pdf_dict_get(document, mapping->font_dict,
                                  "DescendantFonts");
    if (descendants == NULL || descendants->kind != QW_PDF_ARRAY ||
        descendants->value.array.count == 0u) {
        return mapping_fail(error, QW_STATUS_ERR_FORMAT,
                            QW_PDF_MAPPING_ERROR_FONT,
                            "Type0 font has no DescendantFonts array",
                            mapping->base_name);
    }
    descendant = qw_pdf_array_get(document, descendants, 0u);
    if (descendant == NULL || descendant->kind != QW_PDF_DICT) {
        return mapping_fail(error, QW_STATUS_ERR_FORMAT,
                            QW_PDF_MAPPING_ERROR_FONT,
                            "Type0 descendant is not a font dictionary",
                            mapping->base_name);
    }
    descendant_subtype = mapping_subtype(document, descendant);
    if (descendant_subtype != NULL &&
        strcmp(descendant_subtype, "CIDFontType0") == 0) {
        mapping->cid_kind = 0;
    } else if (descendant_subtype != NULL &&
               strcmp(descendant_subtype, "CIDFontType2") == 0) {
        mapping->cid_kind = 2;
    } else {
        return mapping_fail(error, QW_STATUS_ERR_UNSUPPORTED,
                            QW_PDF_MAPPING_ERROR_UNSUPPORTED_FONT,
                            "unsupported Type0 descendant font subtype",
                            mapping->base_name);
    }
    status = mapping_load_program(mapping, descendant, options, error);
    if (status != QW_STATUS_OK) {
        return status;
    }
    if (mapping->cid_kind == 2) {
        QwPdfObj *map = qw_pdf_dict_get(document, descendant, "CIDToGIDMap");
        if (map == NULL ||
            (map->kind == QW_PDF_NAME &&
             strcmp(map->value.name, "Identity") == 0)) {
            mapping->cid_to_gid_mode = 0;
        } else if (map->kind == QW_PDF_STREAM) {
            const uint8_t *data = NULL;
            size_t size = 0u;
            int failed = 0;
            status = mapping_stream_bytes(document, map, mapping->arena, &data,
                                          &size, &failed);
            if (status < 0) {
                return mapping_fail(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                    QW_PDF_MAPPING_ERROR_OUT_OF_MEMORY,
                                    "cannot copy the CIDToGIDMap stream",
                                    mapping->base_name);
            }
            if (status == 1) {
                mapping->cid_to_gid_mode = 1;
                mapping->cid_to_gid_data = data;
                mapping->cid_to_gid_size = size;
            } else {
                mapping->cid_to_gid_mode = 2;
                mapping_warn(mapping, QW_MAP_WARN_CID_RANGE,
                             QW_PDF_MAPPING_WARN_CID_TO_GID_RANGE,
                             "CIDToGIDMap stream is unreadable; GIDs stay "
                             "unresolved");
            }
        } else {
            mapping->cid_to_gid_mode = 2;
            mapping_warn(mapping, QW_MAP_WARN_CID_RANGE,
                         QW_PDF_MAPPING_WARN_CID_TO_GID_RANGE,
                         "CIDToGIDMap is neither Identity nor a stream; GIDs "
                         "stay unresolved");
        }
    } else {
        mapping->cid_to_gid_mode = 0;
    }
    status = mapping_type0_encoding(mapping, mapping->font_dict, resolver,
                                    resolver_ctx, error);
    if (status != QW_STATUS_OK) {
        return status;
    }
    status = mapping_parse_tounicode(mapping, mapping->font_dict, resolver,
                                     options, error);
    if (status != QW_STATUS_OK) {
        return status;
    }
    return QW_STATUS_OK;
}

int qw_pdf_font_mapping_create(QwPdfDocument *document, QwPdfObj *resources,
                               QwPdfObj *font, QwArena *arena,
                               const QwPdfMappingOptions *options,
                               QwReport *report, QwPdfFontMapping **out,
                               QwError *error) {
    QwPdfFontMapping *mapping;
    QwPdfObj *resolved;
    const char *subtype;
    const char *base;
    QwPdfMappingResolverCtx resolver_ctx;
    QwPdfCMapUseResolver resolver;
    uint32_t option_flags = 0u;
    int status;

    if (out == NULL) {
        return mapping_fail(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                            QW_PDF_MAPPING_ERROR_RANGE,
                            "missing mapping output", NULL);
    }
    *out = NULL;
    if (document == NULL || font == NULL || arena == NULL) {
        return mapping_fail(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                            QW_PDF_MAPPING_ERROR_RANGE,
                            "invalid mapping create arguments", NULL);
    }
    if (options != NULL) {
        if (options->struct_size != 0u &&
            options->struct_size != sizeof(*options)) {
            return mapping_fail(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                                QW_PDF_MAPPING_ERROR_RANGE,
                                "mapping options struct_size mismatch", NULL);
        }
        if ((options->flags &
             ~(QW_PDF_MAPPING_OPTION_TOLERATE_BAD_TOUNICODE |
               QW_PDF_MAPPING_OPTION_SKIP_FONT_PROGRAM)) != 0u ||
            options->reserved != 0u) {
            return mapping_fail(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                                QW_PDF_MAPPING_ERROR_RANGE,
                                "unknown mapping option flags", NULL);
        }
        option_flags = options->flags;
    }
    resolved = qw_pdf_resolve(document, font);
    if (resolved == NULL || resolved->kind != QW_PDF_DICT) {
        return mapping_fail(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                            QW_PDF_MAPPING_ERROR_FONT,
                            "font is not a dictionary", NULL);
    }
    mapping = (QwPdfFontMapping *)qw_arena_zalloc(arena, sizeof(*mapping),
                                                  sizeof(void *));
    if (mapping == NULL) {
        return mapping_fail(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                            QW_PDF_MAPPING_ERROR_OUT_OF_MEMORY,
                            "cannot allocate font mapping", NULL);
    }
    mapping->document = document;
    mapping->arena = arena;
    mapping->report = report;
    mapping->font_dict = resolved;
    mapping->resources = resources;
    mapping->resource_name =
        mapping_find_resource_name(document, resources, resolved, arena);
    base = qw_pdf_obj_name(document,
                           qw_pdf_dict_get(document, resolved, "BaseFont"));
    if (base != NULL) {
        mapping->base_name = qw_arena_strdup(arena, base);
    } else if (mapping->resource_name != NULL) {
        mapping->base_name = qw_arena_strdup(arena, mapping->resource_name);
    } else {
        mapping->base_name = qw_arena_strdup(arena, "");
    }
    if (mapping->base_name == NULL) {
        return mapping_fail(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                            QW_PDF_MAPPING_ERROR_OUT_OF_MEMORY,
                            "cannot copy the font name", NULL);
    }
    subtype = mapping_subtype(document, resolved);
    mapping->kind = mapping_kind_from_subtype(subtype);
    mapping->is_type0 = subtype != NULL && strcmp(subtype, "Type0") == 0;
    if (mapping_has_subset_prefix(mapping->base_name)) {
        mapping->flags |= QW_PDF_LAYOUT_FONT_FLAG_SUBSET;
    }
    if (mapping->is_type0) {
        mapping->flags |= QW_PDF_LAYOUT_FONT_FLAG_COMPOSITE;
    }
    memset(&resolver_ctx, 0, sizeof(resolver_ctx));
    resolver_ctx.document = document;
    resolver_ctx.resources = resources;
    resolver_ctx.arena = arena;
    memset(&resolver, 0, sizeof(resolver));
    resolver.context = &resolver_ctx;
    resolver.resolve = mapping_resolve_cmap;
    if (mapping->is_type0) {
        status = mapping_create_type0(mapping, option_flags, &resolver,
                                      &resolver_ctx, error);
    } else {
        status = mapping_create_simple(mapping, option_flags, &resolver,
                                       error);
    }
    if (status != QW_STATUS_OK) {
        return status;
    }
    *out = mapping;
    return QW_STATUS_OK;
}

void qw_pdf_font_mapping_info(const QwPdfFontMapping *mapping,
                              QwPdfMappingFontInfo *out_info) {
    if (out_info == NULL) {
        return;
    }
    memset(out_info, 0, sizeof(*out_info));
    if (mapping == NULL) {
        return;
    }
    out_info->kind = mapping->kind;
    out_info->embedding = mapping->embedding;
    out_info->source = mapping->source;
    out_info->units_per_em = mapping->units_per_em;
    out_info->flags = mapping->flags;
    out_info->resource_name = mapping->resource_name;
    out_info->base_name = mapping->base_name;
    out_info->writing_mode = mapping->writing_mode;
    out_info->has_cid = mapping->has_cid;
    out_info->has_font_program =
        mapping->program.kind == QW_PDF_PROGRAM_TRUETYPE ||
        mapping->program.kind == QW_PDF_PROGRAM_CFF ||
        mapping->program.kind == QW_PDF_PROGRAM_TYPE1;
}

/* ---------------------------------------------------------- decoding ----- */

static void mapping_store_scalars(QwPdfMappedCode *code,
                                  const uint32_t *scalars,
                                  uint32_t scalar_count) {
    memcpy(code->unicode, scalars, scalar_count * sizeof(uint32_t));
    code->unicode_count = scalar_count;
}

/* Unique reverse Unicode lookup for the TrueType built-in encoding path. */
static void mapping_ttf_builtin_unicode(QwPdfFontMapping *mapping,
                                        uint32_t code, QwPdfMappedCode *record) {
    uint32_t gid = 0u;
    uint32_t unicode = 0u;
    int have_unicode = 0;

    if ((mapping->flags & QW_PDF_LAYOUT_FONT_FLAG_SYMBOLIC) != 0u) {
        gid = qw_pdf_program_ttf_gid_symbol(&mapping->program, code);
        if (gid == 0u) {
            gid = qw_pdf_program_ttf_gid_mac(&mapping->program, code);
        }
        if (gid != 0u &&
            qw_pdf_program_ttf_unicode_for_gid(&mapping->program, gid,
                                               &unicode)) {
            have_unicode = 1;
        }
        if (gid == 0u && code >= 0x20u && code <= 0xFFu) {
            gid = qw_pdf_program_ttf_gid_unicode(&mapping->program, code);
            if (gid != 0u) {
                unicode = code;
                have_unicode = 1;
            }
        }
    } else {
        if (code >= 0x20u && code <= 0xFFu) {
            gid = qw_pdf_program_ttf_gid_unicode(&mapping->program, code);
            if (gid != 0u) {
                unicode = code;
                have_unicode = 1;
            }
        }
        if (gid == 0u) {
            uint32_t mac_unicode = 0u;
            if (qw_pdf_base_lookup(QW_PDF_BASE_MACROMAN, code, &mac_unicode,
                                   NULL) &&
                mac_unicode != code) {
                gid = qw_pdf_program_ttf_gid_unicode(&mapping->program,
                                                     mac_unicode);
                if (gid != 0u) {
                    unicode = mac_unicode;
                    have_unicode = 1;
                }
            }
        }
        if (gid == 0u) {
            gid = qw_pdf_program_ttf_gid_symbol(&mapping->program, code);
            if (gid == 0u) {
                gid = qw_pdf_program_ttf_gid_mac(&mapping->program, code);
            }
            if (gid != 0u &&
                qw_pdf_program_ttf_unicode_for_gid(&mapping->program, gid,
                                                   &unicode)) {
                have_unicode = 1;
            }
        }
    }
    if (have_unicode) {
        record->unicode[0] = unicode;
        record->unicode_count = 1u;
        record->mapping_source = QW_PDF_LAYOUT_MAP_FONT_CMAP;
        record->confidence = QW_PDF_LAYOUT_CONFIDENCE_DERIVED;
    }
}

static void mapping_resolve_simple_unicode(QwPdfFontMapping *mapping,
                                           uint32_t code,
                                           QwPdfMappedCode *record) {
    const char *differences = mapping->differences[code];
    const char *base_glyph = NULL;
    const char *glyph = NULL;
    uint32_t base_unicode = 0u;
    uint32_t scalars[QW_PDF_T04_CMAP_MAX_UNICODE_PER_CODE];
    uint32_t count = 0u;
    int base_defined = qw_pdf_base_lookup(mapping->base, code, &base_unicode,
                                          &base_glyph);

    if (differences != NULL) {
        glyph = differences;
        if (qw_pdf_agl_lookup(differences, strlen(differences), scalars,
                              QW_PDF_T04_CMAP_MAX_UNICODE_PER_CODE, &count)) {
            mapping_store_scalars(record, scalars, count);
            record->mapping_source = QW_PDF_LAYOUT_MAP_ENCODING_DIFFERENCES;
            record->confidence = QW_PDF_LAYOUT_CONFIDENCE_EXACT;
        } else if (base_defined) {
            record->unicode[0] = base_unicode;
            record->unicode_count = 1u;
            record->mapping_source = QW_PDF_LAYOUT_MAP_ENCODING_BASE;
            record->confidence = QW_PDF_LAYOUT_CONFIDENCE_FALLBACK;
        }
    } else if (base_defined) {
        glyph = base_glyph;
        record->unicode[0] = base_unicode;
        record->unicode_count = 1u;
        record->mapping_source = QW_PDF_LAYOUT_MAP_ENCODING_BASE;
        record->confidence = mapping->base_confidence;
    } else if (mapping->base_from_builtin_font_cmap) {
        mapping_ttf_builtin_unicode(mapping, code, record);
    }
    if (glyph != NULL) {
        size_t length = strlen(glyph);
        if (length >= sizeof(record->glyph_name)) {
            length = sizeof(record->glyph_name) - 1u;
        }
        memcpy(record->glyph_name, glyph, length);
        record->glyph_name[length] = '\0';
        record->glyph_name_present = 1u;
    }
}

/* Glyph names are independent of the Unicode source: a /Differences name (or
 * the base encoding's name) still drives CFF/Type1/Type3 glyph selection when
 * /ToUnicode supplies the text. */
static void mapping_simple_glyph_name(const QwPdfFontMapping *mapping,
                                      uint32_t code,
                                      QwPdfMappedCode *record) {
    const char *glyph = mapping->differences[code];
    size_t length;

    if (glyph == NULL) {
        uint32_t unicode = 0u;
        const char *base_name = NULL;
        if (qw_pdf_base_lookup(mapping->base, code, &unicode, &base_name)) {
            glyph = base_name;
        }
    }
    if (glyph == NULL) {
        return;
    }
    length = strlen(glyph);
    if (length >= sizeof(record->glyph_name)) {
        length = sizeof(record->glyph_name) - 1u;
    }
    memcpy(record->glyph_name, glyph, length);
    record->glyph_name[length] = '\0';
    record->glyph_name_present = 1u;
}

static uint32_t mapping_simple_gid(const QwPdfFontMapping *mapping,
                                   const QwPdfMappedCode *record) {
    if (mapping->kind == QW_PDF_LAYOUT_FONT_TYPE3) {
        return QW_PDF_LAYOUT_NO_GID;
    }
    if (mapping->program.kind == QW_PDF_PROGRAM_TRUETYPE) {
        uint32_t gid = 0u;
        if ((mapping->flags & QW_PDF_LAYOUT_FONT_FLAG_SYMBOLIC) != 0u) {
            gid = qw_pdf_program_ttf_gid_symbol(&mapping->program,
                                                record->code);
            if (gid == 0u) {
                gid = qw_pdf_program_ttf_gid_mac(&mapping->program,
                                                 record->code);
            }
            if (gid == 0u && record->unicode_count == 1u) {
                gid = qw_pdf_program_ttf_gid_unicode(&mapping->program,
                                                     record->unicode[0]);
            }
        } else {
            if (record->unicode_count == 1u) {
                gid = qw_pdf_program_ttf_gid_unicode(&mapping->program,
                                                     record->unicode[0]);
            }
            if (gid == 0u && record->code <= 0xFFu) {
                gid = qw_pdf_program_ttf_gid_unicode(&mapping->program,
                                                     record->code);
            }
            if (gid == 0u) {
                gid = qw_pdf_program_ttf_gid_symbol(&mapping->program,
                                                    record->code);
            }
            if (gid == 0u) {
                gid = qw_pdf_program_ttf_gid_mac(&mapping->program,
                                                 record->code);
            }
        }
        return gid != 0u ? gid : QW_PDF_LAYOUT_NO_GID;
    }
    if (mapping->program.kind == QW_PDF_PROGRAM_CFF ||
        mapping->program.kind == QW_PDF_PROGRAM_TYPE1) {
        uint32_t gid = 0u;
        if (record->glyph_name_present &&
            qw_pdf_program_gid_by_name(&mapping->program,
                                       record->glyph_name, &gid)) {
            return gid;
        }
    }
    return QW_PDF_LAYOUT_NO_GID;
}

static uint32_t mapping_type0_gid(QwPdfFontMapping *mapping, uint32_t cid) {
    uint32_t gid = 0u;

    if (mapping->cid_kind == 0) {
        if (cid == 0u) {
            return QW_PDF_LAYOUT_NO_GID;
        }
        if (qw_pdf_program_gid_for_cid(&mapping->program, cid, &gid)) {
            return gid;
        }
        return QW_PDF_LAYOUT_NO_GID;
    }
    if (mapping->cid_kind != 2 || cid == 0u) {
        return QW_PDF_LAYOUT_NO_GID;
    }
    if (mapping->cid_to_gid_mode == 2) {
        return QW_PDF_LAYOUT_NO_GID;
    }
    if (mapping->cid_to_gid_mode == 1) {
        size_t index;
        if (cid > 0xFFFFu) {
            mapping_warn(mapping, QW_MAP_WARN_CID_RANGE,
                         QW_PDF_MAPPING_WARN_CID_TO_GID_RANGE,
                         "CID exceeds 16 bits for CIDToGIDMap");
            return QW_PDF_LAYOUT_NO_GID;
        }
        index = (size_t)cid * 2u;
        if (index + 2u > mapping->cid_to_gid_size) {
            mapping_warn(mapping, QW_MAP_WARN_CID_RANGE,
                         QW_PDF_MAPPING_WARN_CID_TO_GID_RANGE,
                         "CIDToGIDMap stream does not cover the CID");
            return QW_PDF_LAYOUT_NO_GID;
        }
        gid = ((uint32_t)mapping->cid_to_gid_data[index] << 8) |
              (uint32_t)mapping->cid_to_gid_data[index + 1u];
        return gid != 0u ? gid : QW_PDF_LAYOUT_NO_GID;
    }
    if (cid > 0xFFFFu) {
        return QW_PDF_LAYOUT_NO_GID;
    }
    return cid;
}

static void mapping_error_location(QwError *error, uint64_t token_offset,
                                   size_t decoded_offset) {
    char location[64];

    if (error == NULL) {
        return;
    }
    if (token_offset <= (uint64_t)UINT64_MAX - decoded_offset) {
        (void)snprintf(location, sizeof(location), "content@%llu",
                       (unsigned long long)(token_offset + decoded_offset));
    } else {
        (void)snprintf(location, sizeof(location), "content@?");
    }
    qw_error_set_location(error, location);
}

static int mapping_decode_core(QwPdfFontMapping *mapping,
                               const uint8_t *bytes, size_t size,
                               const QwPdfStringSource *source,
                               uint64_t token_offset, QwArena *arena,
                               QwPdfDecodedString *out, QwError *error) {
    size_t count = 0u;
    size_t offset = 0u;
    size_t index;
    QwPdfMappedCode *codes = NULL;

    memset(out, 0, sizeof(*out));
    out->token_offset = token_offset;
    out->end_offset = token_offset;
    if (mapping == NULL || arena == NULL || (bytes == NULL && size > 0u)) {
        return mapping_fail(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                            QW_PDF_MAPPING_ERROR_RANGE,
                            "invalid decode arguments", NULL);
    }
    if (source != NULL && source->count != size) {
        return mapping_fail(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                            QW_PDF_MAPPING_ERROR_RANGE,
                            "string source and decoded bytes disagree", NULL);
    }
    if (size == 0u) {
        return QW_STATUS_OK;
    }
    if (!mapping->is_type0) {
        count = size;
    } else {
        while (offset < size) {
            uint32_t code = 0u;
            uint8_t code_length = 0u;
            int status = qw_pdf_cmap_next_code(
                mapping->encoding_cmap, bytes, size, offset, &code,
                &code_length, error);
            if (status != QW_STATUS_OK) {
                mapping_error_location(error, token_offset, offset);
                return status;
            }
            offset += code_length;
            count++;
        }
    }
    codes = (QwPdfMappedCode *)qw_arena_alloc(
        arena, count * sizeof(QwPdfMappedCode), sizeof(void *));
    if (codes == NULL) {
        return mapping_fail(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                            QW_PDF_MAPPING_ERROR_OUT_OF_MEMORY,
                            "cannot allocate mapped code records", NULL);
    }
    memset(codes, 0, count * sizeof(QwPdfMappedCode));
    offset = 0u;
    index = 0u;
    while (offset < size && index < count) {
        QwPdfMappedCode *record = &codes[index];
        uint32_t code = 0u;
        size_t code_length;
        size_t last;
        uint64_t raw_start;
        uint64_t raw_end;

        if (!mapping->is_type0) {
            code_length = 1u;
            code = bytes[offset];
        } else {
            uint8_t length = 0u;
            int status = qw_pdf_cmap_next_code(
                mapping->encoding_cmap, bytes, size, offset, &code, &length,
                error);
            if (status != QW_STATUS_OK) {
                mapping_error_location(error, token_offset, offset);
                return status;
            }
            code_length = length;
            /* CMap code lengths are bounded by at most four bytes. Reject a
             * malformed/desynchronised decoder result before using it as a
             * source/output span or writing record->code_bytes[0..3]. */
            if (code_length == 0u ||
                code_length > sizeof(record->code_bytes)) {
                mapping_error_location(error, token_offset, offset);
                return mapping_fail(error, QW_STATUS_ERR_FORMAT,
                                    QW_PDF_MAPPING_ERROR_CMAP_FORMAT,
                                    "decoded CMap code length is outside 1..4",
                                    NULL);
            }
        }
        last = offset + code_length - 1u;
        if (source != NULL) {
            raw_start = token_offset + source->raw_offsets[offset];
            raw_end = token_offset + source->raw_offsets[last] +
                      source->raw_spans[last];
        } else {
            raw_start = token_offset + offset;
            raw_end = token_offset + offset + code_length;
        }
        record->code = code;
        record->byte_length = (uint8_t)code_length;
        {
            size_t byte_index;
            for (byte_index = 0u; byte_index < code_length; byte_index++) {
                record->code_bytes[byte_index] = bytes[offset + byte_index];
            }
        }
        record->source_offset = raw_start;
        record->source_span = (uint32_t)(raw_end - raw_start);
        record->mapping_source = QW_PDF_LAYOUT_MAP_NONE;
        record->confidence = QW_PDF_LAYOUT_CONFIDENCE_UNKNOWN;

        if (mapping->is_type0) {
            uint32_t cid = 0u;
            if (qw_pdf_cmap_lookup_cid(mapping->encoding_cmap,
                                       (uint8_t)code_length, code, &cid)) {
                record->cid = cid;
            } else {
                record->cid = 0u;
                mapping_warn(mapping, QW_MAP_WARN_UNMAPPED_CID,
                             QW_PDF_MAPPING_WARN_UNMAPPED_CID,
                             "code has no CID mapping; CID 0 (.notdef) is "
                             "recorded");
            }
        } else {
            record->cid = QW_PDF_LAYOUT_NO_CID;
        }
        if (mapping->tounicode != NULL) {
            uint32_t scalars[QW_PDF_T04_CMAP_MAX_UNICODE_PER_CODE];
            uint32_t scalar_count = 0u;
            QwError lookup_error;
            int found;
            qw_error_clear(&lookup_error);
            found = qw_pdf_cmap_lookup_unicode(
                mapping->tounicode, (uint8_t)code_length, code, scalars,
                QW_PDF_T04_CMAP_MAX_UNICODE_PER_CODE, &scalar_count,
                &lookup_error);
            if (found < 0) {
                if (error != NULL) {
                    *error = lookup_error;
                }
                mapping_error_location(error, token_offset, offset);
                return found;
            }
            if (found > 0) {
                mapping_store_scalars(record, scalars, scalar_count);
                record->mapping_source = QW_PDF_LAYOUT_MAP_TO_UNICODE;
                record->confidence = QW_PDF_LAYOUT_CONFIDENCE_EXACT;
            }
        }
        if (!mapping->is_type0 && record->unicode_count == 0u) {
            mapping_resolve_simple_unicode(mapping, code, record);
        }
        if (!mapping->is_type0) {
            mapping_simple_glyph_name(mapping, code, record);
        }
        if (mapping->is_type0) {
            record->gid = mapping_type0_gid(mapping, record->cid);
        } else {
            record->gid = mapping_simple_gid(mapping, record);
        }
        if (record->gid == 0u) {
            record->gid = QW_PDF_LAYOUT_NO_GID;
        }
        record->flags = 0u;
        if (record->unicode_count == 0u) {
            record->mapping_source = QW_PDF_LAYOUT_MAP_NONE;
            record->confidence = QW_PDF_LAYOUT_CONFIDENCE_UNKNOWN;
            record->flags |= QW_PDF_LAYOUT_SOURCE_FLAG_UNMAPPED;
        }
        offset += code_length;
        index++;
    }
    out->codes = codes;
    out->count = count;
    if (count > 0u) {
        out->end_offset = codes[count - 1u].source_offset +
                          codes[count - 1u].source_span;
    }
    return QW_STATUS_OK;
}

int qw_pdf_font_mapping_decode_token(QwPdfFontMapping *mapping,
                                     const uint8_t *raw_token,
                                     size_t raw_size, uint64_t token_offset,
                                     QwArena *arena, QwPdfDecodedString *out,
                                     QwError *error) {
    QwPdfStringSource source;
    int status;

    if (out == NULL) {
        return mapping_fail(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                            QW_PDF_MAPPING_ERROR_RANGE,
                            "missing decode output", NULL);
    }
    memset(out, 0, sizeof(*out));
    if (mapping == NULL || arena == NULL || raw_token == NULL ||
        raw_size == 0u) {
        return mapping_fail(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                            QW_PDF_MAPPING_ERROR_RANGE,
                            "invalid token decode arguments", NULL);
    }
    memset(&source, 0, sizeof(source));
    status = qw_pdf_source_string_decode(arena, raw_token, raw_size, &source,
                                         error);
    if (status != QW_STATUS_OK) {
        return status;
    }
    return mapping_decode_core(mapping, source.bytes, source.count, &source,
                               token_offset, arena, out, error);
}

int qw_pdf_font_mapping_decode_bytes(QwPdfFontMapping *mapping,
                                     const uint8_t *bytes, size_t size,
                                     uint64_t content_offset, QwArena *arena,
                                     QwPdfDecodedString *out, QwError *error) {
    if (out == NULL) {
        return mapping_fail(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                            QW_PDF_MAPPING_ERROR_RANGE,
                            "missing decode output", NULL);
    }
    memset(out, 0, sizeof(*out));
    if (mapping == NULL || arena == NULL || (bytes == NULL && size > 0u)) {
        return mapping_fail(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                            QW_PDF_MAPPING_ERROR_RANGE,
                            "invalid byte decode arguments", NULL);
    }
    return mapping_decode_core(mapping, bytes, size, NULL, content_offset,
                               arena, out, error);
}

/* ------------------------------------------------------- K1 adapters ----- */

void qw_pdf_mapped_code_fill_source_desc(const QwPdfMappedCode *code,
                                         uint32_t scope, uint32_t font,
                                         uint32_t glyph_first,
                                         uint32_t glyph_count,
                                         QwPdfLayoutSourceDesc *desc) {
    if (code == NULL || desc == NULL) {
        return;
    }
    memset(desc, 0, sizeof(*desc));
    desc->offset = code->source_offset;
    desc->scope = scope;
    desc->font = font;
    desc->cid = code->cid;
    desc->flags = code->flags;
    desc->span = code->source_span;
    desc->byte_length = code->byte_length;
    memcpy(desc->code_bytes, code->code_bytes, sizeof(desc->code_bytes));
    desc->mapping_source = code->mapping_source;
    desc->confidence = code->confidence;
    desc->unicode = code->unicode_count > 0u ? code->unicode : NULL;
    desc->unicode_count = code->unicode_count;
    desc->cluster = QW_PDF_LAYOUT_NO_CLUSTER;
    desc->glyph_first = glyph_first;
    desc->glyph_count = glyph_count;
}

void qw_pdf_mapped_code_fill_glyph_desc(const QwPdfMappedCode *code,
                                        uint32_t font,
                                        QwPdfLayoutGlyphDesc *desc) {
    if (code == NULL || desc == NULL) {
        return;
    }
    desc->font = font;
    desc->cid = code->cid;
    desc->gid = code->gid;
    desc->mapping_source = code->mapping_source;
    desc->confidence = code->confidence;
    desc->unicode = code->unicode_count > 0u ? code->unicode : NULL;
    desc->unicode_count = code->unicode_count;
    desc->flags = 0u;
    if (code->unicode_count == 0u) {
        desc->flags |= QW_PDF_LAYOUT_GLYPH_FLAG_UNMAPPED;
    }
}
