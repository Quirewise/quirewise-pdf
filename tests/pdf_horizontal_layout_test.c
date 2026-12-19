/*
 * T07 horizontal text advance and K1 layout producer tests.
 *
 * Fixtures:
 *   tests/fixtures/layout/t07_*.pdf  self-authored minimal PDFs (see
 *       the task review material for the generator; no external fonts);
 *   tests/fixtures/{ttf-text,cff-text,type3-glyph,tex_cjk}.pdf  existing
 *       document-authored fixtures for embedded TrueType, CFF, Type3 and a
 *       Type 0 /DW font.
 *
 * Every test builds the K1 snapshot through qw_pdf_layout_build_page() and
 * checks origins, advances, matrices, selection quads, glyph flags, ink
 * provenance and the pen trace (exactly one advance per code).  Expected
 * values are hand-computed from the PDF horizontal text state formulas.
 */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf.h"
#include "pdf_horizontal_layout.h"
#include "pdf_horizontal_metrics.h"
#include "pdf_text_state.h"

#ifndef QW_T07_LAYOUT_DIR
#  define QW_T07_LAYOUT_DIR "tests/fixtures/layout"
#endif
#ifndef QW_T07_FIXTURE_DIR
#  define QW_T07_FIXTURE_DIR "tests/fixtures"
#endif

#define MAX_TRACE 256u
#define NO_INDEX 0xFFFFFFFFu

static int g_failures;

#define CHECK(condition)                                                        \
    do {                                                                        \
        if (!(condition)) {                                                     \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__,             \
                    #condition);                                                \
            g_failures++;                                                       \
        }                                                                       \
    } while (0)

#define NEAR(a, b, tol) (fabs((a) - (b)) <= (tol))

typedef struct TestTrace {
    QwPdfTextTraceEvent events[MAX_TRACE];
    size_t count;
    int overflow;
} TestTrace;

static void trace_cb(void *user, const QwPdfTextTraceEvent *event) {
    TestTrace *trace = (TestTrace *)user;
    if (trace->count < MAX_TRACE) {
        trace->events[trace->count] = *event;
    } else {
        trace->overflow = 1;
    }
    trace->count++;
}

static unsigned char *read_file(const char *path, size_t *out_size) {
    FILE *file = fopen(path, "rb");
    long length;
    unsigned char *data;
    if (file == NULL) {
        return NULL;
    }
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return NULL;
    }
    length = ftell(file);
    if (length < 0) {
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
        free(data);
        fclose(file);
        return NULL;
    }
    fclose(file);
    *out_size = (size_t)length;
    return data;
}

/* Builds one page through the T07 producer.  The document and scratch arena
 * are released before returning; the snapshot is self-contained. */
static int build_file(const char *path, unsigned page_index,
                      QwPdfLayoutSnapshot **out_snapshot, TestTrace *trace,
                      QwReport *report, QwError *error) {
    unsigned char *data;
    size_t data_size = 0u;
    QwArena *arena;
    QwLimits limits;
    QwSource source;
    QwPdfDocument *document = NULL;
    const QwPdfPage *page;
    QwPdfLayoutBuildOptions options;
    QwStatus status;
    QwError local_error;

    *out_snapshot = NULL;
    memset(trace, 0, sizeof(*trace));
    data = read_file(path, &data_size);
    if (data == NULL) {
        fprintf(stderr, "cannot read %s\n", path);
        return QW_STATUS_ERR_IO;
    }
    arena = qw_arena_create(262144u);
    if (arena == NULL) {
        free(data);
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    qw_limits_init(&limits);
    if (qw_source_memory(data, data_size, &source) != QW_STATUS_OK) {
        qw_arena_destroy(arena);
        free(data);
        return QW_STATUS_ERR_IO;
    }
    qw_error_clear(&local_error);
    if (qw_pdf_open_ex(&source, &limits, 0, NULL, 0, arena, &document,
                       NULL) != QW_STATUS_OK) {
        fprintf(stderr, "cannot open %s\n", path);
        qw_source_close(&source);
        qw_arena_destroy(arena);
        free(data);
        return QW_STATUS_ERR_FORMAT;
    }
    if (page_index >= qw_pdf_page_count(document)) {
        qw_pdf_close(document);
        qw_source_close(&source);
        qw_arena_destroy(arena);
        free(data);
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    page = qw_pdf_page(document, page_index);
    qw_pdf_layout_build_options_init(&options);
    options.trace = trace_cb;
    options.trace_user = trace;
    qw_error_clear(&local_error);
    status = qw_pdf_layout_build_page(document, page, arena, &options, report,
                                      out_snapshot, &local_error);
    if (error != NULL) {
        *error = local_error;
    }
    qw_pdf_close(document);
    qw_source_close(&source);
    qw_arena_destroy(arena);
    free(data);
    return (int)status;
}

static int build_layout(const char *name, QwPdfLayoutSnapshot **snapshot,
                        TestTrace *trace, QwReport *report, QwError *error) {
    char path[1024];
    if (snprintf(path, sizeof(path), "%s/%s", QW_T07_LAYOUT_DIR, name) <= 0) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    return build_file(path, 0u, snapshot, trace, report, error);
}

static int build_repo(const char *name, QwPdfLayoutSnapshot **snapshot,
                      TestTrace *trace, QwError *error) {
    char path[1024];
    if (snprintf(path, sizeof(path), "%s/%s", QW_T07_FIXTURE_DIR, name) <= 0) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    return build_file(path, 0u, snapshot, trace, NULL, error);
}

static const QwPdfLayoutGlyph *glyph_of(const QwPdfLayoutSnapshot *snapshot,
                                        unsigned cluster_index) {
    const QwPdfLayoutCluster *cluster =
        qw_pdf_layout_cluster(snapshot, cluster_index);
    if (cluster == NULL || cluster->glyph_count == 0u) {
        return NULL;
    }
    return qw_pdf_layout_glyph(snapshot, cluster->glyph_first);
}

static size_t count_events(const TestTrace *trace, QwPdfTextTraceKind kind) {
    size_t count = 0u;
    size_t index;
    for (index = 0u; index < trace->count && index < MAX_TRACE; ++index) {
        if (trace->events[index].kind == kind) {
            count++;
        }
    }
    return count;
}

static const QwPdfTextTraceEvent *nth_event(const TestTrace *trace,
                                            QwPdfTextTraceKind kind,
                                            size_t ordinal) {
    size_t index;
    size_t seen = 0u;
    for (index = 0u; index < trace->count && index < MAX_TRACE; ++index) {
        if (trace->events[index].kind == kind) {
            if (seen == ordinal) {
                return &trace->events[index];
            }
            seen++;
        }
    }
    return NULL;
}

/* Shared invariants of every snapshot produced by T07. */
static void check_invariants(const QwPdfLayoutSnapshot *snapshot,
                             const TestTrace *trace) {
    QwPdfLayoutInfo info;
    unsigned index;
    unsigned glyph_events = 0u;

    CHECK(qw_pdf_layout_snapshot_validate(snapshot, NULL) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_snapshot_info(snapshot, &info) == QW_STATUS_OK);
    CHECK(info.model_version_major == 1u && info.abi_version == 1u);
    CHECK(info.source_count == info.cluster_count);
    for (index = 0u; index < info.glyph_count; ++index) {
        const QwPdfLayoutGlyph *glyph = qw_pdf_layout_glyph(snapshot, index);
        CHECK(glyph != NULL);
        if (glyph == NULL) {
            continue;
        }
        CHECK(glyph->paint_index == index);
        CHECK(glyph->matrix.e == glyph->origin.x);
        CHECK(glyph->matrix.f == glyph->origin.y);
        CHECK(NEAR(hypot(glyph->baseline.dx, glyph->baseline.dy), 1.0, 1e-6));
        CHECK(NEAR(glyph->selection_quad.corner[0].x, glyph->origin.x, 1e-9));
        CHECK(NEAR(glyph->selection_quad.corner[0].y, glyph->origin.y, 1e-9));
        CHECK(NEAR(glyph->selection_quad.corner[1].x,
                   glyph->origin.x + glyph->advance.dx, 1e-9));
        CHECK(NEAR(glyph->selection_quad.corner[1].y,
                   glyph->origin.y + glyph->advance.dy, 1e-9));
        CHECK(NEAR(glyph->selection_quad.corner[2].x,
                   glyph->origin.x + glyph->advance.dx + glyph->matrix.c,
                   1e-9));
        CHECK(NEAR(glyph->selection_quad.corner[2].y,
                   glyph->origin.y + glyph->advance.dy + glyph->matrix.d,
                   1e-9));
        CHECK(NEAR(glyph->selection_quad.corner[3].x,
                   glyph->origin.x + glyph->matrix.c, 1e-9));
        CHECK(NEAR(glyph->selection_quad.corner[3].y,
                   glyph->origin.y + glyph->matrix.d, 1e-9));
        CHECK(((glyph->flags & QW_PDF_LAYOUT_GLYPH_FLAG_ZERO_ADVANCE) != 0u) ==
              (fabs(glyph->advance.dx) < 1e-12 &&
               fabs(glyph->advance.dy) < 1e-12));
    }
    for (index = 0u; index < info.cluster_count; ++index) {
        const QwPdfLayoutCluster *cluster =
            qw_pdf_layout_cluster(snapshot, index);
        const QwPdfLayoutSourceChar *source;
        CHECK(cluster != NULL);
        if (cluster == NULL) {
            continue;
        }
        CHECK(cluster->logical_index == index);
        CHECK(cluster->paint_index == index);
        CHECK(cluster->source_count == 1u);
        source = qw_pdf_layout_source(snapshot, cluster->source_first);
        CHECK(source != NULL);
        if (source == NULL) {
            continue;
        }
        CHECK(source->cluster == index);
        CHECK(cluster->unicode_count == source->unicode_count);
        CHECK(cluster->mapping_source == source->mapping_source);
        CHECK(cluster->confidence == source->confidence);
        if (cluster->glyph_count == 0u) {
            CHECK(cluster->visibility == QW_PDF_LAYOUT_VISIBILITY_BLANK);
            CHECK((cluster->flags & QW_PDF_LAYOUT_CLUSTER_FLAG_GLYPHLESS) !=
                  0u);
            CHECK((cluster->flags & QW_PDF_LAYOUT_CLUSTER_FLAG_WHITESPACE) !=
                  0u);
            CHECK(cluster->ink_flags == QW_PDF_LAYOUT_INK_EMPTY);
        } else {
            const QwPdfLayoutGlyph *glyph =
                qw_pdf_layout_glyph(snapshot, cluster->glyph_first);
            CHECK(glyph != NULL);
            if (glyph != NULL) {
                CHECK(glyph->advance.dx == cluster->advance.dx);
                CHECK(glyph->advance.dy == cluster->advance.dy);
                CHECK(glyph->visibility == cluster->visibility);
                CHECK(glyph->ink_flags == cluster->ink_flags);
            }
        }
    }
    /* Trace: one glyph event per source and a single advance per code. */
    for (index = 0u; index < trace->count && index < MAX_TRACE; ++index) {
        const QwPdfTextTraceEvent *event = &trace->events[index];
        QwPdfLayoutMatrix expected;
        if (event->kind == QW_PDF_TEXT_TRACE_GLYPH) {
            glyph_events++;
        }
        if (event->kind == QW_PDF_TEXT_TRACE_GLYPH ||
            event->kind == QW_PDF_TEXT_TRACE_TJ_ADJUST) {
            expected = event->before;
            expected.e += event->advance_text * event->before.a;
            expected.f += event->advance_text * event->before.b;
            CHECK(NEAR(expected.a, event->after.a, 1e-9));
            CHECK(NEAR(expected.b, event->after.b, 1e-9));
            CHECK(NEAR(expected.c, event->after.c, 1e-9));
            CHECK(NEAR(expected.d, event->after.d, 1e-9));
            CHECK(NEAR(expected.e, event->after.e, 1e-6));
            CHECK(NEAR(expected.f, event->after.f, 1e-6));
        }
    }
    CHECK(glyph_events == info.source_count);
}

static void check_cluster(const QwPdfLayoutSnapshot *snapshot,
                          unsigned index, double ox, double oy, double adx,
                          double ady) {
    const QwPdfLayoutCluster *cluster =
        qw_pdf_layout_cluster(snapshot, index);
    CHECK(cluster != NULL);
    if (cluster == NULL) {
        return;
    }
    if (!NEAR(cluster->origin.x, ox, 1e-5) ||
        !NEAR(cluster->origin.y, oy, 1e-5) ||
        !NEAR(cluster->advance.dx, adx, 1e-5) ||
        !NEAR(cluster->advance.dy, ady, 1e-5)) {
        fprintf(stderr,
                "cluster[%u]: origin (%g,%g) expect (%g,%g), advance (%g,%g) "
                "expect (%g,%g)\n",
                index, cluster->origin.x, cluster->origin.y, ox, oy,
                cluster->advance.dx, cluster->advance.dy, adx, ady);
        g_failures++;
    }
}

static void test_base14(void) {
    QwPdfLayoutSnapshot *snapshot = NULL;
    TestTrace trace;
    QwError error;
    int status = build_layout("t07_base14.pdf", &snapshot, &trace, NULL,
                              &error);
    const QwPdfLayoutGlyph *glyph;
    CHECK(status == QW_STATUS_OK);
    CHECK(snapshot != NULL);
    if (snapshot == NULL) {
        return;
    }
    check_invariants(snapshot, &trace);
    {
        QwPdfLayoutInfo info;
        QwPdfLayoutSourceChar source;
        CHECK(qw_pdf_layout_snapshot_info(snapshot, &info) == QW_STATUS_OK);
        CHECK(info.cluster_count == 3u && info.glyph_count == 2u &&
              info.source_count == 3u);
        check_cluster(snapshot, 0u, 10.0, 100.0, 6.67, 0.0);
        check_cluster(snapshot, 1u, 16.67, 100.0, 2.78, 0.0);
        check_cluster(snapshot, 2u, 19.45, 100.0, 6.67, 0.0);
        CHECK(qw_pdf_layout_cluster(snapshot, 1u)->glyph_count == 0u);
        CHECK(qw_pdf_layout_cluster(snapshot, 1u)->visibility ==
              QW_PDF_LAYOUT_VISIBILITY_BLANK);
        CHECK(nth_event(&trace, QW_PDF_TEXT_TRACE_GLYPH, 0u) != NULL);
        CHECK(nth_event(&trace, QW_PDF_TEXT_TRACE_GLYPH, 0u)->metric_source ==
              QW_PDF_METRIC_BASE14);
        CHECK(nth_event(&trace, QW_PDF_TEXT_TRACE_GLYPH, 1u)->metric_source ==
              QW_PDF_METRIC_BASE14);
        CHECK(nth_event(&trace, QW_PDF_TEXT_TRACE_GLYPH, 0u)->ink_source ==
              QW_PDF_INK_SOURCE_BASE14_BBOX);
        CHECK(count_events(&trace, QW_PDF_TEXT_TRACE_SHOW_END) == 1u);
        CHECK(nth_event(&trace, QW_PDF_TEXT_TRACE_SHOW_END, 0u)->source ==
              NO_INDEX);
        CHECK(qw_pdf_layout_source(snapshot, 0u) != NULL);
        source = *qw_pdf_layout_source(snapshot, 0u);
        CHECK(source.code == 'A');
        CHECK(source.flags == 0u);
        glyph = glyph_of(snapshot, 0u);
        CHECK(glyph != NULL && glyph->gid == QW_PDF_LAYOUT_NO_GID);
        CHECK(glyph != NULL &&
              glyph->mapping_source == QW_PDF_LAYOUT_MAP_ENCODING_BASE &&
              glyph->confidence == QW_PDF_LAYOUT_CONFIDENCE_DERIVED);
    }
    qw_pdf_layout_snapshot_release(snapshot);
}

static void test_widths_missing(void) {
    QwPdfLayoutSnapshot *snapshot = NULL;
    TestTrace trace;
    QwError error;
    int status = build_layout("t07_widths_missing.pdf", &snapshot, &trace,
                              NULL, &error);
    CHECK(status == QW_STATUS_OK);
    if (snapshot == NULL) {
        return;
    }
    check_invariants(snapshot, &trace);
    check_cluster(snapshot, 0u, 10.0, 20.0, 5.0, 0.0);
    check_cluster(snapshot, 1u, 15.0, 20.0, 6.0, 0.0);
    check_cluster(snapshot, 2u, 21.0, 20.0, 7.0, 0.0);
    check_cluster(snapshot, 3u, 28.0, 20.0, 3.0, 0.0);
    CHECK(nth_event(&trace, QW_PDF_TEXT_TRACE_GLYPH, 0u)->metric_source ==
          QW_PDF_METRIC_WIDTHS_SIMPLE);
    CHECK(nth_event(&trace, QW_PDF_TEXT_TRACE_GLYPH, 3u)->metric_source ==
          QW_PDF_METRIC_MISSING_WIDTH);
    CHECK(nth_event(&trace, QW_PDF_TEXT_TRACE_GLYPH, 0u)->ink_source ==
          QW_PDF_INK_SOURCE_FONT_BBOX);
    CHECK(glyph_of(snapshot, 3u) != NULL);
    CHECK(glyph_of(snapshot, 3u)->ink_flags == QW_PDF_LAYOUT_INK_VALID);
    qw_pdf_layout_snapshot_release(snapshot);
}

static void test_transforms(void) {
    QwPdfLayoutSnapshot *snapshot = NULL;
    TestTrace trace;
    QwError error;
    const QwPdfLayoutGlyph *glyph;
    int status = build_layout("t07_transforms.pdf", &snapshot, &trace, NULL,
                              &error);
    CHECK(status == QW_STATUS_OK);
    if (snapshot == NULL) {
        return;
    }
    check_invariants(snapshot, &trace);
    CHECK(qw_pdf_layout_cluster(snapshot, 4u) != NULL);
    check_cluster(snapshot, 0u, 10.0, 100.0, 6.67, 0.0);
    check_cluster(snapshot, 1u, 100.0, 100.0, 13.34, 0.0);
    check_cluster(snapshot, 2u, 100.0, 100.0, 0.0, 6.67);
    check_cluster(snapshot, 3u, 20.0, 40.0, 6.67, 1.334);
    check_cluster(snapshot, 4u, 100.0, 50.0, -6.67, 0.0);
    glyph = glyph_of(snapshot, 1u);
    CHECK(glyph != NULL && NEAR(glyph->matrix.a, 20.0, 1e-6) &&
          NEAR(glyph->matrix.d, 10.0, 1e-6));
    glyph = glyph_of(snapshot, 2u);
    CHECK(glyph != NULL && NEAR(glyph->baseline.dx, 0.0, 1e-9) &&
          NEAR(glyph->baseline.dy, 1.0, 1e-9));
    CHECK(glyph != NULL && NEAR(glyph->matrix.c, -10.0, 1e-6) &&
          NEAR(glyph->matrix.d, 0.0, 1e-6));
    glyph = glyph_of(snapshot, 3u);
    CHECK(glyph != NULL &&
          NEAR(glyph->baseline.dx, 1.0 / sqrt(1.04), 1e-6) &&
          NEAR(glyph->baseline.dy, 0.2 / sqrt(1.04), 1e-6));
    CHECK(glyph != NULL && NEAR(glyph->selection_quad.corner[3].x, 21.0, 1e-6) &&
          NEAR(glyph->selection_quad.corner[3].y, 50.0, 1e-6));
    glyph = glyph_of(snapshot, 4u);
    CHECK(glyph != NULL && NEAR(glyph->baseline.dx, -1.0, 1e-9) &&
          NEAR(glyph->baseline.dy, 0.0, 1e-9));
    CHECK(glyph != NULL && NEAR(glyph->matrix.a, -10.0, 1e-6));
    qw_pdf_layout_snapshot_release(snapshot);
}

static void test_spacing(void) {
    static const double origins[][2] = {
        {10, 180}, {16, 180}, {21.5, 180}, {10, 160}, {20, 160},
        {10, 140}, {15, 140}, {10, 128}, {15, 128}, {10, 110},
        {15, 110}, {13, 105}, {18, 105}, {13, 100}, {18, 100},
        {10, 80}, {15, 80}, {10, 68}, {15, 68}, {10, 50},
        {16, 50}, {21.5, 50}, {10, 38}, {18, 38}, {24.5, 38},
        {10, 25}, {15, 25}};
    static const double advances[][2] = {
        {6, 0}, {5.5, 0}, {6, 0}, {10, 0}, {10, 0},
        {5, 0}, {5, 0}, {5, 0}, {5, 0}, {5, 0},
        {5, 0}, {5, 0}, {5, 0}, {5, 0}, {5, 0},
        {5, 0}, {5, 0}, {5, 0}, {5, 0}, {6, 0},
        {5.5, 0}, {6, 0}, {8, 0}, {6.5, 0}, {8, 0},
        {5, 0}, {5, 0}};
    QwPdfLayoutSnapshot *snapshot = NULL;
    TestTrace trace;
    QwError error;
    unsigned index;
    int status = build_layout("t07_spacing.pdf", &snapshot, &trace, NULL,
                              &error);
    CHECK(status == QW_STATUS_OK);
    if (snapshot == NULL) {
        return;
    }
    check_invariants(snapshot, &trace);
    CHECK(qw_pdf_layout_snapshot_info(snapshot, NULL) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    {
        QwPdfLayoutInfo info;
        CHECK(qw_pdf_layout_snapshot_info(snapshot, &info) == QW_STATUS_OK);
        CHECK(info.cluster_count == 27u);
    }
    for (index = 0u; index < 27u; ++index) {
        check_cluster(snapshot, index, origins[index][0], origins[index][1],
                      advances[index][0], advances[index][1]);
    }
    CHECK(qw_pdf_layout_cluster(snapshot, 1u)->glyph_count == 0u);
    CHECK(qw_pdf_layout_cluster(snapshot, 20u)->glyph_count == 0u);
    CHECK(qw_pdf_layout_cluster(snapshot, 23u)->glyph_count == 0u);
    CHECK(NEAR(glyph_of(snapshot, 5u)->matrix.a, 10.0, 1e-9));
    CHECK(NEAR(glyph_of(snapshot, 6u)->matrix.a, 10.0, 1e-9));
    CHECK(NEAR(glyph_of(snapshot, 22u)->matrix.a, 10.0, 1e-9));
    CHECK(NEAR(glyph_of(snapshot, 25u)->origin.y, 25.0, 1e-9));
    CHECK(NEAR(glyph_of(snapshot, 25u)->matrix.f, 25.0, 1e-9));
    qw_pdf_layout_snapshot_release(snapshot);
}

static void test_negative_and_zero(void) {
    QwPdfLayoutSnapshot *snapshot = NULL;
    TestTrace trace;
    QwError error;
    int status = build_layout("t07_negative.pdf", &snapshot, &trace, NULL,
                              &error);
        QwPdfLayoutMatrix ends[7];

    CHECK(status == QW_STATUS_OK);
    if (snapshot != NULL) {
        unsigned show;
        unsigned index;
        check_invariants(snapshot, &trace);
        check_cluster(snapshot, 0u, 10.0, 100.0, 5.0, 0.0);
        check_cluster(snapshot, 1u, 15.0, 100.0, 3.0, 0.0);
        check_cluster(snapshot, 2u, 18.0, 100.0, 3.0, 0.0);
        check_cluster(snapshot, 3u, 10.0, 80.0, 5.0, 0.0);
        check_cluster(snapshot, 4u, 13.0, 80.0, 5.0, 0.0);
        check_cluster(snapshot, 5u, 18.0, 80.0, 5.0, 0.0);
        check_cluster(snapshot, 6u, 28.0, 80.0, 5.0, 0.0);
        check_cluster(snapshot, 7u, 10.0, 50.0, -6.0, 0.0);
        check_cluster(snapshot, 8u, 4.0, 50.0, -6.0, 0.0);
        show = (unsigned)count_events(&trace, QW_PDF_TEXT_TRACE_SHOW_END);
        for (index = 0u; index < show && index < 7u; ++index) {
            ends[index] =
                nth_event(&trace, QW_PDF_TEXT_TRACE_SHOW_END, index)->after;
        }
        CHECK(show == 7u);
        if (show == 7u) {
            CHECK(NEAR(ends[0].e, 15.0, 1e-6));
            CHECK(NEAR(ends[1].e, 21.0, 1e-6));
            CHECK(NEAR(ends[2].e, 15.0, 1e-6));
            CHECK(NEAR(ends[3].e, 18.0, 1e-6));
            CHECK(NEAR(ends[4].e, 23.0, 1e-6));
            CHECK(NEAR(ends[5].e, 33.0, 1e-6));
            CHECK(NEAR(ends[6].e, -2.0, 1e-6));
            CHECK(NEAR(ends[6].f, 50.0, 1e-6));
        }
        CHECK(glyph_of(snapshot, 7u)->matrix.a == -12.0);
        CHECK(glyph_of(snapshot, 7u)->baseline.dx == 1.0);
        CHECK(glyph_of(snapshot, 7u)->matrix.d == -12.0);
        CHECK(glyph_of(snapshot, 7u)->selection_quad.corner[3].y == 38.0);
        qw_pdf_layout_snapshot_release(snapshot);
    }
    snapshot = NULL;
    status = build_layout("t07_zero_advance.pdf", &snapshot, &trace, NULL,
                          &error);
    CHECK(status == QW_STATUS_OK);
    if (snapshot != NULL) {
        const QwPdfLayoutGlyph *glyph;
        check_invariants(snapshot, &trace);
        check_cluster(snapshot, 0u, 10.0, 20.0, 5.0, 0.0);
        check_cluster(snapshot, 1u, 15.0, 20.0, 0.0, 0.0);
        check_cluster(snapshot, 2u, 15.0, 20.0, 5.0, 0.0);
        glyph = glyph_of(snapshot, 1u);
        CHECK(glyph != NULL);
        if (glyph != NULL) {
            CHECK(glyph->advance.dx == 0.0 && glyph->advance.dy == 0.0);
            CHECK((glyph->flags & QW_PDF_LAYOUT_GLYPH_FLAG_ZERO_ADVANCE) != 0u);
            CHECK(glyph->selection_quad.corner[0].x ==
                  glyph->selection_quad.corner[1].x);
            CHECK(glyph->selection_quad.corner[0].y ==
                  glyph->selection_quad.corner[1].y);
        }
        qw_pdf_layout_snapshot_release(snapshot);
    }
}

static void test_form(void) {
    QwPdfLayoutSnapshot *snapshot = NULL;
    TestTrace trace;
    QwError error;
    int status = build_layout("t07_form.pdf", &snapshot, &trace, NULL, &error);
    CHECK(status == QW_STATUS_OK);
    if (snapshot == NULL) {
        return;
    }
    check_invariants(snapshot, &trace);
    {
        QwPdfLayoutInfo info;
        const QwPdfLayoutScope *root;
        const QwPdfLayoutScope *form;
        const QwPdfLayoutFont *font;
        CHECK(qw_pdf_layout_snapshot_info(snapshot, &info) == QW_STATUS_OK);
        CHECK(info.scope_count == 2u);
        CHECK(info.font_count == 2u);
        root = qw_pdf_layout_scope(snapshot, 0u);
        form = qw_pdf_layout_scope(snapshot, 1u);
        CHECK(root != NULL && root->kind == QW_PDF_LAYOUT_SCOPE_PAGE_CONTENT);
        CHECK(form != NULL &&
              form->kind == QW_PDF_LAYOUT_SCOPE_FORM_XOBJECT);
        CHECK(form != NULL && form->parent == 0u && form->depth == 1u);
        CHECK(form != NULL && NEAR(form->form_matrix.a, 1.0, 1e-9) &&
              NEAR(form->form_matrix.e, 10.0, 1e-9) &&
              NEAR(form->form_matrix.f, 20.0, 1e-9));
        CHECK(form != NULL && strcmp(qw_pdf_layout_scope_name(snapshot, 1u,
                                                               NULL),
                                     "Fm0") == 0);
        font = qw_pdf_layout_font(snapshot, 0u);
        CHECK(font != NULL &&
              strcmp(qw_pdf_layout_font_base_name(snapshot, 0u, NULL),
                     "Helvetica") == 0);
        font = qw_pdf_layout_font(snapshot, 1u);
        CHECK(font != NULL &&
              strcmp(qw_pdf_layout_font_base_name(snapshot, 1u, NULL),
                     "Courier") == 0);
        CHECK(qw_pdf_layout_source(snapshot, 0u)->font == 0u);
        CHECK(qw_pdf_layout_source(snapshot, 1u)->font == 1u);
    }
    check_cluster(snapshot, 0u, 10.0, 100.0, 6.67, 0.0);
    check_cluster(snapshot, 1u, 20.0, 40.0, 14.4, 0.0);
    check_cluster(snapshot, 2u, 34.4, 40.0, 14.4, 0.0);
    CHECK(glyph_of(snapshot, 1u)->matrix.a == 24.0 &&
          glyph_of(snapshot, 1u)->matrix.d == 24.0);
    CHECK(glyph_of(snapshot, 1u)->scope == 1u);
    qw_pdf_layout_snapshot_release(snapshot);
}

static void test_type0_type3(void) {
    QwPdfLayoutSnapshot *snapshot = NULL;
    TestTrace trace;
    QwError error;
    int status = build_layout("t07_type0_w.pdf", &snapshot, &trace, NULL,
                              &error);
    CHECK(status == QW_STATUS_OK);
    if (snapshot != NULL) {
        check_invariants(snapshot, &trace);
        check_cluster(snapshot, 0u, 10.0, 50.0, 6.0, 0.0);
        check_cluster(snapshot, 1u, 16.0, 50.0, 7.0, 0.0);
        check_cluster(snapshot, 2u, 23.0, 50.0, 10.0, 0.0);
        CHECK(glyph_of(snapshot, 0u)->cid == 1u &&
              glyph_of(snapshot, 0u)->gid == 1u);
        CHECK(glyph_of(snapshot, 1u)->cid == 2u &&
              glyph_of(snapshot, 1u)->gid == 2u);
        CHECK(glyph_of(snapshot, 2u)->cid == 3u &&
              glyph_of(snapshot, 2u)->gid == 3u);
        CHECK(nth_event(&trace, QW_PDF_TEXT_TRACE_GLYPH, 0u)->metric_source ==
              QW_PDF_METRIC_W_ARRAY);
        CHECK(nth_event(&trace, QW_PDF_TEXT_TRACE_GLYPH, 1u)->metric_source ==
              QW_PDF_METRIC_W_ARRAY);
        CHECK(nth_event(&trace, QW_PDF_TEXT_TRACE_GLYPH, 2u)->metric_source ==
              QW_PDF_METRIC_DW);
        CHECK(glyph_of(snapshot, 0u)->ink_flags == QW_PDF_LAYOUT_INK_VALID);
        CHECK(nth_event(&trace, QW_PDF_TEXT_TRACE_GLYPH, 0u)->ink_source ==
              QW_PDF_INK_SOURCE_FONT_BBOX);
        CHECK(glyph_of(snapshot, 0u)->unicode_count == 1u);
        CHECK(qw_pdf_layout_unicode(snapshot, glyph_of(snapshot, 0u)->unicode_offset,
                                    1u)[0] == 'A');
        qw_pdf_layout_snapshot_release(snapshot);
    }
    snapshot = NULL;
    status = build_layout("t07_type3.pdf", &snapshot, &trace, NULL, &error);
    CHECK(status == QW_STATUS_OK);
    if (snapshot != NULL) {
        check_invariants(snapshot, &trace);
        check_cluster(snapshot, 0u, 10.0, 40.0, 12.0, 0.0);
        check_cluster(snapshot, 1u, 22.0, 40.0, 14.0, 0.0);
        check_cluster(snapshot, 2u, 36.0, 40.0, 10.0, 0.0);
        CHECK(qw_pdf_layout_font(snapshot, 0u)->kind ==
              QW_PDF_LAYOUT_FONT_TYPE3);
        CHECK(glyph_of(snapshot, 0u)->gid == QW_PDF_LAYOUT_NO_GID);
        CHECK(glyph_of(snapshot, 0u)->ink_flags == QW_PDF_LAYOUT_INK_VALID);
        CHECK(NEAR(glyph_of(snapshot, 0u)->ink_bounds.x0, 10.0, 1e-6));
        CHECK(NEAR(glyph_of(snapshot, 0u)->ink_bounds.y0, 40.0, 1e-6));
        CHECK(NEAR(glyph_of(snapshot, 0u)->ink_bounds.x1, 22.0, 1e-6));
        CHECK(NEAR(glyph_of(snapshot, 0u)->ink_bounds.y1, 54.0, 1e-6));
        CHECK(nth_event(&trace, QW_PDF_TEXT_TRACE_GLYPH, 0u)->ink_source ==
              QW_PDF_INK_SOURCE_TYPE3_BBOX);
        qw_pdf_layout_snapshot_release(snapshot);
    }
}

static void test_robustness(void) {
    QwPdfLayoutSnapshot *snapshot = NULL;
    TestTrace trace;
    QwError error;
    QwReport *report;
    int status;

    /* Missing font resource: traceable fallback, not a silent blank. */
    report = qw_report_create();
    status = build_layout("t07_missing_font.pdf", &snapshot, &trace, report,
                          &error);
    CHECK(status == QW_STATUS_OK);
    CHECK(report != NULL);
    if (report != NULL) {
        size_t index;
        int found = 0;
        for (index = 0u; index < qw_report_warning_count(report); ++index) {
            if (strcmp(qw_report_warning(report, index)->code,
                       QW_PDF_TEXT_WARN_FONT_UNRESOLVED) == 0) {
                found = 1;
            }
        }
        CHECK(found);
        qw_report_destroy(report);
    }
    if (snapshot != NULL) {
        check_invariants(snapshot, &trace);
        check_cluster(snapshot, 0u, 10.0, 10.0, 5.0, 0.0);
        check_cluster(snapshot, 1u, 15.0, 10.0, 5.0, 0.0);
        CHECK(qw_pdf_layout_font(snapshot, 0u)->source ==
              QW_PDF_LAYOUT_FONT_SOURCE_UNRESOLVED);
        CHECK(glyph_of(snapshot, 0u)->gid == QW_PDF_LAYOUT_NO_GID);
        CHECK(glyph_of(snapshot, 0u)->unicode_count == 0u);
        CHECK(glyph_of(snapshot, 0u)->visibility ==
              QW_PDF_LAYOUT_VISIBILITY_UNKNOWN);
        CHECK(glyph_of(snapshot, 0u)->ink_flags == QW_PDF_LAYOUT_INK_UNKNOWN);
        CHECK((glyph_of(snapshot, 0u)->flags &
               QW_PDF_LAYOUT_GLYPH_FLAG_UNMAPPED) != 0u);
        qw_pdf_layout_snapshot_release(snapshot);
    }

    /* Empty page: ERR_EMPTY with the stable pdf/layout/empty token. */
    snapshot = NULL;
    status = build_layout("t07_empty.pdf", &snapshot, &trace, NULL, &error);
    CHECK(status == QW_STATUS_ERR_EMPTY);
    CHECK(snapshot == NULL);
    CHECK(strcmp(error.code, QW_PDF_LAYOUT_ERROR_EMPTY) == 0);

    /* Tr 3 / Tr 7 invisible, Tr 0 visible. */
    snapshot = NULL;
    status = build_layout("t07_invisible.pdf", &snapshot, &trace, NULL,
                          &error);
    CHECK(status == QW_STATUS_OK);
    if (snapshot != NULL) {
        check_invariants(snapshot, &trace);
        check_cluster(snapshot, 0u, 10.0, 20.0, 6.67, 0.0);
        check_cluster(snapshot, 1u, 10.0, 40.0, 6.67, 0.0);
        check_cluster(snapshot, 2u, 10.0, 60.0, 6.67, 0.0);
        CHECK(qw_pdf_layout_cluster(snapshot, 0u)->visibility ==
              QW_PDF_LAYOUT_VISIBILITY_INVISIBLE);
        CHECK(qw_pdf_layout_cluster(snapshot, 1u)->visibility ==
              QW_PDF_LAYOUT_VISIBILITY_VISIBLE);
        CHECK(qw_pdf_layout_cluster(snapshot, 2u)->visibility ==
              QW_PDF_LAYOUT_VISIBILITY_INVISIBLE);
        qw_pdf_layout_snapshot_release(snapshot);
    }

    /* Inline image data between two shows must not disturb the text state. */
    snapshot = NULL;
    status = build_layout("t07_inline_image.pdf", &snapshot, &trace, NULL,
                          &error);
    CHECK(status == QW_STATUS_OK);
    if (snapshot != NULL) {
        check_invariants(snapshot, &trace);
        check_cluster(snapshot, 0u, 10.0, 80.0, 6.67, 0.0);
        check_cluster(snapshot, 1u, 10.0, 40.0, 6.67, 0.0);
        qw_pdf_layout_snapshot_release(snapshot);
    }

    /* Invalid arguments. */
    snapshot = NULL;
    CHECK(qw_pdf_layout_build_page(NULL, NULL, NULL, NULL, NULL, &snapshot,
                                   &error) == QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(qw_pdf_layout_build_page(NULL, NULL, NULL, NULL, NULL, NULL,
                                   &error) == QW_STATUS_ERR_INVALID_ARGUMENT);
}

static void test_embedded(void) {
    QwPdfLayoutSnapshot *snapshot = NULL;
    TestTrace trace;
    QwError error;
    int status;
    const QwPdfLayoutGlyph *glyph;
    QwPdfLayoutMatrix final_tm;

    /* Embedded TrueType (existing fixture, 40pt, Td 4 8, widths 403). */
    status = build_repo("ttf-text.pdf", &snapshot, &trace, &error);
    CHECK(status == QW_STATUS_OK);
    if (snapshot != NULL) {
        check_invariants(snapshot, &trace);
        CHECK(qw_pdf_layout_font(snapshot, 0u)->kind ==
              QW_PDF_LAYOUT_FONT_TRUETYPE);
        CHECK(qw_pdf_layout_font(snapshot, 0u)->source ==
              QW_PDF_LAYOUT_FONT_SOURCE_EMBEDDED);
        check_cluster(snapshot, 0u, 4.0, 8.0, 16.12, 0.0);
        check_cluster(snapshot, 1u, 20.12, 8.0, 16.12, 0.0);
        glyph = glyph_of(snapshot, 0u);
        CHECK(glyph != NULL && glyph->gid != QW_PDF_LAYOUT_NO_GID);
        CHECK(nth_event(&trace, QW_PDF_TEXT_TRACE_GLYPH, 0u)->ink_source ==
              QW_PDF_INK_SOURCE_TTF_OUTLINE);
        CHECK(nth_event(&trace, QW_PDF_TEXT_TRACE_GLYPH, 0u)->metric_source ==
              QW_PDF_METRIC_WIDTHS_SIMPLE);
        qw_pdf_layout_snapshot_release(snapshot);
    }

    /* Embedded CFF: one advance per code (no CFF double advance). */
    snapshot = NULL;
    status = build_repo("cff-text.pdf", &snapshot, &trace, &error);
    CHECK(status == QW_STATUS_OK);
    if (snapshot != NULL) {
        check_invariants(snapshot, &trace);
        CHECK(qw_pdf_layout_font(snapshot, 0u)->embedding ==
              QW_PDF_LAYOUT_FONT_EMBEDDING_EMBEDDED);
        check_cluster(snapshot, 0u, 4.0, 8.0, 34.96, 0.0);
        check_cluster(snapshot, 1u, 38.96, 8.0, 33.88, 0.0);
        glyph = glyph_of(snapshot, 0u);
        CHECK(glyph != NULL && glyph->gid == 1u);
        glyph = glyph_of(snapshot, 1u);
        CHECK(glyph != NULL && glyph->gid == 2u);
        CHECK(nth_event(&trace, QW_PDF_TEXT_TRACE_GLYPH, 0u)->ink_source ==
              QW_PDF_INK_SOURCE_CFF_OUTLINE);
        CHECK(NEAR(nth_event(&trace, QW_PDF_TEXT_TRACE_GLYPH, 0u)
                       ->advance_text, 34.96, 1e-9));
        CHECK(NEAR(nth_event(&trace, QW_PDF_TEXT_TRACE_GLYPH, 1u)
                       ->advance_text, 33.88, 1e-9));
        CHECK(count_events(&trace, QW_PDF_TEXT_TRACE_SHOW_END) == 1u);
        final_tm = nth_event(&trace, QW_PDF_TEXT_TRACE_SHOW_END, 0u)->after;
        CHECK(NEAR(final_tm.a, 1.0, 1e-9) && NEAR(final_tm.b, 0.0, 1e-9) &&
              NEAR(final_tm.c, 0.0, 1e-9) && NEAR(final_tm.d, 1.0, 1e-9) &&
              NEAR(final_tm.e, 72.84, 1e-6) && NEAR(final_tm.f, 8.0, 1e-6));
        qw_pdf_layout_snapshot_release(snapshot);
    }

    /* Existing Type3 fixture (500 width at 40pt, FontBBox ink envelope). */
    snapshot = NULL;
    status = build_repo("type3-glyph.pdf", &snapshot, &trace, &error);
    CHECK(status == QW_STATUS_OK);
    if (snapshot != NULL) {
        check_invariants(snapshot, &trace);
        check_cluster(snapshot, 0u, 4.0, 2.0, 20.0, 0.0);
        CHECK(qw_pdf_layout_font(snapshot, 0u)->kind ==
              QW_PDF_LAYOUT_FONT_TYPE3);
        CHECK(glyph_of(snapshot, 0u)->ink_flags == QW_PDF_LAYOUT_INK_VALID);
        CHECK(nth_event(&trace, QW_PDF_TEXT_TRACE_GLYPH, 0u)->ink_source ==
              QW_PDF_INK_SOURCE_TYPE3_BBOX);
        qw_pdf_layout_snapshot_release(snapshot);
    }

    /* Type 0 Identity-H with /DW 1000 (existing TeX CJK fixture). */
    snapshot = NULL;
    status = build_repo("tex_cjk.pdf", &snapshot, &trace, &error);
    CHECK(status == QW_STATUS_OK);
    if (snapshot != NULL) {
        check_invariants(snapshot, &trace);
        CHECK(qw_pdf_layout_font(snapshot, 0u)->kind ==
              QW_PDF_LAYOUT_FONT_TYPE0_CID);
        check_cluster(snapshot, 0u, 72.0, 700.0, 12.0, 0.0);
        check_cluster(snapshot, 1u, 84.0, 700.0, 12.0, 0.0);
        check_cluster(snapshot, 2u, 96.72, 700.0, 12.0, 0.0);
        CHECK(nth_event(&trace, QW_PDF_TEXT_TRACE_GLYPH, 0u)->metric_source ==
              QW_PDF_METRIC_DW);
        CHECK(glyph_of(snapshot, 0u)->gid == 1u);
        CHECK(glyph_of(snapshot, 0u)->mapping_source ==
              QW_PDF_LAYOUT_MAP_TO_UNICODE);
        qw_pdf_layout_snapshot_release(snapshot);
    }
}

static void test_text_state_unit(void) {
    QwPdfTextState state;
    QwPdfTextState saved;
    QwPdfTextPlacement place;
    QwPdfLayoutMatrix tm;
    QwPdfLayoutMatrix ctm;

    qw_pdf_text_state_init(&state);
    CHECK(state.horizontal_scale == 100.0 && state.font_size == 0.0);
    CHECK(strcmp(qw_pdf_metric_source_name(QW_PDF_METRIC_BASE14), "base14") ==
          0);
    CHECK(strcmp(qw_pdf_metric_source_name(QW_PDF_METRIC_W_ARRAY),
                 "w_array") == 0);
    CHECK(strcmp(qw_pdf_ink_source_name(QW_PDF_INK_SOURCE_TTF_OUTLINE),
                 "ttf_outline") == 0);
    CHECK(strcmp(qw_pdf_ink_source_name(QW_PDF_INK_SOURCE_TYPE3_BBOX),
                 "type3_bbox") == 0);
    CHECK(NEAR(qw_pdf_text_advance_text(500.0, 0, 10.0, 1.0, 2.0, 100.0),
               6.0, 1e-12));
    CHECK(NEAR(qw_pdf_text_advance_text(250.0, 1, 10.0, 1.0, 2.0, 100.0),
               5.5, 1e-12));
    CHECK(NEAR(qw_pdf_text_advance_text(500.0, 0, 10.0, 0.0, 0.0, 200.0),
               10.0, 1e-12));
    CHECK(NEAR(qw_pdf_text_advance_text(500.0, 0, -12.0, 0.0, 0.0, 100.0),
               -6.0, 1e-12));
    CHECK(NEAR(qw_pdf_text_tj_adjust_text(200.0, 10.0, 100.0), -2.0, 1e-12));
    CHECK(NEAR(qw_pdf_text_tj_adjust_text(-500.0, 10.0, 100.0), 5.0, 1e-12));
    CHECK(NEAR(qw_pdf_text_tj_adjust_text(100.0, -12.0, 100.0), 1.2, 1e-12));

    /* Shear + rise placement: Tm [1 .2 .1 1 20 40], 10pt, Ts 5, width 500. */
    tm.a = 1.0;
    tm.b = 0.2;
    tm.c = 0.1;
    tm.d = 1.0;
    tm.e = 20.0;
    tm.f = 40.0;
    ctm.a = 1.0;
    ctm.b = 0.0;
    ctm.c = 0.0;
    ctm.d = 1.0;
    ctm.e = 0.0;
    ctm.f = 0.0;
    qw_pdf_text_place_parts(&tm, &ctm, 10.0, 100.0, 5.0, 5.0, 500.0,
                            &place);
    CHECK(NEAR(place.origin.x, 20.5, 1e-9));
    CHECK(NEAR(place.origin.y, 45.0, 1e-9));
    CHECK(NEAR(place.matrix.a, 10.0, 1e-9));
    CHECK(NEAR(place.matrix.b, 2.0, 1e-9));
    CHECK(NEAR(place.matrix.c, 1.0, 1e-9));
    CHECK(NEAR(place.matrix.d, 10.0, 1e-9));
    CHECK(NEAR(place.matrix.e, 20.5, 1e-9));
    CHECK(NEAR(place.matrix.f, 45.0, 1e-9));
    CHECK(NEAR(place.advance.dx, 5.0, 1e-9));
    CHECK(NEAR(place.advance.dy, 1.0, 1e-9));
    CHECK(NEAR(place.up.dx, 1.0, 1e-9));
    CHECK(NEAR(place.up.dy, 10.0, 1e-9));
    CHECK(NEAR(place.baseline.dx, 1.0 / sqrt(1.04), 1e-9));
    CHECK(NEAR(place.baseline.dy, 0.2 / sqrt(1.04), 1e-9));
    CHECK(NEAR(place.selection_quad.corner[3].x, 21.5, 1e-9));
    CHECK(NEAR(place.selection_quad.corner[3].y, 55.0, 1e-9));

    /* q/Q: state save/restore. */
    qw_pdf_text_state_begin_text(&state);
    qw_pdf_text_state_move_line(&state, 3.0, 4.0);
    qw_pdf_text_state_advance(&state, 5.0);
    qw_pdf_text_state_save(&state, &saved);
    qw_pdf_text_state_advance(&state, 7.0);
    qw_pdf_text_state_restore(&state, &saved);
    CHECK(state.text_matrix.e == 8.0 && state.text_matrix.f == 4.0);
}

int main(void) {
    test_text_state_unit();
    test_base14();
    test_widths_missing();
    test_transforms();
    test_spacing();
    test_negative_and_zero();
    test_form();
    test_type0_type3();
    test_robustness();
    test_embedded();
    if (g_failures != 0) {
        fprintf(stderr, "pdf_horizontal_layout_test: %d failure(s)\n",
                g_failures);
        return 1;
    }
    printf("pdf_horizontal_layout_test: ok\n");
    return 0;
}
