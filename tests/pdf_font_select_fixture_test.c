/*
 * T06 font-selection tests over real PDF fixtures.
 *
 * Exercises T04 mapping + T05 provider + T06 selection end to end:
 * S01 Helvetica 16pt geometry/outlines, standard-14 styles, host/user style
 * matching, same-name conflict order, CJK/kana coverage and gap fallback,
 * embedded/subset/Type3/opaque paths, Symbol/ZapfDingbats non-Latin handling
 * and self-authored glyphs, Form-scope same-name resources and rotated
 * watermark text.  Rendering itself belongs to T07/T11; this test asserts the
 * selection result, original advance and glyph outline availability.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pdf_font_facebuf.h"
#include "pdf_font_mapping.h"
#include "pdf_font_select.h"
#include "pdf_font_selftype.h"
#include "pdf_font_source.h"
#include "pdf_font_standard14.h"
#include "pdf_font_widths.h"
#include "quirewise/pdf/internal/pdf_internal.h"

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

#define MAX_CODES 256u

typedef struct Fixture {
    unsigned char *bytes;
    size_t size;
    QwSource source;
    QwArena *arena;
    QwPdfDocument *document;
} Fixture;

typedef struct Session {
    QwPdfFontMapping *mapping;
    QwPdfFontSelection *selection;
    QwPdfDecodedString decoded;
    QwPdfFontSelectionResult results[MAX_CODES];
    size_t count;
} Session;

static unsigned char *read_file(const char *path, size_t *out_size) {
    FILE *file = fopen(path, "rb");
    long size;
    unsigned char *data;
    if (file == NULL) {
        fprintf(stderr, "cannot open fixture %s\n", path);
        return NULL;
    }
    if (fseek(file, 0, SEEK_END) != 0 || (size = ftell(file)) < 0 ||
        fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return NULL;
    }
    data = (unsigned char *)malloc((size_t)size + 1u);
    if (data == NULL) {
        fclose(file);
        return NULL;
    }
    if (fread(data, 1u, (size_t)size, file) != (size_t)size) {
        free(data);
        fclose(file);
        return NULL;
    }
    fclose(file);
    *out_size = (size_t)size;
    return data;
}

static int fixture_open(Fixture *fx, const char *path) {
    QwLimits limits;
    memset(fx, 0, sizeof(*fx));
    fx->bytes = read_file(path, &fx->size);
    if (fx->bytes == NULL) {
        return 0;
    }
    if (qw_source_memory(fx->bytes, fx->size, &fx->source) != QW_STATUS_OK) {
        free(fx->bytes);
        fx->bytes = NULL;
        return 0;
    }
    fx->arena = qw_arena_create(131072u);
    if (fx->arena == NULL) {
        qw_source_close(&fx->source);
        free(fx->bytes);
        fx->bytes = NULL;
        return 0;
    }
    qw_limits_init(&limits);
    if (qw_pdf_open(&fx->source, &limits, 0, NULL, fx->arena, &fx->document,
                    NULL) != QW_STATUS_OK ||
        fx->document == NULL) {
        qw_arena_destroy(fx->arena);
        qw_source_close(&fx->source);
        free(fx->bytes);
        memset(fx, 0, sizeof(*fx));
        return 0;
    }
    return 1;
}

static void fixture_close(Fixture *fx) {
    if (fx->document != NULL) {
        qw_pdf_close(fx->document);
    }
    if (fx->arena != NULL) {
        qw_arena_destroy(fx->arena);
    }
    if (fx->bytes != NULL) {
        qw_source_close(&fx->source);
        free(fx->bytes);
    }
    memset(fx, 0, sizeof(*fx));
}

static int find_token(const uint8_t *data, size_t size, const char *needle,
                      size_t *out_offset) {
    size_t length = strlen(needle);
    size_t i;
    if (length == 0u || length > size) {
        return 0;
    }
    for (i = 0u; i + length <= size; i++) {
        if (memcmp(data + i, needle, length) == 0) {
            *out_offset = i;
            return 1;
        }
    }
    return 0;
}

static QwPdfFontSourceProvider *provider_make(
    const char *const *user_dirs, size_t user_dir_count, int deterministic) {
    QwPdfFontSourcePolicy policy;
    QwError error;
    QwPdfFontSourceProvider *provider = NULL;
    size_t i;
    qw_pdf_font_source_policy_init(&policy);
    if (deterministic) {
        policy.flags = QW_PDF_FONT_POLICY_DETERMINISTIC;
    }
    qw_error_clear(&error);
    if (qw_pdf_font_source_create(&policy, &provider, &error) != QW_STATUS_OK) {
        return NULL;
    }
    for (i = 0u; i < user_dir_count; i++) {
        if (qw_pdf_font_source_add_user_dir(provider, user_dirs[i], &error) !=
            QW_STATUS_OK) {
            qw_pdf_font_source_destroy(&provider);
            return NULL;
        }
    }
    return provider;
}

static int report_has_warning(const QwReport *report, const char *code) {
    size_t i;
    size_t count = qw_report_warning_count(report);
    for (i = 0u; i < count; i++) {
        const QwWarning *warning = qw_report_warning(report, i);
        if (warning != NULL && warning->code != NULL &&
            strcmp(warning->code, code) == 0) {
            return 1;
        }
    }
    return 0;
}

static int selection_has_diag(const QwPdfFontSelection *selection,
                              const char *code) {
    size_t i;
    size_t count = qw_pdf_font_selection_diagnostic_count(selection);
    for (i = 0u; i < count; i++) {
        const QwPdfFontSelDiag *diag =
            qw_pdf_font_selection_diagnostic(selection, i);
        if (diag != NULL && diag->code != NULL && strcmp(diag->code, code) == 0) {
            return 1;
        }
    }
    return 0;
}

static int session_open(Fixture *fx, QwPdfFontSourceProvider *provider,
                        QwPdfObj *resources, QwPdfObj *font,
                        const uint8_t *content, size_t content_size,
                        const char *token_text, QwReport *report,
                        Session *session) {
    QwPdfFontSelectionOptions options;
    QwPdfMappingOptions mapping_options;
    QwError error;
    size_t offset = 0u;
    size_t count;
    size_t i;

    memset(session, 0, sizeof(*session));
    if (font == NULL || content == NULL ||
        !find_token(content, content_size, token_text, &offset)) {
        fprintf(stderr, "token %s not found\n", token_text);
        return 0;
    }
    memset(&mapping_options, 0, sizeof(mapping_options));
    mapping_options.struct_size = sizeof(mapping_options);
    qw_error_clear(&error);
    if (qw_pdf_font_mapping_create(fx->document, resources, font, fx->arena,
                                   &mapping_options, report,
                                   &session->mapping, &error) != QW_STATUS_OK) {
        fprintf(stderr, "mapping create failed: %s\n", error.code);
        return 0;
    }
    if (qw_pdf_font_mapping_decode_token(session->mapping, content + offset,
                                         strlen(token_text), (uint64_t)offset,
                                         fx->arena, &session->decoded,
                                         &error) != QW_STATUS_OK) {
        fprintf(stderr, "decode token failed: %s\n", error.code);
        return 0;
    }
    qw_pdf_font_selection_options_init(&options);
    qw_error_clear(&error);
    if (qw_pdf_font_selection_create(fx->document, resources, font,
                                     session->mapping, provider, &options,
                                     report, &session->selection,
                                     &error) != QW_STATUS_OK) {
        fprintf(stderr, "selection create failed: %s\n", error.code);
        return 0;
    }
    count = session->decoded.count;
    if (count > MAX_CODES) {
        return 0;
    }
    session->count = count;
    for (i = 0u; i < count; i++) {
        qw_error_clear(&error);
        if (qw_pdf_font_selection_select_code(session->selection,
                                              &session->decoded.codes[i],
                                              &session->results[i],
                                              &error) != QW_STATUS_OK) {
            fprintf(stderr, "select code %zu failed: %s\n", i, error.code);
            return 0;
        }
    }
    return 1;
}

static void session_close(Session *session) {
    qw_pdf_font_selection_destroy(&session->selection);
    memset(session, 0, sizeof(*session));
}

static QwPdfObj *page_font(Fixture *fx, const char *resource) {
    const QwPdfPage *page = qw_pdf_page(fx->document, 0u);
    QwPdfObj *fonts;
    if (page == NULL) {
        return NULL;
    }
    fonts = qw_pdf_dict_get(fx->document, page->resources, "Font");
    return fonts != NULL ? qw_pdf_dict_get(fx->document, fonts, resource)
                         : NULL;
}

static void check_ttf_outline(const QwPdfFontSelectionResult *result,
                              int expect_success) {
    QwPdfGlyphOutline outline;
    QwError error;
    int ok;
    qw_error_clear(&error);
    ok = qw_pdf_font_selection_ttf_outline(result, &outline, &error);
    CHECK(ok == expect_success);
    if (ok) {
        size_t p;
        int16_t x_min = outline.x[0];
        int16_t x_max = outline.x[0];
        int16_t y_min = outline.y[0];
        int16_t y_max = outline.y[0];
        for (p = 1u; p < outline.count; p++) {
            if (outline.x[p] < x_min) x_min = outline.x[p];
            if (outline.x[p] > x_max) x_max = outline.x[p];
            if (outline.y[p] < y_min) y_min = outline.y[p];
            if (outline.y[p] > y_max) y_max = outline.y[p];
        }
        CHECK(outline.count > 0u);
        CHECK(outline.contour_count > 0u);
        CHECK(x_max > x_min);
        CHECK(y_max > y_min);
        qw_pdf_glyph_outline_free(&outline);
    } else {
        CHECK(strstr(error.code, "outline") != NULL);
    }
}

static void check_self_outline(const QwPdfFontSelectionResult *result,
                               int expect_success) {
    QwPdfSelftypeGlyph glyph;
    int ok = qw_pdf_font_selection_self_outline(result, &glyph);
    CHECK(ok == expect_success);
    if (ok) {
        CHECK(glyph.point_count > 0u);
        CHECK(glyph.contour_count > 0u);
        CHECK(glyph.x_max > glyph.x_min);
        CHECK(glyph.y_max > glyph.y_min);
        CHECK(glyph.advance ==
              qw_pdf_standard14_afm_width(glyph.font, glyph.code));
    }
}

static void test_s01_helvetica(void) {
    static const uint32_t expected_unicode[17] = {
        'Q', 'u', 'i', 'r', 'e', 'w', 'i', 's', 'e', ' ',
        'P', 'D', 'F', ' ', '1', '2', '3'};
    static const double expected_advance[17] = {
        778, 556, 222, 333, 556, 722, 222, 500, 556, 278,
        667, 722, 611, 278, 556, 556, 556};
    /* T01 expected origins for S01 at 16pt from (12, 28). */
    static const double expected_origin_x[17] = {
        12.0, 24.448, 33.344, 36.896, 42.224, 51.12, 62.672, 66.224,
        74.224, 83.12, 87.568, 98.24, 109.792, 119.568, 124.016,
        132.912, 141.808};
    Fixture fx;
    QwPdfFontSourceProvider *provider;
    QwPdfObj *font;
    QwReport *report;
    Session session;
    size_t i;
    double pen = 12.0;
    int outlined = 0;
    int replacement_differs = 0;

    provider = provider_make(NULL, 0u, 1);
    CHECK(provider != NULL);
    if (provider == NULL) {
        return;
    }
    report = qw_report_create();
    CHECK(report != NULL);
    CHECK(fixture_open(&fx, QW_PDF_T06_FIXTURE_DIR "/std14-helvetica-16.pdf"));
    font = page_font(&fx, "F1");
    CHECK(font != NULL);
    if (font != NULL &&
        session_open(&fx, provider, qw_pdf_page(fx.document, 0u)->resources,
                     font, qw_pdf_page(fx.document, 0u)->content.data,
                     qw_pdf_page(fx.document, 0u)->content.size,
                     "(Quirewise PDF 123)", report, &session)) {
        QwPdfFontSelectionInfo info;
        qw_pdf_font_selection_info(session.selection, &info);
        CHECK(info.standard14 == QW_PDF_STD14_HELVETICA);
        CHECK(info.symbol_font == 0);
        CHECK(info.host_faces_indexed == 0);
        CHECK(session.decoded.count == 17u);
        CHECK(session.count == 17u);
        for (i = 0u; i < session.count && i < 17u; i++) {
            const QwPdfFontSelectionResult *r = &session.results[i];
            const QwPdfMappedCode *c = &session.decoded.codes[i];
            int is_space = expected_unicode[i] == ' ';
            CHECK(c->unicode_count == 1u);
            if (c->unicode_count == 1u) {
                CHECK(c->unicode[0] == expected_unicode[i]);
            }
            CHECK(c->gid == QW_PDF_LAYOUT_NO_GID);
            CHECK_NEAR(r->width.original_advance, expected_advance[i], 1e-9);
            CHECK(r->width.source == QW_PDF_WIDTH_SOURCE_STANDARD14_AFM);
            CHECK(r->width.width_is_estimate == 0);
            CHECK(r->standard14 == QW_PDF_STD14_HELVETICA);
            if (is_space) {
                CHECK(r->status == QW_PDF_FONT_SEL_WHITESPACE_MAPPED);
                CHECK(r->is_whitespace == 1);
                CHECK(r->gid == 0u);
            } else {
                uint32_t mapped_gid = 0u;
                CHECK(r->status == QW_PDF_FONT_SEL_MAPPED_BUILTIN);
                CHECK(r->origin == QW_PDF_LAYOUT_FONT_SOURCE_BUILTIN);
                CHECK(r->substituted == 1);
                CHECK(r->gid != 0u);
                CHECK(r->face != NULL);
                if (r->face != NULL) {
                    CHECK(strcmp(r->face->family, "Noto Sans") == 0);
                    CHECK(qw_pdf_font_facebuf_cmap_gid(
                              r->face, expected_unicode[i],
                              &mapped_gid) == 1u);
                    CHECK(mapped_gid == r->gid);
                }
                check_ttf_outline(r, 1);
                outlined++;
                if (fabs(r->width.replacement_advance -
                         r->width.original_advance) > 1e-6) {
                    replacement_differs = 1;
                }
            }
            CHECK_NEAR(pen, expected_origin_x[i], 0.001);
            pen += r->width.original_advance * 16.0 / 1000.0;
        }
        CHECK_NEAR(pen, 150.704, 0.001);
        CHECK(outlined == 15);
        /* The replacement face's own metrics did not rewrite PDF advance. */
        CHECK(replacement_differs == 1);
        CHECK(report_has_warning(report, "pdf/select/substituted"));
        CHECK(!report_has_warning(report, "pdf/select/style_substituted"));
        CHECK(!report_has_warning(report, "pdf/select/missing_no_glyph"));
        CHECK(selection_has_diag(session.selection, "pdf/select/identified"));
        session_close(&session);
    }
    fixture_close(&fx);
    qw_report_destroy(report);
    qw_pdf_font_source_destroy(&provider);
}

static void test_styles_and_host_matching(void) {
    const char *variants[4][2] = {
        {"/std14-helvetica-bold-12.pdf", "(Bold Helvetica)"},
        {"/std14-times-12.pdf", "(AVATAR To)"},
        {"/std14-times-italic-12.pdf", "(Italic Times)"},
        {"/std14-courier-9.pdf", "(iiii WWWW)"}};
    static const QwPdfStd14Font ids[4] = {
        QW_PDF_STD14_HELVETICA_BOLD, QW_PDF_STD14_TIMES_ROMAN,
        QW_PDF_STD14_TIMES_ITALIC, QW_PDF_STD14_COURIER};
    const char *arial_dirs[1] = {QW_PDF_T06_FIXTURE_DIR "/fonts/arial"};
    const char *times_dirs[1] = {QW_PDF_T06_FIXTURE_DIR "/fonts/times"};
    const char *courier_dirs[1] = {QW_PDF_T06_FIXTURE_DIR "/fonts/courier"};
    QwPdfFontSourceProvider *det;
    QwPdfFontSourceProvider *user;
    size_t v;

    det = provider_make(NULL, 0u, 1);
    CHECK(det != NULL);
    if (det != NULL) {
        for (v = 0u; v < 4u; v++) {
            char path[512];
            Fixture fx;
            Session session;
            QwPdfObj *font;
            QwPdfFontSourceProvider *p = det;
            const QwPdfPage *page;
            snprintf(path, sizeof(path), "%s%s", QW_PDF_T06_FIXTURE_DIR,
                     variants[v][0]);
            CHECK(fixture_open(&fx, path));
            page = qw_pdf_page(fx.document, 0u);
            font = page_font(&fx, "F1");
            if (font != NULL &&
                session_open(&fx, p, page->resources, font, page->content.data,
                             page->content.size, variants[v][1], NULL,
                             &session)) {
                QwPdfFontSelectionResult *r = &session.results[0];
                CHECK(qw_pdf_font_selection_standard14(session.selection) ==
                      ids[v]);
                CHECK(r->status == QW_PDF_FONT_SEL_MAPPED_BUILTIN);
                CHECK(r->origin == QW_PDF_LAYOUT_FONT_SOURCE_BUILTIN);
                CHECK((r->flags & QW_PDF_FONT_SEL_FLAG_STYLE_SUBSTITUTED) != 0u);
                CHECK(r->style_substituted == 1);
                CHECK((r->flags & QW_PDF_FONT_SEL_FLAG_SUBSTITUTED) != 0u);
                CHECK(r->face != NULL && r->face->family != NULL &&
                      strcmp(r->face->family, "Noto Sans") == 0);
                CHECK(r->gid != 0u);
                check_ttf_outline(r, 1);
                CHECK(selection_has_diag(session.selection,
                                         "pdf/select/style_substituted"));
                if (v == 1u) {
                    CHECK_NEAR(r->width.original_advance, 722.0, 1e-9);
                }
                if (v == 3u) {
                    CHECK_NEAR(r->width.original_advance, 600.0, 1e-9);
                }
                if (v == 2u) {
                    CHECK_NEAR(r->width.original_advance, 333.0, 1e-9);
                }
                session_close(&session);
            }
            fixture_close(&fx);
        }
    }
    qw_pdf_font_source_destroy(&det);

    /* User directory style matching for standard-14 text fonts. */
    user = provider_make(arial_dirs, 1u, 0);
    CHECK(user != NULL);
    if (user != NULL) {
        Fixture fx;
        Session session;
        const QwPdfPage *page;
        QwPdfObj *font;
        CHECK(fixture_open(&fx, QW_PDF_T06_FIXTURE_DIR
                               "/std14-helvetica-16.pdf"));
        page = qw_pdf_page(fx.document, 0u);
        font = page_font(&fx, "F1");
        if (font != NULL &&
            session_open(&fx, user, page->resources, font, page->content.data,
                         page->content.size, "(Quirewise PDF 123)", NULL,
                         &session)) {
            QwPdfFontSelectionResult *r = &session.results[0];
            CHECK(r->status == QW_PDF_FONT_SEL_MAPPED_USER);
            CHECK(r->origin == QW_PDF_LAYOUT_FONT_SOURCE_USER_DIRECTORY);
            CHECK(r->face != NULL && strcmp(r->face->family, "Arial") == 0);
            CHECK(r->style_substituted == 0);
            CHECK(r->gid == 1u);
            CHECK_NEAR(r->width.original_advance, 778.0, 1e-9);
            CHECK(r->width.source == QW_PDF_WIDTH_SOURCE_STANDARD14_AFM);
            CHECK_NEAR(r->width.replacement_advance, 600.0, 1e-9);
            CHECK(selection_has_diag(session.selection, "pdf/select/mapped_user"));
            session_close(&session);
        }
        fixture_close(&fx);

        CHECK(fixture_open(&fx, QW_PDF_T06_FIXTURE_DIR
                               "/std14-helvetica-bold-12.pdf"));
        page = qw_pdf_page(fx.document, 0u);
        font = page_font(&fx, "F1");
        if (font != NULL &&
            session_open(&fx, user, page->resources, font, page->content.data,
                         page->content.size, "(Bold Helvetica)", NULL,
                         &session)) {
            QwPdfFontSelectionResult *r = &session.results[0];
            CHECK(r->status == QW_PDF_FONT_SEL_MAPPED_USER);
            CHECK(r->face != NULL && strcmp(r->face->family, "Arial") == 0);
            CHECK(r->face != NULL && r->face->weight == 700);
            CHECK(r->style_substituted == 0);
            CHECK(r->gid == 1u);
            session_close(&session);
        }
        fixture_close(&fx);

        /* No Times face in the Arial directory: fall back to built-in, not
         * to an unrelated host font. */
        CHECK(fixture_open(&fx, QW_PDF_T06_FIXTURE_DIR
                               "/std14-times-12.pdf"));
        page = qw_pdf_page(fx.document, 0u);
        font = page_font(&fx, "F1");
        if (font != NULL &&
            session_open(&fx, user, page->resources, font, page->content.data,
                         page->content.size, "(AVATAR To)", NULL, &session)) {
            QwPdfFontSelectionResult *r = &session.results[0];
            CHECK(r->status == QW_PDF_FONT_SEL_MAPPED_BUILTIN);
            CHECK(r->origin == QW_PDF_LAYOUT_FONT_SOURCE_BUILTIN);
            CHECK(r->face != NULL && strcmp(r->face->family, "Noto Sans") == 0);
            CHECK(r->style_substituted == 1);
            session_close(&session);
        }
        fixture_close(&fx);
    }
    qw_pdf_font_source_destroy(&user);

    user = provider_make(times_dirs, 1u, 0);
    CHECK(user != NULL);
    if (user != NULL) {
        Fixture fx;
        Session session;
        const QwPdfPage *page;
        QwPdfObj *font;
        CHECK(fixture_open(&fx, QW_PDF_T06_FIXTURE_DIR
                               "/std14-times-12.pdf"));
        page = qw_pdf_page(fx.document, 0u);
        font = page_font(&fx, "F1");
        if (font != NULL &&
            session_open(&fx, user, page->resources, font, page->content.data,
                         page->content.size, "(AVATAR To)", NULL, &session)) {
            QwPdfFontSelectionResult *r = &session.results[0];
            CHECK(r->status == QW_PDF_FONT_SEL_MAPPED_USER);
            CHECK(r->face != NULL &&
                  strcmp(r->face->family, "Times New Roman") == 0);
            CHECK(r->style_substituted == 0);
            session_close(&session);
        }
        fixture_close(&fx);
    }
    qw_pdf_font_source_destroy(&user);

    user = provider_make(courier_dirs, 1u, 0);
    CHECK(user != NULL);
    if (user != NULL) {
        Fixture fx;
        Session session;
        const QwPdfPage *page;
        QwPdfObj *font;
        CHECK(fixture_open(&fx, QW_PDF_T06_FIXTURE_DIR
                               "/std14-courier-9.pdf"));
        page = qw_pdf_page(fx.document, 0u);
        font = page_font(&fx, "F1");
        if (font != NULL &&
            session_open(&fx, user, page->resources, font, page->content.data,
                         page->content.size, "(iiii WWWW)", NULL, &session)) {
            QwPdfFontSelectionResult *r = &session.results[0];
            CHECK(r->status == QW_PDF_FONT_SEL_MAPPED_USER);
            CHECK(r->face != NULL &&
                  strcmp(r->face->family, "Courier New") == 0);
            CHECK(r->face != NULL && r->face->monospace == 1);
            CHECK(r->style_substituted == 0);
            session_close(&session);
        }
        fixture_close(&fx);
    }
    qw_pdf_font_source_destroy(&user);
}

static void test_same_name_conflict_order(void) {
    const char *dirs_a[2] = {QW_PDF_T06_FIXTURE_DIR "/fonts/conflict_a",
                             QW_PDF_T06_FIXTURE_DIR "/fonts/conflict_b"};
    const char *dirs_b[2] = {QW_PDF_T06_FIXTURE_DIR "/fonts/conflict_b",
                             QW_PDF_T06_FIXTURE_DIR "/fonts/conflict_a"};
    const char **orders[2] = {dirs_a, dirs_b};
    const char *expect_path[2] = {"conflict_a", "conflict_b"};
    size_t order;

    for (order = 0u; order < 2u; order++) {
        QwPdfFontSourceProvider *provider = provider_make(orders[order], 2u, 0);
        Fixture fx;
        Session session;
        const QwPdfPage *page;
        QwPdfObj *font;
        CHECK(provider != NULL);
        if (provider == NULL) {
            continue;
        }
        CHECK(fixture_open(&fx, QW_PDF_T06_FIXTURE_DIR
                               "/std14-helvetica-16.pdf"));
        page = qw_pdf_page(fx.document, 0u);
        font = page_font(&fx, "F1");
        if (font != NULL &&
            session_open(&fx, provider, page->resources, font,
                         page->content.data, page->content.size,
                         "(Quirewise PDF 123)", NULL, &session)) {
            QwPdfFontSelectionResult *r = &session.results[0];
            CHECK(r->status == QW_PDF_FONT_SEL_MAPPED_USER);
            CHECK(r->face != NULL && r->face->family != NULL);
            if (r->face != NULL && r->face->family != NULL) {
                CHECK(strcmp(r->face->family, "Helvetica") == 0);
            }
            CHECK(r->face != NULL && r->face->path != NULL);
            if (r->face != NULL && r->face->path != NULL) {
                CHECK(strstr(r->face->path, expect_path[order]) != NULL);
            }
            CHECK(r->style_substituted == 0);
            CHECK(selection_has_diag(session.selection, "pdf/select/conflict"));
            session_close(&session);
        }
        fixture_close(&fx);
        qw_pdf_font_source_destroy(&provider);
    }
}

static void test_cjk_offline_and_fallback(void) {
    static const uint32_t simplified[22] = {
        0x4E2D, 0x6587, 0x6D4B, 0x8BD5, 0xFF1A, 0x5408, 0x540C, 0x3001,
        0x6761, 0x6B3E, 0x3001, 0x7B7E, 0x540D, 0x3002, 0x3072, 0x3089,
        0x304C, 0x306A, 0x30AB, 0x30BF, 0x30AB, 0x30CA};
    static const uint32_t gaps[9] = {
        0x4E2D, 0x7E41, 0x9AD4, 0x6E2C, 0x8A66, 0xD55C, 0xAE00, 0x3400,
        0x20000};
    static const char *gap_token = "<000100020003000400050006000700080009>";
    static const char *simp_token =
        "<000100020003000400050006000700080009000A000B000C000D000E000F"
        "0010001100120013001400150016>";
    const char *cjk_dirs[1] = {QW_PDF_T06_FIXTURE_DIR "/fonts/cjk"};
    QwPdfFontSourceProvider *provider;
    Fixture fx;
    Session session;
    const QwPdfPage *page;
    QwPdfObj *font;
    size_t i;

    /* Deterministic: built-in Noto Sans SC covers simplified Chinese, kana,
     * CJK punctuation; it cannot fake Traditional/Hangul/rare Han. */
    provider = provider_make(NULL, 0u, 1);
    CHECK(provider != NULL);
    if (provider != NULL) {
        CHECK(fixture_open(&fx, QW_PDF_T06_FIXTURE_DIR
                               "/cjk-simplified.pdf"));
        page = qw_pdf_page(fx.document, 0u);
        font = page_font(&fx, "F1");
        if (font != NULL &&
            session_open(&fx, provider, page->resources, font,
                         page->content.data, page->content.size, simp_token,
                         NULL, &session)) {
            CHECK(session.count == 22u);
            for (i = 0u; i < session.count && i < 22u; i++) {
                const QwPdfFontSelectionResult *r = &session.results[i];
                CHECK(r->status == QW_PDF_FONT_SEL_MAPPED_BUILTIN);
                CHECK(r->origin == QW_PDF_LAYOUT_FONT_SOURCE_BUILTIN);
                CHECK(r->unicode == simplified[i]);
                CHECK(r->gid != 0u);
                CHECK(r->face != NULL && r->face->family != NULL);
                if (r->face != NULL && r->face->family != NULL) {
                    CHECK(strstr(r->face->family, "Noto Sans SC") != NULL);
                }
                check_ttf_outline(r, 1);
                CHECK(r->width.source == QW_PDF_WIDTH_SOURCE_REPLACEMENT);
                CHECK(r->width.width_is_estimate == 1);
                if (r->script != QW_PDF_FONT_SCRIPT_HAN &&
                    r->script != QW_PDF_FONT_SCRIPT_KANA &&
                    r->script != QW_PDF_FONT_SCRIPT_CJK_PUNCT) {
                    fprintf(stderr, "unexpected script for U+%04X\n",
                            (unsigned)simplified[i]);
                }
                CHECK(r->script == QW_PDF_FONT_SCRIPT_HAN ||
                      r->script == QW_PDF_FONT_SCRIPT_KANA ||
                      r->script == QW_PDF_FONT_SCRIPT_CJK_PUNCT);
            }
            session_close(&session);
        }
        fixture_close(&fx);

        CHECK(fixture_open(&fx, QW_PDF_T06_FIXTURE_DIR "/cjk-gaps.pdf"));
        page = qw_pdf_page(fx.document, 0u);
        font = page_font(&fx, "F1");
        if (font != NULL &&
            session_open(&fx, provider, page->resources, font,
                         page->content.data, page->content.size, gap_token,
                         NULL, &session)) {
            CHECK(session.count == 9u);
            for (i = 0u; i < session.count && i < 9u; i++) {
                const QwPdfFontSelectionResult *r = &session.results[i];
                CHECK(r->unicode == gaps[i]);
                if (i <= 1u) {
                    /* U+4E2D and U+7E41 are in the GB2312-level built-in
                     * subset; U+9AD4/U+6E2C/U+8A66 are not. */
                    CHECK(r->status == QW_PDF_FONT_SEL_MAPPED_BUILTIN);
                    check_ttf_outline(r, 1);
                } else {
                    CHECK(r->status == QW_PDF_FONT_SEL_MISSING_NO_GLYPH);
                    CHECK((r->flags & QW_PDF_FONT_SEL_FLAG_NO_FALLBACK_FACE) !=
                          0u);
                    CHECK(r->gid == 0u);
                    CHECK(r->face == NULL);
                    CHECK(r->diagnostic != NULL &&
                          strcmp(r->diagnostic,
                                 "pdf/select/missing_no_glyph") == 0);
                }
            }
            CHECK(selection_has_diag(session.selection,
                                     "pdf/select/missing_no_glyph"));
            CHECK(selection_has_diag(session.selection,
                                     "pdf/select/fallback_unavailable"));
            session_close(&session);
        }
        fixture_close(&fx);
    }
    qw_pdf_font_source_destroy(&provider);

    /* User directory supplies Traditional Chinese, Hangul and rare Han. */
    provider = provider_make(cjk_dirs, 1u, 0);
    CHECK(provider != NULL);
    if (provider != NULL) {
        CHECK(fixture_open(&fx, QW_PDF_T06_FIXTURE_DIR "/cjk-gaps.pdf"));
        page = qw_pdf_page(fx.document, 0u);
        font = page_font(&fx, "F1");
        if (font != NULL &&
            session_open(&fx, provider, page->resources, font,
                         page->content.data, page->content.size, gap_token,
                         NULL, &session)) {
            const char *expect_family[9] = {
                "Noto Sans SC", "Noto Sans SC", "Qw Han Trad", "Qw Han Trad",
                "Qw Han Trad", "Qw Hangul", "Qw Hangul", "Qw Rare", "Qw Rare"};
            CHECK(session.count == 9u);
            for (i = 0u; i < session.count && i < 9u; i++) {
                const QwPdfFontSelectionResult *r = &session.results[i];
                CHECK(r->unicode == gaps[i]);
                CHECK(r->gid != 0u);
                CHECK(r->face != NULL && r->face->family != NULL);
                if (r->face != NULL && r->face->family != NULL) {
                    if (i <= 1u) {
                        CHECK(strstr(r->face->family, "Noto Sans SC") != NULL);
                    } else {
                        CHECK(strcmp(r->face->family, expect_family[i]) == 0);
                    }
                }
                if (i <= 1u) {
                    CHECK(r->status == QW_PDF_FONT_SEL_MAPPED_BUILTIN);
                    CHECK(r->origin == QW_PDF_LAYOUT_FONT_SOURCE_BUILTIN);
                } else {
                    CHECK(r->status == QW_PDF_FONT_SEL_MAPPED_USER);
                    CHECK(r->origin == QW_PDF_LAYOUT_FONT_SOURCE_USER_DIRECTORY);
                    CHECK((r->flags & QW_PDF_FONT_SEL_FLAG_COVERAGE_FALLBACK) !=
                          0u);
                    CHECK((r->flags & QW_PDF_FONT_SEL_FLAG_FALLBACK) != 0u);
                    CHECK((r->flags & QW_PDF_FONT_SEL_FLAG_SUBSTITUTED) != 0u);
                    CHECK(r->diagnostic != NULL &&
                          strcmp(r->diagnostic, "pdf/select/fallback_face") ==
                              0);
                }
                if (i == 5u || i == 6u) {
                    CHECK(r->script == QW_PDF_FONT_SCRIPT_HANGUL);
                } else {
                    CHECK(r->script == QW_PDF_FONT_SCRIPT_HAN);
                }
            }
            session_close(&session);
        }
        fixture_close(&fx);
    }
    qw_pdf_font_source_destroy(&provider);
}

static void test_embedded_type3_and_subset(void) {
    QwPdfFontSourceProvider *provider;
    Fixture fx;
    Session session;
    const QwPdfPage *page;
    QwPdfObj *font;

    provider = provider_make(NULL, 0u, 1);
    CHECK(provider != NULL);
    if (provider == NULL) {
        return;
    }

    /* Embedded TrueType: T04 GID used directly, face bytes resolved. */
    CHECK(fixture_open(&fx, QW_PDF_T06_REPO_FIXTURE_DIR "/ttf-text.pdf"));
    page = qw_pdf_page(fx.document, 0u);
    font = page_font(&fx, "F1");
    if (font != NULL &&
        session_open(&fx, provider, page->resources, font, page->content.data,
                     page->content.size, "(AB)", NULL, &session)) {
        CHECK(session.count == 2u);
        CHECK(session.results[0].status == QW_PDF_FONT_SEL_MAPPED_EMBEDDED);
        CHECK(session.results[0].origin == QW_PDF_LAYOUT_FONT_SOURCE_EMBEDDED);
        CHECK(session.results[0].gid == 36u);
        CHECK(session.results[1].gid == 37u);
        CHECK(session.results[0].face != NULL);
        CHECK((session.results[0].flags &
               (QW_PDF_FONT_SEL_FLAG_SUBSTITUTED |
                QW_PDF_FONT_SEL_FLAG_FALLBACK |
                QW_PDF_FONT_SEL_FLAG_EMBEDDED_PARTIAL |
                QW_PDF_FONT_SEL_FLAG_UNMAPPED_SOURCE)) == 0u);
        CHECK(session.results[0].width.source !=
              QW_PDF_WIDTH_SOURCE_STANDARD14_AFM);
        check_ttf_outline(&session.results[0], 1);
        check_ttf_outline(&session.results[1], 1);
        session_close(&session);
    }
    fixture_close(&fx);

    /* Embedded CFF (Type1C): GID from T04; T06 does not replace it. */
    CHECK(fixture_open(&fx, QW_PDF_T06_REPO_FIXTURE_DIR "/cff-text.pdf"));
    page = qw_pdf_page(fx.document, 0u);
    font = page_font(&fx, "F1");
    if (font != NULL &&
        session_open(&fx, provider, page->resources, font, page->content.data,
                     page->content.size, "(AB)", NULL, &session)) {
        CHECK(session.count == 2u);
        CHECK(session.results[0].status == QW_PDF_FONT_SEL_MAPPED_EMBEDDED);
        CHECK(session.results[0].origin == QW_PDF_LAYOUT_FONT_SOURCE_EMBEDDED);
        CHECK(session.results[0].gid == 1u);
        CHECK(session.results[1].gid == 2u);
        CHECK(session.results[0].face != NULL);
        /* CFF/opaque outline stays with the existing CFF/Type1 readers. */
        check_ttf_outline(&session.results[0], 0);
        session_close(&session);
    }
    fixture_close(&fx);

    /* Type3: glyph name selects CharProcs; no GID, no substitution. */
    CHECK(fixture_open(&fx, QW_PDF_T06_REPO_FIXTURE_DIR "/type3-glyph.pdf"));
    page = qw_pdf_page(fx.document, 0u);
    font = page_font(&fx, "F1");
    if (font != NULL &&
        session_open(&fx, provider, page->resources, font, page->content.data,
                     page->content.size, "(A)", NULL, &session)) {
        const QwPdfFontSelectionResult *r = &session.results[0];
        CHECK(session.count == 1u);
        CHECK(r->status == QW_PDF_FONT_SEL_TYPE3_GLYPH);
        CHECK(r->origin == QW_PDF_LAYOUT_FONT_SOURCE_EMBEDDED);
        CHECK(r->gid == 0u);
        CHECK(r->face == NULL);
        CHECK(r->glyph_name != NULL && strcmp(r->glyph_name, "square") == 0);
        CHECK(r->diagnostic != NULL &&
              strcmp(r->diagnostic, "pdf/select/type3_glyph") == 0);
        CHECK(r->substituted == 0);
        CHECK(r->width.source != QW_PDF_WIDTH_SOURCE_NONE);
        session_close(&session);
    }
    fixture_close(&fx);

    /* Embedded subset: A/B from the document program, C (known Unicode but
     * absent from the subset) falls back to Noto Sans; the PDF /Widths value
     * (640) still drives positioning for C. */
    CHECK(fixture_open(&fx, QW_PDF_T06_FIXTURE_DIR "/embedded-subset.pdf"));
    page = qw_pdf_page(fx.document, 0u);
    font = page_font(&fx, "F1");
    if (font != NULL &&
        session_open(&fx, provider, page->resources, font, page->content.data,
                     page->content.size, "(ABC)", NULL, &session)) {
        const QwPdfFontSelectionResult *a = &session.results[0];
        const QwPdfFontSelectionResult *b = &session.results[1];
        const QwPdfFontSelectionResult *c = &session.results[2];
        CHECK(session.count == 3u);
        CHECK(a->status == QW_PDF_FONT_SEL_MAPPED_EMBEDDED && a->gid == 1u);
        CHECK(b->status == QW_PDF_FONT_SEL_MAPPED_EMBEDDED && b->gid == 2u);
        CHECK_NEAR(a->width.original_advance, 600.0, 1e-9);
        CHECK_NEAR(b->width.original_advance, 620.0, 1e-9);
        CHECK(a->width.source == QW_PDF_WIDTH_SOURCE_PDF);
        CHECK(c->status == QW_PDF_FONT_SEL_MAPPED_BUILTIN);
        CHECK(c->origin == QW_PDF_LAYOUT_FONT_SOURCE_BUILTIN);
        CHECK(c->gid != 0u);
        CHECK(c->face != NULL && strcmp(c->face->family, "Noto Sans") == 0);
        CHECK((c->flags & QW_PDF_FONT_SEL_FLAG_EMBEDDED_PARTIAL) != 0u);
        CHECK((c->flags & QW_PDF_FONT_SEL_FLAG_FALLBACK) != 0u);
        CHECK((c->flags & QW_PDF_FONT_SEL_FLAG_SUBSTITUTED) != 0u);
        CHECK(c->unicode == 'C');
        CHECK_NEAR(c->width.original_advance, 640.0, 1e-9);
        CHECK(c->width.source == QW_PDF_WIDTH_SOURCE_PDF);
        CHECK(c->width.replacement_advance > 0.0);
        check_ttf_outline(c, 1);
        session_close(&session);
    }
    fixture_close(&fx);
    qw_pdf_font_source_destroy(&provider);
}

static void test_symbol_and_zapf(void) {
    static const struct {
        uint32_t code;
        uint32_t unicode;
        int self;
    } symbol_cases[] = {
        {0x61, 0x03B1, 0}, {0x62, 0x03B2, 0}, {0xA5, 0x221E, 1},
        {0xAE, 0x2192, 1}, {0xAC, 0x2190, 1}, {0xAD, 0x2191, 1},
        {0xAF, 0x2193, 1}, {0xAB, 0x2194, 1}, {0xA3, 0x2264, 1},
        {0xB3, 0x2265, 1}, {0xB9, 0x2260, 1}, {0xA9, 0x2665, 1},
        {0xAA, 0x2660, 1}, {0xA7, 0x2663, 1}, {0xA8, 0x2666, 1},
        {0xE0, 0x25CA, 1}, {0x22, 0x2200, 1}, {0x24, 0x2203, 1},
        {0x5C, 0x2234, 1}, {0x5E, 0x22A5, 1}, {0xF2, 0x222B, 1},
        {0xD5, 0x220F, 1}, {0xD6, 0x221A, 1}, {0x41, 0x0391, 0}};
    static const struct {
        uint32_t code;
        uint32_t unicode;
    } zapf_cases[] = {
        {0x22, 0x2702}, {0x25, 0x260E}, {0x29, 0x2709}, {0x33, 0x2713},
        {0x37, 0x2717}, {0x48, 0x2605}, {0x6C, 0x25CF}, {0x6E, 0x25A0},
        {0x75, 0x25C6}, {0x76, 0x2756}, {0xA8, 0x2663}, {0xA9, 0x2666},
        {0xAA, 0x2665}, {0xAB, 0x2660}, {0xD5, 0x2192}};
    QwPdfFontSourceProvider *provider;
    Fixture fx;
    Session session;
    const QwPdfPage *page;
    QwPdfObj *font;
    size_t i;

    provider = provider_make(NULL, 0u, 1);
    CHECK(provider != NULL);
    if (provider == NULL) {
        return;
    }

    CHECK(fixture_open(&fx, QW_PDF_T06_FIXTURE_DIR "/std14-symbol.pdf"));
    page = qw_pdf_page(fx.document, 0u);
    font = page_font(&fx, "F1");
    if (font != NULL &&
        session_open(&fx, provider, page->resources, font, page->content.data,
                     page->content.size,
                     "<6162A5AEACADAFABA3B3B9A9AAA7A8E022245C5EF2D5D641>", NULL,
                     &session)) {
        CHECK(session.count == 24u);
            for (i = 0u; i < session.count &&
                        i < sizeof(symbol_cases) / sizeof(symbol_cases[0]); i++) {
            const QwPdfFontSelectionResult *r = &session.results[i];
            uint32_t afm = qw_pdf_standard14_afm_width(QW_PDF_STD14_SYMBOL,
                                                       symbol_cases[i].code);
            /* T04 left Symbol built-in codes unmapped (not Latin). */
            CHECK(session.decoded.codes[i].unicode_count == 0u);
            CHECK(r->standard14 == QW_PDF_STD14_SYMBOL);
            CHECK(r->unicode == symbol_cases[i].unicode);
            CHECK((r->flags & QW_PDF_FONT_SEL_FLAG_SYMBOL_MAPPED) != 0u);
            CHECK(r->width.source == QW_PDF_WIDTH_SOURCE_STANDARD14_AFM);
            CHECK_NEAR(r->width.original_advance, (double)afm, 1e-9);
            if (symbol_cases[i].self) {
                CHECK(r->status == QW_PDF_FONT_SEL_MAPPED_SELFTYPE);
                CHECK(r->from_self_glyph == 1);
                CHECK(r->self_font == QW_PDF_STD14_SYMBOL);
                CHECK(r->symbol_code == symbol_cases[i].code);
                CHECK((r->flags & QW_PDF_FONT_SEL_FLAG_SYMBOL_SELF) != 0u);
                CHECK(r->face == NULL);
                CHECK(r->gid == 0u);
                CHECK(r->diagnostic != NULL &&
                      strcmp(r->diagnostic, "pdf/select/self_glyph") == 0);
                CHECK_NEAR(r->width.replacement_advance, (double)afm, 1e-9);
                check_self_outline(r, 1);
                check_ttf_outline(r, 0);
            } else {
                uint32_t latin_gid = 0u;
                uint32_t greek_gid = 0u;
                CHECK(r->status == QW_PDF_FONT_SEL_MAPPED_BUILTIN);
                CHECK(r->from_self_glyph == 0);
                CHECK(r->gid != 0u);
                CHECK(r->face != NULL && r->face->family != NULL &&
                      strcmp(r->face->family, "Noto Sans") == 0);
                CHECK(r->diagnostic != NULL &&
                      strcmp(r->diagnostic,
                             "pdf/select/symbol_unicode_substitute") == 0);
                check_ttf_outline(r, 1);
                if (r->face != NULL) {
                    /* Greek/Symbol code must not resolve to a Latin GID. */
                    CHECK(qw_pdf_font_facebuf_cmap_gid(r->face, 0x03B1u,
                                                       &greek_gid) == 1u);
                    CHECK(qw_pdf_font_facebuf_cmap_gid(r->face, 0x0061u,
                                                       &latin_gid) == 1u);
                    CHECK(latin_gid != greek_gid);
                }
            }
        }
        CHECK(selection_has_diag(session.selection, "pdf/select/self_glyph"));
        session_close(&session);
    }
    fixture_close(&fx);

    /* Undefined Symbol code is missing; a mapped code and a defined code with
     * no deterministic glyph are distinguished. */
    CHECK(fixture_open(&fx, QW_PDF_T06_FIXTURE_DIR
                           "/std14-symbol-unmapped.pdf"));
    page = qw_pdf_page(fx.document, 0u);
    font = page_font(&fx, "F1");
    if (font != NULL &&
        session_open(&fx, provider, page->resources, font, page->content.data,
                     page->content.size, "<7F21D2>", NULL, &session)) {
        const QwPdfFontSelectionResult *missing = &session.results[0];
        const QwPdfFontSelectionResult *excl = &session.results[1];
        const QwPdfFontSelectionResult *defined_gap = &session.results[2];
        CHECK(session.count == 3u);
        CHECK(missing->status == QW_PDF_FONT_SEL_MISSING_UNMAPPED);
        CHECK((missing->flags & QW_PDF_FONT_SEL_FLAG_UNMAPPED_SOURCE) != 0u);
        CHECK(missing->diagnostic != NULL &&
              strcmp(missing->diagnostic, "pdf/select/symbol_unmapped") == 0);
        CHECK(missing->unicode == 0u);
        CHECK(excl->status == QW_PDF_FONT_SEL_MAPPED_BUILTIN);
        CHECK(excl->unicode == 0x21u);
        CHECK((excl->flags & QW_PDF_FONT_SEL_FLAG_SYMBOL_MAPPED) != 0u);
        CHECK(excl->gid != 0u);
        check_ttf_outline(excl, 1);
        CHECK(defined_gap->status == QW_PDF_FONT_SEL_MISSING_NO_GLYPH);
        CHECK(defined_gap->unicode == 0xF6DAu);
        CHECK((defined_gap->flags & QW_PDF_FONT_SEL_FLAG_SYMBOL_MAPPED) != 0u);
        CHECK((defined_gap->flags & QW_PDF_FONT_SEL_FLAG_NO_FALLBACK_FACE) !=
              0u);
        CHECK(defined_gap->gid == 0u);
        CHECK(defined_gap->diagnostic != NULL &&
              strcmp(defined_gap->diagnostic,
                     "pdf/select/missing_no_glyph") == 0);
        session_close(&session);
    }
    fixture_close(&fx);

    /* ZapfDingbats base subset: every code is a self-authored glyph; never a
     * Latin/ASCII reading of the code. */
    CHECK(fixture_open(&fx, QW_PDF_T06_FIXTURE_DIR "/std14-zapf.pdf"));
    page = qw_pdf_page(fx.document, 0u);
    font = page_font(&fx, "F1");
    if (font != NULL &&
        session_open(&fx, provider, page->resources, font, page->content.data,
                     page->content.size,
                     "<2225293337486C6E7576A8A9AAABD5>", NULL, &session)) {
        CHECK(session.count == 15u);
        for (i = 0u; i < session.count &&
                    i < sizeof(zapf_cases) / sizeof(zapf_cases[0]); i++) {
            const QwPdfFontSelectionResult *r = &session.results[i];
            uint32_t afm = qw_pdf_standard14_afm_width(
                QW_PDF_STD14_ZAPF_DINGBATS, zapf_cases[i].code);
            CHECK(r->standard14 == QW_PDF_STD14_ZAPF_DINGBATS);
            CHECK(session.decoded.codes[i].unicode_count == 0u);
            CHECK(r->unicode == zapf_cases[i].unicode);
            CHECK(r->status == QW_PDF_FONT_SEL_MAPPED_SELFTYPE);
            CHECK(r->from_self_glyph == 1);
            CHECK(r->self_font == QW_PDF_STD14_ZAPF_DINGBATS);
            CHECK(r->symbol_code == zapf_cases[i].code);
            CHECK((r->flags & QW_PDF_FONT_SEL_FLAG_SYMBOL_MAPPED) != 0u);
            CHECK((r->flags & QW_PDF_FONT_SEL_FLAG_SYMBOL_SELF) != 0u);
            CHECK(r->face == NULL && r->gid == 0u);
            CHECK_NEAR(r->width.original_advance, (double)afm, 1e-9);
            CHECK_NEAR(r->width.replacement_advance, (double)afm, 1e-9);
            check_self_outline(r, 1);
        }
        session_close(&session);
    }
    fixture_close(&fx);

    /* ZapfDingbats: uncovered code is a real missing glyph; a code whose
     * Unicode is covered by Noto Sans SC (circled digit one) substitutes. */
    CHECK(fixture_open(&fx, QW_PDF_T06_FIXTURE_DIR "/std14-zapf-gaps.pdf"));
    page = qw_pdf_page(fx.document, 0u);
    font = page_font(&fx, "F1");
    if (font != NULL &&
        session_open(&fx, provider, page->resources, font, page->content.data,
                     page->content.size, "<21AC>", NULL, &session)) {
        const QwPdfFontSelectionResult *gap = &session.results[0];
        const QwPdfFontSelectionResult *circled = &session.results[1];
        CHECK(session.count == 2u);
        CHECK(gap->standard14 == QW_PDF_STD14_ZAPF_DINGBATS);
        CHECK(gap->unicode == 0x2701u);
        CHECK(gap->status == QW_PDF_FONT_SEL_MISSING_NO_GLYPH);
        CHECK((gap->flags & QW_PDF_FONT_SEL_FLAG_SYMBOL_MAPPED) != 0u);
        CHECK(gap->gid == 0u && gap->face == NULL);
        CHECK(circled->unicode == 0x2460u);
        CHECK(circled->status == QW_PDF_FONT_SEL_MAPPED_BUILTIN);
        CHECK(circled->origin == QW_PDF_LAYOUT_FONT_SOURCE_BUILTIN);
        CHECK((circled->flags & QW_PDF_FONT_SEL_FLAG_SYMBOL_MAPPED) != 0u);
        CHECK(circled->gid != 0u && circled->face != NULL);
        if (circled->face != NULL && circled->face->family != NULL) {
            CHECK(strstr(circled->face->family, "Noto Sans SC") != NULL);
        }
        CHECK(circled->diagnostic != NULL &&
              strcmp(circled->diagnostic,
                     "pdf/select/symbol_unicode_substitute") == 0);
        check_ttf_outline(circled, 1);
        session_close(&session);
    }
    fixture_close(&fx);
    qw_pdf_font_source_destroy(&provider);
}

static void test_form_mixed_and_watermark(void) {
    QwPdfFontSourceProvider *provider;
    Fixture fx;
    const QwPdfPage *page;
    QwPdfObj *font;
    QwPdfObj *xobjects;
    QwPdfObj *form;
    QwPdfObj *form_resources;
    QwPdfObj *form_font;
    QwBuffer form_content;
    QwError error;
    Session session;
    struct {
        QwPdfStd14Font std14;
        const char *token;
        double first_advance;
        double second_advance;
        int style_sub;
    } scopes[3] = {
        {QW_PDF_STD14_HELVETICA, "(Page Helv)", 667.0, 556.0, 0},
        {QW_PDF_STD14_COURIER, "(Form Cour)", 600.0, 600.0, 1},
        {QW_PDF_STD14_TIMES_ROMAN, "(Form Time)", 556.0, 500.0, 1}};
    size_t scope;

    provider = provider_make(NULL, 0u, 1);
    CHECK(provider != NULL);
    if (provider == NULL) {
        return;
    }
    for (scope = 0u; scope < 3u; scope++) {
        CHECK(fixture_open(&fx, QW_PDF_T06_FIXTURE_DIR
                               "/std14-form-mixed.pdf"));
        page = qw_pdf_page(fx.document, 0u);
        if (scope == 0u) {
            font = page_font(&fx, "F1");
            if (font != NULL &&
                session_open(&fx, provider, page->resources, font,
                             page->content.data, page->content.size,
                             "(Page Helv)", NULL, &session)) {
                CHECK(qw_pdf_font_selection_standard14(session.selection) ==
                      QW_PDF_STD14_HELVETICA);
                CHECK(session.results[0].width.source ==
                      QW_PDF_WIDTH_SOURCE_STANDARD14_AFM);
                CHECK_NEAR(session.results[0].width.original_advance,
                           scopes[scope].first_advance, 1e-9);
                CHECK_NEAR(session.results[1].width.original_advance,
                           scopes[scope].second_advance, 1e-9);
                session_close(&session);
            }
        } else {
            /* Same resource name /F1 inside a Form XObject resolves through
             * that form's own /Resources, not the page font. */
            xobjects = qw_pdf_dict_get(fx.document, page->resources, "XObject");
            form = qw_pdf_dict_get(fx.document, xobjects,
                                   scope == 1u ? "Fm0" : "Fm1");
            CHECK(form != NULL);
            if (form != NULL) {
                form_resources = qw_pdf_dict_get(fx.document, form,
                                                 "Resources");
                CHECK(form_resources != NULL);
                {
                    QwPdfObj *fonts = qw_pdf_dict_get(fx.document,
                                                      form_resources, "Font");
                    form_font = fonts != NULL
                                    ? qw_pdf_dict_get(fx.document, fonts, "F1")
                                    : NULL;
                }
                CHECK(form_font != NULL);
                qw_buffer_init(&form_content);
                qw_error_clear(&error);
                CHECK(qw_pdf_stream_decode(fx.document, form, &form_content,
                                           &error) == QW_STATUS_OK);
                if (form_font != NULL &&
                    session_open(&fx, provider, form_resources, form_font,
                                 form_content.data, form_content.size,
                                 scopes[scope].token, NULL, &session)) {
                    QwPdfFontSelectionInfo info;
                    qw_pdf_font_selection_info(session.selection, &info);
                    CHECK(qw_pdf_font_selection_standard14(session.selection) ==
                          scopes[scope].std14);
                    CHECK(info.base_name != NULL);
                    CHECK(session.results[0].width.source ==
                          QW_PDF_WIDTH_SOURCE_STANDARD14_AFM);
                    CHECK_NEAR(session.results[0].width.original_advance,
                               scopes[scope].first_advance, 1e-9);
                    CHECK_NEAR(session.results[1].width.original_advance,
                               scopes[scope].second_advance, 1e-9);
                    CHECK(session.results[0].style_substituted ==
                          scopes[scope].style_sub);
                    CHECK(session.results[0].gid != 0u);
                    check_ttf_outline(&session.results[0], 1);
                    session_close(&session);
                }
                qw_buffer_free(&form_content);
            }
        }
        fixture_close(&fx);
    }

    /* Rotated watermark text: all glyphs resolve with original AFM advances;
     * rotation/position itself is T07/T09/T11 work. */
    CHECK(fixture_open(&fx, QW_PDF_T06_FIXTURE_DIR
                           "/std14-watermark-rotated.pdf"));
    page = qw_pdf_page(fx.document, 0u);
    font = page_font(&fx, "F1");
    if (font != NULL &&
        session_open(&fx, provider, page->resources, font, page->content.data,
                     page->content.size, "(WATERMARK 2612-13694)", NULL,
                     &session)) {
        static const double wm_advance[20] = {
            944, 667, 611, 667, 722, 833, 667, 722, 667, 278,
            556, 556, 556, 556, 333, 556, 556, 556, 556, 556};
        size_t i;
        int spaces = 0;
        CHECK(session.count == 20u);
        for (i = 0u; i < session.count && i < 20u; i++) {
            CHECK_NEAR(session.results[i].width.original_advance,
                       wm_advance[i], 1e-9);
            CHECK(session.results[i].width.source ==
                  QW_PDF_WIDTH_SOURCE_STANDARD14_AFM);
            if (session.results[i].is_whitespace) {
                spaces++;
            } else {
                CHECK(session.results[i].gid != 0u);
                check_ttf_outline(&session.results[i], 1);
            }
        }
        CHECK(spaces == 1);
        session_close(&session);
    }
    fixture_close(&fx);
    qw_pdf_font_source_destroy(&provider);
}

static void test_nonstandard_custom(void) {
    const char *custom_dirs[1] = {QW_PDF_T06_FIXTURE_DIR "/fonts/custom"};
    QwPdfFontSourceProvider *provider = provider_make(custom_dirs, 1u, 0);
    Fixture fx;
    Session session;
    const QwPdfPage *page;
    QwPdfObj *font;
    CHECK(provider != NULL);
    if (provider == NULL) {
        return;
    }
    CHECK(fixture_open(&fx, QW_PDF_T06_FIXTURE_DIR "/nonstd-custom.pdf"));
    page = qw_pdf_page(fx.document, 0u);
    font = page_font(&fx, "F1");
    if (font != NULL &&
        session_open(&fx, provider, page->resources, font, page->content.data,
                     page->content.size, "(Custom Text)", NULL, &session)) {
        QwPdfFontSelectionResult *r = &session.results[0];
        CHECK(qw_pdf_font_selection_standard14(session.selection) ==
              QW_PDF_STD14_NONE);
        CHECK(session.decoded.codes[0].unicode_count == 1u);
        CHECK(session.decoded.codes[0].unicode[0] == 'C');
        CHECK(r->status == QW_PDF_FONT_SEL_MAPPED_USER);
        CHECK(r->origin == QW_PDF_LAYOUT_FONT_SOURCE_USER_DIRECTORY);
        CHECK(r->face != NULL && strcmp(r->face->family, "Qw Custom") == 0);
        CHECK(r->gid == 1u);
        CHECK(r->substituted == 1);
        CHECK(r->width.source == QW_PDF_WIDTH_SOURCE_REPLACEMENT);
        CHECK(r->width.width_is_estimate == 1);
        CHECK_NEAR(r->width.original_advance, 600.0, 1e-9);
        session_close(&session);
    }
    fixture_close(&fx);
    qw_pdf_font_source_destroy(&provider);
}

int main(void) {
    test_s01_helvetica();
    test_styles_and_host_matching();
    test_same_name_conflict_order();
    test_cjk_offline_and_fallback();
    test_embedded_type3_and_subset();
    test_symbol_and_zapf();
    test_form_mixed_and_watermark();
    test_nonstandard_custom();
    printf("pdf_font_select_fixture_test: %u checks, %u failures\n", g_checks,
           g_failures);
    return g_failures == 0u ? 0 : 1;
}
