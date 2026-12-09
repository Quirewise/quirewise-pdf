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

extern const unsigned char qw_pdf_embedded_font_bytes[];
extern const unsigned long qw_pdf_embedded_font_size;
extern const unsigned char qw_pdf_cjk_font_bytes[];
extern const unsigned long qw_pdf_cjk_font_size;
extern const unsigned char qw_pdf_srgb_icc_bytes[];
extern const unsigned long qw_pdf_srgb_icc_size;

/* The embedded faces are process-global only for measuring; writes are not
 * re-entrant across threads in the current core anyway. */
static QwPdfFont *qw_pdfw_embedded_font;
static QwPdfFont *qw_pdfw_cjk_font;
static QwPdfFontSubset *qw_pdfw_cjk_subset;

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

#define QW_PDFW_PAGE_WIDTH 595.0
#define QW_PDFW_PAGE_HEIGHT 842.0
#define QW_PDFW_MARGIN 72.0
#define QW_PDFW_MAX_PAGES 4096u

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

typedef struct QwPdfWLink {
    double x0;
    double y0;
    double x1;
    double y1;
    char *uri;
} QwPdfWLink;

typedef struct QwPdfWPage {
    QwBuffer content;
    QwPdfWLink *links;
    size_t link_count;
    size_t *image_ids;
    size_t image_count;
    double width;  /* page box in points */
    double height;
} QwPdfWPage;

typedef struct QwPdfWImage {
    uint8_t *data;
    size_t size;
    unsigned width;
    unsigned height;
    int jpeg;       /* 1 = DCTDecode, 0 = raw RGB */
    int ccitt;      /* 1 = CCITTFaxDecode (1-bit image) */
    int jbig2;      /* 1 = JBIG2Decode (1-bit image) */
    int components; /* JPEG components: 1 gray, 3 RGB, 4 CMYK */
    int cmyk;       /* JPEG with four components (DeviceCMYK) */
    int bits;       /* 8 (default) or 16 (lossless PNG samples) */
} QwPdfWImage;

typedef struct QwPdfWriter {
    QwArena *arena;
    QwReport *report;
    QwPdfWPage *pages;
    size_t page_count;
    QwPdfWImage *images;
    size_t image_count;
    double cursor_x;
    double cursor_y;
    int warned_image;
    int warned_glyph;
    int pdfa;
} QwPdfWriter;

/* ---------------------------------------------------------- base fonts --- */

static const char *const qw_pdfw_font_resources[] = {"F1", "F2", "F3",
                                                     "F4", "F5", "F6", "F7",
                                                     "F8", "F9"};
static const char *const qw_pdfw_font_basenames[] = {
    "Helvetica", "Helvetica-Bold", "Helvetica-Oblique",
    "Helvetica-BoldOblique", "Courier", "Courier-Bold", "STSong-Light",
    "NotoSans"};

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

static int qw_pdfw_winansi(uint32_t code);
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

static int qw_pdfw_puts(QwBuffer *out, const char *text) {
    return qw_buffer_append(out, text, strlen(text));
}

static int qw_pdfw_printf(QwBuffer *out, const char *format, ...) {
    char buffer[1024];
    va_list args;
    va_start(args, format);
    vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    return qw_pdfw_puts(out, buffer);
}

static int qw_pdfw_winansi(uint32_t code) {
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

static QwPdfFont *qw_pdfw_load_embedded_font(void) {
    return qw_pdfw_load_font_bytes(qw_pdf_embedded_font_bytes,
                                   qw_pdf_embedded_font_size);
}

static QwPdfFont *qw_pdfw_load_cjk_font(void) {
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

typedef struct QwPdfWGlyphs {
    uint16_t *gids;
    unsigned int *codepoints;
    size_t count;
    size_t capacity;
} QwPdfWGlyphs;

static void qw_pdfw_glyphs_free(QwPdfWGlyphs *glyphs) {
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

static int qw_pdfw_flow_has_cjk(const QwFlowView *flow) {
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

static void qw_pdfw_add_glyph(QwPdfWGlyphs *glyphs, uint16_t gid,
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

static void qw_pdfw_collect_cjk_flow(const QwFlowView *flow,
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

static void qw_pdfw_collect_flow(const QwFlowView *flow, QwPdfWGlyphs *glyphs) {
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
static int qw_pdfw_string(QwBuffer *out, const char *text, int *lossy) {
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

/* -------------------------------------------------------------- images --- */

static unsigned qw_pdfw_be32(const uint8_t *p) {
    return ((unsigned)p[0] << 24) | ((unsigned)p[1] << 16) |
           ((unsigned)p[2] << 8) | p[3];
}

static unsigned qw_pdfw_be16(const uint8_t *p) {
    return ((unsigned)p[0] << 8) | p[1];
}

static int qw_pdfw_png_unfilter(const uint8_t *raw, size_t raw_size,
                                size_t stride, size_t height, int bpp,
                                uint8_t *out) {
    size_t row_size = stride + 1u;
    size_t y;
    if (raw_size < row_size * height) {
        return 0;
    }
    for (y = 0; y < height; y++) {
        const uint8_t *source = raw + y * row_size;
        uint8_t *target = out + y * stride;
        uint8_t filter = source[0];
        size_t x;
        for (x = 0; x < stride; x++) {
            unsigned left = x >= (size_t)bpp
                                ? target[x - (size_t)bpp]
                                : 0u;
            unsigned up = y > 0 ? out[(y - 1u) * stride + x] : 0u;
            unsigned up_left =
                (y > 0 && x >= (size_t)bpp)
                    ? out[(y - 1u) * stride + x - (size_t)bpp]
                    : 0u;
            unsigned value = source[1u + x];
            switch (filter) {
            case 0:
                break;
            case 1:
                value += left;
                break;
            case 2:
                value += up;
                break;
            case 3:
                value += (left + up) / 2u;
                break;
            case 4: {
                int p = (int)left + (int)up - (int)up_left;
                int pa = p - (int)left;
                int pb = p - (int)up;
                int pc = p - (int)up_left;
                if (pa < 0) pa = -pa;
                if (pb < 0) pb = -pb;
                if (pc < 0) pc = -pc;
                if (pa <= pb && pa <= pc) {
                    value += left;
                } else if (pb <= pc) {
                    value += up;
                } else {
                    value += up_left;
                }
                break;
            }
            default:
                return 0;
            }
            target[x] = (uint8_t)value;
        }
    }
    return 1;
}

static int qw_pdfw_png_bilevel(QwArena *arena, const uint8_t *samples,
                               int color_type, int channels, unsigned width,
                               unsigned height, int allow_jbig2,
                               QwPdfWImage *out) {
    size_t pixels = (size_t)width * (size_t)height;
    size_t stride = qwccitt_row_bytes(width);
    size_t packed_size = stride * (size_t)height;
    uint8_t *packed;
    uint8_t *ccitt = NULL;
    size_t ccitt_size = 0u;
    uint8_t *jbig2 = NULL;
    size_t jbig2_size = 0u;
    unsigned x;
    unsigned y;
    if (width == 0u || height == 0u) {
        return 0;
    }
    for (y = 0; y < height; y++) {
        for (x = 0; x < width; x++) {
            const uint8_t *pixel =
                samples + ((size_t)y * width + x) * (size_t)channels;
            unsigned value = pixel[0];
            int c;
            if (value != 0u && value != 255u) {
                return 0;
            }
            for (c = 1; c < channels; c++) {
                if (pixel[c] != (uint8_t)value) {
                    return 0;
                }
            }
        }
    }
    (void)color_type;
    packed = (uint8_t *)qw_arena_zalloc(arena, packed_size, 1);
    if (packed == NULL) {
        return 0;
    }
    for (y = 0; y < height; y++) {
        for (x = 0; x < width; x++) {
            if (samples[((size_t)y * width + x) * (size_t)channels] == 0u) {
                packed[(size_t)y * stride + (size_t)x / 8u] |=
                    (uint8_t)(0x80u >> (x & 7u));
            }
        }
    }
    {
        size_t bound = qwccitt_g4_bound(width, height);
        if (bound == 0u) {
            return 0;
        }
        ccitt = (uint8_t *)qw_arena_alloc(arena, bound, 1);
        if (ccitt == NULL ||
            qwccitt_g4_encode(packed, packed_size, width, height, ccitt,
                                    bound, &ccitt_size) != QW_STATUS_OK ||
            ccitt_size == 0u) {
            return 0;
        }
    }
    if (allow_jbig2) {
        size_t bound = qwjbig2_encode_bound(width, height);
        jbig2 = (uint8_t *)qw_arena_alloc(arena, bound, 1);
        if (jbig2 != NULL &&
            qwjbig2_encode(packed, packed_size, width, height, jbig2,
                           bound, &jbig2_size) == QW_STATUS_OK &&
            jbig2_size != 0u && jbig2_size < ccitt_size) {
            out->data = jbig2;
            out->size = jbig2_size;
            out->ccitt = 0;
            out->jbig2 = 1;
        } else {
            jbig2 = NULL;
            jbig2_size = 0u;
        }
    }
    if (jbig2 == NULL) {
        out->data = ccitt;
        out->size = ccitt_size;
        out->ccitt = 1;
        out->jbig2 = 0;
    }
    out->width = width;
    out->height = height;
    out->jpeg = 0;
    out->components = 1;
    (void)pixels;
    return 1;
}
static int qw_pdfw_png_decode(QwArena *arena, const QwImage *image,
                              int allow_jbig2,
                              QwPdfWImage *out) {
    const uint8_t *data = image->data;
    size_t size = image->size;
    size_t position = 8u;
    unsigned width = 0u;
    unsigned height = 0u;
    int bit_depth = 0;
    int color_type = -1;
    int interlace = 0;
    const uint8_t *palette = NULL;
    size_t palette_size = 0u;
    QwBuffer idat;
    QwBuffer inflated;
    QwError error;
    uint8_t *unfiltered;
    size_t unfiltered_stride = 0u;
    uint8_t *rgb;
    int channels;
    int status;
    size_t pixels;

    if (data == NULL || size < 8u ||
        memcmp(data, "\x89PNG\r\n\x1a\n", 8u) != 0) {
        return 0;
    }
    qw_buffer_init(&idat);
    while (position + 12u <= size) {
        unsigned length = qw_pdfw_be32(data + position);
        const uint8_t *type = data + position + 4u;
        size_t payload = position + 8u;
        if (payload + length + 4u > size) {
            qw_buffer_free(&idat);
            return 0;
        }
        if (memcmp(type, "IHDR", 4u) == 0 && length >= 13u) {
            width = qw_pdfw_be32(data + payload);
            height = qw_pdfw_be32(data + payload + 4u);
            bit_depth = data[payload + 8u];
            color_type = data[payload + 9u];
            interlace = data[payload + 12u];
        } else if (memcmp(type, "PLTE", 4u) == 0) {
            palette = data + payload;
            palette_size = length;
        } else if (memcmp(type, "IDAT", 4u) == 0) {
            if (qw_buffer_append(&idat, data + payload, length) !=
                QW_STATUS_OK) {
                qw_buffer_free(&idat);
                return 0;
            }
        } else if (memcmp(type, "IEND", 4u) == 0) {
            break;
        }
        position = payload + length + 4u;
    }
    if (width == 0u || height == 0u ||
        (interlace != 0 && interlace != 1) ||
        idat.size == 0u ||
        (bit_depth != 1 && bit_depth != 2 && bit_depth != 4 &&
         bit_depth != 8 && bit_depth != 16) ||
        (bit_depth == 16 && color_type != 0 && color_type != 2 &&
         color_type != 4 && color_type != 6) ||
        (bit_depth < 8 && color_type != 0 && color_type != 3)) {
        qw_buffer_free(&idat);
        return 0;
    }
    if (color_type == 0) {
        channels = 1;
    } else if (color_type == 2) {
        channels = 3;
    } else if (color_type == 3) {
        channels = 1;
    } else if (color_type == 4) {
        channels = 2;
    } else if (color_type == 6) {
        channels = 4;
    } else {
        qw_buffer_free(&idat);
        return 0;
    }
    qw_buffer_init(&inflated);
    qw_error_clear(&error);
    pixels = (size_t)width * (size_t)height;
    {
        size_t bytes_per_sample = bit_depth == 16 ? 2u : 1u;
        size_t expected = 0u;
        if (interlace == 1) {
            static const unsigned start_x[7] = {0u, 4u, 0u, 2u, 0u, 1u, 0u};
            static const unsigned start_y[7] = {0u, 0u, 4u, 0u, 2u, 0u, 1u};
            static const unsigned step_x[7] = {8u, 8u, 4u, 4u, 2u, 2u, 1u};
            static const unsigned step_y[7] = {8u, 8u, 8u, 4u, 4u, 2u, 2u};
            size_t pass;
            for (pass = 0u; pass < 7u; pass++) {
                size_t pass_width = width > start_x[pass]
                                        ? (width - start_x[pass] +
                                           step_x[pass] - 1u) /
                                              step_x[pass]
                                        : 0u;
                size_t pass_height = height > start_y[pass]
                                         ? (height - start_y[pass] +
                                            step_y[pass] - 1u) /
                                               step_y[pass]
                                         : 0u;
                if (pass_width == 0u || pass_height == 0u) {
                    continue;
                }
                {
                    size_t pass_row = bit_depth < 8
                                          ? (pass_width * (size_t)channels *
                                                 (size_t)bit_depth +
                                             7u) /
                                                8u
                                          : pass_width * (size_t)channels *
                                                bytes_per_sample;
                    expected += (pass_row + 1u) * pass_height;
                }
            }
        } else if (bit_depth < 8) {
            expected = (((size_t)width * (size_t)channels *
                             (size_t)bit_depth + 7u) /
                        8u) *
                           (size_t)height +
                       (size_t)height;
        } else {
            expected = (size_t)width * (size_t)channels * bytes_per_sample *
                           (size_t)height +
                       (size_t)height;
        }
        status = qw_inflate(idat.data, idat.size, expected, &inflated, &error);
    }
    qw_buffer_free(&idat);
    if (status != QW_STATUS_OK) {
        qw_buffer_free(&inflated);
        return 0;
    }
    {
        size_t row_bytes;
        if (bit_depth < 8) {
            row_bytes = ((size_t)width * (size_t)channels *
                             (size_t)bit_depth + 7u) /
                        8u;
        } else {
            size_t bytes_per_sample = bit_depth == 16 ? 2u : 1u;
            row_bytes = (size_t)width * (size_t)channels * bytes_per_sample;
        }
        unfiltered = (uint8_t *)qw_arena_alloc(
            arena, row_bytes * (size_t)height, 1);
        unfiltered_stride = row_bytes;
        if (unfiltered != NULL) {
            memset(unfiltered, 0, row_bytes * (size_t)height);
        }
    }
    if (interlace == 1) {
        static const unsigned start_x[7] = {0u, 4u, 0u, 2u, 0u, 1u, 0u};
        static const unsigned start_y[7] = {0u, 0u, 4u, 0u, 2u, 0u, 1u};
        static const unsigned step_x[7] = {8u, 8u, 4u, 4u, 2u, 2u, 1u};
        static const unsigned step_y[7] = {8u, 8u, 8u, 4u, 4u, 2u, 2u};
        size_t bytes_per_sample = bit_depth == 16 ? 2u : 1u;
        size_t pass_position = 0u;
        size_t pass;
        for (pass = 0u; unfiltered != NULL && pass < 7u; pass++) {
            size_t pass_width = width > start_x[pass]
                                    ? (width - start_x[pass] +
                                       step_x[pass] - 1u) /
                                          step_x[pass]
                                    : 0u;
            size_t pass_height = height > start_y[pass]
                                     ? (height - start_y[pass] +
                                        step_y[pass] - 1u) /
                                           step_y[pass]
                                     : 0u;
            size_t pass_row_bytes;
            size_t pass_size;
            uint8_t *pass_data;
            size_t py;
            if (pass_width == 0u || pass_height == 0u) {
                continue;
            }
            pass_row_bytes =
                bit_depth < 8
                    ? (pass_width * (size_t)channels * (size_t)bit_depth +
                       7u) /
                          8u
                    : pass_width * (size_t)channels * bytes_per_sample;
            pass_size = (pass_row_bytes + 1u) * pass_height;
            if (pass_position + pass_size > inflated.size) {
                unfiltered = NULL;
                break;
            }
            pass_data = (uint8_t *)qw_arena_alloc(arena,
                                                  pass_row_bytes * pass_height,
                                                  1);
            if (pass_data == NULL ||
                !qw_pdfw_png_unfilter(inflated.data + pass_position,
                                      pass_size,
                                      pass_row_bytes, pass_height,
                                      (int)channels * (int)bytes_per_sample,
                                      pass_data)) {
                unfiltered = NULL;
                break;
            }
            for (py = 0u; py < pass_height; py++) {
                size_t px;
                for (px = 0u; px < pass_width; px++) {
                    size_t dx = (size_t)start_x[pass] + px * step_x[pass];
                    size_t dy = (size_t)start_y[pass] + py * step_y[pass];
                    if (bit_depth < 8) {
                        unsigned mask = (1u << bit_depth) - 1u;
                        size_t source_bit = px * (size_t)bit_depth;
                        size_t target_bit = dx * (size_t)bit_depth;
                        unsigned value =
                            (unsigned)(pass_data[py * pass_row_bytes +
                                                 source_bit / 8u] >>
                                       (8u - (unsigned)bit_depth -
                                        (unsigned)(source_bit % 8u))) &
                            mask;
                        size_t target_byte =
                            dy * unfiltered_stride + target_bit / 8u;
                        unsigned shift = 8u - (unsigned)bit_depth -
                                         (unsigned)(target_bit % 8u);
                        unfiltered[target_byte] = (uint8_t)(
                            (unfiltered[target_byte] & ~(mask << shift)) |
                            (value << shift));
                    } else {
                        memcpy(unfiltered + dy * unfiltered_stride +
                                   dx * (size_t)channels * bytes_per_sample,
                               pass_data + py * pass_row_bytes +
                                   px * (size_t)channels * bytes_per_sample,
                               (size_t)channels * bytes_per_sample);
                    }
                }
            }
            pass_position += pass_size;
        }
    } else if (unfiltered == NULL ||
               !qw_pdfw_png_unfilter(
                   inflated.data, inflated.size, unfiltered_stride,
                   (size_t)height,
                   bit_depth < 8 ? 1
                                 : (int)channels * (bit_depth == 16 ? 2 : 1),
                   unfiltered)) {
        qw_buffer_free(&inflated);
        return 0;
    }
    if (unfiltered == NULL) {
        qw_buffer_free(&inflated);
        return 0;
    }
    if (bit_depth == 16) {
        if (color_type == 4) {
            uint8_t *gray16 = (uint8_t *)qw_arena_alloc(
                arena, pixels * 2u, 1);
            size_t index;
            if (gray16 == NULL) {
                qw_buffer_free(&inflated);
                return 0;
            }
            for (index = 0; index < pixels; index++) {
                const uint8_t *source = unfiltered + index * 4u;
                unsigned gray = ((unsigned)source[0] << 8) | source[1];
                unsigned alpha = ((unsigned)source[2] << 8) | source[3];
                unsigned inverse = 65535u - alpha;
                unsigned composited = (gray * alpha + 65535u * inverse) / 65535u;
                gray16[index * 2u] = (uint8_t)((composited >> 8) & 0xFFu);
                gray16[index * 2u + 1u] = (uint8_t)(composited & 0xFFu);
            }
            out->data = gray16;
            out->size = pixels * 2u;
            out->width = width;
            out->height = height;
            out->jpeg = 0;
            out->ccitt = 0;
            out->jbig2 = 0;
            out->components = 1;
            out->bits = 16;
            qw_buffer_free(&inflated);
            return 1;
        }
        if (color_type == 6) {
            /* Composite the 16-bit alpha over white and drop it. */
            uint8_t *rgb16 = (uint8_t *)qw_arena_alloc(
                arena, pixels * 6u, 1);
            size_t index;
            if (rgb16 == NULL) {
                qw_buffer_free(&inflated);
                return 0;
            }
            for (index = 0; index < pixels; index++) {
                const uint8_t *source = unfiltered + index * 8u;
                unsigned red = ((unsigned)source[0] << 8) | source[1];
                unsigned green = ((unsigned)source[2] << 8) | source[3];
                unsigned blue = ((unsigned)source[4] << 8) | source[5];
                unsigned alpha = ((unsigned)source[6] << 8) | source[7];
                unsigned inverse = 65535u - alpha;
                unsigned composited[3];
                int channel;
                composited[0] = (red * alpha + 65535u * inverse) / 65535u;
                composited[1] = (green * alpha + 65535u * inverse) / 65535u;
                composited[2] = (blue * alpha + 65535u * inverse) / 65535u;
                for (channel = 0; channel < 3; channel++) {
                    rgb16[index * 6u + (size_t)channel * 2u] =
                        (uint8_t)((composited[channel] >> 8) & 0xFFu);
                    rgb16[index * 6u + (size_t)channel * 2u + 1u] =
                        (uint8_t)(composited[channel] & 0xFFu);
                }
            }
            out->data = rgb16;
            out->size = pixels * 6u;
            out->width = width;
            out->height = height;
            out->jpeg = 0;
            out->ccitt = 0;
            out->jbig2 = 0;
            out->components = 3;
            out->bits = 16;
            qw_buffer_free(&inflated);
            return 1;
        }
        out->data = unfiltered;
        out->size = (size_t)width * (size_t)height * (size_t)channels * 2u;
        out->width = width;
        out->height = height;
        out->jpeg = 0;
        out->ccitt = 0;
        out->jbig2 = 0;
        out->components = channels;
        out->bits = 16;
        qw_buffer_free(&inflated);
        return 1;
    }
    rgb = (uint8_t *)qw_arena_alloc(arena, pixels * 3u, 1);
    if (rgb == NULL) {
        qw_buffer_free(&inflated);
        return 0;
    }
    {
        size_t index;
        size_t step = bit_depth == 16 ? 2u : 1u;
        size_t sub_row_bytes = bit_depth < 8
                                   ? ((size_t)width * (size_t)channels *
                                          (size_t)bit_depth + 7u) /
                                         8u
                                   : 0u;
        for (index = 0; index < pixels; index++) {
            unsigned sub_sample = 0u;
            if (bit_depth < 8) {
                size_t row = index / (size_t)width;
                size_t column = index % (size_t)width;
                size_t bit_offset = column * (size_t)bit_depth;
                size_t byte = bit_offset / 8u;
                unsigned shift = 8u - (unsigned)(bit_offset % 8u) -
                                 (unsigned)bit_depth;
                unsigned mask = (1u << bit_depth) - 1u;
                sub_sample = (unsigned)(unfiltered[row * sub_row_bytes + byte] >>
                                        shift) &
                             mask;
            }
            if (color_type == 0) {
                uint8_t gray = bit_depth < 8
                                   ? (uint8_t)((sub_sample * 255u +
                                                ((1u << bit_depth) - 1u) /
                                                    2u) /
                                               ((1u << bit_depth) - 1u))
                                   : unfiltered[index * step];
                rgb[index * 3u] = gray;
                rgb[index * 3u + 1u] = gray;
                rgb[index * 3u + 2u] = gray;
            } else if (color_type == 2) {
                rgb[index * 3u] = unfiltered[index * 3u * step];
                rgb[index * 3u + 1u] = unfiltered[(index * 3u + 1u) * step];
                rgb[index * 3u + 2u] = unfiltered[(index * 3u + 2u) * step];
            } else if (color_type == 4) {
                unsigned alpha = unfiltered[index * 2u + 1u];
                unsigned inverse = 255u - alpha;
                unsigned gray = (unfiltered[index * 2u] * alpha +
                                 255u * inverse) /
                                255u;
                rgb[index * 3u] = (uint8_t)gray;
                rgb[index * 3u + 1u] = (uint8_t)gray;
                rgb[index * 3u + 2u] = (uint8_t)gray;
            } else if (color_type == 3) {
                unsigned palette_index =
                    bit_depth < 8 ? sub_sample : unfiltered[index];
                if (palette == NULL ||
                    (size_t)palette_index * 3u + 2u >= palette_size) {
                    qw_buffer_free(&inflated);
                    return 0;
                }
                rgb[index * 3u] = palette[palette_index * 3u];
                rgb[index * 3u + 1u] = palette[palette_index * 3u + 1u];
                rgb[index * 3u + 2u] = palette[palette_index * 3u + 2u];
            } else {
                unsigned alpha = unfiltered[index * 4u + 3u];
                unsigned inverse = 255u - alpha;
                rgb[index * 3u] =
                    (uint8_t)((unfiltered[index * 4u] * alpha +
                               255u * inverse) /
                              255u);
                rgb[index * 3u + 1u] =
                    (uint8_t)((unfiltered[index * 4u + 1u] * alpha +
                               255u * inverse) /
                              255u);
                rgb[index * 3u + 2u] =
                    (uint8_t)((unfiltered[index * 4u + 2u] * alpha +
                               255u * inverse) /
                              255u);
            }
        }
    }
    qw_buffer_free(&inflated);
    memset(out, 0, sizeof(*out));
    if ((color_type == 0 || color_type == 2) &&
        qw_pdfw_png_bilevel(arena, unfiltered, color_type, channels, width,
                            height, allow_jbig2, out)) {
        return 1;
    }
    out->data = rgb;
    out->size = pixels * 3u;
    out->width = width;
    out->height = height;
    out->jpeg = 0;
    out->components = 3;
    return 1;
}

static int qw_pdfw_jpeg_info(const uint8_t *data, size_t size,
                             unsigned *width, unsigned *height,
                             int *components) {
    size_t position = 2u;
    if (data == NULL || size < 4u || data[0] != 0xFFu || data[1] != 0xD8u) {
        return 0;
    }
    while (position + 4u <= size) {
        unsigned marker;
        unsigned length;
        if (data[position] != 0xFFu) {
            position++;
            continue;
        }
        marker = data[position + 1u];
        if (marker == 0xD8u || marker == 0xD9u) {
            position += 2u;
            continue;
        }
        if (marker == 0xDAu) {
            break;
        }
        length = qw_pdfw_be16(data + position + 2u);
        if (length < 2u || position + 2u + length > size) {
            return 0;
        }
        if ((marker >= 0xC0u && marker <= 0xC3u) ||
            (marker >= 0xC5u && marker <= 0xC7u) ||
            (marker >= 0xC9u && marker <= 0xCBu) ||
            (marker >= 0xCDu && marker <= 0xCFu)) {
            if (length < 8u) {
                return 0;
            }
            *height = qw_pdfw_be16(data + position + 5u);
            *width = qw_pdfw_be16(data + position + 7u);
            *components = data[position + 9u];
            return *width > 0u && *height > 0u;
        }
        position += 2u + length;
    }
    return 0;
}

static long qw_pdfw_add_image(QwPdfWriter *writer, const QwImage *image) {
    QwPdfWImage decoded;
    QwPdfWImage *grown;
    size_t index;
    if (image == NULL || image->data == NULL || image->size == 0u) {
        return -1;
    }
    memset(&decoded, 0, sizeof(decoded));
    if (image->size >= 8u &&
        memcmp(image->data, "\x89PNG\r\n\x1a\n", 8u) == 0) {
        if (!qw_pdfw_png_decode(writer->arena, image, !writer->pdfa,
                            &decoded)) {
            return -1;
        }
    } else if (image->size >= 2u && image->data[0] == 0xFFu &&
               image->data[1] == 0xD8u) {
        unsigned width = 0u;
        unsigned height = 0u;
        int components = 0;
        uint8_t *copy;
        if (!qw_pdfw_jpeg_info(image->data, image->size, &width, &height,
                               &components)) {
            width = image->pixel_width;
            height = image->pixel_height;
            components = 3;
        }
        if (width == 0u || height == 0u ||
            (components != 1 && components != 3 && components != 4)) {
            return -1;
        }
        copy = (uint8_t *)qw_arena_alloc(writer->arena, image->size, 1);
        if (copy == NULL) {
            return -1;
        }
        memcpy(copy, image->data, image->size);
        decoded.data = copy;
        decoded.size = image->size;
        decoded.width = width;
        decoded.height = height;
        decoded.jpeg = 1;
        decoded.components = components;
        decoded.cmyk = components == 4;
    } else {
        return -1;
    }
    for (index = 0; index < writer->image_count; index++) {
        if (writer->images[index].size == decoded.size &&
            writer->images[index].width == decoded.width &&
            writer->images[index].height == decoded.height &&
            writer->images[index].jpeg == decoded.jpeg &&
            writer->images[index].ccitt == decoded.ccitt &&
            memcmp(writer->images[index].data, decoded.data, decoded.size) ==
                0) {
            return (long)index;
        }
    }
    grown = (QwPdfWImage *)qw_arena_alloc(
        writer->arena, (writer->image_count + 1u) * sizeof(QwPdfWImage),
        sizeof(void *));
    if (grown == NULL) {
        return -1;
    }
    if (writer->image_count > 0u) {
        memcpy(grown, writer->images,
               writer->image_count * sizeof(QwPdfWImage));
    }
    grown[writer->image_count] = decoded;
    writer->images = grown;
    writer->image_count++;
    return (long)(writer->image_count - 1u);
}

static int qw_pdfw_page_add_image(QwPdfWPage *page, QwArena *arena,
                                  size_t image_id) {
    size_t *grown;
    size_t index;
    for (index = 0; index < page->image_count; index++) {
        if (page->image_ids[index] == image_id) {
            return QW_STATUS_OK;
        }
    }
    grown = (size_t *)qw_arena_alloc(arena,
                                     (page->image_count + 1u) * sizeof(size_t),
                                     sizeof(size_t));
    if (grown == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    if (page->image_count > 0u) {
        memcpy(grown, page->image_ids, page->image_count * sizeof(size_t));
    }
    grown[page->image_count] = image_id;
    page->image_ids = grown;
    page->image_count++;
    return QW_STATUS_OK;
}

/* --------------------------------------------------------------- pages --- */

static QwPdfWPage *qw_pdfw_current(QwPdfWriter *writer) {
    if (writer->page_count == 0) {
        return NULL;
    }
    return &writer->pages[writer->page_count - 1u];
}

static int qw_pdfw_new_page(QwPdfWriter *writer) {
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

static int qw_pdfw_text_at(QwPdfWriter *writer, double x, double y_from_top,
                           const char *text, size_t size, double font_size,
                           uint32_t flags, int code, const char *href) {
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
                        QW_PDFW_PAGE_HEIGHT - y_from_top);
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
                       QW_PDFW_PAGE_HEIGHT - y_from_top - 1.5, width);
    }
    if (flags & QW_STYLE_STRIKETHROUGH) {
        qw_pdfw_printf(&page->content,
                       "q 0 0 0 rg %.2f %.2f %.2f 1 re f Q\n", x,
                       QW_PDFW_PAGE_HEIGHT - y_from_top -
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

static int qw_pdfw_block(QwPdfWriter *writer, const QwBlock *block,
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
        if (qw_pdfw_text_at(writer, left, *y + 11.0, marker, strlen(marker),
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

/* ------------------------------------------------------------- document --- */

/* UTF-8 -> UTF-16BE hex string for metadata; plain literal for ASCII. */
static int qw_pdfw_has_non_ascii(const char *text) {
    const unsigned char *cursor = (const unsigned char *)text;
    while (cursor != NULL && *cursor != '\0') {
        if (*cursor >= 0x80u) {
            return 1;
        }
        cursor++;
    }
    return 0;
}

static void qw_pdfw_utf16_hex(QwBuffer *out, const char *text) {
    static const char hex[] = "0123456789ABCDEF";
    const unsigned char *cursor = (const unsigned char *)text;
    qw_buffer_append_byte(out, '<');
    while (cursor != NULL && *cursor != '\0') {
        uint32_t code;
        if (*cursor < 0x80u) {
            code = *cursor;
            cursor += 1;
        } else if ((*cursor & 0xE0u) == 0xC0u && cursor[1] != '\0') {
            code = ((uint32_t)(*cursor & 0x1Fu) << 6) |
                   ((uint32_t)cursor[1] & 0x3Fu);
            cursor += 2;
        } else if ((*cursor & 0xF0u) == 0xE0u && cursor[1] != '\0' &&
                   cursor[2] != '\0') {
            code = ((uint32_t)(*cursor & 0x0Fu) << 12) |
                   (((uint32_t)cursor[1] & 0x3Fu) << 6) |
                   ((uint32_t)cursor[2] & 0x3Fu);
            cursor += 3;
        } else {
            code = 0xFFFDu;
            cursor += 1;
        }
        if (code > 0xFFFFu) {
            uint32_t value = code - 0x10000u;
            uint16_t high = (uint16_t)(0xD800u + (value >> 10));
            uint16_t low = (uint16_t)(0xDC00u + (value & 0x3FFu));
            qw_pdfw_printf(out, "%c%c%c%c", hex[(high >> 12) & 0xFu],
                           hex[(high >> 8) & 0xFu], hex[(high >> 4) & 0xFu],
                           hex[high & 0xFu]);
            qw_pdfw_printf(out, "%c%c%c%c", hex[(low >> 12) & 0xFu],
                           hex[(low >> 8) & 0xFu], hex[(low >> 4) & 0xFu],
                           hex[low & 0xFu]);
        } else {
            unsigned unit = (unsigned)code;
            qw_pdfw_printf(out, "%c%c%c%c", hex[(unit >> 12) & 0xFu],
                           hex[(unit >> 8) & 0xFu], hex[(unit >> 4) & 0xFu],
                           hex[unit & 0xFu]);
        }
    }
    qw_buffer_append_byte(out, '>');
    (void)hex;
}

static void qw_pdfw_info_string(QwBuffer *out, const char *text) {
    if (text == NULL || text[0] == '\0') {
        return;
    }
    if (qw_pdfw_has_non_ascii(text)) {
        QwBuffer hex;
        size_t index;
        qw_buffer_init(&hex);
        qw_pdfw_utf16_hex(&hex, text);
        qw_buffer_append_byte(out, '<');
        qw_pdfw_puts(out, "FEFF");
        for (index = 0; index < hex.size; index++) {
            if (hex.data[index] != '<' && hex.data[index] != '>') {
                qw_buffer_append_byte(out, hex.data[index]);
            }
        }
        qw_buffer_append_byte(out, '>');
        qw_buffer_free(&hex);
        return;
    }
    qw_pdfw_string(out, text, NULL);
}

static void qw_pdfw_xml_text(QwBuffer *out, const char *text) {
    const char *cursor = text != NULL ? text : "";
    for (; *cursor != '\0'; cursor++) {
        switch (*cursor) {
        case '&':
            qw_pdfw_puts(out, "&amp;");
            break;
        case '<':
            qw_pdfw_puts(out, "&lt;");
            break;
        case '>':
            qw_pdfw_puts(out, "&gt;");
            break;
        case '"':
            qw_pdfw_puts(out, "&quot;");
            break;
        case '\'':
            qw_pdfw_puts(out, "&apos;");
            break;
        default:
            qw_buffer_append_byte(out, (uint8_t)*cursor);
            break;
        }
    }
}

static int qw_pdfw_write_info(QwBuffer *out, const QwMetadata *metadata) {
    int first = 1;
    qw_pdfw_puts(out, "<<");
    if (metadata != NULL) {
        static const struct {
            const char *key;
            const char *value;
        } fields[] = {{"/Title", NULL},
                                   {"/Author", NULL},
                                   {"/Subject", NULL}};
        const char *values[3];
        size_t i;
        values[0] = metadata->title;
        values[1] = metadata->author;
        values[2] = metadata->subject;
        for (i = 0; i < 3; i++) {
            if (values[i] != NULL && values[i][0] != '\0') {
                if (!first) {
                    qw_pdfw_puts(out, " ");
                }
                qw_pdfw_printf(out, "%s ", fields[i].key);
                qw_pdfw_info_string(out, values[i]);
                first = 0;
            }
        }
    }
    if (!first) {
        qw_pdfw_puts(out, " ");
    }
    qw_pdfw_puts(out, "/Creator (Quirewise) /Producer (Quirewise)>>");
    return QW_STATUS_OK;
}

int qw_pdf_write(const QwProvider *provider, const QwDocument *document,
                 const QwWriteOptions *options, QwSink *sink, QwReport *report) {
    const QwFlowView *flow = qw_document_flow(document);
    const QwMetadata *metadata = qw_document_metadata(document);
    QwArena *arena;
    QwPdfFont *embedded_font;
    QwPdfFont *cjk_font;
    QwPdfFontSubset font_subset;
    QwPdfFontSubset cjk_subset;
    QwPdfWGlyphs glyphs;
    QwPdfWGlyphs cjk_glyphs;
    int have_subset = 0;
    int have_cjk_subset = 0;
    QwPdfWriter writer;
    QwBuffer out;
    size_t base;
    size_t page_objects;
    size_t content_objects;
    size_t font_object_count;
    size_t image_objects;
    size_t image_start;
    size_t annotation_start;
    size_t annotation_count = 0;
    size_t info_object;
    size_t total_objects;
    size_t *offsets;
    size_t i;
    int status = QW_STATUS_OK;

    int pdfa = 0;
    int pdfa_part = 2;
    size_t pdfa_start = 0u;
    size_t metadata_object = 0u;
    size_t icc_object = 0u;
    size_t intent_object = 0u;
    (void)provider;
    if (options != NULL && options->profile != NULL) {
        if (strcmp(options->profile, "pdf/a-1b") != 0 &&
            strcmp(options->profile, "pdf/a-2b") != 0 &&
            strcmp(options->profile, "pdf/a-3b") != 0) {
            if (report != NULL) {
                qw_report_add_error(
                    report, QW_STATUS_ERR_UNSUPPORTED,
                    "pdf/profile_unsupported",
                    "only PDF/A-1b, PDF/A-2b and PDF/A-3b output are "
                    "implemented");
            }
            return QW_STATUS_ERR_UNSUPPORTED;
        }
        pdfa = 1;
        pdfa_part = strcmp(options->profile, "pdf/a-3b") == 0   ? 3
                    : strcmp(options->profile, "pdf/a-2b") == 0 ? 2
                                                                : 1;
    }
    if (document != NULL && sink != NULL &&
        (options == NULL || options->view < 0 ||
         options->view == QW_VIEW_FIXED)) {
        const uint8_t *raw = NULL;
        size_t raw_size = 0u;
        if (qw_document_raw_source(document, &raw, &raw_size) && raw_size > 0u) {
            status = qw_sink_write_all(sink, raw, raw_size);
            if (status == QW_STATUS_OK && report != NULL) {
                qw_report_metrics(report)->bytes_written = raw_size;
            }
            return status;
        }
    }
    if (flow == NULL) {
        return QW_STATUS_ERR_UNSUPPORTED;
    }
    arena = qw_arena_create(8192);
    if (arena == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    memset(&font_subset, 0, sizeof(font_subset));
    memset(&cjk_subset, 0, sizeof(cjk_subset));
    memset(&glyphs, 0, sizeof(glyphs));
    memset(&cjk_glyphs, 0, sizeof(cjk_glyphs));
    memset(&writer, 0, sizeof(writer));
    writer.arena = arena;
    writer.report = report;
    writer.pdfa = pdfa;
    qw_buffer_init(&out);
    embedded_font = qw_pdfw_load_embedded_font();
    qw_pdfw_embedded_font = embedded_font;
    cjk_font = qw_pdfw_load_cjk_font();
    qw_pdfw_cjk_font = cjk_font;
    qw_pdfw_cjk_subset = NULL;
    if (cjk_font != NULL) {
        qw_pdfw_collect_cjk_flow(flow, &cjk_glyphs);
        {
            uint16_t fallback = qw_pdf_font_gid(cjk_font, '?');
            if (fallback != 0u) {
                qw_pdfw_add_glyph(&cjk_glyphs, fallback, '?');
            }
        }
        if (cjk_glyphs.count > 0u &&
            qw_pdf_font_subset(cjk_font, cjk_glyphs.gids,
                               cjk_glyphs.codepoints, cjk_glyphs.count,
                               &cjk_subset)) {
            have_cjk_subset = 1;
            qw_pdfw_cjk_subset = &cjk_subset;
        }
    }
    if (embedded_font != NULL) {
        qw_pdfw_collect_flow(flow, &glyphs);
        {
            uint16_t fallback = qw_pdf_font_gid(embedded_font, '?');
            if (fallback != 0u) {
                qw_pdfw_add_glyph(&glyphs, fallback, '?');
            }
        }
        if (glyphs.count == 0u) {
            qw_pdf_font_free(embedded_font);
            embedded_font = NULL;
        } else if (qw_pdf_font_subset(embedded_font, glyphs.gids,
                                      glyphs.codepoints, glyphs.count,
                                      &font_subset)) {
            have_subset = 1;
        }
    }
    qw_pdfw_glyphs_free(&glyphs);
    qw_pdfw_embedded_font = embedded_font;
    if (pdfa && qw_pdfw_flow_has_cjk(flow) &&
        (cjk_font == NULL || cjk_glyphs.count == 0u)) {
        if (report != NULL) {
            qw_report_add_error(
                report, QW_STATUS_ERR_UNSUPPORTED, "pdf/pdfa_font_unembedded",
                "PDF/A output requires an embedded font; CJK text could not "
                "be mapped to the embedded face");
        }
        status = QW_STATUS_ERR_UNSUPPORTED;
        goto done;
    }
    font_object_count =
        (embedded_font != NULL || (cjk_font != NULL && cjk_glyphs.count > 0u))
            ? 18u
            : 9u;
    if (qw_pdfw_new_page(&writer) != QW_STATUS_OK) {
        status = QW_STATUS_ERR_OUT_OF_MEMORY;
        goto done;
    }
    {
        double y = QW_PDFW_MARGIN;
        size_t section_index;
        for (section_index = 0; section_index < flow->section_count;
             section_index++) {
            const QwSection *section = &flow->sections[section_index];
            size_t block_index;
            for (block_index = 0; block_index < section->block_count;
                 block_index++) {
                if (qw_pdfw_block(&writer, &section->blocks[block_index], &y) !=
                    QW_STATUS_OK) {
                    status = QW_STATUS_ERR_OUT_OF_MEMORY;
                    goto done;
                }
            }
        }
    }
    for (i = 0; i < writer.page_count; i++) {
        annotation_count += writer.pages[i].link_count;
    }
    page_objects = writer.page_count;
    content_objects = writer.page_count;
    base = 3; /* 1 catalog, 2 pages tree */
    image_objects = writer.image_count;
    image_start = base + page_objects + content_objects + font_object_count;
    if (pdfa) {
        pdfa_start = image_start + image_objects;
        metadata_object = pdfa_start;
        icc_object = pdfa_start + 1u;
        intent_object = pdfa_start + 2u;
        annotation_start = pdfa_start + 3u;
    } else {
        annotation_start = image_start + image_objects;
    }
    info_object = annotation_start + annotation_count;
    total_objects = info_object;

    offsets = (size_t *)qw_arena_alloc(
        arena, (total_objects + 1u) * sizeof(size_t), sizeof(size_t));
    if (offsets == NULL) {
        status = QW_STATUS_ERR_OUT_OF_MEMORY;
        goto done;
    }
    memset(offsets, 0, (total_objects + 1u) * sizeof(size_t));

    qw_pdfw_puts(&out, pdfa && pdfa_part == 1 ? "%PDF-1.4\n%\xE2\xE3\xCF\xD3\n"
                                              : "%PDF-1.7\n%\xE2\xE3\xCF\xD3\n");
    /* 1: catalog */
    offsets[1] = out.size;
    offsets[1] = out.size;
    if (pdfa) {
        qw_pdfw_printf(&out,
                       "1 0 obj\n<< /Type /Catalog /Pages 2 0 R "
                       "/Metadata %lu 0 R /OutputIntents [%lu 0 R] "
                       "/MarkInfo << /Marked true >> /Lang (en-US) "
                       "/ViewerPreferences << /DisplayDocTitle true >> "
                       ">>\nendobj\n",
                       (unsigned long)metadata_object,
                       (unsigned long)intent_object);
    } else {
        qw_pdfw_printf(&out,
                       "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
    }
    /* 2: pages tree */
    offsets[2] = out.size;
    qw_pdfw_puts(&out, "2 0 obj\n<< /Type /Pages /Kids [");
    for (i = 0; i < page_objects; i++) {
        qw_pdfw_printf(&out, "%lu 0 R ", (unsigned long)(base + i));
    }
    qw_pdfw_printf(&out, "] /Count %lu >>\nendobj\n",
                   (unsigned long)page_objects);
    /* page objects */
    for (i = 0; i < page_objects; i++) {
        size_t page_number = base + i;
        size_t content_number = base + page_objects + i;
        size_t annot_number = annotation_start;
        size_t j;
        size_t annot_index = 0;
        offsets[page_number] = out.size;
        qw_pdfw_printf(&out,
                       "%lu 0 obj\n<< /Type /Page /Parent 2 0 R "
                       "/MediaBox [0 0 %.0f %.0f] /Resources << /Font << ",
                       (unsigned long)page_number, writer.pages[i].width,
                       writer.pages[i].height);
        if (!pdfa) {
            for (j = 0; j < 7u; j++) {
                qw_pdfw_printf(&out, "/F%lu %lu 0 R ",
                               (unsigned long)(j + 1u),
                               (unsigned long)(base + page_objects +
                                               content_objects + j));
            }
        }
        if (embedded_font != NULL) {
            qw_pdfw_printf(&out, "/F8 %lu 0 R ",
                           (unsigned long)(base + page_objects +
                                           content_objects + 9u));
        }
        if (cjk_font != NULL && cjk_glyphs.count > 0u) {
            qw_pdfw_printf(&out, "/F9 %lu 0 R ",
                           (unsigned long)(base + page_objects +
                                           content_objects + 13u));
        }
        qw_pdfw_printf(&out, ">>");
        if (writer.pages[i].image_count > 0u) {
            qw_pdfw_puts(&out, " /XObject << ");
            for (j = 0; j < writer.pages[i].image_count; j++) {
                size_t image_id = writer.pages[i].image_ids[j];
                qw_pdfw_printf(&out, "/Im%lu %lu 0 R ",
                               (unsigned long)(image_id + 1u),
                               (unsigned long)(image_start + image_id));
            }
            qw_pdfw_puts(&out, ">>");
        }
        qw_pdfw_printf(&out, " >> /Contents %lu 0 R",
                       (unsigned long)content_number);
        for (j = 0; j < i; j++) {
            annot_number += writer.pages[j].link_count;
        }
        if (writer.pages[i].link_count > 0) {
            qw_pdfw_puts(&out, " /Annots [");
            for (j = 0; j < writer.pages[i].link_count; j++) {
                qw_pdfw_printf(&out, "%lu 0 R ",
                               (unsigned long)(annot_number + j));
            }
            qw_pdfw_puts(&out, "]");
        }
        qw_pdfw_puts(&out, " >>\nendobj\n");
        (void)annot_index;
    }
    /* content streams */
    for (i = 0; i < page_objects; i++) {
        size_t content_number = base + page_objects + i;
        offsets[content_number] = out.size;
        qw_pdfw_printf(&out, "%lu 0 obj\n<< /Length %lu >>\nstream\n",
                       (unsigned long)content_number,
                       (unsigned long)writer.pages[i].content.size);
        qw_buffer_append(&out, writer.pages[i].content.data,
                         writer.pages[i].content.size);
        qw_pdfw_puts(&out, "\nendstream\nendobj\n");
    }
    /* fonts: F1..F6 base-14 Type1, F7 non-embedded CJK Type0 + descendant */
    for (i = 0; i < font_object_count; i++) {
        size_t font_number = base + page_objects + content_objects + i;
        offsets[font_number] = out.size;
        if ((pdfa && i < 9u) ||
            (i >= 9u && i <= 12u && embedded_font == NULL) ||
            (i >= 13u &&
             (cjk_font == NULL || cjk_glyphs.count == 0u))) {
            qw_pdfw_printf(&out, "%lu 0 obj\nnull\nendobj\n",
                           (unsigned long)font_number);
            continue;
        }
        if (i < 6u) {
            qw_pdfw_printf(&out,
                           "%lu 0 obj\n<< /Type /Font /Subtype /Type1 "
                           "/BaseFont /%s /Encoding /WinAnsiEncoding >>\n"
                           "endobj\n",
                           (unsigned long)font_number,
                           qw_pdfw_font_basenames[i]);
        } else if (i == 6u) {
            qw_pdfw_printf(&out,
                           "%lu 0 obj\n<< /Type /Font /Subtype /Type0 "
                           "/BaseFont /STSong-Light /Encoding /UniGB-UCS2-H "
                           "/DescendantFonts [%lu 0 R] >>\nendobj\n",
                           (unsigned long)font_number,
                           (unsigned long)(font_number + 1u));
        } else if (i == 7u) {
            qw_pdfw_printf(&out,
                           "%lu 0 obj\n<< /Type /Font /Subtype /CIDFontType0 "
                           "/BaseFont /STSong-Light /CIDSystemInfo "
                           "<< /Registry (Adobe) /Ordering (GB1) "
                           "/Supplement 4 >> /FontDescriptor %lu 0 R "
                           "/DW 1000 >>\nendobj\n",
                           (unsigned long)font_number,
                           (unsigned long)(font_number + 1u));
        } else if (i == 8u) {
            qw_pdfw_printf(&out,
                           "%lu 0 obj\n<< /Type /FontDescriptor "
                           "/FontName /STSong-Light /Flags 6 "
                           "/FontBBox [-25 -254 1000 880] /ItalicAngle 0 "
                           "/Ascent 880 /Descent -120 /CapHeight 880 "
                           "/StemV 80 >>\nendobj\n",
                           (unsigned long)font_number);
        } else if (i == 9u) {
            unsigned short widths[224];
            size_t code;
            for (code = 0; code < 224u; code++) {
                widths[code] = 500u;
            }
            for (code = 32u; code <= 255u; code++) {
                uint32_t unicode = (uint32_t)code;
                uint16_t gid;
                if (code >= 0x80u && code <= 0x9Fu) {
                    /* CP1252 special range: find the Unicode value that maps
                     * back to this byte. */
                    uint32_t candidate;
                    int found = 0;
                    for (candidate = 0x2000u; candidate <= 0x2122u;
                         candidate++) {
                        if (qw_pdfw_winansi(candidate) == (int)code) {
                            unicode = candidate;
                            found = 1;
                            break;
                        }
                    }
                    if (!found) {
                        continue;
                    }
                }
                gid = qw_pdf_font_gid(embedded_font, unicode);
                if (gid != 0u) {
                    widths[code - 32u] = qw_pdf_font_advance(embedded_font,
                                                              gid);
                }
            }
            qw_pdfw_printf(&out,
                           "%lu 0 obj\n<< /Type /Font /Subtype /TrueType "
                           "/BaseFont /NotoSans /FirstChar 32 /LastChar 255 "
                           "/Encoding /WinAnsiEncoding /Widths [",
                           (unsigned long)font_number);
            for (code = 0; code < 224u; code++) {
                qw_pdfw_printf(&out, "%u ", (unsigned)widths[code]);
            }
            qw_pdfw_printf(&out, "] /FontDescriptor %lu 0 R",
                           (unsigned long)(font_number + 1u));
            qw_pdfw_printf(&out, " /ToUnicode %lu 0 R",
                           (unsigned long)(font_number + 3u));
            qw_pdfw_puts(&out, " >>\nendobj\n");
        } else if (i == 10u) {
            int ascent = 0;
            int descent = 0;
            int cap_height = 0;
            int x_min = 0;
            int y_min = 0;
            int x_max = 0;
            int y_max = 0;
            qw_pdf_font_metrics(embedded_font, &ascent, &descent,
                                &cap_height);
            qw_pdf_font_bbox(embedded_font, &x_min, &y_min, &x_max, &y_max);
            qw_pdfw_printf(&out,
                           "%lu 0 obj\n<< /Type /FontDescriptor "
                           "/FontName /NotoSans /Flags 32 "
                           "/FontBBox [%d %d %d %d] /ItalicAngle 0 "
                           "/Ascent %d /Descent %d /CapHeight %d "
                           "/StemV 80 /MissingWidth 500 /FontFile2 %lu 0 R "
                           ">>\nendobj\n",
                           (unsigned long)font_number, x_min, y_min, x_max,
                           y_max, ascent, descent, cap_height,
                           (unsigned long)(font_number + 1u));
        } else if (i == 11u) {
            size_t font_size = 0u;
            const uint8_t *font_data =
                have_subset ? font_subset.data
                            : qw_pdf_font_data(embedded_font, &font_size);
            if (have_subset) {
                font_size = font_subset.size;
            }
            qw_pdfw_printf(&out,
                           "%lu 0 obj\n<< /Length %lu /Length1 %lu >>\n"
                           "stream\n",
                           (unsigned long)font_number,
                           (unsigned long)font_size,
                           (unsigned long)font_size);
            if (font_data == NULL ||
                qw_buffer_append(&out, font_data, font_size) !=
                    QW_STATUS_OK) {
                status = QW_STATUS_ERR_OUT_OF_MEMORY;
                goto done;
            }
            qw_pdfw_puts(&out, "\nendstream\nendobj\n");
        } else if (i == 12u) {
            QwBuffer cmap;
            unsigned code;
            qw_buffer_init(&cmap);
            qw_pdfw_puts(&cmap,
                         "/CIDInit /ProcSet findresource begin\n"
                         "12 dict begin\nbegincmap\n"
                         "/CIDSystemInfo << /Registry (Adobe) /Ordering (UCS) "
                         "/Supplement 0 >> def\n"
                         "/CMapName /Adobe-Identity-UCS def\n"
                         "/CMapType 2 def\n"
                         "1 begincodespacerange\n<00> <FF>\n"
                         "endcodespacerange\n");
            qw_pdfw_printf(&cmap, "%lu beginbfchar\n", 224UL);
            for (code = 32u; code <= 255u; code++) {
                uint32_t unicode = code;
                if (code >= 0x80u && code <= 0x9Fu) {
                    uint32_t candidate;
                    unicode = 0xFFFDu;
                    for (candidate = 0x2000u; candidate <= 0x2122u;
                         candidate++) {
                        if (qw_pdfw_winansi(candidate) == (int)code) {
                            unicode = candidate;
                            break;
                        }
                    }
                }
                qw_pdfw_printf(&cmap, "<%02X> <%04X>\n", code,
                               (unsigned)unicode);
            }
            qw_pdfw_puts(&cmap,
                         "endbfchar\nendcmap CMapName currentdict /CMap "
                         "defineresource pop end end\n");
            qw_pdfw_printf(&out,
                           "%lu 0 obj\n<< /Length %lu >>\nstream\n",
                           (unsigned long)font_number,
                           (unsigned long)cmap.size);
            (void)qw_buffer_append(&out, cmap.data, cmap.size);
            qw_pdfw_puts(&out, "\nendstream\nendobj\n");
            qw_buffer_free(&cmap);
        } else if (i == 13u) {
            qw_pdfw_printf(&out,
                           "%lu 0 obj\n<< /Type /Font /Subtype /Type0 "
                           "/BaseFont /NotoSansSC /Encoding /Identity-H "
                           "/DescendantFonts [%lu 0 R] /ToUnicode %lu 0 R "
                           ">>\nendobj\n",
                           (unsigned long)font_number,
                           (unsigned long)(font_number + 1u),
                           (unsigned long)(font_number + 4u));
        } else if (i == 14u) {
            size_t glyph_index;
            qw_pdfw_printf(&out,
                           "%lu 0 obj\n<< /Type /Font /Subtype /CIDFontType2 "
                           "/BaseFont /NotoSansSC /CIDSystemInfo "
                           "<< /Registry (Adobe) /Ordering (Identity) "
                           "/Supplement 0 >> /FontDescriptor %lu 0 R "
                           "/CIDToGIDMap /Identity /DW 1000 /W [",
                           (unsigned long)font_number,
                           (unsigned long)(font_number + 1u));
            for (glyph_index = 0; glyph_index < cjk_glyphs.count;
                 glyph_index++) {
                uint16_t gid = cjk_glyphs.gids[glyph_index];
                unsigned advance = qw_pdf_font_advance(cjk_font, gid);
                if (have_cjk_subset) {
                    gid = cjk_subset.map[gid];
                }
                qw_pdfw_printf(&out, "%u [%u] ", (unsigned)gid, advance);
            }
            qw_pdfw_puts(&out, "] >>\nendobj\n");
        } else if (i == 15u) {
            int ascent = 0;
            int descent = 0;
            int cap_height = 0;
            int x_min = 0;
            int y_min = 0;
            int x_max = 0;
            int y_max = 0;
            qw_pdf_font_metrics(cjk_font, &ascent, &descent, &cap_height);
            qw_pdf_font_bbox(cjk_font, &x_min, &y_min, &x_max, &y_max);
            qw_pdfw_printf(&out,
                           "%lu 0 obj\n<< /Type /FontDescriptor "
                           "/FontName /NotoSansSC /Flags 4 "
                           "/FontBBox [%d %d %d %d] /ItalicAngle 0 "
                           "/Ascent %d /Descent %d /CapHeight %d "
                           "/StemV 80 /FontFile2 %lu 0 R >>\nendobj\n",
                           (unsigned long)font_number, x_min, y_min, x_max,
                           y_max, ascent, descent, cap_height,
                           (unsigned long)(font_number + 1u));
        } else if (i == 16u) {
            size_t font_size = 0u;
            const uint8_t *font_data =
                have_cjk_subset ? cjk_subset.data
                                : qw_pdf_font_data(cjk_font, &font_size);
            if (have_cjk_subset) {
                font_size = cjk_subset.size;
            }
            qw_pdfw_printf(&out,
                           "%lu 0 obj\n<< /Length %lu /Length1 %lu >>\n"
                           "stream\n",
                           (unsigned long)font_number,
                           (unsigned long)font_size,
                           (unsigned long)font_size);
            if (font_data == NULL ||
                qw_buffer_append(&out, font_data, font_size) !=
                    QW_STATUS_OK) {
                status = QW_STATUS_ERR_OUT_OF_MEMORY;
                goto done;
            }
            qw_pdfw_puts(&out, "\nendstream\nendobj\n");
        } else {
            QwBuffer cmap;
            size_t glyph_index;
            qw_buffer_init(&cmap);
            qw_pdfw_puts(&cmap,
                         "/CIDInit /ProcSet findresource begin\n"
                         "12 dict begin\nbegincmap\n"
                         "/CIDSystemInfo << /Registry (Adobe) /Ordering (UCS) "
                         "/Supplement 0 >> def\n"
                         "/CMapName /Adobe-Identity-UCS def\n"
                         "/CMapType 2 def\n"
                         "1 begincodespacerange\n<0000> <FFFF>\n"
                         "endcodespacerange\n");
            qw_pdfw_printf(&cmap, "%lu beginbfchar\n",
                           (unsigned long)cjk_glyphs.count);
            for (glyph_index = 0; glyph_index < cjk_glyphs.count;
                 glyph_index++) {
                uint16_t gid = cjk_glyphs.gids[glyph_index];
                if (have_cjk_subset) {
                    gid = cjk_subset.map[gid];
                }
                qw_pdfw_printf(&cmap, "<%04X> <%04X>\n", (unsigned)gid,
                               cjk_glyphs.codepoints[glyph_index]);
            }
            qw_pdfw_puts(&cmap,
                         "endbfchar\nendcmap CMapName currentdict /CMap "
                         "defineresource pop end end\n");
            qw_pdfw_printf(&out,
                           "%lu 0 obj\n<< /Length %lu >>\nstream\n",
                           (unsigned long)font_number,
                           (unsigned long)cmap.size);
            (void)qw_buffer_append(&out, cmap.data, cmap.size);
            qw_pdfw_puts(&out, "\nendstream\nendobj\n");
            qw_buffer_free(&cmap);
        }
    }
    /* image XObjects */
    for (i = 0; i < image_objects; i++) {
        const QwPdfWImage *image = &writer.images[i];
        size_t image_number = image_start + i;
        offsets[image_number] = out.size;
        if (image->ccitt) {
            qw_pdfw_printf(&out,
                           "%lu 0 obj\n<< /Type /XObject /Subtype /Image "
                           "/Width %u /Height %u /BitsPerComponent 1 "
                           "/ColorSpace /DeviceGray /Filter /CCITTFaxDecode "
                           "/DecodeParms << /K -1 /Columns %u /Rows %u "
                           "/BlackIs1 true >>",
                           (unsigned long)image_number, image->width,
                           image->height, image->width, image->height);
        } else if (image->jbig2) {
            qw_pdfw_printf(&out,
                           "%lu 0 obj\n<< /Type /XObject /Subtype /Image "
                           "/Width %u /Height %u /BitsPerComponent 1 "
                           "/ColorSpace /DeviceGray /Filter /JBIG2Decode "
                           "/DecodeParms << /BlackIs1 true >>",
                           (unsigned long)image_number, image->width,
                           image->height);
        } else {
            qw_pdfw_printf(&out,
                           "%lu 0 obj\n<< /Type /XObject /Subtype /Image "
                           "/Width %u /Height %u /BitsPerComponent %d "
                           "/ColorSpace /%s",
                           (unsigned long)image_number, image->width,
                           image->height, image->bits == 16 ? 16 : 8,
                           image->cmyk
                               ? "DeviceCMYK"
                               : (image->components == 1 ? "DeviceGray"
                                                         : "DeviceRGB"));
            if (image->jpeg) {
                qw_pdfw_puts(&out, " /Filter /DCTDecode");
                if (image->cmyk) {
                    /* Adobe CMYK JPEGs store inverted samples. */
                    qw_pdfw_puts(&out,
                                 " /Decode [1 0 1 0 1 0 1 0]");
                }
            }
        }
        qw_pdfw_printf(&out, " /Length %lu >>\nstream\n",
                       (unsigned long)image->size);
        if (qw_buffer_append(&out, image->data, image->size) != QW_STATUS_OK) {
            status = QW_STATUS_ERR_OUT_OF_MEMORY;
            goto done;
        }
        qw_pdfw_puts(&out, "\nendstream\nendobj\n");
    }
    if (pdfa) {
        QwBuffer xmp;
        qw_buffer_init(&xmp);
        qw_pdfw_puts(&xmp,
                     "<?xpacket begin=\"\xEF\xBB\xBF\" "
                     "id=\"W5M0MpCehiHzreSzNTczkc9d\"?>"
                     "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\">"
                     "<rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-"
                     "syntax-ns#\">"
                     "<rdf:Description rdf:about=\"\" "
                     "xmlns:pdfaid=\"http://www.aiim.org/pdfa/ns/id/\">");
        qw_pdfw_printf(&xmp, "<pdfaid:part>%d</pdfaid:part>", pdfa_part);
        qw_pdfw_puts(&xmp, "<pdfaid:conformance>B</pdfaid:conformance>"
                           "</rdf:Description>"
                           "<rdf:Description rdf:about=\"\" "
                           "xmlns:dc=\"http://purl.org/dc/elements/1.1/\">");
        if (metadata != NULL && metadata->title != NULL &&
            metadata->title[0] != '\0') {
            qw_pdfw_puts(&xmp,
                         "<dc:title><rdf:Alt><rdf:li xml:lang=\"x-default\">");
            qw_pdfw_xml_text(&xmp, metadata->title);
            qw_pdfw_puts(&xmp, "</rdf:li></rdf:Alt></dc:title>");
        }
        if (metadata != NULL && metadata->author != NULL &&
            metadata->author[0] != '\0') {
            qw_pdfw_puts(&xmp,
                         "<dc:creator><rdf:Seq><rdf:li>");
            qw_pdfw_xml_text(&xmp, metadata->author);
            qw_pdfw_puts(&xmp, "</rdf:li></rdf:Seq></dc:creator>");
        }
        if (metadata != NULL && metadata->subject != NULL &&
            metadata->subject[0] != '\0') {
            qw_pdfw_puts(&xmp,
                         "<dc:description><rdf:Alt><rdf:li xml:lang="
                         "\"x-default\">");
            qw_pdfw_xml_text(&xmp, metadata->subject);
            qw_pdfw_puts(&xmp, "</rdf:li></rdf:Alt></dc:description>");
        }
        qw_pdfw_puts(&xmp,
                     "</rdf:Description>"
                     "<rdf:Description rdf:about=\"\" "
                     "xmlns:pdf=\"http://ns.adobe.com/pdf/1.3/\" "
                     "xmlns:xmp=\"http://ns.adobe.com/xap/1.0/\">"
                     "<pdf:Producer>Quirewise</pdf:Producer>"
                     "<xmp:CreatorTool>Quirewise</xmp:CreatorTool>"
                     "</rdf:Description></rdf:RDF></x:xmpmeta>"
                     "<?xpacket end=\"w\"?>");
        offsets[metadata_object] = out.size;
        qw_pdfw_printf(&out,
                       "%lu 0 obj\n<< /Type /Metadata /Subtype /XML "
                       "/Length %lu >>\nstream\n",
                       (unsigned long)metadata_object,
                       (unsigned long)xmp.size);
        (void)qw_buffer_append(&out, xmp.data, xmp.size);
        qw_pdfw_puts(&out, "\nendstream\nendobj\n");
        qw_buffer_free(&xmp);

        offsets[icc_object] = out.size;
        qw_pdfw_printf(&out,
                       "%lu 0 obj\n<< /N 3 /Alternate /DeviceRGB "
                       "/Length %lu >>\nstream\n",
                       (unsigned long)icc_object,
                       (unsigned long)qw_pdf_srgb_icc_size);
        (void)qw_buffer_append(&out, qw_pdf_srgb_icc_bytes,
                               (size_t)qw_pdf_srgb_icc_size);
        qw_pdfw_puts(&out, "\nendstream\nendobj\n");

        offsets[intent_object] = out.size;
        qw_pdfw_printf(&out,
                       "%lu 0 obj\n<< /Type /OutputIntent /S /GTS_PDFA1 "
                       "/OutputConditionIdentifier (sRGB) "
                       "/Info (sRGB IEC61966-2.1) /DestOutputProfile %lu 0 R "
                       ">>\nendobj\n",
                       (unsigned long)intent_object,
                       (unsigned long)icc_object);
    }
    /* link annotations */
    for (i = 0; i < page_objects; i++) {
        size_t j;
        for (j = 0; j < writer.pages[i].link_count; j++) {
            const QwPdfWLink *link = &writer.pages[i].links[j];
            size_t number = annotation_start;
            size_t k;
            for (k = 0; k < i; k++) {
                number += writer.pages[k].link_count;
            }
            number += j;
            offsets[number] = out.size;
            qw_pdfw_printf(&out,
                           "%lu 0 obj\n<< /Type /Annot /Subtype /Link /F 4 "
                           "/Rect [%.2f %.2f %.2f %.2f] /Border [0 0 0] "
                           "/A << /S /URI /URI ",
                           (unsigned long)number, link->x0,
                           QW_PDFW_PAGE_HEIGHT - link->y1, link->x1,
                           QW_PDFW_PAGE_HEIGHT - link->y0);
            qw_pdfw_string(&out, link->uri, NULL);
            qw_pdfw_puts(&out, " >> >>\nendobj\n");
        }
    }
    /* info */
    offsets[info_object] = out.size;
    qw_pdfw_printf(&out, "%lu 0 obj\n", (unsigned long)info_object);
    qw_pdfw_write_info(&out, metadata);
    qw_pdfw_puts(&out, "\nendobj\n");
    /* xref */
    {
        size_t xref_offset = out.size;
        qw_pdfw_printf(&out, "xref\n0 %lu\n0000000000 65535 f \n",
                       (unsigned long)(total_objects + 1u));
        for (i = 1; i <= total_objects; i++) {
            qw_pdfw_printf(&out, "%010lu 00000 n \n", (unsigned long)offsets[i]);
        }
        if (pdfa) {
            const char *identifier = qw_document_id(document);
            char id_hex[33];
            memset(id_hex, '0', 32u);
            id_hex[32] = '\0';
            if (identifier != NULL && strncmp(identifier, "sha256:", 7u) == 0 &&
                strlen(identifier + 7u) >= 32u) {
                memcpy(id_hex, identifier + 7u, 32u);
            }
            qw_pdfw_printf(
                &out,
                "trailer\n<< /Size %lu /Root 1 0 R /Info %lu 0 R "
                "/ID [<%s> <%s>] >>\n"
                "startxref\n%lu\n%%%%EOF\n",
                (unsigned long)(total_objects + 1u),
                (unsigned long)info_object, id_hex, id_hex,
                (unsigned long)xref_offset);
        } else {
            qw_pdfw_printf(&out,
                           "trailer\n<< /Size %lu /Root 1 0 R /Info %lu 0 R "
                           ">>\nstartxref\n%lu\n%%%%EOF\n",
                           (unsigned long)(total_objects + 1u),
                           (unsigned long)info_object,
                           (unsigned long)xref_offset);
        }
    }
    status = qw_sink_write_all(sink, out.data, out.size);

done:
    for (i = 0; i < writer.page_count; i++) {
        qw_buffer_free(&writer.pages[i].content);
    }
    qw_buffer_free(&out);
    if (have_subset) {
        qw_pdf_font_subset_free(&font_subset);
    }
    if (have_cjk_subset) {
        qw_pdf_font_subset_free(&cjk_subset);
    }
    qw_pdfw_cjk_subset = NULL;
    qw_pdf_font_free(embedded_font);
    qw_pdf_font_free(cjk_font);
    qw_pdfw_embedded_font = NULL;
    qw_pdfw_cjk_font = NULL;
    qw_pdfw_glyphs_free(&cjk_glyphs);
    qw_arena_destroy(arena);
    return status;
}
