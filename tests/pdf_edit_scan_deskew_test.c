/* ALG3 PDF scan deskew S0: Gray8 detect/preview/apply and replay. */
#include "quirewise/pdf/pdf_edit.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
    QwStatus st = qw_pdf_edit_open(data, size, NULL, report, &edit);
    qw_report_destroy(report);
    return st == QW_STATUS_OK ? edit : NULL;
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
    return *out_data != NULL;
}

static double abs_double(double value)
{
    return value < 0.0 ? -value : value;
}

int main(void)
{
    uint8_t *input = NULL;
    size_t input_size = 0u;
    uint8_t *baseline = NULL;
    size_t baseline_size = 0u;
    QwPdfEdit *edit = NULL;
    QwPdfEditDraw before_draw;
    QwPdfEditScanDetection detect;
    QwPdfEditScanPreview preview;
    QwPdfEditScanApplyInfo apply_info;
    QwPdfEditChange change;
    QwPdfEditChange unchanged;
    QwReport *report;
    QwStatus st;

    CHECK(read_file(QW_PDF_EDIT_SCAN_SKEW, &input, &input_size),
          "read scan-skew-gray fixture");
    edit = open_edit(input, input_size);
    CHECK(edit != NULL, "open scan-skew-gray");
    CHECK(write_pdf(edit, &baseline, &baseline_size),
          "write baseline PDF before scan edits");
    CHECK(qw_pdf_edit_find_draw(edit, 0u, &before_draw) == QW_STATUS_OK,
          "find initial scan draw");
    CHECK(before_draw.width == 160u && before_draw.height == 120u &&
              before_draw.components == 1 && before_draw.editable,
          "fixture is an editable 160x120 DeviceGray draw");

    memset(&detect, 0, sizeof(detect));
    detect.struct_size = sizeof(detect);
    report = qw_report_create();
    st = qw_pdf_edit_scan_detect(edit, 0u, &detect, report);
    CHECK(st == QW_STATUS_OK && !qw_report_failed(report),
          "detect skew succeeds");
    qw_report_destroy(report);
    CHECK(detect.eligible == 1, "skew page is eligible");
    CHECK(detect.detected == 1, "skew is detected");
    CHECK(detect.detection_state == 2u, "Vision state FOUND");
    CHECK(detect.reason != NULL && strcmp(detect.reason, "scan.detected") == 0,
          "detect reason is scan.detected");
    CHECK(abs_double(detect.baseline_angle_degrees - 2.0) <= 0.5,
          "baseline angle matches known +2 degrees within 0.5");
    CHECK(abs_double(detect.correction_angle_degrees +
                     detect.baseline_angle_degrees) < 1e-9,
          "correction is negative baseline");
    CHECK(detect.confidence > 0.0, "detect confidence positive");
    CHECK(detect.ink_pixels > 100u, "detect ink pixels");
    CHECK(detect.width == 160u && detect.height == 120u,
          "detect reports source dimensions");
    CHECK(detect.draw_instance_id == before_draw.instance_id,
          "detect reports the draw id");

    memset(&preview, 0, sizeof(preview));
    preview.struct_size = sizeof(preview);
    report = qw_report_create();
    st = qw_pdf_edit_scan_preview(edit, 0u, &preview, report);
    CHECK(st == QW_STATUS_OK && !qw_report_failed(report),
          "preview skew succeeds");
    qw_report_destroy(report);
    CHECK(preview.pixels != NULL && preview.pixels_size == 160u * 120u,
          "preview returns a 160x120 Gray block");
    CHECK(preview.width == 160u && preview.height == 120u,
          "preview keeps source dimensions");
    CHECK(preview.rotated_width >= 160u && preview.rotated_height >= 120u,
          "rotated canvas covers symmetric bounds");
    CHECK(preview.crop_x == (preview.rotated_width - 160u) / 2u &&
              preview.crop_y == (preview.rotated_height - 120u) / 2u,
          "preview crop is centered");
    CHECK(strcmp(preview.reason, "scan.preview_ready") == 0,
          "preview reason token");
    {
        const uint8_t *original = NULL;
        size_t original_size = 0u;
        uint8_t *after_preview = NULL;
        size_t after_preview_size = 0u;
        CHECK(qw_pdf_edit_read_pixels(edit, before_draw.instance_id,
                                      &original, &original_size, NULL) ==
                  QW_STATUS_OK,
              "read original pixels");
        CHECK(original_size == 160u * 120u, "original pixel size");
        CHECK(memcmp(preview.pixels, original, original_size) != 0,
              "preview pixels differ from the skewed original");
        CHECK(write_pdf(edit, &after_preview, &after_preview_size),
              "write after preview");
        CHECK(after_preview_size == baseline_size &&
                  memcmp(after_preview, baseline, baseline_size) == 0,
              "preview does not mutate the editor/output");
        free(after_preview);
    }

    memset(&apply_info, 0xA5, sizeof(apply_info));
    apply_info.struct_size = sizeof(apply_info);
    memset(&change, 0, sizeof(change));
    report = qw_report_create();
    st = qw_pdf_edit_scan_apply(edit, 0u, &apply_info, &change, report);
    CHECK(st == QW_STATUS_OK && !qw_report_failed(report),
          "scan apply succeeds");
    qw_report_destroy(report);
    CHECK(apply_info.detection_state == 2u && apply_info.width == 160u &&
              apply_info.height == 120u,
          "apply info reports detected Gray result");
    CHECK(apply_info.draw_instance_id == before_draw.instance_id,
          "apply info reports draw id");
    CHECK(apply_info.correction_angle_degrees ==
              preview.correction_angle_degrees,
          "apply reuses the same correction angle");
    CHECK(change.instance_id == before_draw.instance_id,
          "change reports the edited draw");
    {
        const uint8_t *after_pixels = NULL;
        size_t after_size = 0u;
        QwPdfEditDraw after_draw;
        uint8_t *applied = NULL;
        size_t applied_size = 0u;
        CHECK(qw_pdf_edit_read_pixels(edit, before_draw.instance_id,
                                      &after_pixels, &after_size, NULL) ==
                  QW_STATUS_OK,
              "read applied pixels");
        CHECK(after_size == preview.pixels_size &&
                  memcmp(after_pixels, preview.pixels, after_size) == 0,
              "applied Gray pixels equal preview pixels");
        CHECK(qw_pdf_edit_find_draw(edit, before_draw.instance_id, &after_draw) ==
                  QW_STATUS_OK,
              "find draw after apply");
        CHECK(after_draw.components == 1 && after_draw.editable &&
                  after_draw.width == 160u && after_draw.height == 120u,
              "applied draw remains editable DeviceGray at same size");
        CHECK(after_draw.content_offset == before_draw.content_offset &&
                  after_draw.operator_offset == before_draw.operator_offset,
              "content token offsets are unchanged");
        CHECK(after_draw.resource_name != NULL &&
                  before_draw.resource_name != NULL &&
                  strlen(after_draw.resource_name) ==
                      strlen(before_draw.resource_name),
              "resource name keeps the same token length");
        CHECK(write_pdf(edit, &applied, &applied_size),
              "write applied PDF");
        CHECK(applied_size > 0u && applied != NULL, "applied PDF bytes");
        CHECK(memcmp(applied, baseline, baseline_size < applied_size ?
                     baseline_size : applied_size) != 0 ||
                  applied_size != baseline_size,
              "applied PDF bytes differ from baseline");
        free(applied);
    }

    report = qw_report_create();
    CHECK(qw_pdf_edit_undo(edit, report) == QW_STATUS_OK, "undo scan apply");
    qw_report_destroy(report);
    {
        uint8_t *undo_pdf = NULL;
        size_t undo_size = 0u;
        CHECK(write_pdf(edit, &undo_pdf, &undo_size), "write after undo");
        CHECK(undo_size == baseline_size &&
                  memcmp(undo_pdf, baseline, baseline_size) == 0,
              "undo restores the baseline PDF bytes");
        free(undo_pdf);
    }
    report = qw_report_create();
    CHECK(qw_pdf_edit_redo(edit, report) == QW_STATUS_OK, "redo scan apply");
    qw_report_destroy(report);
    {
        const uint8_t *redo_pixels = NULL;
        size_t redo_size = 0u;
        CHECK(qw_pdf_edit_read_pixels(edit, before_draw.instance_id,
                                      &redo_pixels, &redo_size, NULL) ==
                  QW_STATUS_OK,
              "read redo pixels");
        CHECK(redo_size == preview.pixels_size &&
                  memcmp(redo_pixels, preview.pixels, redo_size) == 0,
              "redo restores the preview pixels");
    }

    /* Save/open project replay must restore the deskewed Gray pixels. */
    {
        QwBuffer project;
        QwPdfEdit *replay = NULL;
        qw_buffer_init(&project);
        report = qw_report_create();
        CHECK(qw_pdf_edit_save_project(edit, &project, report) == QW_STATUS_OK,
              "save project with scan event");
        CHECK(qw_pdf_edit_open_project(project.data, project.size, NULL, report,
                                       &replay) == QW_STATUS_OK,
              "open project with scan event");
        qw_report_destroy(report);
        if (replay != NULL) {
            const uint8_t *replay_pixels = NULL;
            size_t replay_size = 0u;
            uint8_t *replay_pdf = NULL;
            size_t replay_pdf_size = 0u;
            CHECK(qw_pdf_edit_read_pixels(replay, before_draw.instance_id,
                                          &replay_pixels,
                                          &replay_size, NULL) == QW_STATUS_OK,
                  "read replay pixels");
            CHECK(replay_size == preview.pixels_size &&
                      memcmp(replay_pixels, preview.pixels, replay_size) == 0,
                  "project replay restores preview pixels");
            CHECK(write_pdf(replay, &replay_pdf, &replay_pdf_size),
                  "write replay PDF");
            free(replay_pdf);
            report = qw_report_create();
            CHECK(qw_pdf_edit_undo(replay, report) == QW_STATUS_OK,
                  "undo replay scan event");
            qw_report_destroy(report);
            {
                uint8_t *replay_undo_pdf = NULL;
                size_t replay_undo_size = 0u;
                CHECK(write_pdf(replay, &replay_undo_pdf, &replay_undo_size),
                      "write replay undo");
                CHECK(replay_undo_size == baseline_size &&
                          memcmp(replay_undo_pdf, baseline, baseline_size) == 0,
                      "replay undo restores baseline bytes");
                free(replay_undo_pdf);
            }
            qw_pdf_edit_close(replay);
        }
        qw_buffer_free(&project);
    }

    /* A second apply on the deskewed page remains a valid Gray edit. */
    {
        QwPdfEditScanDetection again;
        memset(&again, 0, sizeof(again));
        again.struct_size = sizeof(again);
        st = qw_pdf_edit_scan_detect(edit, 0u, &again, NULL);
        CHECK(st == QW_STATUS_OK && again.eligible == 1,
              "deskewed page remains scan-eligible");
        CHECK(abs_double(again.baseline_angle_degrees) <
                  abs_double(detect.baseline_angle_degrees) &&
                  abs_double(again.baseline_angle_degrees) <= 1.0,
              "deskewed page residual baseline is clearly smaller");
    }

    /* Error/zero-output contract and read-only behavior. */
    {
        QwPdfEditScanDetection bad;
        QwPdfEditScanPreview bad_preview;
        QwPdfEditScanApplyInfo bad_apply;
        QwPdfEditChange sentinel;
        QwPdfEditChange sentinel_before;
        uint8_t *after_errors = NULL;
        size_t after_errors_size = 0u;

        memset(&bad, 0xA5, sizeof(bad));
        bad.struct_size = 1u;
        CHECK(qw_pdf_edit_scan_detect(edit, 0u, &bad, NULL) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT,
              "detect rejects bad struct_size");
        CHECK(all_zero(&bad, sizeof(bad)), "detect bad struct_size zeroes out");
        memset(&bad, 0xA5, sizeof(bad));
        bad.struct_size = sizeof(bad);
        CHECK(qw_pdf_edit_scan_detect(edit, 9u, &bad, NULL) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT,
              "detect rejects out-of-range page");
        CHECK(all_zero(&bad, sizeof(bad)), "detect page error zeroes out");
        memset(&bad, 0xA5, sizeof(bad));
        bad.struct_size = sizeof(bad);
        CHECK(qw_pdf_edit_scan_detect(NULL, 0u, &bad, NULL) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT,
              "detect rejects null edit");
        CHECK(all_zero(&bad, sizeof(bad)), "detect null edit zeroes out");
        CHECK(qw_pdf_edit_scan_detect(edit, 0u, NULL, NULL) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT,
              "detect rejects null output");

        memset(&bad_preview, 0xA5, sizeof(bad_preview));
        bad_preview.struct_size = 1u;
        CHECK(qw_pdf_edit_scan_preview(edit, 0u, &bad_preview, NULL) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT,
              "preview rejects bad struct_size");
        CHECK(all_zero(&bad_preview, sizeof(bad_preview)),
              "preview bad struct_size zeroes out");
        memset(&bad_preview, 0xA5, sizeof(bad_preview));
        bad_preview.struct_size = sizeof(bad_preview);
        CHECK(qw_pdf_edit_scan_preview(NULL, 0u, &bad_preview, NULL) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT,
              "preview rejects null edit");
        CHECK(all_zero(&bad_preview, sizeof(bad_preview)),
              "preview null edit zeroes out");
        CHECK(qw_pdf_edit_scan_preview(edit, 0u, NULL, NULL) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT,
              "preview rejects null output");

        memset(&bad_apply, 0xA5, sizeof(bad_apply));
        bad_apply.struct_size = 1u;
        memset(&sentinel, 0x5A, sizeof(sentinel));
        memcpy(&sentinel_before, &sentinel, sizeof(sentinel));
        CHECK(qw_pdf_edit_scan_apply(edit, 0u, &bad_apply, &sentinel, NULL) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT,
              "apply rejects bad struct_size");
        CHECK(all_zero(&bad_apply, sizeof(bad_apply)),
              "apply bad struct_size zeroes out_info");
        CHECK(memcmp(&sentinel, &sentinel_before, sizeof(sentinel)) == 0,
              "apply failure leaves out_change untouched");
        memset(&bad_apply, 0xA5, sizeof(bad_apply));
        bad_apply.struct_size = sizeof(bad_apply);
        CHECK(qw_pdf_edit_scan_apply(NULL, 0u, &bad_apply, &sentinel, NULL) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT,
              "apply rejects null edit");
        CHECK(all_zero(&bad_apply, sizeof(bad_apply)),
              "apply null edit zeroes out_info");

        CHECK(write_pdf(edit, &after_errors, &after_errors_size),
              "write after error attempts");
        CHECK(after_errors_size > 0u, "error attempts produce output");
        free(after_errors);
    }

    qw_pdf_edit_scan_preview_destroy(&preview);

    /* Blank eligible page: no Vision detection, preview/apply refuse and
     * leave the editor unchanged. */
    {
        uint8_t *blank = NULL;
        size_t blank_size = 0u;
        QwPdfEdit *blank_edit;
        CHECK(read_file(QW_PDF_EDIT_SCAN_BLANK, &blank, &blank_size),
              "read scan-blank-gray fixture");
        blank_edit = open_edit(blank, blank_size);
        CHECK(blank_edit != NULL, "open blank fixture");
        memset(&detect, 0, sizeof(detect));
        detect.struct_size = sizeof(detect);
        CHECK(qw_pdf_edit_scan_detect(blank_edit, 0u, &detect, NULL) ==
                  QW_STATUS_OK,
              "blank detect completes");
        CHECK(detect.eligible == 1, "blank IMAGE_ONLY page is eligible");
        CHECK(detect.detected == 0 && detect.detection_state != 2u,
              "blank page has no FOUND skew");
        CHECK(detect.reason != NULL &&
                  strcmp(detect.reason, "scan.detected") != 0,
              "blank reason is not detected");
        memset(&preview, 0, sizeof(preview));
        preview.struct_size = sizeof(preview);
        CHECK(qw_pdf_edit_scan_preview(blank_edit, 0u, &preview, NULL) ==
                  QW_STATUS_ERR_UNSUPPORTED,
              "blank preview refused");
        CHECK(all_zero(&preview, sizeof(preview)) && preview.pixels == NULL,
              "blank preview output zeroed");
        memset(&apply_info, 0xA5, sizeof(apply_info));
        apply_info.struct_size = sizeof(apply_info);
        memset(&unchanged, 0x77, sizeof(unchanged));
        memcpy(&change, &unchanged, sizeof(change));
        CHECK(qw_pdf_edit_scan_apply(blank_edit, 0u, &apply_info, &change,
                                     NULL) == QW_STATUS_ERR_UNSUPPORTED,
              "blank apply refused");
        CHECK(all_zero(&apply_info, sizeof(apply_info)),
              "blank apply out_info zeroed");
        CHECK(memcmp(&change, &unchanged, sizeof(change)) == 0,
              "blank apply leaves out_change untouched");
        CHECK(qw_pdf_edit_can_undo(blank_edit) == 0,
              "blank apply adds no history revision");
        qw_pdf_edit_close(blank_edit);
        free(blank);
    }

    /* RGB draw: supported scan color target; detection follows Vision state. */
    {
        uint8_t *rgb = NULL;
        size_t rgb_size = 0u;
        QwPdfEdit *rgb_edit;
        CHECK(read_file(QW_PDF_EDIT_SCAN_RGB, &rgb, &rgb_size),
              "read scan-rgb fixture");
        rgb_edit = open_edit(rgb, rgb_size);
        CHECK(rgb_edit != NULL, "open rgb fixture");
        memset(&detect, 0, sizeof(detect));
        detect.struct_size = sizeof(detect);
        CHECK(qw_pdf_edit_scan_detect(rgb_edit, 0u, &detect, NULL) ==
                  QW_STATUS_OK,
              "RGB scan detect is supported");
        CHECK(detect.eligible == 1 && detect.width == 64u &&
                  detect.height == 64u && detect.detection_state <= 2u &&
                  detect.reason != NULL &&
                  (detect.detected == 1
                       ? strcmp(detect.reason, "scan.detected") == 0
                       : (strcmp(detect.reason, "scan.low_confidence") == 0 ||
                          strcmp(detect.reason, "scan.not_detected") == 0)),
              "RGB detect reports a consistent Vision state");
        memset(&preview, 0, sizeof(preview));
        preview.struct_size = sizeof(preview);
        if (detect.detected == 1) {
            CHECK(qw_pdf_edit_scan_preview(rgb_edit, 0u, &preview, NULL) ==
                      QW_STATUS_OK &&
                      preview.width == 64u && preview.height == 64u &&
                      preview.pixels != NULL &&
                      preview.pixels_size == 64u * 64u * 3u,
                  "RGB preview returns 64x64 RGB pixels");
            qw_pdf_edit_scan_preview_destroy(&preview);
        } else {
            CHECK(qw_pdf_edit_scan_preview(rgb_edit, 0u, &preview, NULL) ==
                      QW_STATUS_ERR_UNSUPPORTED,
                  "RGB preview refuses without a FOUND detection");
            CHECK(all_zero(&preview, sizeof(preview)), "RGB preview zeroed");
        }
        qw_pdf_edit_close(rgb_edit);
        free(rgb);
    }

    /* Non-eligible multi-draw page: detect reports eligibility reason, and
     * preview/apply refuse without mutation. */
    {
        uint8_t *mixed = NULL;
        size_t mixed_size = 0u;
        QwPdfEdit *mixed_edit;
        CHECK(read_file(QW_PDF_EDIT_SCAN_RGB_GRAY, &mixed, &mixed_size),
              "read rgb-and-gray fixture");
        mixed_edit = open_edit(mixed, mixed_size);
        CHECK(mixed_edit != NULL, "open rgb-and-gray");
        memset(&detect, 0, sizeof(detect));
        detect.struct_size = sizeof(detect);
        CHECK(qw_pdf_edit_scan_detect(mixed_edit, 0u, &detect, NULL) ==
                  QW_STATUS_OK,
              "non-eligible detect still completes");
        CHECK(detect.eligible == 0 && detect.reason != NULL &&
                  strcmp(detect.reason, "scan.no_page_covering_image") == 0,
              "detect reports eligibility reason");
        memset(&preview, 0, sizeof(preview));
        preview.struct_size = sizeof(preview);
        CHECK(qw_pdf_edit_scan_preview(mixed_edit, 0u, &preview, NULL) ==
                  QW_STATUS_ERR_UNSUPPORTED,
              "non-eligible preview refused");
        CHECK(all_zero(&preview, sizeof(preview)), "non-eligible preview zeroed");
        memset(&apply_info, 0xA5, sizeof(apply_info));
        apply_info.struct_size = sizeof(apply_info);
        CHECK(qw_pdf_edit_scan_apply(mixed_edit, 0u, &apply_info, NULL, NULL) ==
                  QW_STATUS_ERR_UNSUPPORTED,
              "non-eligible apply refused");
        CHECK(all_zero(&apply_info, sizeof(apply_info)),
              "non-eligible apply zeroed");
        CHECK(qw_pdf_edit_can_undo(mixed_edit) == 0,
              "non-eligible apply adds no history");
        qw_pdf_edit_close(mixed_edit);
        free(mixed);
    }

    qw_pdf_edit_scan_preview_destroy(&preview);
    qw_pdf_edit_scan_preview_destroy(NULL);
    qw_pdf_edit_scan_preview_destroy(&preview);
    qw_pdf_edit_close(edit);
    free(baseline);
    free(input);
    if (failures != 0) {
        fprintf(stderr, "pdf_edit_scan_deskew_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("pdf_edit_scan_deskew_test passed\n");
    return 0;
}
