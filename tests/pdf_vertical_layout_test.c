/*
 * T09 vertical writing (WMode 1 / Identity-V / W2 / DW2) K1 layout tests.
 *
 * Fixtures: tests/fixtures/vertical/t09_*.pdf, self-authored minimal PDFs
 * generated deterministically for this suite (no external font,
 * library or table).  Expected values are hand-computed from PDF 32000-1
 * 9.4.4 and 9.7.4.3:
 *   ty = (w1y/1000)*Tfs + Tc (+ Tw only for a single-byte word space),
 *   TJ number: ty = -(number/1000)*Tfs, Tm' = translate(0, ty) x Tm,
 *   Trm = [Tfs*Th 0 0 Tfs 0 Ts] x Tm x CTM,
 *   vertical origin P = (Tm x CTM)(0, Ts), outline origin H = P - Trm*v/1000,
 *   advance = (Tm x CTM).linear*(0, ty), baseline = unit(-(Tm x CTM).linear*(0,1)),
 *   cell quad = [P - cross/2, +advance, +cross, ...], cross = Trm.linear*(w0/1000,0).
 *
 * Also covers the direct formula helpers and the vertical metrics lookup, the
 * mixed horizontal/vertical run, right-to-left columns with authored digit /
 * punctuation order, missing /W2 /DW2 defaults, missing ToUnicode and the
 * page/display mapping of vertical glyph cells on a /Rotate 90, non-zero
 * CropBox, /UserUnit 2 page.
 */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf.h"
#include "pdf_geometry.h"
#include "pdf_horizontal_layout.h"
#include "pdf_text_state.h"
#include "pdf_vertical_layout.h"
#include "pdf_vertical_metrics.h"

#ifndef QW_T09_VERTICAL_DIR
#  define QW_T09_VERTICAL_DIR "tests/fixtures/vertical"
#endif

#define MAX_TRACE 256u
#define EPS 1e-6

static int g_failures;

#define CHECK(cond)                                                             \
    do {                                                                        \
        if (!(cond)) {                                                          \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);     \
            g_failures++;                                                       \
        }                                                                       \
    } while (0)

#define NEAR(a, b) (fabs((a) - (b)) <= EPS)

typedef struct TestTrace {
    QwPdfTextTraceEvent events[MAX_TRACE];
    size_t count;
} TestTrace;

static void trace_cb(void *user, const QwPdfTextTraceEvent *event) {
    TestTrace *trace = (TestTrace *)user;
    if (trace->count < MAX_TRACE) {
        trace->events[trace->count] = *event;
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
        fclose(file);
        free(data);
        return NULL;
    }
    data[length] = 0u;
    fclose(file);
    *out_size = (size_t)length;
    return data;
}

static int build_file(const char *name, QwPdfLayoutSnapshot **out_snapshot,
                      TestTrace *trace, QwReport *report, QwError *error) {
    char path[1024];
    unsigned char *data;
    size_t data_size = 0u;
    QwArena *arena;
    QwLimits limits;
    QwSource source;
    QwPdfDocument *document = NULL;
    const QwPdfPage *page;
    QwPdfLayoutBuildOptions options;
    int status;
    QwError local_error;

    *out_snapshot = NULL;
    memset(trace, 0, sizeof(*trace));
    if (snprintf(path, sizeof(path), "%s/%s", QW_T09_VERTICAL_DIR, name) <= 0) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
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
    if (qw_pdf_open_ex(&source, &limits, 0, NULL, 0, arena, &document, NULL) !=
        QW_STATUS_OK) {
        fprintf(stderr, "cannot open %s\n", path);
        qw_source_close(&source);
        qw_arena_destroy(arena);
        free(data);
        return QW_STATUS_ERR_FORMAT;
    }
    page = qw_pdf_page(document, 0u);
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
    return status;
}

/* ---------------------------------------------------------- expectations */

typedef struct ExpCluster {
    QwPdfLayoutWritingMode mode;
    QwPdfLayoutDirection direction;
    uint32_t cp; /* non-zero: one Unicode scalar; zero: none */
    double origin[2];
    double vertical_origin[2];
    double advance[2];
    double baseline[2];
    double matrix[6];
    double quad[4][2];
    double ink[4]; /* valid only when ink_valid */
    int ink_valid;
    double advance_text;
    double w1y;
    double v1x;
    double v1y;
    QwPdfVerticalMetricSource vsource;
    int v1x_from_width;
    int is_vertical;
    int unmapped;
} ExpCluster;

#define MODE_H QW_PDF_LAYOUT_WRITING_HORIZONTAL
#define MODE_V QW_PDF_LAYOUT_WRITING_VERTICAL
#define DIR_LTR QW_PDF_LAYOUT_DIRECTION_LTR
#define DIR_TTB QW_PDF_LAYOUT_DIRECTION_TTB
#define DIR_BTT QW_PDF_LAYOUT_DIRECTION_BTT
#define VSRC_NONE QW_PDF_VERTICAL_METRIC_NONE
#define VSRC_W2 QW_PDF_VERTICAL_METRIC_W2_ARRAY
#define VSRC_DW2 QW_PDF_VERTICAL_METRIC_DW2

static const ExpCluster kMetrics[] = {
    {MODE_V, DIR_TTB, 0x4E2DU, {90, 682}, {100, 700}, {0, -20}, {0, -1}, {20, 0, 0, 20, 90, 682}, {{90, 700}, {90, 680}, {110, 680}, {110, 700}}, {90, 679.6, 110, 699.6}, 1, -20.0, -1100.0, 500.0, 900.0, VSRC_DW2, 1, 1, 0},
    {MODE_V, DIR_TTB, 0x6587U, {90.4, 662.8}, {100, 680}, {0, -17}, {0, -1}, {20, 0, 0, 20, 90.4, 662.8}, {{90, 680}, {90, 663}, {110, 663}, {110, 680}}, {90.4, 660.4, 110.4, 680.4}, 1, -17.0, -950.0, 480.0, 860.0, VSRC_W2, 0, 1, 0},
    {MODE_V, DIR_TTB, 0x4E00U, {90.4, 645.8}, {100, 663}, {0, -17}, {0, -1}, {20, 0, 0, 20, 90.4, 645.8}, {{95, 663}, {95, 646}, {105, 646}, {105, 663}}, {90.4, 643.4, 110.4, 663.4}, 1, -17.0, -950.0, 480.0, 860.0, VSRC_W2, 0, 1, 0},
    {MODE_V, DIR_TTB, 0x0031U, {94, 628}, {100, 646}, {0, -14}, {0, -1}, {20, 0, 0, 20, 94, 628}, {{96, 646}, {96, 632}, {104, 632}, {104, 646}}, {94, 625.6, 114, 645.6}, 1, -14.0, -800.0, 300.0, 900.0, VSRC_W2, 0, 1, 0},
    {MODE_V, DIR_TTB, 0x0032U, {90, 614.4}, {100, 632}, {0, -22}, {0, -1}, {20, 0, 0, 20, 90, 614.4}, {{96, 632}, {96, 610}, {104, 610}, {104, 632}}, {90, 612, 110, 632}, 1, -22.0, -1200.0, 500.0, 880.0, VSRC_W2, 0, 1, 0},
    {MODE_V, DIR_TTB, 0x3001U, {95, 592}, {100, 610}, {0, -20}, {0, -1}, {20, 0, 0, 20, 95, 592}, {{95, 610}, {95, 590}, {105, 590}, {105, 610}}, {95, 589.6, 115, 609.6}, 1, -20.0, -1100.0, 250.0, 900.0, VSRC_DW2, 1, 1, 0},
};

static const ExpCluster kMixed[] = {
    {MODE_H, DIR_LTR, 0x0041U, {40, 700}, {0, 0}, {12, 0}, {1, 0}, {12, 0, 0, 12, 40, 700}, {{40, 700}, {52, 700}, {52, 712}, {40, 712}}, {40, 698.56, 52, 710.56}, 1, 12.0, 0.0, 0.0, 0.0, VSRC_NONE, 0, 0, 0},
    {MODE_H, DIR_LTR, 0x0042U, {52, 700}, {0, 0}, {12, 0}, {1, 0}, {12, 0, 0, 12, 52, 700}, {{52, 700}, {64, 700}, {64, 712}, {52, 712}}, {52, 698.56, 64, 710.56}, 1, 12.0, 0.0, 0.0, 0.0, VSRC_NONE, 0, 0, 0},
    {MODE_V, DIR_TTB, 0x4E2DU, {90, 682}, {100, 700}, {0, -22}, {0, -1}, {20, 0, 0, 20, 90, 682}, {{90, 700}, {90, 678}, {110, 678}, {110, 700}}, {90, 679.6, 110, 699.6}, 1, -22.0, -1100.0, 500.0, 900.0, VSRC_DW2, 1, 1, 0},
    {MODE_V, DIR_TTB, 0x6587U, {90.4, 660.8}, {100, 678}, {0, -19}, {0, -1}, {20, 0, 0, 20, 90.4, 660.8}, {{90, 678}, {90, 659}, {110, 659}, {110, 678}}, {90.4, 658.4, 110.4, 678.4}, 1, -19.0, -950.0, 480.0, 860.0, VSRC_W2, 0, 1, 0},
    {MODE_V, DIR_TTB, 0x4E00U, {90.4, 651.8}, {100, 669}, {0, -19}, {0, -1}, {20, 0, 0, 20, 90.4, 651.8}, {{95, 669}, {95, 650}, {105, 650}, {105, 669}}, {90.4, 649.4, 110.4, 669.4}, 1, -19.0, -950.0, 480.0, 860.0, VSRC_W2, 0, 1, 0},
    {MODE_V, DIR_TTB, 0x0031U, {94, 632}, {100, 650}, {0, -16}, {0, -1}, {20, 0, 0, 20, 94, 632}, {{96, 650}, {96, 634}, {104, 634}, {104, 650}}, {94, 629.6, 114, 649.6}, 1, -16.0, -800.0, 300.0, 900.0, VSRC_W2, 0, 1, 0},
};

static const ExpCluster kState[] = {
    {MODE_V, DIR_TTB, 0x4E2DU, {90, 691}, {100, 700}, {0, -10}, {0, -1}, {20, 0, 0, 10, 90, 691}, {{90, 700}, {90, 690}, {110, 690}, {110, 700}}, {90, 689.8, 110, 699.8}, 1, -10.0, -1100.0, 500.0, 900.0, VSRC_DW2, 1, 1, 0},
    {MODE_V, DIR_TTB, 0x4E2DU, {129, 595}, {120, 600}, {11, 0}, {1, 0}, {0, 10, -10, 0, 129, 595}, {{120, 595}, {131, 595}, {131, 605}, {120, 605}}, {120.2, 595, 130.2, 605}, 1, -11.0, -1100.0, 500.0, 900.0, VSRC_DW2, 1, 1, 0},
    {MODE_V, DIR_TTB, 0x4E2DU, {155, 591}, {150, 600}, {0, -11}, {0, -1}, {-10, 0, 0, 10, 155, 591}, {{155, 600}, {155, 589}, {145, 589}, {145, 600}}, {145, 589.8, 155, 599.8}, 1, -11.0, -1100.0, 500.0, 900.0, VSRC_DW2, 1, 1, 0},
    {MODE_V, DIR_TTB, 0x4E2DU, {45, 296}, {50, 305}, {0, -11}, {0, -1}, {10, 0, 0, 10, 45, 296}, {{45, 305}, {45, 294}, {55, 294}, {55, 305}}, {45, 294.8, 55, 304.8}, 1, -11.0, -1100.0, 500.0, 900.0, VSRC_DW2, 1, 1, 0},
};

static const ExpCluster kColumns[] = {
    {MODE_V, DIR_TTB, 0x4E2DU, {210, 702}, {220, 720}, {0, -22}, {0, -1}, {20, 0, 0, 20, 210, 702}, {{210, 720}, {210, 698}, {230, 698}, {230, 720}}, {210, 699.6, 230, 719.6}, 1, -22.0, -1100.0, 500.0, 900.0, VSRC_DW2, 1, 1, 0},
    {MODE_V, DIR_TTB, 0x6587U, {210.4, 680.8}, {220, 698}, {0, -19}, {0, -1}, {20, 0, 0, 20, 210.4, 680.8}, {{210, 698}, {210, 679}, {230, 679}, {230, 698}}, {210.4, 678.4, 230.4, 698.4}, 1, -19.0, -950.0, 480.0, 860.0, VSRC_W2, 0, 1, 0},
    {MODE_V, DIR_TTB, 0x4E00U, {210.4, 661.8}, {220, 679}, {0, -19}, {0, -1}, {20, 0, 0, 20, 210.4, 661.8}, {{215, 679}, {215, 660}, {225, 660}, {225, 679}}, {210.4, 659.4, 230.4, 679.4}, 1, -19.0, -950.0, 480.0, 860.0, VSRC_W2, 0, 1, 0},
    {MODE_V, DIR_TTB, 0x0031U, {114, 702}, {120, 720}, {0, -16}, {0, -1}, {20, 0, 0, 20, 114, 702}, {{116, 720}, {116, 704}, {124, 704}, {124, 720}}, {114, 699.6, 134, 719.6}, 1, -16.0, -800.0, 300.0, 900.0, VSRC_W2, 0, 1, 0},
    {MODE_V, DIR_TTB, 0x0032U, {110, 686.4}, {120, 704}, {0, -24}, {0, -1}, {20, 0, 0, 20, 110, 686.4}, {{116, 704}, {116, 680}, {124, 680}, {124, 704}}, {110, 684, 130, 704}, 1, -24.0, -1200.0, 500.0, 880.0, VSRC_W2, 0, 1, 0},
    {MODE_V, DIR_TTB, 0x3001U, {115, 662}, {120, 680}, {0, -22}, {0, -1}, {20, 0, 0, 20, 115, 662}, {{115, 680}, {115, 658}, {125, 658}, {125, 680}}, {115, 659.6, 135, 679.6}, 1, -22.0, -1100.0, 250.0, 900.0, VSRC_DW2, 1, 1, 0},
    {MODE_V, DIR_TTB, 0x0031U, {114, 640}, {120, 658}, {0, -16}, {0, -1}, {20, 0, 0, 20, 114, 640}, {{116, 658}, {116, 642}, {124, 642}, {124, 658}}, {114, 637.6, 134, 657.6}, 1, -16.0, -800.0, 300.0, 900.0, VSRC_W2, 0, 1, 0},
    {MODE_V, DIR_TTB, 0x0032U, {110, 624.4}, {120, 642}, {0, -24}, {0, -1}, {20, 0, 0, 20, 110, 624.4}, {{116, 642}, {116, 618}, {124, 618}, {124, 642}}, {110, 622, 130, 642}, 1, -24.0, -1200.0, 500.0, 880.0, VSRC_W2, 0, 1, 0},
};

static const ExpCluster kDefaults[] = {
    {MODE_V, DIR_TTB, 0x0058U, {45, 91.2}, {50, 100}, {0, -10}, {0, -1}, {10, 0, 0, 10, 45, 91.2}, {{45, 100}, {45, 90}, {55, 90}, {55, 100}}, {0, 0, 0, 0}, 0, -10.0, -1000.0, 500.0, 880.0, VSRC_DW2, 1, 1, 0},
};

static const ExpCluster kNoToUnicode[] = {
    {MODE_V, DIR_TTB, 0U, {90, 682}, {100, 700}, {0, -22}, {0, -1}, {20, 0, 0, 20, 90, 682}, {{90, 700}, {90, 678}, {110, 678}, {110, 700}}, {90, 679.6, 110, 699.6}, 1, -22.0, -1100.0, 500.0, 900.0, VSRC_DW2, 1, 1, 0},
    {MODE_V, DIR_TTB, 0U, {90.4, 660.8}, {100, 678}, {0, -19}, {0, -1}, {20, 0, 0, 20, 90.4, 660.8}, {{90, 678}, {90, 659}, {110, 659}, {110, 678}}, {90.4, 658.4, 110.4, 678.4}, 1, -19.0, -950.0, 480.0, 860.0, VSRC_W2, 0, 1, 0},
};

static const ExpCluster kRotated[] = {
    {MODE_V, DIR_TTB, 0x4E2DU, {140, 332}, {150, 350}, {0, -22}, {0, -1}, {20, 0, 0, 20, 140, 332}, {{140, 350}, {140, 328}, {160, 328}, {160, 350}}, {140, 329.6, 160, 349.6}, 1, -22.0, -1100.0, 500.0, 900.0, VSRC_DW2, 1, 1, 0},
    {MODE_V, DIR_TTB, 0x6587U, {140.4, 310.8}, {150, 328}, {0, -19}, {0, -1}, {20, 0, 0, 20, 140.4, 310.8}, {{140, 328}, {140, 309}, {160, 309}, {160, 328}}, {140.4, 308.4, 160.4, 328.4}, 1, -19.0, -950.0, 480.0, 860.0, VSRC_W2, 0, 1, 0},
};

/* ------------------------------------------------------------- checkers */

static void check_cluster(const QwPdfLayoutSnapshot *snap, unsigned index,
                          const ExpCluster *exp) {
    const QwPdfLayoutCluster *cluster = qw_pdf_layout_cluster(snap, index);
    const QwPdfLayoutGlyph *glyph;
    const QwPdfLayoutSourceChar *source;
    unsigned corner;

    CHECK(cluster != NULL);
    if (cluster == NULL) {
        return;
    }
    CHECK(cluster->writing_mode == exp->mode);
    CHECK(cluster->direction == exp->direction);
    if (exp->is_vertical) {
        CHECK((cluster->flags & QW_PDF_LAYOUT_CLUSTER_FLAG_VERTICAL) != 0u);
    } else {
        CHECK((cluster->flags & QW_PDF_LAYOUT_CLUSTER_FLAG_VERTICAL) == 0u);
    }
    CHECK(cluster->source_count == 1u);
    CHECK(cluster->glyph_count == 1u);
    source = qw_pdf_layout_source(snap, cluster->source_first);
    CHECK(source != NULL);
    if (source == NULL) {
        return;
    }
    CHECK(source->unicode_count == (exp->cp != 0u ? 1u : 0u));
    if (exp->cp != 0u) {
        const uint32_t *u = qw_pdf_layout_unicode(snap, source->unicode_offset,
                                                  source->unicode_count);
        CHECK(u != NULL && u[0] == exp->cp);
    }
    if (exp->unmapped) {
        CHECK((source->flags & QW_PDF_LAYOUT_SOURCE_FLAG_UNMAPPED) != 0u);
        CHECK(source->mapping_source == QW_PDF_LAYOUT_MAP_NONE);
        CHECK(source->confidence == QW_PDF_LAYOUT_CONFIDENCE_UNKNOWN);
    }
    glyph = qw_pdf_layout_glyph(snap, cluster->glyph_first);
    CHECK(glyph != NULL);
    if (glyph == NULL) {
        return;
    }
    CHECK(glyph->writing_mode == exp->mode);
    CHECK(glyph->direction == exp->direction);
    CHECK(NEAR(glyph->matrix.a, exp->matrix[0]));
    CHECK(NEAR(glyph->matrix.b, exp->matrix[1]));
    CHECK(NEAR(glyph->matrix.c, exp->matrix[2]));
    CHECK(NEAR(glyph->matrix.d, exp->matrix[3]));
    CHECK(NEAR(glyph->matrix.e, exp->matrix[4]));
    CHECK(NEAR(glyph->matrix.f, exp->matrix[5]));
    CHECK(NEAR(glyph->origin.x, exp->origin[0]));
    CHECK(NEAR(glyph->origin.y, exp->origin[1]));
    CHECK(NEAR(glyph->baseline.dx, exp->baseline[0]));
    CHECK(NEAR(glyph->baseline.dy, exp->baseline[1]));
    CHECK(NEAR(glyph->advance.dx, exp->advance[0]));
    CHECK(NEAR(glyph->advance.dy, exp->advance[1]));
    for (corner = 0u; corner < 4u; ++corner) {
        CHECK(NEAR(glyph->selection_quad.corner[corner].x,
                   exp->quad[corner][0]));
        CHECK(NEAR(glyph->selection_quad.corner[corner].y,
                   exp->quad[corner][1]));
        CHECK(NEAR(cluster->selection_quad.corner[corner].x,
                   exp->quad[corner][0]));
        CHECK(NEAR(cluster->selection_quad.corner[corner].y,
                   exp->quad[corner][1]));
    }
    CHECK(NEAR(cluster->origin.x, exp->origin[0]));
    CHECK(NEAR(cluster->origin.y, exp->origin[1]));
    CHECK(NEAR(cluster->advance.dx, exp->advance[0]));
    CHECK(NEAR(cluster->advance.dy, exp->advance[1]));
    if (exp->ink_valid) {
        CHECK(glyph->ink_flags == QW_PDF_LAYOUT_INK_VALID);
        CHECK(NEAR(glyph->ink_bounds.x0, exp->ink[0]));
        CHECK(NEAR(glyph->ink_bounds.y0, exp->ink[1]));
        CHECK(NEAR(glyph->ink_bounds.x1, exp->ink[2]));
        CHECK(NEAR(glyph->ink_bounds.y1, exp->ink[3]));
    } else {
        CHECK(glyph->ink_flags == QW_PDF_LAYOUT_INK_UNKNOWN);
        CHECK(glyph->ink_bounds.x0 == 0.0 && glyph->ink_bounds.y0 == 0.0 &&
              glyph->ink_bounds.x1 == 0.0 && glyph->ink_bounds.y1 == 0.0);
    }
    CHECK(glyph->visibility == QW_PDF_LAYOUT_VISIBILITY_VISIBLE);
}

static void check_clusters(const QwPdfLayoutSnapshot *snap,
                           const ExpCluster *exp, unsigned count) {
    unsigned index;
    QwPdfLayoutInfo info;
    memset(&info, 0, sizeof(info));
    CHECK(qw_pdf_layout_snapshot_info(snap, &info) == QW_STATUS_OK);
    CHECK(info.cluster_count == count);
    CHECK(info.glyph_count == count);
    CHECK(info.source_count == count);
    for (index = 0u; index < count; ++index) {
        check_cluster(snap, index, &exp[index]);
    }
}

static int mat_near(const QwPdfLayoutMatrix *m, const double v[6]) {
    return NEAR(m->a, v[0]) && NEAR(m->b, v[1]) && NEAR(m->c, v[2]) &&
           NEAR(m->d, v[3]) && NEAR(m->e, v[4]) && NEAR(m->f, v[5]);
}

static int mat_is_identity(const QwPdfLayoutMatrix *m) {
    static const double identity[6] = {1, 0, 0, 1, 0, 0};
    return mat_near(m, identity);
}

static void check_trace(const TestTrace *trace,
                        const QwPdfLayoutSnapshot *snap,
                        const ExpCluster *exp, unsigned count,
                        int tj_vertical, const char *label) {
    double tm[6] = {1, 0, 0, 1, 0, 0};
    double show_start[6] = {1, 0, 0, 1, 0, 0};
    unsigned glyph_index = 0u;
    unsigned seen_begin = 0u;
    unsigned seen_end = 0u;
    unsigned seen_tj = 0u;
    size_t index;

    for (index = 0u; index < trace->count; ++index) {
        const QwPdfTextTraceEvent *ev = &trace->events[index];
        if (ev->kind == QW_PDF_TEXT_TRACE_SHOW_BEGIN) {
            /* BT resets Tm to identity without a trace event; accept either
             * the tracked Tm or the identity matrix right after BT. */
            CHECK(mat_near(&ev->before, tm) || mat_is_identity(&ev->before));
            tm[0] = ev->before.a;
            tm[1] = ev->before.b;
            tm[2] = ev->before.c;
            tm[3] = ev->before.d;
            tm[4] = ev->before.e;
            tm[5] = ev->before.f;
            memcpy(show_start, tm, sizeof(tm));
            seen_begin++;
        } else if (ev->kind == QW_PDF_TEXT_TRACE_SHOW_END) {
            CHECK(NEAR(ev->before.e, show_start[4]) &&
                  NEAR(ev->before.f, show_start[5]));
            CHECK(NEAR(ev->after.a, tm[0]) && NEAR(ev->after.b, tm[1]) &&
                  NEAR(ev->after.c, tm[2]) && NEAR(ev->after.d, tm[3]) &&
                  NEAR(ev->after.e, tm[4]) && NEAR(ev->after.f, tm[5]));
            seen_end++;
        } else if (ev->kind == QW_PDF_TEXT_TRACE_LINE) {
            CHECK(mat_near(&ev->before, tm) || mat_is_identity(&ev->before));
            tm[0] = ev->after.a;
            tm[1] = ev->after.b;
            tm[2] = ev->after.c;
            tm[3] = ev->after.d;
            tm[4] = ev->after.e;
            tm[5] = ev->after.f;
        } else if (ev->kind == QW_PDF_TEXT_TRACE_GLYPH) {
            const ExpCluster *e;
            double next[6];
            const QwPdfLayoutCluster *cluster;
            double c[6];
            CHECK(glyph_index < count);
            if (glyph_index >= count) {
                break;
            }
            e = &exp[glyph_index];
            CHECK(NEAR(ev->before.a, tm[0]) &&
                  NEAR(ev->before.b, tm[1]) &&
                  NEAR(ev->before.c, tm[2]) &&
                  NEAR(ev->before.d, tm[3]) &&
                  NEAR(ev->before.e, tm[4]) &&
                  NEAR(ev->before.f, tm[5]));
            next[0] = tm[0]; next[1] = tm[1]; next[2] = tm[2];
            next[3] = tm[3];
            if (e->is_vertical) {
                next[4] = tm[4] + tm[2] * ev->advance_text;
                next[5] = tm[5] + tm[3] * ev->advance_text;
                CHECK(NEAR(ev->vertical_origin_x, e->vertical_origin[0]));
                CHECK(NEAR(ev->vertical_origin_y, e->vertical_origin[1]));
                CHECK(NEAR(ev->origin.x, e->vertical_origin[0]));
                CHECK(NEAR(ev->origin.y, e->vertical_origin[1]));
                CHECK(NEAR(ev->vertical_w1y, e->w1y));
                CHECK(NEAR(ev->vertical_v1x, e->v1x));
                CHECK(NEAR(ev->vertical_v1y, e->v1y));
                CHECK(ev->vertical_metric_source == (uint32_t)e->vsource);
                CHECK(ev->vertical_v1x_from_width ==
                      (uint32_t)e->v1x_from_width);
            } else {
                next[4] = tm[4] + tm[0] * ev->advance_text;
                next[5] = tm[5] + tm[1] * ev->advance_text;
                CHECK(NEAR(ev->origin.x, e->origin[0]));
                CHECK(NEAR(ev->origin.y, e->origin[1]));
                CHECK(ev->vertical_metric_source == 0u);
                CHECK(ev->vertical_w1y == 0.0 && ev->vertical_v1x == 0.0 &&
                      ev->vertical_v1y == 0.0);
            }
            CHECK(NEAR(ev->advance.dx, e->advance[0]));
            CHECK(NEAR(ev->advance.dy, e->advance[1]));
            CHECK(NEAR(ev->advance_text, e->advance_text));
            CHECK(NEAR(ev->after.a, next[0]) && NEAR(ev->after.b, next[1]) &&
                  NEAR(ev->after.c, next[2]) && NEAR(ev->after.d, next[3]) &&
                  NEAR(ev->after.e, next[4]) && NEAR(ev->after.f, next[5]));
            /* The trace origin is the pen: c = before x ctm applied to (0,rise). */
            c[0] = ev->before.a;
            c[1] = ev->before.b;
            c[2] = ev->before.c;
            c[3] = ev->before.d;
            c[4] = ev->before.e;
            c[5] = ev->before.f;
            {
                double px = c[2] * ev->rise + c[4];
                double py = c[3] * ev->rise + c[5];
                CHECK(NEAR(ev->origin.x, px));
                CHECK(NEAR(ev->origin.y, py));
            }
            memcpy(tm, next, sizeof(tm));
            cluster = qw_pdf_layout_cluster(snap, glyph_index);
            CHECK(cluster != NULL);
            if (cluster != NULL) {
                if (e->is_vertical) {
                    CHECK(NEAR(cluster->origin.x, e->origin[0]));
                    CHECK(NEAR(cluster->origin.y, e->origin[1]));
                } else {
                    CHECK(NEAR(cluster->origin.x, ev->origin.x));
                    CHECK(NEAR(cluster->origin.y, ev->origin.y));
                }
                CHECK(NEAR(cluster->advance.dx, ev->advance.dx));
                CHECK(NEAR(cluster->advance.dy, ev->advance.dy));
            }
            glyph_index++;
        } else if (ev->kind == QW_PDF_TEXT_TRACE_TJ_ADJUST) {
            double next[6];
            CHECK(NEAR(ev->before.a, tm[0]) &&
                  NEAR(ev->before.b, tm[1]) &&
                  NEAR(ev->before.c, tm[2]) &&
                  NEAR(ev->before.d, tm[3]) &&
                  NEAR(ev->before.e, tm[4]) &&
                  NEAR(ev->before.f, tm[5]));
            next[0] = tm[0]; next[1] = tm[1]; next[2] = tm[2];
            next[3] = tm[3];
            if (tj_vertical) {
                next[4] = tm[4] + tm[2] * ev->advance_text;
                next[5] = tm[5] + tm[3] * ev->advance_text;
                CHECK(NEAR(ev->advance.dx, tm[2] * ev->advance_text));
                CHECK(NEAR(ev->advance.dy, tm[3] * ev->advance_text));
            } else {
                next[4] = tm[4] + tm[0] * ev->advance_text;
                next[5] = tm[5] + tm[1] * ev->advance_text;
            }
            CHECK(NEAR(ev->after.a, next[0]) && NEAR(ev->after.b, next[1]) &&
                  NEAR(ev->after.c, next[2]) && NEAR(ev->after.d, next[3]) &&
                  NEAR(ev->after.e, next[4]) && NEAR(ev->after.f, next[5]));
            memcpy(tm, next, sizeof(tm));
            seen_tj++;
        }
    }
    CHECK(glyph_index == count);
    CHECK(seen_begin >= 1u);
    CHECK(seen_end == seen_begin);
    if (tj_vertical) {
        CHECK(seen_tj == 1u);
    }
    (void)label;
}

static void report_has_no_warnings(QwReport *report, const char *label) {
    size_t index;
    size_t count = qw_report_warning_count(report);
    if (count != 0u) {
        fprintf(stderr, "unexpected warnings for %s:\n", label);
        for (index = 0u; index < count; ++index) {
            const QwWarning *warning = qw_report_warning(report, index);
            fprintf(stderr, "  %s: %s\n", warning->code, warning->message);
        }
    }
    CHECK(count == 0u);
}

static void test_fixture(const char *file, const ExpCluster *exp,
                         unsigned count, int tj_vertical) {
    QwPdfLayoutSnapshot *snapshot = NULL;
    TestTrace trace;
    QwReport *report = qw_report_create();
    QwError error;
    int status;
    CHECK(report != NULL);
    if (report == NULL) {
        return;
    }
    qw_error_clear(&error);
    status = build_file(file, &snapshot, &trace, report, &error);
    CHECK(status == QW_STATUS_OK);
    if (status == QW_STATUS_OK && snapshot != NULL) {
        check_clusters(snapshot, exp, count);
        check_trace(&trace, snapshot, exp, count, tj_vertical, file);
        CHECK(qw_pdf_layout_snapshot_validate(snapshot, &error) ==
              QW_STATUS_OK);
    } else {
        fprintf(stderr, "build %s failed: %s (%s)\n", file, error.code,
                error.message);
    }
    report_has_no_warnings(report, file);
    qw_pdf_layout_snapshot_destroy(&snapshot);
    qw_report_destroy(report);
}

/* --------------------------------------------------------- direct helpers */

static void test_formula_helpers(void) {
    /* ty = (w1y/1000)*Tfs + Tc (+ Tw only for single-byte word space); no Th. */
    CHECK(NEAR(qw_pdf_text_advance_vertical_text(-1000.0, 0, 10.0, 1.0, 5.0),
               -9.0));
    CHECK(NEAR(qw_pdf_text_advance_vertical_text(-1000.0, 1, 10.0, 1.0, 5.0),
               -4.0));
    CHECK(NEAR(qw_pdf_text_advance_vertical_text(0.0, 0, 10.0, 0.0, 0.0),
               0.0));
    CHECK(NEAR(qw_pdf_text_advance_vertical_text(-500.0, 0, 20.0, -2.0, 0.0),
               -12.0));
    CHECK(NEAR(qw_pdf_text_tj_adjust_vertical_text(500.0, 10.0), -5.0));
    CHECK(NEAR(qw_pdf_text_tj_adjust_vertical_text(-250.0, 12.0), 3.0));

    {
        QwPdfTextState state;
        qw_pdf_text_state_init(&state);
        state.font_size = 10.0;
        state.horizontal_scale = 200.0;
        state.text_matrix.a = 0.0;
        state.text_matrix.b = 1.0;
        state.text_matrix.c = -1.0;
        state.text_matrix.d = 0.0;
        state.text_matrix.e = 20.0;
        state.text_matrix.f = 30.0;
        qw_pdf_text_state_advance_vertical(&state, -7.0);
        /* translate(0,ty) x Tm: e += ty*c, f += ty*d (c=-1,d=0). */
        CHECK(NEAR(state.text_matrix.e, 27.0));
        CHECK(NEAR(state.text_matrix.f, 30.0));
        CHECK(NEAR(state.text_matrix.a, 0.0));
        CHECK(NEAR(state.text_matrix.d, 0.0));
    }

    {
        /* Negative font size: ty > 0, advance runs upwards, direction BTT. */
        QwPdfTextState state;
        QwPdfVerticalGlyphMetric metric;
        QwPdfVerticalPlacement place;
        qw_pdf_text_state_init(&state);
        state.font_size = -10.0;
        state.horizontal_scale = 100.0;
        state.text_matrix.e = 50.0;
        state.text_matrix.f = 100.0;
        memset(&metric, 0, sizeof(metric));
        metric.w1y = -1000.0;
        metric.v1x = 500.0;
        metric.v1y = 880.0;
        metric.source = QW_PDF_VERTICAL_METRIC_DW2;
        metric.v1x_from_width = 1;
        qw_pdf_vertical_place(&state, 1000.0, 0, &metric, &place);
        CHECK(place.direction == QW_PDF_LAYOUT_DIRECTION_BTT);
        CHECK(NEAR(place.placement.advance.dx, 0.0));
        CHECK(NEAR(place.placement.advance.dy, 10.0));
        CHECK(NEAR(place.placement.origin.x, 55.0));
        CHECK(NEAR(place.placement.origin.y, 108.8));
        CHECK(NEAR(place.placement.baseline.dx, 0.0));
        CHECK(NEAR(place.placement.baseline.dy, -1.0));
        CHECK(NEAR(place.placement.selection_quad.corner[0].x, 55.0));
        CHECK(NEAR(place.placement.selection_quad.corner[0].y, 100.0));
        CHECK(NEAR(place.placement.selection_quad.corner[1].y, 110.0));
    }

    {
        /* Degenerate text matrix: baseline falls back to CTM y axis/(0,-1). */
        QwPdfTextState state;
        QwPdfVerticalGlyphMetric metric;
        QwPdfVerticalPlacement place;
        qw_pdf_text_state_init(&state);
        state.font_size = 10.0;
        state.text_matrix.a = 0.0;
        state.text_matrix.b = 0.0;
        state.text_matrix.c = 0.0;
        state.text_matrix.d = 0.0;
        memset(&metric, 0, sizeof(metric));
        metric.w1y = -1000.0;
        metric.v1x = 500.0;
        metric.v1y = 880.0;
        qw_pdf_vertical_place(&state, 1000.0, 0, &metric, &place);
        CHECK(NEAR(place.placement.baseline.dx, 0.0));
        CHECK(NEAR(place.placement.baseline.dy, -1.0));
        CHECK(NEAR(place.placement.advance.dx, 0.0));
        CHECK(NEAR(place.placement.advance.dy, 0.0));
        CHECK(place.direction == QW_PDF_LAYOUT_DIRECTION_TTB);
    }
}

static void test_metric_lookup(void) {
    QwPdfW2Entry entries[2];
    QwPdfVerticalMetrics metrics;
    QwPdfVerticalGlyphMetric out;

    memset(&metrics, 0, sizeof(metrics));
    metrics.is_type0 = 1;
    metrics.dw2_v1y = 920.0;
    metrics.dw2_w1y = -1050.0;
    entries[0].first = 10u;
    entries[0].last = 12u;
    entries[0].w1y = -900.0;
    entries[0].v1x = 450.0;
    entries[0].v1y = 850.0;
    entries[1].first = 20u;
    entries[1].last = 20u;
    entries[1].w1y = -1100.0;
    entries[1].v1x = 200.0;
    entries[1].v1y = 910.0;
    metrics.w2_entries = entries;
    metrics.w2_count = 2u;

    qw_pdf_vertical_metric_lookup(&metrics, 11u, 0u, 800.0, &out);
    CHECK(out.source == QW_PDF_VERTICAL_METRIC_W2_ARRAY);
    CHECK(NEAR(out.w1y, -900.0) && NEAR(out.v1x, 450.0) &&
          NEAR(out.v1y, 850.0));
    CHECK(out.v1x_from_width == 0);

    qw_pdf_vertical_metric_lookup(&metrics, 20u, 0u, 1000.0, &out);
    CHECK(out.source == QW_PDF_VERTICAL_METRIC_W2_ARRAY);
    CHECK(NEAR(out.w1y, -1100.0) && NEAR(out.v1x, 200.0));

    /* Not in /W2: /DW2 defaults, v1x = w0/2. */
    qw_pdf_vertical_metric_lookup(&metrics, 30u, 0u, 600.0, &out);
    CHECK(out.source == QW_PDF_VERTICAL_METRIC_DW2);
    CHECK(NEAR(out.w1y, -1050.0));
    CHECK(NEAR(out.v1x, 300.0));
    CHECK(NEAR(out.v1y, 920.0));
    CHECK(out.v1x_from_width == 1);

    /* No CID: key falls back to the raw code (Identity-V: cid == code). */
    qw_pdf_vertical_metric_lookup(&metrics, QW_PDF_LAYOUT_NO_CID, 12u, 500.0,
                                  &out);
    CHECK(out.source == QW_PDF_VERTICAL_METRIC_W2_ARRAY);
    CHECK(NEAR(out.w1y, -900.0));

    /* Non-composite font: documented PDF defaults and NONE source. */
    memset(&metrics, 0, sizeof(metrics));
    metrics.dw2_v1y = 880.0;
    metrics.dw2_w1y = -1000.0;
    metrics.fallback_defaults = 1;
    qw_pdf_vertical_metric_lookup(&metrics, 1u, 1u, 500.0, &out);
    CHECK(out.source == QW_PDF_VERTICAL_METRIC_NONE);
    CHECK(NEAR(out.w1y, -1000.0) && NEAR(out.v1x, 250.0) &&
          NEAR(out.v1y, 880.0));
    qw_pdf_vertical_metric_lookup(NULL, 1u, 1u, 1000.0, &out);
    CHECK(out.source == QW_PDF_VERTICAL_METRIC_NONE);
    CHECK(NEAR(out.w1y, -1000.0) && NEAR(out.v1x, 500.0) &&
          NEAR(out.v1y, 880.0));
    CHECK(strcmp(qw_pdf_vertical_metric_source_name(
                     QW_PDF_VERTICAL_METRIC_W2_ARRAY), "w2_array") == 0);
    CHECK(strcmp(qw_pdf_vertical_metric_source_name(
                     QW_PDF_VERTICAL_METRIC_DW2), "dw2") == 0);
    CHECK(strcmp(qw_pdf_vertical_metric_source_name(
                     QW_PDF_VERTICAL_METRIC_NONE), "none") == 0);
}

static void test_rotated_vertical_geometry(void) {
    QwPdfLayoutSnapshot *snapshot = NULL;
    TestTrace trace;
    QwReport *report = qw_report_create();
    QwError error;
    int status;

    qw_error_clear(&error);
    status = build_file("t09_vertical_rotated.pdf", &snapshot, &trace, report,
                        &error);
    CHECK(status == QW_STATUS_OK);
    if (status != QW_STATUS_OK || snapshot == NULL) {
        qw_report_destroy(report);
        return;
    }
    check_clusters(snapshot, kRotated, 2u);
    {
        const QwPdfLayoutPageInfo *page = qw_pdf_layout_page_info(snapshot);
        QwPdfDisplayMapping map;
        QwPdfDisplayMapping view;
        QwPdfLayoutRect vp;
        double px;
        double py;
        double ux;
        double uy;
        QwPdfLayoutInfo info;
        unsigned c;

        CHECK(page != NULL);
        if (page == NULL) {
            qw_pdf_layout_snapshot_destroy(&snapshot);
            qw_report_destroy(report);
            return;
        }
        CHECK(page->crop_box.x0 == 20.0 && page->crop_box.y0 == 30.0 &&
              page->crop_box.x1 == 300.0 && page->crop_box.y1 == 430.0);
        CHECK(page->rotation == 90);
        CHECK(page->user_unit == 2.0);
        CHECK(qw_pdf_display_mapping_init(page, NULL, 1.0, 0, 0, &map,
                                          &error) == QW_STATUS_OK);
        CHECK(map.page_width == 800.0 && map.page_height == 560.0);
        CHECK(map.width == 800 && map.height == 560);
        /* Page corners of the rotated, UserUnit-scaled CropBox. */
        CHECK(qw_pdf_display_mapping_user_to_display(&map, 20.0, 30.0, &ux,
                                                     &uy) == QW_STATUS_OK);
        CHECK(NEAR(ux, 0.0) && NEAR(uy, 0.0));
        CHECK(qw_pdf_display_mapping_user_to_display(&map, 300.0, 30.0, &ux,
                                                     &uy) == QW_STATUS_OK);
        CHECK(NEAR(ux, 0.0) && NEAR(uy, 560.0));
        CHECK(qw_pdf_display_mapping_user_to_display(&map, 300.0, 430.0, &ux,
                                                     &uy) == QW_STATUS_OK);
        CHECK(NEAR(ux, 800.0) && NEAR(uy, 560.0));
        CHECK(qw_pdf_display_mapping_user_to_display(&map, 20.0, 430.0, &ux,
                                                     &uy) == QW_STATUS_OK);
        CHECK(NEAR(ux, 800.0) && NEAR(uy, 0.0));

        /* Vertical glyph cells on the rotated page (display points). */
        for (c = 0u; c < 2u; ++c) {
            const QwPdfLayoutCluster *cluster =
                qw_pdf_layout_cluster(snapshot, c);
            unsigned k;
            CHECK(cluster != NULL);
            if (cluster == NULL) {
                continue;
            }
            for (k = 0u; k < 4u; ++k) {
                double ex = kRotated[c].quad[k][0];
                double ey = kRotated[c].quad[k][1];
                double dx;
                double dy;
                CHECK(qw_pdf_display_mapping_user_to_display(
                          &map, ex, ey, &dx, &dy) == QW_STATUS_OK);
                CHECK(NEAR(dx, (ey - 30.0) * 2.0));
                CHECK(NEAR(dy, (ex - 20.0) * 2.0));
                CHECK(qw_pdf_display_mapping_display_to_user(&map, dx, dy,
                                                             &ux, &uy) ==
                      QW_STATUS_OK);
                CHECK(NEAR(ux, ex) && NEAR(uy, ey));
            }
        }
        /* CID1 cell maps to display (596..640, 240..280). */
        CHECK(qw_pdf_display_mapping_user_to_display(&map, 140.0, 350.0, &ux,
                                                     &uy) == QW_STATUS_OK);
        CHECK(NEAR(ux, 640.0) && NEAR(uy, 240.0));
        CHECK(qw_pdf_display_mapping_user_to_display(&map, 160.0, 328.0, &ux,
                                                     &uy) == QW_STATUS_OK);
        CHECK(NEAR(ux, 596.0) && NEAR(uy, 280.0));

        /* Fractional local viewport + fractional scale. */
        vp.x0 = 100.5;
        vp.y0 = 50.25;
        vp.x1 = 600.4;
        vp.y1 = 400.75;
        CHECK(qw_pdf_display_mapping_init(page, &vp, 1.37, 0, 0, &view,
                                          &error) == QW_STATUS_OK);
        CHECK(view.width == 685 && view.height == 481);
        CHECK(qw_pdf_display_mapping_user_to_device(&view, 140.0, 350.0, &px,
                                                    &py) == QW_STATUS_OK);
        CHECK(NEAR(px, (640.0 - 100.5) * 1.37));
        CHECK(NEAR(py, (240.0 - 50.25) * 1.37));
        CHECK(qw_pdf_display_mapping_device_to_user(&view, px, py, &ux,
                                                    &uy) == QW_STATUS_OK);
        CHECK(NEAR(ux, 140.0) && NEAR(uy, 350.0));
        /* A hit point at the CID2 cell centre (150, 318.5) in display space. */
        CHECK(qw_pdf_display_mapping_user_to_display(&map, 150.0, 318.5, &ux,
                                                     &uy) == QW_STATUS_OK);
        CHECK(NEAR(ux, 577.0) && NEAR(uy, 260.0));
        CHECK(qw_pdf_display_mapping_user_to_device(&view, 150.0, 318.5, &px,
                                                    &py) == QW_STATUS_OK);
        CHECK(NEAR(px, (577.0 - 100.5) * 1.37));
        CHECK(NEAR(py, (260.0 - 50.25) * 1.37));
        CHECK(qw_pdf_display_mapping_device_to_user(&view, px, py, &ux,
                                                    &uy) == QW_STATUS_OK);
        CHECK(NEAR(ux, 150.0) && NEAR(uy, 318.5));
        CHECK(qw_pdf_display_mapping_device_in_bounds(&view, px, py) == 1);
        CHECK(qw_pdf_display_mapping_user_in_page(&map, 150.0, 318.5) == 1);
        CHECK(qw_pdf_display_mapping_user_in_page(&map, 19.0, 339.0) == 0);
        memset(&info, 0, sizeof(info));
        CHECK(qw_pdf_layout_snapshot_info(snapshot, &info) == QW_STATUS_OK);
        CHECK(info.page.rotation == 90);
    }
    qw_pdf_layout_snapshot_destroy(&snapshot);
    qw_report_destroy(report);
}

int main(void) {
    test_fixture("t09_vertical_metrics.pdf", kMetrics,
                 (unsigned)(sizeof(kMetrics) / sizeof(kMetrics[0])), 0);
    test_fixture("t09_vertical_tj_mixed.pdf", kMixed,
                 (unsigned)(sizeof(kMixed) / sizeof(kMixed[0])), 1);
    test_fixture("t09_vertical_state.pdf", kState,
                 (unsigned)(sizeof(kState) / sizeof(kState[0])), 0);
    test_fixture("t09_vertical_columns.pdf", kColumns,
                 (unsigned)(sizeof(kColumns) / sizeof(kColumns[0])), 0);
    test_fixture("t09_vertical_defaults.pdf", kDefaults,
                 (unsigned)(sizeof(kDefaults) / sizeof(kDefaults[0])), 0);
    test_fixture("t09_vertical_no_tounicode.pdf", kNoToUnicode,
                 (unsigned)(sizeof(kNoToUnicode) / sizeof(kNoToUnicode[0])),
                 0);
    test_rotated_vertical_geometry();
    test_formula_helpers();
    test_metric_lookup();
    if (g_failures != 0) {
        fprintf(stderr, "pdf_vertical_layout_test: %d failure(s)\n",
                g_failures);
        return 1;
    }
    printf("pdf_vertical_layout_test: ok\n");
    return 0;
}
