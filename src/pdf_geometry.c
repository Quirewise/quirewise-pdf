/*
 * T09 page/display/device coordinate transforms.  See pdf_geometry.h for the
 * space definitions, formulas and the tile/band invariant.
 */

#include "pdf_geometry.h"

#include <string.h>

#ifdef QUIREWISE_PDF_USE_GEOMETRY

#include "quirewise/geometry/geometry.h"

static int geo_adapter_fail(QwError *error) {
    if (error != NULL) {
        qw_error_set(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                     QW_PDF_GEOMETRY_ERROR_INVALID_ARGUMENT,
                     "invalid display mapping arguments");
    }
    return (int)QW_STATUS_ERR_INVALID_ARGUMENT;
}

static int geo_adapter_status(QwgStatus status) {
    return status == QWG_OK ? QW_STATUS_OK : (int)QW_STATUS_ERR_INVALID_ARGUMENT;
}

static QwgRect geo_adapter_rect(QwPdfLayoutRect rect) {
    QwgRect out;
    out.x0 = rect.x0;
    out.y0 = rect.y0;
    out.x1 = rect.x1;
    out.y1 = rect.y1;
    return out;
}

static QwPdfLayoutRect geo_adapter_pdf_rect(QwgRect rect) {
    QwPdfLayoutRect out;
    out.x0 = rect.x0;
    out.y0 = rect.y0;
    out.x1 = rect.x1;
    out.y1 = rect.y1;
    return out;
}

static QwgDisplayMapping geo_adapter_to_wg(const QwPdfDisplayMapping *m) {
    QwgDisplayMapping out;
    out.crop_box = geo_adapter_rect(m->crop_box);
    out.rotation = m->rotation;
    out.user_unit = m->user_unit;
    out.page_width = m->page_width;
    out.page_height = m->page_height;
    out.viewport = geo_adapter_rect(m->viewport);
    out.scale = m->scale;
    out.mirror_x = m->mirror_x;
    out.mirror_y = m->mirror_y;
    out.width = m->width;
    out.height = m->height;
    return out;
}

static void geo_adapter_to_pdf(const QwgDisplayMapping *in,
                               QwPdfDisplayMapping *out) {
    memset(out, 0, sizeof(*out));
    out->struct_size = sizeof(*out);
    out->crop_box = geo_adapter_pdf_rect(in->crop_box);
    out->rotation = in->rotation;
    out->user_unit = in->user_unit;
    out->page_width = in->page_width;
    out->page_height = in->page_height;
    out->viewport = geo_adapter_pdf_rect(in->viewport);
    out->scale = in->scale;
    out->mirror_x = in->mirror_x;
    out->mirror_y = in->mirror_y;
    out->width = in->width;
    out->height = in->height;
}

static QwgPageInfo geo_adapter_page(const QwPdfLayoutPageInfo *page) {
    QwgPageInfo info;
    info.crop_box = geo_adapter_rect(page->crop_box);
    info.rotation = page->rotation;
    info.user_unit = page->user_unit;
    return info;
}

static QwPdfLayoutMatrix geo_adapter_matrix(QwgMatrix matrix) {
    QwPdfLayoutMatrix out;
    out.a = matrix.a;
    out.b = matrix.b;
    out.c = matrix.c;
    out.d = matrix.d;
    out.e = matrix.e;
    out.f = matrix.f;
    return out;
}

int qw_pdf_display_mapping_init(const QwPdfLayoutPageInfo *page_info,
                                const QwPdfLayoutRect *viewport, double scale,
                                int mirror_x, int mirror_y,
                                QwPdfDisplayMapping *out, QwError *error) {
    QwgPageInfo info;
    QwgRect wg_viewport;
    QwgRect *viewport_ptr = NULL;
    QwgDisplayMapping mapping;
    QwgStatus status;
    if (out == NULL || page_info == NULL) {
        return geo_adapter_fail(error);
    }
    info = geo_adapter_page(page_info);
    if (viewport != NULL) {
        wg_viewport = geo_adapter_rect(*viewport);
        viewport_ptr = &wg_viewport;
    }
    status = qwg_display_mapping_init(&info, viewport_ptr, scale, mirror_x,
                                      mirror_y, &mapping);
    if (status != QWG_OK) {
        return geo_adapter_fail(error);
    }
    geo_adapter_to_pdf(&mapping, out);
    return QW_STATUS_OK;
}

int qw_pdf_display_mapping_user_to_display(const QwPdfDisplayMapping *m,
                                           double ux, double uy, double *dx,
                                           double *dy) {
    QwgDisplayMapping wg;
    if (m == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    wg = geo_adapter_to_wg(m);
    return geo_adapter_status(
        qwg_display_mapping_user_to_display(&wg, ux, uy, dx, dy));
}

int qw_pdf_display_mapping_display_to_user(const QwPdfDisplayMapping *m,
                                           double dx, double dy, double *ux,
                                           double *uy) {
    QwgDisplayMapping wg;
    if (m == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    wg = geo_adapter_to_wg(m);
    return geo_adapter_status(
        qwg_display_mapping_display_to_user(&wg, dx, dy, ux, uy));
}

int qw_pdf_display_mapping_user_to_device(const QwPdfDisplayMapping *m,
                                          double ux, double uy, double *px,
                                          double *py) {
    QwgDisplayMapping wg;
    if (m == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    wg = geo_adapter_to_wg(m);
    return geo_adapter_status(
        qwg_display_mapping_user_to_device(&wg, ux, uy, px, py));
}

int qw_pdf_display_mapping_device_to_user(const QwPdfDisplayMapping *m,
                                          double px, double py, double *ux,
                                          double *uy) {
    QwgDisplayMapping wg;
    if (m == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    wg = geo_adapter_to_wg(m);
    return geo_adapter_status(
        qwg_display_mapping_device_to_user(&wg, px, py, ux, uy));
}

int qw_pdf_display_mapping_device_center_to_user(const QwPdfDisplayMapping *m,
                                                 int px, int py, double *ux,
                                                 double *uy) {
    QwgDisplayMapping wg;
    if (m == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    wg = geo_adapter_to_wg(m);
    return geo_adapter_status(
        qwg_display_mapping_device_center_to_user(&wg, px, py, ux, uy));
}

QwPdfLayoutMatrix qw_pdf_display_mapping_user_to_display_matrix(
    const QwPdfDisplayMapping *m) {
    QwgDisplayMapping wg;
    if (m == NULL) {
        return geo_adapter_matrix(qwg_display_mapping_user_to_display_matrix(NULL));
    }
    wg = geo_adapter_to_wg(m);
    return geo_adapter_matrix(qwg_display_mapping_user_to_display_matrix(&wg));
}

QwPdfLayoutMatrix qw_pdf_display_mapping_display_to_user_matrix(
    const QwPdfDisplayMapping *m) {
    QwgDisplayMapping wg;
    if (m == NULL) {
        return geo_adapter_matrix(qwg_display_mapping_display_to_user_matrix(NULL));
    }
    wg = geo_adapter_to_wg(m);
    return geo_adapter_matrix(qwg_display_mapping_display_to_user_matrix(&wg));
}

QwPdfLayoutMatrix qw_pdf_display_mapping_user_to_device_matrix(
    const QwPdfDisplayMapping *m) {
    QwgDisplayMapping wg;
    if (m == NULL) {
        return geo_adapter_matrix(qwg_display_mapping_user_to_device_matrix(NULL));
    }
    wg = geo_adapter_to_wg(m);
    return geo_adapter_matrix(qwg_display_mapping_user_to_device_matrix(&wg));
}

QwPdfLayoutMatrix qw_pdf_display_mapping_device_to_user_matrix(
    const QwPdfDisplayMapping *m) {
    QwgDisplayMapping wg;
    if (m == NULL) {
        return geo_adapter_matrix(qwg_display_mapping_device_to_user_matrix(NULL));
    }
    wg = geo_adapter_to_wg(m);
    return geo_adapter_matrix(qwg_display_mapping_device_to_user_matrix(&wg));
}

int qw_pdf_display_mapping_tile(const QwPdfDisplayMapping *m, int x0, int y0,
                                int x1, int y1, QwPdfDisplayMapping *out) {
    QwgDisplayMapping wg;
    QwgDisplayMapping tile;
    if (m == NULL || out == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    wg = geo_adapter_to_wg(m);
    if (qwg_display_mapping_tile(&wg, x0, y0, x1, y1, &tile) != QWG_OK) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    geo_adapter_to_pdf(&tile, out);
    return QW_STATUS_OK;
}

int qw_pdf_display_mapping_user_in_page(const QwPdfDisplayMapping *m,
                                        double ux, double uy) {
    QwgDisplayMapping wg;
    if (m == NULL) {
        return 0;
    }
    wg = geo_adapter_to_wg(m);
    return qwg_display_mapping_user_in_page(&wg, ux, uy);
}

int qw_pdf_display_mapping_device_in_bounds(const QwPdfDisplayMapping *m,
                                            double px, double py) {
    QwgDisplayMapping wg;
    if (m == NULL) {
        return 0;
    }
    wg = geo_adapter_to_wg(m);
    return qwg_display_mapping_device_in_bounds(&wg, px, py);
}

#else

#include <limits.h>
#include <math.h>
#include <string.h>

static int geo_invalid(QwError *error) {
    if (error != NULL) {
        qw_error_set(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                     QW_PDF_GEOMETRY_ERROR_INVALID_ARGUMENT,
                     "invalid display mapping arguments");
    }
    return (int)QW_STATUS_ERR_INVALID_ARGUMENT;
}

static int geo_finite(double value) {
    return isfinite(value);
}

static int geo_valid_mapping(const QwPdfDisplayMapping *m) {
    return m != NULL && m->rotation >= 0 && m->rotation <= 270 &&
           (m->rotation % 90) == 0 && geo_finite(m->user_unit) &&
           m->user_unit > 0.0 && geo_finite(m->scale) && m->scale > 0.0 &&
           m->width >= 1 && m->height >= 1;
}

static int geo_normalize_rotation(int32_t rotation) {
    int32_t normalized = rotation % 360;
    if (normalized < 0) {
        normalized += 360;
    }
    if (normalized != 0 && normalized != 90 && normalized != 180 &&
        normalized != 270) {
        return -1;
    }
    return (int)normalized;
}

int qw_pdf_display_mapping_init(const QwPdfLayoutPageInfo *page_info,
                                const QwPdfLayoutRect *viewport, double scale,
                                int mirror_x, int mirror_y,
                                QwPdfDisplayMapping *out, QwError *error) {
    QwPdfDisplayMapping m;
    int rotation;
    double crop_w;
    double crop_h;
    double page_w;
    double page_h;
    double vx0;
    double vy0;
    double vx1;
    double vy1;
    double device_w;
    double device_h;

    if (out == NULL || page_info == NULL || !geo_finite(scale) ||
        !(scale > 0.0)) {
        return geo_invalid(error);
    }
    memset(&m, 0, sizeof(m));
    if (!geo_finite(page_info->crop_box.x0) ||
        !geo_finite(page_info->crop_box.y0) ||
        !geo_finite(page_info->crop_box.x1) ||
        !geo_finite(page_info->crop_box.y1) ||
        !(page_info->crop_box.x1 > page_info->crop_box.x0) ||
        !(page_info->crop_box.y1 > page_info->crop_box.y0)) {
        return geo_invalid(error);
    }
    rotation = geo_normalize_rotation(page_info->rotation);
    if (rotation < 0) {
        return geo_invalid(error);
    }
    if (!geo_finite(page_info->user_unit) || !(page_info->user_unit > 0.0) ||
        page_info->user_unit > 1e6) {
        return geo_invalid(error);
    }
    if (mirror_x != 0 && mirror_x != 1) {
        return geo_invalid(error);
    }
    if (mirror_y != 0 && mirror_y != 1) {
        return geo_invalid(error);
    }
    crop_w = page_info->crop_box.x1 - page_info->crop_box.x0;
    crop_h = page_info->crop_box.y1 - page_info->crop_box.y0;
    page_w = crop_w * page_info->user_unit;
    page_h = crop_h * page_info->user_unit;
    if (rotation == 90 || rotation == 270) {
        double swap = page_w;
        page_w = page_h;
        page_h = swap;
    }
    if (!geo_finite(page_w) || !geo_finite(page_h) || !(page_w > 0.0) ||
        !(page_h > 0.0)) {
        return geo_invalid(error);
    }
    if (viewport == NULL) {
        vx0 = 0.0;
        vy0 = 0.0;
        vx1 = page_w;
        vy1 = page_h;
    } else {
        if (!geo_finite(viewport->x0) || !geo_finite(viewport->y0) ||
            !geo_finite(viewport->x1) || !geo_finite(viewport->y1)) {
            return geo_invalid(error);
        }
        vx0 = viewport->x0 < 0.0 ? 0.0 : viewport->x0;
        vy0 = viewport->y0 < 0.0 ? 0.0 : viewport->y0;
        vx1 = viewport->x1 > page_w ? page_w : viewport->x1;
        vy1 = viewport->y1 > page_h ? page_h : viewport->y1;
        if (!(vx1 > vx0) || !(vy1 > vy0)) {
            return geo_invalid(error);
        }
    }
    device_w = ceil((vx1 - vx0) * scale);
    device_h = ceil((vy1 - vy0) * scale);
    if (!geo_finite(device_w) || !geo_finite(device_h) || !(device_w >= 1.0) ||
        !(device_h >= 1.0) || device_w > (double)INT_MAX ||
        device_h > (double)INT_MAX) {
        return geo_invalid(error);
    }
    m.struct_size = sizeof(m);
    m.crop_box = page_info->crop_box;
    m.rotation = rotation;
    m.user_unit = page_info->user_unit;
    m.page_width = page_w;
    m.page_height = page_h;
    m.viewport.x0 = vx0;
    m.viewport.y0 = vy0;
    m.viewport.x1 = vx1;
    m.viewport.y1 = vy1;
    m.scale = scale;
    m.mirror_x = mirror_x;
    m.mirror_y = mirror_y;
    m.width = (int)device_w;
    m.height = (int)device_h;
    *out = m;
    return QW_STATUS_OK;
}

int qw_pdf_display_mapping_user_to_display(const QwPdfDisplayMapping *m,
                                           double ux, double uy, double *dx,
                                           double *dy) {
    double u;
    double v;
    double w0;
    double h0;
    double out_x;
    double out_y;

    if (!geo_valid_mapping(m) || !geo_finite(ux) || !geo_finite(uy)) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    u = (ux - m->crop_box.x0) * m->user_unit;
    v = (m->crop_box.y1 - uy) * m->user_unit;
    w0 = (m->crop_box.x1 - m->crop_box.x0) * m->user_unit;
    h0 = (m->crop_box.y1 - m->crop_box.y0) * m->user_unit;
    switch (m->rotation) {
    case 90:
        out_x = h0 - v;
        out_y = u;
        break;
    case 180:
        out_x = w0 - u;
        out_y = h0 - v;
        break;
    case 270:
        out_x = v;
        out_y = w0 - u;
        break;
    case 0:
    default:
        out_x = u;
        out_y = v;
        break;
    }
    if (dx != NULL) {
        *dx = out_x;
    }
    if (dy != NULL) {
        *dy = out_y;
    }
    return QW_STATUS_OK;
}

int qw_pdf_display_mapping_display_to_user(const QwPdfDisplayMapping *m,
                                           double dx, double dy, double *ux,
                                           double *uy) {
    double u;
    double v;
    double w0;
    double h0;
    double out_x;
    double out_y;

    if (!geo_valid_mapping(m) || !geo_finite(dx) || !geo_finite(dy)) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    w0 = (m->crop_box.x1 - m->crop_box.x0) * m->user_unit;
    h0 = (m->crop_box.y1 - m->crop_box.y0) * m->user_unit;
    switch (m->rotation) {
    case 90:
        u = dy;
        v = h0 - dx;
        break;
    case 180:
        u = w0 - dx;
        v = h0 - dy;
        break;
    case 270:
        u = w0 - dy;
        v = dx;
        break;
    case 0:
    default:
        u = dx;
        v = dy;
        break;
    }
    out_x = m->crop_box.x0 + u / m->user_unit;
    out_y = m->crop_box.y1 - v / m->user_unit;
    if (ux != NULL) {
        *ux = out_x;
    }
    if (uy != NULL) {
        *uy = out_y;
    }
    return QW_STATUS_OK;
}

int qw_pdf_display_mapping_user_to_device(const QwPdfDisplayMapping *m,
                                          double ux, double uy, double *px,
                                          double *py) {
    double dx;
    double dy;
    double local_x;
    double local_y;
    int status;

    if (!geo_valid_mapping(m)) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    status = qw_pdf_display_mapping_user_to_display(m, ux, uy, &dx, &dy);
    if (status != QW_STATUS_OK) {
        return status;
    }
    local_x = dx - m->viewport.x0;
    local_y = dy - m->viewport.y0;
    if (m->mirror_x != 0) {
        local_x = (m->viewport.x1 - m->viewport.x0) - local_x;
    }
    if (m->mirror_y != 0) {
        local_y = (m->viewport.y1 - m->viewport.y0) - local_y;
    }
    if (px != NULL) {
        *px = local_x * m->scale;
    }
    if (py != NULL) {
        *py = local_y * m->scale;
    }
    return QW_STATUS_OK;
}

int qw_pdf_display_mapping_device_to_user(const QwPdfDisplayMapping *m,
                                          double px, double py, double *ux,
                                          double *uy) {
    double local_x;
    double local_y;
    double dx;
    double dy;

    if (!geo_valid_mapping(m) || !geo_finite(px) || !geo_finite(py) ||
        !(m->scale > 0.0)) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    local_x = px / m->scale;
    local_y = py / m->scale;
    if (m->mirror_x != 0) {
        local_x = (m->viewport.x1 - m->viewport.x0) - local_x;
    }
    if (m->mirror_y != 0) {
        local_y = (m->viewport.y1 - m->viewport.y0) - local_y;
    }
    dx = m->viewport.x0 + local_x;
    dy = m->viewport.y0 + local_y;
    return qw_pdf_display_mapping_display_to_user(m, dx, dy, ux, uy);
}

int qw_pdf_display_mapping_device_center_to_user(const QwPdfDisplayMapping *m,
                                                 int px, int py, double *ux,
                                                 double *uy) {
    if (!geo_valid_mapping(m) || px < 0 || py < 0 || px >= m->width ||
        py >= m->height) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    return qw_pdf_display_mapping_device_to_user(m, (double)px + 0.5,
                                                 (double)py + 0.5, ux, uy);
}

static QwPdfLayoutMatrix geo_matrix_from_points(
    const QwPdfDisplayMapping *m,
    int (*transform)(const QwPdfDisplayMapping *, double, double, double *,
                     double *)) {
    QwPdfLayoutMatrix matrix;
    double x0 = 0.0;
    double y0 = 0.0;
    double x1 = 0.0;
    double y1 = 0.0;
    double x2 = 0.0;
    double y2 = 0.0;
    memset(&matrix, 0, sizeof(matrix));
    if (m == NULL || transform == NULL) {
        matrix.a = 1.0;
        matrix.d = 1.0;
        return matrix;
    }
    (void)transform(m, 0.0, 0.0, &x0, &y0);
    (void)transform(m, 1.0, 0.0, &x1, &y1);
    (void)transform(m, 0.0, 1.0, &x2, &y2);
    matrix.a = x1 - x0;
    matrix.b = y1 - y0;
    matrix.c = x2 - x0;
    matrix.d = y2 - y0;
    matrix.e = x0;
    matrix.f = y0;
    return matrix;
}

QwPdfLayoutMatrix qw_pdf_display_mapping_user_to_display_matrix(
    const QwPdfDisplayMapping *m) {
    return geo_matrix_from_points(m, qw_pdf_display_mapping_user_to_display);
}

QwPdfLayoutMatrix qw_pdf_display_mapping_display_to_user_matrix(
    const QwPdfDisplayMapping *m) {
    return geo_matrix_from_points(m, qw_pdf_display_mapping_display_to_user);
}

QwPdfLayoutMatrix qw_pdf_display_mapping_user_to_device_matrix(
    const QwPdfDisplayMapping *m) {
    return geo_matrix_from_points(m, qw_pdf_display_mapping_user_to_device);
}

QwPdfLayoutMatrix qw_pdf_display_mapping_device_to_user_matrix(
    const QwPdfDisplayMapping *m) {
    return geo_matrix_from_points(m, qw_pdf_display_mapping_device_to_user);
}

int qw_pdf_display_mapping_tile(const QwPdfDisplayMapping *m, int x0, int y0,
                                int x1, int y1, QwPdfDisplayMapping *out) {
    QwPdfDisplayMapping tile;
    double lo_x;
    double hi_x;
    double lo_y;
    double hi_y;

    if (!geo_valid_mapping(m) || out == NULL || x0 < 0 || y0 < 0 ||
        x1 > m->width || y1 > m->height || x1 <= x0 || y1 <= y0) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    tile = *m;
    lo_x = (double)x0 / m->scale;
    hi_x = (double)x1 / m->scale;
    lo_y = (double)y0 / m->scale;
    hi_y = (double)y1 / m->scale;
    if (m->mirror_x != 0) {
        tile.viewport.x0 = m->viewport.x1 - hi_x;
        tile.viewport.x1 = m->viewport.x1 - lo_x;
    } else {
        tile.viewport.x0 = m->viewport.x0 + lo_x;
        tile.viewport.x1 = m->viewport.x0 + hi_x;
    }
    if (m->mirror_y != 0) {
        tile.viewport.y0 = m->viewport.y1 - hi_y;
        tile.viewport.y1 = m->viewport.y1 - lo_y;
    } else {
        tile.viewport.y0 = m->viewport.y0 + lo_y;
        tile.viewport.y1 = m->viewport.y0 + hi_y;
    }
    /* The tile mapping uses the same rotation/crop/UserUnit/scale/mirror flags;
     * only the viewport and the integer device extent change. */
    tile.page_width = m->page_width;
    tile.page_height = m->page_height;
    tile.width = x1 - x0;
    tile.height = y1 - y0;
    *out = tile;
    return QW_STATUS_OK;
}

int qw_pdf_display_mapping_user_in_page(const QwPdfDisplayMapping *m,
                                        double ux, double uy) {
    if (!geo_valid_mapping(m) || !geo_finite(ux) || !geo_finite(uy)) {
        return 0;
    }
    return ux >= m->crop_box.x0 && ux <= m->crop_box.x1 &&
           uy >= m->crop_box.y0 && uy <= m->crop_box.y1;
}

int qw_pdf_display_mapping_device_in_bounds(const QwPdfDisplayMapping *m,
                                            double px, double py) {
    if (!geo_valid_mapping(m) || !geo_finite(px) || !geo_finite(py)) {
        return 0;
    }
    return px >= 0.0 && px <= (double)m->width && py >= 0.0 &&
           py <= (double)m->height;
}

#endif /* QUIREWISE_PDF_USE_GEOMETRY */
