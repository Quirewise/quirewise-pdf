#ifndef QUIREWISE_PDF_FONT_MAPPING_INTERNAL_H
#define QUIREWISE_PDF_FONT_MAPPING_INTERNAL_H

/* Private T04 mapping handle internals (not installed). */

#include <stddef.h>
#include <stdint.h>

#include "quirewise/core/base.h"
#include "quirewise/core/report.h"
#include "quirewise/pdf/pdf_model.h"
#include "pdf_cmap.h"
#include "pdf_font_mapping.h"
#include "pdf_font_program.h"
#include "pdf_mapping_tables.h"

/* One-shot warning bits tracked on the mapping handle so a per-code loop does
 * not flood the report with the same diagnostic. */
#define QW_MAP_WARN_UNMAPPED_CID (1u << 0)
#define QW_MAP_WARN_CID_RANGE (1u << 1)
#define QW_MAP_WARN_PROGRAM (1u << 2)
#define QW_MAP_WARN_SYMBOL (1u << 3)
#define QW_MAP_WARN_BASE_ENCODING (1u << 4)
#define QW_MAP_WARN_TOUNICODE (1u << 5)

struct QwPdfFontMapping {
    QwPdfDocument *document;
    QwArena *arena;
    QwReport *report;
    QwPdfObj *font_dict;
    QwPdfObj *resources;
    char *resource_name;
    char *base_name;

    QwPdfLayoutFontKind kind;
    QwPdfLayoutFontEmbedding embedding;
    QwPdfLayoutFontSource source;
    uint32_t flags;
    uint16_t units_per_em;
    QwPdfLayoutWritingMode writing_mode;
    int is_type0;
    int has_cid;

    /* simple fonts */
    QwPdfBaseEncoding base;
    int base_defaulted;
    int base_from_builtin_font_cmap;
    QwPdfLayoutConfidence base_confidence;
    char *differences[256];

    /* CMaps */
    QwPdfCMap *tounicode;
    QwPdfCMap *encoding_cmap;

    /* Type0 descendant */
    int cid_kind;          /* 0 CIDFontType0, 2 CIDFontType2, -1 none */
    int cid_to_gid_mode;   /* 0 identity, 1 stream, 2 broken */
    const uint8_t *cid_to_gid_data;
    size_t cid_to_gid_size;

    /* embedded program */
    QwPdfProgram program;
    uint32_t warning_flags;
};

#endif /* QUIREWISE_PDF_FONT_MAPPING_INTERNAL_H */
