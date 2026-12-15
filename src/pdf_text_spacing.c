/*
 * Word-gap recognition for extracted PDF text.
 *
 * TeX positioners (and some other producers) put the interword glue in a TJ
 * displacement or a text-position change instead of a space glyph. This
 * module compares the gap between two text shows with the effective font size:
 * a real word gap (roughly 0.25-0.33 em) becomes one space, while kerning,
 * tight adjustments, explicit spaces, CJK runs and line/column jumps do not.
 */

#include <math.h>
#include <string.h>

#include "quirewise/pdf/internal/pdf_internal.h"
#include "pdf_text_private.h"

static int qw_pdf_text_byte_blank(uint8_t c) {
    return c == 0x20u || c == 0x09u || c == 0x0au || c == 0x0du;
}

static int qw_pdf_text_starts_blank(const uint8_t *data, size_t size) {
    return size > 0u && qw_pdf_text_byte_blank(data[0]);
}

static int qw_pdf_text_ends_blank(const char *text) {
    size_t length;
    if (text == NULL) {
        return 0;
    }
    length = strlen(text);
    return length > 0u &&
           qw_pdf_text_byte_blank((uint8_t)text[length - 1u]);
}

/* Space width in em when the simple font declares /Widths. Returns -1 when
 * the metrics are unavailable (Type 0, or no width table). */
static double qw_pdf_text_space_width_em(const QwPdfFont *font) {
    long long index;
    double width;
    if (font == NULL || font->type0 || font->widths == NULL) {
        return -1.0;
    }
    index = 32 - font->first_char;
    if (index < 0 || (size_t)index >= font->width_count) {
        return -1.0;
    }
    width = font->widths[index] / 1000.0;
    if (width <= 0.0 || width > 2.0) {
        return -1.0;
    }
    return width;
}

QW_PDF_TEXT_LOCAL int qw_pdf_text_word_gap(
    const QwPdfExtractor *extractor, const QwPdfFont *font, double start_x,
    double start_y, double dir_x, double dir_y, double current_size,
    const uint8_t *text, size_t text_size) {
    double dot;
    double vx;
    double vy;
    double along;
    double perp;
    double prev_size;
    double low;
    double high;
    double space_em;

    if (!extractor->has_text_tail || extractor->text_tail_space ||
        qw_pdf_text_starts_blank(text, text_size)) {
        return 0;
    }
    if (!(current_size > 0.0) || !(extractor->text_tail_size > 0.0)) {
        return 0;
    }
    dot = extractor->text_tail_dir_x * dir_x +
          extractor->text_tail_dir_y * dir_y;
    if (dot <= 0.999) {
        return 0;
    }
    vx = start_x - extractor->text_tail_x;
    vy = start_y - extractor->text_tail_y;
    along = vx * extractor->text_tail_dir_x +
            vy * extractor->text_tail_dir_y;
    perp = -vx * extractor->text_tail_dir_y +
           vy * extractor->text_tail_dir_x;
    prev_size = extractor->text_tail_size;
    space_em = qw_pdf_text_space_width_em(font);
    if (space_em > 0.0) {
        low = 0.6 * space_em;
        high = 1.8 * space_em;
        if (low < 0.18) {
            low = 0.18;
        }
        if (high < 0.45) {
            high = 0.45;
        }
    } else {
        low = 0.20;
        high = 0.45;
    }
    if (along < low * prev_size || along > high * prev_size) {
        return 0;
    }
    {
        double limit =
            0.6 * (prev_size > current_size ? prev_size : current_size);
        if (fabs(perp) > limit) {
            return 0;
        }
    }
    return 1;
}

QW_PDF_TEXT_LOCAL void qw_pdf_text_note_tail(
    QwPdfExtractor *extractor, double end_x, double end_y, double dir_x,
    double dir_y, double effective_size, const char *last_text) {
    extractor->has_text_tail = 1;
    extractor->text_tail_x = end_x;
    extractor->text_tail_y = end_y;
    extractor->text_tail_dir_x = dir_x;
    extractor->text_tail_dir_y = dir_y;
    extractor->text_tail_size = effective_size;
    extractor->text_tail_space = qw_pdf_text_ends_blank(last_text);
}
