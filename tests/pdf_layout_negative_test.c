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


/* ---- Negative cases ------------------------------------------------------ */

/* ---- Negative cases ------------------------------------------------------ */

static void test_scope_font_errors(void) {
    static const uint8_t content[] = "(A)";
    QwPdfLayoutPageInfo page = page_info();
    QwPdfLayoutBuilder *b = NULL;
    QwPdfLayoutLimits limits;
    QwPdfLayoutScopeDesc sd;
    QwPdfLayoutFontDesc fd;
    QwError err;

    memset(&err, 0, sizeof(err));
    /* Root scope wrong parent / kind / out-of-range content. */
    CHECK(qw_pdf_layout_builder_create(&page, NULL, &b, &err) == QW_STATUS_OK);
    sd = scope_desc(content, 3u);
    sd.parent = 0u;
    EXPECT_FAIL(qw_pdf_layout_builder_add_scope(b, &sd, NULL, &err),
                QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_RANGE);
    qw_pdf_layout_builder_destroy(b);
    CHECK(qw_pdf_layout_builder_create(&page, NULL, &b, &err) == QW_STATUS_OK);
    sd = scope_desc(content, 3u);
    sd.kind = QW_PDF_LAYOUT_SCOPE_FORM_XOBJECT;
    EXPECT_FAIL(qw_pdf_layout_builder_add_scope(b, &sd, NULL, &err),
                QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_INVALID_ENUM);
    qw_pdf_layout_builder_destroy(b);
    CHECK(qw_pdf_layout_builder_create(&page, NULL, &b, &err) == QW_STATUS_OK);
    sd = scope_desc(content, 3u);
    sd.content = NULL;
    EXPECT_FAIL(qw_pdf_layout_builder_add_scope(b, &sd, NULL, &err),
                QW_STATUS_ERR_INVALID_ARGUMENT,
                QW_PDF_LAYOUT_ERROR_INVALID_ARGUMENT);
    qw_pdf_layout_builder_destroy(b);
    CHECK(qw_pdf_layout_builder_create(&page, NULL, &b, &err) == QW_STATUS_OK);
    sd = scope_desc(content, 3u);
    EXPECT_FAIL(qw_pdf_layout_builder_add_scope(b, NULL, NULL, &err),
                QW_STATUS_ERR_INVALID_ARGUMENT,
                QW_PDF_LAYOUT_ERROR_INVALID_ARGUMENT);
    qw_pdf_layout_builder_destroy(b);

    /* Form depth limit: max_form_depth = 0 allows only the root. */
    CHECK(qw_pdf_layout_limits_init(&limits) == QW_STATUS_OK);
    limits.max_form_depth = 0u;
    CHECK(qw_pdf_layout_builder_create(&page, &limits, &b, &err) == QW_STATUS_OK);
    sd = scope_desc(content, 3u);
    CHECK(qw_pdf_layout_builder_add_scope(b, &sd, NULL, &err) == QW_STATUS_OK);
    sd.kind = QW_PDF_LAYOUT_SCOPE_FORM_XOBJECT;
    sd.parent = 0u;
    EXPECT_FAIL(qw_pdf_layout_builder_add_scope(b, &sd, NULL, &err),
                QW_STATUS_ERR_RESOURCE_LIMIT, QW_PDF_LAYOUT_ERROR_LIMIT);
    qw_pdf_layout_builder_destroy(b);

    /* Content byte limit. */
    CHECK(qw_pdf_layout_limits_init(&limits) == QW_STATUS_OK);
    limits.max_content_bytes = 2u;
    CHECK(qw_pdf_layout_builder_create(&page, &limits, &b, &err) == QW_STATUS_OK);
    sd = scope_desc(content, 3u);
    EXPECT_FAIL(qw_pdf_layout_builder_add_scope(b, &sd, NULL, &err),
                QW_STATUS_ERR_RESOURCE_LIMIT, QW_PDF_LAYOUT_ERROR_LIMIT);
    qw_pdf_layout_builder_destroy(b);

    /* Non-root PAGE_CONTENT, parent out of range, unknown scope kind. */
    CHECK(qw_pdf_layout_builder_create(&page, NULL, &b, &err) == QW_STATUS_OK);
    sd = scope_desc(content, 3u);
    sd.parent = 5u;
    EXPECT_FAIL(qw_pdf_layout_builder_add_scope(b, &sd, NULL, &err),
                QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_RANGE);
    qw_pdf_layout_builder_destroy(b);
    CHECK(qw_pdf_layout_builder_create(&page, NULL, &b, &err) == QW_STATUS_OK);
    sd = scope_desc(content, 3u);
    sd.kind = (QwPdfLayoutScopeKind)0;
    EXPECT_FAIL(qw_pdf_layout_builder_add_scope(b, &sd, NULL, &err),
                QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_INVALID_ENUM);
    qw_pdf_layout_builder_destroy(b);

    /* Font errors and limit. */
    CHECK(qw_pdf_layout_limits_init(&limits) == QW_STATUS_OK);
    limits.max_fonts = 1u;
    CHECK(qw_pdf_layout_builder_create(&page, &limits, &b, &err) == QW_STATUS_OK);
    sd = scope_desc(content, 3u);
    CHECK(qw_pdf_layout_builder_add_scope(b, &sd, NULL, &err) == QW_STATUS_OK);
    fd = font_desc();
    CHECK(qw_pdf_layout_builder_add_font(b, &fd, NULL, &err) == QW_STATUS_OK);
    EXPECT_FAIL(qw_pdf_layout_builder_add_font(b, &fd, NULL, &err),
                QW_STATUS_ERR_RESOURCE_LIMIT, QW_PDF_LAYOUT_ERROR_LIMIT);
    qw_pdf_layout_builder_destroy(b);
    CHECK(qw_pdf_layout_builder_create(&page, NULL, &b, &err) == QW_STATUS_OK);
    fd = font_desc();
    fd.kind = (QwPdfLayoutFontKind)99;
    EXPECT_FAIL(qw_pdf_layout_builder_add_font(b, &fd, NULL, &err),
                QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_INVALID_ENUM);
    qw_pdf_layout_builder_destroy(b);
    CHECK(qw_pdf_layout_builder_create(&page, NULL, &b, &err) == QW_STATUS_OK);
    fd = font_desc();
    fd.flags = 1u << 30;
    EXPECT_FAIL(qw_pdf_layout_builder_add_font(b, &fd, NULL, &err),
                QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_INVALID_FLAGS);
    qw_pdf_layout_builder_destroy(b);
}

static void test_source_errors(void) {
    static const uint8_t content[] = "(A)";
    static uint32_t bad_unicode[1] = {0xD800u};
    static const uint32_t good_unicode[1] = {0x41u};
    QwPdfLayoutPageInfo page = page_info();
    QwPdfLayoutBuilder *b = NULL;
    QwPdfLayoutLimits limits;
    QwPdfLayoutScopeDesc sd;
    QwPdfLayoutFontDesc fd;
    QwPdfLayoutSourceDesc srcd;
    QwError err;
    uint32_t sid = 0u;

    memset(&err, 0, sizeof(err));
    srcd = source_desc(1u, 1u, 0x41u, 0u, QW_PDF_LAYOUT_NO_CID, 0u, 0u, 1u,
                       good_unicode, 1u, QW_PDF_LAYOUT_MAP_ENCODING_BASE,
                       QW_PDF_LAYOUT_CONFIDENCE_DERIVED, 0u);

#define SOURCE_FIXTURE()                                                     \
    do {                                                                     \
        CHECK(qw_pdf_layout_builder_create(&page, NULL, &b, &err) ==         \
              QW_STATUS_OK);                                                 \
        sd = scope_desc(content, 3u);                                        \
        CHECK(qw_pdf_layout_builder_add_scope(b, &sd, NULL, &err) ==         \
              QW_STATUS_OK);                                                 \
        fd = font_desc();                                                    \
        CHECK(qw_pdf_layout_builder_add_font(b, &fd, NULL, &err) ==          \
              QW_STATUS_OK);                                                 \
    } while (0)

    /* Truncated source range. */
    SOURCE_FIXTURE();
    srcd = source_desc(2u, 2u, 'A', 0u, QW_PDF_LAYOUT_NO_CID, 0u, 0u, 1u,
                       good_unicode, 1u, QW_PDF_LAYOUT_MAP_ENCODING_BASE,
                       QW_PDF_LAYOUT_CONFIDENCE_DERIVED, 0u);
    srcd.code_bytes[1] = 'A';
    EXPECT_FAIL(qw_pdf_layout_builder_add_source(b, &srcd, &sid, &err),
                QW_STATUS_ERR_FORMAT, QW_PDF_LAYOUT_ERROR_TRUNCATED_SOURCE);
    qw_pdf_layout_builder_destroy(b);

    /* span < byte_length / bad byte_length. */
    SOURCE_FIXTURE();
    srcd = source_desc(1u, 1u, 'A', 0u, QW_PDF_LAYOUT_NO_CID, 0u, 0u, 1u,
                       good_unicode, 1u, QW_PDF_LAYOUT_MAP_ENCODING_BASE,
                       QW_PDF_LAYOUT_CONFIDENCE_DERIVED, 0u);
    srcd.byte_length = 2u;
    EXPECT_FAIL(qw_pdf_layout_builder_add_source(b, &srcd, &sid, &err),
                QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_RANGE);
    qw_pdf_layout_builder_destroy(b);
    SOURCE_FIXTURE();
    srcd = source_desc(1u, 1u, 'A', 0u, QW_PDF_LAYOUT_NO_CID, 0u, 0u, 1u,
                       good_unicode, 1u, QW_PDF_LAYOUT_MAP_ENCODING_BASE,
                       QW_PDF_LAYOUT_CONFIDENCE_DERIVED, 0u);
    srcd.byte_length = 0u;
    EXPECT_FAIL(qw_pdf_layout_builder_add_source(b, &srcd, &sid, &err),
                QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_RANGE);
    qw_pdf_layout_builder_destroy(b);

    /* Literal code bytes disagree with content. */
    SOURCE_FIXTURE();
    srcd = source_desc(1u, 1u, 'B', 0u, QW_PDF_LAYOUT_NO_CID, 0u, 0u, 1u,
                       good_unicode, 1u, QW_PDF_LAYOUT_MAP_ENCODING_BASE,
                       QW_PDF_LAYOUT_CONFIDENCE_DERIVED, 0u);
    EXPECT_FAIL(qw_pdf_layout_builder_add_source(b, &srcd, &sid, &err),
                QW_STATUS_ERR_FORMAT, QW_PDF_LAYOUT_ERROR_SOURCE_BYTES);
    qw_pdf_layout_builder_destroy(b);

    /* Invalid Unicode scalar (surrogate). */
    SOURCE_FIXTURE();
    srcd = source_desc(1u, 1u, 'A', 0u, QW_PDF_LAYOUT_NO_CID, 0u, 0u, 1u,
                       bad_unicode, 1u, QW_PDF_LAYOUT_MAP_TO_UNICODE,
                       QW_PDF_LAYOUT_CONFIDENCE_EXACT, 0u);
    EXPECT_FAIL(qw_pdf_layout_builder_add_source(b, &srcd, &sid, &err),
                QW_STATUS_ERR_FORMAT, QW_PDF_LAYOUT_ERROR_INVALID_UNICODE);
    qw_pdf_layout_builder_destroy(b);

    /* Mapping/confidence disagree with unicode presence. */
    SOURCE_FIXTURE();
    srcd = source_desc(1u, 1u, 'A', 0u, QW_PDF_LAYOUT_NO_CID, 0u, 0u, 1u,
                       good_unicode, 1u, QW_PDF_LAYOUT_MAP_ENCODING_BASE,
                       QW_PDF_LAYOUT_CONFIDENCE_DERIVED, 0u);
    srcd.mapping_source = QW_PDF_LAYOUT_MAP_NONE;
    srcd.confidence = QW_PDF_LAYOUT_CONFIDENCE_UNKNOWN;
    EXPECT_FAIL(qw_pdf_layout_builder_add_source(b, &srcd, &sid, &err),
                QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_MAPPING);
    qw_pdf_layout_builder_destroy(b);

    /* Out-of-range scope/font, unknown flags, limit. */
    SOURCE_FIXTURE();
    srcd = source_desc(1u, 1u, 'A', 0u, QW_PDF_LAYOUT_NO_CID, 0u, 0u, 1u,
                       good_unicode, 1u, QW_PDF_LAYOUT_MAP_ENCODING_BASE,
                       QW_PDF_LAYOUT_CONFIDENCE_DERIVED, 0u);
    srcd.scope = 9u;
    EXPECT_FAIL(qw_pdf_layout_builder_add_source(b, &srcd, &sid, &err),
                QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_RANGE);
    qw_pdf_layout_builder_destroy(b);
    SOURCE_FIXTURE();
    srcd = source_desc(1u, 1u, 'A', 0u, QW_PDF_LAYOUT_NO_CID, 0u, 0u, 1u,
                       good_unicode, 1u, QW_PDF_LAYOUT_MAP_ENCODING_BASE,
                       QW_PDF_LAYOUT_CONFIDENCE_DERIVED, 0u);
    srcd.flags = 1u << 30;
    EXPECT_FAIL(qw_pdf_layout_builder_add_source(b, &srcd, &sid, &err),
                QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_INVALID_FLAGS);
    qw_pdf_layout_builder_destroy(b);

    CHECK(qw_pdf_layout_limits_init(&limits) == QW_STATUS_OK);
    limits.max_sources = 1u;
    CHECK(qw_pdf_layout_builder_create(&page, &limits, &b, &err) == QW_STATUS_OK);
    sd = scope_desc(content, 3u);
    CHECK(qw_pdf_layout_builder_add_scope(b, &sd, NULL, &err) == QW_STATUS_OK);
    fd = font_desc();
    CHECK(qw_pdf_layout_builder_add_font(b, &fd, NULL, &err) == QW_STATUS_OK);
    srcd = source_desc(1u, 1u, 'A', 0u, QW_PDF_LAYOUT_NO_CID, 0u, 0u, 1u,
                       good_unicode, 1u, QW_PDF_LAYOUT_MAP_ENCODING_BASE,
                       QW_PDF_LAYOUT_CONFIDENCE_DERIVED, 0u);
    CHECK(qw_pdf_layout_builder_add_source(b, &srcd, NULL, &err) == QW_STATUS_OK);
    EXPECT_FAIL(qw_pdf_layout_builder_add_source(b, &srcd, NULL, &err),
                QW_STATUS_ERR_RESOURCE_LIMIT, QW_PDF_LAYOUT_ERROR_LIMIT);
    qw_pdf_layout_builder_destroy(b);
#undef SOURCE_FIXTURE
}

static void test_glyph_cluster_errors(void) {
    static const uint8_t content[] = "(A)";
    static const uint32_t u_a[1] = {0x41u};
    static uint32_t bad_unicode[1] = {0x110000u};
    QwPdfLayoutPageInfo page = page_info();
    QwPdfLayoutBuilder *b = NULL;
    QwPdfLayoutLimits limits;
    QwPdfLayoutScopeDesc sd;
    QwPdfLayoutFontDesc fd;
    QwPdfLayoutSourceDesc srcd;
    QwPdfLayoutGlyphDesc gd;
    QwPdfLayoutClusterDesc cd;
    QwError err;

    memset(&err, 0, sizeof(err));
    gd = glyph_desc(0u, QW_PDF_LAYOUT_NO_CID, 7u, 0u, 0u, 0u, 0u, 1u, u_a, 1u,
                    QW_PDF_LAYOUT_MAP_ENCODING_BASE,
                    QW_PDF_LAYOUT_CONFIDENCE_DERIVED,
                    QW_PDF_LAYOUT_VISIBILITY_VISIBLE,
                    QW_PDF_LAYOUT_WRITING_HORIZONTAL,
                    QW_PDF_LAYOUT_DIRECTION_LTR, 0u,
                    matrix(10.0, 0.0, 0.0, 10.0, 10.0, 50.0), point(10.0, 50.0),
                    vector(1.0, 0.0), vector(5.0, 0.0),
                    make_quad(10.0, 50.0, 5.0, 0.0, 0.0, 10.0),
                    QW_PDF_LAYOUT_INK_VALID, make_rect(10.5, 50.0, 14.5, 57.0));
    cd = cluster_desc(0u, 0u, 0u, 1u, 0u, 1u, u_a, 1u,
                      QW_PDF_LAYOUT_MAP_ENCODING_BASE,
                      QW_PDF_LAYOUT_CONFIDENCE_DERIVED,
                      QW_PDF_LAYOUT_VISIBILITY_VISIBLE,
                      QW_PDF_LAYOUT_WRITING_HORIZONTAL,
                      QW_PDF_LAYOUT_DIRECTION_LTR, 0u, point(10.0, 50.0),
                      vector(1.0, 0.0), vector(5.0, 0.0),
                      make_quad(10.0, 50.0, 5.0, 0.0, 0.0, 10.0),
                      QW_PDF_LAYOUT_INK_VALID,
                      make_rect(10.5, 50.0, 14.5, 57.0));
    srcd = source_desc(1u, 1u, 'A', 0u, QW_PDF_LAYOUT_NO_CID, 0u, 0u, 1u,
                       u_a, 1u, QW_PDF_LAYOUT_MAP_ENCODING_BASE,
                       QW_PDF_LAYOUT_CONFIDENCE_DERIVED, 0u);
    {
        const QwPdfLayoutSourceDesc srcd_base = srcd;
        const QwPdfLayoutGlyphDesc gd_base = gd;
        const QwPdfLayoutClusterDesc cd_base = cd;

#define GLYPH_FIXTURE()                                                      \
    do {                                                                     \
        srcd = srcd_base;                                                    \
        gd = gd_base;                                                        \
        cd = cd_base;                                                        \
        CHECK(qw_pdf_layout_builder_create(&page, NULL, &b, &err) ==         \
              QW_STATUS_OK);                                                 \
        sd = scope_desc(content, 3u);                                        \
        CHECK(qw_pdf_layout_builder_add_scope(b, &sd, NULL, &err) ==         \
              QW_STATUS_OK);                                                 \
        fd = font_desc();                                                    \
        CHECK(qw_pdf_layout_builder_add_font(b, &fd, NULL, &err) ==          \
              QW_STATUS_OK);                                                 \
        CHECK(qw_pdf_layout_builder_add_source(b, &srcd, NULL, &err) ==      \
              QW_STATUS_OK);                                                 \
    } while (0)

    /* Glyph geometry and enum errors. */
    GLYPH_FIXTURE();
    gd.baseline.dx = 0.0;
    gd.baseline.dy = 0.0;
    EXPECT_FAIL(qw_pdf_layout_builder_add_glyph(b, &gd, NULL, &err),
                QW_STATUS_ERR_INVALID_ARGUMENT,
                QW_PDF_LAYOUT_ERROR_INVALID_GEOMETRY);
    qw_pdf_layout_builder_destroy(b);
    GLYPH_FIXTURE();
    gd.matrix.a = NAN;
    EXPECT_FAIL(qw_pdf_layout_builder_add_glyph(b, &gd, NULL, &err),
                QW_STATUS_ERR_INVALID_ARGUMENT,
                QW_PDF_LAYOUT_ERROR_INVALID_GEOMETRY);
    qw_pdf_layout_builder_destroy(b);
    GLYPH_FIXTURE();
    gd.ink_flags = QW_PDF_LAYOUT_INK_EMPTY | QW_PDF_LAYOUT_INK_VALID;
    EXPECT_FAIL(qw_pdf_layout_builder_add_glyph(b, &gd, NULL, &err),
                QW_STATUS_ERR_INVALID_ARGUMENT,
                QW_PDF_LAYOUT_ERROR_INVALID_FLAGS);
    qw_pdf_layout_builder_destroy(b);
    GLYPH_FIXTURE();
    gd.visibility = QW_PDF_LAYOUT_VISIBILITY_UNSPECIFIED;
    EXPECT_FAIL(qw_pdf_layout_builder_add_glyph(b, &gd, NULL, &err),
                QW_STATUS_ERR_INVALID_ARGUMENT,
                QW_PDF_LAYOUT_ERROR_INVALID_ENUM);
    qw_pdf_layout_builder_destroy(b);
    GLYPH_FIXTURE();
    gd.paint_index = 1u;
    EXPECT_FAIL(qw_pdf_layout_builder_add_glyph(b, &gd, NULL, &err),
                QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_RANGE);
    qw_pdf_layout_builder_destroy(b);
    GLYPH_FIXTURE();
    gd.font = 9u;
    EXPECT_FAIL(qw_pdf_layout_builder_add_glyph(b, &gd, NULL, &err),
                QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_RANGE);
    qw_pdf_layout_builder_destroy(b);
    GLYPH_FIXTURE();
    gd.source_first = 5u;
    EXPECT_FAIL(qw_pdf_layout_builder_add_glyph(b, &gd, NULL, &err),
                QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_RANGE);
    qw_pdf_layout_builder_destroy(b);
    GLYPH_FIXTURE();
    gd.source_count = 0u;
    gd.scope = 9u;
    gd.byte_length = 0u;
    memset(gd.code_bytes, 0, sizeof(gd.code_bytes));
    EXPECT_FAIL(qw_pdf_layout_builder_add_glyph(b, &gd, NULL, &err),
                QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_RANGE);
    qw_pdf_layout_builder_destroy(b);
    GLYPH_FIXTURE();
    gd.unicode = bad_unicode;
    gd.unicode_count = 1u;
    gd.mapping_source = QW_PDF_LAYOUT_MAP_TO_UNICODE;
    gd.confidence = QW_PDF_LAYOUT_CONFIDENCE_EXACT;
    EXPECT_FAIL(qw_pdf_layout_builder_add_glyph(b, &gd, NULL, &err),
                QW_STATUS_ERR_FORMAT, QW_PDF_LAYOUT_ERROR_INVALID_UNICODE);
    qw_pdf_layout_builder_destroy(b);

    /* Glyph limit. */
    CHECK(qw_pdf_layout_limits_init(&limits) == QW_STATUS_OK);
    limits.max_glyphs = 1u;
    CHECK(qw_pdf_layout_builder_create(&page, &limits, &b, &err) == QW_STATUS_OK);
    sd = scope_desc(content, 3u);
    CHECK(qw_pdf_layout_builder_add_scope(b, &sd, NULL, &err) == QW_STATUS_OK);
    fd = font_desc();
    CHECK(qw_pdf_layout_builder_add_font(b, &fd, NULL, &err) == QW_STATUS_OK);
    gd = gd_base;
    CHECK(qw_pdf_layout_builder_add_source(b, &srcd, NULL, &err) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_builder_add_glyph(b, &gd, NULL, &err) == QW_STATUS_OK);
    EXPECT_FAIL(qw_pdf_layout_builder_add_glyph(b, &gd, NULL, &err),
                QW_STATUS_ERR_RESOURCE_LIMIT, QW_PDF_LAYOUT_ERROR_LIMIT);
    qw_pdf_layout_builder_destroy(b);

    /* Cluster-level negatives. */
    {
        QwPdfLayoutClusterDesc bad;
        memset(&err, 0, sizeof(err));
        /* Empty cluster. */
        CHECK(qw_pdf_layout_builder_create(&page, NULL, &b, &err) == QW_STATUS_OK);
        sd = scope_desc(content, 3u);
        CHECK(qw_pdf_layout_builder_add_scope(b, &sd, NULL, &err) == QW_STATUS_OK);
        fd = font_desc();
        CHECK(qw_pdf_layout_builder_add_font(b, &fd, NULL, &err) == QW_STATUS_OK);
        CHECK(qw_pdf_layout_builder_add_source(b, &srcd, NULL, &err) == QW_STATUS_OK);
        CHECK(qw_pdf_layout_builder_add_glyph(b, &gd, NULL, &err) == QW_STATUS_OK);
        bad = cd;
        bad.source_count = 0u;
        bad.glyph_count = 0u;
        EXPECT_FAIL(qw_pdf_layout_builder_add_cluster(b, &bad, NULL, &err),
                    QW_STATUS_ERR_INVALID_ARGUMENT,
                    QW_PDF_LAYOUT_ERROR_CLUSTER);
        qw_pdf_layout_builder_destroy(b);

        /* Out-of-range ranges. */
        CHECK(qw_pdf_layout_builder_create(&page, NULL, &b, &err) == QW_STATUS_OK);
        sd = scope_desc(content, 3u);
        CHECK(qw_pdf_layout_builder_add_scope(b, &sd, NULL, &err) == QW_STATUS_OK);
        fd = font_desc();
        CHECK(qw_pdf_layout_builder_add_font(b, &fd, NULL, &err) == QW_STATUS_OK);
        CHECK(qw_pdf_layout_builder_add_source(b, &srcd, NULL, &err) == QW_STATUS_OK);
        CHECK(qw_pdf_layout_builder_add_glyph(b, &gd, NULL, &err) == QW_STATUS_OK);
        bad = cd;
        bad.source_first = 5u;
        EXPECT_FAIL(qw_pdf_layout_builder_add_cluster(b, &bad, NULL, &err),
                    QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_RANGE);
        qw_pdf_layout_builder_destroy(b);

        /* Glyphless cluster cannot be VISIBLE; glyph aggregate mismatch. */
        CHECK(qw_pdf_layout_builder_create(&page, NULL, &b, &err) == QW_STATUS_OK);
        sd = scope_desc(content, 3u);
        CHECK(qw_pdf_layout_builder_add_scope(b, &sd, NULL, &err) == QW_STATUS_OK);
        fd = font_desc();
        CHECK(qw_pdf_layout_builder_add_font(b, &fd, NULL, &err) == QW_STATUS_OK);
        CHECK(qw_pdf_layout_builder_add_source(b, &srcd, NULL, &err) == QW_STATUS_OK);
        CHECK(qw_pdf_layout_builder_add_glyph(b, &gd, NULL, &err) == QW_STATUS_OK);
        bad = cd;
        bad.glyph_count = 0u;
        bad.glyph_first = 0u;
        bad.visibility = QW_PDF_LAYOUT_VISIBILITY_VISIBLE;
        bad.source_count = 1u;
        bad.advance.dx = 0.0;
        bad.selection_quad = make_quad(10.0, 50.0, 0.0, 0.0, 0.0, 10.0);
        EXPECT_FAIL(qw_pdf_layout_builder_add_cluster(b, &bad, NULL, &err),
                    QW_STATUS_ERR_INVALID_ARGUMENT,
                    QW_PDF_LAYOUT_ERROR_CLUSTER);
        qw_pdf_layout_builder_destroy(b);
    }

    /* Finish-time cross-record errors. */
    {
        QwPdfLayoutSnapshot *snap = NULL;
        /* Unassigned glyph (cluster has 0 glyphs because none added? Use
         * two clusters: one overlap; and then an unassigned case). */
        /* Overlap: two clusters both claim source 0/glyph 0. */
        CHECK(qw_pdf_layout_builder_create(&page, NULL, &b, &err) == QW_STATUS_OK);
        sd = scope_desc(content, 3u);
        CHECK(qw_pdf_layout_builder_add_scope(b, &sd, NULL, &err) == QW_STATUS_OK);
        fd = font_desc();
        CHECK(qw_pdf_layout_builder_add_font(b, &fd, NULL, &err) == QW_STATUS_OK);
        CHECK(qw_pdf_layout_builder_add_source(b, &srcd, NULL, &err) == QW_STATUS_OK);
        CHECK(qw_pdf_layout_builder_add_glyph(b, &gd, NULL, &err) == QW_STATUS_OK);
        CHECK(qw_pdf_layout_builder_add_cluster(b, &cd, NULL, &err) == QW_STATUS_OK);
        cd.logical_index = 1u;
        cd.paint_index = 1u;
        CHECK(qw_pdf_layout_builder_add_cluster(b, &cd, NULL, &err) == QW_STATUS_OK);
        EXPECT_FAIL(qw_pdf_layout_builder_finish(b, &snap, &err),
                    QW_STATUS_ERR_INVALID_ARGUMENT,
                    QW_PDF_LAYOUT_ERROR_CLUSTER);
        CHECK(snap == NULL);
        qw_pdf_layout_builder_destroy(b);

        /* Duplicate logical order index. */
        {
            static const uint8_t c2[] = "(B)";
            QwPdfLayoutScopeDesc sd2 = scope_desc(c2, 3u);
            QwPdfLayoutSourceDesc s_b = source_desc(
                1u, 1u, 'B', 0u, QW_PDF_LAYOUT_NO_CID, 0u, 0u, 0u, NULL, 0u,
                QW_PDF_LAYOUT_MAP_NONE, QW_PDF_LAYOUT_CONFIDENCE_UNKNOWN, 0u);
            QwPdfLayoutSourceDesc s_a = source_desc(
                1u, 1u, 'A', 0u, QW_PDF_LAYOUT_NO_CID, 1u, 0u, 1u, u_a, 1u,
                QW_PDF_LAYOUT_MAP_ENCODING_BASE,
                QW_PDF_LAYOUT_CONFIDENCE_DERIVED, 0u);
            QwPdfLayoutGlyphDesc g_a = gd;
            QwPdfLayoutClusterDesc c_a = cd;
            QwPdfLayoutClusterDesc c_b = cd;
            sd2.kind = QW_PDF_LAYOUT_SCOPE_FORM_XOBJECT;
            sd2.parent = 0u;
            s_b.scope = 1u;
            CHECK(qw_pdf_layout_builder_create(&page, NULL, &b, &err) == QW_STATUS_OK);
            CHECK(qw_pdf_layout_builder_add_scope(b, &sd, NULL, &err) == QW_STATUS_OK);
            CHECK(qw_pdf_layout_builder_add_scope(b, &sd2, NULL, &err) == QW_STATUS_OK);
            CHECK(qw_pdf_layout_builder_add_font(b, &fd, NULL, &err) == QW_STATUS_OK);
            (void)c2;
            /* Source 0 is glyphless B; source 1 is A with glyph 0. */
            CHECK(qw_pdf_layout_builder_add_source(b, &s_b, NULL, &err) == QW_STATUS_OK);
            CHECK(qw_pdf_layout_builder_add_source(b, &s_a, NULL, &err) == QW_STATUS_OK);
            g_a.source_first = 1u;
            g_a.source_count = 1u;
            g_a.cluster = 1u;
            g_a.logical_index = 0u;
            g_a.paint_index = 0u;
            CHECK(qw_pdf_layout_builder_add_glyph(b, &g_a, NULL, &err) == QW_STATUS_OK);
            c_b.source_first = 0u;
            c_b.source_count = 1u;
            c_b.glyph_first = 0u;
            c_b.glyph_count = 0u;
            c_b.unicode = NULL;
            c_b.unicode_count = 0u;
            c_b.mapping_source = QW_PDF_LAYOUT_MAP_NONE;
            c_b.confidence = QW_PDF_LAYOUT_CONFIDENCE_UNKNOWN;
            c_b.visibility = QW_PDF_LAYOUT_VISIBILITY_BLANK;
            c_b.origin.x = 20.0;
            c_b.origin.y = 50.0;
            c_b.advance.dx = 2.0;
            c_b.selection_quad = make_quad(20.0, 50.0, 2.0, 0.0, 0.0, 10.0);
            c_b.ink_flags = QW_PDF_LAYOUT_INK_EMPTY;
            c_b.ink_bounds = make_rect(0.0, 0.0, 0.0, 0.0);
            c_b.logical_index = 0u;
            c_b.paint_index = 0u;
            CHECK(qw_pdf_layout_builder_add_cluster(b, &c_b, NULL, &err) == QW_STATUS_OK);
            c_a.source_first = 1u;
            c_a.source_count = 1u;
            c_a.glyph_first = 0u;
            c_a.glyph_count = 1u;
            c_a.logical_index = 0u;
            c_a.paint_index = 1u;
            CHECK(qw_pdf_layout_builder_add_cluster(b, &c_a, NULL, &err) == QW_STATUS_OK);
            EXPECT_FAIL(qw_pdf_layout_builder_finish(b, &snap, &err),
                        QW_STATUS_ERR_INVALID_ARGUMENT,
                        QW_PDF_LAYOUT_ERROR_CLUSTER);
            CHECK(snap == NULL);
            qw_pdf_layout_builder_destroy(b);
        }
    }
#undef GLYPH_FIXTURE
    }
}

static void test_finish_negative(void) {
    static const uint8_t content[] = "(A)";
    static const uint32_t u_a[1] = {0x41u};
    QwPdfLayoutPageInfo page = page_info();
    QwPdfLayoutBuilder *b = NULL;
    QwPdfLayoutSnapshot *s = NULL;
    QwPdfLayoutLimits limits;
    QwPdfLayoutScopeDesc sd;
    QwPdfLayoutFontDesc fd;
    QwPdfLayoutSourceDesc srcd;
    QwPdfLayoutGlyphDesc gd;
    QwPdfLayoutClusterDesc cd;
    QwError err;

    memset(&err, 0, sizeof(err));
    srcd = source_desc(1u, 1u, 'A', 0u, QW_PDF_LAYOUT_NO_CID, 0u, 0u, 1u,
                       u_a, 1u, QW_PDF_LAYOUT_MAP_ENCODING_BASE,
                       QW_PDF_LAYOUT_CONFIDENCE_DERIVED, 0u);
    gd = glyph_desc(0u, QW_PDF_LAYOUT_NO_CID, 7u, 0u, 0u, 0u, 0u, 1u, u_a, 1u,
                    QW_PDF_LAYOUT_MAP_ENCODING_BASE,
                    QW_PDF_LAYOUT_CONFIDENCE_DERIVED,
                    QW_PDF_LAYOUT_VISIBILITY_VISIBLE,
                    QW_PDF_LAYOUT_WRITING_HORIZONTAL,
                    QW_PDF_LAYOUT_DIRECTION_LTR, 0u,
                    matrix(10.0, 0.0, 0.0, 10.0, 10.0, 50.0), point(10.0, 50.0),
                    vector(1.0, 0.0), vector(5.0, 0.0),
                    make_quad(10.0, 50.0, 5.0, 0.0, 0.0, 10.0),
                    QW_PDF_LAYOUT_INK_VALID, make_rect(10.5, 50.0, 14.5, 57.0));
    cd = cluster_desc(0u, 0u, 0u, 1u, 0u, 1u, u_a, 1u,
                      QW_PDF_LAYOUT_MAP_ENCODING_BASE,
                      QW_PDF_LAYOUT_CONFIDENCE_DERIVED,
                      QW_PDF_LAYOUT_VISIBILITY_VISIBLE,
                      QW_PDF_LAYOUT_WRITING_HORIZONTAL,
                      QW_PDF_LAYOUT_DIRECTION_LTR, 0u, point(10.0, 50.0),
                      vector(1.0, 0.0), vector(5.0, 0.0),
                      make_quad(10.0, 50.0, 5.0, 0.0, 0.0, 10.0),
                      QW_PDF_LAYOUT_INK_VALID,
                      make_rect(10.5, 50.0, 14.5, 57.0));

    /* Unassigned glyph: cluster 0 claims source 0 and no glyph, while glyph 0
     * is claimed by no cluster (its cluster field is forced to 0 so finish
     * must report the cluster mismatch). */
    CHECK(qw_pdf_layout_builder_create(&page, NULL, &b, &err) == QW_STATUS_OK);
    sd = scope_desc(content, 3u);
    CHECK(qw_pdf_layout_builder_add_scope(b, &sd, NULL, &err) == QW_STATUS_OK);
    fd = font_desc();
    CHECK(qw_pdf_layout_builder_add_font(b, &fd, NULL, &err) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_builder_add_source(b, &srcd, NULL, &err) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_builder_add_glyph(b, &gd, NULL, &err) == QW_STATUS_OK);
    cd.glyph_first = 0u;
    cd.glyph_count = 0u;
    cd.logical_index = 0u;
    cd.paint_index = 0u;
    cd.visibility = QW_PDF_LAYOUT_VISIBILITY_BLANK;
    cd.advance.dx = 0.0;
    cd.selection_quad = make_quad(10.0, 50.0, 0.0, 0.0, 0.0, 10.0);
    cd.ink_flags = QW_PDF_LAYOUT_INK_EMPTY;
    cd.ink_bounds = make_rect(0.0, 0.0, 0.0, 0.0);
    CHECK(qw_pdf_layout_builder_add_cluster(b, &cd, NULL, &err) == QW_STATUS_OK);
    EXPECT_FAIL(qw_pdf_layout_builder_finish(b, &s, &err),
                QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_CLUSTER);
    CHECK(s == NULL);
    qw_pdf_layout_builder_destroy(b);

    /* Unicode limit. */
    cd = cluster_desc(0u, 0u, 0u, 1u, 0u, 1u, u_a, 1u,
                      QW_PDF_LAYOUT_MAP_ENCODING_BASE,
                      QW_PDF_LAYOUT_CONFIDENCE_DERIVED,
                      QW_PDF_LAYOUT_VISIBILITY_VISIBLE,
                      QW_PDF_LAYOUT_WRITING_HORIZONTAL,
                      QW_PDF_LAYOUT_DIRECTION_LTR, 0u, point(10.0, 50.0),
                      vector(1.0, 0.0), vector(5.0, 0.0),
                      make_quad(10.0, 50.0, 5.0, 0.0, 0.0, 10.0),
                      QW_PDF_LAYOUT_INK_VALID,
                      make_rect(10.5, 50.0, 14.5, 57.0));
    CHECK(qw_pdf_layout_limits_init(&limits) == QW_STATUS_OK);
    limits.max_unicode = 2u;
    CHECK(qw_pdf_layout_builder_create(&page, &limits, &b, &err) == QW_STATUS_OK);
    sd = scope_desc(content, 3u);
    CHECK(qw_pdf_layout_builder_add_scope(b, &sd, NULL, &err) == QW_STATUS_OK);
    fd = font_desc();
    CHECK(qw_pdf_layout_builder_add_font(b, &fd, NULL, &err) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_builder_add_source(b, &srcd, NULL, &err) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_builder_add_glyph(b, &gd, NULL, &err) == QW_STATUS_OK);
    EXPECT_FAIL(qw_pdf_layout_builder_add_cluster(b, &cd, NULL, &err),
                QW_STATUS_ERR_RESOURCE_LIMIT, QW_PDF_LAYOUT_ERROR_LIMIT);
    qw_pdf_layout_builder_destroy(b);
}

int main(void) {
    fprintf(stderr, "[test] scope_font_errors\n");
    fflush(stderr);
    test_scope_font_errors();
    fprintf(stderr, "[test] source_errors\n");
    fflush(stderr);
    test_source_errors();
    fprintf(stderr, "[test] glyph_cluster_errors\n");
    fflush(stderr);
    test_glyph_cluster_errors();
    fprintf(stderr, "[test] finish_negative\n");
    fflush(stderr);
    test_finish_negative();
    if (g_failures != 0) {
        fprintf(stderr, "pdf_layout_negative_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("pdf_layout_negative_test: all checks passed\n");
    return 0;
}
