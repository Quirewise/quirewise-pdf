#ifndef QUIREWISE_PDF_FONT_MAPPING_H
#define QUIREWISE_PDF_FONT_MAPPING_H

/*
 * Private T04 source-character mapping engine (not installed).
 *
 * Turns font dictionaries plus raw PDF string tokens into K1-ready source
 * mapping records:
 *
 *   byte stream token -> (bytes consumed, code, code bytes, raw offset/span)
 *                     -> CID (Type0) / glyph name / GID
 *                     -> Unicode scalar sequence + mapping source + confidence.
 *
 * K2 split: T04 only resolves the source mapping.  It never chooses a
 * substitute font or fallback glyph (T05/T06), never computes text advance or
 * geometry (T07), and never groups clusters/reading order (T10).  The GID
 * reported here comes from the document's own embedded program or CID map;
 * QW_PDF_LAYOUT_NO_GID means T06 must decide what to paint.
 *
 * Mapping rules (authoritative for this round; expected values and
 * derivations are maintained with the task acceptance record, outside this
 * repository):
 *   - Simple font: 1-byte codes; /ToUnicode -> TO_UNICODE/EXACT; otherwise
 *     /Differences name via AGL/uniXXXX -> ENCODING_DIFFERENCES/EXACT; an
 *     unknown Differences name keeps the code's base-encoding Unicode with
 *     ENCODING_BASE/FALLBACK; base encoding hits are ENCODING_BASE/DERIVED
 *     (FALLBACK when the base encoding was defaulted for a non-standard font);
 *     undefined base codes and Symbol/ZapfDingbats built-in codes are
 *     unmapped.  A TrueType font without /Encoding uses the font's own cmap
 *     (FONT_CMAP/DERIVED; reverse Unicode only when unique).
 *   - Type0 font: code boundaries come from the Encoding CMap codespace;
 *     CID from cidchar/cidrange or builtin Identity; Unicode only from
 *     /ToUnicode; CIDFontType2 GID from CIDToGIDMap or Identity;
 *     CIDFontType0 GID from the embedded CFF charset.  Missing ToUnicode
 *     leaves Unicode unknown while CID/GID stay valid.
 *   - Unmapped codes never become U+FFFD or the raw code point as text:
 *     unicode_count is 0, mapping_source NONE, confidence UNKNOWN and the
 *     source UNMAPPED flag is set.  GID/CID are kept so T07/T11 can still
 *     position and paint a valid glyph.
 *   - Decoding a string is atomic: on any parse/truncation/codespace/Unicode
 *     failure no partial codes are returned and the QwError token identifies
 *     the failure (pdf/mapping/...).
 */

#include <stddef.h>
#include <stdint.h>

#include "quirewise/core/base.h"
#include "quirewise/core/report.h"
#include "quirewise/pdf/pdf_model.h"
#include "pdf_cmap.h"
#include "pdf_string_source.h"

#ifdef __cplusplus
extern "C" {
#endif

#define QW_PDF_MAPPING_OPTION_TOLERATE_BAD_TOUNICODE (1u << 0)
#define QW_PDF_MAPPING_OPTION_SKIP_FONT_PROGRAM (1u << 1)

typedef struct QwPdfFontMapping QwPdfFontMapping;

typedef struct QwPdfMappingOptions {
    size_t struct_size; /* zero: defaults; else sizeof(QwPdfMappingOptions) */
    uint32_t flags;     /* QW_PDF_MAPPING_OPTION_* */
    uint32_t reserved;  /* must be 0 */
} QwPdfMappingOptions;

typedef struct QwPdfMappingFontInfo {
    QwPdfLayoutFontKind kind;
    QwPdfLayoutFontEmbedding embedding;
    QwPdfLayoutFontSource source;
    uint32_t units_per_em;
    uint32_t flags; /* QW_PDF_LAYOUT_FONT_FLAG_* */
    const char *resource_name; /* may be NULL */
    const char *base_name;     /* never NULL ("" when absent) */
    QwPdfLayoutWritingMode writing_mode;
    int has_cid;
    int has_font_program;
} QwPdfMappingFontInfo;

typedef struct QwPdfMappedCode {
    uint32_t code;
    uint8_t code_bytes[4];
    uint8_t byte_length; /* 1..4 */
    uint32_t cid;        /* QW_PDF_LAYOUT_NO_CID when not applicable */
    uint32_t gid;        /* QW_PDF_LAYOUT_NO_GID when unresolved */
    uint32_t unicode[QW_PDF_T04_CMAP_MAX_UNICODE_PER_CODE];
    uint32_t unicode_count; /* 0 when unmapped */
    QwPdfLayoutMappingSource mapping_source;
    QwPdfLayoutConfidence confidence;
    uint32_t flags; /* currently only QW_PDF_LAYOUT_SOURCE_FLAG_UNMAPPED */
    char glyph_name[64]; /* NUL-terminated; empty when absent */
    uint8_t glyph_name_present;
    uint8_t reserved[3];
    uint64_t source_offset; /* bytes in the decoded content stream */
    uint32_t source_span;   /* raw bytes covering the code (>= byte_length) */
    uint32_t reserved2;
} QwPdfMappedCode;

typedef struct QwPdfDecodedString {
    QwPdfMappedCode *codes; /* arena owned; NULL when count == 0 */
    size_t count;
    uint64_t token_offset;
    uint64_t end_offset; /* content offset after the last consumed raw byte */
} QwPdfDecodedString;

/*
 * Builds a mapping handle for one font dictionary.  `resources` is the page
 * (or Form) resource dictionary used to resolve named CMap resources and is
 * optional; `report` receives one-shot diagnostics.  `arena` owns the handle
 * and must outlive every decode call.  The handle is read-only afterwards.
 */
int qw_pdf_font_mapping_create(QwPdfDocument *document, QwPdfObj *resources,
                               QwPdfObj *font, QwArena *arena,
                               const QwPdfMappingOptions *options,
                               QwReport *report, QwPdfFontMapping **out,
                               QwError *error);

void qw_pdf_font_mapping_info(const QwPdfFontMapping *mapping,
                              QwPdfMappingFontInfo *out_info);

/*
 * Decodes one complete literal or hex string token at `token_offset` in the
 * decoded content stream.  The decoded bytes and their raw spans are computed
 * by qw_pdf_source_string_decode; source_offset/source_span are absolute
 * content-stream offsets.  Atomic on failure.
 */
int qw_pdf_font_mapping_decode_token(QwPdfFontMapping *mapping,
                                     const uint8_t *raw_token,
                                     size_t raw_size, uint64_t token_offset,
                                     QwArena *arena, QwPdfDecodedString *out,
                                     QwError *error);

/*
 * Decodes already-decoded code bytes starting at `content_offset`; every
 * source byte spans exactly one content byte (span == byte_length).  Atomic
 * on failure.
 */
int qw_pdf_font_mapping_decode_bytes(QwPdfFontMapping *mapping,
                                     const uint8_t *bytes, size_t size,
                                     uint64_t content_offset, QwArena *arena,
                                     QwPdfDecodedString *out, QwError *error);

/*
 * K1 builder adapters.  fill_source fills a complete QwPdfLayoutSourceDesc
 * (cluster NO_CLUSTER, unicode borrowed from `code`); fill_glyph fills only
 * the mapping-related glyph fields (font, cid, gid, unicode, mapping
 * source/confidence, UNMAPPED flag) and leaves geometry/source ranges to
 * T07/T09/T10.
 */
void qw_pdf_mapped_code_fill_source_desc(const QwPdfMappedCode *code,
                                         uint32_t scope, uint32_t font,
                                         uint32_t glyph_first,
                                         uint32_t glyph_count,
                                         QwPdfLayoutSourceDesc *desc);
void qw_pdf_mapped_code_fill_glyph_desc(const QwPdfMappedCode *code,
                                        uint32_t font,
                                        QwPdfLayoutGlyphDesc *desc);

/*
 * Query helpers behind the public qw_pdf_font_code_unicode /
 * qw_pdf_font_code_glyph_name functions (K2: legacy font query helpers keep
 * working for the current SDK view).  They use the engine above; the Unicode
 * helper keeps the historical "fall back to the raw code" behaviour because
 * its public contract is a query, not the K1 mapping (the layout engine never
 * performs that fallback).
 */
int qw_pdf_mapping_query_unicode(QwPdfDocument *document, QwPdfObj *font,
                                 uint32_t code, uint32_t *out_codepoint);
int qw_pdf_mapping_query_glyph_name(QwPdfDocument *document, QwPdfObj *font,
                                    uint32_t code, char *out,
                                    size_t capacity);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_PDF_FONT_MAPPING_H */
