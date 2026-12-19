/*
 * T06 unit tests: standard-14 identification/metadata, AFM metrics,
 * Symbol/ZapfDingbats built-in encodings, self-authored glyph data and the
 * advance-width precedence rule.  These tests need no PDF fixture.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "pdf_font_select.h"
#include "pdf_font_selftype.h"
#include "pdf_font_standard14.h"
#include "pdf_font_widths.h"

static unsigned int g_checks;
static unsigned int g_failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        g_checks++;                                                          \
        if (!(cond)) {                                                       \
            g_failures++;                                                    \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
        }                                                                    \
    } while (0)

#define CHECK_NEAR(a, b, eps)                                                \
    do {                                                                     \
        double va_ = (double)(a);                                            \
        double vb_ = (double)(b);                                            \
        g_checks++;                                                          \
        if (fabs(va_ - vb_) > (eps)) {                                       \
            g_failures++;                                                    \
            fprintf(stderr, "FAIL %s:%d: %s=%g vs %s=%g\n", __FILE__,        \
                    __LINE__, #a, va_, #b, vb_);                             \
        }                                                                    \
    } while (0)

static void test_identify_and_metadata(void) {
    CHECK(qw_pdf_standard14_identify("Helvetica", NULL) ==
          QW_PDF_STD14_HELVETICA);
    CHECK(qw_pdf_standard14_identify("ABCDEF+Helvetica-Bold", NULL) ==
          QW_PDF_STD14_HELVETICA_BOLD);
    CHECK(qw_pdf_standard14_identify("Helvetica Oblique", NULL) ==
          QW_PDF_STD14_HELVETICA_OBLIQUE);
    CHECK(qw_pdf_standard14_identify("Helvetica-BoldOblique", NULL) ==
          QW_PDF_STD14_HELVETICA_BOLD_OBLIQUE);
    CHECK(qw_pdf_standard14_identify("ABCDEF+Times-Roman", NULL) ==
          QW_PDF_STD14_TIMES_ROMAN);
    CHECK(qw_pdf_standard14_identify("Times", NULL) == QW_PDF_STD14_TIMES_ROMAN);
    CHECK(qw_pdf_standard14_identify("Times-Bold", NULL) ==
          QW_PDF_STD14_TIMES_BOLD);
    CHECK(qw_pdf_standard14_identify("Times-Italic", NULL) ==
          QW_PDF_STD14_TIMES_ITALIC);
    CHECK(qw_pdf_standard14_identify("Times-BoldItalic", NULL) ==
          QW_PDF_STD14_TIMES_BOLD_ITALIC);
    CHECK(qw_pdf_standard14_identify("Courier", NULL) == QW_PDF_STD14_COURIER);
    CHECK(qw_pdf_standard14_identify("Courier-Bold", NULL) ==
          QW_PDF_STD14_COURIER_BOLD);
    CHECK(qw_pdf_standard14_identify("Courier-Oblique", NULL) ==
          QW_PDF_STD14_COURIER_OBLIQUE);
    CHECK(qw_pdf_standard14_identify("Courier-BoldOblique", NULL) ==
          QW_PDF_STD14_COURIER_BOLD_OBLIQUE);
    CHECK(qw_pdf_standard14_identify("Symbol", NULL) == QW_PDF_STD14_SYMBOL);
    CHECK(qw_pdf_standard14_identify("ZapfDingbats", NULL) ==
          QW_PDF_STD14_ZAPF_DINGBATS);
    CHECK(qw_pdf_standard14_identify("Zapf Dingbats", NULL) ==
          QW_PDF_STD14_ZAPF_DINGBATS);
    CHECK(qw_pdf_standard14_identify("NoSuchFont", "Symbol") ==
          QW_PDF_STD14_SYMBOL);
    CHECK(qw_pdf_standard14_identify("NoSuchFont", "ZapfDingbats") ==
          QW_PDF_STD14_ZAPF_DINGBATS);
    /* Non-standard names must not be misidentified. */
    CHECK(qw_pdf_standard14_identify("Arial", NULL) == QW_PDF_STD14_NONE);
    CHECK(qw_pdf_standard14_identify("HelveticaNeue", NULL) ==
          QW_PDF_STD14_NONE);
    CHECK(qw_pdf_standard14_identify("TimesNewRoman", NULL) ==
          QW_PDF_STD14_NONE);
    CHECK(qw_pdf_standard14_identify("ABCDEF+Arial-BoldMT", NULL) ==
          QW_PDF_STD14_NONE);
    CHECK(qw_pdf_standard14_identify(NULL, NULL) == QW_PDF_STD14_NONE);

    CHECK(strcmp(qw_pdf_standard14_family(QW_PDF_STD14_HELVETICA), "Helvetica") ==
          0);
    CHECK(strcmp(qw_pdf_standard14_family(QW_PDF_STD14_TIMES_BOLD), "Times") ==
          0);
    CHECK(strcmp(qw_pdf_standard14_family(QW_PDF_STD14_COURIER_OBLIQUE),
                 "Courier") == 0);
    CHECK(strcmp(qw_pdf_standard14_family(QW_PDF_STD14_SYMBOL), "Symbol") == 0);
    CHECK(strcmp(qw_pdf_standard14_canonical_name(QW_PDF_STD14_ZAPF_DINGBATS),
                 "ZapfDingbats") == 0);
    CHECK(qw_pdf_standard14_is_symbolic(QW_PDF_STD14_SYMBOL) == 1);
    CHECK(qw_pdf_standard14_is_symbolic(QW_PDF_STD14_ZAPF_DINGBATS) == 1);
    CHECK(qw_pdf_standard14_is_text(QW_PDF_STD14_SYMBOL) == 0);
    CHECK(qw_pdf_standard14_is_text(QW_PDF_STD14_TIMES_ITALIC) == 1);
    CHECK(qw_pdf_standard14_weight(QW_PDF_STD14_HELVETICA_BOLD) == 700);
    CHECK(qw_pdf_standard14_weight(QW_PDF_STD14_TIMES_BOLD_ITALIC) == 700);
    CHECK(qw_pdf_standard14_italic(QW_PDF_STD14_HELVETICA_OBLIQUE) == 1);
    CHECK(qw_pdf_standard14_italic(QW_PDF_STD14_COURIER) == 0);
    CHECK(qw_pdf_standard14_monospace(QW_PDF_STD14_COURIER_BOLD) == 1);
    CHECK(qw_pdf_standard14_serif(QW_PDF_STD14_TIMES_ROMAN) == 1);
    CHECK(qw_pdf_standard14_monospace(QW_PDF_STD14_HELVETICA) == 0);
    CHECK(strcmp(qw_pdf_standard14_replacement_builtin(QW_PDF_STD14_HELVETICA),
                 "noto-sans") == 0);
    CHECK(qw_pdf_standard14_replacement_builtin(QW_PDF_STD14_ZAPF_DINGBATS) ==
          NULL);
    CHECK(strcmp(qw_pdf_standard14_host_family(QW_PDF_STD14_HELVETICA, 0),
                 "Helvetica") == 0);
    CHECK(strcmp(qw_pdf_standard14_host_family(QW_PDF_STD14_HELVETICA, 1),
                 "Arial") == 0);
    CHECK(qw_pdf_standard14_host_family(QW_PDF_STD14_HELVETICA, 2) == NULL);
    CHECK(strcmp(qw_pdf_standard14_host_family(QW_PDF_STD14_TIMES_ROMAN, 1),
                 "Times New Roman") == 0);
    CHECK(strcmp(qw_pdf_standard14_host_family(QW_PDF_STD14_COURIER, 1),
                 "Courier New") == 0);
    CHECK(qw_pdf_standard14_host_family(QW_PDF_STD14_SYMBOL, 0) == NULL);
}

static void test_afm_widths(void) {
    /* S01/R01 expected advances (Adobe Helvetica AFM, 1/1000 em). */
    static const struct {
        unsigned int code;
        unsigned short width;
    } helv[] = {
        {'Q', 778}, {'u', 556}, {'i', 222}, {'r', 333}, {'e', 556},
        {'w', 722}, {'s', 500}, {' ', 278}, {'P', 667}, {'D', 722},
        {'F', 611}, {'1', 556}, {'2', 556}, {'3', 556}, {'A', 667},
    };
    size_t i;
    for (i = 0u; i < sizeof(helv) / sizeof(helv[0]); i++) {
        CHECK(qw_pdf_standard14_afm_width(QW_PDF_STD14_HELVETICA,
                                          helv[i].code) == helv[i].width);
    }
    CHECK(qw_pdf_standard14_afm_width(QW_PDF_STD14_HELVETICA, ' ') == 278);
    CHECK(qw_pdf_standard14_afm_width(QW_PDF_STD14_HELVETICA, '~') == 584);
    CHECK(qw_pdf_standard14_afm_width(QW_PDF_STD14_HELVETICA, 31) == 0);
    CHECK(qw_pdf_standard14_afm_width(QW_PDF_STD14_HELVETICA, 127) == 0);
    /* Times-Roman (S04: AVATAR To). */
    CHECK(qw_pdf_standard14_afm_width(QW_PDF_STD14_TIMES_ROMAN, 'A') == 722);
    CHECK(qw_pdf_standard14_afm_width(QW_PDF_STD14_TIMES_ROMAN, 'V') == 722);
    CHECK(qw_pdf_standard14_afm_width(QW_PDF_STD14_TIMES_ROMAN, 'T') == 611);
    CHECK(qw_pdf_standard14_afm_width(QW_PDF_STD14_TIMES_ROMAN, 'R') == 667);
    CHECK(qw_pdf_standard14_afm_width(QW_PDF_STD14_TIMES_ROMAN, 'o') == 500);
    CHECK(qw_pdf_standard14_afm_width(QW_PDF_STD14_TIMES_ROMAN, ' ') == 250);
    CHECK(qw_pdf_standard14_afm_width(QW_PDF_STD14_TIMES_ITALIC, 'A') == 611);
    CHECK(qw_pdf_standard14_afm_width(QW_PDF_STD14_TIMES_BOLD, 'A') == 722);
    /* Courier: every ASCII glyph advances 600. */
    {
        unsigned int c;
        int all600 = 1;
        for (c = 32u; c <= 126u; c++) {
            if (qw_pdf_standard14_afm_width(QW_PDF_STD14_COURIER, c) != 600 ||
                qw_pdf_standard14_afm_width(QW_PDF_STD14_COURIER_BOLD, c) != 600 ||
                qw_pdf_standard14_afm_width(QW_PDF_STD14_COURIER_OBLIQUE, c) !=
                    600 ||
                qw_pdf_standard14_afm_width(QW_PDF_STD14_COURIER_BOLD_OBLIQUE,
                                            c) != 600) {
                all600 = 0;
            }
        }
        CHECK(all600);
    }
    CHECK(qw_pdf_standard14_afm_width(QW_PDF_STD14_HELVETICA_BOLD, 'A') == 722);
    CHECK(qw_pdf_standard14_afm_width(QW_PDF_STD14_HELVETICA_BOLD, ' ') == 278);
    /* Symbol / ZapfDingbats AFM widths (codes, not Latin). */
    CHECK(qw_pdf_standard14_afm_width(QW_PDF_STD14_SYMBOL, 0x61) == 631);
    CHECK(qw_pdf_standard14_afm_width(QW_PDF_STD14_SYMBOL, 0x41) == 722);
    CHECK(qw_pdf_standard14_afm_width(QW_PDF_STD14_SYMBOL, 0xA5) == 713);
    CHECK(qw_pdf_standard14_afm_width(QW_PDF_STD14_SYMBOL, 0xAB) == 1042);
    CHECK(qw_pdf_standard14_afm_width(QW_PDF_STD14_SYMBOL, 0x7F) == 0);
    CHECK(qw_pdf_standard14_afm_width(QW_PDF_STD14_ZAPF_DINGBATS, 0x21) == 974);
    CHECK(qw_pdf_standard14_afm_width(QW_PDF_STD14_ZAPF_DINGBATS, 0x33) == 755);
    CHECK(qw_pdf_standard14_afm_width(QW_PDF_STD14_ZAPF_DINGBATS, 0x48) == 816);
    CHECK(qw_pdf_standard14_afm_width(QW_PDF_STD14_ZAPF_DINGBATS, 0x7F) == 0);
}

static void test_symbol_mapping(void) {
    uint32_t u = 0u;
    const char *name;
    /* Symbol: 0x61 is alpha, never ASCII 'a'. */
    CHECK(qw_pdf_standard14_symbol_unicode(QW_PDF_STD14_SYMBOL, 0x61, &u) == 1);
    CHECK(u == 0x03B1u);
    CHECK(strcmp(qw_pdf_standard14_symbol_name(QW_PDF_STD14_SYMBOL, 0x61),
                 "alpha") == 0);
    CHECK(qw_pdf_standard14_symbol_unicode(QW_PDF_STD14_SYMBOL, 0x41, &u) == 1);
    CHECK(u == 0x0391u);
    CHECK(qw_pdf_standard14_symbol_unicode(QW_PDF_STD14_SYMBOL, 0x22, &u) == 1);
    CHECK(u == 0x2200u);
    CHECK(qw_pdf_standard14_symbol_unicode(QW_PDF_STD14_SYMBOL, 0xA5, &u) == 1);
    CHECK(u == 0x221Eu);
    CHECK(qw_pdf_standard14_symbol_unicode(QW_PDF_STD14_SYMBOL, 0xAB, &u) == 1);
    CHECK(u == 0x2194u);
    CHECK(qw_pdf_standard14_symbol_unicode(QW_PDF_STD14_SYMBOL, 0xF2, &u) == 1);
    CHECK(u == 0x222Bu);
    CHECK(qw_pdf_standard14_symbol_unicode(QW_PDF_STD14_SYMBOL, 0x44, &u) == 1);
    CHECK(u == 0x0394u);
    CHECK(qw_pdf_standard14_symbol_unicode(QW_PDF_STD14_SYMBOL, 0x57, &u) == 1);
    CHECK(u == 0x03A9u);
    CHECK(qw_pdf_standard14_symbol_unicode(QW_PDF_STD14_SYMBOL, 0x7F, &u) == 0);
    CHECK(qw_pdf_standard14_symbol_unicode(QW_PDF_STD14_SYMBOL, 0x81, &u) == 0);
    name = qw_pdf_standard14_symbol_name(QW_PDF_STD14_SYMBOL, 0xAE);
    CHECK(name != NULL && strcmp(name, "arrowright") == 0);
    CHECK(qw_pdf_standard14_symbol_name(QW_PDF_STD14_SYMBOL, 0x7F) == NULL);
    CHECK(qw_pdf_standard14_symbol_name(QW_PDF_STD14_HELVETICA, 0x61) == NULL);

    /* ZapfDingbats: 0x22 is scissors a2, not a quote. */
    CHECK(qw_pdf_standard14_symbol_unicode(QW_PDF_STD14_ZAPF_DINGBATS, 0x22, &u) ==
          1);
    CHECK(u == 0x2702u);
    CHECK(strcmp(qw_pdf_standard14_symbol_name(QW_PDF_STD14_ZAPF_DINGBATS, 0x22),
                 "a2") == 0);
    CHECK(qw_pdf_standard14_symbol_unicode(QW_PDF_STD14_ZAPF_DINGBATS, 0x33, &u) ==
          1);
    CHECK(u == 0x2713u);
    CHECK(qw_pdf_standard14_symbol_unicode(QW_PDF_STD14_ZAPF_DINGBATS, 0x48, &u) ==
          1);
    CHECK(u == 0x2605u);
    CHECK(qw_pdf_standard14_symbol_unicode(QW_PDF_STD14_ZAPF_DINGBATS, 0xFE, &u) ==
          1);
    CHECK(u == 0x27BEu);
    CHECK(qw_pdf_standard14_symbol_unicode(QW_PDF_STD14_ZAPF_DINGBATS, 0x7F, &u) ==
          0);
    CHECK(qw_pdf_standard14_symbol_unicode(QW_PDF_STD14_ZAPF_DINGBATS, 0x8E, &u) ==
          0);
    CHECK(qw_pdf_standard14_symbol_unicode(QW_PDF_STD14_ZAPF_DINGBATS, 0x20, &u) ==
          1);
    CHECK(u == 0x20u);
}

static void test_selftype_data(void) {
    QwPdfSelftypeGlyph glyph;
    size_t i;
    QwPdfStd14Font fonts[2] = {QW_PDF_STD14_SYMBOL,
                               QW_PDF_STD14_ZAPF_DINGBATS};
    size_t expected[2] = {55u, 25u};

    CHECK(qw_pdf_selftype_glyph_count(QW_PDF_STD14_SYMBOL) == expected[0]);
    CHECK(qw_pdf_selftype_glyph_count(QW_PDF_STD14_ZAPF_DINGBATS) == expected[1]);
    CHECK(qw_pdf_selftype_glyph_count(QW_PDF_STD14_HELVETICA) == 0u);

    for (i = 0u; i < 2u; i++) {
        size_t g;
        size_t total = qw_pdf_selftype_glyph_count(fonts[i]);
        for (g = 0u; g < total; g++) {
            size_t c;
            size_t points = 0u;
            CHECK(qw_pdf_selftype_glyph_at(fonts[i], g, &glyph) == 1);
            CHECK(glyph.font == fonts[i]);
            CHECK(glyph.advance > 0u);
            CHECK(glyph.advance ==
                  qw_pdf_standard14_afm_width(fonts[i], glyph.code));
            CHECK(glyph.contour_count > 0u);
            CHECK(glyph.point_count > 0u);
            CHECK(glyph.x_max > glyph.x_min);
            CHECK(glyph.y_max > glyph.y_min);
            for (c = 0u; c < glyph.contour_count; c++) {
                CHECK(glyph.contour_counts[c] >= 3u);
                points += glyph.contour_counts[c];
            }
            CHECK(points == glyph.point_count);
            for (c = 0u; c < glyph.point_count; c++) {
                CHECK(glyph.xs[c] >= 0);
                CHECK(glyph.xs[c] <= (int)glyph.advance);
            }
        }
    }

    /* Representative Symbol glyphs: self-authored, not Noto-covered ones. */
    CHECK(qw_pdf_selftype_lookup(QW_PDF_STD14_SYMBOL, 0xA5, &glyph) == 1);
    CHECK(glyph.advance == 713);
    CHECK(qw_pdf_selftype_lookup(QW_PDF_STD14_SYMBOL, 0xAE, &glyph) == 1);
    CHECK(qw_pdf_selftype_lookup(QW_PDF_STD14_SYMBOL, 0x22, &glyph) == 1);
    CHECK(qw_pdf_selftype_lookup(QW_PDF_STD14_SYMBOL, 0xA9, &glyph) == 1);
    CHECK(qw_pdf_selftype_lookup(QW_PDF_STD14_SYMBOL, 0xF2, &glyph) == 1);
    CHECK(qw_pdf_selftype_lookup(QW_PDF_STD14_SYMBOL, 0xE0, &glyph) == 1);
    CHECK(qw_pdf_selftype_lookup(QW_PDF_STD14_SYMBOL, 0x61, &glyph) == 0);
    /* ZapfDingbats base subset. */
    CHECK(qw_pdf_selftype_lookup(QW_PDF_STD14_ZAPF_DINGBATS, 0x22, &glyph) == 1);
    CHECK(glyph.advance == 961);
    CHECK(qw_pdf_selftype_lookup(QW_PDF_STD14_ZAPF_DINGBATS, 0x33, &glyph) == 1);
    CHECK(qw_pdf_selftype_lookup(QW_PDF_STD14_ZAPF_DINGBATS, 0x48, &glyph) == 1);
    CHECK(qw_pdf_selftype_lookup(QW_PDF_STD14_ZAPF_DINGBATS, 0xA8, &glyph) == 1);
    CHECK(qw_pdf_selftype_lookup(QW_PDF_STD14_ZAPF_DINGBATS, 0xD5, &glyph) == 1);
    CHECK(qw_pdf_selftype_lookup(QW_PDF_STD14_ZAPF_DINGBATS, 0x21, &glyph) == 0);
    CHECK(qw_pdf_selftype_has_glyph(QW_PDF_STD14_HELVETICA, 0x41) == 0);
}

static void test_width_precedence(void) {
    QwPdfFontWidthInput input;
    QwPdfFontWidth out;

    /* Explicit PDF /Widths wins over both AFM and replacement face. */
    qw_pdf_font_width_input_init(&input);
    input.standard14 = QW_PDF_STD14_HELVETICA;
    input.has_pdf_width = 1;
    input.pdf_width = 700.0;
    input.code = 'Q';
    input.replacement_known = 1;
    input.replacement_advance = 900.0;
    CHECK(qw_pdf_font_width_resolve(&input, &out) == 1);
    CHECK_NEAR(out.original_advance, 700.0, 1e-9);
    CHECK_NEAR(out.replacement_advance, 900.0, 1e-9);
    CHECK(out.source == QW_PDF_WIDTH_SOURCE_PDF);
    CHECK(out.width_is_estimate == 0);

    /* Zero PDF width is a real zero advance, not "missing". */
    input.pdf_width = 0.0;
    CHECK(qw_pdf_font_width_resolve(&input, &out) == 1);
    CHECK_NEAR(out.original_advance, 0.0, 1e-9);
    CHECK(out.source == QW_PDF_WIDTH_SOURCE_PDF);

    /* No /Widths: standard-14 AFM wins; replacement metric is informational. */
    qw_pdf_font_width_input_init(&input);
    input.standard14 = QW_PDF_STD14_HELVETICA;
    input.code = 'Q';
    input.replacement_known = 1;
    input.replacement_advance = 900.0;
    CHECK(qw_pdf_font_width_resolve(&input, &out) == 1);
    CHECK_NEAR(out.original_advance, 778.0, 1e-9);
    CHECK_NEAR(out.replacement_advance, 900.0, 1e-9);
    CHECK(out.source == QW_PDF_WIDTH_SOURCE_STANDARD14_AFM);
    CHECK(out.width_is_estimate == 0);

    /* Embedded standard-14-named font: AFM must not be applied. */
    qw_pdf_font_width_input_init(&input);
    input.standard14 = QW_PDF_STD14_HELVETICA;
    input.code = 'Q';
    input.embedded = 1;
    input.replacement_known = 1;
    input.replacement_advance = 812.0;
    CHECK(qw_pdf_font_width_resolve(&input, &out) == 1);
    CHECK_NEAR(out.original_advance, 812.0, 1e-9);
    CHECK(out.source == QW_PDF_WIDTH_SOURCE_REPLACEMENT);
    CHECK(out.width_is_estimate == 1);

    /* Symbol AFM width (code-keyed) and undefined code fallback. */
    qw_pdf_font_width_input_init(&input);
    input.standard14 = QW_PDF_STD14_SYMBOL;
    input.code = 0xA5;
    input.replacement_known = 1;
    input.replacement_advance = 700.0;
    CHECK(qw_pdf_font_width_resolve(&input, &out) == 1);
    CHECK_NEAR(out.original_advance, 713.0, 1e-9);
    CHECK(out.source == QW_PDF_WIDTH_SOURCE_STANDARD14_AFM);
    input.code = 0x7F;
    input.replacement_known = 0;
    CHECK(qw_pdf_font_width_resolve(&input, &out) == 1);
    CHECK_NEAR(out.original_advance, 500.0, 1e-9);
    CHECK(out.source == QW_PDF_WIDTH_SOURCE_DEFAULT);
    CHECK(out.width_is_estimate == 1);

    /* Replacement face metric used only as a flagged estimate. */
    qw_pdf_font_width_input_init(&input);
    input.standard14 = QW_PDF_STD14_NONE;
    input.code = 'x';
    input.replacement_known = 1;
    input.replacement_advance = 543.0;
    CHECK(qw_pdf_font_width_resolve(&input, &out) == 1);
    CHECK_NEAR(out.original_advance, 543.0, 1e-9);
    CHECK(out.source == QW_PDF_WIDTH_SOURCE_REPLACEMENT);
    CHECK(out.width_is_estimate == 1);

    /* Nothing known: explicit 500 default, flagged as an estimate. */
    qw_pdf_font_width_input_init(&input);
    CHECK(qw_pdf_font_width_resolve(&input, &out) == 1);
    CHECK_NEAR(out.original_advance, 500.0, 1e-9);
    CHECK(out.source == QW_PDF_WIDTH_SOURCE_DEFAULT);
    CHECK(out.width_is_estimate == 1);
    CHECK(qw_pdf_font_width_resolve(NULL, &out) == 0);
    CHECK(qw_pdf_font_width_resolve(&input, NULL) == 0);
}

int main(void) {
    test_identify_and_metadata();
    test_afm_widths();
    test_symbol_mapping();
    test_selftype_data();
    test_width_precedence();
    printf("pdf_font_select_test: %u checks, %u failures\n", g_checks,
           g_failures);
    return g_failures == 0u ? 0 : 1;
}
