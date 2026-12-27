/* Preserve a single logical text span for the words on a Flow line.
 * Positions are visual. The content stream and ActualText follow input
 * order. This handles Arabic words and adjacent left-to-right words in a
 * single style run, without applying paragraph rules to positioned IR. */
typedef struct QwPdfBidiWord {
    size_t start, size;
    double width, x, gap, space_x;
    size_t spaces;
    int rtl;
} QwPdfBidiWord;

static int qw_pdfw_has_arabic(const char *text, size_t size) {
    size_t pos = 0, len;
    while (pos < size) {
        uint32_t cp;
        if (!qw_pdfw_utf8_next((const unsigned char *)text + pos, size - pos, &cp, &len))
            return 0;
        if (cp >= 0x0600 && cp <= 0x06FF) return 1;
        pos += len;
    }
    return 0;
}

static int qw_pdfw_bidi_words(const char *text, size_t size, double pt,
                              QwPdfWriter *writer, QwBuffer *out,
                              double x, double y, double *width) {
    size_t n = 1, i, j, pos = 0;
    QwPdfBidiWord *words;
    double total = 0;
    int base, result = -1;
    for (i = 1; i < size; ++i)
        if (text[i - 1] != ' ' && text[i] == ' ') ++n;
    if (n > SIZE_MAX / sizeof(*words)) return -1;
    words = calloc(n, sizeof(*words));
    if (!words) return -1;
    for (i = 0; i < n; ++i) {
        QwPdfBidiWord *w = words + i;
        w->start = pos;
        while (pos < size && text[pos] != ' ') ++pos;
        w->size = pos - w->start;
        w->rtl = qw_pdfw_has_arabic(text + w->start, w->size);
        if (qw_pdfw_pieces(text + w->start, w->size, pt, NULL, NULL, 0, 0, &w->width) < 0)
            goto done;
        while (pos < size && text[pos] == ' ') {
            ++w->spaces;
            ++pos;
        }
        if (w->spaces) w->gap = (double)(w->spaces + 1) * pt * 0.278;
        total += w->width + w->gap;
    }
    base = words[0].rtl;
    if (base) x += total;
    for (i = 0; i < n; i = j) {
        double length = words[i].width, left;
        for (j = i + 1; j < n && words[j].rtl == words[i].rtl; ++j)
            length += words[j - 1].gap + words[j].width;
        left = base ? x - length : x;
        x += (base ? -1 : 1) * (length + words[j - 1].gap);
        words[j - 1].space_x = base ? x : x - words[j - 1].gap;
        if (words[i].rtl) left += length;
        for (size_t k = i; k < j; ++k) {
            words[k].x = words[k].rtl ? left - words[k].width : left;
            left += (words[k].rtl ? -1 : 1) * (words[k].width + words[k].gap);
            if (k + 1 < j) words[k].space_x = words[k].rtl ? left : left - words[k].gap;
        }
    }
    for (i = 0; out && i < n; ++i) {
        double advance;
        QwPdfBidiWord *w = words + i;
        if (qw_pdfw_pieces(text + w->start, w->size, pt, writer, out, w->x, y, &advance) < 0)
            goto done;
        if (w->spaces && qw_pdfw_pieces(text + w->start + w->size, w->spaces, pt, writer,
                                        out, w->space_x, y, &advance) < 0) goto done;
    }
    *width = total;
    result = 1;
done:
    free(words);
    return result;
}
