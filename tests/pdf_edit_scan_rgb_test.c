/* ALG3 PDF scan RGB target: RGB8 skew detect, per-channel rotation preview,
 * cropped/expanded apply through image8 (event 13), undo/redo bytes. */
#include "quirewise/pdf/pdf_edit.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef QW_PDF_EDIT_SCAN_RGB_SKEW
#  define QW_PDF_EDIT_SCAN_RGB_SKEW "tests/fixtures/edit/scan-skew-rgb.pdf"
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

static int bytes_equal(const uint8_t *a, size_t as, const uint8_t *b, size_t bs)
{
    return as == bs && (as == 0u || memcmp(a, b, as) == 0);
}

static int contains(const uint8_t *data, size_t size, const char *needle)
{
    size_t n = strlen(needle);
    size_t i;
    if (n == 0u || size < n) return 0;
    for (i = 0u; i + n <= size; i++) {
        if (memcmp(data + i, needle, n) == 0) return 1;
    }
    return 0;
}

int main(void)
{
    uint8_t *input = NULL;
    size_t input_size = 0u;
    QwPdfEdit *edit;
    QwPdfEditDraw draw, after;
    QwPdfEditScanEligibility elig;
    QwPdfEditScanDetection det;
    QwPdfEditScanPreview cropped, expanded;
    QwPdfEditScanApplyInfo info;
    QwPdfEditChange change;
    QwPdfEditHistoryInfo h0;
    uint8_t *baseline = NULL, *written = NULL, *undone = NULL;
    size_t baseline_size = 0u, written_size = 0u, undone_size = 0u;
    const uint8_t *pixels = NULL;
    size_t pixel_size = 0u;
    uint32_t rw, rh, crop_x, crop_y;
    size_t i;

    CHECK(read_file(QW_PDF_EDIT_SCAN_RGB_SKEW, &input, &input_size),
          "read scan-skew-rgb fixture");
    edit = open_edit(input, input_size);
    CHECK(edit != NULL, "open scan-skew-rgb fixture");
    if (edit == NULL) { free(input); return 1; }
    memset(&draw, 0, sizeof(draw));
    CHECK(qw_pdf_edit_draw_at(edit, 0u, &draw) == QW_STATUS_OK &&
              draw.editable == 1 && draw.components == 3 &&
              draw.width == 160u && draw.height == 120u,
          "RGB draw is editable 160x120 with 3 components");
    CHECK(qw_pdf_edit_history_info(edit, &h0) == QW_STATUS_OK, "history0");
    CHECK(write_pdf(edit, &baseline, &baseline_size), "write baseline");

    memset(&elig, 0, sizeof(elig));
    elig.struct_size = sizeof(elig);
    CHECK(qw_pdf_edit_scan_eligibility(edit, 0u, &elig, NULL) ==
              QW_STATUS_OK && elig.eligible == 1 &&
              elig.draw_instance_id == draw.instance_id,
          "RGB scan page is eligible");

    memset(&det, 0, sizeof(det));
    det.struct_size = sizeof(det);
    CHECK(qw_pdf_edit_scan_detect(edit, 0u, &det, NULL) == QW_STATUS_OK,
          "RGB scan detect succeeds");
    CHECK(det.eligible == 1 && det.detected == 1 &&
              det.detection_state == 2u && det.width == 160u &&
              det.height == 120u && det.reason != NULL &&
              strcmp(det.reason, "scan.detected") == 0,
          "RGB detect reports eligible FOUND 160x120");
    CHECK(fabs(det.baseline_angle_degrees - 2.35) <= 0.5,
          "RGB luma-proxy detection baseline near the gray fixture angle");
    CHECK(fabs(det.correction_angle_degrees +
               det.baseline_angle_degrees) <= 1e-9 &&
              det.confidence > 0.0 && det.ink_pixels > 100u,
          "RGB detect angle/confidence fields");

    memset(&cropped, 0, sizeof(cropped));
    cropped.struct_size = sizeof(cropped);
    CHECK(qw_pdf_edit_scan_preview(edit, 0u, &cropped, NULL) == QW_STATUS_OK,
          "RGB cropped preview succeeds");
    CHECK(cropped.pixels != NULL && cropped.width == 160u &&
              cropped.height == 120u &&
              cropped.pixels_size == 160u * 120u * 3u &&
              strcmp(cropped.reason, "scan.preview_ready") == 0 &&
              cropped.rotated_width >= 160u &&
              cropped.rotated_height >= 120u,
          "RGB cropped preview is 160x120x3");
    {
        /* R and G inputs are identical, so per-channel rotation keeps them
         * byte-identical; B is a different channel and must differ somewhere. */
        size_t count = (size_t)cropped.width * cropped.height;
        size_t blue_diff = 0u;
        int rg_equal = 1;
        for (i = 0u; i < count; i++) {
            if (cropped.pixels[i * 3u] != cropped.pixels[i * 3u + 1u]) {
                rg_equal = 0;
            }
            if (cropped.pixels[i * 3u + 2u] != cropped.pixels[i * 3u]) {
                blue_diff++;
            }
        }
        CHECK(rg_equal == 1, "R and G channels rotate identically");
        CHECK(blue_diff > count / 2u, "B channel carries distinct samples");
    }
    rw = cropped.rotated_width;
    rh = cropped.rotated_height;
    crop_x = (rw - 160u) / 2u;
    crop_y = (rh - 120u) / 2u;
    CHECK(cropped.crop_x == crop_x && cropped.crop_y == crop_y,
          "RGB cropped preview centre crop offsets");

    memset(&expanded, 0, sizeof(expanded));
    expanded.struct_size = sizeof(expanded);
    CHECK(qw_pdf_edit_scan_preview_expanded(edit, 0u, &expanded, NULL) ==
              QW_STATUS_OK,
          "RGB expanded preview succeeds");
    CHECK(expanded.pixels != NULL && expanded.width == rw &&
              expanded.height == rh &&
              expanded.pixels_size == (size_t)rw * rh * 3u &&
              expanded.crop_x == 0u && expanded.crop_y == 0u &&
              strcmp(expanded.reason, "scan.preview_expanded_ready") == 0 &&
              expanded.source_width == 160u && expanded.source_height == 120u,
          "RGB expanded preview is the full rotated canvas");
    {
        int window_equal = 1;
        uint32_t y, x;
        for (y = 0u; y < 120u && window_equal; y++) {
            for (x = 0u; x < 160u; x++) {
                size_t eo = ((size_t)(crop_y + y) * rw + (crop_x + x)) * 3u;
                size_t co = ((size_t)y * 160u + x) * 3u;
                if (memcmp(expanded.pixels + eo, cropped.pixels + co, 3u) !=
                    0) {
                    window_equal = 0;
                    break;
                }
            }
        }
        CHECK(window_equal == 1,
              "RGB expanded centre window equals the cropped preview");
    }
    qw_pdf_edit_scan_preview_destroy(&expanded);

    /* Cropped RGB apply through image8 lossless (journal event 13). */
    memset(&info, 0, sizeof(info));
    info.struct_size = sizeof(info);
    memset(&change, 0, sizeof(change));
    CHECK(qw_pdf_edit_scan_apply(edit, 0u, &info, &change, NULL) ==
              QW_STATUS_OK,
          "RGB cropped apply succeeds");
    CHECK(info.width == 160u && info.height == 120u &&
              info.draw_instance_id == draw.instance_id,
          "RGB cropped apply info");
    CHECK(qw_pdf_edit_read_pixels(edit, draw.instance_id, &pixels,
                                  &pixel_size, NULL) == QW_STATUS_OK &&
              pixel_size == 160u * 120u * 3u && pixels != NULL &&
              memcmp(pixels, cropped.pixels, pixel_size) == 0,
          "RGB cropped apply pixels equal the preview");
    CHECK(write_pdf(edit, &written, &written_size) &&
              written_size != baseline_size &&
              contains(written, written_size, "/DeviceRGB") &&
              !contains(written, written_size, "/DCTDecode"),
          "RGB applied PDF writes a DeviceRGB image");
    CHECK(qw_pdf_edit_draw_at(edit, 0u, &after) == QW_STATUS_OK &&
              after.editable == 1 && after.components == 3 &&
              after.image_object == change.new_image_object,
          "RGB draw remains editable after apply");
    CHECK(qw_pdf_edit_undo(edit, NULL) == QW_STATUS_OK &&
              write_pdf(edit, &undone, &undone_size) &&
              bytes_equal(undone, undone_size, baseline, baseline_size),
          "undo RGB apply restores baseline bytes");
    free(written); written = NULL; written_size = 0u;
    free(undone); undone = NULL; undone_size = 0u;

    /* Expanded RGB apply: R2 wrapper through image8 (new dimensions). */
    memset(&expanded, 0, sizeof(expanded));
    expanded.struct_size = sizeof(expanded);
    CHECK(qw_pdf_edit_scan_preview_expanded(edit, 0u, &expanded, NULL) ==
              QW_STATUS_OK,
          "RGB expanded preview after undo");
    memset(&info, 0, sizeof(info));
    info.struct_size = sizeof(info);
    memset(&change, 0, sizeof(change));
    CHECK(qw_pdf_edit_scan_apply_expanded(edit, 0u, &info, &change, NULL) ==
              QW_STATUS_OK,
          "RGB expanded apply succeeds");
    CHECK(info.width == rw && info.height == rh &&
              info.draw_instance_id == draw.instance_id,
          "RGB expanded apply info reports rotated dimensions");
    CHECK(qw_pdf_edit_read_pixels(edit, draw.instance_id, &pixels,
                                  &pixel_size, NULL) == QW_STATUS_OK &&
              pixel_size == (size_t)rw * rh * 3u && pixels != NULL &&
              memcmp(pixels, expanded.pixels, pixel_size) == 0,
          "RGB expanded apply pixels equal the expanded preview");
    CHECK(write_pdf(edit, &written, &written_size) &&
              contains(written, written_size, "/DeviceRGB") &&
              contains(written, written_size, "/MediaBox [0 0 160 120]"),
          "RGB expanded apply keeps the MediaBox and writes DeviceRGB");
    CHECK(qw_pdf_edit_undo(edit, NULL) == QW_STATUS_OK &&
              write_pdf(edit, &undone, &undone_size) &&
              bytes_equal(undone, undone_size, baseline, baseline_size),
          "undo RGB expanded apply restores baseline bytes");
    qw_pdf_edit_scan_preview_destroy(&cropped);
    qw_pdf_edit_scan_preview_destroy(&expanded);
    free(written);
    free(undone);
    free(baseline);
    free(input);
    qw_pdf_edit_close(edit);
    if (failures != 0) {
        fprintf(stderr, "pdf_edit_scan_rgb_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("pdf_edit_scan_rgb_test: all checks passed\n");
    return 0;
}
