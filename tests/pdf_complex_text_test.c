/*
 * T10 complex text: clusters, ligatures, combining marks, /ActualText, bidi
 * and Indic reorder on top of the T07 K1 layout producer.
 *
 * Fixtures:
 *   tests/fixtures/complex/t10_*.pdf   self-authored minimal PDFs (generated
 *       deterministically for this suite; no external fonts);
 *   tests/fixtures/mapping/{layout-mapping,type0-no-tounicode}.pdf  T04
 *       fixtures reused for mixed code lengths, surrogate pairs, multi-scalar
 *       ToUnicode and unmapped text.
 *
 * Every test builds the refined snapshot through
 * qw_pdf_complex_layout_build_page() and checks clusters, glyph/source
 * membership, logical order, copy text, directions, geometry and warnings.
 * Expected values are hand-registered in the project's T10 case set
 * (derived from the PDF/Unicode rules, not from this code).
 */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf.h"
#include "pdf_complex_text.h"

int qw_pdf_complex_bidi_bracket(uint32_t scalar, uint32_t *paired_scalar);

#ifndef QW_T10_COMPLEX_DIR
#  define QW_T10_COMPLEX_DIR "tests/fixtures/complex"
#endif
#ifndef QW_T10_FIXTURE_DIR
#  define QW_T10_FIXTURE_DIR "tests/fixtures"
#endif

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

typedef struct Loaded {
    unsigned char *data;
    QwArena *arena;
    QwSource source;
    QwPdfDocument *doc;
    const QwPdfPage *page;
} Loaded;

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

static int loaded_open(const char *path, Loaded *loaded) {
    size_t size = 0u;
    QwLimits limits;
    memset(loaded, 0, sizeof(*loaded));
    loaded->data = read_file(path, &size);
    if (loaded->data == NULL) {
        fprintf(stderr, "cannot read %s\n", path);
        return 0;
    }
    loaded->arena = qw_arena_create(262144u);
    if (loaded->arena == NULL) {
        free(loaded->data);
        loaded->data = NULL;
        return 0;
    }
    qw_limits_init(&limits);
    if (qw_source_memory(loaded->data, size, &loaded->source) !=
        QW_STATUS_OK) {
        qw_arena_destroy(loaded->arena);
        free(loaded->data);
        loaded->data = NULL;
        return 0;
    }
    if (qw_pdf_open_ex(&loaded->source, &limits, 0, NULL, 0, loaded->arena,
                       &loaded->doc, NULL) != QW_STATUS_OK) {
        fprintf(stderr, "cannot open %s\n", path);
        qw_source_close(&loaded->source);
        qw_arena_destroy(loaded->arena);
        free(loaded->data);
        loaded->data = NULL;
        return 0;
    }
    loaded->page = qw_pdf_page(loaded->doc, 0u);
    if (loaded->page == NULL) {
        qw_pdf_close(loaded->doc);
        qw_source_close(&loaded->source);
        qw_arena_destroy(loaded->arena);
        free(loaded->data);
        loaded->data = NULL;
        return 0;
    }
    return loaded->page != NULL;
}

static void loaded_close(Loaded *loaded) {
    qw_pdf_close(loaded->doc);
    qw_source_close(&loaded->source);
    qw_arena_destroy(loaded->arena);
    free(loaded->data);
    memset(loaded, 0, sizeof(*loaded));
}

static void fixture_path(char *out, size_t capacity, const char *dir,
                         const char *name) {
    snprintf(out, capacity, "%s/%s", dir, name);
}

static int build_complex(const char *path, QwPdfLayoutSnapshot **snapshot,
                         QwReport *report, QwError *error) {
    Loaded loaded;
    QwPdfComplexOptions options;
    int status;
    if (!loaded_open(path, &loaded)) {
        return QW_STATUS_ERR_IO;
    }
    qw_pdf_complex_options_init(&options);
    qw_error_clear(error);
    status = qw_pdf_complex_layout_build_page(loaded.doc, loaded.page,
                                              loaded.arena, NULL, &options,
                                              report, snapshot, error);
    loaded_close(&loaded);
    return status;
}

static int build_complex_named(const char *dir, const char *name,
                               QwPdfLayoutSnapshot **snapshot,
                               QwReport *report, QwError *error) {
    char path[1024];
    fixture_path(path, sizeof(path), dir, name);
    return build_complex(path, snapshot, report, error);
}

static int build_base(const char *path, QwPdfLayoutSnapshot **snapshot,
                      QwError *error) {
    Loaded loaded;
    QwPdfLayoutBuildOptions options;
    int status;
    if (!loaded_open(path, &loaded)) {
        return QW_STATUS_ERR_IO;
    }
    qw_pdf_layout_build_options_init(&options);
    qw_error_clear(error);
    status = qw_pdf_layout_build_page(loaded.doc, loaded.page,
                                      loaded.arena, &options, NULL, snapshot,
                                      error);
    loaded_close(&loaded);
    return status;
}

static const QwPdfLayoutCluster *cluster_at(const QwPdfLayoutSnapshot *snap,
                                            uint32_t index) {
    return qw_pdf_layout_cluster(snap, index);
}

static int cluster_scalars_eq(const QwPdfLayoutSnapshot *snap, uint32_t index,
                              const uint32_t *want, uint32_t count) {
    const QwPdfLayoutCluster *cluster = cluster_at(snap, index);
    const uint32_t *scalars;
    uint32_t k;
    if (cluster == NULL || cluster->unicode_count != count) {
        return 0;
    }
    scalars = qw_pdf_layout_unicode(snap, cluster->unicode_offset,
                                    cluster->unicode_count);
    if (count == 0u) {
        return scalars == NULL || 1;
    }
    if (scalars == NULL) {
        return 0;
    }
    for (k = 0u; k < count; ++k) {
        if (scalars[k] != want[k]) {
            return 0;
        }
    }
    return 1;
}

static int64_t report_warning_count(const QwReport *report,
                                    const char *code) {
    size_t count = report != NULL ? qw_report_warning_count(report) : 0u;
    size_t index;
    int64_t found = 0;
    for (index = 0u; index < count; ++index) {
        const QwWarning *warning = qw_report_warning(report, index);
        if (warning != NULL && warning->code != NULL &&
            strcmp(warning->code, code) == 0) {
            found++;
        }
    }
    return found;
}

static uint32_t logical_scalars(const QwPdfLayoutSnapshot *snap,
                                uint32_t *out, uint32_t capacity) {
    QwPdfLayoutInfo info;
    uint32_t count = 0u;
    uint32_t pos;
    if (qw_pdf_layout_snapshot_info(snap, &info) != QW_STATUS_OK) {
        return 0u;
    }
    for (pos = 0u; pos < info.cluster_count; ++pos) {
        uint32_t cid = qw_pdf_layout_cluster_for_logical(snap, pos);
        const QwPdfLayoutCluster *cluster = cluster_at(snap, cid);
        const uint32_t *scalars;
        uint32_t k;
        if (cluster == NULL) {
            continue;
        }
        scalars = qw_pdf_layout_unicode(snap, cluster->unicode_offset,
                                        cluster->unicode_count);
        for (k = 0u; k < cluster->unicode_count && count < capacity; ++k) {
            out[count++] = scalars[k];
        }
    }
    return count;
}

static uint32_t logical_utf16_units(const QwPdfLayoutSnapshot *snap,
                                    uint32_t *out, uint32_t capacity) {
    uint32_t scalars[256];
    uint32_t count = logical_scalars(snap, scalars, 256u);
    uint32_t units = 0u;
    uint32_t k;
    for (k = 0u; k < count && units < capacity; ++k) {
        uint32_t cp = scalars[k];
        if (cp > 0xFFFFu) {
            uint32_t v = cp - 0x10000u;
            out[units++] = 0xD800u + (v >> 10);
            if (units < capacity) {
                out[units++] = 0xDC00u + (v & 0x3FFu);
            }
        } else {
            out[units++] = cp;
        }
    }
    return units;
}

static int nearl(double a, double b, double tol) {
    return fabs(a - b) <= tol;
}

static void test_ligature(void) {
    QwPdfLayoutSnapshot *snap = NULL;
    QwPdfLayoutInfo info;
    QwReport *report = qw_report_create();
    QwError error;
    uint32_t logical[32];
    uint32_t scalars[32];
    int status = build_complex_named(QW_T10_COMPLEX_DIR,
                                     "t10_ligature_latin.pdf", &snap, report,
                                     &error);
    CHECK(status == QW_STATUS_OK && snap != NULL);
    CHECK(qw_pdf_layout_snapshot_validate(snap, NULL) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_snapshot_info(snap, &info) == QW_STATUS_OK);
    CHECK(info.source_count == 4u && info.glyph_count == 4u &&
          info.cluster_count == 4u);
    CHECK(report_warning_count(report, "pdf/complex/actual_text_invalid") == 0);

    /* F1 Differences fi/ffi: AGL U+FB01/U+FB03 expanded to f+i / f+f+i,
     * marked HEURISTIC/DERIVED (the exact source scalar stays on the source). */
    CHECK(cluster_scalars_eq(snap, 0u, (const uint32_t[]){0x66u, 0x69u}, 2u));
    CHECK(cluster_scalars_eq(snap, 1u,
                             (const uint32_t[]){0x66u, 0x66u, 0x69u}, 3u));
    /* F2 ToUnicode multi-scalar: keeps EXACT and is not duplicated. */
    CHECK(cluster_scalars_eq(snap, 2u, (const uint32_t[]){0x66u, 0x69u}, 2u));
    CHECK(cluster_scalars_eq(snap, 3u,
                             (const uint32_t[]){0x66u, 0x66u, 0x69u}, 3u));
    for (uint32_t i = 0u; i < 4u; ++i) {
        const QwPdfLayoutCluster *c = cluster_at(snap, i);
        const QwPdfLayoutSourceChar *s =
            qw_pdf_layout_source(snap, i);
        CHECK(c != NULL && s != NULL);
        if (c == NULL || s == NULL) {
            continue;
        }
        CHECK((c->flags & QW_PDF_LAYOUT_CLUSTER_FLAG_LIGATURE) != 0u);
        CHECK(c->source_count == 1u && c->glyph_count == 1u);
        CHECK(c->direction == QW_PDF_LAYOUT_DIRECTION_LTR);
        CHECK(c->mapping_source ==
              (i < 2u ? QW_PDF_LAYOUT_MAP_HEURISTIC
                      : QW_PDF_LAYOUT_MAP_TO_UNICODE));
        CHECK(c->confidence ==
              (i < 2u ? QW_PDF_LAYOUT_CONFIDENCE_DERIVED
                      : QW_PDF_LAYOUT_CONFIDENCE_EXACT));
        CHECK(c->logical_index == i);
        CHECK(c->visibility == QW_PDF_LAYOUT_VISIBILITY_VISIBLE);
        CHECK((qw_pdf_layout_glyph(snap, i)->flags &
               QW_PDF_LAYOUT_GLYPH_FLAG_LIGATURE) != 0u);
    }
    /* Sources keep their own code mapping; AGL ligatures keep U+FB01. */
    {
        const QwPdfLayoutSourceChar *s0 = qw_pdf_layout_source(snap, 0u);
        const uint32_t *u0 = qw_pdf_layout_unicode(snap, s0->unicode_offset,
                                                   s0->unicode_count);
        CHECK(s0->unicode_count == 1u && u0 != NULL && u0[0] == 0xFB01u);
        CHECK(s0->mapping_source == QW_PDF_LAYOUT_MAP_ENCODING_DIFFERENCES);
        CHECK(s0->confidence == QW_PDF_LAYOUT_CONFIDENCE_EXACT);
        CHECK(s0->span == 2u && s0->byte_length == 1u);
    }
    /* Hand geometry. */
    {
        const QwPdfLayoutCluster *c0 = cluster_at(snap, 0u);
        const QwPdfLayoutCluster *c2 = cluster_at(snap, 2u);
        CHECK(c0 != NULL && c2 != NULL);
        CHECK(nearl(c0->origin.x, 10.0, 1e-6) &&
              nearl(c0->origin.y, 50.0, 1e-6));
        CHECK(nearl(c0->advance.dx, 7.2, 1e-6));
        CHECK(nearl(c2->origin.x, 28.0, 1e-6));
        CHECK(nearl(c2->advance.dx, 7.2, 1e-6));
        CHECK(nearl(c0->selection_quad.corner[2].y, 62.0, 1e-6));
    }
    /* Logical copy: "fi" + "ffi" + "fi" + "ffi", each once. */
    CHECK(logical_scalars(snap, logical, 32u) == 10u);
    {
        static const uint32_t want[10] = {0x66u, 0x69u, 0x66u, 0x66u, 0x69u,
                                          0x66u, 0x69u, 0x66u, 0x66u, 0x69u};
        CHECK(memcmp(logical, want, sizeof(want)) == 0);
    }
    /* Cluster UTF-16 ranges (all BMP): [0,2) [2,5) [5,7) [7,10). */
    CHECK(logical_utf16_units(snap, scalars, 32u) == 10u);
    CHECK(qw_pdf_layout_cluster_for_logical(snap, 0u) == 0u &&
          qw_pdf_layout_cluster_for_logical(snap, 3u) == 3u);
    qw_pdf_layout_snapshot_destroy(&snap);
    qw_report_destroy(report);
}

static void test_combining(void) {
    QwPdfLayoutSnapshot *snap = NULL;
    QwPdfLayoutInfo info;
    QwReport *report = qw_report_create();
    QwError error;
    uint32_t logical[16];
    int status = build_complex_named(QW_T10_COMPLEX_DIR,
                                     "t10_combining_acute.pdf", &snap, report,
                                     &error);
    CHECK(status == QW_STATUS_OK && snap != NULL);
    CHECK(qw_pdf_layout_snapshot_info(snap, &info) == QW_STATUS_OK);
    CHECK(info.source_count == 4u && info.glyph_count == 4u &&
          info.cluster_count == 2u);
    CHECK(cluster_scalars_eq(snap, 0u,
                             (const uint32_t[]){0x65u, 0x301u, 0x327u}, 3u));
    CHECK(cluster_scalars_eq(snap, 1u, (const uint32_t[]){0x78u}, 1u));
    {
        const QwPdfLayoutCluster *c0 = cluster_at(snap, 0u);
        const QwPdfLayoutCluster *c1 = cluster_at(snap, 1u);
        const QwPdfLayoutGlyph *g1 = qw_pdf_layout_glyph(snap, 1u);
        const QwPdfLayoutGlyph *g2 = qw_pdf_layout_glyph(snap, 2u);
        CHECK(c0 != NULL && c1 != NULL && g1 != NULL && g2 != NULL);
        CHECK(c0->source_count == 3u && c0->glyph_count == 3u);
        CHECK(c0->source_first == 0u && c0->glyph_first == 0u);
        CHECK((c0->flags & QW_PDF_LAYOUT_CLUSTER_FLAG_COMBINING) != 0u);
        CHECK((c0->flags & QW_PDF_LAYOUT_CLUSTER_FLAG_LIGATURE) == 0u);
        CHECK(c0->mapping_source == QW_PDF_LAYOUT_MAP_TO_UNICODE);
        CHECK(c0->confidence == QW_PDF_LAYOUT_CONFIDENCE_EXACT);
        CHECK(nearl(c0->origin.x, 10.0, 1e-6));
        CHECK(nearl(c0->advance.dx, 6.0, 1e-6));
        /* marks are zero-advance and share the base's pen position */
        CHECK(nearl(g1->origin.x, 16.0, 1e-6) &&
              nearl(g2->origin.x, 16.0, 1e-6));
        CHECK(nearl(g1->advance.dx, 0.0, 1e-9) &&
              nearl(g2->advance.dx, 0.0, 1e-9));
        CHECK((g1->flags & QW_PDF_LAYOUT_GLYPH_FLAG_COMBINING) != 0u);
        CHECK((g1->flags & QW_PDF_LAYOUT_GLYPH_FLAG_ZERO_ADVANCE) != 0u);
        CHECK((g2->flags & QW_PDF_LAYOUT_GLYPH_FLAG_COMBINING) != 0u);
        CHECK(c1->origin.x == 16.0);
        CHECK(c1->advance.dx == 6.0);
        CHECK(c0->source_count == 3u);
    }
    /* "e" + U+0301 + U+0327 + "x": source scalars stay separate, the cluster
     * concatenates them in base-then-mark order. */
    {
        const QwPdfLayoutSourceChar *s1 = qw_pdf_layout_source(snap, 1u);
        const uint32_t *u1 = qw_pdf_layout_unicode(snap, s1->unicode_offset,
                                                   s1->unicode_count);
        CHECK(s1->unicode_count == 1u && u1 != NULL && u1[0] == 0x301u);
        CHECK(s1->mapping_source == QW_PDF_LAYOUT_MAP_TO_UNICODE);
    }
    CHECK(logical_scalars(snap, logical, 16u) == 4u);
    CHECK(logical[0] == 0x65u && logical[1] == 0x301u &&
          logical[2] == 0x327u && logical[3] == 0x78u);
    {
        const QwPdfLayoutCluster *c0 = cluster_at(snap, 0u);
        CHECK(c0 != NULL && c0->logical_index == 0u);
    }
    CHECK(cluster_at(snap, 1u)->logical_index == 1u);
    qw_pdf_layout_snapshot_destroy(&snap);
    qw_report_destroy(report);
}

static void test_arabic(void) {
    QwPdfLayoutSnapshot *snap = NULL;
    QwPdfLayoutInfo info;
    QwReport *report = qw_report_create();
    QwError error;
    uint32_t logical[32];
    int status = build_complex_named(QW_T10_COMPLEX_DIR, "t10_arabic_rtl.pdf",
                                     &snap, report, &error);
    CHECK(status == QW_STATUS_OK && snap != NULL);
    CHECK(qw_pdf_layout_snapshot_validate(snap, NULL) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_snapshot_info(snap, &info) == QW_STATUS_OK);
    CHECK(info.source_count == 6u && info.glyph_count == 5u &&
          info.cluster_count == 5u);
    CHECK(report_warning_count(report, "pdf/complex/reorder_unresolved") == 0);

    /* Paint order (left to right visual): beh, space, meem, lam-alef, seen+fatha */
    CHECK(cluster_scalars_eq(snap, 0u, (const uint32_t[]){0x628u}, 1u));
    CHECK(cluster_scalars_eq(snap, 1u, (const uint32_t[]){0x20u}, 1u));
    CHECK(cluster_scalars_eq(snap, 2u, (const uint32_t[]){0x645u}, 1u));
    CHECK(cluster_scalars_eq(snap, 3u,
                             (const uint32_t[]){0x644u, 0x627u}, 2u));
    CHECK(cluster_scalars_eq(snap, 4u,
                             (const uint32_t[]){0x633u, 0x64Eu}, 2u));
    {
        const QwPdfLayoutCluster *c0 = cluster_at(snap, 0u);
        const QwPdfLayoutCluster *c1 = cluster_at(snap, 1u);
        const QwPdfLayoutCluster *c2 = cluster_at(snap, 2u);
        const QwPdfLayoutCluster *c3 = cluster_at(snap, 3u);
        const QwPdfLayoutCluster *c4 = cluster_at(snap, 4u);
        CHECK(c0 != NULL && c1 != NULL && c2 != NULL && c3 != NULL &&
              c4 != NULL);
        /* isolated beh: 600/1000 * 12 */
        CHECK(nearl(c0->origin.x, 10.0, 1e-6) &&
              nearl(c0->advance.dx, 7.2, 1e-6));
        CHECK(c0->direction == QW_PDF_LAYOUT_DIRECTION_RTL);
        CHECK((c0->flags & QW_PDF_LAYOUT_CLUSTER_FLAG_RTL) != 0u);
        /* space is glyphless blank, still RTL in the RTL run */
        CHECK(c1->glyph_count == 0u && c1->source_count == 1u);
        CHECK(c1->visibility == QW_PDF_LAYOUT_VISIBILITY_BLANK);
        CHECK(c1->direction == QW_PDF_LAYOUT_DIRECTION_RTL);
        CHECK((c1->flags & QW_PDF_LAYOUT_CLUSTER_FLAG_WHITESPACE) != 0u);
        CHECK((c1->flags & QW_PDF_LAYOUT_CLUSTER_FLAG_GLYPHLESS) != 0u);
        CHECK(c1->ink_flags == QW_PDF_LAYOUT_INK_EMPTY);
        CHECK(nearl(c1->origin.x, 17.2, 1e-6) &&
              nearl(c1->advance.dx, 3.996, 1e-6));
        /* meem */
        CHECK(nearl(c2->origin.x, 21.196, 1e-6) &&
              nearl(c2->advance.dx, 9.6, 1e-6));
        /* lam-alef ligature: one glyph, two scalars, LIGATURE|RTL */
        CHECK(c3->source_count == 1u && c3->glyph_count == 1u);
        CHECK((c3->flags & QW_PDF_LAYOUT_CLUSTER_FLAG_LIGATURE) != 0u);
        CHECK((c3->flags & QW_PDF_LAYOUT_CLUSTER_FLAG_RTL) != 0u);
        CHECK(c3->direction == QW_PDF_LAYOUT_DIRECTION_RTL);
        CHECK(nearl(c3->origin.x, 30.796, 1e-6) &&
              nearl(c3->advance.dx, 14.4, 1e-6));
        CHECK((qw_pdf_layout_glyph(snap, 2u)->flags &
               QW_PDF_LAYOUT_GLYPH_FLAG_LIGATURE) != 0u);
        /* seen + fatha: two sources, two glyphs, merged cluster; advance is
         * 12 + 0 (fatha is zero advance), selection quad covers seen. */
        CHECK(c4->source_count == 2u && c4->glyph_count == 2u);
        CHECK((c4->flags & QW_PDF_LAYOUT_CLUSTER_FLAG_COMBINING) != 0u);
        CHECK((c4->flags & QW_PDF_LAYOUT_CLUSTER_FLAG_RTL) != 0u);
        CHECK(nearl(c4->origin.x, 45.196, 1e-6));
        CHECK(nearl(c4->advance.dx, 12.0, 1e-6));
        CHECK(nearl(c4->selection_quad.corner[1].x, 57.196, 1e-6));
        CHECK(nearl(c4->selection_quad.corner[2].y, 62.0, 1e-6));
        CHECK((qw_pdf_layout_glyph(snap, 4u)->flags &
               QW_PDF_LAYOUT_GLYPH_FLAG_COMBINING) != 0u);
        CHECK((qw_pdf_layout_glyph(snap, 4u)->flags &
               QW_PDF_LAYOUT_GLYPH_FLAG_ZERO_ADVANCE) != 0u);
        CHECK(nearl(qw_pdf_layout_glyph(snap, 3u)->origin.x, 45.196, 1e-6));
        /* the pen and the glyph paint order are untouched: glyph 3 is seen,
         * glyph 4 is fatha at the same pen position. */
        CHECK(nearl(qw_pdf_layout_glyph(snap, 4u)->origin.x, 57.196, 1e-6));
    }
    /* RTL run logical order is the reverse of paint order; digits absent. */
    CHECK(qw_pdf_layout_cluster_for_logical(snap, 0u) == 4u);
    CHECK(qw_pdf_layout_cluster_for_logical(snap, 1u) == 3u);
    CHECK(qw_pdf_layout_cluster_for_logical(snap, 2u) == 2u);
    CHECK(qw_pdf_layout_cluster_for_logical(snap, 3u) == 1u);
    CHECK(qw_pdf_layout_cluster_for_logical(snap, 4u) == 0u);
    CHECK(cluster_at(snap, 4u)->logical_index == 0u);
    CHECK(cluster_at(snap, 0u)->logical_index == 4u);
    /* logical copy: seen fatha lam alef meem space beh = "سَلام ب" */
    CHECK(logical_scalars(snap, logical, 32u) == 7u);
    {
        static const uint32_t want[7] = {0x633u, 0x64Eu, 0x644u, 0x627u,
                                          0x645u, 0x20u, 0x628u};
        CHECK(memcmp(logical, want, sizeof(want)) == 0);
    }
    qw_pdf_layout_snapshot_destroy(&snap);
    qw_report_destroy(report);
}

static void test_hebrew_digits(void) {
    QwPdfLayoutSnapshot *snap = NULL;
    QwPdfLayoutInfo info;
    QwReport *report = qw_report_create();
    QwError error;
    uint32_t logical[32];
    static const uint32_t want[8] = {0x5E9u, 0x5DCu, 0x5D5u, 0x5DDu,
                                     0x20u, 0x31u, 0x32u, 0x33u};
    int status = build_complex_named(QW_T10_COMPLEX_DIR,
                                     "t10_hebrew_digits.pdf", &snap, report,
                                     &error);
    CHECK(status == QW_STATUS_OK && snap != NULL);
    CHECK(qw_pdf_layout_snapshot_info(snap, &info) == QW_STATUS_OK);
    CHECK(info.source_count == 8u && info.glyph_count == 7u &&
          info.cluster_count == 8u);
    /* digits: LTR, no RTL flag; space/Paint-order positions preserved. */
    for (uint32_t i = 0u; i < 3u; ++i) {
        const QwPdfLayoutCluster *c = cluster_at(snap, i);
        CHECK(c != NULL);
        CHECK(c->direction == QW_PDF_LAYOUT_DIRECTION_LTR);
        CHECK((c->flags & QW_PDF_LAYOUT_CLUSTER_FLAG_RTL) == 0u);
    }
    {
        const QwPdfLayoutCluster *space = cluster_at(snap, 3u);
        CHECK(space != NULL);
        CHECK(space->visibility == QW_PDF_LAYOUT_VISIBILITY_BLANK);
        CHECK(space->direction == QW_PDF_LAYOUT_DIRECTION_RTL);
        CHECK((space->flags & QW_PDF_LAYOUT_CLUSTER_FLAG_RTL) != 0u);
        CHECK((space->flags & QW_PDF_LAYOUT_CLUSTER_FLAG_WHITESPACE) != 0u);
    }
    for (uint32_t i = 4u; i < 8u; ++i) {
        const QwPdfLayoutCluster *c = cluster_at(snap, i);
        CHECK(c != NULL);
        CHECK(c->direction == QW_PDF_LAYOUT_DIRECTION_RTL);
        CHECK((c->flags & QW_PDF_LAYOUT_CLUSTER_FLAG_RTL) != 0u);
    }
    /* visual "123 םולש" -> logical "שלום 123" */
    CHECK(qw_pdf_layout_cluster_for_logical(snap, 0u) == 7u);
    CHECK(qw_pdf_layout_cluster_for_logical(snap, 1u) == 6u);
    CHECK(qw_pdf_layout_cluster_for_logical(snap, 2u) == 5u);
    CHECK(qw_pdf_layout_cluster_for_logical(snap, 3u) == 4u);
    CHECK(qw_pdf_layout_cluster_for_logical(snap, 4u) == 3u);
    CHECK(qw_pdf_layout_cluster_for_logical(snap, 5u) == 0u);
    CHECK(qw_pdf_layout_cluster_for_logical(snap, 6u) == 1u);
    CHECK(qw_pdf_layout_cluster_for_logical(snap, 7u) == 2u);
    CHECK(logical_scalars(snap, logical, 32u) == 8u);
    CHECK(memcmp(logical, want, sizeof(want)) == 0);
    /* geometry: digits 500/1000*12 = 6, space 4, Hebrew 7.2 */
    CHECK(nearl(cluster_at(snap, 0u)->origin.x, 10.0, 1e-6));
    CHECK(nearl(cluster_at(snap, 3u)->origin.x, 28.0, 1e-6));
    CHECK(nearl(cluster_at(snap, 4u)->origin.x, 31.996, 1e-6));
    CHECK(nearl(cluster_at(snap, 7u)->advance.dx, 7.2, 1e-6));
    qw_pdf_layout_snapshot_destroy(&snap);
    qw_report_destroy(report);
}

static void test_latin_hebrew(void) {
    QwPdfLayoutSnapshot *snap = NULL;
    QwReport *report = qw_report_create();
    QwError error;
    uint32_t logical[32];
    static const uint32_t want[8] = {0x61u, 0x62u, 0x63u, 0x20u,
                                     0x5E9u, 0x5DCu, 0x5D5u, 0x5DDu};
    int status = build_complex_named(QW_T10_COMPLEX_DIR,
                                     "t10_latin_hebrew.pdf", &snap, report,
                                     &error);
    CHECK(status == QW_STATUS_OK && snap != NULL);
    /* LTR base with a Hebrew island: only the island is reversed. */
    CHECK(qw_pdf_layout_cluster_for_logical(snap, 0u) == 0u);
    CHECK(qw_pdf_layout_cluster_for_logical(snap, 1u) == 1u);
    CHECK(qw_pdf_layout_cluster_for_logical(snap, 2u) == 2u);
    CHECK(qw_pdf_layout_cluster_for_logical(snap, 3u) == 3u);
    CHECK(qw_pdf_layout_cluster_for_logical(snap, 4u) == 7u);
    CHECK(qw_pdf_layout_cluster_for_logical(snap, 5u) == 6u);
    CHECK(qw_pdf_layout_cluster_for_logical(snap, 6u) == 5u);
    CHECK(qw_pdf_layout_cluster_for_logical(snap, 7u) == 4u);
    CHECK(cluster_at(snap, 3u)->direction == QW_PDF_LAYOUT_DIRECTION_LTR);
    CHECK((cluster_at(snap, 3u)->flags &
           QW_PDF_LAYOUT_CLUSTER_FLAG_RTL) == 0u);
    for (uint32_t i = 4u; i < 8u; ++i) {
        CHECK(cluster_at(snap, i)->direction ==
              QW_PDF_LAYOUT_DIRECTION_RTL);
        CHECK((cluster_at(snap, i)->flags &
               QW_PDF_LAYOUT_CLUSTER_FLAG_RTL) != 0u);
    }
    CHECK(logical_scalars(snap, logical, 32u) == 8u);
    CHECK(memcmp(logical, want, sizeof(want)) == 0);
    qw_pdf_layout_snapshot_destroy(&snap);
    qw_report_destroy(report);
}

static void test_devanagari(void) {
    QwPdfLayoutSnapshot *snap = NULL;
    QwPdfLayoutInfo info;
    QwReport *report = qw_report_create();
    QwError error;
    uint32_t logical[16];
    static const uint32_t want[4] = {0x915u, 0x93Fu, 0x924u, 0x93Eu};
    int status = build_complex_named(QW_T10_COMPLEX_DIR,
                                     "t10_devanagari.pdf", &snap, report,
                                     &error);
    CHECK(status == QW_STATUS_OK && snap != NULL);
    CHECK(qw_pdf_layout_snapshot_validate(snap, NULL) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_snapshot_info(snap, &info) == QW_STATUS_OK);
    CHECK(info.source_count == 4u && info.glyph_count == 4u &&
          info.cluster_count == 3u);
    CHECK(report_warning_count(report, "pdf/complex/reorder_unresolved") == 0);
    /* paint order: [i-matra], [ka], [ta + aa-matra] */
    CHECK(cluster_scalars_eq(snap, 0u, (const uint32_t[]){0x93Fu}, 1u));
    CHECK(cluster_scalars_eq(snap, 1u, (const uint32_t[]){0x915u}, 1u));
    CHECK(cluster_scalars_eq(snap, 2u,
                             (const uint32_t[]){0x924u, 0x93Eu}, 2u));
    {
        const QwPdfLayoutCluster *c0 = cluster_at(snap, 0u);
        const QwPdfLayoutCluster *c1 = cluster_at(snap, 1u);
        const QwPdfLayoutCluster *c2 = cluster_at(snap, 2u);
        CHECK(c0 != NULL && c1 != NULL && c2 != NULL);
        CHECK((c0->flags & QW_PDF_LAYOUT_CLUSTER_FLAG_COMBINING) != 0u);
        CHECK(c0->glyph_count == 1u);
        CHECK((c2->flags & QW_PDF_LAYOUT_CLUSTER_FLAG_COMBINING) != 0u);
        CHECK(c2->source_count == 2u && c2->glyph_count == 2u);
        CHECK(nearl(c0->origin.x, 10.0, 1e-6));
        CHECK(nearl(c0->advance.dx, 3.6, 1e-6));
        CHECK(nearl(c1->origin.x, 13.6, 1e-6));
        CHECK(nearl(c2->origin.x, 20.8, 1e-6));
        CHECK(nearl(c2->advance.dx, 12.0, 1e-6));
        CHECK(c0->direction == QW_PDF_LAYOUT_DIRECTION_LTR);
        CHECK(c1->direction == QW_PDF_LAYOUT_DIRECTION_LTR);
    }
    /* pre-base sign moved after its base consonant in reading order:
     * paint [matra, ka, taa] -> logical [ka, matra, taa] = "किता" */
    CHECK(qw_pdf_layout_cluster_for_logical(snap, 0u) == 1u);
    CHECK(qw_pdf_layout_cluster_for_logical(snap, 1u) == 0u);
    CHECK(qw_pdf_layout_cluster_for_logical(snap, 2u) == 2u);
    CHECK(cluster_at(snap, 1u)->logical_index == 0u);
    CHECK(cluster_at(snap, 0u)->logical_index == 1u);
    CHECK(logical_scalars(snap, logical, 16u) == 4u);
    CHECK(memcmp(logical, want, sizeof(want)) == 0);
    qw_pdf_layout_snapshot_destroy(&snap);
    qw_report_destroy(report);
}

static void test_bidi_bracket_pairs(void) {
    static const uint32_t open[] = {'(', '[', '{'};
    static const uint32_t close[] = {')', ']', '}'};
    uint32_t pair = 0u;
    size_t i;
    for (i = 0u; i < sizeof(open) / sizeof(open[0]); ++i) {
        pair = 0u;
        CHECK((qw_pdf_complex_bidi_bracket(open[i], &pair) == 1 &&
                  pair == close[i]));
        pair = 0u;
        CHECK((qw_pdf_complex_bidi_bracket(close[i], &pair) == 2 &&
                  pair == open[i]));
    }
    CHECK((qw_pdf_complex_bidi_bracket('a', &pair) == 0));
    CHECK((qw_pdf_complex_bidi_bracket('(', NULL) == 1));
}

static void test_bidi_brackets(void) {
    QwPdfLayoutSnapshot *snap = NULL;
    QwReport *report = qw_report_create();
    QwError error;
    int status = build_complex_named(QW_T10_COMPLEX_DIR,
                                     "t10_bidi_brackets.pdf", &snap, report,
                                     &error);
    CHECK(status == QW_STATUS_OK && snap != NULL);
    if (status == QW_STATUS_OK && snap != NULL) {
        /* RTL base: א a (a ב) b. The bracket pair encloses an RTL (embedded
         * direction) strong ב as well as LTR a, so N0 sets both brackets to
         * the embedded RTL type; without N0 the opening bracket between two
         * LTR clusters would resolve as LTR. */
        const QwPdfLayoutCluster *open = cluster_at(snap, 4u);
        const QwPdfLayoutCluster *close = cluster_at(snap, 8u);
        CHECK(open != NULL && close != NULL);
        if (open != NULL) {
            CHECK(open->direction == QW_PDF_LAYOUT_DIRECTION_RTL);
            CHECK((open->flags & QW_PDF_LAYOUT_CLUSTER_FLAG_RTL) != 0u);
        }
        if (close != NULL) {
            CHECK(close->direction == QW_PDF_LAYOUT_DIRECTION_RTL);
            CHECK((close->flags & QW_PDF_LAYOUT_CLUSTER_FLAG_RTL) != 0u);
        }
    }
    qw_pdf_layout_snapshot_destroy(&snap);
    qw_report_destroy(report);
}

static void test_extb_nobmp(void) {
    QwPdfLayoutSnapshot *snap = NULL;
    QwPdfLayoutInfo info;
    QwReport *report = qw_report_create();
    QwError error;
    uint32_t logical[16];
    uint32_t units[16];
    static const uint32_t want[5] = {0x41u, 0x20000u, 0xFE01u, 0x42u,
                                     0x1F600u};
    static const uint32_t want_units[7] = {0x41u, 0xD840u, 0xDC00u, 0xFE01u,
                                           0x42u, 0xD83Du, 0xDE00u};
    int status = build_complex_named(QW_T10_COMPLEX_DIR, "t10_extb_nobmp.pdf",
                                     &snap, report, &error);
    CHECK(status == QW_STATUS_OK && snap != NULL);
    CHECK(qw_pdf_layout_snapshot_validate(snap, NULL) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_snapshot_info(snap, &info) == QW_STATUS_OK);
    CHECK(info.source_count == 5u && info.glyph_count == 5u &&
          info.cluster_count == 4u);
    CHECK(cluster_scalars_eq(snap, 0u, (const uint32_t[]){0x41u}, 1u));
    CHECK(cluster_scalars_eq(snap, 1u,
                             (const uint32_t[]){0x20000u, 0xFE01u}, 2u));
    CHECK(cluster_scalars_eq(snap, 2u, (const uint32_t[]){0x42u}, 1u));
    CHECK(cluster_scalars_eq(snap, 3u, (const uint32_t[]){0x1F600u}, 1u));
    {
        const QwPdfLayoutSourceChar *s1 = qw_pdf_layout_source(snap, 1u);
        const QwPdfLayoutSourceChar *s2 = qw_pdf_layout_source(snap, 2u);
        const QwPdfLayoutSourceChar *s4 = qw_pdf_layout_source(snap, 4u);
        const uint32_t *u1 = qw_pdf_layout_unicode(snap, s1->unicode_offset,
                                                   s1->unicode_count);
        const uint32_t *u4 = qw_pdf_layout_unicode(snap, s4->unicode_offset,
                                                   s4->unicode_count);
        CHECK(s1->unicode_count == 1u && u1 != NULL && u1[0] == 0x20000u);
        CHECK(s1->byte_length == 2u && s1->span == 4u);
        CHECK(u4 != NULL && s4->unicode_count == 1u && u4[0] == 0x1F600u);
        CHECK(s4->code == 0x0005u);
        /* variation selector U+FE01 is a combining mark and merges. */
        CHECK(u1 != NULL && s2->unicode_count == 1u &&
              qw_pdf_layout_unicode(snap, s2->unicode_offset, 1u)[0] ==
                  0xFE01u);
    }
    {
        const QwPdfLayoutCluster *c1 = cluster_at(snap, 1u);
        const QwPdfLayoutGlyph *g2 = qw_pdf_layout_glyph(snap, 2u);
        CHECK(c1 != NULL && g2 != NULL);
        CHECK(c1->source_count == 2u && c1->glyph_count == 2u);
        CHECK((c1->flags & QW_PDF_LAYOUT_CLUSTER_FLAG_COMBINING) != 0u);
        CHECK(nearl(c1->origin.x, 17.2, 1e-6));
        CHECK(nearl(c1->advance.dx, 12.0, 1e-6));
        CHECK((g2->flags & QW_PDF_LAYOUT_GLYPH_FLAG_COMBINING) != 0u);
        CHECK((g2->flags & QW_PDF_LAYOUT_GLYPH_FLAG_ZERO_ADVANCE) != 0u);
        CHECK(nearl(g2->origin.x, 29.2, 1e-6));
    }
    CHECK(logical_scalars(snap, logical, 16u) == 5u);
    CHECK(memcmp(logical, want, sizeof(want)) == 0);
    /* Non-BMP scalars are real scalars (not surrogates) and UTF-16 expands
     * to surrogate pairs without ever splitting a pair at a cluster bound. */
    CHECK(logical_utf16_units(snap, units, 16u) == 7u);
    CHECK(memcmp(units, want_units, sizeof(want_units)) == 0);
    for (uint32_t i = 0u; i < 5u; ++i) {
        CHECK(!(logical[i] >= 0xD800u && logical[i] <= 0xDFFFu));
        CHECK(logical[i] <= 0x10FFFFu);
    }
    CHECK(cluster_at(snap, 1u)->logical_index == 1u);
    CHECK(cluster_at(snap, 3u)->logical_index == 3u);
    qw_pdf_layout_snapshot_destroy(&snap);
    qw_report_destroy(report);
}

static void test_actualtext(void) {
    QwPdfLayoutSnapshot *snap = NULL;
    QwPdfLayoutInfo info;
    QwReport *report = qw_report_create();
    QwError error;
    uint32_t logical[32];
    static const uint32_t want[17] = {
        0x41u, 0x6Cu, 0x70u, 0x68u, 0x61u, 0x74u, 0x77u, 0x6Fu,
        0x48u, 0x69u, 0x4Eu, 0x61u, 0x6Du, 0x65u, 0x64u, 0x43u, 0x44u};
    int status = build_complex_named(QW_T10_COMPLEX_DIR, "t10_actualtext.pdf",
                                     &snap, report, &error);
    CHECK(status == QW_STATUS_OK && snap != NULL);
    CHECK(qw_pdf_layout_snapshot_validate(snap, NULL) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_snapshot_info(snap, &info) == QW_STATUS_OK);
    CHECK(info.source_count == 7u && info.glyph_count == 6u &&
          info.cluster_count == 6u);
    CHECK(report_warning_count(report, "pdf/complex/actual_text_invalid") == 1);
    CHECK(report_warning_count(report, "pdf/complex/actual_text_no_source") ==
          0);
    /* c0: drawn A replaced by "Alpha" */
    CHECK(cluster_scalars_eq(snap, 0u,
                             (const uint32_t[]){0x41u, 0x6Cu, 0x70u, 0x68u,
                                                0x61u}, 5u));
    /* c1: drawn A B replaced by UTF-16BE "two" (2 sources, 2 glyphs) */
    CHECK(cluster_scalars_eq(snap, 1u,
                             (const uint32_t[]){0x74u, 0x77u, 0x6Fu}, 3u));
    /* c2: Tr3 invisible X replaced by "Hi" -> glyphless semantic-only */
    CHECK(cluster_scalars_eq(snap, 2u, (const uint32_t[]){0x48u, 0x69u}, 2u));
    /* c3: /Properties /MC0 named list -> "Named" */
    CHECK(cluster_scalars_eq(snap, 3u,
                             (const uint32_t[]){0x4Eu, 0x61u, 0x6Du, 0x65u,
                                                0x64u}, 5u));
    /* c4: plain C keeps its code mapping */
    CHECK(cluster_scalars_eq(snap, 4u, (const uint32_t[]){0x43u}, 1u));
    /* c5: invalid UTF-16BE ActualText -> never guessed; source mapping kept */
    CHECK(cluster_scalars_eq(snap, 5u, (const uint32_t[]){0x44u}, 1u));
    {
        const QwPdfLayoutCluster *c0 = cluster_at(snap, 0u);
        const QwPdfLayoutCluster *c1 = cluster_at(snap, 1u);
        const QwPdfLayoutCluster *c2 = cluster_at(snap, 2u);
        const QwPdfLayoutCluster *c3 = cluster_at(snap, 3u);
        const QwPdfLayoutCluster *c5 = cluster_at(snap, 5u);
        CHECK(c0 != NULL && c1 != NULL && c2 != NULL && c3 != NULL &&
              c5 != NULL);
        CHECK(c0->mapping_source == QW_PDF_LAYOUT_MAP_ACTUAL_TEXT);
        CHECK(c0->confidence == QW_PDF_LAYOUT_CONFIDENCE_EXACT);
        CHECK((c0->flags & QW_PDF_LAYOUT_CLUSTER_FLAG_ACTUAL_TEXT) != 0u);
        CHECK(c0->glyph_count == 1u && c0->source_count == 1u);
        CHECK(nearl(c0->origin.x, 10.0, 1e-6));
        CHECK(nearl(c0->advance.dx, 8.004, 1e-6));
        CHECK(c0->visibility == QW_PDF_LAYOUT_VISIBILITY_VISIBLE);
        CHECK(c0->ink_flags == QW_PDF_LAYOUT_INK_VALID);
        CHECK(nearl(c0->ink_bounds.x0, 8.008, 1e-6));
        CHECK(nearl(c0->ink_bounds.x1, 22.0, 1e-6));
        CHECK(c0->direction == QW_PDF_LAYOUT_DIRECTION_LTR);
        /* c1 spans two glyphs; advance is their sum; ink is their union. */
        CHECK(c1->source_count == 2u && c1->glyph_count == 2u);
        CHECK(nearl(c1->origin.x, 18.004, 1e-6));
        CHECK(nearl(c1->advance.dx, 16.008, 1e-6));
        CHECK(nearl(c1->ink_bounds.x0, 16.012, 1e-6));
        CHECK(nearl(c1->ink_bounds.x1, 38.008, 1e-6));
        /* c2: glyphless SEMANTIC_ONLY ActualText (T02 sample convention) */
        CHECK(c2->glyph_count == 0u && c2->source_count == 1u);
        CHECK(c2->visibility == QW_PDF_LAYOUT_VISIBILITY_SEMANTIC_ONLY);
        CHECK((c2->flags & QW_PDF_LAYOUT_CLUSTER_FLAG_GLYPHLESS) != 0u);
        CHECK((c2->flags & QW_PDF_LAYOUT_CLUSTER_FLAG_SEMANTIC_ONLY) != 0u);
        CHECK((c2->flags & QW_PDF_LAYOUT_CLUSTER_FLAG_ACTUAL_TEXT) != 0u);
        CHECK(c2->ink_flags == QW_PDF_LAYOUT_INK_EMPTY);
        CHECK(c2->ink_bounds.x0 == 0.0 && c2->ink_bounds.x1 == 0.0);
        CHECK(nearl(c2->origin.x, 34.012, 1e-6));
        CHECK(nearl(c2->advance.dx, 8.004, 1e-6));
        CHECK(nearl(c2->selection_quad.corner[1].x, 42.016, 1e-6));
        /* c3 from the named /Properties resource */
        CHECK(c3->mapping_source == QW_PDF_LAYOUT_MAP_ACTUAL_TEXT);
        CHECK(nearl(c3->origin.x, 42.016, 1e-6));
        CHECK(nearl(c3->advance.dx, 8.664, 1e-6));
        /* c5: invalid ActualText falls back to the code mapping, not guessed */
        CHECK(c5->mapping_source == QW_PDF_LAYOUT_MAP_ENCODING_BASE);
        CHECK(c5->confidence == QW_PDF_LAYOUT_CONFIDENCE_DERIVED);
        CHECK((c5->flags & QW_PDF_LAYOUT_CLUSTER_FLAG_ACTUAL_TEXT) == 0u);
        CHECK(nearl(c5->origin.x, 59.344, 1e-6));
    }
    /* Sources: raw mapping preserved; X lost its glyph and is GLYPHLESS;
     * sources covered by a valid ActualText carry ACTUAL_TEXT; the invalid
     * span does not mark source D. */
    {
        const QwPdfLayoutSourceChar *s0 = qw_pdf_layout_source(snap, 0u);
        const QwPdfLayoutSourceChar *s2 = qw_pdf_layout_source(snap, 2u);
        const QwPdfLayoutSourceChar *s3 = qw_pdf_layout_source(snap, 3u);
        const QwPdfLayoutSourceChar *s6 = qw_pdf_layout_source(snap, 6u);
        const uint32_t *u0 = qw_pdf_layout_unicode(snap, s0->unicode_offset,
                                                   s0->unicode_count);
        CHECK(u0 != NULL && s0->unicode_count == 1u && u0[0] == 0x41u);
        CHECK(s0->mapping_source == QW_PDF_LAYOUT_MAP_ENCODING_BASE);
        CHECK(s0->confidence == QW_PDF_LAYOUT_CONFIDENCE_DERIVED);
        CHECK((s0->flags & QW_PDF_LAYOUT_SOURCE_FLAG_ACTUAL_TEXT) != 0u);
        CHECK((s2->flags & QW_PDF_LAYOUT_SOURCE_FLAG_ACTUAL_TEXT) != 0u);
        CHECK(s3->glyph_count == 0u && s3->glyph_first == 0u);
        CHECK((s3->flags & QW_PDF_LAYOUT_SOURCE_FLAG_GLYPHLESS) != 0u);
        CHECK((s3->flags & QW_PDF_LAYOUT_SOURCE_FLAG_ACTUAL_TEXT) != 0u);
        CHECK((s6->flags & QW_PDF_LAYOUT_SOURCE_FLAG_ACTUAL_TEXT) == 0u);
        CHECK(s6->glyph_count == 1u);
    }
    CHECK(logical_scalars(snap, logical, 32u) == 17u);
    CHECK(memcmp(logical, want, sizeof(want)) == 0);
    for (uint32_t i = 0u; i < 6u; ++i) {
        CHECK(cluster_at(snap, i)->logical_index == i);
    }
    qw_pdf_layout_snapshot_destroy(&snap);
    qw_report_destroy(report);
}

static void test_unmapped_preserved(void) {
    QwPdfLayoutSnapshot *snap = NULL;
    QwPdfLayoutInfo info;
    QwReport *report = qw_report_create();
    QwError error;
    uint32_t logical[8];
    int status = build_complex_named(QW_T10_FIXTURE_DIR,
                                     "mapping/type0-no-tounicode.pdf", &snap,
                                     report, &error);
    CHECK(status == QW_STATUS_OK && snap != NULL);
    CHECK(qw_pdf_layout_snapshot_validate(snap, NULL) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_snapshot_info(snap, &info) == QW_STATUS_OK);
    CHECK(info.cluster_count == 2u && info.glyph_count == 2u &&
          info.source_count == 2u);
    for (uint32_t i = 0u; i < 2u; ++i) {
        const QwPdfLayoutCluster *c = cluster_at(snap, i);
        const QwPdfLayoutSourceChar *s = qw_pdf_layout_source(snap, i);
        CHECK(c != NULL && s != NULL);
        if (c == NULL || s == NULL) {
            continue;
        }
        CHECK(c->unicode_count == 0u);
        CHECK(c->mapping_source == QW_PDF_LAYOUT_MAP_NONE);
        CHECK(c->confidence == QW_PDF_LAYOUT_CONFIDENCE_UNKNOWN);
        CHECK((c->flags & QW_PDF_LAYOUT_CLUSTER_FLAG_UNMAPPED) != 0u);
        CHECK(s->unicode_count == 0u);
        CHECK(s->mapping_source == QW_PDF_LAYOUT_MAP_NONE);
        CHECK(s->confidence == QW_PDF_LAYOUT_CONFIDENCE_UNKNOWN);
        CHECK(c->visibility == QW_PDF_LAYOUT_VISIBILITY_VISIBLE);
        /* drawable and locatable although the text is unknown */
        CHECK(c->glyph_count == 1u);
        CHECK(nearl(c->origin.x, i == 0u ? 10.0 : 22.0, 1e-6));
        CHECK(nearl(c->advance.dx, 12.0, 1e-6));
    }
    /* logical copy contributes no invented text */
    CHECK(logical_scalars(snap, logical, 8u) == 0u);
    qw_pdf_layout_snapshot_destroy(&snap);
    qw_report_destroy(report);
}

static void test_layout_mapping_t04(void) {
    QwPdfLayoutSnapshot *snap = NULL;
    QwPdfLayoutSnapshot *complex = NULL;
    QwPdfLayoutInfo info;
    QwReport *report = qw_report_create();
    QwError error;
    QwArena *arena;
    QwPdfComplexOptions complex_options;
    uint32_t logical[64];
    char path[1024];
    static const uint32_t want[24] = {
        0x41u, 0x42u, 0x43u, 0x58u, 0x59u, 0x5Au, 0x1F600u, 0x66u, 0x69u,
        0x61u, 0x62u, 0x4E2Du, 0x1F600u, 0x41u, 0x4E2Du, 0x6587u,
        0xC1u, 0xE9u, 0x58u, 0x20ACu, 0x67u, 0x41u, 0x42u, 0xE9u};
    int status;
    uint32_t i;
    fixture_path(path, sizeof(path), QW_T10_FIXTURE_DIR,
                 "mapping/layout-mapping.pdf");
    /* T09 owns the F2 Identity-V run: the unified K1 base now carries all
     * 26 codes (14 F1 + 2 F2 + 6 F3 + 4 F4).  T10 is horizontal-only, so
     * the complex refinement must reject this page instead of re-emitting
     * the vertical run as horizontal clusters (checked at the end). */
    status = build_base(path, &snap, &error);
    CHECK(status == QW_STATUS_OK && snap != NULL);
    CHECK(qw_pdf_layout_snapshot_validate(snap, NULL) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_snapshot_info(snap, &info) == QW_STATUS_OK);
    CHECK(info.source_count == 26u && info.glyph_count == 26u &&
          info.cluster_count == 26u);
    /* Mixed 1/2/3/4-byte codes and spans (F1). */
    CHECK(qw_pdf_layout_source(snap, 0u)->byte_length == 1u &&
          qw_pdf_layout_source(snap, 0u)->span == 2u);
    CHECK(qw_pdf_layout_source(snap, 6u)->byte_length == 2u &&
          qw_pdf_layout_source(snap, 6u)->span == 4u);
    CHECK(qw_pdf_layout_source(snap, 12u)->byte_length == 3u &&
          qw_pdf_layout_source(snap, 12u)->span == 6u);
    CHECK(qw_pdf_layout_source(snap, 13u)->byte_length == 4u &&
          qw_pdf_layout_source(snap, 13u)->span == 8u);
    /* Surrogate pairs / multi-scalar ToUnicode: one source, one glyph. */
    CHECK(cluster_scalars_eq(snap, 6u, (const uint32_t[]){0x1F600u}, 1u));
    CHECK(cluster_scalars_eq(snap, 7u, (const uint32_t[]){0x66u, 0x69u}, 2u));
    CHECK(cluster_at(snap, 7u)->glyph_count == 1u);
    CHECK(cluster_scalars_eq(snap, 12u, (const uint32_t[]){0x4E2Du}, 1u));
    CHECK(cluster_scalars_eq(snap, 13u,
                             (const uint32_t[]){0x1F600u, 0x41u}, 2u));
    /* 8005/8006 stay unmapped, never invented. */
    CHECK(cluster_scalars_eq(snap, 10u, NULL, 0u));
    CHECK(cluster_scalars_eq(snap, 11u, NULL, 0u));
    CHECK((cluster_at(snap, 10u)->flags &
           QW_PDF_LAYOUT_CLUSTER_FLAG_UNMAPPED) != 0u);
    CHECK(cluster_at(snap, 10u)->mapping_source == QW_PDF_LAYOUT_MAP_NONE);
    CHECK(cluster_at(snap, 10u)->confidence ==
          QW_PDF_LAYOUT_CONFIDENCE_UNKNOWN);
    /* F2 (Identity-V, T09): vertical TTB records in the unified base. */
    CHECK(cluster_scalars_eq(snap, 14u, (const uint32_t[]){0x4E2Du}, 1u));
    CHECK(cluster_scalars_eq(snap, 15u, (const uint32_t[]){0x6587u}, 1u));
    CHECK(cluster_at(snap, 14u)->writing_mode ==
          QW_PDF_LAYOUT_WRITING_VERTICAL);
    CHECK(cluster_at(snap, 15u)->writing_mode ==
          QW_PDF_LAYOUT_WRITING_VERTICAL);
    CHECK(cluster_at(snap, 14u)->direction == QW_PDF_LAYOUT_DIRECTION_TTB);
    CHECK(cluster_at(snap, 15u)->direction == QW_PDF_LAYOUT_DIRECTION_TTB);
    CHECK((cluster_at(snap, 14u)->flags &
           QW_PDF_LAYOUT_CLUSTER_FLAG_VERTICAL) != 0u);
    CHECK((cluster_at(snap, 15u)->flags &
           QW_PDF_LAYOUT_CLUSTER_FLAG_VERTICAL) != 0u);
    /* F3: Differences, ToUnicode override and BaseEncoding FALLBACK; the
     * two F2 codes shift the old F3/F4 indices by two. */
    CHECK(cluster_scalars_eq(snap, 16u, (const uint32_t[]){0xC1u}, 1u));
    CHECK(cluster_at(snap, 16u)->mapping_source ==
          QW_PDF_LAYOUT_MAP_ENCODING_DIFFERENCES);
    CHECK(cluster_scalars_eq(snap, 17u, (const uint32_t[]){0xE9u}, 1u));
    CHECK(cluster_scalars_eq(snap, 18u, (const uint32_t[]){0x58u}, 1u));
    CHECK(cluster_at(snap, 18u)->mapping_source ==
          QW_PDF_LAYOUT_MAP_TO_UNICODE);
    CHECK(cluster_scalars_eq(snap, 19u, (const uint32_t[]){0x20ACu}, 1u));
    CHECK(cluster_at(snap, 20u)->mapping_source == QW_PDF_LAYOUT_MAP_NONE);
    CHECK(cluster_scalars_eq(snap, 21u, (const uint32_t[]){0x67u}, 1u));
    CHECK(cluster_at(snap, 21u)->mapping_source ==
          QW_PDF_LAYOUT_MAP_ENCODING_BASE);
    CHECK(cluster_at(snap, 21u)->confidence ==
          QW_PDF_LAYOUT_CONFIDENCE_FALLBACK);
    /* F4: TrueType cmap mapping, plus the unmapped C. */
    CHECK(cluster_scalars_eq(snap, 22u, (const uint32_t[]){0x41u}, 1u));
    CHECK(cluster_at(snap, 22u)->mapping_source ==
          QW_PDF_LAYOUT_MAP_FONT_CMAP);
    CHECK(cluster_scalars_eq(snap, 23u, (const uint32_t[]){0x42u}, 1u));
    CHECK(cluster_scalars_eq(snap, 24u, (const uint32_t[]){0xE9u}, 1u));
    CHECK(cluster_at(snap, 25u)->mapping_source == QW_PDF_LAYOUT_MAP_NONE);
    CHECK((cluster_at(snap, 25u)->flags &
           QW_PDF_LAYOUT_CLUSTER_FLAG_UNMAPPED) != 0u);
    /* Logical order of the base: paint order, F1 + F2 + F3 + F4. */
    {
        uint32_t count = logical_scalars(snap, logical, 64u);
        uint32_t seen = 0u;
        for (i = 0u; i < count; ++i) {
            if (logical[i] == 0x6587u) {
                seen++;
            }
        }
        CHECK(seen == 1u);
        CHECK(count == 24u);
        CHECK(memcmp(logical, want, sizeof(want)) == 0);
    }
    for (i = 0u; i < 26u; ++i) {
        CHECK(qw_pdf_layout_cluster_for_logical(snap, i) == i);
        if (i == 14u || i == 15u) {
            CHECK(cluster_at(snap, i)->direction ==
                  QW_PDF_LAYOUT_DIRECTION_TTB);
        } else {
            CHECK(cluster_at(snap, i)->direction ==
                  QW_PDF_LAYOUT_DIRECTION_LTR);
            CHECK(cluster_at(snap, i)->writing_mode ==
                  QW_PDF_LAYOUT_WRITING_HORIZONTAL);
        }
    }
    /* Horizontal-only T10 rejects the whole vertical-bearing page: both
     * refine(base) and build_page() fail with UNSUPPORTED and no snapshot,
     * leaving the base intact. */
    qw_pdf_complex_options_init(&complex_options);
    arena = qw_arena_create(262144u);
    CHECK(arena != NULL);
    if (arena != NULL) {
        qw_error_clear(&error);
        status = qw_pdf_complex_layout_refine(snap, NULL, NULL, arena,
                                              &complex_options, report,
                                              &complex, &error);
        CHECK(status == QW_STATUS_ERR_UNSUPPORTED);
        CHECK(complex == NULL);
        qw_arena_destroy(arena);
    }
    complex = NULL;
    qw_error_clear(&error);
    status = build_complex(path, &complex, report, &error);
    CHECK(status == QW_STATUS_ERR_UNSUPPORTED);
    CHECK(complex == NULL);
    qw_pdf_layout_snapshot_destroy(&snap);
    qw_report_destroy(report);
}

static void test_vertical_base_rejected(void) {
    QwPdfLayoutSnapshot *base = NULL;
    QwPdfLayoutSnapshot *complex = NULL;
    QwPdfLayoutInfo info;
    QwReport *report = qw_report_create();
    QwError error;
    QwArena *arena;
    QwPdfComplexOptions options;
    char path[1024];
    int status;
    fixture_path(path, sizeof(path), QW_T10_FIXTURE_DIR,
                 "vertical/t09_vertical_columns.pdf");
    status = build_base(path, &base, &error);
    CHECK(status == QW_STATUS_OK && base != NULL);
    CHECK(qw_pdf_layout_snapshot_validate(base, NULL) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_snapshot_info(base, &info) == QW_STATUS_OK);
    CHECK(info.cluster_count > 0u);
    if (info.cluster_count > 0u) {
        CHECK(cluster_at(base, 0u)->writing_mode ==
              QW_PDF_LAYOUT_WRITING_VERTICAL);
    }
    qw_pdf_complex_options_init(&options);
    arena = qw_arena_create(262144u);
    CHECK(arena != NULL);
    if (arena != NULL) {
        qw_error_clear(&error);
        status = qw_pdf_complex_layout_refine(base, NULL, NULL, arena,
                                              &options, report, &complex,
                                              &error);
        CHECK(status == QW_STATUS_ERR_UNSUPPORTED);
        CHECK(complex == NULL);
        qw_arena_destroy(arena);
    }
    complex = NULL;
    qw_error_clear(&error);
    status = build_complex(path, &complex, report, &error);
    CHECK(status == QW_STATUS_ERR_UNSUPPORTED);
    CHECK(complex == NULL);
    qw_pdf_layout_snapshot_destroy(&base);
    qw_report_destroy(report);
}

static void test_refine_api_and_options(void) {
    QwPdfLayoutSnapshot *base = NULL;
    QwPdfLayoutSnapshot *refined = NULL;
    QwPdfLayoutSnapshot *direct = NULL;
    QwPdfComplexOptions options;
    QwPdfComplexOptions bad;
    QwReport *report = qw_report_create();
    QwError error;
    Loaded loaded;
    char path[1024];

    fixture_path(path, sizeof(path), QW_T10_COMPLEX_DIR,
                 "t10_arabic_rtl.pdf");
    CHECK(loaded_open(path, &loaded));
    qw_error_clear(&error);
    CHECK(qw_pdf_layout_build_page(loaded.doc, loaded.page, loaded.arena,
                                   NULL, NULL, &base, &error) == QW_STATUS_OK);
    CHECK(base != NULL);
    qw_pdf_complex_options_init(&options);
    CHECK(options.struct_size == sizeof(options));
    CHECK(options.flags == 0u && options.reserved == 0u);
    qw_error_clear(&error);
    CHECK(qw_pdf_complex_layout_refine(base, loaded.doc, loaded.page,
                                       loaded.arena, &options, report,
                                       &refined, &error) == QW_STATUS_OK);
    CHECK(refined != NULL);
    CHECK(qw_pdf_layout_snapshot_validate(refined, NULL) == QW_STATUS_OK);
    /* refine is equivalent to build_page on the same document */
    qw_error_clear(&error);
    CHECK(build_complex(path, &direct, report, &error) == QW_STATUS_OK);
    CHECK(direct != NULL);
    {
        QwPdfLayoutInfo a, b;
        CHECK(qw_pdf_layout_snapshot_info(refined, &a) == QW_STATUS_OK);
        CHECK(qw_pdf_layout_snapshot_info(direct, &b) == QW_STATUS_OK);
        CHECK(a.cluster_count == b.cluster_count &&
              a.source_count == b.source_count &&
              a.glyph_count == b.glyph_count);
        for (uint32_t i = 0u; i < a.cluster_count; ++i) {
            const QwPdfLayoutCluster *ca = cluster_at(refined, i);
            const QwPdfLayoutCluster *cb = cluster_at(direct, i);
            CHECK(ca != NULL && cb != NULL);
            CHECK(ca->unicode_count == cb->unicode_count);
            CHECK(ca->flags == cb->flags && ca->direction == cb->direction);
            CHECK(ca->logical_index == cb->logical_index);
            CHECK(nearl(ca->origin.x, cb->origin.x, 1e-9));
        }
    }
    qw_pdf_layout_snapshot_destroy(&refined);
    /* Invalid arguments and options are rejected atomically. */
    qw_error_clear(&error);
    CHECK(qw_pdf_complex_layout_refine(base, loaded.doc, loaded.page,
                                       loaded.arena, &options, report, NULL,
                                       &error) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    qw_error_clear(&error);
    {
        QwPdfLayoutSnapshot *guard = (QwPdfLayoutSnapshot *)&options;
        CHECK(qw_pdf_complex_layout_refine(NULL, loaded.doc, loaded.page,
                                           loaded.arena, &options, report,
                                           &guard, &error) ==
              QW_STATUS_ERR_INVALID_ARGUMENT);
        CHECK(guard == NULL);
    }
    bad = options;
    bad.flags = 1u;
    qw_error_clear(&error);
    CHECK(qw_pdf_complex_layout_refine(base, loaded.doc, loaded.page,
                                       loaded.arena, &bad, report, &refined,
                                       &error) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(refined == NULL);
    CHECK(strcmp(error.code, QW_PDF_COMPLEX_ERROR_INVALID_ARGUMENT) == 0);
    qw_error_clear(&error);
    CHECK(qw_pdf_complex_layout_build_page(loaded.doc, loaded.page,
                                           loaded.arena, NULL, &bad, report,
                                           &refined, &error) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(refined == NULL);
    /* A NULL document/page still resolves inline ActualText but not named
     * /Properties lists (documented scope): c3 "Named" becomes "N". */
    loaded_close(&loaded);
    fixture_path(path, sizeof(path), QW_T10_COMPLEX_DIR,
                 "t10_actualtext.pdf");
    CHECK(loaded_open(path, &loaded));
    qw_pdf_layout_snapshot_destroy(&base);
    qw_error_clear(&error);
    CHECK(qw_pdf_layout_build_page(loaded.doc, loaded.page, loaded.arena,
                                   NULL, NULL, &base, &error) == QW_STATUS_OK);
    qw_pdf_layout_snapshot_destroy(&refined);
    refined = NULL;
    qw_error_clear(&error);
    CHECK(qw_pdf_complex_layout_refine(base, NULL, NULL, loaded.arena,
                                       &options, report, &refined,
                                       &error) == QW_STATUS_OK);
    CHECK(refined != NULL);
    CHECK(cluster_scalars_eq(refined, 0u,
                             (const uint32_t[]){0x41u, 0x6Cu, 0x70u, 0x68u,
                                                0x61u}, 5u));
    CHECK(cluster_scalars_eq(refined, 1u,
                             (const uint32_t[]){0x74u, 0x77u, 0x6Fu}, 3u));
    CHECK(cluster_scalars_eq(refined, 2u, (const uint32_t[]){0x48u, 0x69u},
                             2u));
    CHECK(cluster_scalars_eq(refined, 3u, (const uint32_t[]){0x4Eu}, 1u));
    CHECK(cluster_scalars_eq(refined, 5u, (const uint32_t[]){0x44u}, 1u));
    qw_pdf_layout_snapshot_destroy(&refined);
    qw_pdf_layout_snapshot_destroy(&base);
    qw_pdf_layout_snapshot_destroy(&direct);
    loaded_close(&loaded);
    qw_report_destroy(report);
}

static void test_no_glyph_invention(void) {
    /* Every fixture: cluster glyph counts and source/glyph partition hold;
     * T10 never invents glyphs, it only drops INVISIBLE glyphs under a valid
     * /ActualText.  For the visible fixtures the base glyph count is kept. */
    static const struct {
        const char *dir;
        const char *file;
        uint32_t glyphs;
    } cases[] = {
        {QW_T10_COMPLEX_DIR, "t10_ligature_latin.pdf", 4u},
        {QW_T10_COMPLEX_DIR, "t10_combining_acute.pdf", 4u},
        {QW_T10_COMPLEX_DIR, "t10_arabic_rtl.pdf", 5u},
        {QW_T10_COMPLEX_DIR, "t10_hebrew_digits.pdf", 7u},
        {QW_T10_COMPLEX_DIR, "t10_latin_hebrew.pdf", 7u},
        {QW_T10_COMPLEX_DIR, "t10_devanagari.pdf", 4u},
        {QW_T10_COMPLEX_DIR, "t10_extb_nobmp.pdf", 5u},
    };
    for (size_t i = 0u; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        QwPdfLayoutSnapshot *base = NULL;
        QwPdfLayoutSnapshot *complex = NULL;
        QwPdfLayoutInfo bi, ci;
        QwError error;
        char path[1024];
        fixture_path(path, sizeof(path), cases[i].dir, cases[i].file);
        CHECK(build_base(path, &base, &error) == QW_STATUS_OK);
        CHECK(build_complex(path, &complex, NULL, &error) == QW_STATUS_OK);
        CHECK(base != NULL && complex != NULL);
        if (base == NULL || complex == NULL) {
            continue;
        }
        CHECK(qw_pdf_layout_snapshot_info(base, &bi) == QW_STATUS_OK);
        CHECK(qw_pdf_layout_snapshot_info(complex, &ci) == QW_STATUS_OK);
        CHECK(bi.glyph_count == cases[i].glyphs);
        CHECK(ci.glyph_count == cases[i].glyphs);
        CHECK(bi.source_count == ci.source_count);
        CHECK(ci.cluster_count <= bi.cluster_count);
        /* Painted glyph geometry and paint order are byte-for-byte preserved. */
        for (uint32_t g = 0u; g < bi.glyph_count && g < ci.glyph_count; ++g) {
            const QwPdfLayoutGlyph *a = qw_pdf_layout_glyph(base, g);
            const QwPdfLayoutGlyph *b = qw_pdf_layout_glyph(complex, g);
            CHECK(a != NULL && b != NULL);
            if (a == NULL || b == NULL) {
                continue;
            }
            CHECK(a->origin.x == b->origin.x && a->origin.y == b->origin.y);
            CHECK(a->advance.dx == b->advance.dx &&
                  a->advance.dy == b->advance.dy);
            CHECK(a->matrix.a == b->matrix.a && a->matrix.b == b->matrix.b &&
                  a->matrix.c == b->matrix.c && a->matrix.d == b->matrix.d &&
                  a->matrix.e == b->matrix.e && a->matrix.f == b->matrix.f);
            CHECK(a->gid == b->gid && a->font == b->font);
            CHECK(a->source_first == b->source_first);
        }
        qw_pdf_layout_snapshot_destroy(&base);
        qw_pdf_layout_snapshot_destroy(&complex);
    }
}

int main(void) {
    test_ligature();
    test_combining();
    test_arabic();
    test_hebrew_digits();
    test_latin_hebrew();
    test_bidi_bracket_pairs();
    test_bidi_brackets();
    test_devanagari();
    test_extb_nobmp();
    test_actualtext();
    test_unmapped_preserved();
    test_layout_mapping_t04();
    test_vertical_base_rejected();
    test_refine_api_and_options();
    test_no_glyph_invention();
    if (g_failures != 0) {
        fprintf(stderr, "pdf_complex_text_test: %d failure(s)\n",
                g_failures);
        return 1;
    }
    printf("pdf_complex_text_test: ok\n");
    return 0;
}
