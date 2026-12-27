/* A single style run may span several visual lines. Keep the existing
 * line breaker and never combine words across a link or style boundary. */
#ifdef QUIREWISE_PDF_USE_LAYOUT
static int qw_pdfw_join_line(const QwPdfWParagraphItem *items, size_t first, size_t end) {
    size_t i;
    int arabic = 0;
    if (first == end || !items[first].text || !items[end - 1].text) return 0;
    for (i = first; i < end; ++i) {
        if (items[i].run != items[first].run || items[i].hyphen_if_broken) return 0;
        if (items[i].is_space) continue;
        if (!items[i].text) return 0;
        if (qw_pdfw_has_arabic(items[i].text, items[i].length)) arabic = 1;
    }
    /* A UAX #14 opportunity inside a word creates a continuation.
     * Only an actual line break should split its logical substitution. */
    return arabic && end - first > 1;
}

static int qw_pdfw_joined_text(QwPdfWriter *writer, const QwPdfWParagraphItem *items,
                               size_t first, size_t end, double x, double y, double pt) {
    const QwPdfWParagraphItem *last = items + end - 1;
    const QwPdfWParagraphItem *start = items + first;
    size_t size = (size_t)(last->text - start->text) + last->length;
    return qw_pdfw_text_at(writer, x, y, start->text, size, pt, start->flags,
                            0, start->run->href);
}
#else
static int qw_pdfw_rtl_paragraph(const QwRun *run) {
    const char *s = run->text;
    return s && strchr(s, ' ') && !strpbrk(s, "\r\n") && qw_pdfw_has_arabic(s, strlen(s));
}

static int qw_pdfw_rtl_lines(QwPdfWriter *writer, double x, double *y, double right,
                              const QwRun *run, double pt, uint32_t flags) {
    const char *s = run->text;
    double height = qw_pdfw_line_height(pt);
    flags |= run->style.flags;
    if (qw_pdfw_ensure_page(writer) != QW_STATUS_OK) return QW_STATUS_ERR_OUT_OF_MEMORY;
    while (*s) {
        const char *end, *word;
        double width = 0;
        while (*s == ' ') ++s;
        if (!*s) break;
        end = word = s;
        while (*word) {
            const char *stop = word + strcspn(word, " ");
            double next = width + qw_pdfw_measure(word, (size_t)(stop - word), pt, flags, 0);
            if (word != s) next += (double)(word - end + 1) * pt * 0.278;
            if (word != s && x + next > right) break;
            width = next;
            end = word = stop;
            while (*word == ' ') ++word;
        }
        if (*y + height > QW_PDFW_PAGE_HEIGHT - QW_PDFW_MARGIN) {
            if (qw_pdfw_new_page(writer) != QW_STATUS_OK) return QW_STATUS_ERR_OUT_OF_MEMORY;
            *y = writer->cursor_y;
        }
        if (qw_pdfw_text_at(writer, x, *y, s, (size_t)(end - s), pt, flags, 0,
                            run->href) != QW_STATUS_OK) return QW_STATUS_ERR_OUT_OF_MEMORY;
        *y += height;
        s = word;
    }
    writer->cursor_x = x;
    writer->cursor_y = *y;
    return QW_STATUS_OK;
}
#endif
