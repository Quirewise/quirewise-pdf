#ifndef QUIREWISE_PDF_GEOMETRY_H
#define QUIREWISE_PDF_GEOMETRY_H

/*
 * T09 page/display/device coordinate transforms (private PDF module).
 *
 * Three coordinate spaces are bridged here:
 *
 *   user     PDF page user space: points, y up, BEFORE /Rotate, /CropBox and
 *            /UserUnit.  This is the space of K1 layout geometry.
 *   display  the rotated CropBox as a viewer shows it: origin at the top-left
 *            of the rotated CropBox, x right, y down, units = points after
 *            /UserUnit (one user unit * /UserUnit).  For a page with /Rotate r
 *            clockwise and crop box [cx0, cy0, cx1, cy1], write
 *              u = (x - cx0) * U,  v = (cy1 - y) * U,  W0 = (cx1-cx0)*U,
 *              H0 = (cy1-cy0)*U
 *            then:
 *              r=0    display = (u, v)
 *              r=90   display = (H0 - v, u)
 *              r=180  display = (W0 - u, H0 - v)
 *              r=270  display = (v, W0 - u)
 *            and the display page size is (W0,H0) for 0/180 and (H0,W0) for
 *            90/270.  This matches T01's reference "to_display" and the SDK
 *            render/raster page-rotation matrices.
 *   device   top-left-origin pixel grid: a display viewport [vx0, vy0, vx1,
 *            vy1] (display points, clipped to the display page) is mapped by
 *              local = display - (vx0, vy0)
 *              if mirror_x: local.x = (vx1 - vx0) - local.x
 *              if mirror_y: local.y = (vy1 - vy0) - local.y
 *              device = local * scale
 *            where `scale` is device pixels per display point (fractional
 *            allowed).  The device extent is ceil((vx1-vx0)*scale) by
 *            ceil((vy1-vy0)*scale), the same rounding qw_raster_plan_extent()
 *            uses for a full page or user-space viewport (because
 *            qw_raster_plan_extent() multiplies user units by /UserUnit and
 *            `scale` exactly once).  Pixel (px, py) covers
 *            [px, px+1) x [py, py+1); its centre is (px+0.5, py+0.5).
 *
 * Arbitrary content rotation/shear/mirror is carried by K1 glyph matrices and
 * quads in user space; this module maps any user point/quad (including its
 * four corners and hit points) forward and back exactly.  `mirror_x` /
 * `mirror_y` additionally cover a mirrored display of the page.
 *
 * Tile/band consistency: qw_pdf_display_mapping_tile() builds the mapping of
 * an integer-aligned device rectangle [x0,x1) x [y0,y1) such that
 *   device_tile(user) == device_full(user) - (x0, y0)
 * for every point, including fractional scales, fractional viewport origins,
 * mirrored displays and 0/90/180/270 rotations.  Integer row bands are the
 * special case x0=0, x1=width.  This is the "band equals full page" invariant
 * used by the renderer; it is purely geometric and does not rasterize.
 *
 * Scope: this module does not rasterize, clip paths, or implement the viewer's
 * interaction policy (T11/T12 own drawing, hit-test rules and the shared SDK
 * entry points).  T12/T11 can reuse these formulas or lift the module once a
 * shared public header is agreed.
 */

#include <stddef.h>
#include <stdint.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf_layout.h"

#ifdef __cplusplus
extern "C" {
#endif

#define QW_PDF_GEOMETRY_ERROR_INVALID_ARGUMENT "pdf/geometry/invalid_argument"
#define QW_PDF_GEOMETRY_ERROR_LIMIT "pdf/geometry/limit"

typedef struct QwPdfDisplayMapping {
    size_t struct_size;        /* sizeof(QwPdfDisplayMapping) */
    QwPdfLayoutRect crop_box;  /* raw user-space CropBox; x1 > x0, y1 > y0 */
    int32_t rotation;          /* 0, 90, 180 or 270 (clockwise) */
    double user_unit;          /* /UserUnit, > 0 */
    double page_width;         /* display page width in display points */
    double page_height;        /* display page height in display points */
    QwPdfLayoutRect viewport;  /* display-space viewport, clipped to the page */
    double scale;              /* device pixels per display point, > 0 */
    int mirror_x;              /* 0/1: mirror the viewport left <-> right */
    int mirror_y;              /* 0/1: mirror the viewport top <-> bottom */
    int width;                 /* device extent: ceil(viewport_w * scale) */
    int height;                /* device extent: ceil(viewport_h * scale) */
} QwPdfDisplayMapping;

/* Builds a mapping from a K1 page info struct.  `viewport` is in display
 * points (top-left origin, y down) and is clipped to the display page; NULL
 * (or a zero-size rect) selects the full page.  `scale` must be finite and
 * > 0.  On failure returns a non-OK status and fills `error` when non-NULL. */
int qw_pdf_display_mapping_init(const QwPdfLayoutPageInfo *page_info,
                                const QwPdfLayoutRect *viewport, double scale,
                                int mirror_x, int mirror_y,
                                QwPdfDisplayMapping *out, QwError *error);

/* Forward/inverse point transforms.  On invalid arguments they return
 * QW_STATUS_ERR_INVALID_ARGUMENT and leave outputs unchanged (when non-NULL). */
int qw_pdf_display_mapping_user_to_display(const QwPdfDisplayMapping *m,
                                           double ux, double uy, double *dx,
                                           double *dy);
int qw_pdf_display_mapping_display_to_user(const QwPdfDisplayMapping *m,
                                           double dx, double dy, double *ux,
                                           double *uy);
int qw_pdf_display_mapping_user_to_device(const QwPdfDisplayMapping *m,
                                          double ux, double uy, double *px,
                                          double *py);
int qw_pdf_display_mapping_device_to_user(const QwPdfDisplayMapping *m,
                                          double px, double py, double *ux,
                                          double *uy);

/* Device pixel centre (px + 0.5, py + 0.5) -> user space.  This is the
 * "back-projection" used when a hit point is resolved to a pixel. */
int qw_pdf_display_mapping_device_center_to_user(const QwPdfDisplayMapping *m,
                                                 int px, int py, double *ux,
                                                 double *uy);

/* Affine 6-value matrices for whole-space transforms (PDF convention,
 * page = (a*x + c*y + e, b*x + d*y + f)).  They are valid even for a mapping
 * whose viewport is a sub-rectangle. */
QwPdfLayoutMatrix qw_pdf_display_mapping_user_to_display_matrix(
    const QwPdfDisplayMapping *m);
QwPdfLayoutMatrix qw_pdf_display_mapping_display_to_user_matrix(
    const QwPdfDisplayMapping *m);
QwPdfLayoutMatrix qw_pdf_display_mapping_user_to_device_matrix(
    const QwPdfDisplayMapping *m);
QwPdfLayoutMatrix qw_pdf_display_mapping_device_to_user_matrix(
    const QwPdfDisplayMapping *m);

/* Builds the mapping of an integer-aligned device tile [x0,x1) x [y0,y1),
 * 0 <= x0 < x1 <= m->width, 0 <= y0 < y1 <= m->height.  The tile mapping
 * maps user points to tile-local device coordinates:
 *   device_tile(user) = device_full(user) - (x0, y0).
 * Integer row bands are x0=0, x1=m->width. */
int qw_pdf_display_mapping_tile(const QwPdfDisplayMapping *m, int x0, int y0,
                                int x1, int y1, QwPdfDisplayMapping *out);

/* True when the user point lies inside the raw CropBox (inclusive). */
int qw_pdf_display_mapping_user_in_page(const QwPdfDisplayMapping *m,
                                        double ux, double uy);
/* True when the continuous device point lies in [0,width] x [0,height]. */
int qw_pdf_display_mapping_device_in_bounds(const QwPdfDisplayMapping *m,
                                            double px, double py);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_PDF_GEOMETRY_H */
