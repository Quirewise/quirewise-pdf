/*
 * Tests for the K1 unified glyph layout model (pdf_layout.h).
 *
 * Covers the public contract with only public headers:
 *  - version/ABI queries and struct-size assertions (compile time);
 *  - one-to-many, many-to-one, zero-advance and rotated/Form hand samples;
 *  - glyphless text and drawable glyphs without Unicode;
 *  - immutable snapshot lifetime, retain/release/destroy, stale-handle policy;
 *  - limits, truncated/out-of-range records, mapping/geometry/cluster errors;
 *  - empty page -> QW_STATUS_ERR_EMPTY; failure-state latching.
 */

#include "quirewise/pdf/pdf.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static int g_failures = 0;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
            ++g_failures;                                                    \
        }                                                                    \
    } while (0)

#define CHECK_NEAR(a, b) CHECK(fabs((double)(a) - (double)(b)) <= 1e-9)

#define EXPECT_FAIL(expr, want_status, want_code)                            \
    do {                                                                     \
        QwStatus st_ = (expr);                                               \
        if (st_ != (want_status)) {                                          \
            fprintf(stderr, "FAIL %s:%d: status %d != %d code=%s (%s)\n",    \
                    __FILE__, __LINE__, (int)st_, (int)(want_status),        \
                    err.code, #expr);                                        \
            ++g_failures;                                                    \
        } else if (strcmp(err.code, (want_code)) != 0) {                     \
            fprintf(stderr, "FAIL %s:%d: code %s != %s (%s)\n", __FILE__,    \
                    __LINE__, err.code, (want_code), #expr);                 \
            ++g_failures;                                                    \
        }                                                                    \
    } while (0)

/* ---- Shared small helpers ------------------------------------------------ */

static QwPdfLayoutPageInfo page_info(void) {
    QwPdfLayoutPageInfo page;
    memset(&page, 0, sizeof(page));
    page.struct_size = sizeof(page);
    page.page_index = 0u;
    page.page_count = 1u;
    page.media_box.x1 = 100.0;
    page.media_box.y1 = 100.0;
    page.crop_box = page.media_box;
    page.rotation = 0;
    page.user_unit = 1.0;
    return page;
}

static QwPdfLayoutMatrix identity_matrix(void) {
    QwPdfLayoutMatrix m;
    m.a = 1.0; m.b = 0.0; m.c = 0.0; m.d = 1.0; m.e = 0.0; m.f = 0.0;
    return m;
}

static QwPdfLayoutQuad make_quad(double ox, double oy, double ax, double ay,
                                 double ux, double uy) {
    QwPdfLayoutQuad q;
    q.corner[0].x = ox; q.corner[0].y = oy;
    q.corner[1].x = ox + ax; q.corner[1].y = oy + ay;
    q.corner[2].x = ox + ax + ux; q.corner[2].y = oy + ay + uy;
    q.corner[3].x = ox + ux; q.corner[3].y = oy + uy;
    return q;
}

static QwPdfLayoutRect make_rect(double x0, double y0, double x1, double y1) {
    QwPdfLayoutRect r;
    r.x0 = x0; r.y0 = y0; r.x1 = x1; r.y1 = y1;
    return r;
}

static QwPdfLayoutScopeDesc scope_desc(const uint8_t *content, size_t size) {
    QwPdfLayoutScopeDesc d;
    memset(&d, 0, sizeof(d));
    d.kind = QW_PDF_LAYOUT_SCOPE_PAGE_CONTENT;
    d.parent = QW_PDF_LAYOUT_NO_SCOPE;
    d.form_matrix = identity_matrix();
    d.content = content;
    d.content_size = size;
    return d;
}

static QwPdfLayoutFontDesc font_desc(void) {
    QwPdfLayoutFontDesc d;
    memset(&d, 0, sizeof(d));
    d.kind = QW_PDF_LAYOUT_FONT_TRUETYPE;
    d.embedding = QW_PDF_LAYOUT_FONT_EMBEDDING_EMBEDDED;
    d.source = QW_PDF_LAYOUT_FONT_SOURCE_EMBEDDED;
    d.units_per_em = 1000u;
    d.resource_name = "F1";
    d.base_name = "SampleSans";
    d.family_name = "Sample Sans";
    return d;
}

static QwPdfLayoutSourceDesc source_desc(uint64_t offset, uint32_t span,
                                         uint8_t byte0, uint32_t font,
                                         uint32_t cid, uint32_t cluster,
                                         uint32_t glyph_first,
                                         uint32_t glyph_count,
                                         const uint32_t *unicode,
                                         uint32_t unicode_count,
                                         QwPdfLayoutMappingSource mapping,
                                         QwPdfLayoutConfidence confidence,
                                         uint32_t flags) {
    QwPdfLayoutSourceDesc d;
    memset(&d, 0, sizeof(d));
    d.offset = offset;
    d.scope = 0u;
    d.font = font;
    d.cid = cid;
    d.flags = flags;
    d.span = span;
    d.byte_length = span; /* sample uses literal unescaped bytes */
    d.code_bytes[0] = byte0;
    d.mapping_source = mapping;
    d.confidence = confidence;
    d.unicode = unicode;
    d.unicode_count = unicode_count;
    d.cluster = cluster;
    d.glyph_first = glyph_first;
    d.glyph_count = glyph_count;
    return d;
}

static QwPdfLayoutGlyphDesc glyph_desc(uint32_t font, uint32_t cid,
                                       uint32_t gid, uint32_t cluster,
                                       uint32_t logical, uint32_t paint,
                                       uint32_t source_first,
                                       uint32_t source_count,
                                       const uint32_t *unicode,
                                       uint32_t unicode_count,
                                       QwPdfLayoutMappingSource mapping,
                                       QwPdfLayoutConfidence confidence,
                                       QwPdfLayoutVisibility visibility,
                                       QwPdfLayoutWritingMode writing,
                                       QwPdfLayoutDirection direction,
                                       uint32_t flags,
                                       QwPdfLayoutMatrix matrix,
                                       QwPdfLayoutPoint origin,
                                       QwPdfLayoutVector baseline,
                                       QwPdfLayoutVector advance,
                                       QwPdfLayoutQuad quad,
                                       uint32_t ink_flags,
                                       QwPdfLayoutRect ink) {
    QwPdfLayoutGlyphDesc d;
    memset(&d, 0, sizeof(d));
    d.font = font;
    d.cid = cid;
    d.gid = gid;
    d.cluster = cluster;
    d.logical_index = logical;
    d.paint_index = paint;
    d.source_first = source_first;
    d.source_count = source_count;
    d.flags = flags;
    d.ink_flags = ink_flags;
    d.mapping_source = mapping;
    d.confidence = confidence;
    d.visibility = visibility;
    d.writing_mode = writing;
    d.direction = direction;
    d.unicode = unicode;
    d.unicode_count = unicode_count;
    d.matrix = matrix;
    d.origin = origin;
    d.baseline = baseline;
    d.advance = advance;
    d.selection_quad = quad;
    d.ink_bounds = ink;
    return d;
}

static QwPdfLayoutClusterDesc cluster_desc(uint32_t logical, uint32_t paint,
                                           uint32_t source_first,
                                           uint32_t source_count,
                                           uint32_t glyph_first,
                                           uint32_t glyph_count,
                                           const uint32_t *unicode,
                                           uint32_t unicode_count,
                                           QwPdfLayoutMappingSource mapping,
                                           QwPdfLayoutConfidence confidence,
                                           QwPdfLayoutVisibility visibility,
                                           QwPdfLayoutWritingMode writing,
                                           QwPdfLayoutDirection direction,
                                           uint32_t flags,
                                           QwPdfLayoutPoint origin,
                                           QwPdfLayoutVector baseline,
                                           QwPdfLayoutVector advance,
                                           QwPdfLayoutQuad quad,
                                           uint32_t ink_flags,
                                           QwPdfLayoutRect ink) {
    QwPdfLayoutClusterDesc d;
    memset(&d, 0, sizeof(d));
    d.logical_index = logical;
    d.paint_index = paint;
    d.source_first = source_first;
    d.source_count = source_count;
    d.glyph_first = glyph_first;
    d.glyph_count = glyph_count;
    d.flags = flags;
    d.ink_flags = ink_flags;
    d.mapping_source = mapping;
    d.confidence = confidence;
    d.visibility = visibility;
    d.writing_mode = writing;
    d.direction = direction;
    d.unicode = unicode;
    d.unicode_count = unicode_count;
    d.origin = origin;
    d.baseline = baseline;
    d.advance = advance;
    d.selection_quad = quad;
    d.ink_bounds = ink;
    return d;
}

static QwPdfLayoutPoint point(double x, double y) {
    QwPdfLayoutPoint p;
    p.x = x; p.y = y;
    return p;
}

static QwPdfLayoutVector vector(double dx, double dy) {
    QwPdfLayoutVector v;
    v.dx = dx; v.dy = dy;
    return v;
}

static QwPdfLayoutMatrix matrix(double a, double b, double c, double d,
                                double e, double f) {
    QwPdfLayoutMatrix m;
    m.a = a; m.b = b; m.c = c; m.d = d; m.e = e; m.f = f;
    return m;
}

static int quad_is(const QwPdfLayoutQuad *q, double ox, double oy,
                   double ax, double ay, double ux, double uy) {
    QwPdfLayoutQuad e = make_quad(ox, oy, ax, ay, ux, uy);
    int i;
    for (i = 0; i < 4; ++i) {
        if (fabs(q->corner[i].x - e.corner[i].x) > 1e-9 ||
            fabs(q->corner[i].y - e.corner[i].y) > 1e-9) {
            return 0;
        }
    }
    return 1;
}

/* Builds a page with content "(A)", font F1, one source/glyph/cluster. */
static QwPdfLayoutBuilder *basic_builder(const QwPdfLayoutLimits *limits,
                                         QwError *error,
                                         uint32_t *out_source,
                                         uint32_t *out_glyph,
                                         uint32_t *out_cluster) {
    static const uint8_t content[] = "(A)";
    static const uint32_t unicode_a[1] = {0x41u};
    QwPdfLayoutPageInfo page = page_info();
    QwPdfLayoutBuilder *b = NULL;
    QwPdfLayoutScopeDesc sd = scope_desc(content, sizeof(content) - 1u);
    QwPdfLayoutFontDesc fd = font_desc();
    QwPdfLayoutSourceDesc srcd = source_desc(
        1u, 1u, 0x41u, 0u, QW_PDF_LAYOUT_NO_CID, 0u, 0u, 1u, unicode_a, 1u,
        QW_PDF_LAYOUT_MAP_ENCODING_BASE, QW_PDF_LAYOUT_CONFIDENCE_DERIVED, 0u);
    QwPdfLayoutGlyphDesc gd = glyph_desc(
        0u, QW_PDF_LAYOUT_NO_CID, 7u, 0u, 0u, 0u, 0u, 1u, unicode_a, 1u,
        QW_PDF_LAYOUT_MAP_ENCODING_BASE, QW_PDF_LAYOUT_CONFIDENCE_DERIVED,
        QW_PDF_LAYOUT_VISIBILITY_VISIBLE, QW_PDF_LAYOUT_WRITING_HORIZONTAL,
        QW_PDF_LAYOUT_DIRECTION_LTR, 0u,
        matrix(10.0, 0.0, 0.0, 10.0, 10.0, 50.0), point(10.0, 50.0),
        vector(1.0, 0.0), vector(5.0, 0.0),
        make_quad(10.0, 50.0, 5.0, 0.0, 0.0, 10.0),
        QW_PDF_LAYOUT_INK_VALID, make_rect(10.5, 50.0, 14.5, 57.0));
    QwPdfLayoutClusterDesc cd = cluster_desc(
        0u, 0u, 0u, 1u, 0u, 1u, unicode_a, 1u,
        QW_PDF_LAYOUT_MAP_ENCODING_BASE, QW_PDF_LAYOUT_CONFIDENCE_DERIVED,
        QW_PDF_LAYOUT_VISIBILITY_VISIBLE, QW_PDF_LAYOUT_WRITING_HORIZONTAL,
        QW_PDF_LAYOUT_DIRECTION_LTR, 0u, point(10.0, 50.0), vector(1.0, 0.0),
        vector(5.0, 0.0), make_quad(10.0, 50.0, 5.0, 0.0, 0.0, 10.0),
        QW_PDF_LAYOUT_INK_VALID, make_rect(10.5, 50.0, 14.5, 57.0));
    if (qw_pdf_layout_builder_create(&page, limits, &b, error) != QW_STATUS_OK) {
        return NULL;
    }
    if (qw_pdf_layout_builder_add_scope(b, &sd, NULL, error) != QW_STATUS_OK ||
        qw_pdf_layout_builder_add_font(b, &fd, NULL, error) != QW_STATUS_OK ||
        qw_pdf_layout_builder_add_source(b, &srcd, out_source, error) != QW_STATUS_OK ||
        qw_pdf_layout_builder_add_glyph(b, &gd, out_glyph, error) != QW_STATUS_OK ||
        qw_pdf_layout_builder_add_cluster(b, &cd, out_cluster, error) != QW_STATUS_OK) {
        qw_pdf_layout_builder_destroy(b);
        return NULL;
    }
    return b;
}

/* ---- Version, builder and snapshot lifecycle ----------------------------- */

static void test_lifecycle(void) {
    QwPdfLayoutPageInfo page;
    QwPdfLayoutLimits limits;
    QwPdfLayoutInfo info;
    QwPdfLayoutSnapshot *snapshot = NULL;
    QwPdfLayoutSnapshot *snapshot2 = NULL;
    QwPdfLayoutSnapshot *retained;
    QwPdfLayoutBuilder *builder = NULL;
    QwPdfLayoutBuilder *b2 = NULL;
    QwError err;
    QwStatus st;
    QwError *pe = &err;

    memset(&err, 0, sizeof(err));
    CHECK(qw_pdf_layout_abi_version() == QW_PDF_LAYOUT_ABI_VERSION);
    CHECK(qw_pdf_model_abi_version() == QW_PDF_MODEL_ABI_VERSION);
    CHECK(strcmp(qw_pdf_layout_model_version_string(), "1.0.0") == 0);
    CHECK(strcmp(qw_pdf_model_version_string(), "2.0.0") == 0);
    CHECK(qw_pdf_layout_limits_init(NULL) == QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(qw_pdf_layout_limits_init(&limits) == QW_STATUS_OK);
    CHECK(limits.struct_size == sizeof(limits));
    CHECK(limits.max_glyphs == QW_PDF_LAYOUT_DEFAULT_MAX_GLYPHS);
    CHECK(limits.max_form_depth == QW_PDF_LAYOUT_DEFAULT_MAX_FORM_DEPTH);

    /* Invalid handles are rejected without dereferencing. */
    CHECK(qw_pdf_layout_builder_add_font(NULL, NULL, NULL, &err) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(strcmp(err.code, QW_PDF_LAYOUT_ERROR_INVALID_HANDLE) == 0);
    CHECK(qw_pdf_layout_builder_finish(NULL, &snapshot, &err) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(snapshot == NULL);
    qw_pdf_layout_builder_destroy(NULL);
    CHECK(qw_pdf_layout_snapshot_retain(NULL) == NULL);
    qw_pdf_layout_snapshot_release(NULL);
    qw_pdf_layout_snapshot_destroy(NULL);
    {
        QwPdfLayoutSnapshot *none = NULL;
        qw_pdf_layout_snapshot_destroy(&none);
        CHECK(none == NULL);
    }
    CHECK(qw_pdf_layout_snapshot_refcount(NULL) == 0u);
    CHECK(qw_pdf_layout_scope(NULL, 0u) == NULL);
    CHECK(qw_pdf_layout_font(NULL, 0u) == NULL);
    CHECK(qw_pdf_layout_source(NULL, 0u) == NULL);
    CHECK(qw_pdf_layout_glyph(NULL, 0u) == NULL);
    CHECK(qw_pdf_layout_cluster(NULL, 0u) == NULL);
    CHECK(qw_pdf_layout_page_info(NULL) == NULL);
    CHECK(qw_pdf_layout_scope_name(NULL, 0u, NULL) == NULL);
    CHECK(qw_pdf_layout_scope_content(NULL, 0u, NULL) == NULL);
    CHECK(qw_pdf_layout_source_bytes(NULL, 0u, NULL) == NULL);
    CHECK(qw_pdf_layout_cluster_for_logical(NULL, 0u) == QW_PDF_LAYOUT_NO_INDEX);
    CHECK(qw_pdf_layout_cluster_for_paint(NULL, 0u) == QW_PDF_LAYOUT_NO_INDEX);
    CHECK(qw_pdf_layout_snapshot_info(NULL, &info) == QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(qw_pdf_layout_snapshot_validate(NULL, &err) == QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(strcmp(err.code, QW_PDF_LAYOUT_ERROR_INVALID_HANDLE) == 0);

    /* Page validation. */
    page = page_info();
    page.struct_size = 0u;
    st = qw_pdf_layout_builder_create(&page, NULL, &builder, &err);
    CHECK(st == QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(strcmp(err.code, QW_PDF_LAYOUT_ERROR_VERSION) == 0);
    CHECK(builder == NULL);
    page = page_info();
    page.page_index = 1u;
    CHECK(qw_pdf_layout_builder_create(&page, NULL, &builder, &err) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(strcmp(err.code, QW_PDF_LAYOUT_ERROR_RANGE) == 0);
    page = page_info();
    page.rotation = 45;
    CHECK(qw_pdf_layout_builder_create(&page, NULL, &builder, &err) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(strcmp(err.code, QW_PDF_LAYOUT_ERROR_INVALID_ENUM) == 0);
    page = page_info();
    page.user_unit = 0.0;
    CHECK(qw_pdf_layout_builder_create(&page, NULL, &builder, &err) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(strcmp(err.code, QW_PDF_LAYOUT_ERROR_INVALID_GEOMETRY) == 0);
    page = page_info();
    page.flags = 1u;
    CHECK(qw_pdf_layout_builder_create(&page, NULL, &builder, &err) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(strcmp(err.code, QW_PDF_LAYOUT_ERROR_INVALID_FLAGS) == 0);
    CHECK(qw_pdf_layout_builder_create(&page, NULL, NULL, &err) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);

    /* Limits validation. */
    memset(&limits, 0, sizeof(limits));
    limits.struct_size = 1u;
    page = page_info();
    CHECK(qw_pdf_layout_builder_create(&page, &limits, &builder, &err) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(strcmp(err.code, QW_PDF_LAYOUT_ERROR_VERSION) == 0);
    CHECK(qw_pdf_layout_limits_init(&limits) == QW_STATUS_OK);
    limits.reserved = 1u;
    CHECK(qw_pdf_layout_builder_create(&page, &limits, &builder, &err) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(strcmp(err.code, QW_PDF_LAYOUT_ERROR_INVALID_FLAGS) == 0);
    CHECK(qw_pdf_layout_limits_init(&limits) == QW_STATUS_OK);
    limits.max_glyphs = 0u;
    page = page_info();
    CHECK(qw_pdf_layout_builder_create(&page, &limits, &builder, &err) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(strcmp(err.code, QW_PDF_LAYOUT_ERROR_RANGE) == 0);

    /* Empty page: scope only -> ERR_EMPTY, no snapshot, builder failed. */
    {
        static const uint8_t empty[] = "";
        QwPdfLayoutScopeDesc sd = scope_desc(empty, 0u);
        CHECK(qw_pdf_layout_builder_create(&page, NULL, &builder, &err) ==
              QW_STATUS_OK);
        CHECK(qw_pdf_layout_builder_add_scope(builder, &sd, NULL, &err) ==
              QW_STATUS_OK);
        st = qw_pdf_layout_builder_finish(builder, &snapshot, &err);
        CHECK(st == QW_STATUS_ERR_EMPTY);
        CHECK(strcmp(err.code, QW_PDF_LAYOUT_ERROR_EMPTY) == 0);
        CHECK(snapshot == NULL);
        /* Latched failure: further calls return the same error. */
        CHECK(qw_pdf_layout_builder_add_scope(builder, &sd, NULL, &err) ==
              QW_STATUS_ERR_EMPTY);
        CHECK(strcmp(err.code, QW_PDF_LAYOUT_ERROR_EMPTY) == 0);
        qw_pdf_layout_builder_destroy(builder);
        builder = NULL;
    }

    /* Valid snapshot, reference counting and destroy(&slot) invalidation. */
    page = page_info();
    {
        uint32_t sid = 0u, gid = 0u, cid = 0u;
        builder = basic_builder(NULL, &err, &sid, &gid, &cid);
        CHECK(builder != NULL);
        CHECK(qw_pdf_layout_builder_add_glyph(builder, NULL, NULL, &err) ==
              QW_STATUS_ERR_INVALID_ARGUMENT);
        /* The failed add latched the builder; use a fresh one for success. */
        qw_pdf_layout_builder_destroy(builder);
        builder = basic_builder(NULL, &err, &sid, &gid, &cid);
        CHECK(builder != NULL);
        CHECK(sid == 0u && gid == 0u && cid == 0u);
        /* finish requires a NULL output slot. */
        snapshot2 = (QwPdfLayoutSnapshot *)(void *)&err; /* non-NULL sentinel */
        CHECK(qw_pdf_layout_builder_finish(builder, &snapshot2, &err) ==
              QW_STATUS_ERR_INVALID_ARGUMENT);
        CHECK(snapshot2 == (QwPdfLayoutSnapshot *)(void *)&err);
        qw_pdf_layout_builder_destroy(builder);
        builder = NULL;

        builder = basic_builder(NULL, &err, &sid, &gid, &cid);
        CHECK(builder != NULL);
        st = qw_pdf_layout_builder_finish(builder, &snapshot, &err);
        CHECK(st == QW_STATUS_OK);
        CHECK(snapshot != NULL);
        /* Builder is consumed; further use reports builder_state. */
        {
            static const uint8_t content[] = "(A)";
            QwPdfLayoutScopeDesc sd = scope_desc(content, 3u);
            CHECK(qw_pdf_layout_builder_add_scope(builder, &sd, NULL, &err) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT);
            CHECK(strcmp(err.code, QW_PDF_LAYOUT_ERROR_BUILDER_STATE) == 0);
            CHECK(qw_pdf_layout_builder_finish(builder, &snapshot2, &err) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT);
            CHECK(strcmp(err.code, QW_PDF_LAYOUT_ERROR_BUILDER_STATE) == 0);
        }
        qw_pdf_layout_builder_destroy(builder);
        builder = NULL;
        CHECK(qw_pdf_layout_snapshot_refcount(snapshot) == 1u);
        memset(&info, 0, sizeof(info));
        CHECK(qw_pdf_layout_snapshot_info(snapshot, &info) == QW_STATUS_OK);
        CHECK(info.struct_size == sizeof(info));
        CHECK(info.model_version_major == QW_PDF_LAYOUT_MODEL_VERSION_MAJOR);
        CHECK(info.model_version_minor == QW_PDF_LAYOUT_MODEL_VERSION_MINOR);
        CHECK(info.abi_version == QW_PDF_LAYOUT_ABI_VERSION);
        CHECK(info.page.page_index == 0u && info.page.page_count == 1u);
        CHECK(info.scope_count == 1u && info.font_count == 1u);
        CHECK(info.source_count == 1u && info.glyph_count == 1u);
        CHECK(info.cluster_count == 1u && info.logical_order_count == 1u);
        CHECK(info.unicode_count == 3u);
        CHECK(info.content_bytes == 3u);
        CHECK(qw_pdf_layout_snapshot_validate(snapshot, &err) == QW_STATUS_OK);
        retained = qw_pdf_layout_snapshot_retain(snapshot);
        CHECK(retained == snapshot);
        CHECK(qw_pdf_layout_snapshot_refcount(snapshot) == 2u);
        qw_pdf_layout_snapshot_release(retained);
        CHECK(qw_pdf_layout_snapshot_refcount(snapshot) == 1u);
        /* Invalidated handle: destroy(&slot) releases and writes NULL. */
        qw_pdf_layout_snapshot_destroy(&snapshot);
        CHECK(snapshot == NULL);
        CHECK(qw_pdf_layout_glyph(snapshot, 0u) == NULL);
        CHECK(qw_pdf_layout_snapshot_validate(snapshot, &err) ==
              QW_STATUS_ERR_INVALID_ARGUMENT);
        CHECK(strcmp(err.code, QW_PDF_LAYOUT_ERROR_INVALID_HANDLE) == 0);
        qw_pdf_layout_snapshot_destroy(&snapshot); /* idempotent */
        qw_pdf_layout_snapshot_release(snapshot);   /* NULL no-op */
        CHECK(snapshot == NULL);
    }

    /* Out-of-range accessors on a valid snapshot. */
    {
        uint32_t sid = 0u, gid = 0u, cid = 0u;
        builder = basic_builder(NULL, &err, &sid, &gid, &cid);
        CHECK(builder != NULL);
        CHECK(qw_pdf_layout_builder_finish(builder, &snapshot, &err) ==
              QW_STATUS_OK);
        qw_pdf_layout_builder_destroy(builder);
        CHECK(qw_pdf_layout_scope(snapshot, 1u) == NULL);
        CHECK(qw_pdf_layout_font(snapshot, 1u) == NULL);
        CHECK(qw_pdf_layout_source(snapshot, 1u) == NULL);
        CHECK(qw_pdf_layout_glyph(snapshot, 1u) == NULL);
        CHECK(qw_pdf_layout_cluster(snapshot, 1u) == NULL);
        CHECK(qw_pdf_layout_scope_name(snapshot, 1u, NULL) == NULL);
        CHECK(qw_pdf_layout_scope_content(snapshot, 1u, NULL) == NULL);
        CHECK(qw_pdf_layout_source_bytes(snapshot, 1u, NULL) == NULL);
        CHECK(qw_pdf_layout_unicode(snapshot, 0u, 0u) == NULL);
        CHECK(qw_pdf_layout_unicode(snapshot, 2u, 2u) == NULL);
        CHECK(qw_pdf_layout_cluster_for_logical(snapshot, 1u) ==
              QW_PDF_LAYOUT_NO_INDEX);
        CHECK(qw_pdf_layout_cluster_for_paint(snapshot, 1u) ==
              QW_PDF_LAYOUT_NO_INDEX);
        qw_pdf_layout_snapshot_destroy(&snapshot);
        CHECK(snapshot == NULL);
        (void)pe;
        (void)b2;
    }
}

/* ---- Four hand-computed cases -------------------------------------------- */

static void test_one_to_many(void) {
    static const uint8_t content[] = "(\x01)";
    static const uint32_t u_fi[2] = {0x66u, 0x69u};
    static const uint32_t u_f[1] = {0x66u};
    static const uint32_t u_i[1] = {0x69u};
    QwPdfLayoutPageInfo page = page_info();
    QwPdfLayoutBuilder *b = NULL;
    QwPdfLayoutSnapshot *s = NULL;
    QwError err;
    QwPdfLayoutScopeDesc sd = scope_desc(content, sizeof(content) - 1u);
    QwPdfLayoutFontDesc fd = font_desc();
    QwPdfLayoutSourceDesc srcd = source_desc(
        1u, 1u, 0x01u, 0u, 11u, 0u, 0u, 2u, u_fi, 2u,
        QW_PDF_LAYOUT_MAP_TO_UNICODE, QW_PDF_LAYOUT_CONFIDENCE_EXACT, 0u);
    QwPdfLayoutGlyphDesc g0 = glyph_desc(
        0u, 11u, 21u, 0u, 0u, 0u, 0u, 1u, u_f, 1u,
        QW_PDF_LAYOUT_MAP_TO_UNICODE, QW_PDF_LAYOUT_CONFIDENCE_EXACT,
        QW_PDF_LAYOUT_VISIBILITY_VISIBLE, QW_PDF_LAYOUT_WRITING_HORIZONTAL,
        QW_PDF_LAYOUT_DIRECTION_LTR, 0u,
        matrix(10.0, 0.0, 0.0, 10.0, 20.0, 100.0), point(20.0, 100.0),
        vector(1.0, 0.0), vector(5.0, 0.0),
        make_quad(20.0, 100.0, 5.0, 0.0, 0.0, 10.0),
        QW_PDF_LAYOUT_INK_VALID, make_rect(20.5, 100.0, 24.5, 107.0));
    QwPdfLayoutGlyphDesc g1 = glyph_desc(
        0u, 11u, 22u, 0u, 0u, 1u, 0u, 1u, u_i, 1u,
        QW_PDF_LAYOUT_MAP_TO_UNICODE, QW_PDF_LAYOUT_CONFIDENCE_EXACT,
        QW_PDF_LAYOUT_VISIBILITY_VISIBLE, QW_PDF_LAYOUT_WRITING_HORIZONTAL,
        QW_PDF_LAYOUT_DIRECTION_LTR, 0u,
        matrix(10.0, 0.0, 0.0, 10.0, 25.0, 100.0), point(25.0, 100.0),
        vector(1.0, 0.0), vector(5.0, 0.0),
        make_quad(25.0, 100.0, 5.0, 0.0, 0.0, 10.0),
        QW_PDF_LAYOUT_INK_VALID, make_rect(25.5, 100.0, 29.5, 107.0));
    QwPdfLayoutClusterDesc cd = cluster_desc(
        0u, 0u, 0u, 1u, 0u, 2u, u_fi, 2u,
        QW_PDF_LAYOUT_MAP_TO_UNICODE, QW_PDF_LAYOUT_CONFIDENCE_EXACT,
        QW_PDF_LAYOUT_VISIBILITY_VISIBLE, QW_PDF_LAYOUT_WRITING_HORIZONTAL,
        QW_PDF_LAYOUT_DIRECTION_LTR, 0u, point(20.0, 100.0), vector(1.0, 0.0),
        vector(10.0, 0.0), make_quad(20.0, 100.0, 10.0, 0.0, 0.0, 10.0),
        QW_PDF_LAYOUT_INK_VALID, make_rect(20.5, 100.0, 29.5, 107.0));
    const QwPdfLayoutSourceChar *src;
    const QwPdfLayoutGlyph *glyph;
    const QwPdfLayoutCluster *cluster;
    const uint32_t *u;
    size_t bytes_size = 0u;
    const uint8_t *bytes;

    memset(&err, 0, sizeof(err));
    CHECK(qw_pdf_layout_builder_create(&page, NULL, &b, &err) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_builder_add_scope(b, &sd, NULL, &err) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_builder_add_font(b, &fd, NULL, &err) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_builder_add_source(b, &srcd, NULL, &err) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_builder_add_glyph(b, &g0, NULL, &err) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_builder_add_glyph(b, &g1, NULL, &err) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_builder_add_cluster(b, &cd, NULL, &err) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_builder_finish(b, &s, &err) == QW_STATUS_OK);
    qw_pdf_layout_builder_destroy(b);
    CHECK(s != NULL);
    CHECK(qw_pdf_layout_snapshot_validate(s, &err) == QW_STATUS_OK);
    if (s == NULL) {
        return;
    }

    src = qw_pdf_layout_source(s, 0u);
    CHECK(src != NULL);
    CHECK(src->offset == 1u && src->span == 1u && src->byte_length == 1u);
    CHECK(src->code == 0x0001u && src->code_bytes[0] == 0x01u);
    CHECK(src->cid == 11u && src->cluster == 0u);
    CHECK(src->glyph_first == 0u && src->glyph_count == 2u);
    CHECK(src->unicode_count == 2u);
    u = qw_pdf_layout_unicode(s, src->unicode_offset, src->unicode_count);
    CHECK(u != NULL && u[0] == 0x66u && u[1] == 0x69u);
    bytes = qw_pdf_layout_source_bytes(s, 0u, &bytes_size);
    CHECK(bytes != NULL && bytes_size == 1u && bytes[0] == 0x01u);

    glyph = qw_pdf_layout_glyph(s, 0u);
    CHECK(glyph != NULL);
    CHECK(glyph->id == 0u && glyph->paint_index == 0u && glyph->logical_index == 0u);
    CHECK(glyph->source_first == 0u && glyph->source_count == 1u);
    CHECK(glyph->scope == 0u && glyph->offset == 1u && glyph->span == 1u);
    CHECK(glyph->code == 0x0001u && glyph->cid == 11u && glyph->gid == 21u);
    CHECK(glyph->matrix.a == 10.0 && glyph->matrix.e == 20.0);
    CHECK(glyph->origin.x == 20.0 && glyph->origin.y == 100.0);
    CHECK(glyph->baseline.dx == 1.0 && glyph->baseline.dy == 0.0);
    CHECK(glyph->advance.dx == 5.0 && glyph->advance.dy == 0.0);
    CHECK(quad_is(&glyph->selection_quad, 20.0, 100.0, 5.0, 0.0, 0.0, 10.0));
    CHECK(glyph->ink_flags == QW_PDF_LAYOUT_INK_VALID);
    CHECK(glyph->ink_bounds.x0 == 20.5 && glyph->ink_bounds.x1 == 24.5);
    CHECK(glyph->unicode_count == 1u);
    u = qw_pdf_layout_unicode(s, glyph->unicode_offset, 1u);
    CHECK(u != NULL && u[0] == 0x66u);

    glyph = qw_pdf_layout_glyph(s, 1u);
    CHECK(glyph != NULL);
    CHECK(glyph->id == 1u && glyph->paint_index == 1u && glyph->logical_index == 0u);
    CHECK(glyph->origin.x == 25.0 && glyph->gid == 22u);
    CHECK(glyph->advance.dx == 5.0);
    CHECK(quad_is(&glyph->selection_quad, 25.0, 100.0, 5.0, 0.0, 0.0, 10.0));
    u = qw_pdf_layout_unicode(s, glyph->unicode_offset, glyph->unicode_count);
    CHECK(u != NULL && u[0] == 0x69u);

    cluster = qw_pdf_layout_cluster(s, 0u);
    CHECK(cluster != NULL);
    CHECK(cluster->source_first == 0u && cluster->source_count == 1u);
    CHECK(cluster->glyph_first == 0u && cluster->glyph_count == 2u);
    CHECK(cluster->logical_index == 0u && cluster->paint_index == 0u);
    CHECK(cluster->origin.x == 20.0 && cluster->advance.dx == 10.0);
    CHECK(quad_is(&cluster->selection_quad, 20.0, 100.0, 10.0, 0.0, 0.0, 10.0));
    CHECK(cluster->unicode_count == 2u);
    u = qw_pdf_layout_unicode(s, cluster->unicode_offset, 2u);
    CHECK(u != NULL && u[0] == 0x66u && u[1] == 0x69u);
    CHECK(qw_pdf_layout_cluster_for_logical(s, 0u) == 0u);
    CHECK(qw_pdf_layout_cluster_for_paint(s, 0u) == 0u);
    qw_pdf_layout_snapshot_destroy(&s);
}

static void test_many_to_one(void) {
    static const uint8_t content[] = "(fi)";
    static const uint32_t u_f[1] = {0x66u};
    static const uint32_t u_i[1] = {0x69u};
    static const uint32_t u_fi[2] = {0x66u, 0x69u};
    QwPdfLayoutPageInfo page = page_info();
    QwPdfLayoutBuilder *b = NULL;
    QwPdfLayoutSnapshot *s = NULL;
    QwError err;
    QwPdfLayoutScopeDesc sd = scope_desc(content, sizeof(content) - 1u);
    QwPdfLayoutFontDesc fd = font_desc();
    QwPdfLayoutSourceDesc s0 = source_desc(
        1u, 1u, 0x66u, 0u, 9u, 0u, 0u, 1u, u_f, 1u,
        QW_PDF_LAYOUT_MAP_ENCODING_BASE, QW_PDF_LAYOUT_CONFIDENCE_DERIVED, 0u);
    QwPdfLayoutSourceDesc s1 = source_desc(
        2u, 1u, 0x69u, 0u, 9u, 0u, 0u, 1u, u_i, 1u,
        QW_PDF_LAYOUT_MAP_ENCODING_BASE, QW_PDF_LAYOUT_CONFIDENCE_DERIVED, 0u);
    QwPdfLayoutGlyphDesc gd = glyph_desc(
        0u, 9u, 9u, 0u, 0u, 0u, 0u, 2u, u_fi, 2u,
        QW_PDF_LAYOUT_MAP_GLYPH_NAME, QW_PDF_LAYOUT_CONFIDENCE_DERIVED,
        QW_PDF_LAYOUT_VISIBILITY_VISIBLE, QW_PDF_LAYOUT_WRITING_HORIZONTAL,
        QW_PDF_LAYOUT_DIRECTION_LTR, QW_PDF_LAYOUT_GLYPH_FLAG_LIGATURE,
        matrix(12.0, 0.0, 0.0, 12.0, 50.0, 100.0), point(50.0, 100.0),
        vector(1.0, 0.0), vector(9.6, 0.0),
        make_quad(50.0, 100.0, 9.6, 0.0, 0.0, 12.0),
        QW_PDF_LAYOUT_INK_VALID, make_rect(50.6, 100.0, 59.0, 108.4));
    QwPdfLayoutClusterDesc cd = cluster_desc(
        0u, 0u, 0u, 2u, 0u, 1u, u_fi, 2u,
        QW_PDF_LAYOUT_MAP_GLYPH_NAME, QW_PDF_LAYOUT_CONFIDENCE_DERIVED,
        QW_PDF_LAYOUT_VISIBILITY_VISIBLE, QW_PDF_LAYOUT_WRITING_HORIZONTAL,
        QW_PDF_LAYOUT_DIRECTION_LTR, QW_PDF_LAYOUT_CLUSTER_FLAG_LIGATURE,
        point(50.0, 100.0), vector(1.0, 0.0), vector(9.6, 0.0),
        make_quad(50.0, 100.0, 9.6, 0.0, 0.0, 12.0),
        QW_PDF_LAYOUT_INK_VALID, make_rect(50.6, 100.0, 59.0, 108.4));
    const QwPdfLayoutSourceChar *src;
    const QwPdfLayoutGlyph *glyph;
    const QwPdfLayoutCluster *cluster;
    const uint32_t *u;

    memset(&err, 0, sizeof(err));
    CHECK(qw_pdf_layout_builder_create(&page, NULL, &b, &err) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_builder_add_scope(b, &sd, NULL, &err) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_builder_add_font(b, &fd, NULL, &err) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_builder_add_source(b, &s0, NULL, &err) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_builder_add_source(b, &s1, NULL, &err) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_builder_add_glyph(b, &gd, NULL, &err) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_builder_add_cluster(b, &cd, NULL, &err) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_builder_finish(b, &s, &err) == QW_STATUS_OK);
    qw_pdf_layout_builder_destroy(b);
    CHECK(s != NULL);
    CHECK(qw_pdf_layout_snapshot_validate(s, &err) == QW_STATUS_OK);
    if (s == NULL) {
        return;
    }

    src = qw_pdf_layout_source(s, 0u);
    CHECK(src != NULL && src->code == 0x66u && src->glyph_count == 1u &&
          src->glyph_first == 0u && src->cluster == 0u);
    src = qw_pdf_layout_source(s, 1u);
    CHECK(src != NULL && src->code == 0x69u && src->glyph_count == 1u &&
          src->glyph_first == 0u && src->cluster == 0u);
    glyph = qw_pdf_layout_glyph(s, 0u);
    CHECK(glyph != NULL);
    CHECK(glyph->source_first == 0u && glyph->source_count == 2u);
    CHECK(glyph->code == 0x66u && glyph->offset == 1u && glyph->span == 1u);
    CHECK(glyph->cid == 9u && glyph->gid == 9u);
    CHECK(glyph->matrix.a == 12.0 && glyph->origin.x == 50.0);
    CHECK(glyph->advance.dx == 9.6 && glyph->advance.dy == 0.0);
    CHECK(quad_is(&glyph->selection_quad, 50.0, 100.0, 9.6, 0.0, 0.0, 12.0));
    CHECK(glyph->unicode_count == 2u);
    u = qw_pdf_layout_unicode(s, glyph->unicode_offset, 2u);
    CHECK(u != NULL && u[0] == 0x66u && u[1] == 0x69u);
    CHECK(glyph->flags == QW_PDF_LAYOUT_GLYPH_FLAG_LIGATURE);
    cluster = qw_pdf_layout_cluster(s, 0u);
    CHECK(cluster != NULL && cluster->source_count == 2u &&
          cluster->glyph_count == 1u);
    CHECK(cluster->advance.dx == 9.6);
    u = qw_pdf_layout_unicode(s, cluster->unicode_offset, 2u);
    CHECK(u != NULL && u[0] == 0x66u && u[1] == 0x69u);
    qw_pdf_layout_snapshot_destroy(&s);
}

static void test_zero_advance(void) {
    static const uint8_t content[] = "(\x00\x04)";
    static const uint32_t u_mark[1] = {0x0301u};
    QwPdfLayoutPageInfo page = page_info();
    QwPdfLayoutBuilder *b = NULL;
    QwPdfLayoutSnapshot *s = NULL;
    QwError err;
    QwPdfLayoutScopeDesc sd = scope_desc(content, sizeof(content) - 1u);
    QwPdfLayoutFontDesc fd = font_desc();
    QwPdfLayoutSourceDesc srcd = source_desc(
        1u, 2u, 0x00u, 0u, 4u, 0u, 0u, 1u, u_mark, 1u,
        QW_PDF_LAYOUT_MAP_TO_UNICODE, QW_PDF_LAYOUT_CONFIDENCE_EXACT, 0u);
    QwPdfLayoutGlyphDesc gd = glyph_desc(
        0u, 4u, 31u, 0u, 0u, 0u, 0u, 1u, u_mark, 1u,
        QW_PDF_LAYOUT_MAP_TO_UNICODE, QW_PDF_LAYOUT_CONFIDENCE_EXACT,
        QW_PDF_LAYOUT_VISIBILITY_VISIBLE, QW_PDF_LAYOUT_WRITING_HORIZONTAL,
        QW_PDF_LAYOUT_DIRECTION_LTR,
        QW_PDF_LAYOUT_GLYPH_FLAG_COMBINING |
            QW_PDF_LAYOUT_GLYPH_FLAG_ZERO_ADVANCE,
        matrix(10.0, 0.0, 0.0, 10.0, 80.0, 100.0), point(80.0, 100.0),
        vector(1.0, 0.0), vector(0.0, 0.0),
        make_quad(80.0, 100.0, 0.0, 0.0, 0.0, 10.0),
        QW_PDF_LAYOUT_INK_VALID, make_rect(79.0, 104.0, 81.0, 108.0));
    QwPdfLayoutClusterDesc cd = cluster_desc(
        0u, 0u, 0u, 1u, 0u, 1u, u_mark, 1u,
        QW_PDF_LAYOUT_MAP_TO_UNICODE, QW_PDF_LAYOUT_CONFIDENCE_EXACT,
        QW_PDF_LAYOUT_VISIBILITY_VISIBLE, QW_PDF_LAYOUT_WRITING_HORIZONTAL,
        QW_PDF_LAYOUT_DIRECTION_LTR, QW_PDF_LAYOUT_CLUSTER_FLAG_COMBINING,
        point(80.0, 100.0), vector(1.0, 0.0), vector(0.0, 0.0),
        make_quad(80.0, 100.0, 0.0, 0.0, 0.0, 10.0),
        QW_PDF_LAYOUT_INK_VALID, make_rect(79.0, 104.0, 81.0, 108.0));
    const QwPdfLayoutSourceChar *src;
    const QwPdfLayoutGlyph *glyph;
    const QwPdfLayoutCluster *cluster;

    /* The 2-byte code must be derived after add; content-dependent values
     * (code 0x0004, GID 31, ink 79..81) are checked below. */
    srcd.code_bytes[0] = 0x00u;
    srcd.code_bytes[1] = 0x04u;
    srcd.code_bytes[2] = 0u;
    srcd.code_bytes[3] = 0u;
    memset(&err, 0, sizeof(err));
    CHECK(qw_pdf_layout_builder_create(&page, NULL, &b, &err) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_builder_add_scope(b, &sd, NULL, &err) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_builder_add_font(b, &fd, NULL, &err) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_builder_add_source(b, &srcd, NULL, &err) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_builder_add_glyph(b, &gd, NULL, &err) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_builder_add_cluster(b, &cd, NULL, &err) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_builder_finish(b, &s, &err) == QW_STATUS_OK);
    qw_pdf_layout_builder_destroy(b);
    CHECK(s != NULL);
    CHECK(qw_pdf_layout_snapshot_validate(s, &err) == QW_STATUS_OK);
    if (s == NULL) {
        return;
    }

    src = qw_pdf_layout_source(s, 0u);
    CHECK(src != NULL);
    CHECK(src->offset == 1u && src->span == 2u && src->byte_length == 2u);
    CHECK(src->code == 0x0004u && src->code_bytes[0] == 0x00u &&
          src->code_bytes[1] == 0x04u);
    CHECK(src->cid == 4u);
    glyph = qw_pdf_layout_glyph(s, 0u);
    CHECK(glyph != NULL);
    CHECK(glyph->advance.dx == 0.0 && glyph->advance.dy == 0.0);
    CHECK(glyph->origin.x == 80.0 && glyph->origin.y == 100.0);
    CHECK(glyph->baseline.dx == 1.0 && glyph->baseline.dy == 0.0);
    CHECK(glyph->gid == 31u && glyph->cid == 4u);
    CHECK(quad_is(&glyph->selection_quad, 80.0, 100.0, 0.0, 0.0, 0.0, 10.0));
    /* Selection quad is degenerate; ink bounds are non-empty and separate. */
    CHECK(glyph->selection_quad.corner[0].x ==
          glyph->selection_quad.corner[1].x);
    CHECK(glyph->ink_flags == QW_PDF_LAYOUT_INK_VALID);
    CHECK(glyph->ink_bounds.x0 == 79.0 && glyph->ink_bounds.x1 == 81.0);
    CHECK(glyph->ink_bounds.y0 == 104.0 && glyph->ink_bounds.y1 == 108.0);
    CHECK(glyph->flags == (QW_PDF_LAYOUT_GLYPH_FLAG_COMBINING |
                           QW_PDF_LAYOUT_GLYPH_FLAG_ZERO_ADVANCE));
    cluster = qw_pdf_layout_cluster(s, 0u);
    CHECK(cluster != NULL);
    CHECK(cluster->advance.dx == 0.0 && cluster->advance.dy == 0.0);
    CHECK(quad_is(&cluster->selection_quad, 80.0, 100.0, 0.0, 0.0, 0.0, 10.0));
    CHECK(cluster->ink_bounds.x0 == 79.0 && cluster->ink_bounds.y1 == 108.0);
    qw_pdf_layout_snapshot_destroy(&s);
}

static void test_rotation_form_scope(void) {
    static const uint8_t page_content[] = "/Fm0 Do\n";
    static const uint8_t form_content[] = "(R)";
    static const uint32_t u_r[1] = {0x0052u};
    QwPdfLayoutPageInfo page = page_info();
    QwPdfLayoutBuilder *b = NULL;
    QwPdfLayoutSnapshot *s = NULL;
    QwError err;
    QwPdfLayoutScopeDesc page_scope = scope_desc(page_content, sizeof(page_content) - 1u);
    QwPdfLayoutScopeDesc form_scope;
    QwPdfLayoutFontDesc fd = font_desc();
    QwPdfLayoutSourceDesc srcd;
    QwPdfLayoutGlyphDesc gd = glyph_desc(
        0u, QW_PDF_LAYOUT_NO_CID, 45u, 0u, 0u, 0u, 0u, 1u, u_r, 1u,
        QW_PDF_LAYOUT_MAP_ENCODING_BASE, QW_PDF_LAYOUT_CONFIDENCE_DERIVED,
        QW_PDF_LAYOUT_VISIBILITY_VISIBLE, QW_PDF_LAYOUT_WRITING_HORIZONTAL,
        QW_PDF_LAYOUT_DIRECTION_LTR, 0u,
        matrix(0.0, 12.0, -12.0, 0.0, 50.0, 50.0), point(50.0, 50.0),
        vector(0.0, 1.0), vector(0.0, 7.2),
        make_quad(50.0, 50.0, 0.0, 7.2, -12.0, 0.0),
        QW_PDF_LAYOUT_INK_VALID, make_rect(41.6, 50.6, 50.0, 56.6));
    QwPdfLayoutClusterDesc cd = cluster_desc(
        0u, 0u, 0u, 1u, 0u, 1u, u_r, 1u,
        QW_PDF_LAYOUT_MAP_ENCODING_BASE, QW_PDF_LAYOUT_CONFIDENCE_DERIVED,
        QW_PDF_LAYOUT_VISIBILITY_VISIBLE, QW_PDF_LAYOUT_WRITING_HORIZONTAL,
        QW_PDF_LAYOUT_DIRECTION_LTR, 0u, point(50.0, 50.0), vector(0.0, 1.0),
        vector(0.0, 7.2), make_quad(50.0, 50.0, 0.0, 7.2, -12.0, 0.0),
        QW_PDF_LAYOUT_INK_VALID, make_rect(41.6, 50.6, 50.0, 56.6));
    const QwPdfLayoutGlyph *glyph;
    const QwPdfLayoutCluster *cluster;
    const QwPdfLayoutScope *scope;
    const uint32_t *u;

    memset(&form_scope, 0, sizeof(form_scope));
    form_scope.kind = QW_PDF_LAYOUT_SCOPE_FORM_XOBJECT;
    form_scope.parent = 0u;
    form_scope.object_number = 42;
    form_scope.generation = 0;
    form_scope.name = "Fm0";
    form_scope.form_matrix = matrix(1.0, 0.0, 0.0, 1.0, 10.0, 20.0);
    form_scope.content = form_content;
    form_scope.content_size = sizeof(form_content) - 1u;

    memset(&srcd, 0, sizeof(srcd));
    srcd.offset = 1u;
    srcd.scope = 1u;
    srcd.font = 0u;
    srcd.cid = QW_PDF_LAYOUT_NO_CID;
    srcd.span = 1u;
    srcd.byte_length = 1u;
    srcd.code_bytes[0] = 'R';
    srcd.mapping_source = QW_PDF_LAYOUT_MAP_ENCODING_BASE;
    srcd.confidence = QW_PDF_LAYOUT_CONFIDENCE_DERIVED;
    srcd.unicode = u_r;
    srcd.unicode_count = 1u;
    srcd.cluster = 0u;
    srcd.glyph_first = 0u;
    srcd.glyph_count = 1u;

    memset(&err, 0, sizeof(err));
    CHECK(qw_pdf_layout_builder_create(&page, NULL, &b, &err) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_builder_add_scope(b, &page_scope, NULL, &err) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_builder_add_scope(b, &form_scope, NULL, &err) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_builder_add_font(b, &fd, NULL, &err) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_builder_add_source(b, &srcd, NULL, &err) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_builder_add_glyph(b, &gd, NULL, &err) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_builder_add_cluster(b, &cd, NULL, &err) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_builder_finish(b, &s, &err) == QW_STATUS_OK);
    qw_pdf_layout_builder_destroy(b);
    CHECK(s != NULL);
    CHECK(qw_pdf_layout_snapshot_validate(s, &err) == QW_STATUS_OK);
    if (s == NULL) {
        return;
    }

    scope = qw_pdf_layout_scope(s, 1u);
    CHECK(scope != NULL);
    CHECK(scope->kind == QW_PDF_LAYOUT_SCOPE_FORM_XOBJECT);
    CHECK(scope->parent == 0u && scope->depth == 1u);
    CHECK(scope->object_number == 42 && scope->generation == 0);
    CHECK(scope->form_matrix.e == 10.0 && scope->form_matrix.f == 20.0);
    CHECK(strcmp(qw_pdf_layout_scope_name(s, 1u, NULL), "Fm0") == 0);
    CHECK(qw_pdf_layout_scope_content(s, 1u, NULL) != NULL);

    glyph = qw_pdf_layout_glyph(s, 0u);
    CHECK(glyph != NULL);
    CHECK(glyph->scope == 1u && glyph->offset == 1u && glyph->code == 0x52u);
    /* Composition: Form(translate 10,20) o Tm(0,1,-1,0,40,30) o scale(12). */
    CHECK(glyph->matrix.a == 0.0 && glyph->matrix.b == 12.0);
    CHECK(glyph->matrix.c == -12.0 && glyph->matrix.d == 0.0);
    CHECK(glyph->matrix.e == 50.0 && glyph->matrix.f == 50.0);
    CHECK(glyph->origin.x == 50.0 && glyph->origin.y == 50.0);
    CHECK(glyph->baseline.dx == 0.0 && glyph->baseline.dy == 1.0);
    CHECK(glyph->advance.dx == 0.0 && glyph->advance.dy == 7.2);
    CHECK(quad_is(&glyph->selection_quad, 50.0, 50.0, 0.0, 7.2, -12.0, 0.0));
    CHECK(glyph->ink_bounds.x0 == 41.6 && glyph->ink_bounds.y0 == 50.6);
    CHECK(glyph->ink_bounds.x1 == 50.0 && glyph->ink_bounds.y1 == 56.6);
    u = qw_pdf_layout_unicode(s, glyph->unicode_offset, 1u);
    CHECK(u != NULL && u[0] == 0x0052u);

    cluster = qw_pdf_layout_cluster(s, 0u);
    CHECK(cluster != NULL);
    CHECK(cluster->origin.x == 50.0 && cluster->origin.y == 50.0);
    CHECK(cluster->baseline.dx == 0.0 && cluster->baseline.dy == 1.0);
    CHECK(cluster->advance.dy == 7.2);
    CHECK(quad_is(&cluster->selection_quad, 50.0, 50.0, 0.0, 7.2, -12.0, 0.0));
    CHECK(cluster->ink_bounds.x0 == 41.6 && cluster->ink_bounds.y1 == 56.6);
    qw_pdf_layout_snapshot_destroy(&s);
}

static void test_glyphless_and_unicode_less(void) {
    static const uint8_t content[] = "( \x05" "A)";
    static const uint32_t u_space[1] = {0x20u};
    static const uint32_t u_a[1] = {0x41u};
    static const uint32_t u_hi[2] = {0x48u, 0x69u};
    static const uint32_t u_none[1] = {0u};
    QwPdfLayoutPageInfo page = page_info();
    QwPdfLayoutBuilder *b = NULL;
    QwPdfLayoutSnapshot *s = NULL;
    QwError err;
    QwPdfLayoutScopeDesc sd = scope_desc(content, sizeof(content) - 1u);
    QwPdfLayoutFontDesc fd = font_desc();
    QwPdfLayoutSourceDesc s_blank = source_desc(
        1u, 1u, 0x20u, 0u, QW_PDF_LAYOUT_NO_CID, 0u, 0u, 0u, u_space, 1u,
        QW_PDF_LAYOUT_MAP_ENCODING_BASE, QW_PDF_LAYOUT_CONFIDENCE_DERIVED,
        QW_PDF_LAYOUT_SOURCE_FLAG_GLYPHLESS |
            QW_PDF_LAYOUT_SOURCE_FLAG_WHITESPACE);
    QwPdfLayoutSourceDesc s_unmapped = source_desc(
        2u, 1u, 0x05u, 0u, 5u, 1u, 0u, 1u, NULL, 0u,
        QW_PDF_LAYOUT_MAP_NONE, QW_PDF_LAYOUT_CONFIDENCE_UNKNOWN,
        QW_PDF_LAYOUT_SOURCE_FLAG_UNMAPPED);
    QwPdfLayoutSourceDesc s_actual = source_desc(
        3u, 1u, 0x41u, 0u, QW_PDF_LAYOUT_NO_CID, 2u, 0u, 0u, u_a, 1u,
        QW_PDF_LAYOUT_MAP_ENCODING_BASE, QW_PDF_LAYOUT_CONFIDENCE_DERIVED,
        QW_PDF_LAYOUT_SOURCE_FLAG_GLYPHLESS |
            QW_PDF_LAYOUT_SOURCE_FLAG_ACTUAL_TEXT);
    QwPdfLayoutGlyphDesc g_unmapped = glyph_desc(
        0u, 5u, 33u, 1u, 1u, 0u, 1u, 1u, NULL, 0u,
        QW_PDF_LAYOUT_MAP_NONE, QW_PDF_LAYOUT_CONFIDENCE_UNKNOWN,
        QW_PDF_LAYOUT_VISIBILITY_VISIBLE, QW_PDF_LAYOUT_WRITING_HORIZONTAL,
        QW_PDF_LAYOUT_DIRECTION_LTR, QW_PDF_LAYOUT_GLYPH_FLAG_UNMAPPED,
        matrix(10.0, 0.0, 0.0, 10.0, 30.0, 50.0), point(30.0, 50.0),
        vector(1.0, 0.0), vector(5.0, 0.0),
        make_quad(30.0, 50.0, 5.0, 0.0, 0.0, 10.0),
        QW_PDF_LAYOUT_INK_VALID, make_rect(30.5, 50.0, 34.5, 57.0));
    QwPdfLayoutClusterDesc c_blank = cluster_desc(
        0u, 0u, 0u, 1u, 0u, 0u, u_space, 1u,
        QW_PDF_LAYOUT_MAP_ENCODING_BASE, QW_PDF_LAYOUT_CONFIDENCE_DERIVED,
        QW_PDF_LAYOUT_VISIBILITY_BLANK, QW_PDF_LAYOUT_WRITING_HORIZONTAL,
        QW_PDF_LAYOUT_DIRECTION_LTR,
        QW_PDF_LAYOUT_CLUSTER_FLAG_WHITESPACE |
            QW_PDF_LAYOUT_CLUSTER_FLAG_GLYPHLESS,
        point(10.0, 50.0), vector(1.0, 0.0), vector(2.5, 0.0),
        make_quad(10.0, 50.0, 2.5, 0.0, 0.0, 10.0),
        QW_PDF_LAYOUT_INK_EMPTY, make_rect(0.0, 0.0, 0.0, 0.0));
    QwPdfLayoutClusterDesc c_unmapped = cluster_desc(
        1u, 1u, 1u, 1u, 0u, 1u, NULL, 0u,
        QW_PDF_LAYOUT_MAP_NONE, QW_PDF_LAYOUT_CONFIDENCE_UNKNOWN,
        QW_PDF_LAYOUT_VISIBILITY_VISIBLE, QW_PDF_LAYOUT_WRITING_HORIZONTAL,
        QW_PDF_LAYOUT_DIRECTION_LTR, QW_PDF_LAYOUT_CLUSTER_FLAG_UNMAPPED,
        point(30.0, 50.0), vector(1.0, 0.0), vector(5.0, 0.0),
        make_quad(30.0, 50.0, 5.0, 0.0, 0.0, 10.0),
        QW_PDF_LAYOUT_INK_VALID, make_rect(30.5, 50.0, 34.5, 57.0));
    QwPdfLayoutClusterDesc c_actual = cluster_desc(
        2u, 2u, 2u, 1u, 0u, 0u, u_hi, 2u,
        QW_PDF_LAYOUT_MAP_ACTUAL_TEXT, QW_PDF_LAYOUT_CONFIDENCE_EXACT,
        QW_PDF_LAYOUT_VISIBILITY_SEMANTIC_ONLY,
        QW_PDF_LAYOUT_WRITING_HORIZONTAL, QW_PDF_LAYOUT_DIRECTION_LTR,
        QW_PDF_LAYOUT_CLUSTER_FLAG_ACTUAL_TEXT |
            QW_PDF_LAYOUT_CLUSTER_FLAG_GLYPHLESS |
            QW_PDF_LAYOUT_CLUSTER_FLAG_SEMANTIC_ONLY,
        point(50.0, 50.0), vector(1.0, 0.0), vector(8.0, 0.0),
        make_quad(50.0, 50.0, 8.0, 0.0, 0.0, 10.0),
        QW_PDF_LAYOUT_INK_EMPTY, make_rect(0.0, 0.0, 0.0, 0.0));
    const QwPdfLayoutSourceChar *src;
    const QwPdfLayoutGlyph *glyph;
    const QwPdfLayoutCluster *cluster;
    const uint32_t *u;

    (void)u_none;
    memset(&err, 0, sizeof(err));
    CHECK(qw_pdf_layout_builder_create(&page, NULL, &b, &err) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_builder_add_scope(b, &sd, NULL, &err) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_builder_add_font(b, &fd, NULL, &err) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_builder_add_source(b, &s_blank, NULL, &err) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_builder_add_source(b, &s_unmapped, NULL, &err) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_builder_add_source(b, &s_actual, NULL, &err) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_builder_add_glyph(b, &g_unmapped, NULL, &err) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_builder_add_cluster(b, &c_blank, NULL, &err) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_builder_add_cluster(b, &c_unmapped, NULL, &err) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_builder_add_cluster(b, &c_actual, NULL, &err) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_builder_finish(b, &s, &err) == QW_STATUS_OK);
    qw_pdf_layout_builder_destroy(b);
    CHECK(s != NULL);
    CHECK(qw_pdf_layout_snapshot_validate(s, &err) == QW_STATUS_OK);
    if (s == NULL) {
        return;
    }

    /* Glyphless blank: no glyph record; selection quad still has width. */
    src = qw_pdf_layout_source(s, 0u);
    CHECK(src != NULL && src->glyph_count == 0u && src->glyph_first == 0u);
    CHECK(src->unicode_count == 1u);
    u = qw_pdf_layout_unicode(s, src->unicode_offset, 1u);
    CHECK(u != NULL && u[0] == 0x20u);
    cluster = qw_pdf_layout_cluster(s, 0u);
    CHECK(cluster != NULL && cluster->glyph_count == 0u &&
          cluster->source_count == 1u);
    CHECK(cluster->visibility == QW_PDF_LAYOUT_VISIBILITY_BLANK);
    CHECK(cluster->ink_flags == QW_PDF_LAYOUT_INK_EMPTY);
    CHECK(quad_is(&cluster->selection_quad, 10.0, 50.0, 2.5, 0.0, 0.0, 10.0));

    /* Drawable/positionable glyph without Unicode. */
    src = qw_pdf_layout_source(s, 1u);
    CHECK(src != NULL && src->unicode_count == 0u);
    CHECK(src->mapping_source == QW_PDF_LAYOUT_MAP_NONE &&
          src->confidence == QW_PDF_LAYOUT_CONFIDENCE_UNKNOWN);
    CHECK(src->glyph_count == 1u && src->glyph_first == 0u);
    glyph = qw_pdf_layout_glyph(s, 0u);
    CHECK(glyph != NULL);
    CHECK(glyph->gid == 33u && glyph->cid == 5u && glyph->unicode_count == 0u);
    CHECK(glyph->mapping_source == QW_PDF_LAYOUT_MAP_NONE &&
          glyph->confidence == QW_PDF_LAYOUT_CONFIDENCE_UNKNOWN);
    CHECK(glyph->visibility == QW_PDF_LAYOUT_VISIBILITY_VISIBLE);
    CHECK(glyph->origin.x == 30.0 && glyph->advance.dx == 5.0);
    cluster = qw_pdf_layout_cluster(s, 1u);
    CHECK(cluster != NULL && cluster->glyph_count == 1u &&
          cluster->unicode_count == 0u);
    CHECK(cluster->visibility == QW_PDF_LAYOUT_VISIBILITY_VISIBLE);

    /* Semantic-only /ActualText: glyphless but selectable/searchable "Hi". */
    src = qw_pdf_layout_source(s, 2u);
    CHECK(src != NULL && src->glyph_count == 0u && src->unicode_count == 1u);
    u = qw_pdf_layout_unicode(s, src->unicode_offset, 1u);
    CHECK(u != NULL && u[0] == 0x41u);
    cluster = qw_pdf_layout_cluster(s, 2u);
    CHECK(cluster != NULL && cluster->glyph_count == 0u);
    CHECK(cluster->visibility == QW_PDF_LAYOUT_VISIBILITY_SEMANTIC_ONLY);
    CHECK(cluster->mapping_source == QW_PDF_LAYOUT_MAP_ACTUAL_TEXT &&
          cluster->confidence == QW_PDF_LAYOUT_CONFIDENCE_EXACT);
    CHECK(cluster->unicode_count == 2u);
    u = qw_pdf_layout_unicode(s, cluster->unicode_offset, 2u);
    CHECK(u != NULL && u[0] == 0x48u && u[1] == 0x69u);
    CHECK(cluster->ink_flags == QW_PDF_LAYOUT_INK_EMPTY);
    qw_pdf_layout_snapshot_destroy(&s);
}


int main(void) {
    fprintf(stderr, "[test] lifecycle\n");
    fflush(stderr);
    test_lifecycle();
    fprintf(stderr, "[test] one_to_many\n");
    fflush(stderr);
    test_one_to_many();
    fprintf(stderr, "[test] many_to_one\n");
    fflush(stderr);
    test_many_to_one();
    fprintf(stderr, "[test] zero_advance\n");
    fflush(stderr);
    test_zero_advance();
    fprintf(stderr, "[test] rotation_form_scope\n");
    fflush(stderr);
    test_rotation_form_scope();
    fprintf(stderr, "[test] glyphless_and_unicode_less\n");
    fflush(stderr);
    test_glyphless_and_unicode_less();
    if (g_failures != 0) {
        fprintf(stderr, "pdf_layout_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("pdf_layout_test: all checks passed\n");
    return 0;
}
