#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if !defined(_WIN32)
#include <unistd.h>
#else
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <io.h>
#include <fcntl.h>
#endif

#include "quirewise/core/flate.h"
#include "quirewise/ccitt/ccitt.h"
#include "quirewise/jbig2/jbig2.h"
#include "quirewise/pdf/pdf.h"
#include "font/pdf_font.h"
#include "quirewise/pdf/internal/pdf_internal.h"
#include "pdf_write_private.h"
#ifdef QUIREWISE_PDF_USE_LAYOUT
#include "quirewise/layout/layout.h"
#endif
#ifdef QUIREWISE_PDF_USE_UAX14_LINE_BREAK
#include "quirewise/unicode/unicode.h"
#endif

extern const unsigned char qw_pdf_embedded_font_bytes[];
extern const unsigned long qw_pdf_embedded_font_size;
extern const unsigned char qw_pdf_cjk_font_bytes[];
extern const unsigned long qw_pdf_cjk_font_size;
extern const unsigned char qw_pdf_srgb_icc_bytes[];
extern const unsigned long qw_pdf_srgb_icc_size;

/* The embedded faces are process-global only for measuring; writes are not
 * re-entrant across threads in the current core anyway. */
QW_PDF_WRITE_LOCAL QwPdfFont *qw_pdfw_embedded_font;
QW_PDF_WRITE_LOCAL QwPdfFont *qw_pdfw_arabic_font;
extern const unsigned char qw_pdf_arabic_font_bytes[];
extern const unsigned long qw_pdf_arabic_font_size;
QW_PDF_WRITE_LOCAL QwPdfFont *qw_pdfw_cjk_font;
QW_PDF_WRITE_LOCAL QwPdfFontSubset *qw_pdfw_cjk_subset;

/*
 * PDF writer: projects the Flow view to a deterministic PDF 1.7 document.
 *
 * Layout: A4 pages with 72pt margins, base-14 fonts (Helvetica family and
 * Courier), word-wrapped paragraphs, headings, lists, tables with rules,
 * fenced code, quotes, rules and page breaks. Hyperlinks become /Link
 * annotations with /URI actions. Heading blocks (levels 1..6) become nested
 * /Outlines bookmark items with /First//Last//Prev//Next and page /Fit
 * destinations; non-ASCII bookmark titles are UTF-16BE hex strings with BOM,
 * and up to 4096 headings are recorded. Metadata is written to the Info
 * dictionary.
 *
 * JPEG images are embedded directly (DCTDecode); PNG (gray/RGB/palette/RGBA)
 * is decoded with core flate and embedded as raw DeviceRGB. Uncompressed
 * 1/4/8/24/32-bit BI_RGB, 16/32-bit RGB-masked BI_BITFIELDS and 8-bit
 * BI_RLE8 / 4-bit BI_RLE4 BMP images (bottom-up or top-down for uncompressed
 * rows; palettes expanded, RLE runs/absolute/delta/EOL/EOB) are converted to
 * raw DeviceRGB; nonzero 32-bit alpha composites over white
 * (all-zero alpha is opaque); other encodings fall back to a placeholder and
 * `pdf/image_not_embedded`.
 * No timestamps, ids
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
static double qw_pdfw_plain_measure(const char *text, size_t size, double size_pt,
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
#if defined(_WIN32)
    char name[MAX_PATH];
#else
    char name[] = "/tmp/quirewise-font-XXXXXX";
    int fd;
#endif
    FILE *file;
    QwPdfFont *font;
#if defined(_WIN32)
    {
        char directory[MAX_PATH];
        DWORD directory_length = GetTempPathA(MAX_PATH, directory);
        static volatile LONG sequence = 0;
        int attempt;
        file = NULL;
        if (directory_length == 0u || directory_length >= MAX_PATH)
            return NULL;
        for (attempt = 0; attempt < 32; attempt++) {
            HANDLE handle;
            int descriptor;
            int written;
            sequence = InterlockedIncrement(&sequence);
            written = snprintf(name, sizeof(name),
                               "%squirewise-font-%lu-%llu-%08lx.tmp", directory,
                               (unsigned long)GetCurrentProcessId(),
                               (unsigned long long)GetTickCount64(),
                               (unsigned long)sequence);
            if (written <= 0 || (size_t)written >= sizeof(name)) {
                return NULL;
            }
            handle = CreateFileA(name, GENERIC_READ | GENERIC_WRITE, 0, NULL,
                                 CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
            if (handle == INVALID_HANDLE_VALUE) {
                DWORD error = GetLastError();
                if (error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS)
                    continue;
                return NULL;
            }
            descriptor = _open_osfhandle((intptr_t)handle,
                                         _O_WRONLY | _O_BINARY);
            if (descriptor < 0) {
                CloseHandle(handle);
                DeleteFileA(name);
                return NULL;
            }
            file = _fdopen(descriptor, "wb");
            if (file == NULL) {
                _close(descriptor);
                DeleteFileA(name);
                return NULL;
            }
            break;
        }
        if (file == NULL)
            return NULL;
    }
#else
    fd = mkstemp(name);
    if (fd < 0) {
        return NULL;
    }
    file = fdopen(fd, "wb");
#endif
    if (file == NULL) {
#if !defined(_WIN32)
        close(fd);
        remove(name);
#endif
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
#ifdef QUIREWISE_PDF_USE_UAX14_LINE_BREAK
        if (unicode == 0x00ADu) unicode = '-';
#endif
        if (qw_pdfw_winansi_code(unicode) >= 0) {
            gid = qw_pdf_font_gid(qw_pdfw_embedded_font, unicode);
            if (gid != 0u) qw_pdfw_add_glyph(glyphs, gid, unicode);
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
        unsigned int *codepoints;
        if (gids == NULL) return;
        glyphs->gids = gids;
        codepoints = (unsigned int *)realloc(
            glyphs->codepoints, capacity * sizeof(unsigned int));
        if (codepoints == NULL) return;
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

/* The text drawn before a list item's first line. A non-empty marker is
 * verbatim except the single "-" unordered token (a Markdown/DOCX bullet,
 * not a display marker); otherwise synthesize bullet or "<ordinal>.".
 * `buffer` holds only the synthesized form and must hold `size` bytes. */
static const char *qw_pdfw_list_marker(const QwBlock *block, char *buffer,
                                       size_t size) {
    if (block->list.marker != NULL && block->list.marker[0] != '\0' &&
        !(block->list.kind == QW_LIST_UNORDERED &&
          strcmp(block->list.marker, "-") == 0))
        return block->list.marker;
    if (block->list.kind == QW_LIST_ORDERED) {
        size_t ordinal = block->list.ordinal > 0 ? block->list.ordinal : 1;
        snprintf(buffer, size, "%lu.", (unsigned long)ordinal);
    } else {
        snprintf(buffer, size, "\xE2\x80\xA2");
    }
    return buffer;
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
                /* The renderer draws the marker outside any run: collect it
                 * here (custom block->list.marker or synthesized), or the
                 * subset misses its glyphs. */
                char marker_buffer[32];
                const char *marker = qw_pdfw_list_marker(
                    block, marker_buffer, sizeof(marker_buffer));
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

#include "pdf_write_shape.h"

static double qw_pdfw_measure(const char *text, size_t size, double size_pt,
                              uint32_t flags, int code) {
    double width;
    if (!code && qw_pdfw_shape(text, size, size_pt, NULL, NULL, 0, 0, &width) > 0)
        return width;
    return qw_pdfw_plain_measure(text, size, size_pt, flags, code);
}

QW_PDF_WRITE_LOCAL double qw_pdfw_positioned_text_width(const char *text,
                                                        size_t size,
                                                        double font_size) {
    return qw_pdfw_plain_measure(text, size, font_size, 0u, 0);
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
    if (!code && writer->flow_glyphs) {
        int shaped = qw_pdfw_shape(text, size, font_size, writer, &page->content,
                                    x, page_height - y_from_top, &width);
        if (shaped < 0) return QW_STATUS_ERR_OUT_OF_MEMORY;
        if (shaped) {
            use_cjk = 0;
            goto decorate;
        }
    }
    width = qw_pdfw_plain_measure(text, size, font_size, flags, code);
    if (width <= 0) {
        return QW_STATUS_OK;
    }
    {
        char *copy = qw_arena_strndup(writer->arena, text, size);
        int glyph_lossy = 0;
        const QwPdfFont *face = use_cjk ? qw_pdfw_cjk_font
                                        : qw_pdfw_embedded_font;
        if (copy == NULL) {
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
decorate:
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

#ifdef QUIREWISE_PDF_USE_LAYOUT
/* Layout-ON paragraph placement. The token stream is the legacy one: each
 * maximal non-space/non-newline run is a WORD whose width is qw_pdfw_measure;
 * every space character after a word becomes a QWL_WRAP_SPACE item (which
 * advances the composer cursor without being a wrap opportunity or a word),
 * and '\n' is a HARD_BREAK. Leading spaces and spaces after a hard break are
 * dropped like the legacy loop. Word x positions, soft/hard line breaks and
 * the paragraph height come from qwl_layout_paragraph; space text operations
 * are still emitted at word_end + k*space_width, the positions the legacy
 * loop produced. */
typedef struct QwPdfWParagraphItem {
    QwlWrapItem wrap;
    const char *text;      /* NULL for HARD_BREAK and for space items */
    size_t length;
    const QwRun *run;
    uint32_t flags;
    int is_space;
    int hyphen_if_broken;
} QwPdfWParagraphItem;

static int qw_pdfw_para_item(QwPdfWParagraphItem **items, size_t *count,
                             size_t *capacity,
                             const QwPdfWParagraphItem *item) {
    QwPdfWParagraphItem *grown;
    size_t next;
    if (*count < *capacity) {
        (*items)[(*count)++] = *item;
        return 1;
    }
    if (*capacity > SIZE_MAX / 2u / sizeof(*grown)) return 0;
    next = *capacity > 0u ? *capacity * 2u : 32u;
    grown = (QwPdfWParagraphItem *)realloc(*items,
                                            next * sizeof(QwPdfWParagraphItem));
    if (grown == NULL) {
        return 0;
    }
    *items = grown;
    *capacity = next;
    (*items)[(*count)++] = *item;
    return 1;
}

#if defined(QUIREWISE_PDF_USE_UAX14_LINE_BREAK)
#define QW_PDFW_UAX14_STACK_SCALARS 64u

/* Pure ASCII alphanumeric runs have no internal default UAX #14 break:
 * letters are AL and digits NU, LB23/LB25/LB28 keep AL/HL/NU adjacent on
 * either side. The common ordinary-word case can therefore skip decoding,
 * break queries and temporary arrays altogether. */
static int qw_pdfw_uax14_ascii_alnum(const char *text, size_t size) {
    size_t i;
    if (size == 0u) return 0;
    for (i = 0u; i < size; i++) {
        unsigned char c = (unsigned char)text[i];
        if (!((c >= (unsigned char)'A' && c <= (unsigned char)'Z') ||
              (c >= (unsigned char)'a' && c <= (unsigned char)'z') ||
              (c >= (unsigned char)'0' && c <= (unsigned char)'9'))) {
            return 0;
        }
    }
    return 1;
}

typedef struct QwPdfWUax14Text {
    uint32_t scalar_stack[QW_PDFW_UAX14_STACK_SCALARS];
    size_t byte_stack[QW_PDFW_UAX14_STACK_SCALARS + 1u];
    size_t break_stack[QW_PDFW_UAX14_STACK_SCALARS];
    uint32_t *scalars;
    size_t *byte_offsets;
    size_t *breaks;
    size_t break_count;
} QwPdfWUax14Text;

static void qw_pdfw_uax14_release(QwPdfWUax14Text *text) {
    if (text->breaks != text->break_stack) free(text->breaks);
    if (text->byte_offsets != text->byte_stack) free(text->byte_offsets);
    if (text->scalars != text->scalar_stack) free(text->scalars);
    text->scalars = text->scalar_stack;
    text->byte_offsets = text->byte_stack;
    text->breaks = text->break_stack;
    text->break_count = 0u;
}

/*
 * Prepare default UAX #14 pieces for one space-free UTF-8 run.
 * Returns 1 with text->breaks/break_count/byte_offsets populated (call
 * qw_pdfw_uax14_release when done), 0 when the caller should use the legacy
 * whole-word path (ASCII alphanumeric fast path, invalid UTF-8 or unusable
 * result), or -1 on allocation failure (already released). Temporary arrays
 * live on the stack up to 64 scalars/breaks.
 */
static int qw_pdfw_uax14_prepare(const char *text, size_t size,
                                 QwPdfWUax14Text *out) {
    const uint8_t *bytes = (const uint8_t *)text;
    size_t scalar_count;
    size_t i, offset = 0u, written;
    int valid = 0;

    out->scalars = out->scalar_stack;
    out->byte_offsets = out->byte_stack;
    out->breaks = out->break_stack;
    out->break_count = 0u;
    if (qw_pdfw_uax14_ascii_alnum(text, size)) {
        return 0;
    }
    scalar_count = qwu_utf8_scalar_count(bytes, size, &valid);
    if (!valid || scalar_count == 0u) {
        return 0;
    }
    if (scalar_count > QW_PDFW_UAX14_STACK_SCALARS) {
        out->scalars = (uint32_t *)malloc(scalar_count * sizeof(uint32_t));
        out->byte_offsets =
            (size_t *)malloc((scalar_count + 1u) * sizeof(size_t));
        if (out->scalars == NULL || out->byte_offsets == NULL) {
            qw_pdfw_uax14_release(out);
            return -1;
        }
    }
    for (i = 0u; i < scalar_count; i++) {
        uint32_t scalar = 0u;
        size_t used = qwu_utf8_decode_scalar(bytes + offset, size - offset,
                                             &scalar);
        if (used == 0u || used > size - offset) {
            qw_pdfw_uax14_release(out);
            return 0;
        }
        out->scalars[i] = scalar;
        out->byte_offsets[i] = offset;
        offset += used;
    }
    if (offset != size) {
        qw_pdfw_uax14_release(out);
        return 0;
    }
    out->byte_offsets[scalar_count] = size;
    written = qwu_line_break_offsets(out->scalars, scalar_count, out->breaks,
                                     QW_PDFW_UAX14_STACK_SCALARS);
    if (written == 0u) {
        qw_pdfw_uax14_release(out);
        return 0;
    }
    if (written > QW_PDFW_UAX14_STACK_SCALARS) {
        out->breaks = (size_t *)malloc(written * sizeof(size_t));
        if (out->breaks == NULL) {
            qw_pdfw_uax14_release(out);
            return -1;
        }
        if (qwu_line_break_offsets(out->scalars, scalar_count, out->breaks,
                                   written) != written) {
            qw_pdfw_uax14_release(out);
            return 0;
        }
    }
    out->break_count = written;
    if (out->breaks[out->break_count - 1u] != scalar_count) {
        qw_pdfw_uax14_release(out);
        return 0;
    }
    for (i = 0u, written = 0u; i < out->break_count; i++) {
        size_t end = out->breaks[i];
        if (end <= written || end > scalar_count ||
            out->byte_offsets[end] <= out->byte_offsets[written]) {
            qw_pdfw_uax14_release(out);
            return 0;
        }
        written = end;
    }
    return 1;
}

/*
 * Split one space-free run into measured pieces at the default UAX #14
 * opportunities. The first piece is a WORD; later pieces are CONTINUATION
 * items so Layout keeps them adjacent without inserting space_width gaps and
 * may still wrap before any of them. Invalid UTF-8 or an unusable result
 * falls back to the legacy single-word item. Temporaries are freed here.
 */
static int qw_pdfw_para_uax14_items(QwPdfWParagraphItem **items,
                                    size_t *count, size_t *capacity,
                                    const char *text, size_t size,
                                    const QwRun *run, uint32_t flags,
                                    double font_size, int code) {
    const uint8_t *bytes = (const uint8_t *)text;
    size_t scalar_count;
    uint32_t scalar_stack[QW_PDFW_UAX14_STACK_SCALARS];
    size_t byte_stack[QW_PDFW_UAX14_STACK_SCALARS + 1u];
    size_t break_stack[QW_PDFW_UAX14_STACK_SCALARS];
    uint32_t *scalars = scalar_stack;
    size_t *byte_offsets = byte_stack;
    size_t *breaks = break_stack;
    size_t i, offset = 0u, needed, written, segment = 0u;
    int valid = 0;
    int status = QW_STATUS_OK;

    if (qw_pdfw_uax14_ascii_alnum(text, size)) {
        goto fallback;
    }
    scalar_count = qwu_utf8_scalar_count(bytes, size, &valid);
    if (!valid || scalar_count == 0u) {
        goto fallback;
    }
    if (scalar_count > QW_PDFW_UAX14_STACK_SCALARS) {
        scalars = (uint32_t *)malloc(scalar_count * sizeof(uint32_t));
        byte_offsets = (size_t *)malloc((scalar_count + 1u) * sizeof(size_t));
        if (scalars == NULL || byte_offsets == NULL) {
            status = QW_STATUS_ERR_OUT_OF_MEMORY;
            goto done;
        }
    }
    for (i = 0u; i < scalar_count; i++) {
        uint32_t scalar = 0u;
        size_t used = qwu_utf8_decode_scalar(bytes + offset, size - offset,
                                             &scalar);
        if (used == 0u || used > size - offset) {
            goto fallback;
        }
        scalars[i] = scalar;
        byte_offsets[i] = offset;
        offset += used;
    }
    if (offset != size) {
        goto fallback;
    }
    byte_offsets[scalar_count] = size;
    written = qwu_line_break_offsets(scalars, scalar_count, breaks,
                                     QW_PDFW_UAX14_STACK_SCALARS);
    if (written == 0u) {
        goto fallback;
    }
    if (written > QW_PDFW_UAX14_STACK_SCALARS) {
        needed = written;
        breaks = (size_t *)malloc(needed * sizeof(size_t));
        if (breaks == NULL) {
            status = QW_STATUS_ERR_OUT_OF_MEMORY;
            goto done;
        }
        written = qwu_line_break_offsets(scalars, scalar_count, breaks,
                                         needed);
        if (written != needed) {
            goto fallback;
        }
    } else {
        needed = written;
    }
    if (breaks[needed - 1u] != scalar_count) {
        goto fallback;
    }
    for (i = 0u; i < needed; i++) {
        if (breaks[i] <= segment || breaks[i] > scalar_count ||
            byte_offsets[breaks[i]] <= byte_offsets[segment]) {
            goto fallback;
        }
        segment = breaks[i];
    }
    segment = 0u;
    for (i = 0u; i < needed; i++) {
        size_t scalar_end = breaks[i];
        size_t byte_start = byte_offsets[segment];
        size_t byte_end = byte_offsets[scalar_end];
        QwPdfWParagraphItem piece;
        memset(&piece, 0, sizeof(piece));
        /* U+00AD is discretionary: retain the break but paint '-' only
         * when this piece actually ends a soft-wrapped line. */
        if (scalars[scalar_end - 1u] == 0x00ADu) {
            piece.hyphen_if_broken = scalar_end < scalar_count;
            byte_end = byte_offsets[scalar_end - 1u];
        }
        piece.wrap.kind = segment == 0u ? QWL_WRAP_WORD
                                        : QWL_WRAP_CONTINUATION;
        piece.wrap.width = qw_pdfw_measure(text + byte_start,
                                           byte_end - byte_start, font_size,
                                           flags, code);
        piece.text = text + byte_start;
        piece.length = byte_end - byte_start;
        piece.run = run;
        piece.flags = flags;
        if (!qw_pdfw_para_item(items, count, capacity, &piece)) {
            status = QW_STATUS_ERR_OUT_OF_MEMORY;
            goto done;
        }
        segment = scalar_end;
    }
    goto done;

fallback:
    {
        QwPdfWParagraphItem whole;
        memset(&whole, 0, sizeof(whole));
        whole.wrap.kind = QWL_WRAP_WORD;
        whole.wrap.width = qw_pdfw_measure(text, size, font_size, flags, code);
        whole.text = text;
        whole.length = size;
        whole.run = run;
        whole.flags = flags;
        if (!qw_pdfw_para_item(items, count, capacity, &whole)) {
            status = QW_STATUS_ERR_OUT_OF_MEMORY;
        }
    }

done:
    if (breaks != break_stack) free(breaks);
    if (byte_offsets != byte_stack) free(byte_offsets);
    if (scalars != scalar_stack) free(scalars);
    return status;
}
#endif

/* Single-column and multi-column composition share measured tokens and
 * emission. Layout keeps offsets into these temporary arrays only. */
static int qw_pdfw_prepare_paragraph(const QwRun *runs, size_t count,
                                      double font_size, uint32_t base_flags,
                                      int code, QwPdfWParagraphItem **result,
                                      QwlWrapItem **measures, size_t *length) {
    QwPdfWParagraphItem *items = NULL;
    QwlWrapItem *wrap = NULL;
    size_t item_count = 0u, item_capacity = 0u, i;
    int have_word = 0;
    int status = QW_STATUS_OK;

    for (i = 0u; i < count; ++i) {
        const QwRun *run = &runs[i];
        const char *text = run->text != NULL ? run->text : "";
        uint32_t flags = run->style.flags | base_flags;
        size_t position = 0u;
        while (text[position] != '\0') {
            size_t start = position;
            size_t end;
            QwPdfWParagraphItem item;
            while (text[position] != '\0' && text[position] != ' ' &&
                   text[position] != '\n' && text[position] != '\r') {
                position++;
            }
            end = position;
            memset(&item, 0, sizeof(item));
            if (end > start) {
#ifdef QUIREWISE_PDF_USE_UAX14_LINE_BREAK
                status = qw_pdfw_para_uax14_items(
                    &items, &item_count, &item_capacity, text + start,
                    end - start, run, flags, font_size, code);
                if (status != QW_STATUS_OK) {
                    goto done;
                }
#else
                item.wrap.kind = QWL_WRAP_WORD;
                item.wrap.width = qw_pdfw_measure(text + start, end - start,
                                                  font_size, flags, code);
                item.text = text + start;
                item.length = end - start;
                item.run = run;
                item.flags = flags;
                if (!qw_pdfw_para_item(&items, &item_count, &item_capacity,
                                       &item)) {
                    status = QW_STATUS_ERR_OUT_OF_MEMORY;
                    goto done;
                }
#endif
                have_word = 1;
            }
            if (text[position] == '\r') {
                /* CRLF and a lone CR are hard line breaks, like '\n'. For a
                 * CRLF pair skip the CR and let the '\n' branch below emit
                 * the single hard break. */
                if (text[position + 1] != '\n') {
                    memset(&item, 0, sizeof(item));
                    item.wrap.kind = QWL_WRAP_HARD_BREAK;
                    if (!qw_pdfw_para_item(&items, &item_count, &item_capacity,
                                           &item)) {
                        status = QW_STATUS_ERR_OUT_OF_MEMORY;
                        goto done;
                    }
                    have_word = 0;
                }
                position++;
                continue;
            }
            if (text[position] == '\n') {
                memset(&item, 0, sizeof(item));
                item.wrap.kind = QWL_WRAP_HARD_BREAK;
                if (!qw_pdfw_para_item(&items, &item_count, &item_capacity,
                                       &item)) {
                    status = QW_STATUS_ERR_OUT_OF_MEMORY;
                    goto done;
                }
                have_word = 0;
                position++;
                continue;
            }
            if (text[position] == ' ') {
                while (text[position] == ' ') {
                    if (have_word) {
                        /* One zero-width item per space: each adds one
                         * inter-item gap, matching the legacy cursor. */
                        memset(&item, 0, sizeof(item));
                        item.wrap.kind = QWL_WRAP_SPACE;
                        item.wrap.width = 0.0;
                        item.is_space = 1;
                        item.run = run;
                        item.flags = flags;
                        if (!qw_pdfw_para_item(&items, &item_count,
                                               &item_capacity, &item)) {
                            status = QW_STATUS_ERR_OUT_OF_MEMORY;
                            goto done;
                        }
                    }
                    position++;
                }
            }
        }
    }
    if (item_count > 0u) {
        wrap = (QwlWrapItem *)malloc(item_count * sizeof(QwlWrapItem));
        if (wrap == NULL) {
            status = QW_STATUS_ERR_OUT_OF_MEMORY;
            goto done;
        }
        for (i = 0u; i < item_count; ++i) {
            wrap[i] = items[i].wrap;
        }
    }
    *result = items;
    *measures = wrap;
    *length = item_count;
    return QW_STATUS_OK;
done:
    free(items);
    free(wrap);
    return status;
}

static int qw_pdfw_emit_line(QwPdfWriter *writer, const QwlLineBox *box,
                              double x, double right, double line_y,
                              const QwPdfWParagraphItem *items,
                              double font_size, int code) {
    double space_width = font_size * 0.278;
    size_t i;
    size_t first = box->first_item;
    size_t limit = first + box->item_count;
    double cursor = x;
    double word_end = 0.0;
    size_t spaces_emitted = 0u;
    int word_on_line = 0;
    int first_item = 1;
    for (i = first; i < limit; ++i) {
        const QwPdfWParagraphItem *item = &items[i];
        double word_x;
        if (item->wrap.kind == QWL_WRAP_HARD_BREAK) {
            continue; /* hard-break terminator item */
        }
        if (!first_item &&
            item->wrap.kind != QWL_WRAP_CONTINUATION) {
            cursor += space_width;
        }
        first_item = 0;
        if (item->is_space) {
            if (word_on_line) {
                if (qw_pdfw_text_at(writer,
                                    word_end +
                                        (double)spaces_emitted *
                                            space_width,
                                    line_y, " ", 1, font_size, item->flags,
                                    code, NULL) != QW_STATUS_OK) {
                    return QW_STATUS_ERR_OUT_OF_MEMORY;
                }
                spaces_emitted++;
            }
            continue;
        }
        word_x = cursor;
        if (qw_pdfw_text_at(writer, word_x, line_y, item->text,
                            item->length, font_size, item->flags, code,
                            item->run != NULL ? item->run->href : NULL) !=
            QW_STATUS_OK) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        cursor = word_x + item->wrap.width;
        if (item->hyphen_if_broken && i + 1u == limit &&
            box->end == QWL_LINE_END_SOFT &&
            cursor + qw_pdfw_measure("-", 1u, font_size, item->flags, code)
                <= right) {
            if (qw_pdfw_text_at(writer, cursor, line_y, "-", 1u, font_size,
                                item->flags, code, item->run->href) !=
                QW_STATUS_OK) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
        }
        word_end = cursor;
        spaces_emitted = 0u;
        word_on_line = 1;
    }
    return QW_STATUS_OK;
}

typedef struct QwPdfWColumnText {
    QwPdfWParagraphItem *items;
    QwlWrapItem *wrap;
} QwPdfWColumnText;

/* A run of adjacent body paragraphs shares a grid. A heading, table or
 * other full-width block closes that grid below its deepest occupied row.
 * If a full-width block took space on the first page, recompose the suffix
 * once at the full page height. Its first item is already a line boundary. */
QW_PDF_WRITE_LOCAL int qw_pdfw_columns(QwPdfWriter *writer,
                                       const QwBlock *blocks, size_t count,
                                       double *y) {
    const double bottom = QW_PDFW_PAGE_HEIGHT - QW_PDFW_MARGIN;
    const double size = 11.0;
    QwlDocumentGrid grid = {0};
    QwlParagraphBlock *paragraphs = NULL;
    QwPdfWColumnText *text = NULL;
    QwlFlowParagraphLine *lines = NULL;
    size_t i, j, total, page = 0u;
    int status = QW_STATUS_OK;
    if (count == 0u) return status;
    grid.left = QW_PDFW_MARGIN;
    grid.column_gap = 18.0;
    grid.column_count = 2u;
    grid.column_width =
        (QW_PDFW_PAGE_WIDTH - 2.0 * grid.left - grid.column_gap) / 2.0;
    grid.leading = qw_pdfw_line_height(size);
    grid.space_width = size * 0.278;
    grid.collapse_spacing = 1;
    paragraphs = (QwlParagraphBlock *)calloc(count, sizeof(*paragraphs));
    text = (QwPdfWColumnText *)calloc(count, sizeof(*text));
    if (paragraphs == NULL || text == NULL) {
        status = QW_STATUS_ERR_OUT_OF_MEMORY;
        goto done;
    }
    for (i = 0u; i < count; ++i) {
        QwlParagraphBlock *block = &paragraphs[i];
        status = qw_pdfw_prepare_paragraph(
            blocks[i].runs, blocks[i].run_count, size, 0u, 0,
            &text[i].items, &text[i].wrap, &block->item_count);
        if (status != QW_STATUS_OK) goto done;
        block->items = text[i].wrap;
        block->orphan_lines = 2u;
        block->widow_lines = 2u;
        block->space_after_rows = 1u;
        for (j = 0u; j < block->item_count; ++j) {
            if (block->items[j].width > grid.column_width) {
                /* A single indivisible token would paint over its neighbour.
                 * Fall back before emitting anything from this run. */
                if (writer->report != NULL) {
                    qw_report_add_warning(writer->report, "pdf/column_overflow",
                        "A wide word required full-width paragraphs", NULL);
                }
                for (j = 0u; j < count; ++j) {
                    status = qw_pdfw_block(writer, blocks, count, j, y);
                    if (status != QW_STATUS_OK) break;
                }
                goto done;
            }
        }
    }
    grid.top = *y;
    if (bottom - grid.top < 2.0 * grid.leading) grid.top = QW_PDFW_MARGIN;
    grid.column_height = bottom - grid.top;
    total = qwl_flow_paragraphs(paragraphs, count, &grid, NULL, 0u);
    if (total == 0u) goto done;
    if (total == QWL_LINE_COUNT_INVALID || total > SIZE_MAX / sizeof(*lines)) {
        status = QW_STATUS_ERR_INVALID_ARGUMENT;
        goto done;
    }
    lines = (QwlFlowParagraphLine *)malloc(total * sizeof(*lines));
    if (lines == NULL) {
        status = QW_STATUS_ERR_OUT_OF_MEMORY;
        goto done;
    }
    if (qwl_flow_paragraphs(paragraphs, count, &grid, lines, total) != total) {
        status = QW_STATUS_ERR_INTERNAL;
        goto done;
    }
    if (grid.top != *y) {
        status = qw_pdfw_new_page(writer);
        if (status != QW_STATUS_OK) goto done;
        *y = grid.top;
    }
    for (i = 0u; i < total; ++i) {
        QwlFlowParagraphLine *line = &lines[i];
        size_t paragraph = line->paragraph_index;
        if (line->page_index != page) {
            status = qw_pdfw_new_page(writer);
            if (status != QW_STATUS_OK) goto done;
            *y = QW_PDFW_MARGIN;
            page = line->page_index;
            if (grid.top != QW_PDFW_MARGIN) {
                size_t skip = line->box.first_item;
                /* Drop only the already emitted prefix. Retain the owner
                 * pointers for release and the original paragraph indices. */
                for (j = 0u; j < paragraph; ++j) paragraphs[j].item_count = 0u;
                paragraphs[paragraph].items += skip;
                paragraphs[paragraph].item_count -= skip;
                grid.top = QW_PDFW_MARGIN;
                grid.column_height = bottom - grid.top;
                if (qwl_flow_paragraphs(paragraphs, count, &grid, line,
                                        total - i) != total - i) {
                    status = QW_STATUS_ERR_INTERNAL;
                    goto done;
                }
                for (j = i; j < total && lines[j].paragraph_index == paragraph;
                     ++j) {
                    lines[j].box.first_item += skip;
                }
                page = 0u;
            }
        }
        status = qw_pdfw_emit_line(writer, &line->box, line->x,
                                    line->x + grid.column_width, line->y,
                                    text[paragraph].items, size, 0);
        if (status != QW_STATUS_OK) goto done;
        if (line->y + grid.leading > *y) *y = line->y + grid.leading;
    }
    *y += 4.0;
    writer->cursor_x = QW_PDFW_MARGIN;
    writer->cursor_y = *y;
done:
    if (text != NULL) {
        for (i = 0u; i < count; ++i) {
            free(text[i].items);
            free(text[i].wrap);
        }
    }
    free(lines);
    free(text);
    free(paragraphs);
    return status;
}

static int qw_pdfw_paragraph_layout(QwPdfWriter *writer, double x, double *y,
                                    double right, const QwRun *runs, size_t count,
                                    double font_size, uint32_t base_flags,
                                    int code) {
    QwPdfWParagraphItem *items = NULL;
    size_t item_count = 0u;
    size_t line_count, line_index, i;
    int status = QW_STATUS_OK;
    double space_width = font_size * 0.278;
    double line_height = qw_pdfw_line_height(font_size);
    double base_y = *y;
    double shift = 0.0;
    QwlParagraphStyle style;
    QwlParagraphLine *lines = NULL;
    QwlWrapItem *wrap = NULL;
    QwlPageSlice *slices = NULL;
    size_t page_count = 0u, page_index = 0u, first_page_lines = 0u;
    int use_slices = 0;

    memset(&style, 0, sizeof(style));
    if (qw_pdfw_ensure_page(writer) != QW_STATUS_OK) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    status = qw_pdfw_prepare_paragraph(runs, count, font_size, base_flags,
                                         code, &items, &wrap, &item_count);
    if (status != QW_STATUS_OK) return status;
    if (item_count == 0u) {
        /* Only dropped leading spaces: the legacy loop advances nothing. */
        writer->cursor_x = x;
        writer->cursor_y = *y;
        goto done;
    }
    style.left = x;
    style.right = right;
    style.first_line_indent = 0.0;
    style.space_width = space_width;
    style.leading = line_height;
    line_count = qwl_layout_paragraph(wrap, item_count, &style,
                                      QWL_LINE_ALIGN_START, base_y, NULL, 0u);
    if (line_count == QWL_LINE_COUNT_INVALID) {
        status = QW_STATUS_ERR_INVALID_ARGUMENT;
        goto done;
    }
    if (line_count > 0u) {
        lines = (QwlParagraphLine *)malloc(line_count *
                                           sizeof(QwlParagraphLine));
        if (lines == NULL) {
            status = QW_STATUS_ERR_OUT_OF_MEMORY;
            goto done;
        }
        if (qwl_layout_paragraph(wrap, item_count, &style,
                                 QWL_LINE_ALIGN_START, base_y, lines,
                                 line_count) != line_count) {
            status = QW_STATUS_ERR_INVALID_ARGUMENT;
            goto done;
        }
    }
    if (line_count > 0u) {
        size_t blank = 0u;
        double page_height = QW_PDFW_PAGE_HEIGHT - 2.0 * QW_PDFW_MARGIN;
        double room = QW_PDFW_PAGE_HEIGHT - QW_PDFW_MARGIN - base_y;
        size_t page_lines = (size_t)(page_height / line_height + 1e-9);
        for (i = 0u; i < line_count; ++i) {
            if (lines[i].box.word_count == 0u) {
                blank = 1u;
                break;
            }
        }
        if (!blank && page_lines > 0u) {
            if (room < 0.0) room = 0.0;
            first_page_lines = (size_t)(room / line_height + 1e-9);
            if (first_page_lines > line_count) first_page_lines = line_count;
            if (first_page_lines > page_lines) first_page_lines = page_lines;
            page_count = qwl_paginate_lines_from(
                line_count, first_page_lines, page_height, line_height, NULL,
                0u);
            if (page_count != QWL_LINE_COUNT_INVALID && page_count > 0u &&
                page_count <= SIZE_MAX / sizeof(QwlPageSlice)) {
                slices =
                    (QwlPageSlice *)malloc(page_count * sizeof(QwlPageSlice));
                if (slices == NULL) {
                    status = QW_STATUS_ERR_OUT_OF_MEMORY;
                    goto done;
                }
                if (qwl_paginate_lines_from(line_count, first_page_lines,
                                            page_height, line_height, slices,
                                            page_count) == page_count) {
                    use_slices = 1;
                }
            }
        }
    }
    for (line_index = 0u; line_index < line_count; ++line_index) {
        const QwlParagraphLine *line = &lines[line_index];
        double line_y = line->y + shift;
        /* Nonblank paragraphs without hard-break-only lines use Layout's
         * fixed-leading page slices. Blank lines keep the legacy rule: only a
         * line carrying words starts a new page. */
        if (use_slices &&
            ((line_index == 0u && first_page_lines == 0u) ||
             (page_index + 1u < page_count &&
              line_index >= slices[page_index].first_line +
                               slices[page_index].line_count))) {
            status = qw_pdfw_new_page(writer);
            if (status != QW_STATUS_OK) {
                goto done;
            }
            if (line_index != 0u || first_page_lines != 0u) ++page_index;
            shift = writer->cursor_y - line->y;
            line_y = line->y + shift;
        } else if (!use_slices && line->box.word_count > 0u &&
                   line_y + line_height >
                       QW_PDFW_PAGE_HEIGHT - QW_PDFW_MARGIN) {
            status = qw_pdfw_new_page(writer);
            if (status != QW_STATUS_OK) {
                goto done;
            }
            shift = writer->cursor_y - line->y;
            line_y = line->y + shift;
        }
        status = qw_pdfw_emit_line(writer, &line->box, line->x, right, line_y,
                                    items, font_size, code);
        if (status != QW_STATUS_OK) goto done;
    }
    *y = base_y + shift + (double)line_count * line_height;
    writer->cursor_x = x;
    writer->cursor_y = *y;
done:
    free(wrap);
    free(lines);
    free(slices);
    free(items);
    return status;
}
#endif

/* Word-wrapped inline runs. */
static int qw_pdfw_paragraph(QwPdfWriter *writer, double x, double *y,
                             double right, const QwRun *runs, size_t count,
                             double font_size, uint32_t base_flags, int code,
                             int hanging) {
#ifdef QUIREWISE_PDF_USE_LAYOUT
    (void)hanging;
    return qw_pdfw_paragraph_layout(writer, x, y, right, runs,
                                    count, font_size, base_flags,
                                    code);
#else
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
                   text[position] != '\n' && text[position] != '\r') {
                position++;
            }
            end = position;
            if (end > start) {
                double word_width = qw_pdfw_measure(text + start, end - start,
                                                    font_size, flags, code);
#ifdef QUIREWISE_PDF_USE_LAYOUT
                {
                    QwlWrapWordPosition fit;
                    qwl_wrap_fit_word(writer->cursor_x, line_start_x, right,
                                      word_width, space_width,
                                      (int)line_has_text, &fit);
                    if (fit.breaks_line) {
                        *y += qw_pdfw_line_height(font_size);
                        line_has_text = 0;
                    }
                    writer->cursor_x = fit.word_x;
                }
#else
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
#endif
                /* Only the first word of a line can move that line to a
                 * new page: a wrapped/hard-broken line that would cross the
                 * bottom margin starts a page instead of running off it. */
                if (line_has_text == 0 &&
                    *y + qw_pdfw_line_height(font_size) >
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
            if (text[position] == '\r') {
                /* CRLF and a lone CR break the line like '\n'; the CR of a
                 * CRLF pair is skipped here and the '\n' branch below takes
                 * the single hard break. */
                if (text[position + 1] != '\n') {
                    *y += qw_pdfw_line_height(font_size);
                    writer->cursor_x = line_start_x;
                    line_has_text = 0;
                }
                position++;
                continue;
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
#endif
}

static int qw_pdfw_rule(QwPdfWriter *writer, double y) {
    return qw_pdfw_printf(&qw_pdfw_current(writer)->content,
                          "q 0.5 w 0 0 0 RG %.2f %.2f m %.2f %.2f l S Q\n",
                          QW_PDFW_MARGIN, QW_PDFW_PAGE_HEIGHT - y,
                          QW_PDFW_PAGE_WIDTH - QW_PDFW_MARGIN,
                          QW_PDFW_PAGE_HEIGHT - y);
}

/* Table cell text plus its effective style flags: header cells are bold. A
 * cell with plain `text` uses it as-is. Otherwise the texts of all runs are
 * concatenated in order into writer-arena memory (falling back to the first
 * run if that allocation fails), and the first run's style flags are ORed
 * in for the whole cell (plain/TTF style selection; no per-run styling). */
static const char *qw_pdfw_cell_text_source(QwPdfWriter *writer,
                                            const QwCell *cell,
                                            uint32_t *flags) {
    uint32_t value = cell->is_header ? QW_STYLE_BOLD : 0u;
    const char *first_text;
    size_t i;
    size_t total = 0u;
    size_t offset = 0u;
    char *joined;
    if (cell->text != NULL) {
        *flags = value;
        return cell->text;
    }
    if (cell->run_count == 0u || cell->runs == NULL) {
        *flags = value;
        return "";
    }
    value |= cell->runs[0].style.flags;
    *flags = value;
    first_text = cell->runs[0].text != NULL ? cell->runs[0].text : "";
    if (cell->run_count == 1u) return first_text;
    for (i = 0u; i < cell->run_count; ++i) {
        if (cell->runs[i].text != NULL) {
            total += strlen(cell->runs[i].text);
        }
    }
    if (total == 0u) return "";
    joined = (char *)qw_arena_alloc(writer->arena, total + 1u, 1);
    if (joined == NULL) return first_text;
    for (i = 0u; i < cell->run_count; ++i) {
        if (cell->runs[i].text != NULL) {
            size_t length = strlen(cell->runs[i].text);
            memcpy(joined + offset, cell->runs[i].text, length);
            offset += length;
        }
    }
    joined[offset] = '\0';
    return joined;
}

/*
 * Greedy word wrapping for a plain table cell. Words are split on ASCII
 * spaces (the same tokenization as the paragraph loop); a '\n' forces a hard
 * break (a trailing '\n' at the end of the text does not add an empty line)
 * and each word is
 * measured with the embedded-font metrics. A word wider than the available
 * width stays whole and may overflow the column. A cell whose full text fits
 * the column keeps the original one-operation drawing; only overflowing text
 * is drawn word by word on wrapped lines. When `draw` is set only wrapped
 * lines [first_line, first_line+line_limit) are drawn (line_limit==0 means
 * through the last line), positioned from `top` as the top of that slice;
 * table row splitting uses this to draw one tall row on several pages.
 * Returns the total number of wrapped lines (>=1); *ok is cleared when a
 * text operation fails.
 */
static size_t qw_pdfw_cell_text(QwPdfWriter *writer, double x, double top,
                                double width, const char *text,
                                double font_size, uint32_t flags, int draw,
                                size_t first_line, size_t line_limit,
                                int *ok) {
    double space_width = font_size * 0.278;
    double line_height = qw_pdfw_line_height(font_size);
    double right;
    const char *p = text != NULL ? text : "";
    size_t length = strlen(p);
    size_t line_index = 0u;
    int line_has_word = 0;
    double cursor = x;
    *ok = 1;
    if (width < 0.0) width = 0.0;
    right = x + width;
    if (length == 0u) return 1u;
    if (strchr(p, '\n') == NULL && strchr(p, '\r') == NULL &&
        qw_pdfw_measure(p, length, font_size, flags, 0) <= width) {
        if (draw && first_line == 0u && (line_limit == 0u || line_limit >= 1u) &&
            qw_pdfw_text_at(writer, x, top + line_height - 2.0, p, length,
                            font_size, flags, 0, NULL) != QW_STATUS_OK) {
            *ok = 0;
        }
        return 1u;
    }
    while (*p != '\0') {
        const char *start;
        size_t word_length;
        double word_width;
        if (*p == '\r') {
            /* CRLF: skip the CR and let the '\n' branch take the single
             * hard break. A lone CR is a hard break itself; a trailing one
             * at the end of the text is only a line terminator. */
            if (p[1] == '\n') {
                p++;
                continue;
            }
            if (p[1] != '\0') {
                line_index++;
                line_has_word = 0;
                cursor = x;
            }
            p++;
            continue;
        }
        if (*p == '\n') {
            /* Hard break: start a new wrapped line. A final '\n' at the very
             * end of the text is just a line terminator, not a blank line. */
            if (p[1] != '\0') {
                line_index++;
                line_has_word = 0;
                cursor = x;
            }
            p++;
            continue;
        }
        while (*p == ' ') p++;
        if (*p == '\0') break;
        if (*p == '\n' || *p == '\r') continue;
        start = p;
        while (*p != '\0' && *p != ' ' && *p != '\n' && *p != '\r') p++;
        word_length = (size_t)(p - start);
#ifdef QUIREWISE_PDF_USE_UAX14_LINE_BREAK
        {
            QwPdfWUax14Text segments;
            int prepared = qw_pdfw_uax14_prepare(start, word_length,
                                                 &segments);
            if (prepared > 0) {
                size_t piece_start = 0u;
                size_t piece_index;
                for (piece_index = 0u;
                     piece_index < segments.break_count; piece_index++) {
                    size_t piece_end_scalar =
                        segments.breaks[piece_index];
                    size_t piece_start_byte =
                        segments.byte_offsets[piece_start];
                    size_t piece_end_byte =
                        segments.byte_offsets[piece_end_scalar];
                    size_t piece_length = piece_end_byte - piece_start_byte;
                    double piece_width = qw_pdfw_measure(
                        start + piece_start_byte, piece_length, font_size,
                        flags, 0);
                    double gap = 0.0;
                    if (line_has_word) {
                        gap = piece_start == 0u ? space_width : 0.0;
                    }
                    if (line_has_word &&
                        cursor + gap + piece_width > right) {
                        line_index++;
                        line_has_word = 0;
                        cursor = x;
                        gap = 0.0;
                    }
                    if (line_has_word) cursor += gap;
                    if (draw && line_index >= first_line &&
                        (line_limit == 0u ||
                         line_index - first_line < line_limit) &&
                        qw_pdfw_text_at(
                            writer, cursor,
                            top + (double)(line_index - first_line + 1u) *
                                      line_height -
                                2.0,
                            start + piece_start_byte, piece_length,
                            font_size, flags, 0, NULL) != QW_STATUS_OK) {
                        *ok = 0;
                    }
                    cursor += piece_width;
                    line_has_word = 1;
                    piece_start = piece_end_scalar;
                }
                qw_pdfw_uax14_release(&segments);
                continue;
            }
        }
#endif
        word_width = qw_pdfw_measure(start, word_length, font_size, flags, 0);
        if (line_has_word && cursor + space_width + word_width > right) {
            line_index++;
            line_has_word = 0;
            cursor = x;
        }
        if (line_has_word) cursor += space_width;
        if (draw && line_index >= first_line &&
            (line_limit == 0u || line_index - first_line < line_limit) &&
            qw_pdfw_text_at(writer, cursor,
                            top + (double)(line_index - first_line + 1u) *
                                      line_height -
                                2.0,
                            start, word_length, font_size, flags, 0,
                            NULL) != QW_STATUS_OK) {
            *ok = 0;
        }
        cursor += word_width;
        line_has_word = 1;
    }
    return line_index + 1u;
}

/* Number of wrapped lines of the tallest cell of `row` (>=1). */
static size_t qw_pdfw_table_row_lines(QwPdfWriter *writer, const QwBlock *block,
                                      size_t row, double column_width,
                                      double font_size) {
    size_t row_lines = 1u;
    size_t cell_index;
    for (cell_index = 0; cell_index < block->table.cell_count; cell_index++) {
        const QwCell *cell = &block->table.cells[cell_index];
        size_t lines;
        const char *text;
        int ok = 1;
        if (cell->row != row) {
            continue;
        }
        {
            uint32_t cell_flags = 0u;
            text = qw_pdfw_cell_text_source(writer, cell, &cell_flags);
            lines = qw_pdfw_cell_text(writer, 0.0, 0.0,
                                      column_width - 8.0, text, font_size,
                                      cell_flags, 0, 0u, 0u, &ok);
        }
        (void)ok;
        if (lines > row_lines) row_lines = lines;
    }
    return row_lines;
}

/* Row height: the tallest wrapped cell of `row` plus 4 pt padding. */
static double qw_pdfw_table_row_height(QwPdfWriter *writer,
                                       const QwBlock *block, size_t row,
                                       double column_width, double font_size) {
    return (double)qw_pdfw_table_row_lines(writer, block, row, column_width,
                                           font_size) *
               qw_pdfw_line_height(font_size) +
           4.0;
}

/* Draws one row's text and grid at row_top; returns 0 on OOM. `row_height`
 * is the height of the slice [row_top, row_top+row_height) and
 * first_line/line_limit select the wrapped lines drawn in that slice. */
static int qw_pdfw_table_draw_row(QwPdfWriter *writer, const QwBlock *block,
                                  size_t row, double column_width,
                                  double font_size, double row_top,
                                  double row_height, size_t first_line,
                                  size_t line_limit) {
    size_t column;
    size_t cell_index;
    for (cell_index = 0; cell_index < block->table.cell_count; cell_index++) {
        const QwCell *cell = &block->table.cells[cell_index];
        const char *text;
        double cell_x;
        int ok = 1;
        if (cell->row != row) {
            continue;
        }
        cell_x = QW_PDFW_MARGIN + (double)cell->column * column_width;
        {
            uint32_t cell_flags = 0u;
            text = qw_pdfw_cell_text_source(writer, cell, &cell_flags);
            (void)qw_pdfw_cell_text(writer, cell_x + 4.0, row_top,
                                    column_width - 8.0, text, font_size,
                                    cell_flags, 1, first_line, line_limit,
                                    &ok);
            if (!ok) {
                return 0;
            }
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
        return 0;
    }
    for (column = 1; column < block->table.column_count; column++) {
        double line_x = QW_PDFW_MARGIN + (double)column * column_width;
        if (qw_pdfw_printf(&qw_pdfw_current(writer)->content,
                           "q 0.5 w 0.4 0.4 0.4 RG %.2f %.2f m %.2f %.2f l S "
                           "Q\n",
                           line_x, QW_PDFW_PAGE_HEIGHT - row_top, line_x,
                           QW_PDFW_PAGE_HEIGHT - (row_top + row_height)) !=
            QW_STATUS_OK) {
            return 0;
        }
    }
    return 1;
}

/* Keep a repeatable header with its first body row at a full-width block
 * boundary. A row taller than a fresh page can start with a two-line slice. */
static double qw_pdfw_table_start_height(QwPdfWriter *writer,
                                          const QwBlock *block,
                                          double column_width, double size) {
    double height = qw_pdfw_table_row_height(writer, block, 0u,
                                             column_width, size);
    if (writer->flow_columns && block->table.has_header &&
        block->table.row_count > 1u) {
        double body = qw_pdfw_table_row_height(writer, block, 1u,
                                               column_width, size);
        double fresh = QW_PDFW_PAGE_HEIGHT - 2.0 * QW_PDFW_MARGIN;
        if (height + body > fresh) body = 2.0 * qw_pdfw_line_height(size) + 4.0;
        if (height + body <= fresh) height += body;
    }
    return height;
}

/* Starts a new page while a table row is being placed: the optional header
 * row is redrawn on top of the page when the table declares one and the row
 * being placed is not the header row itself. */
static int qw_pdfw_table_next_page(QwPdfWriter *writer, const QwBlock *block,
                                   size_t row, double column_width,
                                   double font_size, double *y) {
    if (qw_pdfw_new_page(writer) != QW_STATUS_OK) {
        return 0;
    }
    *y = writer->cursor_y;
    if (row > 0u && block->table.has_header) {
        double header_height = qw_pdfw_table_row_height(
            writer, block, 0u, column_width, font_size);
        /* A repeated header must leave room for at least one data line.
         * Its original row was already drawn, possibly over several pages. */
        if (writer->flow_columns &&
            header_height + qw_pdfw_line_height(font_size) + 4.0 >
                QW_PDFW_PAGE_HEIGHT - 2.0 * QW_PDFW_MARGIN) {
            return 1;
        }
        if (!qw_pdfw_table_draw_row(writer, block, 0u, column_width, font_size,
                                    *y, header_height, 0u, 0u)) {
            return 0;
        }
        *y += header_height;
        writer->cursor_y = *y;
    }
    return 1;
}

static int qw_pdfw_table(QwPdfWriter *writer, const QwBlock *block, double *y) {
    double table_width = QW_PDFW_PAGE_WIDTH - 2.0 * QW_PDFW_MARGIN;
    double column_width =
        block->table.column_count > 0
            ? table_width / (double)block->table.column_count
            : table_width;
    double bottom = QW_PDFW_PAGE_HEIGHT - QW_PDFW_MARGIN;
    size_t row;
    double font_size = 9.5;
    double line_height = qw_pdfw_line_height(font_size);
    if (block->table.row_count == 0 || block->table.column_count == 0) {
        return QW_STATUS_OK;
    }
    if (writer->flow_columns && *y > QW_PDFW_MARGIN &&
        *y + qw_pdfw_table_start_height(writer, block, column_width,
                                        font_size) > bottom) {
        if (!qw_pdfw_table_next_page(writer, block, 0u, column_width,
                                     font_size, y)) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
    }
    for (row = 0; row < block->table.row_count; row++) {
        double row_height = qw_pdfw_table_row_height(writer, block, row,
                                                      column_width, font_size);
        size_t total_lines;
        size_t next_line;
        int split;
        if (writer->cursor_y + row_height <= bottom) {
            if (!qw_pdfw_table_draw_row(writer, block, row, column_width,
                                        font_size, *y, row_height, 0u, 0u)) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            *y += row_height;
            writer->cursor_y = *y;
            continue;
        }
        total_lines = qw_pdfw_table_row_lines(writer, block, row,
                                              column_width, font_size);
        /* Would the row fit on a fresh page (after the optional repeated
         * header)? Only rows that cannot fit there at all must be split. */
        {
            double fresh = bottom - QW_PDFW_MARGIN;
            if (row > 0u && block->table.has_header) {
                fresh -= qw_pdfw_table_row_height(writer, block, 0u,
                                                  column_width, font_size);
            }
            split = row_height > fresh + 1e-9;
        }
        if (!split) {
            /* A row that fits on a fresh page is split across this page
             * boundary only when at least two of its wrapped lines stay here
             * and at least two lines move to the next page (orphan/widow
             * guard); otherwise the whole row moves to the next page. */
            double available = bottom - *y;
            size_t fit = 0u;
            while (fit < total_lines &&
                   (double)(fit + 1u) * line_height + 4.0 <= available + 1e-9) {
                fit++;
            }
            if (fit >= 2u && total_lines - fit >= 2u) {
                split = 1;
            } else {
                if (!qw_pdfw_table_next_page(writer, block, row, column_width,
                                             font_size, y)) {
                    return QW_STATUS_ERR_OUT_OF_MEMORY;
                }
            }
        }
        if (!split) {
            if (!qw_pdfw_table_draw_row(writer, block, row, column_width,
                                        font_size, *y, row_height, 0u, 0u)) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            *y += row_height;
            writer->cursor_y = *y;
            continue;
        }
        /* Split the row between its wrapped text lines. Each slice draws a
         * box of its own height; every continuation page repeats the header
         * row when the table declares one and the split row is not row 0. */
        next_line = 0u;
        while (next_line < total_lines) {
            double available = bottom - *y;
            size_t remaining = total_lines - next_line;
            size_t fit = 0u;
            double slice_height;
            while (fit < remaining &&
                   (double)(fit + 1u) * line_height + 4.0 <= available + 1e-9) {
                fit++;
            }
            if (fit == 0u) {
                if (!qw_pdfw_table_next_page(writer, block, row, column_width,
                                             font_size, y)) {
                    return QW_STATUS_ERR_OUT_OF_MEMORY;
                }
                continue;
            }
            slice_height = (double)fit * line_height + 4.0;
            if (!qw_pdfw_table_draw_row(writer, block, row, column_width,
                                        font_size, *y, slice_height,
                                        next_line, fit)) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            *y += slice_height;
            writer->cursor_y = *y;
            next_line += fit;
            if (next_line < total_lines) {
                if (!qw_pdfw_table_next_page(writer, block, row, column_width,
                                             font_size, y)) {
                    return QW_STATUS_ERR_OUT_OF_MEMORY;
                }
            }
        }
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
    {
        /* Unsupported image: placeholder box (at least 120x120) with the alt
         * text (or href, or "image") wrapped greedily at 10 pt inside the
         * box width minus 8 pt padding on each side. The box grows
         * vertically when the wrapped text needs more than the default
         * height; a single word wider than the box stays whole. */
        const char *text = (image->alt != NULL && image->alt[0] != '\0')
                               ? image->alt
                               : (image->href != NULL && image->href[0] != '\0'
                                      ? image->href
                                      : "image");
        double text_x = x + 8.0;
        double text_right = x + width - 8.0;
        double space_width = 10.0 * 0.278;
        double line_gap = 12.0;
        size_t line_count = 1u;
        size_t line_index = 0u;
        const char *p;
        double cursor;
        int line_has_word;

        /* Pass 1: count wrapped and hard-broken lines so the box can grow
         * first. '\n', "\r\n" and a lone '\r' end a line like a forced wrap;
         * a trailing terminator at the very end does not add an empty line. */
        p = text;
        cursor = text_x;
        line_has_word = 0;
        for (;;) {
            const char *start;
            double word_width;
            if (*p == '\r' || *p == '\n') {
                if (*p == '\r' && p[1] == '\n') p++;
                p++;
                if (*p != '\0') {
                    line_count++;
                    cursor = text_x;
                    line_has_word = 0;
                }
                continue;
            }
            while (*p == ' ' || *p == '\t') p++;
            if (*p == '\0') break;
            if (*p == '\r' || *p == '\n') continue;
            start = p;
            while (*p != '\0' && *p != ' ' && *p != '\t' && *p != '\r' &&
                   *p != '\n') p++;
#ifdef QUIREWISE_PDF_USE_UAX14_LINE_BREAK
            {
                QwPdfWUax14Text segments;
                int prepared = qw_pdfw_uax14_prepare(
                    start, (size_t)(p - start), &segments);
                if (prepared > 0) {
                    size_t piece_start = 0u;
                    size_t k;
                    for (k = 0u; k < segments.break_count; k++) {
                        size_t piece_start_byte =
                            segments.byte_offsets[piece_start];
                        size_t piece_end_byte =
                            segments.byte_offsets[segments.breaks[k]];
                        size_t piece_length =
                            piece_end_byte - piece_start_byte;
                        double piece_width = qw_pdfw_measure(
                            start + piece_start_byte, piece_length, 10.0, 0,
                            0);
                        double gap = 0.0;
                        if (line_has_word) {
                            gap = piece_start == 0u ? space_width : 0.0;
                        }
                        if (line_has_word &&
                            cursor + gap + piece_width > text_right) {
                            line_count++;
                            cursor = text_x;
                            line_has_word = 0;
                            gap = 0.0;
                        }
                        if (line_has_word) cursor += gap;
                        cursor += piece_width;
                        line_has_word = 1;
                        piece_start = segments.breaks[k];
                    }
                    qw_pdfw_uax14_release(&segments);
                    continue;
                }
            }
#endif
            word_width =
                qw_pdfw_measure(start, (size_t)(p - start), 10.0, 0, 0);
            if (line_has_word &&
                cursor + space_width + word_width > text_right) {
                line_count++;
                cursor = text_x;
                line_has_word = 0;
            }
            if (line_has_word) cursor += space_width;
            cursor += word_width;
            line_has_word = 1;
        }
        if (line_count > 1u) {
            double needed = 18.0 + (double)line_count * line_gap + 6.0;
            if (needed > height) height = needed;
        }
        if (writer->cursor_y + height >
            QW_PDFW_PAGE_HEIGHT - QW_PDFW_MARGIN) {
            if (qw_pdfw_new_page(writer) != QW_STATUS_OK) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            *y = writer->cursor_y;
        }
        qw_pdfw_printf(&qw_pdfw_current(writer)->content,
                       "q 0.8 w 0.6 0.6 0.6 RG %.2f %.2f %.2f %.2f re S Q\n",
                       x, QW_PDFW_PAGE_HEIGHT - *y - height, width, height);
        /* Pass 2: draw the wrapped words; first baseline is y+18, then every
         * 12 pt; explicit terminators advance to the next line. */
        p = text;
        cursor = text_x;
        line_has_word = 0;
        for (;;) {
            const char *start;
            double word_width;
            if (*p == '\r' || *p == '\n') {
                if (*p == '\r' && p[1] == '\n') p++;
                p++;
                if (*p != '\0') {
                    line_index++;
                    cursor = text_x;
                    line_has_word = 0;
                }
                continue;
            }
            while (*p == ' ' || *p == '\t') p++;
            if (*p == '\0') break;
            if (*p == '\r' || *p == '\n') continue;
            start = p;
            while (*p != '\0' && *p != ' ' && *p != '\t' && *p != '\r' &&
                   *p != '\n') p++;
#ifdef QUIREWISE_PDF_USE_UAX14_LINE_BREAK
            {
                QwPdfWUax14Text segments;
                int prepared = qw_pdfw_uax14_prepare(
                    start, (size_t)(p - start), &segments);
                if (prepared > 0) {
                    size_t piece_start = 0u;
                    size_t k;
                    for (k = 0u; k < segments.break_count; k++) {
                        size_t piece_start_byte =
                            segments.byte_offsets[piece_start];
                        size_t piece_end_byte =
                            segments.byte_offsets[segments.breaks[k]];
                        size_t piece_length =
                            piece_end_byte - piece_start_byte;
                        double piece_width = qw_pdfw_measure(
                            start + piece_start_byte, piece_length, 10.0, 0,
                            0);
                        double gap = 0.0;
                        if (line_has_word) {
                            gap = piece_start == 0u ? space_width : 0.0;
                        }
                        if (line_has_word &&
                            cursor + gap + piece_width > text_right) {
                            line_index++;
                            cursor = text_x;
                            line_has_word = 0;
                            gap = 0.0;
                        }
                        if (line_has_word) cursor += gap;
                        if (qw_pdfw_text_at(
                                writer, cursor,
                                *y + 18.0 +
                                    (double)line_index * line_gap,
                                start + piece_start_byte, piece_length, 10.0,
                                0, 0, NULL) != QW_STATUS_OK) {
                            qw_pdfw_uax14_release(&segments);
                            return QW_STATUS_ERR_OUT_OF_MEMORY;
                        }
                        cursor += piece_width;
                        line_has_word = 1;
                        piece_start = segments.breaks[k];
                    }
                    qw_pdfw_uax14_release(&segments);
                    continue;
                }
            }
#endif
            word_width =
                qw_pdfw_measure(start, (size_t)(p - start), 10.0, 0, 0);
            if (line_has_word &&
                cursor + space_width + word_width > text_right) {
                line_index++;
                cursor = text_x;
                line_has_word = 0;
            }
            if (line_has_word) cursor += space_width;
            if (qw_pdfw_text_at(writer, cursor,
                                *y + 18.0 + (double)line_index * line_gap,
                                start, (size_t)(p - start), 10.0, 0, 0,
                                NULL) != QW_STATUS_OK) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            cursor += word_width;
            line_has_word = 1;
        }
        *y += height + 8.0;
        writer->cursor_y = *y;
        return QW_STATUS_OK;
    }
}

/* One UTF-8 scalar's byte length from its lead byte, clamped to remaining. */
static size_t qw_pdfw_utf8_step(const char *text, size_t remaining) {
    unsigned char c = (unsigned char)text[0];
    size_t step = 1u;
    if ((c & 0xE0u) == 0xC0u) {
        step = 2u;
    } else if ((c & 0xF0u) == 0xE0u) {
        step = 3u;
    } else if ((c & 0xF8u) == 0xF0u) {
        step = 4u;
    }
    return step <= remaining ? step : remaining;
}

static int qw_pdfw_code(QwPdfWriter *writer, const QwBlock *block,
                        double *y) {
    double font_size = 9.0;
    double line_height = font_size * 1.25;
    double x = QW_PDFW_MARGIN + 12.0;
    double right = QW_PDFW_PAGE_WIDTH - QW_PDFW_MARGIN - 12.0;
    double max_width = right - x;
    size_t i;
    for (i = 0; i < block->run_count; i++) {
        const char *text = block->runs[i].text != NULL ? block->runs[i].text
                                                       : "";
        const char *cursor = text;
        while (*cursor != '\0' || cursor == text) {
            /* Code lines end at '\n', "\r\n" or a lone '\r'; in a CRLF pair
             * both bytes are one terminator. */
            const char *end = cursor + strcspn(cursor, "\r\n");
            size_t length = (size_t)(end - cursor);
            const char *after;
            const char *line = cursor;
            size_t line_length = length;
            char *expanded = NULL;
            size_t offset = 0u;
            if (*end == '\0') {
                after = end;
            } else if (*end == '\r' && end[1] == '\n') {
                after = end + 2;
            } else {
                after = end + 1;
            }
            /* Tabs expand to spaces up to the next 4-column stop (columns are
             * counted in UTF-8 scalar values within one code line). */
            if (length > 0u && memchr(cursor, '\t', length) != NULL) {
                size_t k;
                size_t out = 0u;
                size_t column = 0u;
                expanded = (char *)malloc(length * 4u + 1u);
                if (expanded == NULL) {
                    return QW_STATUS_ERR_OUT_OF_MEMORY;
                }
                for (k = 0u; k < length; ++k) {
                    if (cursor[k] == '\t') {
                        size_t spaces = 4u - (column % 4u);
                        while (spaces-- > 0u) {
                            expanded[out++] = ' ';
                            column++;
                        }
                    } else {
                        expanded[out++] = cursor[k];
                        /* Tab stops count UTF-8 scalar values: a lead byte
                         * (ASCII or non-continuation) takes one column,
                         * continuation bytes take none. */
                        if (((unsigned char)cursor[k] & 0xC0u) != 0x80u) {
                            column++;
                        }
                    }
                }
                expanded[out] = '\0';
                line = expanded;
                line_length = out;
            }
            do {
                size_t chunk;
                if (line_length == 0u) {
                    chunk = 0u;
                } else {
                    chunk = line_length - offset;
                    /* Code has no words to wrap on: a line wider than the
                     * available width continues on the next line split
                     * between UTF-8 scalars (never inside one). */
                    if (qw_pdfw_measure(line + offset, chunk, font_size, 0,
                                        1) > max_width) {
                        size_t used = 0u;
                        double width = 0.0;
                        while (used < chunk) {
                            size_t step = qw_pdfw_utf8_step(
                                line + offset + used, chunk - used);
                            double advance = qw_pdfw_measure(
                                line + offset + used, step, font_size, 0, 1);
                            if (used > 0u && width + advance > max_width) {
                                break;
                            }
                            width += advance;
                            used += step;
                        }
                        if (used == 0u) {
                            used = 1u;
                        }
                        chunk = used;
                    }
                }
                if (writer->cursor_y + line_height >
                    QW_PDFW_PAGE_HEIGHT - QW_PDFW_MARGIN) {
                    if (qw_pdfw_new_page(writer) != QW_STATUS_OK) {
                        free(expanded);
                        return QW_STATUS_ERR_OUT_OF_MEMORY;
                    }
                    *y = writer->cursor_y;
                }
                if (qw_pdfw_text_at(writer, x, *y + font_size, line + offset,
                                    chunk, font_size, 0, 1, NULL) !=
                    QW_STATUS_OK) {
                    free(expanded);
                    return QW_STATUS_ERR_OUT_OF_MEMORY;
                }
                *y += line_height;
                writer->cursor_y = *y;
                offset += chunk;
                if (line_length == 0u) {
                    break;
                }
            } while (offset < line_length);
            free(expanded);
            if (*end == '\0') {
                break;
            }
            cursor = after;
        }
    }
    *y += 4.0;
    writer->cursor_y = *y;
    return QW_STATUS_OK;
}

/* --------------------------------------------------------------- blocks --- */

/*
 * Estimated number of lines the heading text needs when drawn bold at
 * font_size across `width`: greedy word wrapping with qw_pdfw_measure word
 * widths, one nominal space (0.278*font_size) between words, '\n' as a hard
 * break. Run styles are honoured per word except that every run is bold
 * (as the heading is drawn). Runs of spaces collapse to one gap; mixed-run
 * kerning/tokenisation is not modelled, so this is an estimate, never a
 * replacement for qw_pdfw_paragraph's real line breaking.
 */
static size_t qw_pdfw_heading_line_count(const QwBlock *block, double width,
                                         double font_size) {
    double space_width = font_size * 0.278;
    double cursor = 0.0;
    size_t lines = 1u;
    size_t r;
    int line_has_text = 0;
    for (r = 0u; r < block->run_count; ++r) {
        const QwRun *run = &block->runs[r];
        const char *text = run->text != NULL ? run->text : "";
        uint32_t flags = run->style.flags | QW_STYLE_BOLD;
        size_t position = 0u;
        while (text[position] != '\0') {
            if (text[position] == '\r') {
                /* CRLF counts once (skip the CR, the '\n' branch below adds
                 * the line); a lone CR is a hard break of its own. */
                if (text[position + 1] != '\n') {
                    lines++;
                    cursor = 0.0;
                    line_has_text = 0;
                }
                position++;
                continue;
            }
            if (text[position] == '\n') {
                lines++;
                cursor = 0.0;
                line_has_text = 0;
                position++;
                continue;
            }
            if (text[position] == ' ') {
                position++;
                continue;
            }
            {
                size_t start = position;
                double word_width;
                while (text[position] != '\0' && text[position] != ' ' &&
                       text[position] != '\n' && text[position] != '\r') {
                    position++;
                }
                word_width = qw_pdfw_measure(text + start, position - start,
                                             font_size, flags, 0);
                if (line_has_text &&
                    cursor + space_width + word_width > width) {
                    lines++;
                    cursor = 0.0;
                    line_has_text = 0;
                }
                if (line_has_text) cursor += space_width;
                cursor += word_width;
                line_has_text = 1;
            }
        }
    }
    return lines;
}

/*
 * Vertical room needed from the heading at blocks[index] so that it is not
 * left alone on a page: every consecutive heading of the chain (its top
 * offset, wrapped-line count * 1.35*size leading and 0.6*size
 * gap) plus the first-line height of the first non-heading block.
 * Paragraph/quote/list bodies and unknown/figure/rule blocks reserve one
 * 11 pt body line, code one 11.25 pt line, a table its measured first-row
 * height, and a page break nothing.
 */
static int qw_pdfw_heading_chain_need(QwPdfWriter *writer, const QwBlock *blocks,
                                       size_t block_count, size_t index,
                                       double *height) {
    static const double sizes[6] = {22.0, 18.0, 15.0, 13.0, 12.0, 11.0};
    double table_width = QW_PDFW_PAGE_WIDTH - 2.0 * QW_PDFW_MARGIN;
    double need = 0.0;
    size_t k = index;
    while (k < block_count && blocks[k].kind == QW_BLOCK_HEADING) {
        int level = blocks[k].heading_level;
        double size_pt;
        size_t rows;
        if (level < 1) level = 1;
        if (level > 6) level = 6;
        size_pt = sizes[level - 1];
#ifdef QUIREWISE_PDF_USE_LAYOUT
        if (writer->flow_columns) {
            QwPdfWParagraphItem *items = NULL;
            QwlWrapItem *wrap = NULL;
            size_t count = 0u;
            int status = qw_pdfw_prepare_paragraph(
                blocks[k].runs, blocks[k].run_count, size_pt, QW_STYLE_BOLD,
                0, &items, &wrap, &count);
            if (status != QW_STATUS_OK) return status;
            rows = qwl_wrap_measured_lines(
                wrap, count, QW_PDFW_MARGIN, QW_PDFW_PAGE_WIDTH - QW_PDFW_MARGIN,
                size_pt * 0.278, NULL, 0u);
            free(items);
            free(wrap);
            if (rows == QWL_LINE_COUNT_INVALID) return QW_STATUS_ERR_INVALID_ARGUMENT;
        } else
#endif
        {
            rows = qw_pdfw_heading_line_count(&blocks[k], table_width, size_pt);
        }
        need += size_pt + (double)rows * qw_pdfw_line_height(size_pt) +
                size_pt * 0.6;
        k++;
    }
    if (k >= block_count) {
        *height = need + qw_pdfw_line_height(11.0);
        return QW_STATUS_OK;
    }
    switch (blocks[k].kind) {
    case QW_BLOCK_PARAGRAPH:
        /* The column profile leaves at least two lines when splitting. */
        need += (writer->flow_columns ? 2.0 : 1.0) * qw_pdfw_line_height(11.0);
        break;
    case QW_BLOCK_QUOTE:
    case QW_BLOCK_LIST:
        need += qw_pdfw_line_height(11.0);
        break;
    case QW_BLOCK_CODE:
        need += 9.0 * 1.25;
        break;
    case QW_BLOCK_TABLE:
        if (blocks[k].table.row_count > 0u &&
            blocks[k].table.column_count > 0u) {
            double column_width =
                table_width / (double)blocks[k].table.column_count;
            need += qw_pdfw_table_start_height(writer, &blocks[k],
                                               column_width, 9.5);
        }
        break;
    case QW_BLOCK_PAGE_BREAK:
        break;
    default:
        /* figure/rule/unknown: no reliable first-line height, keep the old
         * one-body-line reservation. */
        need += qw_pdfw_line_height(11.0);
        break;
    }
    *height = need;
    return QW_STATUS_OK;
}

/* Caption text in italic 9.5 pt, word-wrapped between x=margin+12 and the
 * right margin. Either a plain NUL-terminated string (a figure's
 * block->figure.caption) or a QwRun array (a standalone QW_BLOCK_CAPTION)
 * is used; `text` wins when non-empty. Advances *y by the caption height
 * plus 4 pt of space after it. */
static int qw_pdfw_caption(QwPdfWriter *writer, const QwRun *runs,
                           size_t run_count, const char *text, double *y) {
    double left = QW_PDFW_MARGIN + 12.0;
    double right = QW_PDFW_PAGE_WIDTH - QW_PDFW_MARGIN - 12.0;
    if (text != NULL && text[0] != '\0') {
        QwRun run;
        memset(&run, 0, sizeof(run));
        run.text = text;
        run.style.flags = QW_STYLE_ITALIC;
        if (qw_pdfw_paragraph(writer, left, y, right, &run, 1u, 9.5,
                              QW_STYLE_ITALIC, 0, 0) != QW_STATUS_OK) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        *y += 4.0;
        writer->cursor_y = *y;
        return QW_STATUS_OK;
    }
    if (run_count > 0u && runs != NULL) {
        if (qw_pdfw_paragraph(writer, left, y, right, runs, run_count, 9.5,
                              QW_STYLE_ITALIC, 0, 0) != QW_STATUS_OK) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        *y += 4.0;
        writer->cursor_y = *y;
    }
    return QW_STATUS_OK;
}

/* Footnote runs as a small 8.5 pt paragraph in the 12 pt-indented flow
 * column (x=84.00..511.28); inline in block order rather than at a page
 * bottom. Advances *y by 2 pt after the paragraph. Empty footnotes draw
 * nothing and leave *y unchanged. */
static int qw_pdfw_footnote(QwPdfWriter *writer, const QwRun *runs,
                            size_t run_count, double *y) {
    if (run_count == 0u || runs == NULL) return QW_STATUS_OK;
    if (qw_pdfw_paragraph(writer, QW_PDFW_MARGIN + 12.0, y,
                          QW_PDFW_PAGE_WIDTH - QW_PDFW_MARGIN - 12.0, runs,
                          run_count, 8.5, 0u, 0, 0) != QW_STATUS_OK) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    *y += 2.0;
    writer->cursor_y = *y;
    return QW_STATUS_OK;
}

static int qw_pdfw_record_bookmark(QwPdfWriter *writer,
                                   const QwBlock *block) {
    size_t total = 0u, i;
    char *title;
    uint8_t *grown;
    if (writer->bookmark_count >= 4096u) return QW_STATUS_OK;
    for (i = 0u; i < block->run_count; i++) {
        const char *text = block->runs[i].text;
        size_t length;
        if (text == NULL) continue;
        length = strlen(text);
        if (length > ((size_t)-1) - total - 1u)
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        total += length;
    }
    title = (char *)qw_arena_alloc(writer->arena, total + 1u, 1);
    if (title == NULL) return QW_STATUS_ERR_OUT_OF_MEMORY;
    total = 0u;
    for (i = 0u; i < block->run_count; i++) {
        const char *text = block->runs[i].text;
        size_t length;
        if (text == NULL) continue;
        length = strlen(text);
        memcpy(title + total, text, length);
        total += length;
    }
    title[total] = '\0';
    grown = (uint8_t *)qw_arena_alloc(
        writer->arena, (writer->bookmark_count + 1u) * sizeof(QwPdfWBookmark),
        sizeof(void *));
    if (grown == NULL) return QW_STATUS_ERR_OUT_OF_MEMORY;
    if (writer->bookmark_count > 0u) {
        memcpy(grown, writer->bookmarks,
               writer->bookmark_count * sizeof(QwPdfWBookmark));
    }
    {
        QwPdfWBookmark *bookmark =
            &((QwPdfWBookmark *)grown)[writer->bookmark_count];
        int level = block->heading_level;
        if (level < 1) level = 1;
        if (level > 6) level = 6;
        bookmark->title = title;
        bookmark->level = level;
        bookmark->page_index = writer->page_count > 0u
                                   ? writer->page_count - 1u
                                   : 0u;
    }
    writer->bookmarks = (QwPdfWBookmark *)grown;
    writer->bookmark_count++;
    return QW_STATUS_OK;
}

QW_PDF_WRITE_LOCAL int qw_pdfw_block(QwPdfWriter *writer,
                         const QwBlock *blocks, size_t block_count,
                         size_t index, double *y) {
    const QwBlock *block = &blocks[index];
    double left = QW_PDFW_MARGIN;
    double right = QW_PDFW_PAGE_WIDTH - QW_PDFW_MARGIN;
    switch (block->kind) {
    case QW_BLOCK_HEADING: {
        int level = block->heading_level;
        double sizes[6] = {22.0, 18.0, 15.0, 13.0, 12.0, 11.0};
        double size_pt;
        double need;
        int status;
        if (level < 1) {
            level = 1;
        }
        if (level > 6) {
            level = 6;
        }
        size_pt = sizes[level - 1];
        /* Keep the heading with what follows it: the whole consecutive
         * heading chain plus the first line of the next block. The old
         * 2*size_pt check let a heading fit at the page bottom while the
         * following line moved to the next page (an orphaned heading). */
        status = qw_pdfw_heading_chain_need(writer, blocks, block_count, index,
                                            &need);
        if (status != QW_STATUS_OK) return status;
        if ((!writer->flow_columns || *y > QW_PDFW_MARGIN) &&
            *y + need > QW_PDFW_PAGE_HEIGHT - QW_PDFW_MARGIN) {
            if (qw_pdfw_new_page(writer) != QW_STATUS_OK) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            *y = writer->cursor_y;
        }
        if (qw_pdfw_record_bookmark(writer, block) != QW_STATUS_OK) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        *y += size_pt * 1.0;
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
            /* The quote rule is drawn after the paragraph so it can cover
             * the whole quote: on a single page from the first line's y to
             * the end of the last line, and on multi-page quotes one
             * segment per page (start page: first line to the bottom
             * margin; middle pages: top to bottom margin; last page: top
             * margin to the end of the last line). */
            size_t start_page = writer->page_count > 0u
                                    ? writer->page_count - 1u
                                    : 0u;
            double start_y = *y;
            double page_bottom = QW_PDFW_PAGE_HEIGHT - QW_PDFW_MARGIN;
            size_t p;
            left += 24.0;
            right -= 12.0;
            if (qw_pdfw_paragraph(writer, left, y, right, block->runs,
                                  block->run_count, 11.0, 0, 0, 0) !=
                QW_STATUS_OK) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            for (p = start_page; p < writer->page_count; ++p) {
                double top = p == start_page ? start_y : QW_PDFW_MARGIN;
                double bottom = p + 1u == writer->page_count
                                    ? *y
                                    : page_bottom;
                if (bottom > page_bottom) bottom = page_bottom;
                if (bottom <= top) continue;
                if (qw_pdfw_printf(&writer->pages[p].content,
                                   "q 1.5 w 0.7 0.7 0.7 RG %.2f %.2f m "
                                   "%.2f %.2f l S Q\n",
                                   QW_PDFW_MARGIN,
                                   QW_PDFW_PAGE_HEIGHT - top, QW_PDFW_MARGIN,
                                   QW_PDFW_PAGE_HEIGHT - bottom) !=
                    QW_STATUS_OK) {
                    return QW_STATUS_ERR_OUT_OF_MEMORY;
                }
            }
            *y += 4.0;
            writer->cursor_y = *y;
            break;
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
        char marker_buffer[32];
        const char *marker =
            qw_pdfw_list_marker(block, marker_buffer, sizeof(marker_buffer));
        double marker_advance = 16.0;
        left += (double)(level - 1u) * 18.0;
        /* Wide markers (large ordered ordinals such as "10." or "1000.")
         * must not run into the first body line: keep the historical 16 pt
         * indent when the measured marker plus a 6 pt gap fits in it, and
         * widen the indent otherwise. Bullets and one-digit markers keep
         * 16 pt, so their output is unchanged. */
        {
            double marker_width =
                qw_pdfw_measure(marker, strlen(marker), 11.0, 0, 0);
            if (marker_width + 6.0 > marker_advance) {
                marker_advance = marker_width + 6.0;
            }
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
        if (qw_pdfw_paragraph(writer, left + marker_advance, y, right,
                              block->runs,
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
        if (qw_pdfw_caption(writer, NULL, 0u, block->figure.caption, y) !=
            QW_STATUS_OK) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        break;
    case QW_BLOCK_CAPTION:
        if (qw_pdfw_caption(writer, block->runs, block->run_count, NULL, y) !=
            QW_STATUS_OK) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        break;
    case QW_BLOCK_FOOTNOTE:
        if (qw_pdfw_footnote(writer, block->runs, block->run_count, y) !=
            QW_STATUS_OK) {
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
