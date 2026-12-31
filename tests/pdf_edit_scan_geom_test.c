/* ALG3 capture correction: document-quad perspective, column dewarp and
 * arbitrary rectangle crop on eligible Gray/RGB scan pages; strict FOUND gate,
 * rejection without mutation, undo/readback. */
#include "quirewise/pdf/pdf_edit.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef QW_SCAN_GEOM_QUAD_GRAY
#  define QW_SCAN_GEOM_QUAD_GRAY "tests/fixtures/edit/scan-quad-gray.pdf"
#endif
#ifndef QW_SCAN_GEOM_QUAD_RGB
#  define QW_SCAN_GEOM_QUAD_RGB "tests/fixtures/edit/scan-quad-rgb.pdf"
#endif
#ifndef QW_SCAN_GEOM_DEWARP_GRAY
#  define QW_SCAN_GEOM_DEWARP_GRAY "tests/fixtures/edit/scan-dewarp-gray.pdf"
#endif
#ifndef QW_SCAN_GEOM_DEWARP_RGB
#  define QW_SCAN_GEOM_DEWARP_RGB "tests/fixtures/edit/scan-dewarp-rgb.pdf"
#endif
#ifndef QW_SCAN_GEOM_SKEW_GRAY
#  define QW_SCAN_GEOM_SKEW_GRAY "tests/fixtures/edit/scan-skew-gray.pdf"
#endif
#ifndef QW_SCAN_GEOM_SKEW_RGB
#  define QW_SCAN_GEOM_SKEW_RGB "tests/fixtures/edit/scan-skew-rgb.pdf"
#endif
#ifndef QW_SCAN_GEOM_RGB_GRAY
#  define QW_SCAN_GEOM_RGB_GRAY "tests/fixtures/edit/rgb-and-gray.pdf"
#endif

static int failures;
#define CHECK(c, m) do { if (!(c)) { failures++; fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, m); } } while (0)

static int read_file(const char *path, uint8_t **out_data, size_t *out_size)
{
    FILE *file = fopen(path, "rb");
    long length;
    uint8_t *data;
    *out_data = NULL;
    *out_size = 0u;
    if (file == NULL) return 0;
    if (fseek(file, 0L, SEEK_END) != 0) { fclose(file); return 0; }
    length = ftell(file);
    if (length < 0 || fseek(file, 0L, SEEK_SET) != 0) { fclose(file); return 0; }
    data = (uint8_t *)malloc((size_t)length != 0u ? (size_t)length : 1u);
    if (data == NULL) { fclose(file); return 0; }
    if ((size_t)length != 0u &&
        fread(data, 1u, (size_t)length, file) != (size_t)length) {
        free(data); fclose(file); return 0;
    }
    fclose(file);
    *out_data = data;
    *out_size = (size_t)length;
    return 1;
}

static QwPdfEdit *open_edit(const uint8_t *data, size_t size)
{
    QwReport *report = qw_report_create();
    QwPdfEdit *edit = NULL;
    qw_pdf_edit_open(data, size, NULL, report, &edit);
    qw_report_destroy(report);
    return edit;
}

static int write_pdf(QwPdfEdit *edit, uint8_t **out_data, size_t *out_size)
{
    QwReport *report = qw_report_create();
    QwBuffer buffer;
    QwSink sink;
    QwStatus st;
    uint8_t *copy = NULL;
    *out_data = NULL;
    *out_size = 0u;
    qw_buffer_init(&buffer);
    memset(&sink, 0, sizeof(sink));
    if (qw_sink_memory(&buffer, &sink) != QW_STATUS_OK) {
        qw_report_destroy(report);
        return 0;
    }
    st = qw_pdf_edit_write(edit, &sink, report);
    (void)qw_sink_close(&sink);
    if (st == QW_STATUS_OK && !qw_report_failed(report) && buffer.size > 0u) {
        copy = (uint8_t *)malloc(buffer.size);
        if (copy != NULL) {
            memcpy(copy, buffer.data, buffer.size);
            *out_data = copy;
            *out_size = buffer.size;
        }
    }
    qw_buffer_free(&buffer);
    qw_report_destroy(report);
    return copy != NULL;
}

static int all_zero(const void *data, size_t size)
{
    const uint8_t *bytes = (const uint8_t *)data;
    size_t i;
    for (i = 0u; i < size; i++) {
        if (bytes[i] != 0u) return 0;
    }
    return 1;
}

static int bytes_equal(const uint8_t *a, size_t as, const uint8_t *b, size_t bs)
{
    return as == bs && (as == 0u || memcmp(a, b, as) == 0);
}

static const char *report_code(QwReport *report)
{
    const QwError *error = report != NULL ? qw_report_error(report) : NULL;
    return error != NULL && error->code[0] != '\0' ? error->code : "";
}

static int history_equal(const QwPdfEdit *edit, const QwPdfEditHistoryInfo *h)
{
    QwPdfEditHistoryInfo now;
    return qw_pdf_edit_history_info(edit, &now) == QW_STATUS_OK &&
           memcmp(h, &now, sizeof(now)) == 0;
}

static void test_quad(const char *path, int components)
{
    uint8_t *input = NULL, *baseline = NULL, *written = NULL, *undone = NULL;
    size_t input_size = 0u, baseline_size = 0u, written_size = 0u, undone_size = 0u;
    QwPdfEdit *edit;
    QwPdfEditDraw draw, after;
    QwPdfEditScanQuadInfo quad;
    QwPdfEditScanPreview preview;
    QwPdfEditScanApplyInfo info;
    QwPdfEditChange change;
    QwPdfEditHistoryInfo h0, h1;
    const uint8_t *pixels = NULL;
    size_t pixel_size = 0u, i;
    char label[96];

    snprintf(label, sizeof(label), "quad %d-component", components);
    CHECK(read_file(path, &input, &input_size), label);
    edit = open_edit(input, input_size);
    CHECK(edit != NULL, "open quad fixture");
    if (edit == NULL) { free(input); return; }
    memset(&draw, 0, sizeof(draw));
    CHECK(qw_pdf_edit_draw_at(edit, 0u, &draw) == QW_STATUS_OK &&
              draw.editable == 1 && draw.components == components &&
              draw.width == 260u && draw.height == 220u,
          "quad fixture draw is editable 260x220");
    CHECK(qw_pdf_edit_history_info(edit, &h0) == QW_STATUS_OK &&
              write_pdf(edit, &baseline, &baseline_size),
          "quad baseline");

    memset(&quad, 0xA5, sizeof(quad));
    quad.struct_size = sizeof(quad);
    CHECK(qw_pdf_edit_scan_detect_quad(edit, 0u, &quad, NULL) ==
              QW_STATUS_OK,
          "quad detect succeeds");
    CHECK(quad.eligible == 1 && quad.detected == 1 &&
              quad.detection_state == 2u && quad.reason != NULL &&
              strcmp(quad.reason, "scan.quad_detected") == 0,
          "quad detect reports eligible FOUND");
    CHECK(quad.source_width == 260u && quad.source_height == 220u &&
              quad.rect_width >= 150u && quad.rect_width <= 170u &&
              quad.rect_height >= 110u && quad.rect_height <= 125u &&
              quad.confidence > 0.5 && quad.area_fraction > 0.2 &&
              quad.area_fraction < 0.5 && quad.draw_instance_id ==
                  draw.instance_id,
          "quad geometry matches the rotated page");
    for (i = 0u; i < 8u; i++) {
        double limit = (i % 2u) == 0u ? 260.0 : 220.0;
        CHECK(isfinite(quad.corners[i]) && quad.corners[i] >= 0.0 &&
                  quad.corners[i] <= limit,
              "quad corner inside the source");
    }
    CHECK(isfinite(quad.homography[8]) && quad.homography[8] != 0.0,
          "quad homography populated");

    memset(&preview, 0, sizeof(preview));
    preview.struct_size = sizeof(preview);
    CHECK(qw_pdf_edit_scan_preview_perspective(edit, 0u, &preview, NULL) ==
              QW_STATUS_OK,
          "perspective preview succeeds");
    CHECK(preview.pixels != NULL && preview.width == quad.rect_width &&
              preview.height == quad.rect_height &&
              preview.pixels_size ==
                  (size_t)preview.width * preview.height *
                      (size_t)components &&
              preview.crop_x == 0u && preview.crop_y == 0u &&
              preview.source_width == 260u && preview.source_height == 220u &&
              preview.rotated_width == preview.width &&
              preview.rotated_height == preview.height &&
              preview.detection_state == 2u &&
              fabs(preview.confidence - quad.confidence) <= 1e-9 &&
              preview.reason != NULL &&
              strcmp(preview.reason, "scan.preview_perspective_ready") == 0,
          "perspective preview fields/rectified layout");
    memset(&info, 0, sizeof(info));
    info.struct_size = sizeof(info);
    memset(&change, 0, sizeof(change));
    CHECK(qw_pdf_edit_scan_apply_perspective(edit, 0u, &info, &change, NULL) ==
              QW_STATUS_OK,
          "perspective apply succeeds");
    CHECK(info.width == preview.width && info.height == preview.height &&
              info.draw_instance_id == draw.instance_id &&
              info.detection_state == 2u,
          "perspective apply info");
    CHECK(qw_pdf_edit_read_pixels(edit, draw.instance_id, &pixels,
                                  &pixel_size, NULL) == QW_STATUS_OK &&
              pixel_size == preview.pixels_size && pixels != NULL &&
              memcmp(pixels, preview.pixels, pixel_size) == 0,
          "perspective apply readback equals the preview");
    CHECK(qw_pdf_edit_history_info(edit, &h1) == QW_STATUS_OK &&
              h1.undo_depth == h0.undo_depth + 1u,
          "perspective apply adds one revision");
    CHECK(write_pdf(edit, &written, &written_size) &&
              written_size != baseline_size,
          "perspective applied PDF differs");
    CHECK(qw_pdf_edit_draw_at(edit, 0u, &after) == QW_STATUS_OK &&
              after.editable == 1 && after.components == components &&
              after.image_object == change.new_image_object &&
              after.width == preview.width && after.height == preview.height,
          "perspective draw carries the rectified image");
    CHECK(qw_pdf_edit_undo(edit, NULL) == QW_STATUS_OK &&
              write_pdf(edit, &undone, &undone_size) &&
              bytes_equal(undone, undone_size, baseline, baseline_size),
          "undo perspective restores baseline bytes");
    qw_pdf_edit_scan_preview_destroy(&preview);
    free(written);
    free(undone);
    free(baseline);
    free(input);
    qw_pdf_edit_close(edit);
}

static void test_quad_negative(void)
{
    uint8_t *input = NULL, *baseline = NULL, *after = NULL;
    size_t input_size = 0u, baseline_size = 0u, after_size = 0u;
    QwPdfEdit *edit;
    QwPdfEditScanQuadInfo quad;
    QwPdfEditScanPreview preview;
    QwPdfEditScanApplyInfo info;
    QwPdfEditHistoryInfo h0, h1;
    QwReport *report;

    /* Skew-only page without a page boundary: LOW_CONFIDENCE, never applied. */
    CHECK(read_file(QW_SCAN_GEOM_SKEW_GRAY, &input, &input_size),
          "read skew-only fixture");
    edit = open_edit(input, input_size);
    CHECK(edit != NULL, "open skew-only fixture");
    if (edit != NULL) {
        CHECK(qw_pdf_edit_history_info(edit, &h0) == QW_STATUS_OK &&
                  write_pdf(edit, &baseline, &baseline_size),
              "capture skew-only baseline");
        memset(&quad, 0, sizeof(quad));
        quad.struct_size = sizeof(quad);
        CHECK(qw_pdf_edit_scan_detect_quad(edit, 0u, &quad, NULL) ==
                  QW_STATUS_OK && quad.eligible == 1 && quad.detected == 0 &&
                  quad.detection_state == 1u && quad.reason != NULL &&
                  strcmp(quad.reason, "scan.quad_low_confidence") == 0,
              "no page boundary -> quad LOW_CONFIDENCE, not detected");
        memset(&preview, 0xA5, sizeof(preview));
        preview.struct_size = sizeof(preview);
        report = qw_report_create();
        CHECK(qw_pdf_edit_scan_preview_perspective(edit, 0u, &preview,
                                                   report) ==
                  QW_STATUS_ERR_UNSUPPORTED &&
                  strcmp(report_code(report),
                         "pdf/scan_quad_low_confidence") == 0 &&
                  all_zero(&preview, sizeof(preview)),
              "perspective preview refuses non-FOUND and zeroes output");
        qw_report_reset(report);
        memset(&info, 0xA5, sizeof(info));
        info.struct_size = sizeof(info);
        CHECK(qw_pdf_edit_scan_apply_perspective(edit, 0u, &info, NULL,
                                                 report) ==
                  QW_STATUS_ERR_UNSUPPORTED &&
                  strcmp(report_code(report),
                         "pdf/scan_quad_low_confidence") == 0 &&
                  all_zero(&info, sizeof(info)),
              "perspective apply refuses non-FOUND and zeroes output");
        qw_report_reset(report);
        memset(&preview, 0xA5, sizeof(preview));
        preview.struct_size = sizeof(preview);
        CHECK(qw_pdf_edit_scan_preview_dewarp(edit, 0u, &preview, report) ==
                  QW_STATUS_ERR_UNSUPPORTED &&
                  strcmp(report_code(report),
                         "pdf/scan_dewarp_not_detected") == 0 &&
                  all_zero(&preview, sizeof(preview)),
              "dewarp preview refuses NONE state and zeroes output");
        qw_report_reset(report);
        memset(&info, 0xA5, sizeof(info));
        info.struct_size = sizeof(info);
        CHECK(qw_pdf_edit_scan_apply_dewarp(edit, 0u, &info, NULL, report) ==
                  QW_STATUS_ERR_UNSUPPORTED &&
                  strcmp(report_code(report),
                         "pdf/scan_dewarp_not_detected") == 0 &&
                  all_zero(&info, sizeof(info)),
              "dewarp apply refuses NONE state");
        qw_report_destroy(report);
        CHECK(history_equal(edit, &h0) &&
                  write_pdf(edit, &after, &after_size) &&
                  bytes_equal(after, after_size, baseline, baseline_size),
              "non-FOUND refusals leave history and bytes unchanged");
        free(after); after = NULL; after_size = 0u;
        free(baseline); baseline = NULL; baseline_size = 0u;
        qw_pdf_edit_close(edit);
    }
    free(input); input = NULL;

    /* Multi-draw page: ineligible for every capture-correction entry point. */
    CHECK(read_file(QW_SCAN_GEOM_RGB_GRAY, &input, &input_size),
          "read multi-draw fixture");
    edit = open_edit(input, input_size);
    CHECK(edit != NULL, "open multi-draw fixture");
    if (edit != NULL) {
        QwPdfEditScanEligibility elig;
        memset(&elig, 0, sizeof(elig));
        elig.struct_size = sizeof(elig);
        CHECK(qw_pdf_edit_scan_eligibility(edit, 0u, &elig, NULL) ==
                  QW_STATUS_OK && elig.eligible == 0 && elig.reason != NULL,
              "multi-draw page is not scan eligible");
        memset(&quad, 0, sizeof(quad));
        quad.struct_size = sizeof(quad);
        CHECK(qw_pdf_edit_scan_detect_quad(edit, 0u, &quad, NULL) ==
                  QW_STATUS_OK && quad.eligible == 0 && quad.detected == 0 &&
                  quad.reason != NULL &&
                  strcmp(quad.reason, elig.reason) == 0,
              "quad detect reports the eligibility rejection");
        report = qw_report_create();
        memset(&preview, 0xA5, sizeof(preview));
        preview.struct_size = sizeof(preview);
        CHECK(qw_pdf_edit_scan_preview_perspective(edit, 0u, &preview,
                                                   report) ==
                  QW_STATUS_ERR_UNSUPPORTED &&
                  strcmp(report_code(report), "pdf/scan_not_eligible") == 0 &&
                  all_zero(&preview, sizeof(preview)),
              "perspective refuses ineligible page without flattening");
        qw_report_reset(report);
        memset(&preview, 0xA5, sizeof(preview));
        preview.struct_size = sizeof(preview);
        CHECK(qw_pdf_edit_scan_preview_crop(edit, 0u, 0u, 0u, 4u, 4u,
                                            &preview, report) ==
                  QW_STATUS_ERR_UNSUPPORTED &&
                  strcmp(report_code(report), "pdf/scan_not_eligible") == 0 &&
                  all_zero(&preview, sizeof(preview)),
              "crop refuses ineligible page without flattening");
        qw_report_reset(report);
        memset(&info, 0xA5, sizeof(info));
        info.struct_size = sizeof(info);
        CHECK(qw_pdf_edit_scan_apply_dewarp(edit, 0u, &info, NULL, report) ==
                  QW_STATUS_ERR_UNSUPPORTED &&
                  strcmp(report_code(report), "pdf/scan_not_eligible") == 0 &&
                  all_zero(&info, sizeof(info)),
              "dewarp apply refuses ineligible page");
        qw_report_destroy(report);
        CHECK(qw_pdf_edit_can_undo(edit) == 0, "refusals add no history");
        qw_pdf_edit_close(edit);
    }
    free(input);
}

static void test_dewarp(const char *path, int components)
{
    uint8_t *input = NULL, *baseline = NULL, *written = NULL;
    size_t input_size = 0u, baseline_size = 0u, written_size = 0u;
    QwPdfEdit *edit;
    QwPdfEditDraw draw, after;
    QwPdfEditScanPreview preview;
    QwPdfEditScanApplyInfo info;
    QwPdfEditChange change;
    const uint8_t *pixels = NULL;
    size_t pixel_size = 0u, i;
    uint32_t sw, sh;
    char label[96];

    snprintf(label, sizeof(label), "dewarp %d-component", components);
    CHECK(read_file(path, &input, &input_size), label);
    edit = open_edit(input, input_size);
    CHECK(edit != NULL, "open dewarp fixture");
    if (edit == NULL) { free(input); return; }
    memset(&draw, 0, sizeof(draw));
    CHECK(qw_pdf_edit_draw_at(edit, 0u, &draw) == QW_STATUS_OK &&
              draw.editable == 1 && draw.components == components,
          "dewarp draw is editable");
    sw = draw.width;
    sh = draw.height;
    CHECK(write_pdf(edit, &baseline, &baseline_size), "dewarp baseline");
    memset(&preview, 0, sizeof(preview));
    preview.struct_size = sizeof(preview);
    CHECK(qw_pdf_edit_scan_preview_dewarp(edit, 0u, &preview, NULL) ==
              QW_STATUS_OK,
          "dewarp preview succeeds");
    CHECK(preview.pixels != NULL && preview.width == sw &&
              preview.height == sh &&
              preview.pixels_size == (size_t)sw * sh * (size_t)components &&
              preview.source_width == sw && preview.source_height == sh &&
              preview.rotated_width == sw && preview.rotated_height == sh &&
              preview.crop_x == 0u && preview.crop_y == 0u &&
              preview.detection_state == 2u && preview.confidence > 0.0 &&
              preview.reason != NULL &&
              strcmp(preview.reason, "scan.preview_dewarp_ready") == 0,
          "dewarp preview fields");
    if (components == 3) {
        size_t count = (size_t)sw * sh;
        int rg_equal = 1;
        size_t blue_diff = 0u;
        for (i = 0u; i < count; i++) {
            if (preview.pixels[i * 3u] != preview.pixels[i * 3u + 1u]) {
                rg_equal = 0;
            }
            if (preview.pixels[i * 3u + 2u] != preview.pixels[i * 3u]) {
                blue_diff++;
            }
        }
        CHECK(rg_equal == 1 && blue_diff > count / 2u,
              "dewarp warps R and G identically, B separately");
    }
    memset(&info, 0, sizeof(info));
    info.struct_size = sizeof(info);
    memset(&change, 0, sizeof(change));
    CHECK(qw_pdf_edit_scan_apply_dewarp(edit, 0u, &info, &change, NULL) ==
              QW_STATUS_OK,
          "dewarp apply succeeds");
    CHECK(info.width == sw && info.height == sh &&
              info.draw_instance_id == draw.instance_id &&
              info.detection_state == 2u,
          "dewarp apply info");
    CHECK(qw_pdf_edit_read_pixels(edit, draw.instance_id, &pixels,
                                  &pixel_size, NULL) == QW_STATUS_OK &&
              pixel_size == preview.pixels_size && pixels != NULL &&
              memcmp(pixels, preview.pixels, pixel_size) == 0,
          "dewarp apply readback equals the preview");
    CHECK(qw_pdf_edit_draw_at(edit, 0u, &after) == QW_STATUS_OK &&
              after.image_object == change.new_image_object &&
              after.editable == 1,
          "dewarp replacement draw");
    CHECK(write_pdf(edit, &written, &written_size) &&
              written_size != baseline_size,
          "dewarp applied PDF differs");
    CHECK(qw_pdf_edit_undo(edit, NULL) == QW_STATUS_OK, "undo dewarp");
    free(written);
    free(baseline);
    free(input);
    qw_pdf_edit_close(edit);
}

static void test_crop(void)
{
    uint8_t *input = NULL, *baseline = NULL, *written = NULL, *undone = NULL;
    size_t input_size = 0u, baseline_size = 0u, written_size = 0u, undone_size = 0u;
    QwPdfEdit *edit;
    QwPdfEditDraw draw;
    QwPdfEditScanPreview preview;
    QwPdfEditScanApplyInfo info;
    QwPdfEditChange change;
    QwPdfEditHistoryInfo h0, h1;
    const uint8_t *pixels = NULL;
    size_t pixel_size = 0u;
    uint8_t *full = NULL;
    uint32_t x = 16u, y = 12u, w = 64u, h = 48u;
    uint32_t yy;
    QwReport *report;

    CHECK(read_file(QW_SCAN_GEOM_SKEW_RGB, &input, &input_size),
          "read RGB scan fixture for crop");
    edit = open_edit(input, input_size);
    CHECK(edit != NULL, "open RGB crop fixture");
    if (edit == NULL) { free(input); return; }
    memset(&draw, 0, sizeof(draw));
    CHECK(qw_pdf_edit_draw_at(edit, 0u, &draw) == QW_STATUS_OK &&
              draw.editable == 1 && draw.components == 3 &&
              draw.width == 160u && draw.height == 120u,
          "RGB crop draw 160x120");
    CHECK(qw_pdf_edit_read_pixels(edit, draw.instance_id, &pixels, &pixel_size,
                                  NULL) == QW_STATUS_OK &&
              pixel_size == 160u * 120u * 3u,
          "read full RGB scan pixels");
    full = (uint8_t *)malloc(pixel_size);
    CHECK(full != NULL && memcpy(full, pixels, pixel_size) != NULL,
          "copy full RGB scan pixels");

    memset(&preview, 0, sizeof(preview));
    preview.struct_size = sizeof(preview);
    CHECK(qw_pdf_edit_scan_preview_crop(edit, 0u, x, y, w, h, &preview, NULL) ==
              QW_STATUS_OK,
          "RGB crop preview succeeds");
    CHECK(preview.pixels != NULL && preview.width == w &&
              preview.height == h &&
              preview.pixels_size == (size_t)w * h * 3u &&
              preview.crop_x == x && preview.crop_y == y &&
              preview.source_width == 160u && preview.source_height == 120u &&
              preview.rotated_width == 160u && preview.rotated_height == 120u &&
              preview.detection_state == 0u && preview.reason != NULL &&
              strcmp(preview.reason, "scan.preview_crop_ready") == 0,
          "RGB crop preview fields");
    {
        int rows_equal = 1;
        for (yy = 0u; yy < h && rows_equal; yy++) {
            const uint8_t *src =
                full + ((size_t)(y + yy) * 160u + x) * 3u;
            const uint8_t *dst = preview.pixels + (size_t)yy * w * 3u;
            if (memcmp(src, dst, (size_t)w * 3u) != 0) rows_equal = 0;
        }
        CHECK(rows_equal == 1, "crop preview equals the source sub-rectangle");
    }
    CHECK(qw_pdf_edit_history_info(edit, &h0) == QW_STATUS_OK &&
              write_pdf(edit, &baseline, &baseline_size),
          "crop baseline");
    memset(&info, 0, sizeof(info));
    info.struct_size = sizeof(info);
    memset(&change, 0, sizeof(change));
    CHECK(qw_pdf_edit_scan_apply_crop(edit, 0u, x, y, w, h, &info, &change,
                                      NULL) == QW_STATUS_OK,
          "RGB crop apply succeeds");
    CHECK(info.width == w && info.height == h &&
              info.draw_instance_id == draw.instance_id,
          "RGB crop apply info");
    CHECK(qw_pdf_edit_read_pixels(edit, draw.instance_id, &pixels, &pixel_size,
                                  NULL) == QW_STATUS_OK &&
              pixel_size == preview.pixels_size && pixels != NULL &&
              memcmp(pixels, preview.pixels, pixel_size) == 0,
          "RGB crop apply readback equals the preview");
    CHECK(qw_pdf_edit_history_info(edit, &h1) == QW_STATUS_OK &&
              h1.undo_depth == h0.undo_depth + 1u,
          "crop apply adds one revision");
    CHECK(write_pdf(edit, &written, &written_size) &&
              written_size != baseline_size,
          "RGB crop applied PDF differs");
    CHECK(qw_pdf_edit_undo(edit, NULL) == QW_STATUS_OK &&
              write_pdf(edit, &undone, &undone_size) &&
              bytes_equal(undone, undone_size, baseline, baseline_size),
          "undo crop restores baseline bytes");
    qw_pdf_edit_scan_preview_destroy(&preview);

    /* Bounds and argument errors leave history/bytes untouched. */
    report = qw_report_create();
    {
        QwPdfEditHistoryInfo before;
        uint8_t *unchanged = NULL;
        size_t unchanged_size = 0u;
        CHECK(qw_pdf_edit_history_info(edit, &before) == QW_STATUS_OK,
              "crop error history");
        memset(&preview, 0xA5, sizeof(preview));
        preview.struct_size = sizeof(preview);
        CHECK(qw_pdf_edit_scan_preview_crop(edit, 0u, 120u, 0u, 64u, 48u,
                                            &preview, report) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT &&
                  strcmp(report_code(report), "pdf/scan_crop_out_of_range") ==
                      0 &&
                  all_zero(&preview, sizeof(preview)),
              "crop out-of-range preview rejected and zeroed");
        qw_report_reset(report);
        memset(&preview, 0xA5, sizeof(preview));
        preview.struct_size = sizeof(preview);
        CHECK(qw_pdf_edit_scan_preview_crop(edit, 0u, 0u, 0u, 0u, 10u,
                                            &preview, report) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT &&
                  strcmp(report_code(report), "pdf/edit_invalid_argument") ==
                      0 &&
                  all_zero(&preview, sizeof(preview)),
              "zero crop dimension rejected and zeroed");
        qw_report_reset(report);
        memset(&info, 0xA5, sizeof(info));
        info.struct_size = sizeof(info);
        CHECK(qw_pdf_edit_scan_apply_crop(edit, 0u, 0u, 100u, 10u, 30u, &info,
                                          NULL, report) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT &&
                  strcmp(report_code(report), "pdf/scan_crop_out_of_range") ==
                      0 &&
                  all_zero(&info, sizeof(info)),
              "crop out-of-range apply rejected and zeroed");
        qw_report_destroy(report);
        CHECK(history_equal(edit, &before) &&
                  write_pdf(edit, &unchanged, &unchanged_size) &&
                  bytes_equal(unchanged, unchanged_size, baseline,
                              baseline_size),
              "crop errors leave history and bytes unchanged");
        free(unchanged);
    }
    free(full);
    free(written);
    free(undone);
    free(baseline);
    free(input);
    qw_pdf_edit_close(edit);

    /* Gray crop on the 160x120 gray scan. */
    CHECK(read_file(QW_SCAN_GEOM_SKEW_GRAY, &input, &input_size),
          "read gray scan fixture for crop");
    edit = open_edit(input, input_size);
    CHECK(edit != NULL, "open gray crop fixture");
    if (edit != NULL) {
        memset(&draw, 0, sizeof(draw));
        CHECK(qw_pdf_edit_draw_at(edit, 0u, &draw) == QW_STATUS_OK &&
                  draw.editable == 1 && draw.components == 1 &&
                  draw.width == 160u && draw.height == 120u,
              "gray crop draw is editable 160x120 Gray");
        memset(&preview, 0, sizeof(preview));
        preview.struct_size = sizeof(preview);
        CHECK(qw_pdf_edit_scan_preview_crop(edit, 0u, 0u, 0u, 32u, 24u,
                                            &preview, NULL) == QW_STATUS_OK &&
                  preview.width == 32u && preview.height == 24u &&
                  preview.pixels_size == 32u * 24u &&
                  preview.crop_x == 0u && preview.crop_y == 0u,
              "gray crop preview 32x24");
        memset(&info, 0, sizeof(info));
        info.struct_size = sizeof(info);
        CHECK(qw_pdf_edit_scan_apply_crop(edit, 0u, 0u, 0u, 32u, 24u, &info,
                                          NULL, NULL) == QW_STATUS_OK &&
                  info.width == 32u && info.height == 24u,
              "gray crop apply 32x24");
        CHECK(qw_pdf_edit_read_pixels(edit, draw.instance_id, &pixels,
                                      &pixel_size, NULL) == QW_STATUS_OK &&
                  pixel_size == 32u * 24u && pixels != NULL &&
                  memcmp(pixels, preview.pixels, pixel_size) == 0,
              "gray crop readback equals preview");
        CHECK(qw_pdf_edit_undo(edit, NULL) == QW_STATUS_OK,
              "undo gray crop");
        qw_pdf_edit_scan_preview_destroy(&preview);
        qw_pdf_edit_close(edit);
    }
    free(input);
}

static void test_dewarp_none(const char *path)
{
    uint8_t *input = NULL, *base = NULL, *after = NULL;
    size_t is = 0u, bs = 0u, as = 0u;
    QwPdfEdit *edit;
    QwPdfEditHistoryInfo h0;
    QwPdfEditScanPreview pv;
    QwPdfEditScanApplyInfo ai;
    QwReport *rp;
    CHECK(read_file(path, &input, &is), "read dewarp-NONE fixture");
    edit = open_edit(input, is);
    CHECK(edit != NULL, "open dewarp-NONE fixture");
    if (edit == NULL) { free(input); return; }
    CHECK(qw_pdf_edit_history_info(edit, &h0) == QW_STATUS_OK &&
              write_pdf(edit, &base, &bs), "dewarp-NONE baseline");
    rp = qw_report_create();
    memset(&pv, 0xA5, sizeof(pv));
    pv.struct_size = sizeof(pv);
    CHECK(qw_pdf_edit_scan_preview_dewarp(edit, 0u, &pv, rp) ==
              QW_STATUS_ERR_UNSUPPORTED &&
              strcmp(report_code(rp), "pdf/scan_dewarp_not_detected") == 0 &&
              all_zero(&pv, sizeof(pv)),
          "wave page: Vision dewarp NONE rejects the preview");
    qw_report_reset(rp);
    memset(&ai, 0xA5, sizeof(ai));
    ai.struct_size = sizeof(ai);
    CHECK(qw_pdf_edit_scan_apply_dewarp(edit, 0u, &ai, NULL, rp) ==
              QW_STATUS_ERR_UNSUPPORTED &&
              strcmp(report_code(rp), "pdf/scan_dewarp_not_detected") == 0 &&
              all_zero(&ai, sizeof(ai)),
          "wave page: Vision dewarp NONE rejects the apply");
    qw_report_destroy(rp);
    CHECK(history_equal(edit, &h0) &&
              write_pdf(edit, &after, &as) &&
              bytes_equal(after, as, base, bs),
          "dewarp-NONE refusals leave history and bytes unchanged");
    free(after); free(base); free(input);
    qw_pdf_edit_close(edit);
}

int main(void)
{
    test_quad(QW_SCAN_GEOM_QUAD_GRAY, 1);
    test_quad(QW_SCAN_GEOM_QUAD_RGB, 3);
    test_quad_negative();
    test_dewarp(QW_SCAN_GEOM_QUAD_GRAY, 1);
    test_dewarp(QW_SCAN_GEOM_QUAD_RGB, 3);
    test_dewarp_none(QW_SCAN_GEOM_DEWARP_GRAY);
    test_crop();
    if (failures != 0) {
        fprintf(stderr, "pdf_edit_scan_geom_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("pdf_edit_scan_geom_test: all checks passed\n");
    return 0;
}
