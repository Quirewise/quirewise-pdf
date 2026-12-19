#ifndef QW_PDF_FONT_SOURCE_PARSE_H
#define QW_PDF_FONT_SOURCE_PARSE_H

/*
 * TrueType/OpenType/TTC metadata probe for the T05 font source module.
 * Parses only the tables needed to index and classify a face (head, hhea,
 * maxp, OS/2, post, name, cmap and the outline table tags); outlines and
 * outlines are not interpreted here.  File probes read just those table
 * ranges, so indexing a directory does not read whole font files.
 */

#include <stddef.h>
#include <stdint.h>

#include "quirewise/core/core.h"
#include "pdf_font_source.h"

typedef struct QwPdfFontParsedFace {
    char *family;          /* name 16 (typographic), else name 1 */
    char *family_legacy;   /* name 1 when it differs from family */
    char *subfamily;       /* name 17 (typographic), else name 2 */
    char *subfamily_legacy;/* name 2 when it differs from subfamily */
    char *full_name;       /* name 4 */
    char *postscript_name; /* name 6 */
    char *copyright;       /* name 0 */
    char *license;         /* name 13 */
    unsigned face_index;
    unsigned weight;
    unsigned units_per_em;
    unsigned glyph_count;
    unsigned fs_type;
    int italic;
    int bold;
    int monospace;
    int variable;
    int symbolic;
    QwPdfFontOutlineFormat outline;
    int coverage_known;
    uint32_t *range_first;
    uint32_t *range_last;
    size_t range_count;
    uint32_t mapped_count;
    uint64_t source_size;
} QwPdfFontParsedFace;

void qw_pdf_font_parsed_face_free(QwPdfFontParsedFace *face);
void qw_pdf_font_parsed_faces_free(QwPdfFontParsedFace *faces, size_t count);

/*
 * Parses a font program held in memory.  A TrueType/OpenType/TTC program
 * yields one face per collection member (up to max_faces); a bare CFF or
 * Type1 embedded program yields one opaque face (coverage_known = 0).
 * On failure returns a non-OK status and sets *out_code / *out_message to a
 * stable token ("pdf/font/...") and a static description.
 */
QwStatus qw_pdf_font_parse_program(const uint8_t *data, size_t size,
                                   unsigned max_faces,
                                   QwPdfFontParsedFace **out_faces,
                                   size_t *out_count, const char **out_code,
                                   const char **out_message);

/*
 * Probes a font file by reading only its table directory and metadata
 * tables.  `max_bytes` bounds the file size (0 = 64 MiB).  Returns OK and
 * the parsed faces (one per TTC member, up to max_faces); on failure returns
 * a non-OK status with *out_code set ("pdf/font/empty", "pdf/font/too_large",
 * "pdf/font/unreadable", "pdf/font/not_font", "pdf/font/truncated",
 * "pdf/font/corrupt_metrics", "pdf/font/corrupt_name",
 * "pdf/font/corrupt_cmap", "pdf/font/corrupt_outline").
 */
QwStatus qw_pdf_font_probe_file(const char *utf8_path, size_t max_bytes,
                                unsigned max_faces,
                                QwPdfFontParsedFace **out_faces,
                                size_t *out_count, const char **out_code,
                                const char **out_message);

#endif /* QW_PDF_FONT_SOURCE_PARSE_H */
