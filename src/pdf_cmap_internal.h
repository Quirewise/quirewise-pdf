#ifndef QUIREWISE_PDF_CMAP_INTERNAL_H
#define QUIREWISE_PDF_CMAP_INTERNAL_H

/* Shared CMap representation between pdf_cmap_parse.c and pdf_cmap.c. */

#include <stddef.h>
#include <stdint.h>

#include "quirewise/core/base.h"
#include "quirewise/types/status.h"
#include "pdf_cmap.h"

typedef struct QwPdfCMapUnicode {
    uint8_t count;
    uint32_t scalars[QW_PDF_T04_CMAP_MAX_UNICODE_PER_CODE];
} QwPdfCMapUnicode;

typedef struct QwPdfCMapEntry {
    uint32_t code;
    uint8_t code_length;
    QwPdfCMapUnicode unicode;
} QwPdfCMapEntry;

typedef struct QwPdfCMapRange {
    uint32_t low;
    uint32_t high;
    uint8_t code_length;
    uint8_t unit_count;
    uint16_t units[QW_PDF_T04_CMAP_MAX_UNICODE_PER_CODE];
} QwPdfCMapRange;

typedef struct QwPdfCMapCidEntry {
    uint32_t code;
    uint32_t cid;
    uint8_t code_length;
} QwPdfCMapCidEntry;

typedef struct QwPdfCMapCidRange {
    uint32_t low;
    uint32_t high;
    uint32_t cid;
    uint8_t code_length;
} QwPdfCMapCidRange;

typedef struct QwPdfCMapLayer {
    QwPdfCMapEntry *entries;
    size_t entry_count;
    size_t entry_capacity;
    QwPdfCMapRange *ranges;
    size_t range_count;
    size_t range_capacity;
    QwPdfCMapCidEntry *cid_entries;
    size_t cid_entry_count;
    size_t cid_entry_capacity;
    QwPdfCMapCidRange *cid_ranges;
    size_t cid_range_count;
    size_t cid_range_capacity;
    QwPdfCMapCodeSpace codespaces[QW_PDF_T04_CMAP_MAX_CODESPACES];
    size_t codespace_count;
    size_t mapping_count;
    int identity;
    int wmode; /* -1 unspecified, 0 horizontal, 1 vertical */
    int has_wmode;
} QwPdfCMapLayer;

struct QwPdfCMap {
    QwPdfCMapLayer *layers; /* root first, then usecmap bases */
    size_t layer_count;
};

/* Decodes UTF-16 code units into scalars, combining surrogate pairs and
 * rejecting lone surrogates, empty sequences and more than
 * QW_PDF_T04_CMAP_MAX_UNICODE_PER_CODE scalars.  Returns 1 on success. */
int qw_pdf_cmap_units_to_scalars(const uint16_t *units, size_t unit_count,
                                 uint32_t *scalars, uint32_t *scalar_count);

#endif /* QUIREWISE_PDF_CMAP_INTERNAL_H */
