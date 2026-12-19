/*
 * T09 page/display/device coordinate transform tests.
 *
 * Covers:
 *   - 0/90/180/270 page /Rotate composed with arbitrary content rotation and
 *     mirroring (glyph quads in user space);
 *   - non-zero / negative CropBox origins and /UserUnit 0.5/1/2;
 *   - fractional scale, fractional local viewports, viewports crossing the
 *     page edge (clipping), and mirrored display (x/y/both);
 *   - forward/inverse roundtrip of all four corners and interior hit points
 *     (continuous <= 1e-9, plus pixel-centre back-projection <= 0.5 px);
 *   - integer-aligned device tiles / row bands equal the full-page mapping
 *     shifted by the tile origin;
 *   - affine matrix helpers and invalid-argument rejection;
 *   - reference display-space values from T01 S18/S19/S20/S21 and 180/270.
 *
 * The oracle is written independently from the C implementation (using the
 * T01 "to_display" formula), and expected device extents use
 * ceil(viewport_points * scale) like qw_raster_plan_extent().
 */

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf.h"
#include "pdf_geometry.h"

#ifndef M_PI
#  define M_PI 3.14159265358979323846
#endif

#define GEOM_TOL 1e-9
#define PIXEL_TOL 0.5

static int g_failures;
static long g_checks;
static long g_mappings;

#define CHECK(cond)                                                             \
    do {                                                                        \
        g_checks++;                                                             \
        if (!(cond)) {                                                          \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);     \
            g_failures++;                                                       \
        }                                                                       \
    } while (0)

#define NEAR(a, b) (fabs((a) - (b)) <= GEOM_TOL)

typedef struct GeoStats {
    double max_user_roundtrip;
    double max_display_roundtrip;
    double max_device_roundtrip;
    double max_pixel_center;
    double max_quantize_px;
    double max_tile_delta;
    double max_matrix_delta;
} GeoStats;

static void update_max(double *slot, double value) {
    if (value > *slot) {
        *slot = value;
    }
}

static QwPdfLayoutPageInfo make_page(const QwPdfLayoutRect *media,
                                     const QwPdfLayoutRect *crop,
                                     int rotation, double user_unit) {
    QwPdfLayoutPageInfo info;
    memset(&info, 0, sizeof(info));
    info.struct_size = sizeof(info);
    info.media_box = *media;
    info.crop_box = *crop;
    info.rotation = rotation;
    info.user_unit = user_unit;
    return info;
}

/* Independent oracle: T01 to_display (with /UserUnit). */
static void oracle_display(const QwPdfLayoutPageInfo *p, double ux, double uy,
                           double *dx, double *dy) {
    double uu = p->user_unit;
    double x = ux;
    double y = uy;
    double cx0 = p->crop_box.x0;
    double cy0 = p->crop_box.y0;
    double cx1 = p->crop_box.x1;
    double cy1 = p->crop_box.y1;
    switch (p->rotation) {
    case 90:
        *dx = (y - cy0) * uu;
        *dy = (x - cx0) * uu;
        break;
    case 180:
        *dx = (cx1 - x) * uu;
        *dy = (y - cy0) * uu;
        break;
    case 270:
        *dx = (cy1 - y) * uu;
        *dy = (cx1 - x) * uu;
        break;
    case 0:
    default:
        *dx = (x - cx0) * uu;
        *dy = (cy1 - y) * uu;
        break;
    }
}

static void oracle_page_size(const QwPdfLayoutPageInfo *p, double *w,
                             double *h) {
    double cw = (p->crop_box.x1 - p->crop_box.x0) * p->user_unit;
    double ch = (p->crop_box.y1 - p->crop_box.y0) * p->user_unit;
    if (p->rotation == 90 || p->rotation == 270) {
        *w = ch;
        *h = cw;
    } else {
        *w = cw;
        *h = ch;
    }
}

static void expected_viewport(const QwPdfLayoutPageInfo *p,
                              const QwPdfLayoutRect *vp, double *x0,
                              double *y0, double *x1, double *y1) {
    double page_w;
    double page_h;
    oracle_page_size(p, &page_w, &page_h);
    if (vp == NULL) {
        *x0 = 0.0;
        *y0 = 0.0;
        *x1 = page_w;
        *y1 = page_h;
    } else {
        *x0 = vp->x0 < 0.0 ? 0.0 : vp->x0;
        *y0 = vp->y0 < 0.0 ? 0.0 : vp->y0;
        *x1 = vp->x1 > page_w ? page_w : vp->x1;
        *y1 = vp->y1 > page_h ? page_h : vp->y1;
    }
}

static void oracle_device(const QwPdfLayoutPageInfo *p,
                          const QwPdfLayoutRect *vp, double scale,
                          int mirror_x, int mirror_y, double ux, double uy,
                          double *px, double *py, double *dx, double *dy) {
    double vx0;
    double vy0;
    double vx1;
    double vy1;
    double lx;
    double ly;
    double ox;
    double oy;
    oracle_display(p, ux, uy, &ox, &oy);
    expected_viewport(p, vp, &vx0, &vy0, &vx1, &vy1);
    lx = ox - vx0;
    ly = oy - vy0;
    if (mirror_x) {
        lx = (vx1 - vx0) - lx;
    }
    if (mirror_y) {
        ly = (vy1 - vy0) - ly;
    }
    *px = lx * scale;
    *py = ly * scale;
    if (dx != NULL) {
        *dx = ox;
    }
    if (dy != NULL) {
        *dy = oy;
    }
}

static void check_point(const QwPdfDisplayMapping *m,
                        const QwPdfLayoutPageInfo *page,
                        const QwPdfLayoutRect *vp, double ux, double uy,
                        GeoStats *stats) {
    double dx;
    double dy;
    double ex;
    double ey;
    double px;
    double py;
    double opx;
    double opy;
    double bx;
    double by;
    double bpx;
    double bpy;
    double ux2;
    double uy2;
    double tol;
    double scale = m->scale;
    int mirror_x = m->mirror_x;
    int mirror_y = m->mirror_y;

    CHECK(qw_pdf_display_mapping_user_to_display(m, ux, uy, &dx, &dy) ==
          QW_STATUS_OK);
    oracle_display(page, ux, uy, &ex, &ey);
    CHECK(NEAR(dx, ex));
    CHECK(NEAR(dy, ey));
    /* The mapping's display coords must be independent of viewport/mirror. */
    CHECK(qw_pdf_display_mapping_display_to_user(m, dx, dy, &ux2, &uy2) ==
          QW_STATUS_OK);
    update_max(&stats->max_user_roundtrip, fmax(fabs(ux2 - ux), fabs(uy2 - uy)));
    CHECK(NEAR(ux2, ux));
    CHECK(NEAR(uy2, uy));
    /* Affine display matrix agrees with the point transform. */
    {
        QwPdfLayoutMatrix matrix =
            qw_pdf_display_mapping_user_to_display_matrix(m);
        double mx = matrix.a * ux + matrix.c * uy + matrix.e;
        double my = matrix.b * ux + matrix.d * uy + matrix.f;
        update_max(&stats->max_matrix_delta,
                   fmax(fabs(mx - dx), fabs(my - dy)));
        CHECK(NEAR(mx, dx) && NEAR(my, dy));
    }
    CHECK(qw_pdf_display_mapping_user_to_device(m, ux, uy, &px, &py) ==
          QW_STATUS_OK);
    oracle_device(page, vp, scale, mirror_x, mirror_y, ux, uy, &opx, &opy,
                  NULL, NULL);
    CHECK(NEAR(px, opx));
    CHECK(NEAR(py, opy));
    CHECK(qw_pdf_display_mapping_device_to_user(m, px, py, &ux2, &uy2) ==
          QW_STATUS_OK);
    update_max(&stats->max_device_roundtrip,
               fmax(fabs(ux2 - ux), fabs(uy2 - uy)) * scale);
    CHECK(NEAR(ux2, ux));
    CHECK(NEAR(uy2, uy));
    {
        QwPdfLayoutMatrix matrix =
            qw_pdf_display_mapping_user_to_device_matrix(m);
        double mx = matrix.a * ux + matrix.c * uy + matrix.e;
        double my = matrix.b * ux + matrix.d * uy + matrix.f;
        update_max(&stats->max_matrix_delta,
                   fmax(fabs(mx - px), fabs(my - py)));
        CHECK(NEAR(mx, px) && NEAR(my, py));
    }
    /* Inverse matrix helpers agree with the inverse point transforms. */
    {
        QwPdfLayoutMatrix d2u =
            qw_pdf_display_mapping_display_to_user_matrix(m);
        QwPdfLayoutMatrix v2u =
            qw_pdf_display_mapping_device_to_user_matrix(m);
        double mx = d2u.a * dx + d2u.c * dy + d2u.e;
        double my = d2u.b * dx + d2u.d * dy + d2u.f;
        double vx = v2u.a * px + v2u.c * py + v2u.e;
        double vy = v2u.b * px + v2u.d * py + v2u.f;
        update_max(&stats->max_matrix_delta,
                   fmax(fmax(fabs(mx - ux), fabs(my - uy)),
                        fmax(fabs(vx - ux), fabs(vy - uy))));
        CHECK(NEAR(mx, ux) && NEAR(my, uy));
        CHECK(NEAR(vx, ux) && NEAR(vy, uy));
    }
    /* Quantize to a pixel and back-project from the pixel centre. */
    tol = 1e-9;
    if (qw_pdf_display_mapping_device_in_bounds(m, px, py) && m->width >= 1 &&
        m->height >= 1) {
        int ix = (int)floor(px);
        int iy = (int)floor(py);
        double qx;
        double qy;
        if (ix >= m->width) {
            ix = m->width - 1;
        }
        if (iy >= m->height) {
            iy = m->height - 1;
        }
        if (ix < 0) {
            ix = 0;
        }
        if (iy < 0) {
            iy = 0;
        }
        qx = fabs((double)ix + 0.5 - px);
        qy = fabs((double)iy + 0.5 - py);
        update_max(&stats->max_quantize_px, fmax(qx, qy));
        CHECK(qx <= PIXEL_TOL + tol && qy <= PIXEL_TOL + tol);
        CHECK(qw_pdf_display_mapping_device_center_to_user(m, ix, iy, &bx,
                                                           &by) ==
              QW_STATUS_OK);
        CHECK(qw_pdf_display_mapping_user_to_device(m, bx, by, &bpx, &bpy) ==
              QW_STATUS_OK);
        update_max(&stats->max_pixel_center,
                   fmax(fabs(bpx - ((double)ix + 0.5)),
                        fabs(bpy - ((double)iy + 0.5))));
        CHECK(fabs(bpx - ((double)ix + 0.5)) <= PIXEL_TOL + tol);
        CHECK(fabs(bpy - ((double)iy + 0.5)) <= PIXEL_TOL + tol);
    }
}

static int check_tile(const QwPdfDisplayMapping *full,
                      const QwPdfLayoutPageInfo *page,
                      const QwPdfLayoutRect *vp, int x0, int y0, int x1,
                      int y1, double (*points)[2], size_t point_count,
                      GeoStats *stats) {
    QwPdfDisplayMapping tile;
    size_t i;
    if (qw_pdf_display_mapping_tile(full, x0, y0, x1, y1, &tile) !=
        QW_STATUS_OK) {
        return 0;
    }
    CHECK(tile.width == x1 - x0 && tile.height == y1 - y0);
    CHECK(tile.rotation == full->rotation &&
          tile.user_unit == full->user_unit && tile.scale == full->scale &&
          tile.mirror_x == full->mirror_x && tile.mirror_y == full->mirror_y);
    for (i = 0u; i < point_count; ++i) {
        double ux = points[i][0];
        double uy = points[i][1];
        double fx;
        double fy;
        double tx;
        double ty;
        double dx;
        double dy;
        double ddx;
        double ddy;
        CHECK(qw_pdf_display_mapping_user_to_device(full, ux, uy, &fx, &fy) ==
              QW_STATUS_OK);
        CHECK(qw_pdf_display_mapping_user_to_device(&tile, ux, uy, &tx, &ty) ==
              QW_STATUS_OK);
        update_max(&stats->max_tile_delta,
                   fmax(fabs((fx - x0) - tx), fabs((fy - y0) - ty)));
        CHECK(NEAR(tx, fx - x0));
        CHECK(NEAR(ty, fy - y0));
        /* Display coordinates do not change for a tile. */
        CHECK(qw_pdf_display_mapping_user_to_display(full, ux, uy, &dx, &dy) ==
              QW_STATUS_OK);
        CHECK(qw_pdf_display_mapping_user_to_display(&tile, ux, uy, &ddx,
                                                     &ddy) == QW_STATUS_OK);
        CHECK(NEAR(dx, ddx) && NEAR(dy, ddy));
        /* Inverse tile roundtrip. */
        {
            double bx;
            double by;
            CHECK(qw_pdf_display_mapping_device_to_user(&tile, tx, ty, &bx,
                                                        &by) == QW_STATUS_OK);
            CHECK(NEAR(bx, ux) && NEAR(by, uy));
        }
    }
    (void)page;
    (void)vp;
    return 1;
}

static void check_mapping_case(const QwPdfLayoutRect *media,
                               const QwPdfLayoutRect *crop, int rotation,
                               double user_unit, const QwPdfLayoutRect *vp,
                               double scale, int mirror_x, int mirror_y,
                               GeoStats *stats) {
    QwPdfLayoutPageInfo page =
        make_page(media, crop, rotation, user_unit);
    QwPdfDisplayMapping map;
    QwError error;
    double page_w;
    double page_h;
    double vx0;
    double vy0;
    double vx1;
    double vy1;
    double exp_w;
    double exp_h;
    double cx;
    double cy;
    double half_w;
    double half_h;
    double angle = 37.0 * M_PI / 180.0;
    double adv_x = 30.0 * cos(angle);
    double adv_y = 30.0 * sin(angle);
    double up_x = -12.0 * sin(angle);
    double up_y = 12.0 * cos(angle);
    double points[16][2];
    size_t point_count = 0u;
    size_t i;
    int x0;
    int y0;
    int y1;

    qw_error_clear(&error);
    CHECK(qw_pdf_display_mapping_init(&page, vp, scale, mirror_x, mirror_y,
                                      &map, &error) == QW_STATUS_OK);
    g_mappings++;
    oracle_page_size(&page, &page_w, &page_h);
    expected_viewport(&page, vp, &vx0, &vy0, &vx1, &vy1);
    exp_w = ceil((vx1 - vx0) * scale);
    exp_h = ceil((vy1 - vy0) * scale);
    CHECK(map.struct_size == sizeof(map));
    CHECK(NEAR(map.page_width, page_w) && NEAR(map.page_height, page_h));
    CHECK(NEAR(map.viewport.x0, vx0) && NEAR(map.viewport.y0, vy0));
    CHECK(NEAR(map.viewport.x1, vx1) && NEAR(map.viewport.y1, vy1));
    CHECK(map.width == (int)exp_w && map.height == (int)exp_h);
    CHECK(map.scale == scale && map.user_unit == user_unit);
    CHECK(map.mirror_x == mirror_x && map.mirror_y == mirror_y);
    CHECK(map.rotation == rotation);

    cx = (crop->x0 + crop->x1) * 0.5;
    cy = (crop->y0 + crop->y1) * 0.5;
    half_w = (crop->x1 - crop->x0) * 0.5;
    half_h = (crop->y1 - crop->y0) * 0.5;

    /* 1. Crop corners (+ duplicates for degenerate sizes) and centre. */
    points[point_count][0] = crop->x0;
    points[point_count++][1] = crop->y0;
    points[point_count][0] = crop->x1;
    points[point_count++][1] = crop->y0;
    points[point_count][0] = crop->x1;
    points[point_count++][1] = crop->y1;
    points[point_count][0] = crop->x0;
    points[point_count++][1] = crop->y1;
    points[point_count][0] = cx;
    points[point_count++][1] = cy;
    /* A hit point inside the page (fraction of the crop). */
    points[point_count][0] = crop->x0 + half_w * 1.37;
    points[point_count++][1] = crop->y0 + half_h * 0.63;
    /* Points outside the crop (mapping still roundtrips; not in page). */
    points[point_count][0] = crop->x0 - 7.25;
    points[point_count++][1] = cy;
    points[point_count][0] = crop->x1 + 9.5;
    points[point_count++][1] = crop->y1 + 3.25;
    /* 2. Arbitrary rotated quad (37 deg) around the page centre. */
    points[point_count][0] = cx;
    points[point_count++][1] = cy;
    points[point_count][0] = cx + adv_x;
    points[point_count++][1] = cy + adv_y;
    points[point_count][0] = cx + adv_x + up_x;
    points[point_count++][1] = cy + adv_y + up_y;
    points[point_count][0] = cx + up_x;
    points[point_count++][1] = cy + up_y;
    /* 3. Mirrored/sheared parallelogram (negative determinant). */
    points[point_count][0] = cx - 10.0;
    points[point_count++][1] = cy - 5.0;
    points[point_count][0] = cx + 15.0;
    points[point_count++][1] = cy + 2.0;
    points[point_count][0] = cx + 6.0;
    points[point_count++][1] = cy + 16.0;
    points[point_count][0] = cx - 19.0;
    points[point_count++][1] = cy + 9.0;

    for (i = 0u; i < point_count; ++i) {
        check_point(&map, &page, vp, points[i][0], points[i][1], stats);
    }
    CHECK(qw_pdf_display_mapping_user_in_page(&map, cx, cy) == 1);
    CHECK(qw_pdf_display_mapping_user_in_page(&map, crop->x0, crop->y0) == 1);
    CHECK(qw_pdf_display_mapping_user_in_page(&map, crop->x0 - 0.01, cy) == 0);
    CHECK(qw_pdf_display_mapping_user_in_page(&map, crop->x1 + 0.01, cy) == 0);

    /* 4. Tiles: full, three row bands, quadrants and edge strips. */
    CHECK(check_tile(&map, &page, vp, 0, 0, map.width, map.height, points,
                     point_count, stats) == 1);
    y0 = 0;
    for (i = 1u; i <= 3u; ++i) {
        y1 = (int)((map.height * (int)i) / 3);
        if (y1 > y0) {
            CHECK(check_tile(&map, &page, vp, 0, y0, map.width, y1, points,
                             point_count, stats) == 1);
            y0 = y1;
        }
    }
    if (map.width >= 2 && map.height >= 2) {
        x0 = map.width / 2;
        y0 = map.height / 2;
        CHECK(check_tile(&map, &page, vp, 0, 0, x0, y0, points, point_count,
                         stats) == 1);
        CHECK(check_tile(&map, &page, vp, x0, 0, map.width, y0, points,
                         point_count, stats) == 1);
        CHECK(check_tile(&map, &page, vp, 0, y0, x0, map.height, points,
                         point_count, stats) == 1);
        CHECK(check_tile(&map, &page, vp, x0, y0, map.width, map.height,
                         points, point_count, stats) == 1);
        CHECK(check_tile(&map, &page, vp, 0, 0, map.width, 1, points,
                         point_count, stats) == 1);
        CHECK(check_tile(&map, &page, vp, 0, map.height - 1, map.width,
                         map.height, points, point_count, stats) == 1);
        CHECK(check_tile(&map, &page, vp, 0, 0, 1, map.height, points,
                         point_count, stats) == 1);
        CHECK(check_tile(&map, &page, vp, map.width - 1, 0, map.width,
                         map.height, points, point_count, stats) == 1);
    }
    /* Invalid tiles are refused. */
    {
        QwPdfDisplayMapping bad;
        CHECK(qw_pdf_display_mapping_tile(&map, 0, 0, map.width + 1,
                                          map.height, &bad) ==
              QW_STATUS_ERR_INVALID_ARGUMENT);
        CHECK(qw_pdf_display_mapping_tile(&map, 0, 0, 0, map.height, &bad) ==
              QW_STATUS_ERR_INVALID_ARGUMENT);
        CHECK(qw_pdf_display_mapping_tile(&map, -1, 0, map.width, map.height,
                                          &bad) ==
              QW_STATUS_ERR_INVALID_ARGUMENT);
        CHECK(qw_pdf_display_mapping_tile(NULL, 0, 0, 1, 1, &bad) ==
              QW_STATUS_ERR_INVALID_ARGUMENT);
    }
}

static void test_reference_values(void) {
    QwPdfLayoutRect media;
    QwPdfLayoutRect crop;
    QwPdfDisplayMapping map;
    QwPdfLayoutPageInfo page;
    QwError error;
    double dx;
    double dy;
    double ux;
    double uy;

    /* T01 S18: page 120x80, /Rotate 90, 'A' at (10,20), 'B' at (18.004,20). */
    media.x0 = 0.0; media.y0 = 0.0; media.x1 = 120.0; media.y1 = 80.0;
    crop = media;
    page = make_page(&media, &crop, 90, 1.0);
    CHECK(qw_pdf_display_mapping_init(&page, NULL, 1.0, 0, 0, &map,
                                      &error) == QW_STATUS_OK);
    CHECK(map.page_width == 80.0 && map.page_height == 120.0);
    CHECK(qw_pdf_display_mapping_user_to_display(&map, 10.0, 20.0, &dx, &dy) ==
          QW_STATUS_OK);
    CHECK(NEAR(dx, 20.0) && NEAR(dy, 10.0));
    CHECK(qw_pdf_display_mapping_user_to_display(&map, 18.004, 20.0, &dx,
                                                 &dy) == QW_STATUS_OK);
    CHECK(NEAR(dx, 20.0) && NEAR(dy, 18.004));

    /* T01 S19: page 200x100, content rotated 90 deg CCW, no page rotation. */
    media.x0 = 0.0; media.y0 = 0.0; media.x1 = 200.0; media.y1 = 100.0;
    crop = media;
    page = make_page(&media, &crop, 0, 1.0);
    CHECK(qw_pdf_display_mapping_init(&page, NULL, 1.0, 0, 0, &map,
                                      &error) == QW_STATUS_OK);
    CHECK(qw_pdf_display_mapping_user_to_display(&map, 100.0, 50.0, &dx, &dy) ==
          QW_STATUS_OK);
    CHECK(NEAR(dx, 100.0) && NEAR(dy, 50.0));
    CHECK(qw_pdf_display_mapping_user_to_display(&map, 100.0, 58.004, &dx,
                                                 &dy) == QW_STATUS_OK);
    CHECK(NEAR(dx, 100.0) && NEAR(dy, 41.996));

    /* T01 S20: CropBox [20,20,120,80], 'I' at (30,40), 'O' outside at (150,40). */
    media.x0 = 0.0; media.y0 = 0.0; media.x1 = 200.0; media.y1 = 100.0;
    crop.x0 = 20.0; crop.y0 = 20.0; crop.x1 = 120.0; crop.y1 = 80.0;
    page = make_page(&media, &crop, 0, 1.0);
    CHECK(qw_pdf_display_mapping_init(&page, NULL, 1.0, 0, 0, &map,
                                      &error) == QW_STATUS_OK);
    CHECK(map.page_width == 100.0 && map.page_height == 60.0);
    CHECK(qw_pdf_display_mapping_user_to_display(&map, 30.0, 40.0, &dx, &dy) ==
          QW_STATUS_OK);
    CHECK(NEAR(dx, 10.0) && NEAR(dy, 40.0));
    CHECK(qw_pdf_display_mapping_user_to_display(&map, 150.0, 40.0, &dx,
                                                 &dy) == QW_STATUS_OK);
    CHECK(NEAR(dx, 130.0) && NEAR(dy, 40.0));
    CHECK(qw_pdf_display_mapping_user_in_page(&map, 150.0, 40.0) == 0);
    CHECK(qw_pdf_display_mapping_user_to_device(&map, 150.0, 40.0, &dx, &dy) ==
          QW_STATUS_OK);
    CHECK(NEAR(dx, 130.0) && NEAR(dy, 40.0));
    CHECK(qw_pdf_display_mapping_device_in_bounds(&map, dx, dy) == 0);

    /* T01 S21: page 100x60, clip only; 'A' at (10,20), 'B' at (18.004,20). */
    media.x0 = 0.0; media.y0 = 0.0; media.x1 = 100.0; media.y1 = 60.0;
    crop = media;
    page = make_page(&media, &crop, 0, 1.0);
    CHECK(qw_pdf_display_mapping_init(&page, NULL, 1.0, 0, 0, &map,
                                      &error) == QW_STATUS_OK);
    CHECK(qw_pdf_display_mapping_user_to_display(&map, 10.0, 20.0, &dx, &dy) ==
          QW_STATUS_OK);
    CHECK(NEAR(dx, 10.0) && NEAR(dy, 40.0));
    CHECK(qw_pdf_display_mapping_user_to_display(&map, 18.004, 20.0, &dx,
                                                 &dy) == QW_STATUS_OK);
    CHECK(NEAR(dx, 18.004) && NEAR(dy, 40.0));

    /* 180 and 270 with crop [20,30,220,180]. */
    media.x0 = 0.0; media.y0 = 0.0; media.x1 = 300.0; media.y1 = 250.0;
    crop.x0 = 20.0; crop.y0 = 30.0; crop.x1 = 220.0; crop.y1 = 180.0;
    page = make_page(&media, &crop, 180, 1.0);
    CHECK(qw_pdf_display_mapping_init(&page, NULL, 1.0, 0, 0, &map,
                                      &error) == QW_STATUS_OK);
    CHECK(map.page_width == 200.0 && map.page_height == 150.0);
    CHECK(qw_pdf_display_mapping_user_to_display(&map, 30.0, 40.0, &dx, &dy) ==
          QW_STATUS_OK);
    CHECK(NEAR(dx, 190.0) && NEAR(dy, 10.0));
    page = make_page(&media, &crop, 270, 1.0);
    CHECK(qw_pdf_display_mapping_init(&page, NULL, 1.0, 0, 0, &map,
                                      &error) == QW_STATUS_OK);
    CHECK(map.page_width == 150.0 && map.page_height == 200.0);
    CHECK(qw_pdf_display_mapping_user_to_display(&map, 30.0, 40.0, &dx, &dy) ==
          QW_STATUS_OK);
    CHECK(NEAR(dx, 140.0) && NEAR(dy, 190.0));
    CHECK(qw_pdf_display_mapping_display_to_user(&map, dx, dy, &ux, &uy) ==
          QW_STATUS_OK);
    CHECK(NEAR(ux, 30.0) && NEAR(uy, 40.0));

    /* Mirrored display: full page, x mirror only. */
    page = make_page(&media, &crop, 0, 1.0);
    CHECK(qw_pdf_display_mapping_init(&page, NULL, 1.0, 1, 0, &map,
                                      &error) == QW_STATUS_OK);
    CHECK(qw_pdf_display_mapping_user_to_display(&map, 30.0, 40.0, &dx, &dy) ==
          QW_STATUS_OK);
    CHECK(NEAR(dx, 10.0) && NEAR(dy, 140.0));
    CHECK(qw_pdf_display_mapping_user_to_device(&map, 30.0, 40.0, &dx, &dy) ==
          QW_STATUS_OK);
    CHECK(NEAR(dx, 190.0) && NEAR(dy, 140.0));
    CHECK(qw_pdf_display_mapping_device_to_user(&map, dx, dy, &ux, &uy) ==
          QW_STATUS_OK);
    CHECK(NEAR(ux, 30.0) && NEAR(uy, 40.0));
}

static void test_invalid_arguments(void) {
    QwPdfLayoutRect media;
    QwPdfLayoutRect crop;
    QwPdfLayoutRect vp;
    QwPdfLayoutPageInfo page;
    QwPdfDisplayMapping map;
    QwError error;
    double out;

    media.x0 = 0.0; media.y0 = 0.0; media.x1 = 100.0; media.y1 = 100.0;
    crop = media;
    page = make_page(&media, &crop, 0, 1.0);
    CHECK(qw_pdf_display_mapping_init(NULL, NULL, 1.0, 0, 0, &map, &error) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(error.code != NULL &&
          strcmp(error.code, QW_PDF_GEOMETRY_ERROR_INVALID_ARGUMENT) == 0);
    CHECK(qw_pdf_display_mapping_init(&page, NULL, 1.0, 0, 0, NULL, &error) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(qw_pdf_display_mapping_init(&page, NULL, 0.0, 0, 0, &map, &error) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(qw_pdf_display_mapping_init(&page, NULL, -1.0, 0, 0, &map, &error) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(qw_pdf_display_mapping_init(&page, NULL, (double)NAN, 0, 0, &map,
                                      &error) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(qw_pdf_display_mapping_init(&page, NULL, 1.0, 2, 0, &map, &error) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    {
        QwPdfLayoutPageInfo bad = page;
        bad.rotation = 45;
        CHECK(qw_pdf_display_mapping_init(&bad, NULL, 1.0, 0, 0, &map,
                                          &error) ==
              QW_STATUS_ERR_INVALID_ARGUMENT);
        bad.rotation = -90;
        CHECK(qw_pdf_display_mapping_init(&bad, NULL, 1.0, 0, 0, &map,
                                          &error) == QW_STATUS_OK);
        CHECK(map.rotation == 270);
    }
    {
        QwPdfLayoutPageInfo bad = page;
        bad.crop_box.x1 = bad.crop_box.x0;
        CHECK(qw_pdf_display_mapping_init(&bad, NULL, 1.0, 0, 0, &map,
                                          &error) ==
              QW_STATUS_ERR_INVALID_ARGUMENT);
        bad = page;
        bad.user_unit = 0.0;
        CHECK(qw_pdf_display_mapping_init(&bad, NULL, 1.0, 0, 0, &map,
                                          &error) ==
              QW_STATUS_ERR_INVALID_ARGUMENT);
        bad = page;
        bad.user_unit = (double)INFINITY;
        CHECK(qw_pdf_display_mapping_init(&bad, NULL, 1.0, 0, 0, &map,
                                          &error) ==
              QW_STATUS_ERR_INVALID_ARGUMENT);
    }
    vp.x0 = 60.0; vp.y0 = 0.0; vp.x1 = 40.0; vp.y1 = 10.0;
    CHECK(qw_pdf_display_mapping_init(&page, &vp, 1.0, 0, 0, &map, &error) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    vp.x0 = 120.0; vp.y0 = 0.0; vp.x1 = 150.0; vp.y1 = 10.0;
    CHECK(qw_pdf_display_mapping_init(&page, &vp, 1.0, 0, 0, &map, &error) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    /* Viewport crossing the page edge is clipped, not rejected. */
    vp.x0 = -20.0; vp.y0 = -5.0; vp.x1 = 40.0; vp.y1 = 30.0;
    CHECK(qw_pdf_display_mapping_init(&page, &vp, 2.0, 0, 0, &map, &error) ==
          QW_STATUS_OK);
    CHECK(map.viewport.x0 == 0.0 && map.viewport.y0 == 0.0 &&
          map.viewport.x1 == 40.0 && map.viewport.y1 == 30.0);
    CHECK(map.width == 80 && map.height == 60);

    /* Point functions reject invalid handles/arguments. */
    CHECK(qw_pdf_display_mapping_user_to_display(NULL, 0.0, 0.0, &out, &out) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(qw_pdf_display_mapping_user_to_display(&map, (double)NAN, 0.0, &out,
                                                 &out) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(qw_pdf_display_mapping_device_to_user(&map, 0.0, 0.0, &out, &out) ==
          QW_STATUS_OK);
    CHECK(qw_pdf_display_mapping_device_center_to_user(&map, -1, 0, &out,
                                                       &out) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(qw_pdf_display_mapping_device_center_to_user(&map, map.width, 0,
                                                       &out, &out) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(qw_pdf_display_mapping_user_in_page(NULL, 1.0, 1.0) == 0);
    CHECK(qw_pdf_display_mapping_device_in_bounds(NULL, 1.0, 1.0) == 0);
}

int main(void) {
    static const double kMedia[][4] = {
        {0.0, 0.0, 200.0, 100.0},
        {0.0, 0.0, 300.0, 400.0},
        {-5.0, -10.0, 210.5, 120.25},
    };
    static const double kCrop[][4] = {
        {0.0, 0.0, 200.0, 100.0},
        {20.0, 30.0, 220.0, 180.0},
        {-10.5, -20.25, 150.75, 80.5},
    };
    static const int kRot[4] = {0, 90, 180, 270};
    static const double kUnit[3] = {0.5, 1.0, 2.0};
    static const double kScale[4] = {0.5, 1.0, 1.37, 2.0};
    static const int kMirror[4][2] = {{0, 0}, {1, 0}, {0, 1}, {1, 1}};
    GeoStats stats;
    size_t mi;
    size_t ci;
    size_t ri;
    size_t ui;
    size_t si;
    size_t mi2;
    size_t vi;

    memset(&stats, 0, sizeof(stats));
    test_reference_values();
    test_invalid_arguments();

    for (mi = 0u; mi < sizeof(kMedia) / sizeof(kMedia[0]); ++mi) {
        QwPdfLayoutRect media;
        media.x0 = kMedia[mi][0];
        media.y0 = kMedia[mi][1];
        media.x1 = kMedia[mi][2];
        media.y1 = kMedia[mi][3];
        for (ci = 0u; ci < sizeof(kCrop) / sizeof(kCrop[0]); ++ci) {
            QwPdfLayoutRect crop;
            QwPdfLayoutRect vps[3];
            int vp_count = 1;
            double page_w;
            double page_h;
            QwPdfLayoutPageInfo page;
            crop.x0 = kCrop[ci][0];
            crop.y0 = kCrop[ci][1];
            crop.x1 = kCrop[ci][2];
            crop.y1 = kCrop[ci][3];
            page = make_page(&media, &crop, 0, 1.0);
            oracle_page_size(&page, &page_w, &page_h);
            /* Viewport set for this crop (fractional inside + outside). */
            vps[0].x0 = page_w * 0.13 + 0.25;
            vps[0].y0 = page_h * 0.17 + 0.5;
            vps[0].x1 = page_w * 0.83 + 0.125;
            vps[0].y1 = page_h * 0.79 + 0.375;
            vps[1].x0 = -page_w * 0.25;
            vps[1].y0 = -page_h * 0.1;
            vps[1].x1 = page_w * 1.2;
            vps[1].y1 = page_h * 1.1;
            vp_count = 2;
            for (ri = 0u; ri < 4u; ++ri) {
                for (ui = 0u; ui < 3u; ++ui) {
                    for (si = 0u; si < 4u; ++si) {
                        for (mi2 = 0u; mi2 < 4u; ++mi2) {
                            check_mapping_case(&media, &crop, kRot[ri],
                                               kUnit[ui], NULL, kScale[si],
                                               kMirror[mi2][0],
                                               kMirror[mi2][1], &stats);
                            for (vi = 0u; vi < (size_t)vp_count; ++vi) {
                                check_mapping_case(&media, &crop, kRot[ri],
                                                   kUnit[ui], &vps[vi],
                                                   kScale[si], kMirror[mi2][0],
                                                   kMirror[mi2][1], &stats);
                            }
                        }
                    }
                }
            }
        }
    }

    CHECK(stats.max_user_roundtrip <= GEOM_TOL);
    CHECK(stats.max_display_roundtrip <= GEOM_TOL);
    CHECK(stats.max_device_roundtrip <= 1e-6);
    CHECK(stats.max_pixel_center <= PIXEL_TOL + 1e-9);
    CHECK(stats.max_quantize_px <= PIXEL_TOL + 1e-9);
    CHECK(stats.max_tile_delta <= 1e-6);
    CHECK(stats.max_matrix_delta <= 1e-9);
    if (g_failures != 0) {
        fprintf(stderr, "pdf_geometry_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("pdf_geometry_test: ok mappings=%ld checks=%ld "
           "max_user_roundtrip=%.3e max_device_roundtrip=%.3e "
           "max_pixel_center=%.3e max_quantize=%.3e max_tile_delta=%.3e "
           "max_matrix_delta=%.3e\n",
           g_mappings, g_checks, stats.max_user_roundtrip,
           stats.max_device_roundtrip, stats.max_pixel_center,
           stats.max_quantize_px, stats.max_tile_delta,
           stats.max_matrix_delta);
    return 0;
}
