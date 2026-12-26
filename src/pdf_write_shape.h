/* Private Flow writer adapter. Positioned IR keeps its original glyph order.
 * Share the F8 font program with F10, using stable one-based CIDs until the
 * final subset GIDs are known. */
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

static int qw_pdfw_emit_shape(QwPdfWriter *writer, QwBuffer *out,
                               const uint32_t *s, size_t n,
                               const QwsGlyph *glyphs, size_t count,
                               double x, double y, double pt) {
    size_t i, k;
    QwPdfWGlyphs *font = writer->flow_glyphs;
    if (qw_pdfw_puts(out, "/Span << /ActualText <FEFF") != QW_STATUS_OK)
        return 0;
    for (i = 0; i < n; ++i) {
        uint32_t c = s[i];
        if (c > 0xFFFFu) {
            c -= 0x10000u;
            if (qw_pdfw_printf(out, "%04X", (unsigned)(0xD800u + (c >> 10))) !=
                QW_STATUS_OK) return 0;
            c = 0xDC00u + (c & 1023u);
        }
        if (qw_pdfw_printf(out, "%04X", (unsigned)c) != QW_STATUS_OK)
            return 0;
    }
    if (qw_pdfw_printf(out, "> >> BDC\nBT /F10 %.2f Tf %.2f %.2f Td <",
                       pt, x, y) != QW_STATUS_OK) return 0;
    for (i = 0; i < count; ++i) {
        uint16_t gid = (uint16_t)glyphs[i].gid;
        qw_pdfw_add_glyph(font, gid, glyphs[i].scalar);
        for (k = 0; k < font->count && font->gids[k] != gid; ++k) {}
        if (k == font->count || k >= 65535u ||
            qw_pdfw_printf(out, "%04X", (unsigned)(k + 1u)) != QW_STATUS_OK)
            return 0;
    }
    writer->shaped = 1;
    return qw_pdfw_puts(out, "> Tj ET\nEMC\n") == QW_STATUS_OK;
}

/* Return 1 for a shaped run, 0 to use the original WinAnsi/CJK route, and
 * -1 if output cannot be committed. The same advances drive fitting and W. */
static int qw_pdfw_shape(const char *text, size_t size, double pt,
                         QwPdfWriter *writer, QwBuffer *out, double x,
                         double y, double *width) {
    size_t n, i, used = 0, count = 0;
    int valid, selected = 0, result = 0, missing = 0;
    QwsShapeWork work;
    uint32_t *s;
    QwsGlyph *glyphs;
    double measured = 0;
    if (!qw_pdfw_embedded_font || !qw_pdfw_needs_cjk(text, size)) return 0;
    n = qwu_utf8_scalar_count((const uint8_t *)text, size, &valid);
    if (!valid || !n || n > UINT32_MAX || n > SIZE_MAX / sizeof(QwsCluster))
        return 0;
    s = (uint32_t *)malloc(n * sizeof(*s));
    glyphs = (QwsGlyph *)malloc(n * sizeof(*glyphs));
    work.order = (uint32_t *)malloc(n * sizeof(*work.order));
    work.words = (uint32_t *)malloc(2u * n * sizeof(*work.words));
    work.boundaries = (size_t *)malloc((n + 1u) * sizeof(*work.boundaries));
    work.clusters = (QwsCluster *)malloc(n * sizeof(*work.clusters));
    if (!s || !glyphs || !work.order || !work.words || !work.boundaries ||
        !work.clusters) {
        result = -1;
        goto done;
    }
    for (i = 0; i < n; ++i) {
        size_t len = qwu_utf8_decode_scalar((const uint8_t *)text + used,
                                            size - used, s + i);
        if (!len) goto done;
        used += len;
        if (qw_pdfw_winansi_code(s[i]) >= 0) continue;
        if (qw_pdfw_cjk_font && qw_pdf_font_gid(qw_pdfw_cjk_font, s[i]))
            goto done;
        if (qw_pdf_font_gid(qw_pdfw_embedded_font, s[i]) ||
            qwu_bidi_class(s[i]) == QWU_BIDI_R) selected = 1;
    }
    if (!selected || qws_shape_run(s, n, qw_pdfw_lookup, qw_pdfw_embedded_font,
                                   work, glyphs, &count) != QWS_OK)
        goto done;
    for (i = 0; i < count; ++i) {
        if (!glyphs[i].gid) {
            missing = 1;
            glyphs[i].scalar = '?';
            glyphs[i].gid = qw_pdfw_lookup(qw_pdfw_embedded_font, '?',
                                            &glyphs[i].advance);
            if (!glyphs[i].gid) goto done;
        }
        measured += (double)glyphs[i].advance * pt / 1000.0;
    }
    if (writer && missing && writer->report && !writer->warned_glyph) {
        writer->warned_glyph = 1;
        qw_report_add_warning(writer->report, "pdf/glyph_substitution",
                              "Unmapped glyphs use '?' with logical ActualText",
                              NULL);
    }
    *width = measured;
    result = writer && !qw_pdfw_emit_shape(writer, out, s, n, glyphs, count,
                                            x, y, pt) ? -1 : 1;
done:
    free(work.clusters);
    free(work.boundaries);
    free(work.words);
    free(work.order);
    free(glyphs);
    free(s);
    return result;
}
