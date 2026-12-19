/*
 * T11 bridge test: page layout extraction with T10 refinement fallback.
 *
 * The bridge must always build the T07/T09 base snapshot first and return it
 * unchanged for base layouts outside T10's horizontal one-to-one subset
 * (vertical writing, multi-glyph sources, non one-to-one glyph/source
 * mappings), with the stable fallback warning in the report and a clear
 * error. Horizontal pages keep the refined result.
 *
 * Vertical fixtures are the T09 self-authored fixtures
 * (tests/fixtures/vertical/t09_vertical_*.pdf); the expected writing mode,
 * direction, origin, advance, baseline, matrix and selection quad values are
 * the same hand-computed values used by pdf_vertical_layout_test.c. The
 * horizontal control uses the T10 complex fixtures and T07 base-14 fixture.
 */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf.h"
#include "quirewise/pdf/pdf_layout_extract.h"
#include "pdf_complex_text.h"
#include "pdf_horizontal_layout.h"

#ifndef QW_T11_EXTRACT_VERTICAL_DIR
#  define QW_T11_EXTRACT_VERTICAL_DIR "tests/fixtures/vertical"
#endif
#ifndef QW_T11_EXTRACT_COMPLEX_DIR
#  define QW_T11_EXTRACT_COMPLEX_DIR "tests/fixtures/complex"
#endif
#ifndef QW_T11_EXTRACT_FIXTURE_DIR
#  define QW_T11_EXTRACT_FIXTURE_DIR "tests/fixtures"
#endif
#ifndef QW_T11_EXTRACT_LAYOUT_DIR
#  define QW_T11_EXTRACT_LAYOUT_DIR "tests/fixtures/layout"
#endif

#define EPS 1e-6
#define MAX_FILE_BYTES (4u * 1024u * 1024u)

static int g_failures;

#define CHECK(cond)                                                             \
    do {                                                                        \
        if (!(cond)) {                                                          \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);     \
            g_failures++;                                                       \
        }                                                                       \
    } while (0)

#define NEAR(a, b) (fabs((a) - (b)) <= EPS)

typedef struct Fixture {
    unsigned char *data;
    QwArena *arena;
    QwSource source;
    QwPdfDocument *document;
} Fixture;

static unsigned char *read_file(const char *dir, const char *name,
                                size_t *out_size) {
    char path[1024];
    FILE *file;
    long length;
    unsigned char *data;

    if (snprintf(path, sizeof(path), "%s/%s", dir, name) <= 0)
        return NULL;
    file = fopen(path, "rb");
    if (file == NULL) {
        fprintf(stderr, "cannot open %s\n", path);
        return NULL;
    }
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return NULL;
    }
    length = ftell(file);
    if (length < 0 || (unsigned long)length > MAX_FILE_BYTES) {
        fclose(file);
        return NULL;
    }
    rewind(file);
    data = (unsigned char *)malloc((size_t)length + 1u);
    if (data == NULL) {
        fclose(file);
        return NULL;
    }
    if (length > 0 && fread(data, 1u, (size_t)length, file) !=
                          (size_t)length) {
        fclose(file);
        free(data);
        return NULL;
    }
    data[length] = 0u;
    fclose(file);
    *out_size = (size_t)length;
    return data;
}

static int fixture_open(Fixture *fx, const char *dir, const char *name) {
    size_t size = 0u;
    QwLimits limits;

    memset(fx, 0, sizeof(*fx));
    fx->data = read_file(dir, name, &size);
    if (fx->data == NULL)
        return 0;
    fx->arena = qw_arena_create(262144u);
    if (fx->arena == NULL) {
        free(fx->data);
        fx->data = NULL;
        return 0;
    }
    qw_limits_init(&limits);
    if (qw_source_memory(fx->data, size, &fx->source) != QW_STATUS_OK) {
        qw_arena_destroy(fx->arena);
        free(fx->data);
        fx->data = NULL;
        return 0;
    }
    if (qw_pdf_open_ex(&fx->source, &limits, 0, NULL, 0, fx->arena,
                       &fx->document, NULL) != QW_STATUS_OK) {
        fprintf(stderr, "cannot open %s/%s\n", dir, name);
        qw_source_close(&fx->source);
        qw_arena_destroy(fx->arena);
        free(fx->data);
        fx->data = NULL;
        return 0;
    }
    return 1;
}

static void fixture_close(Fixture *fx) {
    if (fx->document != NULL)
        qw_pdf_close(fx->document);
    if (fx->data != NULL) {
        qw_source_close(&fx->source);
        qw_arena_destroy(fx->arena);
        free(fx->data);
    }
    memset(fx, 0, sizeof(*fx));
}

static size_t warning_count(const QwReport *report, const char *code) {
    size_t i, count = 0u;
    for (i = 0u; i < qw_report_warning_count(report); ++i) {
        const QwWarning *warning = qw_report_warning(report, i);
        if (warning != NULL && warning->code != NULL &&
            strcmp(warning->code, code) == 0)
            ++count;
    }
    return count;
}

/* Compares the extracted snapshot with a freshly built T07/T09 base
 * snapshot: counts, per-cluster mode/direction/geometry and per-glyph
 * geometry must be identical (the base is returned unrefined). */
static void check_matches_base(const QwPdfLayoutSnapshot *extracted,
                               const QwPdfLayoutSnapshot *base) {
    QwPdfLayoutInfo a, b;
    uint32_t i;

    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    a.struct_size = sizeof(a);
    b.struct_size = sizeof(b);
    CHECK(qw_pdf_layout_snapshot_info(extracted, &a) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_snapshot_info(base, &b) == QW_STATUS_OK);
    CHECK(a.cluster_count == b.cluster_count);
    CHECK(a.glyph_count == b.glyph_count);
    CHECK(a.source_count == b.source_count);
    for (i = 0u; i < a.cluster_count && i < b.cluster_count; ++i) {
        const QwPdfLayoutCluster *ca = qw_pdf_layout_cluster(extracted, i);
        const QwPdfLayoutCluster *cb = qw_pdf_layout_cluster(base, i);
        int corner;
        CHECK(ca != NULL && cb != NULL);
        if (ca == NULL || cb == NULL)
            continue;
        CHECK(ca->writing_mode == cb->writing_mode);
        CHECK(ca->direction == cb->direction);
        CHECK(ca->flags == cb->flags);
        CHECK(ca->visibility == cb->visibility);
        CHECK(NEAR(ca->origin.x, cb->origin.x) &&
              NEAR(ca->origin.y, cb->origin.y));
        CHECK(NEAR(ca->advance.dx, cb->advance.dx) &&
              NEAR(ca->advance.dy, cb->advance.dy));
        CHECK(NEAR(ca->baseline.dx, cb->baseline.dx) &&
              NEAR(ca->baseline.dy, cb->baseline.dy));
        for (corner = 0; corner < 4; ++corner) {
            CHECK(NEAR(ca->selection_quad.corner[corner].x,
                       cb->selection_quad.corner[corner].x));
            CHECK(NEAR(ca->selection_quad.corner[corner].y,
                       cb->selection_quad.corner[corner].y));
        }
    }
    for (i = 0u; i < a.glyph_count && i < b.glyph_count; ++i) {
        const QwPdfLayoutGlyph *ga = qw_pdf_layout_glyph(extracted, i);
        const QwPdfLayoutGlyph *gb = qw_pdf_layout_glyph(base, i);
        CHECK(ga != NULL && gb != NULL);
        if (ga == NULL || gb == NULL)
            continue;
        CHECK(ga->writing_mode == gb->writing_mode);
        CHECK(ga->direction == gb->direction);
        CHECK(NEAR(ga->matrix.a, gb->matrix.a) &&
              NEAR(ga->matrix.b, gb->matrix.b) &&
              NEAR(ga->matrix.c, gb->matrix.c) &&
              NEAR(ga->matrix.d, gb->matrix.d) &&
              NEAR(ga->matrix.e, gb->matrix.e) &&
              NEAR(ga->matrix.f, gb->matrix.f));
        CHECK(NEAR(ga->advance.dx, gb->advance.dx) &&
              NEAR(ga->advance.dy, gb->advance.dy));
    }
}

typedef struct ExpectedCluster {
    QwPdfLayoutWritingMode mode;
    QwPdfLayoutDirection direction;
    double origin[2];
    double advance[2];
    double baseline[2];
    double matrix[6];
    double quad[4][2];
} ExpectedCluster;

static void check_cluster(const QwPdfLayoutSnapshot *snapshot, uint32_t index,
                          const ExpectedCluster *want,
                          const char *fixture, uint32_t line) {
    const QwPdfLayoutCluster *cluster =
        qw_pdf_layout_cluster(snapshot, index);
    const QwPdfLayoutGlyph *glyph =
        qw_pdf_layout_glyph(snapshot, index);
    int corner;

    if (cluster == NULL || glyph == NULL) {
        fprintf(stderr, "FAIL %s:%u: missing cluster/glyph %u\n", fixture,
                line, index);
        g_failures++;
        return;
    }
    if (cluster->writing_mode != want->mode ||
        cluster->direction != want->direction) {
        fprintf(stderr,
                "FAIL %s:%u: cluster %u mode/direction %d/%d != %d/%d\n",
                fixture, line, index, (int)cluster->writing_mode,
                (int)cluster->direction, (int)want->mode,
                (int)want->direction);
        g_failures++;
    }
    CHECK(NEAR(cluster->origin.x, want->origin[0]) &&
          NEAR(cluster->origin.y, want->origin[1]));
    CHECK(NEAR(cluster->advance.dx, want->advance[0]) &&
          NEAR(cluster->advance.dy, want->advance[1]));
    CHECK(NEAR(cluster->baseline.dx, want->baseline[0]) &&
          NEAR(cluster->baseline.dy, want->baseline[1]));
    for (corner = 0; corner < 4; ++corner) {
        CHECK(NEAR(cluster->selection_quad.corner[corner].x,
                   want->quad[corner][0]) &&
              NEAR(cluster->selection_quad.corner[corner].y,
                   want->quad[corner][1]));
    }
    CHECK(glyph->writing_mode == want->mode);
    CHECK(glyph->direction == want->direction);
    CHECK(NEAR(glyph->matrix.a, want->matrix[0]) &&
          NEAR(glyph->matrix.b, want->matrix[1]) &&
          NEAR(glyph->matrix.c, want->matrix[2]) &&
          NEAR(glyph->matrix.d, want->matrix[3]) &&
          NEAR(glyph->matrix.e, want->matrix[4]) &&
          NEAR(glyph->matrix.f, want->matrix[5]));
}

#define MODE_H QW_PDF_LAYOUT_WRITING_HORIZONTAL
#define MODE_V QW_PDF_LAYOUT_WRITING_VERTICAL
#define DIR_LTR QW_PDF_LAYOUT_DIRECTION_LTR
#define DIR_TTB QW_PDF_LAYOUT_DIRECTION_TTB

static const ExpectedCluster kColumnsFirst = {
    MODE_V, DIR_TTB, {210, 702}, {0, -22}, {0, -1},
    {20, 0, 0, 20, 210, 702},
    {{210, 720}, {210, 698}, {230, 698}, {230, 720}}};
static const ExpectedCluster kColumnsLast = {
    MODE_V, DIR_TTB, {110, 624.4}, {0, -24}, {0, -1},
    {20, 0, 0, 20, 110, 624.4},
    {{116, 642}, {116, 618}, {124, 618}, {124, 642}}};

static const ExpectedCluster kState[] = {
    {MODE_V, DIR_TTB, {90, 691}, {0, -10}, {0, -1},
     {20, 0, 0, 10, 90, 691},
     {{90, 700}, {90, 690}, {110, 690}, {110, 700}}},
    {MODE_V, DIR_TTB, {129, 595}, {11, 0}, {1, 0},
     {0, 10, -10, 0, 129, 595},
     {{120, 595}, {131, 595}, {131, 605}, {120, 605}}},
    {MODE_V, DIR_TTB, {155, 591}, {0, -11}, {0, -1},
     {-10, 0, 0, 10, 155, 591},
     {{155, 600}, {155, 589}, {145, 589}, {145, 600}}},
    {MODE_V, DIR_TTB, {45, 296}, {0, -11}, {0, -1},
     {10, 0, 0, 10, 45, 296},
     {{45, 305}, {45, 294}, {55, 294}, {55, 305}}},
};

static const ExpectedCluster kMixed[] = {
    {MODE_H, DIR_LTR, {40, 700}, {12, 0}, {1, 0},
     {12, 0, 0, 12, 40, 700},
     {{40, 700}, {52, 700}, {52, 712}, {40, 712}}},
    {MODE_H, DIR_LTR, {52, 700}, {12, 0}, {1, 0},
     {12, 0, 0, 12, 52, 700},
     {{52, 700}, {64, 700}, {64, 712}, {52, 712}}},
    {MODE_V, DIR_TTB, {90, 682}, {0, -22}, {0, -1},
     {20, 0, 0, 20, 90, 682},
     {{90, 700}, {90, 678}, {110, 678}, {110, 700}}},
    {MODE_V, DIR_TTB, {90.4, 660.8}, {0, -19}, {0, -1},
     {20, 0, 0, 20, 90.4, 660.8},
     {{90, 678}, {90, 659}, {110, 659}, {110, 678}}},
    {MODE_V, DIR_TTB, {90.4, 651.8}, {0, -19}, {0, -1},
     {20, 0, 0, 20, 90.4, 651.8},
     {{95, 669}, {95, 650}, {105, 650}, {105, 669}}},
    {MODE_V, DIR_TTB, {94, 632}, {0, -16}, {0, -1},
     {20, 0, 0, 20, 94, 632},
     {{96, 650}, {96, 634}, {104, 634}, {104, 650}}},
};

static const ExpectedCluster kRotated[] = {
    {MODE_V, DIR_TTB, {140, 332}, {0, -22}, {0, -1},
     {20, 0, 0, 20, 140, 332},
     {{140, 350}, {140, 328}, {160, 328}, {160, 350}}},
    {MODE_V, DIR_TTB, {140.4, 310.8}, {0, -19}, {0, -1},
     {20, 0, 0, 20, 140.4, 310.8},
     {{140, 328}, {140, 309}, {160, 309}, {160, 328}}},
};

static const ExpectedCluster kDefaults = {
    MODE_V, DIR_TTB, {45, 91.2}, {0, -10}, {0, -1},
    {10, 0, 0, 10, 45, 91.2},
    {{45, 100}, {45, 90}, {55, 90}, {55, 100}}};

/* Extracts a vertical fixture and verifies the fallback contract:
 * warning present, error clear, snapshot valid and byte-for-byte geometry
 * equal to the T07/T09 base snapshot. */
static void test_vertical_fallback(const char *name, const char *dir) {
    Fixture fx;
    QwReport *report = qw_report_create();
    QwReport *base_report = qw_report_create();
    QwPdfLayoutSnapshot *extracted = NULL;
    QwPdfLayoutSnapshot *base = NULL;
    QwPdfLayoutBuildOptions options;
    QwError error;
    QwError base_error;
    const QwPdfPage *page;
    int status;

    CHECK(report != NULL && base_report != NULL);
    if (report == NULL || base_report == NULL || !fixture_open(&fx, dir, name))
        return;
    page = qw_pdf_page(fx.document, 0u);
    CHECK(page != NULL);
    qw_error_clear(&error);
    status = qw_pdf_layout_extract_page(fx.document, page, fx.arena, report,
                                        &extracted, &error);
    CHECK(status == QW_STATUS_OK);
    CHECK(extracted != NULL);
    CHECK(!qw_error_is_set(&error));
    if (status == QW_STATUS_OK && extracted != NULL) {
        CHECK(warning_count(report,
                            QW_PDF_LAYOUT_EXTRACT_WARNING_COMPLEX_FALLBACK) >=
              1u);
        CHECK(qw_pdf_layout_snapshot_validate(extracted, &error) ==
              QW_STATUS_OK);
        /* A fresh T07/T09 base build must be identical: the bridge returned
         * the base layout, not a (possibly horizontalised) refinement. */
        qw_error_clear(&base_error);
        memset(&options, 0, sizeof(options));
        qw_pdf_layout_build_options_init(&options);
        CHECK(qw_pdf_layout_build_page(fx.document, page, fx.arena, &options,
                                       base_report, &base,
                                       &base_error) == QW_STATUS_OK);
        CHECK(base != NULL);
        if (base != NULL)
            check_matches_base(extracted, base);
    } else {
        fprintf(stderr, "extract %s failed: %s (%s)\n", name, error.code,
                error.message);
    }
    if (extracted != NULL)
        qw_pdf_layout_snapshot_destroy(&extracted);
    if (base != NULL)
        qw_pdf_layout_snapshot_destroy(&base);
    qw_report_destroy(report);
    qw_report_destroy(base_report);
    fixture_close(&fx);
}

static void test_vertical_geometry(void) {
    static const char *names[] = {
        "t09_vertical_columns.pdf", "t09_vertical_state.pdf",
        "t09_vertical_tj_mixed.pdf", "t09_vertical_rotated.pdf",
        "t09_vertical_defaults.pdf"};
    Fixture fx;
    QwReport *report = qw_report_create();
    QwPdfLayoutSnapshot *snapshot = NULL;
    QwPdfLayoutInfo info;
    QwError error;
    const QwPdfPage *page;
    uint32_t i;
    int status;

    CHECK(report != NULL);
    if (report == NULL)
        return;
    memset(&info, 0, sizeof(info));
    info.struct_size = sizeof(info);

    /* columns: 8 vertical clusters, first/last geometry exact. */
    if (fixture_open(&fx, QW_T11_EXTRACT_VERTICAL_DIR, names[0])) {
        page = qw_pdf_page(fx.document, 0u);
        qw_error_clear(&error);
        status = qw_pdf_layout_extract_page(fx.document, page, fx.arena,
                                            report, &snapshot, &error);
        CHECK(status == QW_STATUS_OK && snapshot != NULL);
        if (status == QW_STATUS_OK && snapshot != NULL) {
            CHECK(qw_pdf_layout_snapshot_info(snapshot, &info) ==
                  QW_STATUS_OK);
            CHECK(info.cluster_count == 8u && info.glyph_count == 8u);
            check_cluster(snapshot, 0u, &kColumnsFirst, names[0], __LINE__);
            check_cluster(snapshot, 7u, &kColumnsLast, names[0], __LINE__);
            for (i = 0u; i < info.cluster_count; ++i) {
                const QwPdfLayoutCluster *cluster =
                    qw_pdf_layout_cluster(snapshot, i);
                const QwPdfLayoutGlyph *glyph =
                    qw_pdf_layout_glyph(snapshot, i);
                CHECK(cluster != NULL && glyph != NULL);
                if (cluster != NULL) {
                    CHECK(cluster->writing_mode == MODE_V);
                    CHECK(cluster->direction == DIR_TTB);
                }
                if (glyph != NULL) {
                    CHECK(glyph->writing_mode == MODE_V);
                    CHECK(glyph->direction == DIR_TTB);
                }
            }
        }
        qw_pdf_layout_snapshot_destroy(&snapshot);
        fixture_close(&fx);
    } else {
        CHECK(0);
    }

    /* state: per-cluster matrices (scaled, rotated 90 and mirrored). */
    if (fixture_open(&fx, QW_T11_EXTRACT_VERTICAL_DIR, names[1])) {
        page = qw_pdf_page(fx.document, 0u);
        qw_error_clear(&error);
        status = qw_pdf_layout_extract_page(fx.document, page, fx.arena,
                                            report, &snapshot, &error);
        CHECK(status == QW_STATUS_OK && snapshot != NULL);
        if (status == QW_STATUS_OK && snapshot != NULL) {
            CHECK(qw_pdf_layout_snapshot_info(snapshot, &info) ==
                  QW_STATUS_OK);
            CHECK(info.cluster_count == 4u && info.glyph_count == 4u);
            for (i = 0u; i < 4u; ++i)
                check_cluster(snapshot, i, &kState[i], names[1], __LINE__);
        }
        qw_pdf_layout_snapshot_destroy(&snapshot);
        fixture_close(&fx);
    } else {
        CHECK(0);
    }

    /* mixed horizontal/vertical runs: modes and directions per cluster. */
    if (fixture_open(&fx, QW_T11_EXTRACT_VERTICAL_DIR, names[2])) {
        page = qw_pdf_page(fx.document, 0u);
        qw_error_clear(&error);
        status = qw_pdf_layout_extract_page(fx.document, page, fx.arena,
                                            report, &snapshot, &error);
        CHECK(status == QW_STATUS_OK && snapshot != NULL);
        if (status == QW_STATUS_OK && snapshot != NULL) {
            CHECK(qw_pdf_layout_snapshot_info(snapshot, &info) ==
                  QW_STATUS_OK);
            CHECK(info.cluster_count == 6u && info.glyph_count == 6u);
            for (i = 0u; i < 6u; ++i)
                check_cluster(snapshot, i, &kMixed[i], names[2], __LINE__);
        }
        qw_pdf_layout_snapshot_destroy(&snapshot);
        fixture_close(&fx);
    } else {
        CHECK(0);
    }

    /* rotated page: K1 coordinates stay in unrotated user space; /Rotate is
     * applied by the display list / rasterizer, not by the extractor. */
    if (fixture_open(&fx, QW_T11_EXTRACT_VERTICAL_DIR, names[3])) {
        page = qw_pdf_page(fx.document, 0u);
        qw_error_clear(&error);
        status = qw_pdf_layout_extract_page(fx.document, page, fx.arena,
                                            report, &snapshot, &error);
        CHECK(status == QW_STATUS_OK && snapshot != NULL);
        if (status == QW_STATUS_OK && snapshot != NULL) {
            CHECK(qw_pdf_layout_snapshot_info(snapshot, &info) ==
                  QW_STATUS_OK);
            CHECK(info.cluster_count == 2u && info.glyph_count == 2u);
            for (i = 0u; i < 2u; ++i)
                check_cluster(snapshot, i, &kRotated[i], names[3], __LINE__);
        }
        qw_pdf_layout_snapshot_destroy(&snapshot);
        fixture_close(&fx);
    } else {
        CHECK(0);
    }

    /* defaults (/DW2): one vertical cluster at 10 pt. */
    if (fixture_open(&fx, QW_T11_EXTRACT_VERTICAL_DIR, names[4])) {
        page = qw_pdf_page(fx.document, 0u);
        qw_error_clear(&error);
        status = qw_pdf_layout_extract_page(fx.document, page, fx.arena,
                                            report, &snapshot, &error);
        CHECK(status == QW_STATUS_OK && snapshot != NULL);
        if (status == QW_STATUS_OK && snapshot != NULL) {
            CHECK(qw_pdf_layout_snapshot_info(snapshot, &info) ==
                  QW_STATUS_OK);
            CHECK(info.cluster_count == 1u && info.glyph_count == 1u);
            check_cluster(snapshot, 0u, &kDefaults, names[4], __LINE__);
        }
        qw_pdf_layout_snapshot_destroy(&snapshot);
        fixture_close(&fx);
    } else {
        CHECK(0);
    }
    qw_report_destroy(report);
    for (i = 0u; i < sizeof(names) / sizeof(names[0]); ++i)
        test_vertical_fallback(names[i], QW_T11_EXTRACT_VERTICAL_DIR);
}

/* Horizontal pages keep the refined result: no fallback warning, and the
 * extractor output matches a direct base + refine call. */
static void test_horizontal_refined(void) {
    struct Case {
        const char *dir;
        const char *name;
        int expect_semantic_only;
    };
    static const struct Case cases[] = {
        {QW_T11_EXTRACT_COMPLEX_DIR, "t10_actualtext.pdf", 1},
        {QW_T11_EXTRACT_LAYOUT_DIR, "t07_base14.pdf", 0},
    };
    size_t c;

    for (c = 0u; c < sizeof(cases) / sizeof(cases[0]); ++c) {
        Fixture fx;
        QwReport *report = qw_report_create();
        QwReport *refine_report = qw_report_create();
        QwPdfLayoutSnapshot *extracted = NULL;
        QwPdfLayoutSnapshot *base = NULL;
        QwPdfLayoutSnapshot *refined = NULL;
        QwPdfLayoutBuildOptions options;
        QwPdfComplexOptions complex_options;
        QwError error;
        QwError local_error;
        const QwPdfPage *page;
        QwPdfLayoutInfo a, b;
        uint32_t i;
        size_t semantic_only = 0u;
        int status;

        CHECK(report != NULL && refine_report != NULL);
        if (report == NULL || refine_report == NULL ||
            !fixture_open(&fx, cases[c].dir, cases[c].name))
            continue;
        page = qw_pdf_page(fx.document, 0u);
        qw_error_clear(&error);
        status = qw_pdf_layout_extract_page(fx.document, page, fx.arena,
                                            report, &extracted, &error);
        CHECK(status == QW_STATUS_OK && extracted != NULL);
        CHECK(!qw_error_is_set(&error));
        CHECK(warning_count(report,
                            QW_PDF_LAYOUT_EXTRACT_WARNING_COMPLEX_FALLBACK) ==
              0u);
        if (status != QW_STATUS_OK || extracted == NULL) {
            fprintf(stderr, "extract %s failed: %s (%s)\n", cases[c].name,
                    error.code, error.message);
            qw_report_destroy(report);
            qw_report_destroy(refine_report);
            fixture_close(&fx);
            continue;
        }
        CHECK(qw_pdf_layout_snapshot_validate(extracted, &error) ==
              QW_STATUS_OK);
        /* Direct base + refine control. */
        memset(&options, 0, sizeof(options));
        qw_pdf_layout_build_options_init(&options);
        memset(&complex_options, 0, sizeof(complex_options));
        qw_pdf_complex_options_init(&complex_options);
        qw_error_clear(&local_error);
        CHECK(qw_pdf_layout_build_page(fx.document, page, fx.arena, &options,
                                       refine_report, &base,
                                       &local_error) == QW_STATUS_OK);
        CHECK(base != NULL);
        if (base != NULL) {
            qw_error_clear(&local_error);
            CHECK(qw_pdf_complex_layout_refine(
                      base, fx.document, page, fx.arena, &complex_options,
                      refine_report, &refined, &local_error) == QW_STATUS_OK);
            CHECK(refined != NULL);
        }
        memset(&a, 0, sizeof(a));
        memset(&b, 0, sizeof(b));
        a.struct_size = sizeof(a);
        b.struct_size = sizeof(b);
        CHECK(qw_pdf_layout_snapshot_info(extracted, &a) == QW_STATUS_OK);
        if (refined != NULL)
            CHECK(qw_pdf_layout_snapshot_info(refined, &b) == QW_STATUS_OK);
        CHECK(a.cluster_count == b.cluster_count);
        CHECK(a.glyph_count == b.glyph_count);
        CHECK(a.source_count == b.source_count);
        for (i = 0u; i < a.cluster_count; ++i) {
            const QwPdfLayoutCluster *cluster =
                qw_pdf_layout_cluster(extracted, i);
            CHECK(cluster != NULL);
            if (cluster == NULL)
                continue;
            CHECK(cluster->writing_mode == MODE_H);
            CHECK(cluster->direction == DIR_LTR);
            if ((cluster->flags & QW_PDF_LAYOUT_CLUSTER_FLAG_SEMANTIC_ONLY) !=
                0u)
                ++semantic_only;
        }
        CHECK((int)semantic_only == cases[c].expect_semantic_only);
        /* Refined output differs from the raw base where the complex layer
         * adds semantics: ActualText turns one cluster glyphless. */
        if (cases[c].expect_semantic_only && base != NULL) {
            QwPdfLayoutInfo base_info;
            memset(&base_info, 0, sizeof(base_info));
            base_info.struct_size = sizeof(base_info);
            CHECK(qw_pdf_layout_snapshot_info(base, &base_info) ==
                  QW_STATUS_OK);
            CHECK(base_info.cluster_count != a.cluster_count ||
                  base_info.glyph_count != a.glyph_count);
        }
        if (refined != NULL)
            qw_pdf_layout_snapshot_destroy(&refined);
        if (base != NULL)
            qw_pdf_layout_snapshot_destroy(&base);
        qw_pdf_layout_snapshot_destroy(&extracted);
        qw_report_destroy(report);
        qw_report_destroy(refine_report);
        fixture_close(&fx);
    }
}

/* Invalid arguments keep their contract. */
static void test_arguments(void) {
    QwError error;
    QwPdfLayoutSnapshot *snapshot = (QwPdfLayoutSnapshot *)1;
    qw_error_clear(&error);
    CHECK(qw_pdf_layout_extract_page(NULL, NULL, NULL, NULL, &snapshot,
                                     &error) == QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(snapshot == NULL);
}

int main(void) {
    test_arguments();
    test_horizontal_refined();
    test_vertical_geometry();
    if (g_failures != 0) {
        fprintf(stderr, "pdf_layout_extract_test: %d failure(s)\n",
                g_failures);
        return 1;
    }
    printf("pdf_layout_extract_test: ok\n");
    return 0;
}
