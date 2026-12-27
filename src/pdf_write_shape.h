/* Private Flow writer adapter. Positioned IR keeps its original glyph order.
 * Share the F8 font program with F10, using stable one-based CIDs until the
 * final subset GIDs are known. */
#ifdef QW_PDFW_FORWARD_SHAPING
#include "quirewise/font/font.h"
#include "quirewise/shaping/shaping.h"
#include "quirewise/unicode/unicode.h"

static uint32_t qw_pdfw_lookup(void *user, uint32_t cp, uint16_t *advance) {
    const QwPdfFont *font = (const QwPdfFont *)user;
    uint16_t gid = qw_pdf_font_gid(font, cp);
    if (gid) {
        size_t size;
        const uint8_t *data = qw_pdf_font_data(font, &size);
        *advance = qwf_truetype_advance_1000(data, size, gid);
    }
    return gid;
}

typedef QwsGlyph QwPdfFlowGlyph;
#else
typedef struct QwPdfFlowGlyph {
    uint32_t gid, scalar;
    uint16_t advance;
} QwPdfFlowGlyph;
#endif

/* Keep distinct logical source sequences even when a font aliases glyphs.
 * A composed cluster can occupy fewer CIDs than it has input scalars. */
static size_t qw_pdfw_source_cid(QwPdfWriter *writer, QwPdfWGlyphs *font,
                                uint16_t gid, const uint32_t *source, size_t count) {
    size_t k;
    QwPdfWMapping *entry;
    uint32_t *copy;
    if (!count || count > 63) return SIZE_MAX;
    for (entry = font->mappings; entry; entry = entry->next)
        if (font->gids[entry->index] == gid && entry->count == count &&
            !memcmp(entry->source, source, count * sizeof(*source))) return entry->index;
    for (k = 0; k < font->count; ++k)
        if (font->gids[k] == gid && font->codepoints[k] == *source && count == 1) {
            for (entry = font->mappings; entry && entry->index != k; entry = entry->next) {}
            if (!entry) return k;
        }
    if (k >= 65535) return SIZE_MAX;
    if (k == font->capacity) {
        size_t cap = k ? 2 * k : 128;
        uint16_t *ids = realloc(font->gids, cap * sizeof(*ids));
        unsigned *cps;
        if (!ids) return SIZE_MAX;
        font->gids = ids;
        cps = realloc(font->codepoints, cap * sizeof(*cps));
        if (!cps) return SIZE_MAX;
        font->codepoints = cps;
        font->capacity = cap;
    }
    if (count > 1) {
        entry = qw_arena_alloc(writer->arena, sizeof(*entry), _Alignof(QwPdfWMapping));
        copy = qw_arena_alloc(writer->arena, count * sizeof(*copy), _Alignof(uint32_t));
        if (!entry || !copy) return SIZE_MAX;
        memcpy(copy, source, count * sizeof(*copy));
        entry->source = copy;
        entry->index = k;
        entry->count = count;
        entry->next = font->mappings;
        font->mappings = entry;
    }
    font->gids[k] = gid;
    font->codepoints[k] = *source;
    ++font->count;
    return k;
}

static int qw_pdfw_emit_shape(QwPdfWriter *writer, QwBuffer *out,
                               const uint32_t *s,
                               const QwPdfFlowGlyph *glyphs, size_t count, int arabic,
                               double x, double y, double pt) {
    size_t i, k, step;
    int reverse = 0;
    QwPdfWGlyphs *font = arabic ? writer->arabic_glyphs : writer->flow_glyphs;
#ifdef QW_PDFW_FORWARD_SHAPING
    /* Paint a pure RTL run from its right edge so content-stream order
     * remains logical for readers which ignore marked-content ActualText. */
    reverse = arabic;
    for (i = 0; i < count; ++i) if (!glyphs[i].rtl) reverse = 0;
    if (reverse)
        for (i = 0; i < count; ++i) x += glyphs[i].advance * pt / 1000.0;
#else
    (void)s;
#endif
    if (qw_pdfw_printf(out, "BT /F%d %.2f Tf ", arabic ? 11 : 10, pt)
        != QW_STATUS_OK) return 0;
    if (!reverse && qw_pdfw_printf(out, "%.2f %.2f Td <", x, y) != QW_STATUS_OK) return 0;
    for (step = 0; step < count; ++step) {
        uint16_t gid;
        i = reverse ? count - 1 - step : step;
        gid = (uint16_t)glyphs[i].gid;
        const uint32_t *logical = &glyphs[i].scalar;
        size_t length = 1;
#ifdef QW_PDFW_FORWARD_SHAPING
        size_t start = i, stop = i + 1;
        size_t first = glyphs[i].source_first, span = glyphs[i].source_count;
        while (start && glyphs[start - 1].source_first == first) --start;
        while (stop < count && glyphs[stop].source_first == first) ++stop;
        /* RTL clusters are emitted from the opposite end of the visual
         * buffer. Map the original scalars in stream order, never their
         * presentation forms. Retain the existing Indic visual CID order. */
        if ((span > stop - start || (reverse && span == stop - start)) &&
            span - (stop - start) < 63) {
            size_t offset = reverse ? stop - 1 - i : i - start;
            logical = s + first + offset;
            if (offset + 1 == stop - start) length += span - (stop - start);
        } else if (span == 1) logical = s + first;
#endif
        if (reverse) {
            x -= glyphs[i].advance * pt / 1000.0;
            if (qw_pdfw_printf(out, "1 0 0 1 %.3f %.3f Tm <", x, y) != QW_STATUS_OK)
                return 0;
        }
        k = qw_pdfw_source_cid(writer, font, gid, logical, length);
        if (k >= 65535u ||
            qw_pdfw_printf(out, "%04X", (unsigned)(k + 1u)) != QW_STATUS_OK)
            return 0;
        if (reverse && step + 1 != count && qw_pdfw_puts(out, "> Tj ") != QW_STATUS_OK)
            return 0;
    }
    if (!arabic) writer->shaped = 1;
    return qw_pdfw_puts(out, "> Tj ET\n") == QW_STATUS_OK;
}

static int qw_pdfw_shape_face(const char *text, size_t size, size_t n, int arabic,
                              double pt, QwPdfWriter *writer, QwBuffer *out,
                              double x, double y, double *width) {
    size_t i, used, count = 0;
    int result = -1, missing = 0;
    uint32_t *s = NULL;
    QwPdfFlowGlyph *glyphs = NULL;
    QwPdfFont *face = qw_pdfw_embedded_font;
    double measured = 0;
#ifdef QW_PDFW_FORWARD_SHAPING
    QwsShapeWork work = {0};
    const uint8_t *bytes;
    size_t length;
#endif
    if (!n || n > UINT32_MAX || n > SIZE_MAX / sizeof(*glyphs)) return -1;
    if (arabic) {
        if (!qw_pdfw_arabic_font)
            qw_pdfw_arabic_font = qw_pdfw_load_font_bytes(qw_pdf_arabic_font_bytes,
                                                          qw_pdf_arabic_font_size);
        face = qw_pdfw_arabic_font;
        if (!face) return -1;
    }
    s = (uint32_t *)calloc(n, sizeof(*s));
    glyphs = (QwPdfFlowGlyph *)calloc(n, sizeof(*glyphs));
    if (!s || !glyphs) { result = -1; goto done; }
    for (used = 0, i = 0; i < n; ++i) {
        size_t len;
        if (!qw_pdfw_utf8_next((const unsigned char *)text + used, size - used, s + i, &len))
            goto done;
        used += len;
    }
#ifdef QW_PDFW_FORWARD_SHAPING
    work.order = (uint32_t *)calloc(n, sizeof(*work.order));
    work.words = (uint32_t *)calloc(n, 2u * sizeof(*work.words));
    work.boundaries = (size_t *)calloc(n + 1u, sizeof(*work.boundaries));
    work.clusters = (QwsCluster *)calloc(n, sizeof(*work.clusters));
    if (!work.order || !work.words || !work.boundaries || !work.clusters) {
        result = -1;
        goto done;
    }
    bytes = qw_pdf_font_data(face, &length);
    if (qws_shape_truetype_run(s, n, qw_pdfw_lookup, face, bytes, length,
                               qwf_truetype_advance_1000, work, glyphs, &count) != QWS_OK)
        goto done;
#else
    /* The legacy build has no shaper. Preserve the real mapped glyphs and
     * logical source without claiming contextual placement. */
    count = n;
    for (i = 0; i < count; ++i) {
        int control = s[i] == 0x200C || s[i] == 0x200D;
        uint16_t gid = qw_pdf_font_gid(face, control ? 0x20u : s[i]);
        glyphs[i].scalar = s[i];
        glyphs[i].gid = gid;
        if (gid && !control) glyphs[i].advance = qw_pdf_font_advance(face, gid);
    }
    if (writer && writer->report && !writer->warned_positioning) {
        writer->warned_positioning = 1;
        qw_report_add_warning(writer->report, "pdf/basic_glyph_placement",
                              "Fallback text uses nominal glyphs without contextual shaping", NULL);
    }
#endif
    for (i = 0; i < count; ++i) {
        if (!glyphs[i].gid) {
            uint16_t gid = qw_pdf_font_gid(face, '?');
            if (!gid) goto done;
            missing = 1;
            glyphs[i].gid = gid;
            glyphs[i].advance = qw_pdf_font_advance(face, gid);
        }
        measured += (double)glyphs[i].advance * pt / 1000.0;
    }
    if (writer && missing && writer->report && !writer->warned_glyph) {
        writer->warned_glyph = 1;
        qw_report_add_warning(writer->report, "pdf/glyph_substitution",
                              "Unmapped glyphs use '?' with logical ActualText", NULL);
    }
    *width = measured;
    result = writer && !qw_pdfw_emit_shape(writer, out, s, glyphs, count, arabic,
                                            x, y, pt) ? -1 : 1;
done:
#ifdef QW_PDFW_FORWARD_SHAPING
    free(work.clusters);
    free(work.boundaries);
    free(work.words);
    free(work.order);
#endif
    free(glyphs);
    free(s);
    return result;
}

/* Only split runs requiring fallback. Ordinary WinAnsi and CJK text stays
 * on its original route. Controls belong to the joining script, except
 * beside CJK where the blank glyph must come from the Flow face. */
static int qw_pdfw_face_for(uint32_t cp, int preceding) {
    if (cp == 0x200C || cp == 0x200D) return preceding == 11 ? 11 : 10;
    if (cp >= 0x0600 && cp <= 0x06FF) return 11;
    if (qw_pdfw_winansi_code(cp) < 0 && qw_pdfw_cjk_font &&
        qw_pdf_font_gid(qw_pdfw_cjk_font, cp)) return 9;
    return 10;
}

static int qw_pdfw_pieces(const char *text, size_t size, double pt,
                          QwPdfWriter *writer, QwBuffer *out, double x,
                          double y, double *width) {
    const unsigned char *bytes = (const unsigned char *)text;
    size_t pos, len, start, n, controls_end = 0;
    int face = 0, control_face = 10;
    uint32_t cp;
    double measured = 0;
    pos = 0;
    while (pos < size) {
        double advance = 0;
        start = pos;
        n = 0;
        while (pos < size) {
            int next;
            if (!qw_pdfw_utf8_next(bytes + pos, size - pos, &cp, &len)) return -1;
            next = qw_pdfw_face_for(cp, face);
            if ((cp == 0x200C || cp == 0x200D) && face != 11) {
                /* Inspect a chain only once. A leading joiner affects the
                 * following Arabic letter even at a fallback boundary. */
                if (pos >= controls_end) {
                    controls_end = pos + len;
                    control_face = 10;
                    while (controls_end < size) {
                        uint32_t after;
                        size_t bytes_after;
                        if (!qw_pdfw_utf8_next(bytes + controls_end, size - controls_end,
                                               &after, &bytes_after)) return -1;
                        if (after != 0x200C && after != 0x200D) {
                            if (qw_pdfw_face_for(after, 0) == 11) control_face = 11;
                            break;
                        }
                        controls_end += bytes_after;
                    }
                }
                next = control_face;
            }
            if (n && next != face) break;
            face = next;
            ++n;
            pos += len;
        }
        if (face == 9) {
            size_t cursor = start;
            if (out && qw_pdfw_printf(out, "BT /F9 %.2f Tf %.2f %.2f Td <",
                                      pt, x + measured, y) != QW_STATUS_OK) return -1;
            while (cursor < pos) {
                uint16_t gid;
                if (!qw_pdfw_utf8_next(bytes + cursor, pos - cursor, &cp, &len)) return -1;
                cursor += len;
                gid = qw_pdf_font_gid(qw_pdfw_cjk_font, cp);
                advance += qw_pdf_font_advance(qw_pdfw_cjk_font, gid) * pt / 1000.0;
                if (qw_pdfw_cjk_subset) gid = qw_pdfw_cjk_subset->map[gid];
                if (out && (!gid || gid == 0xFFFF ||
                    qw_pdfw_printf(out, "%04X", (unsigned)gid) != QW_STATUS_OK)) return -1;
            }
            if (out && qw_pdfw_puts(out, "> Tj ET\n") != QW_STATUS_OK) return -1;
        } else if (qw_pdfw_shape_face(text + start, pos - start, n, face == 11,
                                      pt, writer, out, x + measured, y, &advance) < 0)
            return -1;
        measured += advance;
    }
    *width = measured;
    return 1;
}

#include "pdf_write_bidi.h"

static int qw_pdfw_shape(const char *text, size_t size, double pt,
                         QwPdfWriter *writer, QwBuffer *out, double x,
                         double y, double *width) {
    const unsigned char *bytes = (const unsigned char *)text;
    size_t pos = 0, len;
    uint32_t cp;
    int needed = 0, arabic = 0;
    double measured = 0;
    if (!qw_pdfw_embedded_font || !qw_pdfw_needs_cjk(text, size)) return 0;
    while (pos < size) {
        if (!qw_pdfw_utf8_next(bytes + pos, size - pos, &cp, &len)) return 0;
        pos += len;
        if (cp >= 0x0600 && cp <= 0x06FF) arabic = 1;
        if (qw_pdfw_winansi_code(cp) < 0 && qw_pdfw_face_for(cp, 0) != 9) needed = 1;
    }
    if (!needed) return 0;
    /* Use one substitution for the complete span. Reordering the logical
     * text of each face separately would lose the input reading order. */
    if (out) {
        if (qw_pdfw_puts(out, "/Span << /ActualText <FEFF") != QW_STATUS_OK) return -1;
        for (pos = 0; pos < size; pos += len) {
            if (!qw_pdfw_utf8_next(bytes + pos, size - pos, &cp, &len)) return -1;
            if (cp > 0xFFFFu) {
                cp -= 0x10000u;
                if (qw_pdfw_printf(out, "%04X", (unsigned)(0xD800u + (cp >> 10)))
                    != QW_STATUS_OK) return -1;
                cp = 0xDC00u + (cp & 1023u);
            }
            if (qw_pdfw_printf(out, "%04X", (unsigned)cp) != QW_STATUS_OK) return -1;
        }
        if (qw_pdfw_puts(out, "> >> BDC\n") != QW_STATUS_OK) return -1;
    }
    if (arabic && memchr(text, ' ', size)) {
        if (qw_pdfw_bidi_words(text, size, pt, writer, out, x, y, &measured) < 0)
            return -1;
    } else if (qw_pdfw_pieces(text, size, pt, writer, out, x, y, &measured) < 0)
        return -1;
    if (out && qw_pdfw_puts(out, "EMC\n") != QW_STATUS_OK) return -1;
    *width = measured;
    return 1;
}
