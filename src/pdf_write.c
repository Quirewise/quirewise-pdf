#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/core/flate.h"
#include "quirewise/ccitt/ccitt.h"
#include "quirewise/jbig2/jbig2.h"
#include "quirewise/pdf/pdf.h"
#include "font/pdf_font.h"
#include "quirewise/pdf/internal/pdf_internal.h"
#include "pdf_write_private.h"

extern const unsigned char qw_pdf_embedded_font_bytes[];
extern const unsigned long qw_pdf_embedded_font_size;
extern const unsigned char qw_pdf_cjk_font_bytes[];
extern const unsigned long qw_pdf_cjk_font_size;
extern const unsigned char qw_pdf_srgb_icc_bytes[];
extern const unsigned long qw_pdf_srgb_icc_size;

/* The embedded faces are process-global only for measuring; writes are not
 * re-entrant across threads in the current core anyway. */
QW_PDF_WRITE_LOCAL QwPdfFont *qw_pdfw_embedded_font;
QW_PDF_WRITE_LOCAL QwPdfFont *qw_pdfw_cjk_font;
QW_PDF_WRITE_LOCAL QwPdfFontSubset *qw_pdfw_cjk_subset;

/*
 * PDF writer: projects the Flow view to a deterministic PDF 1.7 document.
 *
 * Layout: A4 pages with 72pt margins, base-14 fonts (Helvetica family and
 * Courier), word-wrapped paragraphs, headings, lists, tables with rules,
 * fenced code, quotes, rules and page breaks. Hyperlinks become /Link
 * annotations with /URI actions. Metadata is written to the Info dictionary.
 *
 * JPEG images are embedded directly (DCTDecode); PNG (gray/RGB/palette/RGBA)
 * is decoded with core flate and embedded as raw DeviceRGB. Other encodings
 * fall back to a placeholder and `pdf/image_not_embedded`. No timestamps, ids
 * or random values are written, so two writes of the same IR are byte-identical.
 */


/* Font ids (resource names F1..F7; F7 is a non-embedded CJK CID font). */
enum {
    QW_PDFW_HELVETICA = 0,
    QW_PDFW_HELVETICA_BOLD = 1,
    QW_PDFW_HELVETICA_OBLIQUE = 2,
    QW_PDFW_HELVETICA_BOLD_OBLIQUE = 3,
    QW_PDFW_COURIER = 4,
    QW_PDFW_COURIER_BOLD = 5,
    QW_PDFW_CJK = 6
};

/* ---------------------------------------------------------- base fonts --- */

static const char *const qw_pdfw_font_resources[] = {"F1", "F2", "F3",
                                                     "F4", "F5", "F6", "F7",
                                                     "F8", "F9"};
static const char *const qw_pdfw_font_basenames[] = {
    "Helvetica", "Helvetica-Bold", "Helvetica-Oblique",
    "Helvetica-BoldOblique", "Courier", "Courier-Bold", "STSong-Light",
    "NotoSans"};

QW_PDF_WRITE_LOCAL const char *qw_pdfw_font_basename(size_t index) {
    size_t count = sizeof(qw_pdfw_font_basenames) /
                   sizeof(qw_pdfw_font_basenames[0]);
    return index < count ? qw_pdfw_font_basenames[index] : "Helvetica";
}

/* Helvetica advance widths for ASCII 32..126, in 1/1000 em. */
static const unsigned short qw_pdfw_helvetica_widths[95] = {
    278, 278, 355, 556, 556, 889, 667, 191, 333, 333, 389, 584, 278, 333, 278,
    278, 556, 556, 556, 556, 556, 556, 556, 556, 556, 556, 278, 278, 584, 584,
    584, 556, 1015, 667, 667, 722, 722, 667, 611, 778, 722, 278, 500, 667, 556,
    833, 722, 778, 667, 778, 722, 667, 611, 722, 667, 944, 667, 667, 611, 278,
    278, 278, 469, 556, 333, 556, 556, 500, 556, 556, 278, 556, 556, 222, 222,
    500, 222, 833, 556, 556, 556, 556, 333, 500, 278, 556, 500, 722, 500, 500,
    500, 334, 260, 334, 584};

static double qw_pdfw_ascii_width(unsigned char c) {
    if (c < 32u || c > 126u) {
        return 556.0;
    }
    return (double)qw_pdfw_helvetica_widths[c - 32u];
}

static int qw_pdfw_font_for(uint32_t flags, int code) {
    if (code) {
        return (flags & QW_STYLE_BOLD) ? QW_PDFW_COURIER_BOLD
                                       : QW_PDFW_COURIER;
    }
    if ((flags & QW_STYLE_BOLD) && (flags & QW_STYLE_ITALIC)) {
        return QW_PDFW_HELVETICA_BOLD_OBLIQUE;
    }
    if (flags & QW_STYLE_BOLD) {
        return QW_PDFW_HELVETICA_BOLD;
    }
    if (flags & QW_STYLE_ITALIC) {
        return QW_PDFW_HELVETICA_OBLIQUE;
    }
    return QW_PDFW_HELVETICA;
}

static double qw_pdfw_char_width(unsigned char c, uint32_t flags, int code) {
    if (code) {
        return 600.0;
    }
    (void)flags;
    return qw_pdfw_ascii_width(c);
}

QW_PDF_WRITE_LOCAL int qw_pdfw_winansi(uint32_t code);
static unsigned qw_pdfw_font_advance(uint32_t unicode);

/* Measures UTF-8 text in points at `size`, returning the byte length accepted. */
static double qw_pdfw_measure(const char *text, size_t size, double size_pt,
                              uint32_t flags, int code) {
    size_t i = 0;
    double width = 0;
    while (i < size && text[i] != '\0') {
        unsigned char c = (unsigned char)text[i];
        if (c < 0x80u) {
            unsigned advance = qw_pdfw_font_advance((uint32_t)c);
            width += advance != 0u ? (double)advance * size_pt / 1000.0
                                   : qw_pdfw_char_width(c, flags, code) *
                                         size_pt / 1000.0;
            i++;
        } else {
            uint32_t unicode;
            size_t length;
            unsigned advance;
            if ((c & 0xE0u) == 0xC0u && i + 1u < size) {
                unicode = ((uint32_t)(c & 0x1Fu) << 6) |
                          ((uint32_t)(unsigned char)text[i + 1u] & 0x3Fu);
                length = 2u;
            } else if ((c & 0xF0u) == 0xE0u && i + 2u < size) {
                unicode = ((uint32_t)(c & 0x0Fu) << 12) |
                          (((uint32_t)(unsigned char)text[i + 1u] & 0x3Fu)
                           << 6) |
                          ((uint32_t)(unsigned char)text[i + 2u] & 0x3Fu);
                length = 3u;
            } else if ((c & 0xF8u) == 0xF0u && i + 3u < size) {
                unicode = ((uint32_t)(c & 0x07u) << 18) |
                          (((uint32_t)(unsigned char)text[i + 1u] & 0x3Fu)
                           << 12) |
                          (((uint32_t)(unsigned char)text[i + 2u] & 0x3Fu)
                           << 6) |
                          ((uint32_t)(unsigned char)text[i + 3u] & 0x3Fu);
                length = 4u;
            } else {
                unicode = 0xFFFDu;
                length = 1u;
            }
            if (qw_pdfw_cjk_font != NULL) {
                uint16_t gid = qw_pdf_font_gid(qw_pdfw_cjk_font, unicode);
                advance = gid != 0u
                              ? qw_pdf_font_advance(qw_pdfw_cjk_font, gid)
                              : 0u;
            } else {
                advance = 0u;
            }
            if (advance == 0u) {
                advance = qw_pdfw_font_advance(unicode);
            }
            width += advance != 0u ? (double)advance * size_pt / 1000.0
                                   : size_pt;
            i += length;
        }
    }
    return width;
}

/* -------------------------------------------------------------- output --- */

QW_PDF_WRITE_LOCAL int qw_pdfw_puts(QwBuffer *out, const char *text) {
    return qw_buffer_append(out, text, strlen(text));
}

QW_PDF_WRITE_LOCAL int qw_pdfw_printf(QwBuffer *out, const char *format, ...) {
    char buffer[1024];
    va_list args;
    va_start(args, format);
    vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    return qw_pdfw_puts(out, buffer);
}

QW_PDF_WRITE_LOCAL int qw_pdfw_winansi(uint32_t code) {
    switch (code) {
    case 0x20AC: return 0x80;
    case 0x201A: return 0x82;
    case 0x0192: return 0x83;
    case 0x201E: return 0x84;
    case 0x2026: return 0x85;
    case 0x2020: return 0x86;
    case 0x2021: return 0x87;
    case 0x02C6: return 0x88;
    case 0x2030: return 0x89;
    case 0x0160: return 0x8A;
    case 0x2039: return 0x8B;
    case 0x0152: return 0x8C;
    case 0x017D: return 0x8E;
    case 0x2018: return 0x91;
    case 0x2019: return 0x92;
    case 0x201C: return 0x93;
    case 0x201D: return 0x94;
    case 0x2022: return 0x95;
    case 0x2013: return 0x96;
    case 0x2014: return 0x97;
    case 0x02DC: return 0x98;
    case 0x2122: return 0x99;
    case 0x0161: return 0x9A;
    case 0x203A: return 0x9B;
    case 0x0153: return 0x9C;
    case 0x017E: return 0x9E;
    case 0x0178: return 0x9F;
    default: return 0;
    }
}

static QwPdfFont *qw_pdfw_load_font_bytes(const unsigned char *data,
                                          unsigned long size) {
    char name[L_tmpnam];
    FILE *file;
    QwPdfFont *font;
    if (tmpnam(name) == NULL) {
        return NULL;
    }
    file = fopen(name, "wb");
    if (file == NULL) {
        return NULL;
    }
    if (fwrite(data, 1u, (size_t)size, file) != (size_t)size) {
        fclose(file);
        remove(name);
        return NULL;
    }
    fclose(file);
    font = qw_pdf_font_load(name);
    remove(name);
    return font;
}

QW_PDF_WRITE_LOCAL QwPdfFont *qw_pdfw_load_embedded_font(void) {
    return qw_pdfw_load_font_bytes(qw_pdf_embedded_font_bytes,
                                   qw_pdf_embedded_font_size);
}

QW_PDF_WRITE_LOCAL QwPdfFont *qw_pdfw_load_cjk_font(void) {
    return qw_pdfw_load_font_bytes(qw_pdf_cjk_font_bytes,
                                   qw_pdf_cjk_font_size);
}

static int qw_pdfw_winansi_code(uint32_t unicode) {
    if (unicode < 0x80u) {
        return (int)unicode;
    }
    if (unicode >= 0xA0u && unicode <= 0xFFu) {
        return (int)unicode;
    }
    {
        int mapped = qw_pdfw_winansi(unicode);
        return mapped != 0 ? mapped : -1;
    }
}

static unsigned qw_pdfw_font_advance(uint32_t unicode) {
    uint16_t gid;
    if (qw_pdfw_embedded_font == NULL || qw_pdfw_winansi_code(unicode) < 0) {
        return 0u;
    }
    gid = qw_pdf_font_gid(qw_pdfw_embedded_font, unicode);
    if (gid == 0u) {
        return 0u;
    }
    return qw_pdf_font_advance(qw_pdfw_embedded_font, gid);
}

QW_PDF_WRITE_LOCAL void qw_pdfw_glyphs_free(QwPdfWGlyphs *glyphs) {
    free(glyphs->gids);
    free(glyphs->codepoints);
    memset(glyphs, 0, sizeof(*glyphs));
}

static void qw_pdfw_collect_text(const char *text, QwPdfWGlyphs *glyphs) {
    const unsigned char *cursor = (const unsigned char *)text;
    while (cursor != NULL && *cursor != '\0') {
        uint32_t unicode;
        size_t length;
        uint16_t gid;
        if (*cursor < 0x80u) {
            unicode = *cursor;
            length = 1u;
        } else if ((*cursor & 0xE0u) == 0xC0u && cursor[1] != '\0') {
            unicode = ((uint32_t)(*cursor & 0x1Fu) << 6) |
                      ((uint32_t)cursor[1] & 0x3Fu);
            length = 2u;
        } else if ((*cursor & 0xF0u) == 0xE0u && cursor[1] != '\0' &&
                   cursor[2] != '\0') {
            unicode = ((uint32_t)(*cursor & 0x0Fu) << 12) |
                      (((uint32_t)cursor[1] & 0x3Fu) << 6) |
                      ((uint32_t)cursor[2] & 0x3Fu);
            length = 3u;
        } else if ((*cursor & 0xF8u) == 0xF0u && cursor[1] != '\0' &&
                   cursor[2] != '\0' && cursor[3] != '\0') {
            unicode = ((uint32_t)(*cursor & 0x07u) << 18) |
                      (((uint32_t)cursor[1] & 0x3Fu) << 12) |
                      (((uint32_t)cursor[2] & 0x3Fu) << 6) |
                      ((uint32_t)cursor[3] & 0x3Fu);
            length = 4u;
        } else {
            cursor++;
            continue;
        }
        if (qw_pdfw_winansi_code(unicode) < 0) {
            cursor += length;
            continue;
        }
        gid = qw_pdf_font_gid(qw_pdfw_embedded_font, unicode);
        if (gid != 0u) {
            size_t index;
            int exists = 0;
            for (index = 0; index < glyphs->count; index++) {
                if (glyphs->gids[index] == gid) {
                    exists = 1;
                    break;
                }
            }
            if (!exists) {
                if (glyphs->count == glyphs->capacity) {
                    size_t capacity = glyphs->capacity ? glyphs->capacity * 2u : 64u;
                    uint16_t *gids = (uint16_t *)realloc(
                        glyphs->gids, capacity * sizeof(uint16_t));
                    unsigned int *codepoints = (unsigned int *)realloc(
                        glyphs->codepoints, capacity * sizeof(unsigned int));
                    if (gids == NULL || codepoints == NULL) {
                        free(gids);
                        free(codepoints);
                        return;
                    }
                    glyphs->gids = gids;
                    glyphs->codepoints = codepoints;
                    glyphs->capacity = capacity;
                }
                glyphs->gids[glyphs->count] = gid;
                glyphs->codepoints[glyphs->count] = unicode;
                glyphs->count++;
            }
        }
        cursor += length;
    }
}

static int qw_pdfw_needs_cjk(const char *text, size_t size);

static int qw_pdfw_text_needs_cjk(const char *text) {
    return text != NULL ? qw_pdfw_needs_cjk(text, strlen(text)) : 0;
}

QW_PDF_WRITE_LOCAL int qw_pdfw_flow_has_cjk(const QwFlowView *flow) {
    size_t section_index;
    for (section_index = 0; section_index < flow->section_count;
         section_index++) {
        const QwSection *section = &flow->sections[section_index];
        size_t block_index;
        for (block_index = 0; block_index < section->block_count;
             block_index++) {
            const QwBlock *block = &section->blocks[block_index];
            size_t run_index;
            size_t cell_index;
            for (run_index = 0; run_index < block->run_count; run_index++) {
                if (qw_pdfw_text_needs_cjk(block->runs[run_index].text)) {
                    return 1;
                }
            }
            for (cell_index = 0; cell_index < block->table.cell_count;
                 cell_index++) {
                if (qw_pdfw_text_needs_cjk(
                        block->table.cells[cell_index].text)) {
                    return 1;
                }
            }
            if (block->figure.image.alt != NULL &&
                qw_pdfw_text_needs_cjk(block->figure.image.alt)) {
                return 1;
            }
        }
    }
    return 0;
}

QW_PDF_WRITE_LOCAL void qw_pdfw_add_glyph(QwPdfWGlyphs *glyphs, uint16_t gid,
                              unsigned int codepoint) {
    size_t index;
    for (index = 0; index < glyphs->count; index++) {
        if (glyphs->gids[index] == gid) {
            return;
        }
    }
    if (glyphs->count == glyphs->capacity) {
        size_t capacity = glyphs->capacity ? glyphs->capacity * 2u : 128u;
        uint16_t *gids =
            (uint16_t *)realloc(glyphs->gids, capacity * sizeof(uint16_t));
        unsigned int *codepoints = (unsigned int *)realloc(
            glyphs->codepoints, capacity * sizeof(unsigned int));
        if (gids == NULL || codepoints == NULL) {
            free(gids);
            free(codepoints);
            return;
        }
        glyphs->gids = gids;
        glyphs->codepoints = codepoints;
        glyphs->capacity = capacity;
    }
    glyphs->gids[glyphs->count] = gid;
    glyphs->codepoints[glyphs->count] = codepoint;
    glyphs->count++;
}

/*
 * Replaces characters that the target embedded face cannot render with '?'.
 * PDF/A forbids references to the .notdef glyph, and a substitution keeps the
 * page valid; the caller reports the truncation as a warning.
 */
static char *qw_pdfw_sanitize_text(QwArena *arena, const char *text,
                                   size_t size, const QwPdfFont *font,
                                   int *changed) {
    QwBuffer out;
    const unsigned char *cursor = (const unsigned char *)text;
    size_t consumed = 0u;
    if (arena == NULL || text == NULL || font == NULL) {
        return NULL;
    }
    qw_buffer_init(&out);
    while (cursor != NULL && *cursor != '\0' && consumed < size) {
        unsigned char c = *cursor;
        uint32_t code;
        size_t length;
        if (c < 0x80u) {
            code = c;
            length = 1u;
        } else if ((c & 0xE0u) == 0xC0u && cursor[1] != '\0') {
            code = ((uint32_t)(c & 0x1Fu) << 6) |
                   ((uint32_t)cursor[1] & 0x3Fu);
            length = 2u;
        } else if ((c & 0xF0u) == 0xE0u && cursor[1] != '\0' &&
                   cursor[2] != '\0') {
            code = ((uint32_t)(c & 0x0Fu) << 12) |
                   (((uint32_t)cursor[1] & 0x3Fu) << 6) |
                   ((uint32_t)cursor[2] & 0x3Fu);
            length = 3u;
        } else if ((c & 0xF8u) == 0xF0u && cursor[1] != '\0' &&
                   cursor[2] != '\0' && cursor[3] != '\0') {
            code = ((uint32_t)(c & 0x07u) << 18) |
                   (((uint32_t)cursor[1] & 0x3Fu) << 12) |
                   (((uint32_t)cursor[2] & 0x3Fu) << 6) |
                   ((uint32_t)cursor[3] & 0x3Fu);
            length = 4u;
        } else {
            code = 0xFFFDu;
            length = 1u;
        }
        if (code != '?' && qw_pdf_font_gid(font, code) == 0u) {
            if (qw_buffer_append_byte(&out, '?') != QW_STATUS_OK) {
                qw_buffer_free(&out);
                return NULL;
            }
            if (changed != NULL) {
                *changed = 1;
            }
        } else if (qw_buffer_append(&out, cursor, length) != QW_STATUS_OK) {
            qw_buffer_free(&out);
            return NULL;
        }
        cursor += length;
        consumed += length;
    }
    if (qw_buffer_append_byte(&out, '\0') != QW_STATUS_OK) {
        qw_buffer_free(&out);
        return NULL;
    }
    {
        char *copy = (char *)qw_arena_alloc(arena, out.size, 1);
        if (copy != NULL) {
            memcpy(copy, out.data, out.size);
        }
        qw_buffer_free(&out);
        return copy;
    }
}

static void qw_pdfw_collect_cjk_text(const char *text, QwPdfWGlyphs *glyphs) {
    const unsigned char *cursor = (const unsigned char *)text;
    if (cursor == NULL || qw_pdfw_cjk_font == NULL) {
        return;
    }
    while (*cursor != '\0') {
        uint32_t unicode;
        size_t length;
        if (*cursor < 0x80u) {
            unicode = *cursor;
            length = 1u;
        } else if ((*cursor & 0xE0u) == 0xC0u && cursor[1] != '\0') {
            unicode = ((uint32_t)(*cursor & 0x1Fu) << 6) |
                      ((uint32_t)cursor[1] & 0x3Fu);
            length = 2u;
        } else if ((*cursor & 0xF0u) == 0xE0u && cursor[1] != '\0' &&
                   cursor[2] != '\0') {
            unicode = ((uint32_t)(*cursor & 0x0Fu) << 12) |
                      (((uint32_t)cursor[1] & 0x3Fu) << 6) |
                      ((uint32_t)cursor[2] & 0x3Fu);
            length = 3u;
        } else if ((*cursor & 0xF8u) == 0xF0u && cursor[1] != '\0' &&
                   cursor[2] != '\0' && cursor[3] != '\0') {
            unicode = ((uint32_t)(*cursor & 0x07u) << 18) |
                      (((uint32_t)cursor[1] & 0x3Fu) << 12) |
                      (((uint32_t)cursor[2] & 0x3Fu) << 6) |
                      ((uint32_t)cursor[3] & 0x3Fu);
            length = 4u;
        } else {
            cursor++;
            continue;
        }
        {
            uint16_t gid = qw_pdf_font_gid(qw_pdfw_cjk_font, unicode);
            if (gid != 0u) {
                qw_pdfw_add_glyph(glyphs, gid, unicode);
            }
        }
        cursor += length;
    }
}

QW_PDF_WRITE_LOCAL void qw_pdfw_collect_cjk_flow(const QwFlowView *flow,
                                     QwPdfWGlyphs *glyphs) {
    size_t section_index;
    for (section_index = 0; section_index < flow->section_count;
         section_index++) {
        const QwSection *section = &flow->sections[section_index];
        size_t block_index;
        for (block_index = 0; block_index < section->block_count;
             block_index++) {
            const QwBlock *block = &section->blocks[block_index];
            size_t run_index;
            size_t cell_index;
            for (run_index = 0; run_index < block->run_count; run_index++) {
                if (qw_pdfw_text_needs_cjk(block->runs[run_index].text)) {
                    qw_pdfw_collect_cjk_text(block->runs[run_index].text,
                                             glyphs);
                }
            }
            for (cell_index = 0; cell_index < block->table.cell_count;
                 cell_index++) {
                if (qw_pdfw_text_needs_cjk(
                        block->table.cells[cell_index].text)) {
                    qw_pdfw_collect_cjk_text(
                        block->table.cells[cell_index].text, glyphs);
                }
            }
            if (block->figure.image.alt != NULL &&
                qw_pdfw_text_needs_cjk(block->figure.image.alt)) {
                qw_pdfw_collect_cjk_text(block->figure.image.alt, glyphs);
            }
        }
    }
}

QW_PDF_WRITE_LOCAL void qw_pdfw_collect_flow(const QwFlowView *flow, QwPdfWGlyphs *glyphs) {
    size_t section_index;
    for (section_index = 0; section_index < flow->section_count;
         section_index++) {
        const QwSection *section = &flow->sections[section_index];
        size_t block_index;
        for (block_index = 0; block_index < section->block_count;
             block_index++) {
            const QwBlock *block = &section->blocks[block_index];
            size_t run_index;
            size_t cell_index;
            for (run_index = 0; run_index < block->run_count; run_index++) {
                qw_pdfw_collect_text(block->runs[run_index].text, glyphs);
            }
            if (block->kind == QW_BLOCK_LIST) {
                /* The renderer synthesises the marker, so it is not part of
                 * any run: collect it here or the subset misses its glyph. */
                char marker[32];
                if (block->list.kind == QW_LIST_ORDERED) {
                    snprintf(marker, sizeof(marker), "%lu.",
                             (unsigned long)(block->list.ordinal > 0
                                                 ? block->list.ordinal
                                                 : 1));
                } else {
                    snprintf(marker, sizeof(marker), "\xE2\x80\xA2");
                }
                qw_pdfw_collect_text(marker, glyphs);
            }
            for (cell_index = 0; cell_index < block->table.cell_count;
                 cell_index++) {
                qw_pdfw_collect_text(block->table.cells[cell_index].text,
                                     glyphs);
            }
            if (block->figure.image.alt != NULL) {
                qw_pdfw_collect_text(block->figure.image.alt, glyphs);
            }
        }
    }
}

/* True when the text contains a code point WinAnsi cannot represent. */
static int qw_pdfw_needs_cjk(const char *text, size_t size) {
    const unsigned char *cursor = (const unsigned char *)text;
    while (cursor != NULL && *cursor != '\0' &&
           (size_t)(cursor - (const unsigned char *)text) < size) {
        unsigned char c = *cursor;
        uint32_t code;
        if (c < 0x80u) {
            cursor++;
            continue;
        }
        if ((c & 0xE0u) == 0xC0u && cursor[1] != '\0') {
            code = ((uint32_t)(c & 0x1Fu) << 6) |
                   ((uint32_t)cursor[1] & 0x3Fu);
            cursor += 2;
        } else if ((c & 0xF0u) == 0xE0u && cursor[1] != '\0' &&
                   cursor[2] != '\0') {
            code = ((uint32_t)(c & 0x0Fu) << 12) |
                   (((uint32_t)cursor[1] & 0x3Fu) << 6) |
                   ((uint32_t)cursor[2] & 0x3Fu);
            cursor += 3;
        } else if ((c & 0xF8u) == 0xF0u && cursor[1] != '\0' &&
                   cursor[2] != '\0' && cursor[3] != '\0') {
            cursor += 4;
            return 1;
        } else {
            cursor++;
            return 1;
        }
        if (code < 0x80u || code == 0x20ACu || qw_pdfw_winansi(code) != 0 ||
            (code >= 0xA0u && code <= 0xFFu)) {
            continue;
        }
        return 1;
    }
    return 0;
}

/* Strict UTF-8 decode for the positioned dialect: rejects overlong forms,
 * surrogates, truncated sequences and out-of-range scalars. */
static int qw_pdfw_utf8_next(const unsigned char *text, size_t remaining,
                             uint32_t *out_code, size_t *out_length) {
    unsigned char c;
    uint32_t code;
    size_t length;
    if (remaining == 0u) {
        return 0;
    }
    c = text[0];
    if (c < 0x80u) {
        code = c;
        length = 1u;
    } else if (c >= 0xC2u && c <= 0xDFu) {
        if (remaining < 2u || (text[1] & 0xC0u) != 0x80u) {
            return 0;
        }
        code = ((uint32_t)(c & 0x1Fu) << 6) | ((uint32_t)text[1] & 0x3Fu);
        length = 2u;
    } else if (c >= 0xE0u && c <= 0xEFu) {
        if (remaining < 3u || (text[1] & 0xC0u) != 0x80u ||
            (text[2] & 0xC0u) != 0x80u) {
            return 0;
        }
        code = ((uint32_t)(c & 0x0Fu) << 12) |
               (((uint32_t)text[1] & 0x3Fu) << 6) |
               ((uint32_t)text[2] & 0x3Fu);
        if (code < 0x800u || (code >= 0xD800u && code <= 0xDFFFu)) {
            return 0;
        }
        length = 3u;
    } else if (c >= 0xF0u && c <= 0xF4u) {
        if (remaining < 4u || (text[1] & 0xC0u) != 0x80u ||
            (text[2] & 0xC0u) != 0x80u || (text[3] & 0xC0u) != 0x80u) {
            return 0;
        }
        code = ((uint32_t)(c & 0x07u) << 18) |
               (((uint32_t)text[1] & 0x3Fu) << 12) |
               (((uint32_t)text[2] & 0x3Fu) << 6) |
               ((uint32_t)text[3] & 0x3Fu);
        if (code < 0x10000u || code > 0x10FFFFu) {
            return 0;
        }
        length = 4u;
    } else {
        return 0;
    }
    *out_code = code;
    *out_length = length;
    return 1;
}

/*
 * Positioned output must not substitute or drop characters. Verify that every
 * scalar has a real glyph in the embedded face selected for this string
 * (WinAnsi + NotoSans for Latin text, NotoSansSC for text with any character
 * outside WinAnsi). Returns 1 when the whole string is representable.
 */
QW_PDF_WRITE_LOCAL int qw_pdfw_positioned_text_check(const char *text,
                                                     size_t size,
                                                     int *out_use_cjk,
                                                     uint32_t *out_bad) {
    const unsigned char *bytes = (const unsigned char *)text;
    size_t consumed = 0u;
    int use_cjk;
    if (out_use_cjk != NULL) {
        *out_use_cjk = 0;
    }
    if (out_bad != NULL) {
        *out_bad = 0u;
    }
    if (text == NULL) {
        return size == 0u;
    }
    use_cjk = qw_pdfw_needs_cjk(text, size);
    while (consumed < size) {
        uint32_t code = 0u;
        size_t length = 0u;
        if (!qw_pdfw_utf8_next(bytes + consumed, size - consumed, &code,
                               &length)) {
            if (out_bad != NULL) {
                *out_bad = 0u;
            }
            return 0;
        }
        if (code == 0u) {
            if (out_bad != NULL) {
                *out_bad = 0u;
            }
            return 0;
        }
        if (use_cjk) {
            if (qw_pdfw_cjk_font == NULL ||
                qw_pdf_font_gid(qw_pdfw_cjk_font, code) == 0u) {
                if (out_bad != NULL) {
                    *out_bad = code;
                }
                return 0;
            }
        } else {
            if (qw_pdfw_winansi_code(code) < 0 ||
                qw_pdfw_embedded_font == NULL ||
                qw_pdf_font_gid(qw_pdfw_embedded_font, code) == 0u) {
                if (out_bad != NULL) {
                    *out_bad = code;
                }
                return 0;
            }
        }
        consumed += length;
    }
    if (out_use_cjk != NULL) {
        *out_use_cjk = use_cjk;
    }
    return 1;
}

QW_PDF_WRITE_LOCAL double qw_pdfw_positioned_text_width(const char *text,
                                                        size_t size,
                                                        double font_size) {
    return qw_pdfw_measure(text, size, font_size, 0u, 0);
}

QW_PDF_WRITE_LOCAL void qw_pdfw_collect_positioned_text(const char *text,
                                                        QwPdfWGlyphs *latin,
                                                        QwPdfWGlyphs *cjk) {
    if (text == NULL || text[0] == '\0') {
        return;
    }
    if (qw_pdfw_text_needs_cjk(text)) {
        if (cjk != NULL) {
            qw_pdfw_collect_cjk_text(text, cjk);
        }
    } else if (latin != NULL) {
        qw_pdfw_collect_text(text, latin);
    }
}

/* Writes a UTF-16BE hex string for the UniGB-UTF16-H CMap. */
static void qw_pdfw_utf16(QwBuffer *out, const char *text, size_t size) {
    static const char hex[] = "0123456789ABCDEF";
    const unsigned char *cursor = (const unsigned char *)text;
    size_t consumed = 0u;
    qw_buffer_append_byte(out, '<');
    while (cursor != NULL && *cursor != '\0' && consumed < size) {
        unsigned char c = *cursor;
        uint32_t code;
        size_t length;
        if (c < 0x80u) {
            code = c;
            length = 1u;
        } else if ((c & 0xE0u) == 0xC0u && cursor[1] != '\0') {
            code = ((uint32_t)(c & 0x1Fu) << 6) |
                   ((uint32_t)cursor[1] & 0x3Fu);
            length = 2u;
        } else if ((c & 0xF0u) == 0xE0u && cursor[1] != '\0' &&
                   cursor[2] != '\0') {
            code = ((uint32_t)(c & 0x0Fu) << 12) |
                   (((uint32_t)cursor[1] & 0x3Fu) << 6) |
                   ((uint32_t)cursor[2] & 0x3Fu);
            length = 3u;
        } else if ((c & 0xF8u) == 0xF0u && cursor[1] != '\0' &&
                   cursor[2] != '\0' && cursor[3] != '\0') {
            code = ((uint32_t)(c & 0x07u) << 18) |
                   (((uint32_t)cursor[1] & 0x3Fu) << 12) |
                   (((uint32_t)cursor[2] & 0x3Fu) << 6) |
                   ((uint32_t)cursor[3] & 0x3Fu);
            length = 4u;
        } else {
            code = 0xFFFDu;
            length = 1u;
        }
        if (code > 0xFFFFu) {
            code = 0xFFFDu; /* UniGB-UCS2-H has no surrogate code space. */
        }
        {
            qw_buffer_append_byte(out, hex[(code >> 12) & 0xFu]);
            qw_buffer_append_byte(out, hex[(code >> 8) & 0xFu]);
            qw_buffer_append_byte(out, hex[(code >> 4) & 0xFu]);
            qw_buffer_append_byte(out, hex[code & 0xFu]);
        }
        cursor += length;
        consumed += length;
    }
    qw_buffer_append_byte(out, '>');
}

/* Writes an Identity-H hex string: two-byte glyph ids from the embedded CJK
 * face. */
static void qw_pdfw_gids(QwBuffer *out, const char *text, size_t size) {
    static const char hex[] = "0123456789ABCDEF";
    const unsigned char *cursor = (const unsigned char *)text;
    size_t consumed = 0u;
    qw_buffer_append_byte(out, '<');
    while (cursor != NULL && *cursor != '\0' && consumed < size) {
        unsigned char c = *cursor;
        uint32_t code;
        size_t length;
        uint16_t gid = 0u;
        if (c < 0x80u) {
            code = c;
            length = 1u;
        } else if ((c & 0xE0u) == 0xC0u && cursor[1] != '\0') {
            code = ((uint32_t)(c & 0x1Fu) << 6) |
                   ((uint32_t)cursor[1] & 0x3Fu);
            length = 2u;
        } else if ((c & 0xF0u) == 0xE0u && cursor[1] != '\0' &&
                   cursor[2] != '\0') {
            code = ((uint32_t)(c & 0x0Fu) << 12) |
                   (((uint32_t)cursor[1] & 0x3Fu) << 6) |
                   ((uint32_t)cursor[2] & 0x3Fu);
            length = 3u;
        } else if ((c & 0xF8u) == 0xF0u && cursor[1] != '\0' &&
                   cursor[2] != '\0' && cursor[3] != '\0') {
            code = ((uint32_t)(c & 0x07u) << 18) |
                   (((uint32_t)cursor[1] & 0x3Fu) << 12) |
                   (((uint32_t)cursor[2] & 0x3Fu) << 6) |
                   ((uint32_t)cursor[3] & 0x3Fu);
            length = 4u;
        } else {
            code = 0xFFFDu;
            length = 1u;
        }
        if (qw_pdfw_cjk_font != NULL) {
            gid = qw_pdf_font_gid(qw_pdfw_cjk_font, code);
            if (gid != 0u && qw_pdfw_cjk_subset != NULL) {
                gid = qw_pdfw_cjk_subset->map[gid];
            }
        }
        qw_buffer_append_byte(out, hex[(gid >> 12) & 0xFu]);
        qw_buffer_append_byte(out, hex[(gid >> 8) & 0xFu]);
        qw_buffer_append_byte(out, hex[(gid >> 4) & 0xFu]);
        qw_buffer_append_byte(out, hex[gid & 0xFu]);
        cursor += length;
        consumed += length;
    }
    qw_buffer_append_byte(out, '>');
}

/* Escapes UTF-8 into a WinAnsi PDF literal string; unsupported code points
 * become '?' and set *lossy. */
QW_PDF_WRITE_LOCAL int qw_pdfw_string(QwBuffer *out, const char *text, int *lossy) {
    const unsigned char *cursor = (const unsigned char *)text;
    qw_buffer_append_byte(out, '(');
    while (cursor != NULL && *cursor != '\0') {
        unsigned char c = *cursor;
        if (c < 0x80u) {
            if (c == '(' || c == ')' || c == '\\') {
                qw_buffer_append_byte(out, '\\');
            }
            qw_buffer_append_byte(out, (char)c);
            cursor++;
            continue;
        }
        if ((c & 0xE0u) == 0xC0u) {
            uint32_t code = ((uint32_t)(c & 0x1Fu) << 6) |
                            ((uint32_t)cursor[1] & 0x3Fu);
            if (code >= 0xA0u && code <= 0xFFu) {
                qw_buffer_append_byte(out, (char)code);
            } else if (qw_pdfw_winansi(code) != 0) {
                qw_buffer_append_byte(out, (char)qw_pdfw_winansi(code));
            } else {
                qw_buffer_append_byte(out, '?');
                if (lossy != NULL) {
                    *lossy = 1;
                }
            }
            cursor += 2;
            continue;
        }
        if ((c & 0xF0u) == 0xE0u) {
            uint32_t code = ((uint32_t)(c & 0x0Fu) << 12) |
                            (((uint32_t)cursor[1] & 0x3Fu) << 6) |
                            ((uint32_t)cursor[2] & 0x3Fu);
            int mapped = qw_pdfw_winansi(code);
            if (mapped != 0) {
                qw_buffer_append_byte(out, (char)mapped);
            } else if (code >= 0xA0u && code <= 0xFFu) {
                qw_buffer_append_byte(out, (char)code);
            } else {
                qw_buffer_append_byte(out, '?');
                if (lossy != NULL) {
                    *lossy = 1;
                }
            }
            cursor += 3;
            continue;
        } else if ((c & 0xF8u) == 0xF0u) {
            cursor += 4;
        } else {
            cursor++;
        }
        qw_buffer_append_byte(out, '?');
        if (lossy != NULL) {
            *lossy = 1;
        }
    }
    return qw_buffer_append_byte(out, ')');
}

/* --------------------------------------------------------------- pages --- */

static QwPdfWPage *qw_pdfw_current(QwPdfWriter *writer) {
    if (writer->page_count == 0) {
        return NULL;
    }
    return &writer->pages[writer->page_count - 1u];
}

QW_PDF_WRITE_LOCAL int qw_pdfw_new_page(QwPdfWriter *writer) {
    QwPdfWPage *grown;
    if (writer->page_count >= QW_PDFW_MAX_PAGES) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    grown = (QwPdfWPage *)qw_arena_alloc(
        writer->arena, (writer->page_count + 1u) * sizeof(QwPdfWPage),
        sizeof(void *));
    if (grown == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    if (writer->pages != NULL && writer->page_count > 0) {
        memcpy(grown, writer->pages,
               writer->page_count * sizeof(QwPdfWPage));
    }
    memset(&grown[writer->page_count], 0, sizeof(QwPdfWPage));
    grown[writer->page_count].width = QW_PDFW_PAGE_WIDTH;
    grown[writer->page_count].height = QW_PDFW_PAGE_HEIGHT;
    qw_buffer_init(&grown[writer->page_count].content);
    writer->pages = grown;
    writer->page_count++;
    writer->cursor_x = QW_PDFW_MARGIN;
    writer->cursor_y = QW_PDFW_MARGIN;
    return QW_STATUS_OK;
}

static int qw_pdfw_ensure_page(QwPdfWriter *writer) {
    if (writer->page_count == 0) {
        return qw_pdfw_new_page(writer);
    }
    return QW_STATUS_OK;
}

static double qw_pdfw_line_height(double font_size) {
    return font_size * 1.35;
}

static void qw_pdfw_add_link(QwPdfWriter *writer, double x0, double y0,
                             double x1, double y1, const char *uri) {
    QwPdfWPage *page = qw_pdfw_current(writer);
    QwPdfWLink *grown;
    if (page == NULL || uri == NULL || uri[0] == '\0') {
        return;
    }
    grown = (QwPdfWLink *)qw_arena_alloc(
        writer->arena, (page->link_count + 1u) * sizeof(QwPdfWLink),
        sizeof(void *));
    if (grown == NULL) {
        return;
    }
    if (page->links != NULL && page->link_count > 0) {
        memcpy(grown, page->links, page->link_count * sizeof(QwPdfWLink));
    }
    grown[page->link_count].x0 = x0;
    grown[page->link_count].y0 = y0;
    grown[page->link_count].x1 = x1;
    grown[page->link_count].y1 = y1;
    grown[page->link_count].uri = qw_arena_strdup(writer->arena, uri);
    page->links = grown;
    page->link_count++;
}

static int qw_pdfw_text_at_height(QwPdfWriter *writer, double x,
                                  double y_from_top, double page_height,
                                  const char *text, size_t size,
                                  double font_size, uint32_t flags, int code,
                                  const char *href) {
    QwPdfWPage *page = qw_pdfw_current(writer);
    QwBuffer encoded;
    double width;
    int lossy = 0;
    int use_cjk = qw_pdfw_needs_cjk(text, size);
    int font = use_cjk ? 8
                       : (qw_pdfw_embedded_font != NULL
                              ? 7
                              : qw_pdfw_font_for(flags, code));
    if (page == NULL) {
        return QW_STATUS_ERR_INTERNAL;
    }
    width = qw_pdfw_measure(text, size, font_size, flags, code);
    if (width <= 0) {
        return QW_STATUS_OK;
    }
    qw_buffer_init(&encoded);
    {
        char *copy = qw_arena_strndup(writer->arena, text, size);
        int glyph_lossy = 0;
        const QwPdfFont *face = use_cjk ? qw_pdfw_cjk_font
                                        : qw_pdfw_embedded_font;
        if (copy == NULL) {
            qw_buffer_free(&encoded);
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        if (face != NULL) {
            char *sanitized = qw_pdfw_sanitize_text(writer->arena, copy, size,
                                                    face, &glyph_lossy);
            if (sanitized != NULL) {
                copy = sanitized;
            }
        }
        if (glyph_lossy && writer->report != NULL && !writer->warned_glyph) {
            writer->warned_glyph = 1;
            qw_report_add_warning(
                writer->report, "pdf/glyph_substitution",
                "characters without a glyph in the embedded font were written "
                "as '?'",
                NULL);
        }
        qw_pdfw_printf(&page->content, "BT /%s %.2f Tf %.2f %.2f Td ",
                        qw_pdfw_font_resources[font], font_size, x,
                        page_height - y_from_top);
        if (use_cjk && qw_pdfw_cjk_font != NULL) {
            qw_pdfw_gids(&page->content, copy, size);
        } else if (use_cjk) {
            qw_pdfw_utf16(&page->content, copy, size);
        } else {
            qw_pdfw_string(&page->content, copy, &lossy);
        }
        qw_pdfw_puts(&page->content, " Tj ET\n");
    }
    if (flags & QW_STYLE_UNDERLINE) {
        qw_pdfw_printf(&page->content,
                       "q 0 0 0 rg %.2f %.2f %.2f 1 re f Q\n", x,
                       page_height - y_from_top - 1.5, width);
    }
    if (flags & QW_STYLE_STRIKETHROUGH) {
        qw_pdfw_printf(&page->content,
                       "q 0 0 0 rg %.2f %.2f %.2f 1 re f Q\n", x,
                       page_height - y_from_top -
                           font_size * 0.3,
                       width);
    }
    if (href != NULL && href[0] != '\0') {
        qw_pdfw_add_link(writer, x, y_from_top - font_size * 0.25,
                         x + width, y_from_top + font_size * 0.85, href);
    }
    qw_buffer_free(&encoded);
    if (use_cjk && qw_pdfw_cjk_font == NULL && writer->report != NULL) {
        qw_report_add_warning(
            writer->report, "pdf/cjk_font_substitution",
            "CJK text uses the standard STSong-Light CID font; no font is embedded",
            NULL);
    }
    if (lossy && writer->report != NULL) {
        qw_report_add_warning(writer->report, "pdf/winansi_substitution",
                              "characters outside WinAnsi were written as '?'",
                              NULL);
    }
    (void)size;
    return QW_STATUS_OK;
}

/* Flow pages are A4 (842pt high), and the Flow layout has always treated
 * y_from_top against that constant. Keep that exact conversion here so the
 * default writer output is unchanged even on auto-sized figure pages. */
static int qw_pdfw_text_at(QwPdfWriter *writer, double x, double y_from_top,
                           const char *text, size_t size, double font_size,
                           uint32_t flags, int code, const char *href) {
    return qw_pdfw_text_at_height(writer, x, y_from_top, QW_PDFW_PAGE_HEIGHT,
                                  text, size, font_size, flags, code, href);
}

/*
 * Draws one positioned line of text in PDF user space (origin bottom-left,
 * y up). The Flow path passes top-down coordinates through qw_pdfw_text_at;
 * positioned output works directly with the baseline and only needs the
 * page's real height for the conversion.
 */
QW_PDF_WRITE_LOCAL int qw_pdfw_draw_positioned_text(QwPdfWriter *writer,
                                                    double x,
                                                    double baseline_y,
                                                    const char *text,
                                                    size_t size,
                                                    double font_size) {
    QwPdfWPage *page = qw_pdfw_current(writer);
    if (page == NULL) {
        return QW_STATUS_ERR_INTERNAL;
    }
    return qw_pdfw_text_at_height(writer, x, page->height - baseline_y,
                                  page->height, text, size, font_size, 0u, 0,
                                  NULL);
}

/* Word-wrapped inline runs. */
static int qw_pdfw_paragraph(QwPdfWriter *writer, double x, double *y,
                             double right, const QwRun *runs, size_t count,
                             double font_size, uint32_t base_flags, int code,
                             int hanging) {
    size_t line_has_text = 0;
    double line_start_x = x;
    size_t i;
    if (qw_pdfw_ensure_page(writer) != QW_STATUS_OK) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    /* A paragraph always starts at the caller's x. The previous paragraph
     * leaves cursor_x at its own line start (and other blocks leave whatever
     * they last measured), so relying on the stale value made the first list
     * body line start at the page margin while continuation lines used the
     * hanging indent. */
    writer->cursor_x = x;
    writer->cursor_y = *y;
    for (i = 0; i < count; i++) {
        const QwRun *run = &runs[i];
        const char *text = run->text != NULL ? run->text : "";
        uint32_t flags = run->style.flags | base_flags;
        size_t position = 0;
        while (text[position] != '\0') {
            size_t start = position;
            size_t end;
            double space_width = font_size * 0.278;
            while (text[position] != '\0' && text[position] != ' ' &&
                   text[position] != '\n') {
                position++;
            }
            end = position;
            if (end > start) {
                double word_width = qw_pdfw_measure(text + start, end - start,
                                                    font_size, flags, code);
                double advance = line_has_text ? space_width : 0.0;
                if (line_has_text &&
                    writer->cursor_x + advance + word_width > right) {
                    *y += qw_pdfw_line_height(font_size);
                    writer->cursor_x = line_start_x;
                    line_has_text = 0;
                    advance = 0.0;
                }
                if (line_has_text && advance > 0) {
                    writer->cursor_x += advance;
                }
                if (writer->cursor_y + qw_pdfw_line_height(font_size) >
                    QW_PDFW_PAGE_HEIGHT - QW_PDFW_MARGIN) {
                    if (qw_pdfw_new_page(writer) != QW_STATUS_OK) {
                        return QW_STATUS_ERR_OUT_OF_MEMORY;
                    }
                    *y = writer->cursor_y;
                    writer->cursor_x = line_start_x;
                    line_has_text = 0;
                }
                if (qw_pdfw_text_at(writer, writer->cursor_x, *y,
                                    text + start, end - start, font_size,
                                    flags, code,
                                    run->href) != QW_STATUS_OK) {
                    return QW_STATUS_ERR_OUT_OF_MEMORY;
                }
                writer->cursor_x += word_width;
                line_has_text++;
            }
            if (text[position] == '\n') {
                *y += qw_pdfw_line_height(font_size);
                writer->cursor_x = line_start_x;
                line_has_text = 0;
                position++;
                continue;
            }
            if (text[position] == ' ') {
                if (line_has_text) {
                    qw_pdfw_text_at(writer, writer->cursor_x, *y, " ", 1,
                                    font_size, flags, code, NULL);
                    writer->cursor_x += space_width;
                }
                position++;
            }
        }
    }
    (void)hanging;
    if (line_has_text) {
        *y += qw_pdfw_line_height(font_size);
        writer->cursor_x = line_start_x;
    } else if (writer->cursor_x > line_start_x) {
        writer->cursor_y = *y;
    }
    writer->cursor_y = *y;
    return QW_STATUS_OK;
}

static int qw_pdfw_rule(QwPdfWriter *writer, double y) {
    return qw_pdfw_printf(&qw_pdfw_current(writer)->content,
                          "q 0.5 w 0 0 0 RG %.2f %.2f m %.2f %.2f l S Q\n",
                          QW_PDFW_MARGIN, QW_PDFW_PAGE_HEIGHT - y,
                          QW_PDFW_PAGE_WIDTH - QW_PDFW_MARGIN,
                          QW_PDFW_PAGE_HEIGHT - y);
}

static int qw_pdfw_table(QwPdfWriter *writer, const QwBlock *block, double *y) {
    double table_width = QW_PDFW_PAGE_WIDTH - 2.0 * QW_PDFW_MARGIN;
    double column_width =
        block->table.column_count > 0
            ? table_width / (double)block->table.column_count
            : table_width;
    size_t row;
    double font_size = 9.5;
    if (block->table.row_count == 0 || block->table.column_count == 0) {
        return QW_STATUS_OK;
    }
    for (row = 0; row < block->table.row_count; row++) {
        double row_top = *y;
        size_t column;
        double row_height = qw_pdfw_line_height(font_size) + 4.0;
        size_t cell_index;
        for (cell_index = 0; cell_index < block->table.cell_count;
             cell_index++) {
            const QwCell *cell = &block->table.cells[cell_index];
            size_t lines = 1;
            const char *text;
            if (cell->row != row) {
                continue;
            }
            text = cell->text != NULL
                       ? cell->text
                       : (cell->run_count > 0 && cell->runs[0].text != NULL
                              ? cell->runs[0].text
                              : "");
            {
                double width = qw_pdfw_measure(text, strlen(text), font_size,
                                               cell->is_header ? QW_STYLE_BOLD
                                                               : 0,
                                               0);
                if (width > column_width - 8.0) {
                    lines = (size_t)(width / (column_width - 8.0)) + 1u;
                }
            }
            if (1.0 + (double)lines * qw_pdfw_line_height(font_size) + 4.0 >
                row_height) {
                row_height =
                    (double)lines * qw_pdfw_line_height(font_size) + 4.0;
            }
        }
        if (writer->cursor_y + row_height >
            QW_PDFW_PAGE_HEIGHT - QW_PDFW_MARGIN) {
            if (qw_pdfw_new_page(writer) != QW_STATUS_OK) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            *y = writer->cursor_y;
            row_top = *y;
        }
        for (cell_index = 0; cell_index < block->table.cell_count;
             cell_index++) {
            const QwCell *cell = &block->table.cells[cell_index];
            const char *text;
            double cell_x;
            if (cell->row != row) {
                continue;
            }
            cell_x = QW_PDFW_MARGIN + (double)cell->column * column_width;
            text = cell->text != NULL
                       ? cell->text
                       : (cell->run_count > 0 && cell->runs[0].text != NULL
                              ? cell->runs[0].text
                              : "");
            if (qw_pdfw_text_at(writer, cell_x + 4.0,
                                row_top + qw_pdfw_line_height(font_size) - 2.0,
                                text, strlen(text), font_size,
                                cell->is_header ? QW_STYLE_BOLD : 0, 0,
                                NULL) != QW_STATUS_OK) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
        }
        /* Grid: horizontal row separator and vertical column separators. */
        if (qw_pdfw_printf(&qw_pdfw_current(writer)->content,
                           "q 0.5 w 0.4 0.4 0.4 RG %.2f %.2f m %.2f %.2f l S "
                           "%.2f %.2f m %.2f %.2f l S Q\n",
                           QW_PDFW_MARGIN,
                           QW_PDFW_PAGE_HEIGHT - (row_top + row_height),
                           QW_PDFW_PAGE_WIDTH - QW_PDFW_MARGIN,
                           QW_PDFW_PAGE_HEIGHT - (row_top + row_height),
                           QW_PDFW_MARGIN, QW_PDFW_PAGE_HEIGHT - row_top,
                           QW_PDFW_MARGIN,
                           QW_PDFW_PAGE_HEIGHT - (row_top + row_height)) !=
            QW_STATUS_OK) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        for (column = 1; column < block->table.column_count; column++) {
            double line_x = QW_PDFW_MARGIN + (double)column * column_width;
            qw_pdfw_printf(&qw_pdfw_current(writer)->content,
                           "q 0.5 w 0.4 0.4 0.4 RG %.2f %.2f m %.2f %.2f l S "
                           "Q\n",
                           line_x, QW_PDFW_PAGE_HEIGHT - row_top, line_x,
                           QW_PDFW_PAGE_HEIGHT - (row_top + row_height));
        }
        *y += row_height;
        writer->cursor_y = *y;
    }
    *y += 6.0;
    writer->cursor_y = *y;
    return QW_STATUS_OK;
}

static int qw_pdfw_figure(QwPdfWriter *writer, const QwBlock *block,
                          double *y) {
    double max_width = QW_PDFW_PAGE_WIDTH - 2.0 * QW_PDFW_MARGIN;
    double max_height = 300.0;
    double width = 120.0;
    double height = 120.0;
    double x = QW_PDFW_MARGIN;
    const QwImage *image = &block->figure.image;
    long image_id = qw_pdfw_add_image(writer, image);
    if (image_id >= 0) {
        const QwPdfWImage *decoded = &writer->images[image_id];
        double scale_x;
        double scale_y;
        double scale;
        QwPdfWPage *page = qw_pdfw_current(writer);
        width = decoded->width > 0u ? (double)decoded->width : 320.0;
        height = decoded->height > 0u ? (double)decoded->height : 200.0;
        if (page != NULL && page->content.size == 0u &&
            writer->page_count == 1u) {
            /* An image that opens the document gets a page sized to itself. */
            page->width = width;
            page->height = height;
            if (qw_pdfw_page_add_image(page, writer->arena,
                                       (size_t)image_id) != QW_STATUS_OK) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            qw_pdfw_printf(&page->content,
                           "q %.2f 0 0 %.2f 0 0 cm /Im%ld Do Q\n", width,
                           height, image_id + 1);
            *y = page->height;
            writer->cursor_y = *y;
            return QW_STATUS_OK;
        }
        scale_x = max_width / width;
        scale_y = max_height / height;
        scale = scale_x < scale_y ? scale_x : scale_y;
        if (scale > 1.0) {
            scale = 1.0;
        }
        width *= scale;
        height *= scale;
        if (writer->cursor_y + height > QW_PDFW_PAGE_HEIGHT - QW_PDFW_MARGIN) {
            if (qw_pdfw_new_page(writer) != QW_STATUS_OK) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            *y = writer->cursor_y;
        }
        if (qw_pdfw_page_add_image(qw_pdfw_current(writer), writer->arena,
                                   (size_t)image_id) != QW_STATUS_OK) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        qw_pdfw_printf(&qw_pdfw_current(writer)->content,
                       "q %.2f 0 0 %.2f %.2f %.2f cm /Im%ld Do Q\n", width,
                       height, x, QW_PDFW_PAGE_HEIGHT - *y - height,
                       image_id + 1);
        *y += height + 8.0;
        writer->cursor_y = *y;
        return QW_STATUS_OK;
    }
    if (image->data != NULL && image->size > 0) {
        if (writer->report != NULL && !writer->warned_image) {
            writer->warned_image = 1;
            qw_report_add_warning(
                writer->report, "pdf/image_not_embedded",
                "the image encoding is not supported; a placeholder is drawn",
                NULL);
        }
    }
    if (writer->cursor_y + height > QW_PDFW_PAGE_HEIGHT - QW_PDFW_MARGIN) {
        if (qw_pdfw_new_page(writer) != QW_STATUS_OK) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        *y = writer->cursor_y;
    }
    qw_pdfw_printf(&qw_pdfw_current(writer)->content,
                   "q 0.8 w 0.6 0.6 0.6 RG %.2f %.2f %.2f %.2f re S Q\n", x,
                   QW_PDFW_PAGE_HEIGHT - *y - height, width, height);
    if (qw_pdfw_text_at(writer, x + 8.0, *y + 18.0,
                        image->alt != NULL
                            ? image->alt
                            : (image->href != NULL ? image->href : "image"),
                        strlen(image->alt != NULL
                                   ? image->alt
                                   : (image->href != NULL ? image->href
                                                          : "image")),
                        10.0, 0, 0, NULL) != QW_STATUS_OK) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    *y += height + 8.0;
    writer->cursor_y = *y;
    return QW_STATUS_OK;
}

static int qw_pdfw_code(QwPdfWriter *writer, const QwBlock *block,
                        double *y) {
    double font_size = 9.0;
    double line_height = font_size * 1.25;
    double x = QW_PDFW_MARGIN + 12.0;
    double right = QW_PDFW_PAGE_WIDTH - QW_PDFW_MARGIN - 12.0;
    size_t i;
    for (i = 0; i < block->run_count; i++) {
        const char *text = block->runs[i].text != NULL ? block->runs[i].text
                                                       : "";
        const char *cursor = text;
        while (*cursor != '\0' || cursor == text) {
            const char *end = strchr(cursor, '\n');
            size_t length = end != NULL ? (size_t)(end - cursor)
                                        : strlen(cursor);
            if (writer->cursor_y + line_height >
                QW_PDFW_PAGE_HEIGHT - QW_PDFW_MARGIN) {
                if (qw_pdfw_new_page(writer) != QW_STATUS_OK) {
                    return QW_STATUS_ERR_OUT_OF_MEMORY;
                }
                *y = writer->cursor_y;
            }
            if (qw_pdfw_text_at(writer, x, *y + font_size, cursor, length,
                                font_size, 0, 1, NULL) != QW_STATUS_OK) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            *y += line_height;
            writer->cursor_y = *y;
            if (end == NULL) {
                break;
            }
            cursor = end + 1;
        }
    }
    *y += 4.0;
    writer->cursor_y = *y;
    (void)right;
    return QW_STATUS_OK;
}

/* --------------------------------------------------------------- blocks --- */

QW_PDF_WRITE_LOCAL int qw_pdfw_block(QwPdfWriter *writer, const QwBlock *block,
                         double *y) {
    double left = QW_PDFW_MARGIN;
    double right = QW_PDFW_PAGE_WIDTH - QW_PDFW_MARGIN;
    switch (block->kind) {
    case QW_BLOCK_HEADING: {
        int level = block->heading_level;
        double sizes[6] = {22.0, 18.0, 15.0, 13.0, 12.0, 11.0};
        double size_pt;
        if (level < 1) {
            level = 1;
        }
        if (level > 6) {
            level = 6;
        }
        size_pt = sizes[level - 1];
        *y += size_pt * 1.0;
        if (writer->cursor_y + size_pt * 2.0 >
            QW_PDFW_PAGE_HEIGHT - QW_PDFW_MARGIN) {
            if (qw_pdfw_new_page(writer) != QW_STATUS_OK) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            *y = writer->cursor_y;
        }
        if (qw_pdfw_paragraph(writer, left, y, right, block->runs,
                              block->run_count, size_pt, QW_STYLE_BOLD, 0,
                              0) != QW_STATUS_OK) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        *y += size_pt * 0.6;
        writer->cursor_y = *y;
        break;
    }
    case QW_BLOCK_PARAGRAPH:
    case QW_BLOCK_QUOTE:
        if (block->kind == QW_BLOCK_QUOTE) {
            left += 24.0;
            right -= 12.0;
            qw_pdfw_printf(&qw_pdfw_current(writer)->content,
                           "q 1.5 w 0.7 0.7 0.7 RG %.2f %.2f m %.2f %.2f l S "
                           "Q\n",
                           QW_PDFW_MARGIN, QW_PDFW_PAGE_HEIGHT - *y, 
                           QW_PDFW_MARGIN,
                           QW_PDFW_PAGE_HEIGHT - (*y + 12.0));
        }
        if (qw_pdfw_paragraph(writer, left, y, right, block->runs,
                              block->run_count, 11.0, 0, 0, 0) !=
            QW_STATUS_OK) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        *y += 4.0;
        writer->cursor_y = *y;
        break;
    case QW_BLOCK_LIST: {
        size_t level = block->list.level > 0 ? block->list.level : 1;
        char marker[32];
        left += (double)(level - 1u) * 18.0;
        if (block->list.kind == QW_LIST_ORDERED) {
            snprintf(marker, sizeof(marker), "%lu.",
                     (unsigned long)(block->list.ordinal > 0
                                         ? block->list.ordinal
                                         : 1));
        } else {
            snprintf(marker, sizeof(marker), "\xE2\x80\xA2");
        }
        /* Keep the marker with the first body line: reserve the line (and
         * break the page before drawing anything) exactly as the paragraph
         * does. The marker baseline is the same top-down y the paragraph
         * uses for the first body line. */
        writer->cursor_y = *y;
        if (writer->cursor_y + qw_pdfw_line_height(11.0) >
            QW_PDFW_PAGE_HEIGHT - QW_PDFW_MARGIN) {
            if (qw_pdfw_new_page(writer) != QW_STATUS_OK) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            *y = writer->cursor_y;
        }
        if (qw_pdfw_text_at(writer, left, *y, marker, strlen(marker),
                            11.0, 0, 0, NULL) != QW_STATUS_OK) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        if (qw_pdfw_paragraph(writer, left + 16.0, y, right, block->runs,
                              block->run_count, 11.0, 0, 0, 1) !=
            QW_STATUS_OK) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        *y += 2.0;
        writer->cursor_y = *y;
        break;
    }
    case QW_BLOCK_TABLE:
        if (qw_pdfw_table(writer, block, y) != QW_STATUS_OK) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        break;
    case QW_BLOCK_CODE:
        if (qw_pdfw_code(writer, block, y) != QW_STATUS_OK) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        break;
    case QW_BLOCK_FIGURE:
        if (qw_pdfw_figure(writer, block, y) != QW_STATUS_OK) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        break;
    case QW_BLOCK_HR:
        if (writer->cursor_y + 12.0 >
            QW_PDFW_PAGE_HEIGHT - QW_PDFW_MARGIN) {
            if (qw_pdfw_new_page(writer) != QW_STATUS_OK) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            *y = writer->cursor_y;
        }
        if (qw_pdfw_rule(writer, *y + 6.0) != QW_STATUS_OK) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        *y += 16.0;
        writer->cursor_y = *y;
        break;
    case QW_BLOCK_PAGE_BREAK:
        if (qw_pdfw_new_page(writer) != QW_STATUS_OK) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        *y = writer->cursor_y;
        break;
    default:
        break;
    }
    return QW_STATUS_OK;
}
