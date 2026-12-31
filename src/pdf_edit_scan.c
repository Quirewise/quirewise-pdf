/* M8-ALG3 PDF scan deskew S0: Gray8 detect/preview/apply for one eligible
 * direct image draw.  Compiled with EDIT; ImgProc/Vision call sites are
 * compiled only when QUIREWISE_PDF_BUILD_SCAN=ON (QW_PDF_SCAN_ENABLED).
 * The scan state is intentionally stateless: every preview/apply re-detects
 * from the current immutable editor pixels, and apply commits one ordinary
 * Gray replacement (journal event 11) through the public edit API. */

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf_edit.h"
#include "quirewise/pdf/pdf_model.h"
#include "pdf_edit_internal.h"

#if defined(QW_PDF_SCAN_ENABLED)
#include "quirewise/imgproc/imgproc.h"
#include "quirewise/vision/vision.h"
#endif

static QwStatus qw_ps_fail(QwReport *report, QwStatus status, const char *code,
                           const char *message) {
    if (report != NULL) {
        qw_report_add_error(report, status, code, message);
    }
    return status;
}

static int qw_ps_struct_ok(size_t given, size_t expected) {
    return given == 0u || given == expected;
}

static QwStatus qw_ps_check_out(void *out, size_t given, size_t expected,
                                QwReport *report) {
    if (out == NULL) {
        return qw_ps_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument",
                          "scan output must be non-NULL");
    }
    if (!qw_ps_struct_ok(given, expected)) {
        memset(out, 0, expected);
        return qw_ps_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument",
                          "scan output struct_size is invalid");
    }
    memset(out, 0, expected);
    return QW_STATUS_OK;
}

/* ------------------------------------------------ ALG3 page-box reframe --- */

static double qw_ps_min4(double a, double b, double c, double d) {
    double m = a < b ? a : b;
    m = m < c ? m : c;
    return m < d ? m : d;
}

static double qw_ps_max4(double a, double b, double c, double d) {
    double m = a > b ? a : b;
    m = m > c ? m : c;
    return m > d ? m : d;
}

QW_API QwStatus qw_pdf_edit_scan_reframe_expanded(
    QwPdfEdit *edit, size_t page_index, QwPdfEditScanReframeInfo *out_info,
    QwReport *report) {
    QwPdfEditScanEligibility elig;
    QwPdfEditDraw draw;
    QwPdfDocument *document;
    QwPdfPage *page;
    QwStatus st;
    double ctm[6];
    double placed[4];
    double media[4];
    double crop[4];
    double new_media[4];
    double new_crop[4];
    uint32_t flags = 0u;
    int found_media;
    int found_crop;
    int media_expanded = 0;
    int crop_expanded = 0;
    size_t index;

    st = qw_ps_check_out(out_info,
                         out_info != NULL ? out_info->struct_size : 0u,
                         sizeof(*out_info), report);
    if (st != QW_STATUS_OK) {
        return st;
    }
    out_info->reason = "scan.invalid";
    if (edit == NULL) {
        memset(out_info, 0, sizeof(*out_info));
        return qw_ps_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument", "edit must be non-NULL");
    }
    memset(&elig, 0, sizeof(elig));
    elig.struct_size = sizeof(elig);
    st = qw_pdf_edit_scan_eligibility(edit, page_index, &elig, report);
    if (st != QW_STATUS_OK) {
        memset(out_info, 0, sizeof(*out_info));
        return st;
    }
    if (!elig.eligible) {
        memset(out_info, 0, sizeof(*out_info));
        return qw_ps_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                          "pdf/scan_not_eligible",
                          "page does not satisfy the PDF scan eligibility "
                          "policy");
    }
    memset(&draw, 0, sizeof(draw));
    st = qw_pdf_edit_find_draw(edit, elig.draw_instance_id, &draw);
    if (st != QW_STATUS_OK) {
        memset(out_info, 0, sizeof(*out_info));
        return qw_ps_fail(report, st, "pdf/edit_not_found",
                          "scan draw disappeared before reframe");
    }
    document = edit->document;
    page = &document->pages[page_index];
    found_media = qw_pe_read_inherited_box(document, page->dict, "MediaBox",
                                           media);
    if (found_media < 0) {
        memset(out_info, 0, sizeof(*out_info));
        return qw_ps_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                          "pdf/scan_page_box_unsupported",
                          "the page /MediaBox is not a four-number array");
    }
    if (found_media == 0) {
        media[0] = page->media_x0;
        media[1] = page->media_y0;
        media[2] = page->media_x1;
        media[3] = page->media_y1;
    }
    found_crop = qw_pe_read_inherited_box(document, page->dict, "CropBox",
                                          crop);
    if (found_crop < 0) {
        memset(out_info, 0, sizeof(*out_info));
        return qw_ps_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                          "pdf/scan_page_box_unsupported",
                          "the page /CropBox is not a four-number array");
    }
    if (found_crop == 0) {
        memcpy(crop, media, sizeof(crop));
    }
    memset(ctm, 0, sizeof(ctm));
    st = qw_pe_ctm_at_draw(edit, &draw, ctm, report);
    if (st != QW_STATUS_OK) {
        memset(out_info, 0, sizeof(*out_info));
        return st;
    }
    {
        /* The draw paints the image unit square through the full CTM. */
        double x0 = ctm[4];
        double y0 = ctm[5];
        double x1 = ctm[0] + ctm[4];
        double y1 = ctm[1] + ctm[5];
        double x2 = ctm[0] + ctm[2] + ctm[4];
        double y2 = ctm[1] + ctm[3] + ctm[5];
        double x3 = ctm[2] + ctm[4];
        double y3 = ctm[3] + ctm[5];
        placed[0] = qw_ps_min4(x0, x1, x2, x3);
        placed[1] = qw_ps_min4(y0, y1, y2, y3);
        placed[2] = qw_ps_max4(x0, x1, x2, x3);
        placed[3] = qw_ps_max4(y0, y1, y2, y3);
        for (index = 0u; index < 4u; index++) {
            if (!isfinite(placed[index])) {
                memset(out_info, 0, sizeof(*out_info));
                return qw_ps_fail(report, QW_STATUS_ERR_INTERNAL,
                                  "pdf/scan_ctm_invalid",
                                  "the draw CTM produced a non-finite placed "
                                  "rectangle");
            }
        }
    }
    new_media[0] = media[0] < placed[0] ? media[0] : placed[0];
    new_media[1] = media[1] < placed[1] ? media[1] : placed[1];
    new_media[2] = media[2] > placed[2] ? media[2] : placed[2];
    new_media[3] = media[3] > placed[3] ? media[3] : placed[3];
    new_crop[0] = crop[0] < placed[0] ? crop[0] : placed[0];
    new_crop[1] = crop[1] < placed[1] ? crop[1] : placed[1];
    new_crop[2] = crop[2] > placed[2] ? crop[2] : placed[2];
    new_crop[3] = crop[3] > placed[3] ? crop[3] : placed[3];
    for (index = 0u; index < 4u; index++) {
        if (new_media[index] != media[index]) {
            media_expanded = 1;
        }
        if (found_crop && new_crop[index] != crop[index]) {
            crop_expanded = 1;
        }
    }
    if (media_expanded || crop_expanded) {
        if (media_expanded) {
            flags |= 1u;
        }
        if (found_crop) {
            /* Materialise an explicit or inherited CropBox so the written
             * page keeps it; without a CropBox the default follows MediaBox. */
            flags |= 2u;
        }
    }
    if (flags != 0u) {
        st = qw_pe_apply_page_boxes(edit, page_index, new_media, new_crop,
                                    flags, report);
        if (st != QW_STATUS_OK) {
            memset(out_info, 0, sizeof(*out_info));
            return st;
        }
    }
    out_info->placed_x0 = placed[0];
    out_info->placed_y0 = placed[1];
    out_info->placed_x1 = placed[2];
    out_info->placed_y1 = placed[3];
    for (index = 0u; index < 4u; index++) {
        out_info->media_box[index] = media[index];
        out_info->crop_box[index] = crop[index];
        out_info->new_media_box[index] = new_media[index];
        out_info->new_crop_box[index] = new_crop[index];
    }
    out_info->media_expanded = media_expanded;
    out_info->crop_expanded = crop_expanded;
    out_info->crop_written = (flags & 2u) != 0u ? 1 : 0;
    out_info->reason = flags != 0u ? "scan.reframe_ready"
                                    : "scan.reframe_unchanged";
    return QW_STATUS_OK;
}

void qw_pdf_edit_scan_preview_destroy(QwPdfEditScanPreview *preview) {
    if (preview == NULL) return;
    if (preview->pixels != NULL) {
        free(preview->pixels);
    }
    memset(preview, 0, sizeof(*preview));
}

#if defined(QW_PDF_SCAN_ENABLED)

static QwStatus qw_ps_from_qwi(int status) {
    switch (status) {
        case QWI_OK:
            return QW_STATUS_OK;
        case QWI_ERR_INVALID_ARGUMENT:
        case QWI_ERR_NONFINITE:
            return QW_STATUS_ERR_INVALID_ARGUMENT;
        case QWI_ERR_OUT_OF_MEMORY:
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        case QWI_ERR_UNSUPPORTED:
            return QW_STATUS_ERR_UNSUPPORTED;
        case QWI_ERR_RESOURCE_LIMIT:
        case QWI_ERR_OVERFLOW:
            return QW_STATUS_ERR_RESOURCE_LIMIT;
        case QWI_ERR_CANCELLED:
            return QW_STATUS_ERR_CANCELLED;
        default:
            return QW_STATUS_ERR_INTERNAL;
    }
}

static QwStatus qw_ps_lower_fail(QwReport *report, int qwi_status,
                                 const char *what) {
    QwStatus mapped = qw_ps_from_qwi(qwi_status);
    const char *code;
    if (mapped == QW_STATUS_ERR_RESOURCE_LIMIT) {
        code = "pdf/scan_resource_limit";
    } else if (mapped == QW_STATUS_ERR_CANCELLED) {
        code = "pdf/scan_cancelled";
    } else if (mapped == QW_STATUS_ERR_OUT_OF_MEMORY) {
        code = "internal/out_of_memory";
    } else if (mapped == QW_STATUS_ERR_UNSUPPORTED) {
        code = "pdf/scan_unsupported";
    } else if (mapped == QW_STATUS_ERR_INVALID_ARGUMENT) {
        code = "pdf/edit_invalid_argument";
    } else {
        code = "pdf/scan_lower_failure";
    }
    return qw_ps_fail(report, mapped, code, what);
}

static int qw_ps_draw_supported(const QwPdfEditDraw *draw) {
    return draw->width != 0u && draw->height != 0u &&
           (draw->components == 1 || draw->components == 3);
}

static QwStatus qw_ps_detect_impl(QwPdfEdit *edit, size_t page_index,
                                  QwPdfEditScanDetection *out,
                                  QwReport *report) {
    QwPdfEditScanEligibility elig;
    QwPdfEditDraw draw;
    QwStatus st;
    const uint8_t *pixels = NULL;
    size_t pixel_size = 0u;
    uint64_t expected;
    QwiView view;
    QwiOptions options;
    QwvSkewParams params;
    QwvSkewResult result;
    QwvDiagnostic diagnostic;
    uint8_t *proxy = NULL;
    int vs;

    memset(&elig, 0, sizeof(elig));
    elig.struct_size = sizeof(elig);
    st = qw_pdf_edit_scan_eligibility(edit, page_index, &elig, report);
    if (st != QW_STATUS_OK) {
        return st;
    }
    if (!elig.eligible) {
        out->eligible = 0;
        out->draw_instance_id = 0u;
        out->reason = elig.reason != NULL ? elig.reason : "scan.not_eligible";
        return QW_STATUS_OK;
    }
    out->eligible = 1;
    out->draw_instance_id = elig.draw_instance_id;

    memset(&draw, 0, sizeof(draw));
    st = qw_pdf_edit_find_draw(edit, elig.draw_instance_id, &draw);
    if (st != QW_STATUS_OK) {
        return qw_ps_fail(report, st, "pdf/edit_not_found",
                          "scan draw disappeared after eligibility");
    }
    if (!qw_ps_draw_supported(&draw)) {
        return qw_ps_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                          "pdf/scan_color_unsupported",
                          "PDF scan supports only 8-bit DeviceGray and "
                          "DeviceRGB draws");
    }
    expected = (uint64_t)draw.width * (uint64_t)draw.height *
               (uint64_t)draw.components;
    if (expected > (uint64_t)SIZE_MAX) {
        return qw_ps_fail(report, QW_STATUS_ERR_RESOURCE_LIMIT,
                          "pdf/scan_resource_limit",
                          "scan draw pixel count does not fit in size_t");
    }
    st = qw_pdf_edit_read_pixels(edit, elig.draw_instance_id, &pixels,
                                 &pixel_size, report);
    if (st != QW_STATUS_OK) {
        return st;
    }
    if (pixels == NULL || pixel_size != (size_t)expected) {
        return qw_ps_fail(report, QW_STATUS_ERR_INTERNAL,
                          "pdf/scan_decode_mismatch",
                          "scan draw produced an unexpected byte count");
    }

    out->width = draw.width;
    out->height = draw.height;
    if (draw.components == 3) {
        size_t count = (size_t)draw.width * (size_t)draw.height;
        size_t index;
        proxy = (uint8_t *)malloc(count);
        if (proxy == NULL) {
            return qw_ps_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                              "internal/out_of_memory",
                              "cannot allocate the scan luminance proxy");
        }
        for (index = 0u; index < count; index++) {
            proxy[index] = (uint8_t)(
                (77u * pixels[index * 3u + 0u] +
                 150u * pixels[index * 3u + 1u] +
                 29u * pixels[index * 3u + 2u] + 128u) >> 8);
        }
    }
    if (qwimg_view_init(&view, (void *)(proxy != NULL ? proxy : pixels),
                        draw.width, draw.height, 1u, QWI_TYPE_U8,
                        QWI_ALPHA_NONE, 0u) != QWI_OK) {
        free(proxy);
        return qw_ps_fail(report, QW_STATUS_ERR_INTERNAL,
                          "pdf/scan_view_failed",
                          "cannot build a Gray view for Vision skew estimation");
    }
    qwimg_options_init(&options);
    qwv_skew_params_init(&params);
    qwv_diagnostic_init(&diagnostic);
    memset(&result, 0, sizeof(result));
    vs = qwv_estimate_skew(&view, &params, &result, &options, &diagnostic);
    free(proxy);
    if (vs != QWV_OK) {
        return qw_ps_lower_fail(report, vs,
                                "Vision skew estimation failed for the scan draw");
    }
    out->detection_state = (uint32_t)result.state;
    out->baseline_angle_degrees = result.baseline_angle_degrees;
    out->correction_angle_degrees = result.correction_angle_degrees;
    out->confidence = result.confidence;
    out->ink_pixels = result.ink_pixels;
    if (result.state == QWV_DETECTION_FOUND) {
        out->detected = 1;
        out->reason = "scan.detected";
    } else if (result.state == QWV_DETECTION_LOW_CONFIDENCE) {
        out->detected = 0;
        out->reason = "scan.low_confidence";
    } else {
        out->detected = 0;
        out->reason = "scan.not_detected";
    }
    return QW_STATUS_OK;
}

static QwStatus qw_ps_preview_impl(QwPdfEdit *edit, size_t page_index,
                                   QwPdfEditScanPreview *out,
                                   QwReport *report, int expanded) {
    QwPdfEditScanDetection detection;
    QwPdfEditDraw draw;
    QwStatus st;
    const uint8_t *pixels = NULL;
    size_t pixel_size = 0u;
    uint64_t expected;
    uint8_t *rotated = NULL;
    uint8_t *preview_pixels = NULL;
    uint32_t rw = 0u;
    uint32_t rh = 0u;
    double angle;
    QwiOptions options;
    QwiDiagnostic diagnostic;
    int qs;
    int components;

    memset(&detection, 0, sizeof(detection));
    detection.struct_size = sizeof(detection);
    st = qw_ps_detect_impl(edit, page_index, &detection, report);
    if (st != QW_STATUS_OK) {
        return st;
    }
    if (!detection.eligible) {
        return qw_ps_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                          "pdf/scan_not_eligible",
                          "page does not satisfy the PDF scan eligibility policy");
    }
    if (!detection.detected) {
        if (detection.detection_state == 1u) {
            return qw_ps_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                              "pdf/scan_low_confidence",
                              "Vision skew confidence is below the gate");
        }
        return qw_ps_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                          "pdf/scan_not_detected",
                          "Vision did not detect a skew angle");
    }
    memset(&draw, 0, sizeof(draw));
    st = qw_pdf_edit_find_draw(edit, detection.draw_instance_id, &draw);
    if (st != QW_STATUS_OK) {
        return qw_ps_fail(report, st, "pdf/edit_not_found",
                          "scan draw disappeared before preview");
    }
    if (!qw_ps_draw_supported(&draw)) {
        return qw_ps_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                          "pdf/scan_color_unsupported",
                          "PDF scan supports only 8-bit DeviceGray and "
                          "DeviceRGB draws");
    }
    components = draw.components;
    expected = (uint64_t)draw.width * (uint64_t)draw.height *
               (uint64_t)components;
    if (expected > (uint64_t)SIZE_MAX) {
        return qw_ps_fail(report, QW_STATUS_ERR_RESOURCE_LIMIT,
                          "pdf/scan_resource_limit",
                          "scan draw pixel count does not fit in size_t");
    }
    st = qw_pdf_edit_read_pixels(edit, detection.draw_instance_id, &pixels,
                                 &pixel_size, report);
    if (st != QW_STATUS_OK) {
        return st;
    }
    if (pixels == NULL || pixel_size != (size_t)expected) {
        return qw_ps_fail(report, QW_STATUS_ERR_INTERNAL,
                          "pdf/scan_decode_mismatch",
                          "scan draw produced an unexpected byte count");
    }
    angle = detection.correction_angle_degrees;
    if (!isfinite(angle)) {
        return qw_ps_fail(report, QW_STATUS_ERR_INTERNAL,
                          "pdf/scan_angle_invalid",
                          "Vision returned a non-finite correction angle");
    }

    if (fabs(angle) < 1e-12) {
        rw = draw.width;
        rh = draw.height;
        preview_pixels = (uint8_t *)malloc((size_t)expected);
        if (preview_pixels == NULL) {
            return qw_ps_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                              "internal/out_of_memory",
                              "cannot allocate scan preview pixels");
        }
        memcpy(preview_pixels, pixels, (size_t)expected);
    } else {
        uint64_t rotated_bytes;
        QwiScanRotateParams rotate_params;
        QwiRect crop_rect;
        uint32_t crop_x;
        uint32_t crop_y;

        qs = (int)qwimg_scan_rotate_bounds(draw.width, draw.height, angle, &rw,
                                           &rh);
        if (qs != QWI_OK) {
            return qw_ps_lower_fail(report, qs,
                                    "ImgProc scan rotation bounds failed");
        }
        if (rw == 0u || rh == 0u || rw > 32768u || rh > 32768u) {
            return qw_ps_fail(report, QW_STATUS_ERR_RESOURCE_LIMIT,
                              "pdf/scan_resource_limit",
                              "rotated scan canvas dimensions are out of range");
        }
        rotated_bytes = (uint64_t)rw * (uint64_t)rh * (uint64_t)components;
        if (rotated_bytes > (uint64_t)SIZE_MAX) {
            return qw_ps_fail(report, QW_STATUS_ERR_RESOURCE_LIMIT,
                              "pdf/scan_resource_limit",
                              "rotated scan canvas does not fit in size_t");
        }
        rotated = (uint8_t *)malloc((size_t)rotated_bytes);
        if (rotated == NULL) {
            return qw_ps_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                              "internal/out_of_memory",
                              "cannot allocate rotated scan preview buffer");
        }
        if (!expanded) {
            preview_pixels = (uint8_t *)malloc((size_t)expected);
            if (preview_pixels == NULL) {
                free(rotated);
                return qw_ps_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                                  "internal/out_of_memory",
                                  "cannot allocate rotated scan preview buffers");
            }
        }
        crop_x = (rw - draw.width) / 2u;
        crop_y = (rh - draw.height) / 2u;
        crop_rect.x = crop_x;
        crop_rect.y = crop_y;
        crop_rect.width = draw.width;
        crop_rect.height = draw.height;
        qwimg_scan_rotate_params_init(&rotate_params);
        rotate_params.angle_degrees = angle;
        rotate_params.mode = QWI_SAMPLE_BILINEAR;
        rotate_params.coordinates = QWI_SCAN_COORDS_CONTINUOUS;
        rotate_params.fill_value = 255u;
        qs = QWI_OK;
        if (components == 1) {
            QwiView src_view;
            QwiView out_view;
            if (qwimg_view_init(&src_view, (void *)pixels, draw.width,
                                draw.height, 1u, QWI_TYPE_U8, QWI_ALPHA_NONE,
                                0u) != QWI_OK ||
                qwimg_view_init(&out_view, rotated, rw, rh, 1u, QWI_TYPE_U8,
                                QWI_ALPHA_NONE, 0u) != QWI_OK) {
                qs = QWI_ERR_INTERNAL;
            } else {
                qwimg_options_init(&options);
                qwimg_diagnostic_init(&diagnostic);
                qs = (int)qwimg_scan_rotate_u8(&src_view, &out_view,
                                               &rotate_params, &options,
                                               &diagnostic);
            }
            if (qs == QWI_OK) {
                if (expanded) {
                    preview_pixels = rotated;
                    rotated = NULL;
                } else {
                    QwiView rotated_view;
                    QwiView crop_view;
                    if (qwimg_view_init(&rotated_view, rotated, rw, rh, 1u,
                                        QWI_TYPE_U8, QWI_ALPHA_NONE,
                                        0u) != QWI_OK ||
                        qwimg_view_init(&crop_view, preview_pixels, draw.width,
                                        draw.height, 1u, QWI_TYPE_U8,
                                        QWI_ALPHA_NONE, 0u) != QWI_OK) {
                        qs = QWI_ERR_INTERNAL;
                    } else {
                        qwimg_diagnostic_init(&diagnostic);
                        qs = (int)qwimg_crop(&rotated_view, &crop_view,
                                             &crop_rect, &options, &diagnostic);
                    }
                }
            }
        } else {
            size_t count = (size_t)draw.width * (size_t)draw.height;
            size_t rcount = (size_t)rw * (size_t)rh;
            uint8_t *plane_src = (uint8_t *)malloc(count);
            uint8_t *plane_dst = (uint8_t *)malloc(rcount);
            uint8_t *plane_crop = expanded ? NULL : (uint8_t *)malloc(count);
            int channel;
            if (plane_src == NULL || plane_dst == NULL ||
                (!expanded && plane_crop == NULL)) {
                free(plane_src);
                free(plane_dst);
                free(plane_crop);
                free(rotated);
                free(preview_pixels);
                return qw_ps_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                                  "internal/out_of_memory",
                                  "cannot allocate RGB scan rotation planes");
            }
            for (channel = 0; channel < 3 && qs == QWI_OK; channel++) {
                size_t index;
                QwiView src_view;
                QwiView out_view;
                for (index = 0u; index < count; index++) {
                    plane_src[index] = pixels[index * 3u + (size_t)channel];
                }
                if (qwimg_view_init(&src_view, plane_src, draw.width,
                                    draw.height, 1u, QWI_TYPE_U8,
                                    QWI_ALPHA_NONE, 0u) != QWI_OK ||
                    qwimg_view_init(&out_view, plane_dst, rw, rh, 1u,
                                    QWI_TYPE_U8, QWI_ALPHA_NONE,
                                    0u) != QWI_OK) {
                    qs = QWI_ERR_INTERNAL;
                    break;
                }
                qwimg_options_init(&options);
                qwimg_diagnostic_init(&diagnostic);
                qs = (int)qwimg_scan_rotate_u8(&src_view, &out_view,
                                               &rotate_params, &options,
                                               &diagnostic);
                if (qs != QWI_OK) {
                    break;
                }
                if (expanded) {
                    for (index = 0u; index < rcount; index++) {
                        rotated[index * 3u + (size_t)channel] =
                            plane_dst[index];
                    }
                } else {
                    QwiView rotated_view;
                    QwiView crop_view;
                    if (qwimg_view_init(&rotated_view, plane_dst, rw, rh, 1u,
                                        QWI_TYPE_U8, QWI_ALPHA_NONE,
                                        0u) != QWI_OK ||
                        qwimg_view_init(&crop_view, plane_crop, draw.width,
                                        draw.height, 1u, QWI_TYPE_U8,
                                        QWI_ALPHA_NONE, 0u) != QWI_OK) {
                        qs = QWI_ERR_INTERNAL;
                        break;
                    }
                    qwimg_diagnostic_init(&diagnostic);
                    qs = (int)qwimg_crop(&rotated_view, &crop_view, &crop_rect,
                                         &options, &diagnostic);
                    if (qs != QWI_OK) {
                        break;
                    }
                    for (index = 0u; index < count; index++) {
                        preview_pixels[index * 3u + (size_t)channel] =
                            plane_crop[index];
                    }
                }
            }
            free(plane_src);
            free(plane_dst);
            free(plane_crop);
            if (qs == QWI_OK && expanded) {
                preview_pixels = rotated;
                rotated = NULL;
            }
        }
        free(rotated);
        rotated = NULL;
        if (qs != QWI_OK) {
            free(preview_pixels);
            return qw_ps_lower_fail(report, qs,
                                    "ImgProc scan rotation or crop failed");
        }
    }

    out->detection_state = detection.detection_state;
    out->baseline_angle_degrees = detection.baseline_angle_degrees;
    out->correction_angle_degrees = detection.correction_angle_degrees;
    out->confidence = detection.confidence;
    out->ink_pixels = detection.ink_pixels;
    out->draw_instance_id = detection.draw_instance_id;
    out->source_width = draw.width;
    out->source_height = draw.height;
    out->rotated_width = rw;
    out->rotated_height = rh;
    out->crop_x = expanded ? 0u : (rw - draw.width) / 2u;
    out->crop_y = expanded ? 0u : (rh - draw.height) / 2u;
    out->width = expanded ? rw : draw.width;
    out->height = expanded ? rh : draw.height;
    out->pixels = preview_pixels;
    out->pixels_size = (size_t)out->width * (size_t)out->height *
                       (size_t)components;
    out->reason = expanded ? "scan.preview_expanded_ready"
                           : "scan.preview_ready";
    return QW_STATUS_OK;
}

#else /* !QW_PDF_SCAN_ENABLED */

static QwStatus qw_ps_not_built(QwReport *report) {
    return qw_ps_fail(report, QW_STATUS_ERR_UNSUPPORTED, "pdf/scan_not_built",
                      "PDF scan deskew is not built (QUIREWISE_PDF_BUILD_SCAN=OFF)");
}

#endif

QW_API QwStatus qw_pdf_edit_scan_detect(QwPdfEdit *edit, size_t page_index,
                                        QwPdfEditScanDetection *out,
                                        QwReport *report) {
    QwStatus st = qw_ps_check_out(out, out != NULL ? out->struct_size : 0u,
                                  sizeof(*out), report);
    if (st != QW_STATUS_OK) return st;
    if (edit == NULL) {
        return qw_ps_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument", "edit must be non-NULL");
    }
#if defined(QW_PDF_SCAN_ENABLED)
    st = qw_ps_detect_impl(edit, page_index, out, report);
    if (st != QW_STATUS_OK) memset(out, 0, sizeof(*out));
    return st;
#else
    (void)page_index;
    return qw_ps_not_built(report);
#endif
}

QW_API QwStatus qw_pdf_edit_scan_preview_expanded(
    QwPdfEdit *edit, size_t page_index, QwPdfEditScanPreview *out,
    QwReport *report) {
    QwStatus st = qw_ps_check_out(out, out != NULL ? out->struct_size : 0u,
                                  sizeof(*out), report);
    if (st != QW_STATUS_OK) return st;
    if (edit == NULL) {
        return qw_ps_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument", "edit must be non-NULL");
    }
#if defined(QW_PDF_SCAN_ENABLED)
    st = qw_ps_preview_impl(edit, page_index, out, report, 1);
    if (st != QW_STATUS_OK) memset(out, 0, sizeof(*out));
    return st;
#else
    (void)page_index;
    return qw_ps_not_built(report);
#endif
}

QW_API QwStatus qw_pdf_edit_scan_apply_expanded(
    QwPdfEdit *edit, size_t page_index, QwPdfEditScanApplyInfo *out_info,
    QwPdfEditChange *out_change, QwReport *report) {
    QwStatus st = qw_ps_check_out(out_info,
                                  out_info != NULL ? out_info->struct_size : 0u,
                                  sizeof(*out_info), report);
    if (st != QW_STATUS_OK) return st;
    if (edit == NULL) {
        return qw_ps_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument", "edit must be non-NULL");
    }
#if defined(QW_PDF_SCAN_ENABLED)
    {
        QwPdfEditScanPreview preview;
        QwPdfEditGray8Alpha gray;
        QwPdfEditChange change;
        memset(&preview, 0, sizeof(preview));
        preview.struct_size = sizeof(preview);
        st = qw_ps_preview_impl(edit, page_index, &preview, report, 1);
        if (st != QW_STATUS_OK) {
            memset(out_info, 0, sizeof(*out_info));
            return st;
        }
        memset(&change, 0, sizeof(change));
        if (preview.pixels_size ==
            (size_t)preview.width * (size_t)preview.height * 3u) {
            QwPdfEditImage8 image8;
            memset(&image8, 0, sizeof(image8));
            image8.struct_size = sizeof(image8);
            image8.width = preview.width;
            image8.height = preview.height;
            image8.components = 3;
            image8.samples = preview.pixels;
            image8.samples_size = preview.pixels_size;
            image8.encoding = QW_PDF_EDIT_IMAGE_ENCODING_LOSSLESS;
            st = qw_pdf_edit_replace_draw_image8(
                edit, preview.draw_instance_id, &image8, &change, report);
        } else {
            memset(&gray, 0, sizeof(gray));
            gray.width = preview.width;
            gray.height = preview.height;
            gray.gray = preview.pixels;
            gray.gray_size = preview.pixels_size;
            st = qw_pdf_edit_replace_draw_gray8_alpha_resized(
                edit, preview.draw_instance_id, &gray, &change, report);
        }
        if (st != QW_STATUS_OK) {
            qw_pdf_edit_scan_preview_destroy(&preview);
            memset(out_info, 0, sizeof(*out_info));
            return st;
        }
        if (out_change != NULL) *out_change = change;
        out_info->detection_state = preview.detection_state;
        out_info->baseline_angle_degrees = preview.baseline_angle_degrees;
        out_info->correction_angle_degrees =
            preview.correction_angle_degrees;
        out_info->confidence = preview.confidence;
        out_info->ink_pixels = preview.ink_pixels;
        out_info->draw_instance_id = preview.draw_instance_id;
        out_info->width = preview.width;
        out_info->height = preview.height;
        qw_pdf_edit_scan_preview_destroy(&preview);
        return QW_STATUS_OK;
    }
#else
    (void)page_index;
    (void)out_change;
    return qw_ps_not_built(report);
#endif
}

QW_API QwStatus qw_pdf_edit_scan_preview(QwPdfEdit *edit, size_t page_index,
                                         QwPdfEditScanPreview *out,
                                         QwReport *report) {
    QwStatus st = qw_ps_check_out(out, out != NULL ? out->struct_size : 0u,
                                  sizeof(*out), report);
    if (st != QW_STATUS_OK) return st;
    if (edit == NULL) {
        return qw_ps_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument", "edit must be non-NULL");
    }
#if defined(QW_PDF_SCAN_ENABLED)
    st = qw_ps_preview_impl(edit, page_index, out, report, 0);
    if (st != QW_STATUS_OK) memset(out, 0, sizeof(*out));
    return st;
#else
    (void)page_index;
    return qw_ps_not_built(report);
#endif
}

QW_API QwStatus qw_pdf_edit_scan_apply(QwPdfEdit *edit, size_t page_index,
                                       QwPdfEditScanApplyInfo *out_info,
                                       QwPdfEditChange *out_change,
                                       QwReport *report) {
    QwStatus st = qw_ps_check_out(out_info,
                                  out_info != NULL ? out_info->struct_size : 0u,
                                  sizeof(*out_info), report);
    if (st != QW_STATUS_OK) return st;
    if (edit == NULL) {
        return qw_ps_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument", "edit must be non-NULL");
    }
#if defined(QW_PDF_SCAN_ENABLED)
    {
        QwPdfEditScanPreview preview;
        QwPdfEditGray8Alpha gray;
        QwPdfEditChange change;
        memset(&preview, 0, sizeof(preview));
        preview.struct_size = sizeof(preview);
        st = qw_ps_preview_impl(edit, page_index, &preview, report, 0);
        if (st != QW_STATUS_OK) {
            memset(out_info, 0, sizeof(*out_info));
            return st;
        }
        memset(&change, 0, sizeof(change));
        if (preview.pixels_size ==
            (size_t)preview.width * (size_t)preview.height * 3u) {
            QwPdfEditImage8 image8;
            memset(&image8, 0, sizeof(image8));
            image8.struct_size = sizeof(image8);
            image8.width = preview.width;
            image8.height = preview.height;
            image8.components = 3;
            image8.samples = preview.pixels;
            image8.samples_size = preview.pixels_size;
            image8.encoding = QW_PDF_EDIT_IMAGE_ENCODING_LOSSLESS;
            st = qw_pdf_edit_replace_draw_image8(
                edit, preview.draw_instance_id, &image8, &change, report);
        } else {
            memset(&gray, 0, sizeof(gray));
            gray.width = preview.width;
            gray.height = preview.height;
            gray.gray = preview.pixels;
            gray.gray_size = preview.pixels_size;
            st = qw_pdf_edit_replace_draw_gray8_alpha(
                edit, preview.draw_instance_id, &gray, &change, report);
        }
        if (st != QW_STATUS_OK) {
            qw_pdf_edit_scan_preview_destroy(&preview);
            memset(out_info, 0, sizeof(*out_info));
            return st;
        }
        if (out_change != NULL) *out_change = change;
        out_info->detection_state = preview.detection_state;
        out_info->baseline_angle_degrees = preview.baseline_angle_degrees;
        out_info->correction_angle_degrees = preview.correction_angle_degrees;
        out_info->confidence = preview.confidence;
        out_info->ink_pixels = preview.ink_pixels;
        out_info->draw_instance_id = preview.draw_instance_id;
        out_info->width = preview.width;
        out_info->height = preview.height;
        qw_pdf_edit_scan_preview_destroy(&preview);
        return QW_STATUS_OK;
    }
#else
    (void)page_index;
    (void)out_change;
    return qw_ps_not_built(report);
#endif
}
