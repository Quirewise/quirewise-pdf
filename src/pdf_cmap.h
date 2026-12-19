#ifndef QUIREWISE_PDF_CMAP_H
#define QUIREWISE_PDF_CMAP_H

/*
 * Private T04 CMap decoder (not installed).
 *
 * This is the source-mapping engine used by the K1 layout snapshot producers.
 * It is separate from the frozen legacy ToUnicode helper in pdf_encoding.c
 * (which the legacy text-run extractor keeps using until K4 switches
 * view/raster to the layout model).
 *
 * A CMap here is a stack of layers: the root stream plus its usecmap bases
 * (resolved recursively, child mappings override base mappings).  Every layer
 * may carry:
 *   - codespace ranges (1-4 byte codes, including mixed-length ranges);
 *   - encoding mappings: cidchar / cidrange (code -> CID) and the builtin
 *     Identity-H/V mapping (CID = code for 2-byte codes);
 *   - ToUnicode mappings: bfchar / bfrange (code -> UTF-16BE destination,
 *     decoded to Unicode scalars: surrogate pairs, several scalars per code).
 *
 * Deterministic decisions:
 *   - Code boundaries: lengths are tried from 1 to 4 bytes; inside a length
 *     the root layer's ranges are tried before base layers.  A shorter
 *     codespace match therefore wins when ranges overlap.  Real CMaps use
 *     disjoint ranges (e.g. Shift-JIS); the rule makes malformed overlaps
 *     deterministic instead of ambiguous.
 *   - Lookup: in each layer bfchar/cidchar entries win over bfrange/cidrange
 *     ranges, and later definitions win over earlier ones.  Base layers are
 *     searched after the root layer.
 *   - An unmapped code is not an error: lookup returns 0 ("not mapped") and
 *     the caller records Unicode=NONE/UNKNOWN and/or CID 0 (.notdef).  A code
 *     that does not match any codespace, or a destination that is not valid
 *     UTF-16BE, is an error.
 *   - usecmap: "/Name usecmap" resolves builtin Identity-H / Identity-V, or a
 *     named embedded CMap supplied by the resolver.  A name already active on
 *     the resolution stack is a cycle; more than QW_PDF_T04_CMAP_MAX_USE_DEPTH
 *     hops is an error.  Predefined CJK base CMaps (Adobe-Japan1-4,
 *     UniGB-UCS2-H, ...) are not bundled (no generated tables are allowed):
 *     resolving them fails with QW_STATUS_ERR_UNSUPPORTED and
 *     QW_PDF_MAPPING_ERROR_UNSUPPORTED_BASE_CMAP.
 *
 * All memory is allocated from the caller's arena; nothing needs freeing.
 */

#include <stddef.h>
#include <stdint.h>

#include "quirewise/core/base.h"
#include "quirewise/types/status.h"

#ifdef __cplusplus
extern "C" {
#endif

#define QW_PDF_T04_CMAP_MAX_CODE_BYTES 4u
#define QW_PDF_T04_CMAP_MAX_DST_BYTES 64u
#define QW_PDF_T04_CMAP_MAX_UNICODE_PER_CODE 32u
#define QW_PDF_T04_CMAP_MAX_RANGE_SPAN 65536u
#define QW_PDF_T04_CMAP_MAX_MAPPINGS 131072u
#define QW_PDF_T04_CMAP_MAX_CODESPACES 64u
#define QW_PDF_T04_CMAP_MAX_USE_DEPTH 8u

/* Stable QwError.code tokens produced by this module and pdf_font_mapping.c. */
#define QW_PDF_MAPPING_ERROR_TRUNCATED "pdf/mapping/truncated"
#define QW_PDF_MAPPING_ERROR_CODESPACE "pdf/mapping/codespace"
#define QW_PDF_MAPPING_ERROR_CMAP_FORMAT "pdf/mapping/cmap_format"
#define QW_PDF_MAPPING_ERROR_CMAP_CYCLE "pdf/mapping/cmap_cycle"
#define QW_PDF_MAPPING_ERROR_CMAP_DEPTH "pdf/mapping/cmap_depth"
#define QW_PDF_MAPPING_ERROR_UNSUPPORTED_BASE_CMAP \
    "pdf/mapping/unsupported_base_cmap"
#define QW_PDF_MAPPING_ERROR_INVALID_UNICODE "pdf/mapping/invalid_unicode"
#define QW_PDF_MAPPING_ERROR_LIMIT "pdf/mapping/limit"
#define QW_PDF_MAPPING_ERROR_OUT_OF_MEMORY "pdf/mapping/out_of_memory"
#define QW_PDF_MAPPING_ERROR_FONT "pdf/mapping/font"
#define QW_PDF_MAPPING_ERROR_UNSUPPORTED_FONT "pdf/mapping/unsupported_font"
#define QW_PDF_MAPPING_ERROR_RANGE "pdf/mapping/range"
#define QW_PDF_MAPPING_ERROR_STRING "pdf/mapping/string_format"

/* Report warning tokens. */
#define QW_PDF_MAPPING_WARN_UNMAPPED_CID "pdf/mapping/unmapped_cid"
#define QW_PDF_MAPPING_WARN_CID_TO_GID_RANGE "pdf/mapping/cid_to_gid_out_of_range"
#define QW_PDF_MAPPING_WARN_NOTDEF_GID "pdf/mapping/notdef_gid"
#define QW_PDF_MAPPING_WARN_FONT_PROGRAM "pdf/mapping/font_program_unusable"
#define QW_PDF_MAPPING_WARN_TOUNICODE_IGNORED "pdf/mapping/tounicode_ignored"
#define QW_PDF_MAPPING_WARN_UNKNOWN_BASE_ENCODING \
    "pdf/mapping/unknown_base_encoding"
#define QW_PDF_MAPPING_WARN_SYMBOL_FONT "pdf/mapping/symbol_font_unmapped"
#define QW_PDF_MAPPING_WARN_ENCODING_IGNORED \
    "pdf/mapping/encoding_cmap_ignored"

typedef struct QwPdfCMap QwPdfCMap;

/*
 * usecmap resolver.  `resolve` looks up a named embedded CMap stream and
 * returns 1 when found (data/size and an optional stable identity such as the
 * stream object pointer for cycle detection), 0 when unknown.  Builtin
 * Identity-H/V are handled before the resolver is called.
 */
typedef struct QwPdfCMapUseResolver {
    void *context;
    int (*resolve)(void *context, const char *name, const uint8_t **out_data,
                   size_t *out_size, const void **out_identity);
} QwPdfCMapUseResolver;

typedef struct QwPdfCMapParseOptions {
    const char *root_name;       /* optional; used for cycle diagnostics */
    const void *root_identity;   /* optional; stable identity of the root */
    uint32_t max_use_depth;      /* 0 selects QW_PDF_T04_CMAP_MAX_USE_DEPTH */
    const QwPdfCMapUseResolver *resolver;
} QwPdfCMapParseOptions;

typedef struct QwPdfCMapCodeSpace {
    uint8_t length; /* 1..4 */
    uint8_t low[4];
    uint8_t high[4];
} QwPdfCMapCodeSpace;

/*
 * Parses one CMap stream and its usecmap chain.  On failure *out is NULL and
 * `error` (when non-NULL) carries the stable token, message and location.
 */
int qw_pdf_t04_cmap_parse(QwArena *arena, const uint8_t *data, size_t size,
                      const QwPdfCMapParseOptions *options, QwPdfCMap **out,
                      QwError *error);

/* Builtin Identity-H (vertical=0) or Identity-V (vertical=1): 2-byte
 * codespace 0000..FFFF, CID = code, WMode 0/1. */
int qw_pdf_cmap_create_identity(QwArena *arena, int vertical, QwPdfCMap **out,
                                QwError *error);

/* -1 when the stream does not specify WMode (and no base did), else 0/1. */
int qw_pdf_cmap_wmode(const QwPdfCMap *cmap);

size_t qw_pdf_cmap_codespace_count(const QwPdfCMap *cmap);
const QwPdfCMapCodeSpace *qw_pdf_cmap_codespace(const QwPdfCMap *cmap,
                                                size_t index);

/*
 * Reads one code at data[offset..size) according to the codespace ranges.
 * Returns QW_STATUS_OK and fills code/length, or QW_STATUS_ERR_FORMAT with
 * QW_PDF_MAPPING_ERROR_TRUNCATED (input ends inside a possible code) or
 * QW_PDF_MAPPING_ERROR_CODESPACE (first byte starts no codespace).
 */
int qw_pdf_cmap_next_code(const QwPdfCMap *cmap, const uint8_t *data,
                          size_t size, size_t offset, uint32_t *out_code,
                          uint8_t *out_length, QwError *error);

/*
 * CID lookup.  Returns 1 when mapped (explicit cidchar/cidrange or an
 * inherited Identity mapping) and writes *out_cid; returns 0 when the code
 * has no CID mapping (callers record CID 0 / .notdef).
 */
int qw_pdf_cmap_lookup_cid(const QwPdfCMap *cmap, uint8_t code_length,
                           uint32_t code, uint32_t *out_cid);

/*
 * ToUnicode lookup.  Returns 1 when mapped and writes the scalar sequence to
 * out_scalars (capacity max_scalars) and *out_count; 0 when unmapped; or a
 * negative status (QW_STATUS_ERR_FORMAT with
 * QW_PDF_MAPPING_ERROR_INVALID_UNICODE) when a bfrange increment produces an
 * invalid UTF-16BE destination.
 */
int qw_pdf_cmap_lookup_unicode(const QwPdfCMap *cmap, uint8_t code_length,
                               uint32_t code, uint32_t *out_scalars,
                               uint32_t max_scalars, uint32_t *out_count,
                               QwError *error);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_PDF_CMAP_H */
