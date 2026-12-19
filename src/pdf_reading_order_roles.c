/*
 * Reading order: text pattern helpers, role classification (title,
 * heading, author/abstract/reference support, caption, list, table cells,
 * header/footer/footnote, artifacts) and formula detection.
 */

#include "pdf_reading_order_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ----------------------------------------------------------- text utils --- */

static int ro_is_space(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' ||
           c == '\v';
}

static void ro_trim_bounds(const char *text, size_t bytes, size_t *out_start,
                           size_t *out_end) {
    size_t start = 0u;
    size_t end = bytes;
    if (text == NULL) {
        *out_start = 0u;
        *out_end = 0u;
        return;
    }
    while (start < end && ro_is_space((unsigned char)text[start])) start++;
    while (end > start && ro_is_space((unsigned char)text[end - 1u])) end--;
    *out_start = start;
    *out_end = end;
}

size_t ro_trimmed_length(const char *text, size_t bytes) {
    size_t start;
    size_t end;
    ro_trim_bounds(text, bytes, &start, &end);
    return end - start;
}

static int ro_ci_prefix(const char *text, size_t bytes, size_t start,
                        const char *word) {
    size_t word_len = strlen(word);
    size_t index;
    if (start + word_len > bytes) return 0;
    for (index = 0u; index < word_len; ++index) {
        char a = text[start + index];
        char b = word[index];
        if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
        if (a != b) return 0;
    }
    return 1;
}

static int ro_byte_starts_with(const char *text, size_t bytes, size_t start,
                               const char *needle) {
    size_t length = strlen(needle);
    if (start + length > bytes) return 0;
    return memcmp(text + start, needle, length) == 0;
}

static int ro_is_ascii_upper(unsigned char c) { return c >= 'A' && c <= 'Z'; }
static int ro_is_ascii_lower(unsigned char c) { return c >= 'a' && c <= 'z'; }
static int ro_is_digit(unsigned char c) { return c >= '0' && c <= '9'; }

int ro_line_has_bullet(const char *text, size_t bytes) {
    size_t start;
    size_t end;
    ro_trim_bounds(text, bytes, &start, &end);
    if (start >= end) return 0;
    if ((text[start] == '-' || text[start] == '*' || text[start] == '+') &&
        start + 1u < end && ro_is_space((unsigned char)text[start + 1u])) {
        return 1;
    }
    if (ro_byte_starts_with(text, end, start, "\xE2\x80\xA2") ||
        ro_byte_starts_with(text, end, start, "\xE2\x80\xA3") ||
        ro_byte_starts_with(text, end, start, "\xE2\x97\x8F") ||
        ro_byte_starts_with(text, end, start, "\xE2\x96\xAA") ||
        ro_byte_starts_with(text, end, start, "\xE2\x97\xA6") ||
        ro_byte_starts_with(text, end, start, "\xE2\x80\x93") ||
        ro_byte_starts_with(text, end, start, "\xE2\x80\x94") ||
        ro_byte_starts_with(text, end, start, "\xC2\xB7")) {
        return 1;
    }
    return 0;
}

int ro_line_has_numbered_item(const char *text, size_t bytes) {
    size_t start;
    size_t end;
    size_t pos;
    ro_trim_bounds(text, bytes, &start, &end);
    if (start >= end) return 0;
    pos = start;
    if (text[pos] == '(') {
        pos++;
        if (pos < end && ro_is_ascii_lower((unsigned char)text[pos])) {
            pos++;
            if (pos < end && text[pos] == ')') return 1;
            return 0;
        }
    }
    if (!ro_is_digit((unsigned char)text[pos])) return 0;
    while (pos < end && ro_is_digit((unsigned char)text[pos])) pos++;
    if (pos < end && (text[pos] == '.' || text[pos] == ')')) {
        if (pos + 1u < end && ro_is_space((unsigned char)text[pos + 1u])) {
            return 1;
        }
    }
    return 0;
}

int ro_line_starts_caption(const char *text, size_t bytes) {
    static const char *const words[] = {
        "figure", "fig.", "table", "listing", "algorithm", "scheme",
        "chart", "plate"
    };
    size_t start;
    size_t end;
    size_t index;
    size_t pos;
    size_t label_start;
    ro_trim_bounds(text, bytes, &start, &end);
    if (start >= end) return 0;
    for (index = 0u; index < sizeof(words) / sizeof(words[0]); ++index) {
        size_t word_len = strlen(words[index]);
        if (ro_ci_prefix(text, end, start, words[index])) {
            size_t after = start + word_len;
            if (after >= end) continue;
            if (!ro_is_space((unsigned char)text[after])) continue;
            pos = after;
            while (pos < end && ro_is_space((unsigned char)text[pos])) pos++;
            label_start = pos;
            while (pos < end &&
                   (ro_is_digit((unsigned char)text[pos]) ||
                    ro_is_ascii_upper((unsigned char)text[pos]) ||
                    ro_is_ascii_lower((unsigned char)text[pos]) ||
                    text[pos] == '.')) {
                pos++;
            }
            if (pos == label_start) continue;
            while (pos < end && ro_is_space((unsigned char)text[pos])) pos++;
            if (pos >= end) continue;
            if (text[pos] == ':' || text[pos] == '.' || text[pos] == '-' ||
                ro_byte_starts_with(text, end, pos, "\xE2\x80\x93") ||
                ro_byte_starts_with(text, end, pos, "\xE2\x80\x94")) {
                return 1;
            }
        }
    }
    return 0;
}

int ro_line_is_heading_text(const char *text, size_t bytes) {
    static const char *const words[] = {
        "abstract", "introduction", "related work", "background", "method",
        "methods", "methodology", "approach", "experiments",
        "experimental setup", "results", "evaluation", "discussion",
        "conclusion", "conclusions", "references", "bibliography",
        "acknowledgments", "acknowledgements", "appendix", "limitations",
        "future work", "summary"
    };
    size_t start;
    size_t end;
    size_t index;
    size_t pos;
    int all_upper = 1;
    int letters = 0;
    ro_trim_bounds(text, bytes, &start, &end);
    if (start >= end) return 0;
    if (end - start > 72u) return 0;
    for (index = 0u; index < sizeof(words) / sizeof(words[0]); ++index) {
        size_t word_len = strlen(words[index]);
        if (ro_ci_prefix(text, end, start, words[index])) {
            size_t after = start + word_len;
            if (after == end || text[after] == ':' || text[after] == '.' ||
                ro_is_space((unsigned char)text[after])) {
                return 1;
            }
        }
    }
    /* Numbered section heading: "1 Introduction", "2.1 Method". */
    pos = start;
    if (ro_is_digit((unsigned char)text[pos])) {
        while (pos < end &&
               (ro_is_digit((unsigned char)text[pos]) || text[pos] == '.')) {
            pos++;
        }
        if (pos < end && ro_is_space((unsigned char)text[pos])) {
            while (pos < end && ro_is_space((unsigned char)text[pos])) pos++;
            if (pos < end && ro_is_ascii_upper((unsigned char)text[pos])) {
                return 1;
            }
        }
    }
    /* Short all-caps line. */
    for (pos = start; pos < end; ++pos) {
        unsigned char c = (unsigned char)text[pos];
        if (ro_is_ascii_lower(c)) {
            all_upper = 0;
            break;
        }
        if (ro_is_ascii_upper(c)) letters++;
    }
    if (all_upper && letters >= 2 && end - start <= 48u) return 1;
    return 0;
}

static uint32_t ro_decode_first_scalar(const char *text, size_t bytes,
                                       size_t start) {
    const unsigned char *data = (const unsigned char *)text;
    unsigned char first;
    uint32_t scalar;
    size_t extra;
    size_t index;
    if (start >= bytes) return 0u;
    first = data[start];
    if (first < 0x80u) return first;
    if ((first & 0xE0u) == 0xC0u) {
        scalar = (uint32_t)(first & 0x1Fu);
        extra = 1u;
    } else if ((first & 0xF0u) == 0xE0u) {
        scalar = (uint32_t)(first & 0x0Fu);
        extra = 2u;
    } else if ((first & 0xF8u) == 0xF0u) {
        scalar = (uint32_t)(first & 0x07u);
        extra = 3u;
    } else {
        return 0u;
    }
    if (start + extra >= bytes) return 0u;
    for (index = 1u; index <= extra; ++index) {
        unsigned char byte = data[start + index];
        if ((byte & 0xC0u) != 0x80u) return 0u;
        scalar = (scalar << 6) | (uint32_t)(byte & 0x3Fu);
    }
    return scalar;
}

int ro_text_has_terminal_punctuation(const char *text, size_t bytes) {
    size_t start;
    size_t end;
    unsigned char last;
    ro_trim_bounds(text, bytes, &start, &end);
    if (start >= end) return 0;
    /* Skip trailing closing quotes/brackets. */
    while (end > start) {
        unsigned char c = (unsigned char)text[end - 1u];
        if (c == '"' || c == '\'' || c == ')' || c == ']' || c == '}') {
            end--;
            continue;
        }
        if (end - start >= 3u &&
            (memcmp(text + end - 3u, "\xE2\x80\x9D", 3) == 0 ||
             memcmp(text + end - 3u, "\xE2\x80\x99", 3) == 0 ||
             memcmp(text + end - 3u, "\xE2\x80\x9C", 3) == 0)) {
            end -= 3u;
            continue;
        }
        break;
    }
    if (end <= start) return 0;
    last = (unsigned char)text[end - 1u];
    if (last == '.' || last == '!' || last == '?') return 1;
    if (end - start >= 3u) {
        if (memcmp(text + end - 3u, "\xE3\x80\x82", 3) == 0 || /* U+3002 */
            memcmp(text + end - 3u, "\xEF\xBC\x81", 3) == 0 || /* U+FF01 */
            memcmp(text + end - 3u, "\xEF\xBC\x9F", 3) == 0 || /* U+FF1F */
            memcmp(text + end - 3u, "\xE2\x80\xA6", 3) == 0) { /* U+2026 */
            return 1;
        }
    }
    return 0;
}

int ro_text_starts_continuation(const char *text, size_t bytes) {
    size_t start;
    size_t end;
    uint32_t scalar;
    ro_trim_bounds(text, bytes, &start, &end);
    if (start >= end) return 0;
    /* Skip leading opening quotes/brackets. */
    while (start < end) {
        unsigned char c = (unsigned char)text[start];
        if (c == '"' || c == '\'' || c == '(' || c == '[' || c == '{') {
            start++;
            continue;
        }
        if (start + 3u <= end &&
            memcmp(text + start, "\xE2\x80\x9C", 3) == 0) {
            start += 3u;
            continue;
        }
        break;
    }
    if (start >= end) return 0;
    scalar = ro_decode_first_scalar(text, end, start);
    if (scalar == 0u) return 0;
    if (scalar >= 'a' && scalar <= 'z') return 1;
    if (scalar == ',' || scalar == ';' || scalar == ')' || scalar == ']') {
        return 1;
    }
    if ((scalar >= 0x00E0u && scalar <= 0x00F6u) ||
        (scalar >= 0x00F8u && scalar <= 0x00FFu) ||
        (scalar >= 0x03B1u && scalar <= 0x03C9u) ||
        (scalar >= 0x0430u && scalar <= 0x044Fu)) {
        return 1;
    }
    return 0;
}

int ro_text_ends_hyphen(const char *text, size_t bytes) {
    size_t start;
    size_t end;
    ro_trim_bounds(text, bytes, &start, &end);
    if (start >= end) return 0;
    if (text[end - 1u] == '-') return 1;
    if (end - start >= 3u &&
        memcmp(text + end - 3u, "\xE2\x80\x90", 3) == 0) { /* U+2010 */
        return 1;
    }
    if (end - start >= 2u &&
        memcmp(text + end - 2u, "\xC2\xAD", 2) == 0) { /* U+00AD */
        return 1;
    }
    return 0;
}

int ro_line_contains_math_operator(const char *text, size_t bytes) {
    static const char *const tokens[] = {
        "=", "\xE2\x89\x88", "\xE2\x89\xA1", "\xE2\x88\x91", "\xE2\x88\xAB",
        "\xE2\x88\x9A", "\xC2\xB1", "\xE2\x89\xA4", "\xE2\x89\xA5",
        "\xC3\x97", "\xC3\xB7", "\xE2\x86\x92", "\xE2\x88\x9E"
    };
    size_t start;
    size_t end;
    size_t index;
    ro_trim_bounds(text, bytes, &start, &end);
    if (start >= end) return 0;
    for (index = 0u; index < sizeof(tokens) / sizeof(tokens[0]); ++index) {
        size_t length = strlen(tokens[index]);
        size_t pos;
        if (length == 0u || length > end - start) continue;
        for (pos = start; pos + length <= end; ++pos) {
            if (memcmp(text + pos, tokens[index], length) == 0) return 1;
        }
    }
    return 0;
}

/* -------------------------------------------------------- page numbers --- */

static int ro_is_page_number_text(const char *text, size_t bytes) {
    size_t start;
    size_t end;
    size_t pos;
    size_t digits = 0u;
    ro_trim_bounds(text, bytes, &start, &end);
    if (start >= end || end - start > 24u) return 0;
    pos = start;
    /* Optional "page"/"p." prefix. */
    if (ro_ci_prefix(text, end, pos, "page")) {
        pos += 4u;
        while (pos < end && ro_is_space((unsigned char)text[pos])) pos++;
    } else if (pos + 2u <= end && (text[pos] == 'p' || text[pos] == 'P') &&
               text[pos + 1u] == '.') {
        pos += 2u;
        while (pos < end && ro_is_space((unsigned char)text[pos])) pos++;
    }
    while (pos < end) {
        unsigned char c = (unsigned char)text[pos];
        if (ro_is_digit(c)) {
            digits++;
        } else if (c == '-' || c == ' ' || c == '/' || c == '.' ||
                   c == 'p' || c == 'P' || c == 'a' || c == 'g' || c == 'e' ||
                   c == 'o' || c == 'f' || c == 'O' || c == 'F') {
            /* allowed separators / "of" */
        } else {
            return 0;
        }
        pos++;
    }
    if (digits > 0u) return 1;
    /* Roman numeral page numbers. */
    if (end - start <= 8u) {
        int roman = 1;
        for (pos = start; pos < end; ++pos) {
            char c = text[pos];
            if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
            if (c != 'i' && c != 'v' && c != 'x' && c != 'l' && c != 'c' &&
                c != 'd' && c != 'm') {
                roman = 0;
                break;
            }
        }
        if (roman) return 1;
    }
    return 0;
}

/* ------------------------------------------------------- role assigning --- */

static int ro_line_above_has_larger(const RoBuild *build, const RoLine *line,
                                    double median_size) {
    size_t index;
    for (index = 0u; index < build->line_count; ++index) {
        const RoLine *other = &build->lines[index];
        if (other == line) continue;
        if ((other->flags & QW_PDF_READING_LINE_FLAG_ARTIFACT) != 0u) continue;
        if (other->bbox.y0 > line->bbox.y0 + 0.5 * median_size &&
            other->max_up > line->max_up * 1.05) {
            return 1;
        }
    }
    return 0;
}

static int ro_has_body_below(const RoBuild *build, const RoLine *line,
                             double median_size) {
    size_t index;
    for (index = 0u; index < build->line_count; ++index) {
        const RoLine *other = &build->lines[index];
        if (other == line) continue;
        if (other->orig_center_y <
            line->orig_center_y - 0.75 * median_size) {
            return 1;
        }
    }
    return 0;
}

static int ro_has_body_above(const RoBuild *build, const RoLine *line,
                             double median_size) {
    size_t index;
    for (index = 0u; index < build->line_count; ++index) {
        const RoLine *other = &build->lines[index];
        if (other == line) continue;
        if (other->orig_center_y >
            line->orig_center_y + 0.75 * median_size) {
            return 1;
        }
    }
    return 0;
}

int ro_classify_roles(RoBuild *build, double *out_median_size) {
    double median_size;
    double frame_height;
    double frame_y0;
    double frame_y1;
    double band;
    double *sizes;
    size_t total = 0u;
    size_t index;

    if (build->layout != NULL) {
        build->page_info = *qw_pdf_layout_page_info(build->layout);
    }
    if (build->analysis != NULL) {
        const QwPdfSemanticResult *semantic =
            qw_pdf_page_analysis_semantic(build->analysis);
        if (semantic != NULL) {
            const QwPdfLayoutSnapshot *base = qw_pdf_semantic_layout(semantic);
            if (base != NULL) {
                QwPdfLayoutPageInfo info = *qw_pdf_layout_page_info(base);
                if (build->layout == NULL ||
                    build->layout == qw_pdf_page_analysis_layout(
                                         build->analysis)) {
                    build->page_info = info;
                }
            }
        }
    }
    build->frame = build->page_info.crop_box;
    if (!(build->frame.x1 > build->frame.x0 &&
          build->frame.y1 > build->frame.y0)) {
        build->frame = build->page_info.media_box;
    }
    build->page_width = build->frame.x1 - build->frame.x0;
    build->page_height = build->frame.y1 - build->frame.y0;
    if (build->page_width <= 0.0) build->page_width = 612.0;
    if (build->page_height <= 0.0) build->page_height = 792.0;

    sizes = (double *)malloc((build->cluster_count + 1u) * sizeof(double));
    if (sizes == NULL) {
        return ro_set_error(build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                            QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                            "cannot allocate role size keys");
    }
    for (index = 0u; index < build->line_count; ++index) {
        const RoLine *line = &build->lines[index];
        size_t weight = line->count > 0u ? line->count : 1u;
        if ((line->flags & QW_PDF_READING_LINE_FLAG_ARTIFACT) != 0u) continue;
        while (weight-- > 0u) sizes[total++] = line->max_up;
    }
    if (total == 0u) {
        free(sizes);
        median_size = 1.0;
    } else {
        size_t pos;
        for (pos = 1u; pos < total; ++pos) {
            double value = sizes[pos];
            size_t at = pos;
            while (at > 0u && sizes[at - 1u] > value) {
                sizes[at] = sizes[at - 1u];
                --at;
            }
            sizes[at] = value;
        }
        median_size = sizes[total / 2u];
        free(sizes);
        if (median_size < 1.0) median_size = 1.0;
    }
    if (out_median_size != NULL) *out_median_size = median_size;

    frame_y0 = build->frame.y0;
    frame_y1 = build->frame.y1;
    frame_height = frame_y1 - frame_y0;
    band = 0.08 * frame_height;

    for (index = 0u; index < build->line_count; ++index) {
        RoLine *line = &build->lines[index];
        if ((line->flags & QW_PDF_READING_LINE_FLAG_ARTIFACT) != 0u) {
            line->role = QW_PDF_READING_BLOCK_ARTIFACT;
            continue;
        }
        line->role = QW_PDF_READING_BLOCK_PARAGRAPH;
        if ((line->flags & QW_PDF_READING_LINE_FLAG_VERTICAL) != 0u) {
            continue;
        }
        /* Running header / footer: page band plus small text or page number. */
        if (line->bbox.y0 >= frame_y1 - band &&
            line->bbox.y0 < frame_y1 &&
            ro_has_body_below(build, line, median_size) &&
            (line->max_up <= 0.95 * median_size ||
             ro_is_page_number_text(line->text, line->text_bytes))) {
            line->role = QW_PDF_READING_BLOCK_HEADER;
            continue;
        }
        if (line->bbox.y1 <= frame_y0 + band &&
            line->bbox.y1 > frame_y0 &&
            ro_has_body_above(build, line, median_size) &&
            (line->max_up <= 0.95 * median_size ||
             ro_is_page_number_text(line->text, line->text_bytes))) {
            line->role = QW_PDF_READING_BLOCK_FOOTER;
            continue;
        }
    }
    /* Footnotes: clearly smaller text in the lower part of the body with
     * larger text above it. */
    for (index = 0u; index < build->line_count; ++index) {
        RoLine *line = &build->lines[index];
        if (line->role != QW_PDF_READING_BLOCK_PARAGRAPH) continue;
        if ((line->flags & QW_PDF_READING_LINE_FLAG_VERTICAL) != 0u) continue;
        if (line->max_up <= 0.82 * median_size &&
            line->orig_center_y <= frame_y0 + 0.35 * frame_height &&
            ro_line_above_has_larger(build, line, median_size)) {
            line->role = QW_PDF_READING_BLOCK_FOOTNOTE;
        }
    }
    /* Title: large text in the top half. */
    for (index = 0u; index < build->line_count; ++index) {
        RoLine *line = &build->lines[index];
        if (line->role != QW_PDF_READING_BLOCK_PARAGRAPH) continue;
        if ((line->flags & QW_PDF_READING_LINE_FLAG_VERTICAL) != 0u) continue;
        if (line->max_up >= 1.35 * median_size &&
            line->orig_center_y >= frame_y0 + 0.5 * frame_height) {
            line->role = QW_PDF_READING_BLOCK_TITLE;
        }
    }
    /* Headings: size or section pattern. */
    for (index = 0u; index < build->line_count; ++index) {
        RoLine *line = &build->lines[index];
        if (line->role != QW_PDF_READING_BLOCK_PARAGRAPH) continue;
        if ((line->flags & QW_PDF_READING_LINE_FLAG_VERTICAL) != 0u) continue;
        if ((line->max_up >= 1.12 * median_size &&
             line->max_up < 1.35 * median_size) ||
            ro_line_is_heading_text(line->text, line->text_bytes)) {
            line->role = QW_PDF_READING_BLOCK_HEADING;
        }
    }
    /* Captions. */
    for (index = 0u; index < build->line_count; ++index) {
        RoLine *line = &build->lines[index];
        if (line->role != QW_PDF_READING_BLOCK_PARAGRAPH) continue;
        if (ro_line_starts_caption(line->text, line->text_bytes)) {
            line->role = QW_PDF_READING_BLOCK_CAPTION;
        }
    }
    /* Wrapped caption lines: a body line directly below a caption line with
     * a similar left edge and size joins the caption. */
    for (index = 0u; index < build->line_count; ++index) {
        RoLine *line = &build->lines[index];
        size_t other;
        if (line->role != QW_PDF_READING_BLOCK_PARAGRAPH) continue;
        if ((line->flags & QW_PDF_READING_LINE_FLAG_VERTICAL) != 0u) continue;
        for (other = 0u; other < build->line_count; ++other) {
            const RoLine *previous = &build->lines[other];
            double gap;
            if (previous->role != QW_PDF_READING_BLOCK_CAPTION) continue;
            gap = previous->bbox.y0 - line->bbox.y1;
            if (gap < -1.0 || gap > 1.6 * median_size) continue;
            if (fabs(previous->bbox.x0 - line->bbox.x0) >
                2.0 * median_size) {
                continue;
            }
            if (fabs(previous->max_up - line->max_up) > 0.1 * median_size) {
                continue;
            }
            line->role = QW_PDF_READING_BLOCK_CAPTION;
            break;
        }
    }
    /* List items (after headings/captions so numbering on a heading stays a
     * heading). */
    for (index = 0u; index < build->line_count; ++index) {
        RoLine *line = &build->lines[index];
        if (line->role != QW_PDF_READING_BLOCK_PARAGRAPH) continue;
        if (ro_line_has_bullet(line->text, line->text_bytes) ||
            ro_line_has_numbered_item(line->text, line->text_bytes)) {
            line->role = QW_PDF_READING_BLOCK_LIST_ITEM;
        }
    }
    return QW_STATUS_OK;
}

/* ------------------------------------------------------------- formulas --- */

/* Median of normal gaps between consecutive body lines (vertical direction).
 * Used for centered formcheck isolation only as a coarse hint. */
static double ro_median_line_gap(const RoBuild *build, double median_size) {
    double *gaps;
    size_t count = 0u;
    size_t line;
    double result = 2.0;
    gaps = (double *)malloc((build->line_count + 1u) * sizeof(double));
    if (gaps == NULL) return result;
    for (line = 0u; line < build->line_count; ++line) {
        const RoLine *current = &build->lines[line];
        size_t other;
        double best = 1e9;
        if ((current->flags & QW_PDF_READING_LINE_FLAG_VERTICAL) != 0u) {
            continue;
        }
        if (current->role == QW_PDF_READING_BLOCK_HEADER ||
            current->role == QW_PDF_READING_BLOCK_FOOTER ||
            current->role == QW_PDF_READING_BLOCK_FOOTNOTE ||
            current->role == QW_PDF_READING_BLOCK_ARTIFACT ||
            current->role == QW_PDF_READING_BLOCK_TABLE) {
            continue;
        }
        for (other = 0u; other < build->line_count; ++other) {
            const RoLine *candidate = &build->lines[other];
            double gap;
            if (other == line) continue;
            if (fabs(candidate->bbox.x0 - current->bbox.x0) >
                4.0 * median_size) {
                continue;
            }
            if (candidate->bbox.y0 > current->bbox.y1) {
                gap = candidate->bbox.y0 - current->bbox.y1;
            } else if (current->bbox.y0 > candidate->bbox.y1) {
                gap = current->bbox.y0 - candidate->bbox.y1;
            } else {
                continue;
            }
            if (gap < 0.0 || gap > 2.0 * median_size) continue;
            if (gap < best) best = gap;
        }
        if (best < 1e8) gaps[count++] = best;
    }
    if (count > 0u) {
        size_t i;
        for (i = 1u; i < count; ++i) {
            double value = gaps[i];
            size_t at = i;
            while (at > 0u && gaps[at - 1u] > value) {
                gaps[at] = gaps[at - 1u];
                --at;
            }
            gaps[at] = value;
        }
        result = gaps[count / 2u];
        if (result < 1.0) result = 1.0;
    }
    free(gaps);
    return result;
}

static void ro_formula_line_centered(const RoBuild *build,
                                     const RoLine *line, int *out_centered,
                                     int *out_isolated, double median_gap,
                                     double median_size) {
    double x0;
    double x1;
    double center;
    double region_center;
    double region_width;
    double width;
    double gap_above = 1e9;
    double gap_below = 1e9;
    size_t index;
    if (line->column != (uint32_t)QW_PDF_READING_ORDER_NO_INDEX &&
        build->column_count >= 2u && build->col_x0 != NULL) {
        x0 = build->col_x0[line->column];
        x1 = build->col_x1[line->column];
    } else {
        x0 = build->frame.x0;
        x1 = build->frame.x1;
    }
    region_width = x1 - x0;
    region_center = 0.5 * (x0 + x1);
    center = 0.5 * (line->bbox.x0 + line->bbox.x1);
    width = line->bbox.x1 - line->bbox.x0;
    *out_centered = region_width > 1.0 &&
                    fabs(center - region_center) <=
                        0.08 * region_width + 3.0 &&
                    width <= 0.78 * region_width;
    for (index = 0u; index < build->line_count; ++index) {
        const RoLine *other = &build->lines[index];
        double gap;
        if (other == line) continue;
        if ((other->flags & QW_PDF_READING_LINE_FLAG_VERTICAL) != 0u) {
            continue;
        }
        if (other->role == QW_PDF_READING_BLOCK_HEADER ||
            other->role == QW_PDF_READING_BLOCK_FOOTER ||
            other->role == QW_PDF_READING_BLOCK_FOOTNOTE ||
            other->role == QW_PDF_READING_BLOCK_ARTIFACT) {
            continue;
        }
        if (fabs(other->bbox.x0 - line->bbox.x0) > 0.75 * region_width) {
            continue;
        }
        if (other->bbox.y0 >= line->bbox.y1) {
            gap = other->bbox.y0 - line->bbox.y1;
            if (gap < gap_above) gap_above = gap;
        } else if (line->bbox.y0 >= other->bbox.y1) {
            gap = line->bbox.y0 - other->bbox.y1;
            if (gap < gap_below) gap_below = gap;
        }
    }
    *out_isolated =
        (gap_above >= 1.25 * median_gap || gap_above > 1e8) &&
        (gap_below >= 1.25 * median_gap || gap_below > 1e8);
    (void)median_size;
}

int ro_detect_formulas(RoBuild *build) {
    double median_size;
    double median_gap;
    size_t index;
    median_size = ro_median_line_size(build);
    median_gap = ro_median_line_gap(build, median_size);
    for (index = 0u; index < build->line_count; ++index) {
        RoLine *line = &build->lines[index];
        size_t cluster_index;
        size_t nonspace = 0u;
        size_t math = 0u;
        size_t unmapped = 0u;
        size_t actual = 0u;
        double math_ratio;
        double unmapped_ratio;
        double actual_ratio;
        int centered = 0;
        int isolated = 0;
        int strong_math;
        int all_unmapped;
        int display;
        if ((line->flags & QW_PDF_READING_LINE_FLAG_VERTICAL) != 0u) continue;
        if (line->flags & QW_PDF_READING_LINE_FLAG_ARTIFACT) continue;
        if (line->role == QW_PDF_READING_BLOCK_HEADER ||
            line->role == QW_PDF_READING_BLOCK_FOOTER ||
            line->role == QW_PDF_READING_BLOCK_FOOTNOTE ||
            line->role == QW_PDF_READING_BLOCK_TITLE ||
            line->role == QW_PDF_READING_BLOCK_HEADING ||
            line->role == QW_PDF_READING_BLOCK_CAPTION ||
            line->role == QW_PDF_READING_BLOCK_LIST_ITEM ||
            line->role == QW_PDF_READING_BLOCK_TABLE) {
            continue;
        }
        for (cluster_index = 0u; cluster_index < line->count; ++cluster_index) {
            const RoCluster *record =
                &build->clusters[line->clusters[cluster_index]];
            if ((record->flags & RO_CLUSTER_WHITESPACE) != 0u) continue;
            nonspace++;
            if ((record->flags & RO_CLUSTER_MATH) != 0u) math++;
            if ((record->flags & RO_CLUSTER_UNMAPPED) != 0u) unmapped++;
            if ((record->flags & RO_CLUSTER_ACTUAL_TEXT) != 0u) actual++;
        }
        if (nonspace == 0u) continue;
        math_ratio = (double)math / (double)nonspace;
        unmapped_ratio = (double)unmapped / (double)nonspace;
        actual_ratio = (double)actual / (double)nonspace;
        ro_formula_line_centered(build, line, &centered, &isolated,
                                 median_gap, median_size);
        strong_math = math_ratio >= 0.5;
        all_unmapped = unmapped_ratio >= 0.8;
        display = strong_math ||
                  (all_unmapped && isolated) ||
                  (centered && isolated &&
                   ro_line_contains_math_operator(line->text,
                                                  line->text_bytes)) ||
                  (actual_ratio >= 0.8 && centered && isolated);
        if (display) {
            line->formula = 1;
            line->role = QW_PDF_READING_BLOCK_FORMULA;
            line->flags |= QW_PDF_READING_LINE_FLAG_FORMULA_DISPLAY;
            build->page_flags |= QW_PDF_READING_ORDER_FLAG_FORMULA_DETECTED;
            continue;
        }
        /* Inline formula: runs of math or unmapped clusters inside a text
         * line. */
        if (line->role == QW_PDF_READING_BLOCK_PARAGRAPH ||
            line->role == QW_PDF_READING_BLOCK_ABSTRACT ||
            line->role == QW_PDF_READING_BLOCK_LIST_ITEM ||
            line->role == QW_PDF_READING_BLOCK_REFERENCE) {
            size_t start = 0u;
            while (start < line->count) {
                const RoCluster *record =
                    &build->clusters[line->clusters[start]];
                int candidate =
                    (record->flags & RO_CLUSTER_WHITESPACE) == 0u &&
                    ((record->flags & RO_CLUSTER_MATH) != 0u ||
                     (record->flags & RO_CLUSTER_UNMAPPED) != 0u);
                if (!candidate) {
                    start++;
                    continue;
                }
                {
                    size_t end = start;
                    size_t run_math = 0u;
                    while (end < line->count) {
                        const RoCluster *item =
                            &build->clusters[line->clusters[end]];
                        if ((item->flags & RO_CLUSTER_WHITESPACE) != 0u ||
                            ((item->flags & RO_CLUSTER_MATH) == 0u &&
                             (item->flags & RO_CLUSTER_UNMAPPED) == 0u)) {
                            break;
                        }
                        if ((item->flags & RO_CLUSTER_MATH) != 0u) run_math++;
                        end++;
                    }
                    if (run_math > 0u || end - start >= 2u) {
                        line->flags |=
                            QW_PDF_READING_LINE_FLAG_FORMULA_INLINE;
                        build->page_flags |=
                            QW_PDF_READING_ORDER_FLAG_FORMULA_DETECTED;
                    }
                    start = end;
                }
            }
        }
    }
    return QW_STATUS_OK;
}
