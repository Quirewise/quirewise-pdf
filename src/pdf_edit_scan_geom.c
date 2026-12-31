/* M8-ALG3 PDF scan capture correction: document-quad perspective correction,
 * column dewarp and arbitrary rectangle crop on the single editable raster
 * draw of an eligible IMAGE_ONLY page.  Vision only detects; ImgProc warps
 * (per channel for RGB); apply commits one lossless replacement (Gray event
 * 11, RGB image8 event 13) with the R2 wrapper when dimensions change.
 * Compiled with EDIT; ImgProc/Vision call sites require BUILD_SCAN. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf_edit.h"

#if defined(QW_PDF_SCAN_ENABLED)
#include "quirewise/imgproc/imgproc.h"
#include "quirewise/vision/vision.h"
#endif

static QwStatus qw_pg_fail(QwReport *report, QwStatus status, const char *code,
                           const char *message) {
    if (report != NULL) {
        qw_report_add_error(report, status, code, message);
    }
    return status;
}

static QwStatus qw_pg_check_out(void *out, size_t given, size_t expected,
                                QwReport *report) {
    if (out == NULL) {
        return qw_pg_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument",
                          "scan output must be non-NULL");
    }
    memset(out, 0, expected);
    if (given != 0u && given != expected) {
        return qw_pg_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument",
                          "scan output struct_size is invalid");
    }
    return QW_STATUS_OK;
}

#if defined(QW_PDF_SCAN_ENABLED)

static QwStatus qw_pg_lower_fail(QwReport *report, int qwi_status,
                                 const char *what) {
    QwStatus mapped;
    const char *code;
    switch (qwi_status) {
        case QWI_OK: mapped = QW_STATUS_OK; break;
        case QWI_ERR_INVALID_ARGUMENT:
        case QWI_ERR_NONFINITE: mapped = QW_STATUS_ERR_INVALID_ARGUMENT; break;
        case QWI_ERR_OUT_OF_MEMORY: mapped = QW_STATUS_ERR_OUT_OF_MEMORY; break;
        case QWI_ERR_UNSUPPORTED: mapped = QW_STATUS_ERR_UNSUPPORTED; break;
        case QWI_ERR_RESOURCE_LIMIT:
        case QWI_ERR_OVERFLOW: mapped = QW_STATUS_ERR_RESOURCE_LIMIT; break;
        case QWI_ERR_CANCELLED: mapped = QW_STATUS_ERR_CANCELLED; break;
        default: mapped = QW_STATUS_ERR_INTERNAL; break;
    }
    if (mapped == QW_STATUS_ERR_RESOURCE_LIMIT) code = "pdf/scan_resource_limit";
    else if (mapped == QW_STATUS_ERR_CANCELLED) code = "pdf/scan_cancelled";
    else if (mapped == QW_STATUS_ERR_OUT_OF_MEMORY) code = "internal/out_of_memory";
    else if (mapped == QW_STATUS_ERR_UNSUPPORTED) code = "pdf/scan_unsupported";
    else if (mapped == QW_STATUS_ERR_INVALID_ARGUMENT) code = "pdf/edit_invalid_argument";
    else code = "pdf/scan_lower_failure";
    return qw_pg_fail(report, mapped, code, what);
}

/* Eligibility + single editable 8-bit Gray/RGB draw + decoded pixel bytes. */
static QwStatus qw_pg_target(QwPdfEdit *edit, size_t page_index,
                             QwPdfEditDraw *draw, const uint8_t **pixels,
                             size_t *pixel_size, QwReport *report) {
    QwPdfEditScanEligibility elig;
    QwStatus st;
    uint64_t expected;
    *pixels = NULL;
    *pixel_size = 0u;
    memset(&elig, 0, sizeof(elig));
    elig.struct_size = sizeof(elig);
    st = qw_pdf_edit_scan_eligibility(edit, page_index, &elig, report);
    if (st != QW_STATUS_OK) return st;
    if (!elig.eligible) {
        return qw_pg_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                          "pdf/scan_not_eligible",
                          "page does not satisfy the PDF scan eligibility policy");
    }
    memset(draw, 0, sizeof(*draw));
    st = qw_pdf_edit_find_draw(edit, elig.draw_instance_id, draw);
    if (st != QW_STATUS_OK) {
        return qw_pg_fail(report, st, "pdf/edit_not_found",
                          "scan draw disappeared");
    }
    if (draw->width == 0u || draw->height == 0u ||
        (draw->components != 1 && draw->components != 3)) {
        return qw_pg_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                          "pdf/scan_color_unsupported",
                          "PDF scan supports only 8-bit DeviceGray and "
                          "DeviceRGB draws");
    }
    expected = (uint64_t)draw->width * (uint64_t)draw->height *
               (uint64_t)draw->components;
    if (expected > (uint64_t)SIZE_MAX) {
        return qw_pg_fail(report, QW_STATUS_ERR_RESOURCE_LIMIT,
                          "pdf/scan_resource_limit",
                          "scan draw pixel count does not fit in size_t");
    }
    st = qw_pdf_edit_read_pixels(edit, draw->instance_id, pixels, pixel_size,
                                 report);
    if (st != QW_STATUS_OK) return st;
    if (*pixels == NULL || *pixel_size != (size_t)expected) {
        return qw_pg_fail(report, QW_STATUS_ERR_INTERNAL,
                          "pdf/scan_decode_mismatch",
                          "scan draw produced an unexpected byte count");
    }
    return QW_STATUS_OK;
}

/* Single-channel gray view: DeviceGray pixels directly, or a luminance proxy
 * (77R + 150G + 29B + 128) >> 8 for RGB.  *out_proxy must be freed. */
static QwStatus qw_pg_gray_view(const uint8_t *pixels, uint32_t w, uint32_t h,
                                int components, uint8_t **out_proxy,
                                QwiView *view, QwReport *report) {
    *out_proxy = NULL;
    if (components == 1) {
        if (qwimg_view_init(view, (void *)pixels, w, h, 1u, QWI_TYPE_U8,
                            QWI_ALPHA_NONE, 0u) != QWI_OK) {
            return qw_pg_fail(report, QW_STATUS_ERR_INTERNAL,
                              "pdf/scan_view_failed",
                              "cannot build a Gray view");
        }
        return QW_STATUS_OK;
    }
    {
        size_t count = (size_t)w * (size_t)h;
        size_t i;
        uint8_t *proxy = (uint8_t *)malloc(count);
        if (proxy == NULL) {
            return qw_pg_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                              "internal/out_of_memory",
                              "cannot allocate the scan luminance proxy");
        }
        for (i = 0u; i < count; i++) {
            proxy[i] = (uint8_t)(
                (77u * pixels[i * 3u + 0u] + 150u * pixels[i * 3u + 1u] +
                 29u * pixels[i * 3u + 2u] + 128u) >> 8);
        }
        if (qwimg_view_init(view, proxy, w, h, 1u, QWI_TYPE_U8,
                            QWI_ALPHA_NONE, 0u) != QWI_OK) {
            free(proxy);
            return qw_pg_fail(report, QW_STATUS_ERR_INTERNAL,
                              "pdf/scan_view_failed",
                              "cannot build a luminance Gray view");
        }
        *out_proxy = proxy;
        return QW_STATUS_OK;
    }
}

static QwStatus qw_pg_commit(QwPdfEdit *edit, const QwPdfEditScanPreview *preview,
                             QwPdfEditScanApplyInfo *out_info,
                             QwPdfEditChange *out_change, QwReport *report) {
    QwPdfEditChange change;
    QwStatus st;
    int components = preview->pixels_size ==
                             (size_t)preview->width * preview->height * 3u
                         ? 3
                         : 1;
    memset(&change, 0, sizeof(change));
    if (components == 3) {
        QwPdfEditImage8 image8;
        memset(&image8, 0, sizeof(image8));
        image8.struct_size = sizeof(image8);
        image8.width = preview->width;
        image8.height = preview->height;
        image8.components = 3;
        image8.samples = preview->pixels;
        image8.samples_size = preview->pixels_size;
        image8.encoding = QW_PDF_EDIT_IMAGE_ENCODING_LOSSLESS;
        st = qw_pdf_edit_replace_draw_image8(edit, preview->draw_instance_id,
                                             &image8, &change, report);
    } else {
        QwPdfEditGray8Alpha gray;
        memset(&gray, 0, sizeof(gray));
        gray.width = preview->width;
        gray.height = preview->height;
        gray.gray = preview->pixels;
        gray.gray_size = preview->pixels_size;
        st = qw_pdf_edit_replace_draw_gray8_alpha_resized(
            edit, preview->draw_instance_id, &gray, &change, report);
    }
    if (st != QW_STATUS_OK) return st;
    if (out_change != NULL) *out_change = change;
    out_info->detection_state = preview->detection_state;
    out_info->baseline_angle_degrees = preview->baseline_angle_degrees;
    out_info->correction_angle_degrees = preview->correction_angle_degrees;
    out_info->confidence = preview->confidence;
    out_info->ink_pixels = preview->ink_pixels;
    out_info->draw_instance_id = preview->draw_instance_id;
    out_info->width = preview->width;
    out_info->height = preview->height;
    return QW_STATUS_OK;
}

static void qw_pg_preview_destroy(QwPdfEditScanPreview *preview) {
    if (preview->pixels != NULL) free(preview->pixels);
    memset(preview, 0, sizeof(*preview));
}

/* Warp the current target through the canonical-rect -> source homography.
 * Gray: one qwimg_scan_perspective_u8 call.  RGB: one per channel, then
 * interleave.  Bilinear sampling, fill 255, CONTINUOUS coordinates. */
static QwStatus qw_pg_warp_perspective(const uint8_t *pixels, uint32_t w,
                                       uint32_t h, int components, uint32_t rw,
                                       uint32_t rh, const double H[9],
                                       uint8_t *out, QwReport *report) {
    {
        QwiOptions options;
        QwiDiagnostic diagnostic;
        QwiScanPerspectiveParams params;
        qwimg_options_init(&options);
        qwimg_diagnostic_init(&diagnostic);
        qwimg_scan_perspective_params_init(&params);
        memcpy(params.H, H, sizeof(params.H));
        params.mode = QWI_SAMPLE_BILINEAR;
        params.coordinates = QWI_SCAN_COORDS_CONTINUOUS;
        params.fill_value = 255u;
        if (components == 1) {
            QwiView src_view;
            QwiView dst_view;
            int qs;
            if (qwimg_view_init(&src_view, (void *)pixels, w, h, 1u,
                                QWI_TYPE_U8, QWI_ALPHA_NONE, 0u) != QWI_OK ||
                qwimg_view_init(&dst_view, out, rw, rh, 1u, QWI_TYPE_U8,
                                QWI_ALPHA_NONE, 0u) != QWI_OK) {
                return qw_pg_fail(report, QW_STATUS_ERR_INTERNAL,
                                  "pdf/scan_view_failed",
                                  "cannot build perspective Gray views");
            }
            qs = (int)qwimg_scan_perspective_u8(&src_view, &dst_view, &params,
                                                &options, &diagnostic);
            if (qs != QWI_OK) {
                return qw_pg_lower_fail(report, qs,
                                        "ImgProc scan perspective failed");
            }
            return QW_STATUS_OK;
        }
        {
            size_t count = (size_t)w * (size_t)h;
            size_t rcount = (size_t)rw * (size_t)rh;
            uint8_t *plane_src = (uint8_t *)malloc(count);
            uint8_t *plane_dst = (uint8_t *)malloc(rcount);
            int channel;
            int qs = QWI_OK;
            if (plane_src == NULL || plane_dst == NULL) {
                free(plane_src);
                free(plane_dst);
                return qw_pg_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                                  "internal/out_of_memory",
                                  "cannot allocate perspective planes");
            }
            for (channel = 0; channel < 3 && qs == QWI_OK; channel++) {
                size_t index;
                QwiView src_view;
                QwiView dst_view;
                for (index = 0u; index < count; index++) {
                    plane_src[index] = pixels[index * 3u + (size_t)channel];
                }
                if (qwimg_view_init(&src_view, plane_src, w, h, 1u,
                                    QWI_TYPE_U8, QWI_ALPHA_NONE, 0u) !=
                        QWI_OK ||
                    qwimg_view_init(&dst_view, plane_dst, rw, rh, 1u,
                                    QWI_TYPE_U8, QWI_ALPHA_NONE, 0u) !=
                        QWI_OK) {
                    qs = QWI_ERR_INTERNAL;
                    break;
                }
                qwimg_diagnostic_init(&diagnostic);
                qs = (int)qwimg_scan_perspective_u8(&src_view, &dst_view,
                                                    &params, &options,
                                                    &diagnostic);
                if (qs != QWI_OK) break;
                for (index = 0u; index < rcount; index++) {
                    out[index * 3u + (size_t)channel] = plane_dst[index];
                }
            }
            free(plane_src);
            free(plane_dst);
            if (qs != QWI_OK) {
                return qw_pg_lower_fail(report, qs,
                                        "ImgProc RGB scan perspective failed");
            }
            return QW_STATUS_OK;
        }
    }
}

/* Horizontal column remap for dewarp: source y = y + shift[x] per channel. */
static QwStatus qw_pg_remap_dewarp(const uint8_t *pixels, uint32_t w,
                                   uint32_t h, int components,
                                   const double *shifts, uint8_t *out,
                                   QwReport *report) {
    QwiOptions options;
    QwiDiagnostic diagnostic;
    QwiScanColumnRemapParams params;
    qwimg_options_init(&options);
    qwimg_diagnostic_init(&diagnostic);
    qwimg_scan_column_remap_params_init(&params);
    params.column_dy = shifts;
    params.mode = QWI_SAMPLE_BILINEAR;
    params.coordinates = QWI_SCAN_COORDS_CONTINUOUS;
    params.fill_value = 255u;
    if (components == 1) {
        QwiView src_view;
        QwiView dst_view;
        int qs;
        if (qwimg_view_init(&src_view, (void *)pixels, w, h, 1u, QWI_TYPE_U8,
                            QWI_ALPHA_NONE, 0u) != QWI_OK ||
            qwimg_view_init(&dst_view, out, w, h, 1u, QWI_TYPE_U8,
                            QWI_ALPHA_NONE, 0u) != QWI_OK) {
            return qw_pg_fail(report, QW_STATUS_ERR_INTERNAL,
                              "pdf/scan_view_failed",
                              "cannot build dewarp Gray views");
        }
        qs = (int)qwimg_scan_remap_columns_u8(&src_view, &dst_view, &params,
                                              &options, &diagnostic);
        if (qs != QWI_OK) {
            return qw_pg_lower_fail(report, qs,
                                    "ImgProc scan column remap failed");
        }
        return QW_STATUS_OK;
    }
    {
        size_t count = (size_t)w * (size_t)h;
        uint8_t *plane_src = (uint8_t *)malloc(count);
        uint8_t *plane_dst = (uint8_t *)malloc(count);
        int channel;
        int qs = QWI_OK;
        if (plane_src == NULL || plane_dst == NULL) {
            free(plane_src);
            free(plane_dst);
            return qw_pg_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                              "internal/out_of_memory",
                              "cannot allocate dewarp planes");
        }
        for (channel = 0; channel < 3 && qs == QWI_OK; channel++) {
            size_t index;
            QwiView src_view;
            QwiView dst_view;
            for (index = 0u; index < count; index++) {
                plane_src[index] = pixels[index * 3u + (size_t)channel];
            }
            if (qwimg_view_init(&src_view, plane_src, w, h, 1u, QWI_TYPE_U8,
                                QWI_ALPHA_NONE, 0u) != QWI_OK ||
                qwimg_view_init(&dst_view, plane_dst, w, h, 1u, QWI_TYPE_U8,
                                QWI_ALPHA_NONE, 0u) != QWI_OK) {
                qs = QWI_ERR_INTERNAL;
                break;
            }
            qwimg_diagnostic_init(&diagnostic);
            qs = (int)qwimg_scan_remap_columns_u8(&src_view, &dst_view,
                                                  &params, &options,
                                                  &diagnostic);
            if (qs != QWI_OK) break;
            for (index = 0u; index < count; index++) {
                out[index * 3u + (size_t)channel] = plane_dst[index];
            }
        }
        free(plane_src);
        free(plane_dst);
        if (qs != QWI_OK) {
            return qw_pg_lower_fail(report, qs,
                                    "ImgProc RGB scan column remap failed");
        }
        return QW_STATUS_OK;
    }
}

static QwStatus qw_pg_perspective_preview(QwPdfEdit *edit, size_t page_index,
                                          QwPdfEditScanPreview *out,
                                          QwReport *report) {
    QwPdfEditDraw draw;
    const uint8_t *pixels = NULL;
    size_t pixel_size = 0u;
    uint8_t *proxy = NULL;
    QwStatus st;
    QwiView view;
    QwiOptions options;
    QwvQuadParams params;
    QwvQuadResult result;
    QwvDiagnostic diagnostic;
    uint8_t *warped = NULL;

    memset(out, 0, sizeof(*out));
    st = qw_pg_target(edit, page_index, &draw, &pixels, &pixel_size, report);
    if (st != QW_STATUS_OK) return st;
    st = qw_pg_gray_view(pixels, draw.width, draw.height, draw.components,
                         &proxy, &view, report);
    if (st != QW_STATUS_OK) return st;
    qwimg_options_init(&options);
    qwv_quad_params_init(&params);
    qwv_diagnostic_init(&diagnostic);
    memset(&result, 0, sizeof(result));
    {
        int vs = qwv_detect_document_quad(&view, &params, &result, &options,
                                          &diagnostic);
        free(proxy);
        if (vs != QWV_OK) {
            return qw_pg_lower_fail(report, vs,
                                    "Vision document-quad detection failed");
        }
    }
    if (result.state == QWV_DETECTION_LOW_CONFIDENCE) {
        return qw_pg_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                          "pdf/scan_quad_low_confidence",
                          "document-quad confidence is below the gate");
    }
    if (result.state != QWV_DETECTION_FOUND) {
        return qw_pg_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                          "pdf/scan_quad_not_detected",
                          "Vision did not detect a document quad");
    }
    if (result.rect_width == 0u || result.rect_height == 0u ||
        result.rect_width > 32768u || result.rect_height > 32768u ||
        (uint64_t)result.rect_width * result.rect_height *
                (uint64_t)draw.components >
            (uint64_t)SIZE_MAX) {
        return qw_pg_fail(report, QW_STATUS_ERR_RESOURCE_LIMIT,
                          "pdf/scan_resource_limit",
                          "rectified canvas dimensions are out of range");
    }
    warped = (uint8_t *)malloc((size_t)result.rect_width *
                               (size_t)result.rect_height *
                               (size_t)draw.components);
    if (warped == NULL) {
        return qw_pg_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot allocate the rectified scan canvas");
    }
    st = qw_pg_warp_perspective(pixels, draw.width, draw.height,
                                draw.components, result.rect_width,
                                result.rect_height, result.homography, warped,
                                report);
    if (st != QW_STATUS_OK) {
        free(warped);
        return st;
    }
    out->struct_size = sizeof(*out);
    out->detection_state = (uint32_t)result.state;
    out->baseline_angle_degrees = 0.0;
    out->correction_angle_degrees = 0.0;
    out->confidence = result.confidence;
    out->ink_pixels = 0u;
    out->draw_instance_id = draw.instance_id;
    out->source_width = draw.width;
    out->source_height = draw.height;
    out->rotated_width = result.rect_width;
    out->rotated_height = result.rect_height;
    out->crop_x = 0u;
    out->crop_y = 0u;
    out->width = result.rect_width;
    out->height = result.rect_height;
    out->pixels = warped;
    out->pixels_size = (size_t)result.rect_width * result.rect_height *
                       (size_t)draw.components;
    out->reason = "scan.preview_perspective_ready";
    return QW_STATUS_OK;
}

static QwStatus qw_pg_dewarp_preview(QwPdfEdit *edit, size_t page_index,
                                     QwPdfEditScanPreview *out,
                                     QwReport *report) {
    QwPdfEditDraw draw;
    const uint8_t *pixels = NULL;
    size_t pixel_size = 0u;
    uint8_t *proxy = NULL;
    uint8_t *remapped = NULL;
    double *shifts = NULL;
    QwStatus st;
    QwiView view;
    QwiOptions options;
    QwvDewarpParams params;
    QwvDewarpResult result;
    QwvDiagnostic diagnostic;

    memset(out, 0, sizeof(*out));
    st = qw_pg_target(edit, page_index, &draw, &pixels, &pixel_size, report);
    if (st != QW_STATUS_OK) return st;
    st = qw_pg_gray_view(pixels, draw.width, draw.height, draw.components,
                         &proxy, &view, report);
    if (st != QW_STATUS_OK) return st;
    shifts = (double *)calloc((size_t)draw.width, sizeof(double));
    if (shifts == NULL) {
        free(proxy);
        return qw_pg_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot allocate dewarp column shifts");
    }
    qwimg_options_init(&options);
    qwv_dewarp_params_init(&params);
    qwv_diagnostic_init(&diagnostic);
    memset(&result, 0, sizeof(result));
    {
        int vs = qwv_estimate_dewarp(&view, &params, shifts, draw.width,
                                     &result, &options, &diagnostic);
        free(proxy);
        if (vs != QWV_OK) {
            free(shifts);
            return qw_pg_lower_fail(report, vs,
                                    "Vision dewarp estimation failed");
        }
    }
    if (result.state == QWV_DETECTION_LOW_CONFIDENCE) {
        free(shifts);
        return qw_pg_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                          "pdf/scan_dewarp_low_confidence",
                          "dewarp confidence is below the gate");
    }
    if (result.state != QWV_DETECTION_FOUND) {
        free(shifts);
        return qw_pg_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                          "pdf/scan_dewarp_not_detected",
                          "Vision did not detect a dewarp profile");
    }
    remapped = (uint8_t *)malloc(pixel_size);
    if (remapped == NULL) {
        free(shifts);
        return qw_pg_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot allocate the dewarped scan canvas");
    }
    st = qw_pg_remap_dewarp(pixels, draw.width, draw.height, draw.components,
                            shifts, remapped, report);
    free(shifts);
    if (st != QW_STATUS_OK) {
        free(remapped);
        return st;
    }
    out->struct_size = sizeof(*out);
    out->detection_state = (uint32_t)result.state;
    out->baseline_angle_degrees = 0.0;
    out->correction_angle_degrees = 0.0;
    out->confidence = result.mean_quality;
    out->ink_pixels = 0u;
    out->draw_instance_id = draw.instance_id;
    out->source_width = draw.width;
    out->source_height = draw.height;
    out->rotated_width = draw.width;
    out->rotated_height = draw.height;
    out->crop_x = 0u;
    out->crop_y = 0u;
    out->width = draw.width;
    out->height = draw.height;
    out->pixels = remapped;
    out->pixels_size = pixel_size;
    out->reason = "scan.preview_dewarp_ready";
    return QW_STATUS_OK;
}

static QwStatus qw_pg_crop_preview(QwPdfEdit *edit, size_t page_index,
                                   uint32_t x, uint32_t y, uint32_t width,
                                   uint32_t height, QwPdfEditScanPreview *out,
                                   QwReport *report) {
    QwPdfEditDraw draw;
    const uint8_t *pixels = NULL;
    size_t pixel_size = 0u;
    size_t out_size, row_bytes;
    uint8_t *cropped;
    uint32_t yy;
    QwStatus st;

    memset(out, 0, sizeof(*out));
    if (width == 0u || height == 0u) {
        return qw_pg_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument",
                          "crop width and height must be non-zero");
    }
    st = qw_pg_target(edit, page_index, &draw, &pixels, &pixel_size, report);
    if (st != QW_STATUS_OK) return st;
    if ((uint64_t)x + (uint64_t)width > (uint64_t)draw.width ||
        (uint64_t)y + (uint64_t)height > (uint64_t)draw.height) {
        return qw_pg_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/scan_crop_out_of_range",
                          "crop rectangle exceeds the scan draw dimensions");
    }
    out_size = (size_t)width * (size_t)height * (size_t)draw.components;
    row_bytes = (size_t)width * (size_t)draw.components;
    cropped = (uint8_t *)malloc(out_size);
    if (cropped == NULL) {
        return qw_pg_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot allocate the cropped scan canvas");
    }
    for (yy = 0u; yy < height; yy++) {
        const uint8_t *src = pixels +
            ((size_t)(y + yy) * (size_t)draw.width + (size_t)x) *
                (size_t)draw.components;
        memcpy(cropped + (size_t)yy * row_bytes, src, row_bytes);
    }
    out->struct_size = sizeof(*out);
    out->detection_state = 0u;
    out->baseline_angle_degrees = 0.0;
    out->correction_angle_degrees = 0.0;
    out->confidence = 0.0;
    out->ink_pixels = 0u;
    out->draw_instance_id = draw.instance_id;
    out->source_width = draw.width;
    out->source_height = draw.height;
    out->rotated_width = draw.width;
    out->rotated_height = draw.height;
    out->crop_x = x;
    out->crop_y = y;
    out->width = width;
    out->height = height;
    out->pixels = cropped;
    out->pixels_size = out_size;
    out->reason = "scan.preview_crop_ready";
    return QW_STATUS_OK;
}

#endif /* QW_PDF_SCAN_ENABLED */

#if !defined(QW_PDF_SCAN_ENABLED)
static QwStatus qw_pg_not_built(QwReport *report) {
    return qw_pg_fail(report, QW_STATUS_ERR_UNSUPPORTED, "pdf/scan_not_built",
                      "PDF scan correction is not built "
                      "(QUIREWISE_PDF_BUILD_SCAN=OFF)");
}
#endif

QwStatus qw_pdf_edit_scan_detect_quad(
    QwPdfEdit *edit, size_t page_index, QwPdfEditScanQuadInfo *out,
    QwReport *report) {
    QwStatus st = qw_pg_check_out(out, out != NULL ? out->struct_size : 0u,
                                  sizeof(*out), report);
    if (st != QW_STATUS_OK) return st;
    if (edit == NULL) {
        return qw_pg_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument", "edit must be non-NULL");
    }
    out->reason = "scan.invalid";
#if defined(QW_PDF_SCAN_ENABLED)
    {
        QwPdfEditScanEligibility elig;
        QwPdfEditDraw draw;
        const uint8_t *pixels = NULL;
        size_t pixel_size = 0u;
        uint8_t *proxy = NULL;
        QwiView view;
        QwiOptions options;
        QwvQuadParams params;
        QwvQuadResult result;
        QwvDiagnostic diagnostic;
        uint64_t expected;
        int vs;
        memset(&elig, 0, sizeof(elig));
        elig.struct_size = sizeof(elig);
        st = qw_pdf_edit_scan_eligibility(edit, page_index, &elig, report);
        if (st != QW_STATUS_OK) {
            memset(out, 0, sizeof(*out));
            return st;
        }
        if (!elig.eligible) {
            out->eligible = 0;
            out->reason = elig.reason != NULL ? elig.reason : "scan.not_eligible";
            return QW_STATUS_OK;
        }
        out->eligible = 1;
        memset(&draw, 0, sizeof(draw));
        st = qw_pdf_edit_find_draw(edit, elig.draw_instance_id, &draw);
        if (st != QW_STATUS_OK) {
            memset(out, 0, sizeof(*out));
            return qw_pg_fail(report, st, "pdf/edit_not_found",
                              "scan draw disappeared");
        }
        if (draw.width == 0u || draw.height == 0u ||
            (draw.components != 1 && draw.components != 3)) {
            memset(out, 0, sizeof(*out));
            return qw_pg_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                              "pdf/scan_color_unsupported",
                              "PDF scan supports only 8-bit DeviceGray and "
                              "DeviceRGB draws");
        }
        expected = (uint64_t)draw.width * (uint64_t)draw.height *
                   (uint64_t)draw.components;
        if (expected > (uint64_t)SIZE_MAX) {
            memset(out, 0, sizeof(*out));
            return qw_pg_fail(report, QW_STATUS_ERR_RESOURCE_LIMIT,
                              "pdf/scan_resource_limit",
                              "scan draw pixel count does not fit in size_t");
        }
        st = qw_pdf_edit_read_pixels(edit, draw.instance_id, &pixels,
                                     &pixel_size, report);
        if (st == QW_STATUS_OK &&
            (pixels == NULL || pixel_size != (size_t)expected)) {
            st = qw_pg_fail(report, QW_STATUS_ERR_INTERNAL,
                            "pdf/scan_decode_mismatch",
                            "scan draw produced an unexpected byte count");
        }
        if (st == QW_STATUS_OK) {
            st = qw_pg_gray_view(pixels, draw.width, draw.height,
                                 draw.components, &proxy, &view, report);
        }
        if (st != QW_STATUS_OK) {
            memset(out, 0, sizeof(*out));
            return st;
        }
        qwimg_options_init(&options);
        qwv_quad_params_init(&params);
        qwv_diagnostic_init(&diagnostic);
        memset(&result, 0, sizeof(result));
        vs = qwv_detect_document_quad(&view, &params, &result, &options,
                                      &diagnostic);
        free(proxy);
        if (vs != QWV_OK) {
            memset(out, 0, sizeof(*out));
            return qw_pg_lower_fail(report, vs,
                                    "Vision document-quad detection failed");
        }
        out->detection_state = (uint32_t)result.state;
        out->detected = result.state == QWV_DETECTION_FOUND ? 1 : 0;
        {
            size_t i;
            for (i = 0u; i < 4u; i++) {
                out->corners[i * 2u] = result.corners[i].x;
                out->corners[i * 2u + 1u] = result.corners[i].y;
            }
            for (i = 0u; i < 9u; i++) out->homography[i] = result.homography[i];
        }
        out->confidence = result.confidence;
        out->line_rms = result.line_rms;
        out->area_fraction = result.area_fraction;
        out->source_width = draw.width;
        out->source_height = draw.height;
        out->rect_width = result.rect_width;
        out->rect_height = result.rect_height;
        out->draw_instance_id = draw.instance_id;
        out->reason = result.state == QWV_DETECTION_FOUND
                          ? "scan.quad_detected"
                          : (result.state == QWV_DETECTION_LOW_CONFIDENCE
                                 ? "scan.quad_low_confidence"
                                 : "scan.quad_not_detected");
        return QW_STATUS_OK;
    }
#else
    (void)page_index;
    return qw_pg_not_built(report);
#endif
}

QwStatus qw_pdf_edit_scan_preview_perspective(
    QwPdfEdit *edit, size_t page_index, QwPdfEditScanPreview *out,
    QwReport *report) {
    QwStatus st = qw_pg_check_out(out, out != NULL ? out->struct_size : 0u,
                                  sizeof(*out), report);
    if (st != QW_STATUS_OK) return st;
    if (edit == NULL) {
        return qw_pg_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument", "edit must be non-NULL");
    }
#if defined(QW_PDF_SCAN_ENABLED)
    st = qw_pg_perspective_preview(edit, page_index, out, report);
    if (st != QW_STATUS_OK) memset(out, 0, sizeof(*out));
    return st;
#else
    (void)page_index;
    return qw_pg_not_built(report);
#endif
}

QwStatus qw_pdf_edit_scan_apply_perspective(
    QwPdfEdit *edit, size_t page_index, QwPdfEditScanApplyInfo *out_info,
    QwPdfEditChange *out_change, QwReport *report) {
    QwStatus st = qw_pg_check_out(out_info,
                                  out_info != NULL ? out_info->struct_size : 0u,
                                  sizeof(*out_info), report);
    if (st != QW_STATUS_OK) return st;
    if (edit == NULL) {
        return qw_pg_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument", "edit must be non-NULL");
    }
#if defined(QW_PDF_SCAN_ENABLED)
    {
        QwPdfEditScanPreview preview;
        memset(&preview, 0, sizeof(preview));
        preview.struct_size = sizeof(preview);
        st = qw_pg_perspective_preview(edit, page_index, &preview, report);
        if (st == QW_STATUS_OK) {
            st = qw_pg_commit(edit, &preview, out_info, out_change, report);
        }
        qw_pg_preview_destroy(&preview);
        if (st != QW_STATUS_OK) memset(out_info, 0, sizeof(*out_info));
        return st;
    }
#else
    (void)page_index;
    (void)out_change;
    return qw_pg_not_built(report);
#endif
}

QwStatus qw_pdf_edit_scan_preview_dewarp(
    QwPdfEdit *edit, size_t page_index, QwPdfEditScanPreview *out,
    QwReport *report) {
    QwStatus st = qw_pg_check_out(out, out != NULL ? out->struct_size : 0u,
                                  sizeof(*out), report);
    if (st != QW_STATUS_OK) return st;
    if (edit == NULL) {
        return qw_pg_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument", "edit must be non-NULL");
    }
#if defined(QW_PDF_SCAN_ENABLED)
    st = qw_pg_dewarp_preview(edit, page_index, out, report);
    if (st != QW_STATUS_OK) memset(out, 0, sizeof(*out));
    return st;
#else
    (void)page_index;
    return qw_pg_not_built(report);
#endif
}

QwStatus qw_pdf_edit_scan_apply_dewarp(
    QwPdfEdit *edit, size_t page_index, QwPdfEditScanApplyInfo *out_info,
    QwPdfEditChange *out_change, QwReport *report) {
    QwStatus st = qw_pg_check_out(out_info,
                                  out_info != NULL ? out_info->struct_size : 0u,
                                  sizeof(*out_info), report);
    if (st != QW_STATUS_OK) return st;
    if (edit == NULL) {
        return qw_pg_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument", "edit must be non-NULL");
    }
#if defined(QW_PDF_SCAN_ENABLED)
    {
        QwPdfEditScanPreview preview;
        memset(&preview, 0, sizeof(preview));
        preview.struct_size = sizeof(preview);
        st = qw_pg_dewarp_preview(edit, page_index, &preview, report);
        if (st == QW_STATUS_OK) {
            st = qw_pg_commit(edit, &preview, out_info, out_change, report);
        }
        qw_pg_preview_destroy(&preview);
        if (st != QW_STATUS_OK) memset(out_info, 0, sizeof(*out_info));
        return st;
    }
#else
    (void)page_index;
    (void)out_change;
    return qw_pg_not_built(report);
#endif
}

QwStatus qw_pdf_edit_scan_preview_crop(
    QwPdfEdit *edit, size_t page_index, uint32_t x, uint32_t y, uint32_t width,
    uint32_t height, QwPdfEditScanPreview *out, QwReport *report) {
    QwStatus st = qw_pg_check_out(out, out != NULL ? out->struct_size : 0u,
                                  sizeof(*out), report);
    if (st != QW_STATUS_OK) return st;
    if (edit == NULL) {
        return qw_pg_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument", "edit must be non-NULL");
    }
#if defined(QW_PDF_SCAN_ENABLED)
    st = qw_pg_crop_preview(edit, page_index, x, y, width, height, out, report);
    if (st != QW_STATUS_OK) memset(out, 0, sizeof(*out));
    return st;
#else
    (void)page_index; (void)x; (void)y; (void)width; (void)height;
    return qw_pg_not_built(report);
#endif
}

QwStatus qw_pdf_edit_scan_apply_crop(
    QwPdfEdit *edit, size_t page_index, uint32_t x, uint32_t y, uint32_t width,
    uint32_t height, QwPdfEditScanApplyInfo *out_info,
    QwPdfEditChange *out_change, QwReport *report) {
    QwStatus st = qw_pg_check_out(out_info,
                                  out_info != NULL ? out_info->struct_size : 0u,
                                  sizeof(*out_info), report);
    if (st != QW_STATUS_OK) return st;
    if (edit == NULL) {
        return qw_pg_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument", "edit must be non-NULL");
    }
#if defined(QW_PDF_SCAN_ENABLED)
    {
        QwPdfEditScanPreview preview;
        memset(&preview, 0, sizeof(preview));
        preview.struct_size = sizeof(preview);
        st = qw_pg_crop_preview(edit, page_index, x, y, width, height, &preview,
                                report);
        if (st == QW_STATUS_OK) {
            st = qw_pg_commit(edit, &preview, out_info, out_change, report);
        }
        qw_pg_preview_destroy(&preview);
        if (st != QW_STATUS_OK) memset(out_info, 0, sizeof(*out_info));
        return st;
    }
#else
    (void)page_index; (void)x; (void)y; (void)width; (void)height;
    (void)out_change;
    return qw_pg_not_built(report);
#endif
}
