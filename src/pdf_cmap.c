/*
 * T04 CMap runtime: codespace code boundaries, CID and ToUnicode lookups,
 * builtin Identity-H/V creation and stream facts.  The parser lives in
 * pdf_cmap_parse.c; the contract is documented in pdf_cmap.h.
 */

#include "pdf_cmap.h"

#include <string.h>

#include "pdf_cmap_internal.h"
#include "quirewise/pdf/internal/pdf_internal.h"

static int cmap_fail(QwError *error, QwStatus status, const char *code,
                     const char *message, const char *location) {
    if (error != NULL) {
        qw_error_set(error, status, code, message);
        if (location != NULL) {
            qw_error_set_location(error, location);
        }
    }
    return (int)status;
}

int qw_pdf_cmap_units_to_scalars(const uint16_t *units, size_t unit_count,
                                 uint32_t *scalars, uint32_t *scalar_count) {
    size_t index = 0u;
    uint32_t count = 0u;

    if (units == NULL || scalars == NULL || scalar_count == NULL ||
        unit_count == 0u) {
        return 0;
    }
    while (index < unit_count) {
        uint32_t unit = units[index++];
        if (unit >= 0xD800u && unit <= 0xDBFFu) {
            uint32_t low;
            if (index >= unit_count) {
                return 0;
            }
            low = units[index];
            if (low < 0xDC00u || low > 0xDFFFu) {
                return 0;
            }
            index++;
            unit = 0x10000u + ((unit - 0xD800u) << 10) + (low - 0xDC00u);
        } else if (unit >= 0xDC00u && unit <= 0xDFFFu) {
            return 0;
        }
        if (count >= QW_PDF_T04_CMAP_MAX_UNICODE_PER_CODE) {
            return 0;
        }
        scalars[count++] = unit;
    }
    *scalar_count = count;
    return 1;
}

int qw_pdf_cmap_create_identity(QwArena *arena, int vertical, QwPdfCMap **out,
                                QwError *error) {
    QwPdfCMap *cmap;
    QwPdfCMapLayer *layer;

    if (arena == NULL || out == NULL) {
        return cmap_fail(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                         QW_PDF_MAPPING_ERROR_RANGE,
                         "invalid identity CMap arguments", NULL);
    }
    *out = NULL;
    cmap = (QwPdfCMap *)qw_arena_zalloc(arena, sizeof(*cmap), sizeof(void *));
    if (cmap == NULL) {
        return cmap_fail(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                         QW_PDF_MAPPING_ERROR_LIMIT,
                         "cannot allocate identity CMap", NULL);
    }
    layer = (QwPdfCMapLayer *)qw_arena_zalloc(arena, sizeof(*layer),
                                              sizeof(void *));
    if (layer == NULL) {
        return cmap_fail(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                         QW_PDF_MAPPING_ERROR_LIMIT,
                         "cannot allocate identity CMap layer", NULL);
    }
    layer->identity = 1;
    layer->codespaces[0].length = 2u;
    layer->codespaces[0].low[0] = 0u;
    layer->codespaces[0].low[1] = 0u;
    layer->codespaces[0].high[0] = 0xFFu;
    layer->codespaces[0].high[1] = 0xFFu;
    layer->codespace_count = 1u;
    layer->has_wmode = 1;
    layer->wmode = vertical ? 1 : 0;
    cmap->layers = layer;
    cmap->layer_count = 1u;
    *out = cmap;
    return QW_STATUS_OK;
}

int qw_pdf_cmap_wmode(const QwPdfCMap *cmap) {
    size_t index;

    if (cmap == NULL) {
        return -1;
    }
    for (index = 0u; index < cmap->layer_count; index++) {
        if (cmap->layers[index].has_wmode) {
            return cmap->layers[index].wmode;
        }
    }
    return -1;
}

size_t qw_pdf_cmap_codespace_count(const QwPdfCMap *cmap) {
    size_t index;
    size_t count = 0u;

    if (cmap == NULL) {
        return 0u;
    }
    for (index = 0u; index < cmap->layer_count; index++) {
        count += cmap->layers[index].codespace_count;
    }
    return count;
}

const QwPdfCMapCodeSpace *qw_pdf_cmap_codespace(const QwPdfCMap *cmap,
                                                size_t index) {
    size_t layer_index;

    if (cmap == NULL) {
        return NULL;
    }
    for (layer_index = 0u; layer_index < cmap->layer_count; layer_index++) {
        const QwPdfCMapLayer *layer = &cmap->layers[layer_index];
        if (index < layer->codespace_count) {
            return &layer->codespaces[index];
        }
        index -= layer->codespace_count;
    }
    return NULL;
}

/* ------------------------------------------------------------- decode ---- */

static int cmap_range_matches(const QwPdfCMapCodeSpace *space,
                              const uint8_t *bytes, size_t length) {
    size_t index;

    if (space->length != length) {
        return 0;
    }
    for (index = 0u; index < length; index++) {
        if (bytes[index] < space->low[index] ||
            bytes[index] > space->high[index]) {
            return 0;
        }
    }
    return 1;
}

static int cmap_prefix_matches(const QwPdfCMapCodeSpace *space,
                               const uint8_t *bytes, size_t available) {
    size_t index;

    if (space->length <= available || available == 0u) {
        return 0;
    }
    for (index = 0u; index < available; index++) {
        if (bytes[index] < space->low[index] ||
            bytes[index] > space->high[index]) {
            return 0;
        }
    }
    return 1;
}

int qw_pdf_cmap_next_code(const QwPdfCMap *cmap, const uint8_t *data,
                          size_t size, size_t offset, uint32_t *out_code,
                          uint8_t *out_length, QwError *error) {
    size_t length;
    size_t layer_index;

    if (cmap == NULL || out_code == NULL || out_length == NULL ||
        (data == NULL && size > 0u) || offset >= size) {
        return cmap_fail(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                         QW_PDF_MAPPING_ERROR_RANGE,
                         "invalid next-code arguments", NULL);
    }
    for (length = 1u; length <= QW_PDF_T04_CMAP_MAX_CODE_BYTES; length++) {
        for (layer_index = 0u; layer_index < cmap->layer_count;
             layer_index++) {
            const QwPdfCMapLayer *layer = &cmap->layers[layer_index];
            size_t space_index;
            for (space_index = 0u; space_index < layer->codespace_count;
                 space_index++) {
                const QwPdfCMapCodeSpace *space =
                    &layer->codespaces[space_index];
                if (space->length != length || offset + length > size) {
                    continue;
                }
                if (cmap_range_matches(space, data + offset, length)) {
                    uint32_t code = 0u;
                    size_t index;
                    for (index = 0u; index < length; index++) {
                        code = (code << 8) | (uint32_t)data[offset + index];
                    }
                    *out_code = code;
                    *out_length = (uint8_t)length;
                    return QW_STATUS_OK;
                }
            }
        }
    }
    for (layer_index = 0u; layer_index < cmap->layer_count; layer_index++) {
        const QwPdfCMapLayer *layer = &cmap->layers[layer_index];
        size_t space_index;
        for (space_index = 0u; space_index < layer->codespace_count;
             space_index++) {
            const QwPdfCMapCodeSpace *space = &layer->codespaces[space_index];
            if (cmap_prefix_matches(space, data + offset, size - offset)) {
                return cmap_fail(error, QW_STATUS_ERR_FORMAT,
                                 QW_PDF_MAPPING_ERROR_TRUNCATED,
                                 "input ends inside a CMap code", NULL);
            }
        }
    }
    return cmap_fail(error, QW_STATUS_ERR_FORMAT,
                     QW_PDF_MAPPING_ERROR_CODESPACE,
                     "byte sequence starts no CMap codespace range", NULL);
}

int qw_pdf_cmap_lookup_cid(const QwPdfCMap *cmap, uint8_t code_length,
                           uint32_t code, uint32_t *out_cid) {
    size_t layer_index;

    if (cmap == NULL || out_cid == NULL || code_length < 1u ||
        code_length > 4u) {
        return 0;
    }
    for (layer_index = 0u; layer_index < cmap->layer_count; layer_index++) {
        const QwPdfCMapLayer *layer = &cmap->layers[layer_index];
        size_t index;
        for (index = layer->cid_entry_count; index > 0u; index--) {
            const QwPdfCMapCidEntry *entry = &layer->cid_entries[index - 1u];
            if (entry->code_length == code_length && entry->code == code) {
                *out_cid = entry->cid;
                return 1;
            }
        }
        for (index = layer->cid_range_count; index > 0u; index--) {
            const QwPdfCMapCidRange *range = &layer->cid_ranges[index - 1u];
            if (range->code_length == code_length && code >= range->low &&
                code <= range->high) {
                *out_cid = range->cid + (code - range->low);
                return 1;
            }
        }
        if (layer->identity && code_length == 2u) {
            *out_cid = code;
            return 1;
        }
    }
    return 0;
}

static int cmap_copy_unicode(const QwPdfCMapUnicode *unicode,
                             uint32_t *out_scalars, uint32_t max_scalars,
                             uint32_t *out_count) {
    if (unicode->count == 0u || unicode->count > max_scalars) {
        return 0;
    }
    memcpy(out_scalars, unicode->scalars,
           unicode->count * sizeof(uint32_t));
    *out_count = unicode->count;
    return 1;
}

static int cmap_range_unicode(const QwPdfCMapRange *range, uint32_t code,
                              uint32_t *out_scalars, uint32_t max_scalars,
                              uint32_t *out_count, QwError *error) {
    uint16_t units[QW_PDF_T04_CMAP_MAX_UNICODE_PER_CODE];
    uint32_t scalars[QW_PDF_T04_CMAP_MAX_UNICODE_PER_CODE];
    uint32_t scalar_count = 0u;
    uint32_t delta = code - range->low;

    memcpy(units, range->units, range->unit_count * sizeof(uint16_t));
    if (delta > 0u) {
        uint64_t carry = (uint64_t)delta;
        size_t position = range->unit_count;
        while (carry > 0u && position > 0u) {
            uint64_t value;
            position--;
            value = (uint64_t)units[position] + carry;
            units[position] = (uint16_t)(value & 0xFFFFu);
            carry = value >> 16;
        }
        if (carry != 0u) {
            return cmap_fail(error, QW_STATUS_ERR_FORMAT,
                             QW_PDF_MAPPING_ERROR_INVALID_UNICODE,
                             "bfrange increment overflows the destination",
                             NULL);
        }
    }
    if (!qw_pdf_cmap_units_to_scalars(units, range->unit_count, scalars,
                                      &scalar_count)) {
        return cmap_fail(error, QW_STATUS_ERR_FORMAT,
                         QW_PDF_MAPPING_ERROR_INVALID_UNICODE,
                         "bfrange destination is not valid UTF-16BE", NULL);
    }
    if (scalar_count > max_scalars) {
        return cmap_fail(error, QW_STATUS_ERR_FORMAT,
                         QW_PDF_MAPPING_ERROR_INVALID_UNICODE,
                         "destination has too many Unicode scalars", NULL);
    }
    memcpy(out_scalars, scalars, scalar_count * sizeof(uint32_t));
    *out_count = scalar_count;
    return 1;
}

int qw_pdf_cmap_lookup_unicode(const QwPdfCMap *cmap, uint8_t code_length,
                               uint32_t code, uint32_t *out_scalars,
                               uint32_t max_scalars, uint32_t *out_count,
                               QwError *error) {
    size_t layer_index;

    if (out_count != NULL) {
        *out_count = 0u;
    }
    if (cmap == NULL || out_scalars == NULL || out_count == NULL ||
        code_length < 1u || code_length > 4u || max_scalars == 0u) {
        return cmap_fail(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                         QW_PDF_MAPPING_ERROR_RANGE,
                         "invalid Unicode lookup arguments", NULL);
    }
    for (layer_index = 0u; layer_index < cmap->layer_count; layer_index++) {
        const QwPdfCMapLayer *layer = &cmap->layers[layer_index];
        size_t index;
        for (index = layer->entry_count; index > 0u; index--) {
            const QwPdfCMapEntry *entry = &layer->entries[index - 1u];
            if (entry->code_length == code_length && entry->code == code) {
                return cmap_copy_unicode(&entry->unicode, out_scalars,
                                         max_scalars, out_count);
            }
        }
        for (index = layer->range_count; index > 0u; index--) {
            const QwPdfCMapRange *range = &layer->ranges[index - 1u];
            if (range->code_length == code_length && code >= range->low &&
                code <= range->high) {
                return cmap_range_unicode(range, code, out_scalars,
                                          max_scalars, out_count, error);
            }
        }
    }
    return 0;
}
