/*
 * T04 public query helpers behind qw_pdf_font_code_unicode and
 * qw_pdf_font_code_glyph_name (K2: legacy font query helpers keep working for
 * the current SDK view).  They use the mapping engine; the Unicode helper
 * keeps the historical "fall back to the raw code" behaviour because its
 * public contract is a query, not the K1 mapping (the layout engine never
 * performs that fallback).
 */

#include "pdf_font_mapping.h"

#include <string.h>

#include "pdf_mapping_tables.h"
#include "quirewise/pdf/internal/pdf_internal.h"

static const char *mapping_subtype(QwPdfDocument *document, QwPdfObj *font) {
    return qw_pdf_obj_name(document,
                           qw_pdf_dict_get(document, font, "Subtype"));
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

/* --------------------------------------------------- public query helpers -- */

static void query_free_arena(QwArena **arena) {
    if (arena != NULL && *arena != NULL) {
        qw_arena_destroy(*arena);
        *arena = NULL;
    }
}

static int query_type0_unicode(QwPdfDocument *document, QwPdfObj *font,
                               uint32_t code, uint32_t *out_codepoint,
                               QwArena *arena) {
    QwPdfObj *to_unicode = qw_pdf_dict_get(document, font, "ToUnicode");
    QwBuffer decoded;
    QwError error;
    QwPdfCMap *cmap = NULL;
    QwPdfCMapParseOptions parse_options;
    int status;
    int result = 0;

    if (to_unicode == NULL || to_unicode->kind != QW_PDF_STREAM) {
        return 0;
    }
    qw_error_clear(&error);
    qw_buffer_init(&decoded);
    status = qw_pdf_stream_decode(document, to_unicode, &decoded, &error);
    if (status != QW_STATUS_OK) {
        qw_buffer_free(&decoded);
        return 0;
    }
    memset(&parse_options, 0, sizeof(parse_options));
    parse_options.root_identity = to_unicode;
    status = qw_pdf_t04_cmap_parse(arena, decoded.data, decoded.size,
                               &parse_options, &cmap, NULL);
    qw_buffer_free(&decoded);
    if (status != QW_STATUS_OK || cmap == NULL) {
        return 0;
    }
    {
        uint8_t lengths[5];
        size_t length_count = 0u;
        size_t index;
        size_t space_count = qw_pdf_cmap_codespace_count(cmap);
        for (index = 0u; index < space_count; index++) {
            const QwPdfCMapCodeSpace *space = qw_pdf_cmap_codespace(cmap,
                                                                    index);
            uint8_t length;
            size_t seen;
            int duplicate = 0;
            if (space == NULL) {
                continue;
            }
            length = space->length;
            for (seen = 0u; seen < length_count; seen++) {
                if (lengths[seen] == length) {
                    duplicate = 1;
                    break;
                }
            }
            if (!duplicate && length_count < 4u) {
                lengths[length_count++] = length;
            }
        }
        if (length_count == 0u) {
            lengths[length_count++] = 2u;
            lengths[length_count++] = 1u;
            lengths[length_count++] = 3u;
            lengths[length_count++] = 4u;
        }
        for (index = 0u; index < length_count; index++) {
            uint8_t length = lengths[index];
            uint32_t scalars[QW_PDF_T04_CMAP_MAX_UNICODE_PER_CODE];
            uint32_t scalar_count = 0u;
            QwError lookup_error;
            int found;
            if (length < 4u && (code >> (8u * length)) != 0u) {
                continue;
            }
            qw_error_clear(&lookup_error);
            found = qw_pdf_cmap_lookup_unicode(cmap, length, code, scalars,
                                               QW_PDF_T04_CMAP_MAX_UNICODE_PER_CODE,
                                               &scalar_count, &lookup_error);
            if (found > 0 && scalar_count > 0u) {
                *out_codepoint = scalars[0];
                result = 1;
                break;
            }
        }
    }
    return result;
}

int qw_pdf_mapping_query_unicode(QwPdfDocument *document, QwPdfObj *font,
                                 uint32_t code, uint32_t *out_codepoint) {
    QwPdfObj *resolved;
    const char *subtype;
    QwArena *arena;

    if (document == NULL || font == NULL || out_codepoint == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    *out_codepoint = code;
    resolved = qw_pdf_resolve(document, font);
    if (resolved == NULL || resolved->kind != QW_PDF_DICT) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    subtype = mapping_subtype(document, resolved);
    arena = qw_arena_create(16384u);
    if (arena == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    if (subtype != NULL && strcmp(subtype, "Type0") == 0) {
        uint32_t mapped = code;
        if (query_type0_unicode(document, resolved, code, &mapped, arena)) {
            *out_codepoint = mapped;
        }
        query_free_arena(&arena);
        return QW_STATUS_OK;
    }
    if (code <= 255u) {
        QwPdfMappingOptions options;
        QwPdfFontMapping *mapping = NULL;
        memset(&options, 0, sizeof(options));
        options.struct_size = sizeof(options);
        options.flags = QW_PDF_MAPPING_OPTION_SKIP_FONT_PROGRAM |
                        QW_PDF_MAPPING_OPTION_TOLERATE_BAD_TOUNICODE;
        if (qw_pdf_font_mapping_create(document, NULL, resolved, arena,
                                       &options, NULL, &mapping,
                                       NULL) == QW_STATUS_OK &&
            mapping != NULL) {
            QwPdfDecodedString decoded;
            uint8_t byte = (uint8_t)code;
            if (qw_pdf_font_mapping_decode_bytes(mapping, &byte, 1u, 0u, arena,
                                                 &decoded,
                                                 NULL) == QW_STATUS_OK &&
                decoded.count == 1u &&
                decoded.codes[0].unicode_count > 0u) {
                *out_codepoint = decoded.codes[0].unicode[0];
            }
        }
    }
    query_free_arena(&arena);
    return QW_STATUS_OK;
}

static int query_copy_name(const char *name, size_t length, char *out,
                           size_t capacity) {
    if (name == NULL) {
        return 0;
    }
    if (length >= capacity) {
        length = capacity - 1u;
    }
    memcpy(out, name, length);
    out[length] = '\0';
    return 1;
}

int qw_pdf_mapping_query_glyph_name(QwPdfDocument *document, QwPdfObj *font,
                                    uint32_t code, char *out,
                                    size_t capacity) {
    QwPdfObj *resolved;
    const char *subtype;
    QwPdfObj *encoding;
    const char *base_name = NULL;
    QwPdfBaseEncoding base;
    uint32_t unicode = 0u;
    const char *glyph_name = NULL;

    if (document == NULL || font == NULL || out == NULL || capacity < 2u) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    resolved = qw_pdf_resolve(document, font);
    if (resolved == NULL || resolved->kind != QW_PDF_DICT) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    subtype = mapping_subtype(document, resolved);
    if (subtype != NULL && strcmp(subtype, "Type0") == 0) {
        if (qw_pdf_mapping_query_unicode(document, resolved, code,
                                         &unicode) == QW_STATUS_OK &&
            qw_pdf_unicode_to_glyph_name(unicode, out, capacity)) {
            return QW_STATUS_OK;
        }
        return QW_STATUS_ERR_UNSUPPORTED;
    }
    encoding = qw_pdf_dict_get(document, resolved, "Encoding");
    if (encoding != NULL && encoding->kind == QW_PDF_DICT) {
        QwPdfObj *differences = qw_pdf_dict_get(document, encoding,
                                                "Differences");
        QwPdfObj *base_object = qw_pdf_dict_get(document, encoding,
                                                "BaseEncoding");
        if (base_object != NULL) {
            base_name = qw_pdf_obj_name(document, base_object);
        }
        if (differences != NULL && differences->kind == QW_PDF_ARRAY) {
            long long current = 0;
            size_t index;
            for (index = 0u; index < differences->value.array.count; index++) {
                QwPdfObj *item = qw_pdf_array_get(document, differences,
                                                  index);
                size_t length = 0u;
                const char *name;
                if (item == NULL) {
                    continue;
                }
                if (item->kind == QW_PDF_INT) {
                    current = item->value.integer;
                    continue;
                }
                name = mapping_item_name(item, &length);
                if (current == (long long)code && name != NULL &&
                    query_copy_name(name, length, out, capacity)) {
                    return QW_STATUS_OK;
                }
                current++;
            }
        }
    } else if (encoding != NULL && encoding->kind == QW_PDF_NAME) {
        base_name = encoding->value.name;
    }
    base = qw_pdf_base_encoding_from_name(base_name);
    if (base == QW_PDF_BASE_NONE && base_name == NULL) {
        base = QW_PDF_BASE_STANDARD;
    }
    if (base != QW_PDF_BASE_NONE &&
        qw_pdf_base_lookup(base, code, &unicode, &glyph_name) &&
        glyph_name != NULL &&
        query_copy_name(glyph_name, strlen(glyph_name), out, capacity)) {
        return QW_STATUS_OK;
    }
    if (qw_pdf_mapping_query_unicode(document, resolved, code, &unicode) ==
            QW_STATUS_OK &&
        qw_pdf_unicode_to_glyph_name(unicode, out, capacity)) {
        return QW_STATUS_OK;
    }
    return QW_STATUS_ERR_UNSUPPORTED;
}
