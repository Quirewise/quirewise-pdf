/* ALG3 expanded-canvas scan preview/apply over the R2 resized Gray API. */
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

static int all_zero(const void *data, size_t size)
{
    const uint8_t *bytes = (const uint8_t *)data;
    size_t i;
    for (i = 0u; i < size; i++) {
        if (bytes[i] != 0u) return 0;
    }
    return 1;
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
    uint8_t *baseline = NULL;
    size_t baseline_size = 0u;
    uint8_t *out = NULL;
    size_t out_size = 0u;
    QwPdfEdit *edit;
    QwPdfEditDraw before;
    QwPdfEditDraw after;
    QwPdfEditScanPreview cropped;
    QwPdfEditScanPreview expanded;
    QwPdfEditScanApplyInfo apply_info;
    QwPdfEditChange change;
    const uint8_t *pixels = NULL;
    size_t pixel_size = 0u;
    QwReport *report;
    QwStatus st;

    CHECK(read_file(QW_PDF_EDIT_EXPANDED_SKEW, &input, &input_size),
          "read scan-skew fixture");
    edit = open_edit(input, input_size);
    CHECK(edit != NULL, "open editor");
    CHECK(qw_pdf_edit_find_draw(edit, 0u, &before) == QW_STATUS_OK &&
              before.width == 160u && before.height == 120u,
          "original 160x120 draw");
    CHECK(write_pdf(edit, &baseline, &baseline_size), "write baseline");
    memset(&cropped, 0, sizeof(cropped));
    cropped.struct_size = sizeof(cropped);
    CHECK(qw_pdf_edit_scan_preview(edit, 0u, &cropped, NULL) == QW_STATUS_OK,
          "cropped preview still works");

    memset(&expanded, 0, sizeof(expanded));
    expanded.struct_size = sizeof(expanded);
    report = qw_report_create();
    st = qw_pdf_edit_scan_preview_expanded(edit, 0u, &expanded, report);
    CHECK(st == QW_STATUS_OK && !qw_report_failed(report),
          "expanded preview succeeds");
    qw_report_destroy(report);
    CHECK(expanded.pixels != NULL && expanded.width == expanded.rotated_width &&
              expanded.height == expanded.rotated_height,
          "expanded preview returns the full rotated canvas");
    CHECK(expanded.width >= 160u && expanded.height >= 120u &&
              (expanded.width > 160u || expanded.height > 120u),
          "expanded dimensions cover the rotated bounds");
    CHECK(expanded.crop_x == 0u && expanded.crop_y == 0u &&
              expanded.pixels_size == (size_t)expanded.width * expanded.height,
          "expanded preview has no crop and complete pixel size");
    CHECK(expanded.source_width == 160u && expanded.source_height == 120u,
          "source dimensions retained");
    CHECK(strcmp(expanded.reason, "scan.preview_expanded_ready") == 0,
          "expanded preview reason token");
    CHECK(expanded.correction_angle_degrees ==
              cropped.correction_angle_degrees,
          "same correction angle as cropped preview");
    {
        uint32_t crop_x = (expanded.width - 160u) / 2u;
        uint32_t crop_y = (expanded.height - 120u) / 2u;
        uint32_t row;
        int center_matches = 1;
        for (row = 0u; row < 120u; row++) {
            size_t expanded_offset =
                ((size_t)(crop_y + row) * expanded.width + crop_x);
            size_t cropped_offset = (size_t)row * 160u;
            if (memcmp(expanded.pixels + expanded_offset,
                       cropped.pixels + cropped_offset, 160u) != 0) {
                center_matches = 0;
                break;
            }
        }
        CHECK(center_matches,
              "center window of expanded preview equals cropped preview");
    }
    CHECK(write_pdf(edit, &out, &out_size) && out_size == baseline_size &&
              memcmp(out, baseline, baseline_size) == 0,
          "expanded preview leaves PDF bytes unchanged");
    free(out); out = NULL; out_size = 0u;

    memset(&apply_info, 0, sizeof(apply_info));
    apply_info.struct_size = sizeof(apply_info);
    report = qw_report_create();
    st = qw_pdf_edit_scan_apply_expanded(edit, 0u, &apply_info, &change,
                                         report);
    CHECK(st == QW_STATUS_OK && !qw_report_failed(report),
          "expanded apply succeeds");
    qw_report_destroy(report);
    CHECK(apply_info.width == expanded.width &&
              apply_info.height == expanded.height,
          "apply info reports expanded dimensions");
    CHECK(apply_info.draw_instance_id == before.instance_id,
          "apply keeps draw id");
    CHECK(change.content_offset > before.content_offset,
          "R2 wrapper shifts content offset");
    CHECK(qw_pdf_edit_find_draw(edit, before.instance_id, &after) ==
                  QW_STATUS_OK &&
              after.width == expanded.width &&
              after.height == expanded.height && after.editable,
          "draw has expanded dimensions and remains editable");
    CHECK(qw_pdf_edit_read_pixels(edit, before.instance_id, &pixels,
                                  &pixel_size, NULL) == QW_STATUS_OK &&
              pixel_size == expanded.pixels_size &&
              memcmp(pixels, expanded.pixels, pixel_size) == 0,
          "expanded applied pixels equal expanded preview pixels");
    CHECK(write_pdf(edit, &out, &out_size), "write expanded PDF");
    CHECK(contains(out, out_size, " cm /") && contains(out, out_size, " Q"),
          "written expanded content carries the R2 wrapper");
    CHECK(contains(out, out_size, "/DeviceGray") &&
              !contains(out, out_size, "/SMask"),
          "expanded PDF is plain DeviceGray");
    free(out); out = NULL; out_size = 0u;

    report = qw_report_create();
    CHECK(qw_pdf_edit_undo(edit, report) == QW_STATUS_OK,
          "undo expanded apply");
    qw_report_destroy(report);
    CHECK(write_pdf(edit, &out, &out_size) && out_size == baseline_size &&
              memcmp(out, baseline, baseline_size) == 0,
          "undo expanded apply restores baseline bytes");
    free(out); out = NULL; out_size = 0u;
    report = qw_report_create();
    CHECK(qw_pdf_edit_redo(edit, report) == QW_STATUS_OK,
          "redo expanded apply");
    qw_report_destroy(report);
    CHECK(qw_pdf_edit_read_pixels(edit, before.instance_id, &pixels,
                                  &pixel_size, NULL) == QW_STATUS_OK &&
              memcmp(pixels, expanded.pixels, expanded.pixels_size) == 0,
          "redo restores expanded pixels");

    {
        QwBuffer project;
        QwPdfEdit *replay = NULL;
        qw_buffer_init(&project);
        report = qw_report_create();
        CHECK(qw_pdf_edit_save_project(edit, &project, report) == QW_STATUS_OK,
              "save project with expanded event 11");
        CHECK(qw_pdf_edit_open_project(project.data, project.size, NULL,
                                       report, &replay) == QW_STATUS_OK,
              "open project with expanded event 11");
        qw_report_destroy(report);
        if (replay != NULL) {
            const uint8_t *rp = NULL;
            size_t rs = 0u;
            CHECK(qw_pdf_edit_read_pixels(replay, before.instance_id, &rp, &rs,
                                          NULL) == QW_STATUS_OK &&
                      rs == expanded.pixels_size &&
                      memcmp(rp, expanded.pixels, rs) == 0,
                  "project replay rebuilds expanded pixels");
            qw_pdf_edit_close(replay);
        }
        qw_buffer_free(&project);
    }

    /* Error/zero-output contract for expanded variants. */
    {
        QwPdfEditScanPreview bad_preview;
        QwPdfEditScanApplyInfo bad_apply;
        memset(&bad_preview, 0xA5, sizeof(bad_preview));
        bad_preview.struct_size = 1u;
        CHECK(qw_pdf_edit_scan_preview_expanded(edit, 0u, &bad_preview, NULL) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT,
              "expanded preview rejects bad struct_size");
        CHECK(all_zero(&bad_preview, sizeof(bad_preview)),
              "bad expanded preview zeroed");
        memset(&bad_apply, 0xA5, sizeof(bad_apply));
        bad_apply.struct_size = 1u;
        CHECK(qw_pdf_edit_scan_apply_expanded(edit, 0u, &bad_apply, NULL,
                                              NULL) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT,
              "expanded apply rejects bad struct_size");
        CHECK(all_zero(&bad_apply, sizeof(bad_apply)),
              "bad expanded apply zeroed");
    }
    qw_pdf_edit_scan_preview_destroy(&cropped);
    qw_pdf_edit_scan_preview_destroy(&expanded);
    qw_pdf_edit_close(edit);
    free(baseline); baseline = NULL; baseline_size = 0u;
    free(input); input = NULL; input_size = 0u;

    /* Blank page remains refused in expanded mode. */
    CHECK(read_file(QW_PDF_EDIT_EXPANDED_BLANK, &input, &input_size),
          "read blank fixture");
    edit = open_edit(input, input_size);
    CHECK(edit != NULL, "open blank editor");
    memset(&expanded, 0, sizeof(expanded));
    expanded.struct_size = sizeof(expanded);
    CHECK(qw_pdf_edit_scan_preview_expanded(edit, 0u, &expanded, NULL) ==
              QW_STATUS_ERR_UNSUPPORTED,
          "blank expanded preview refused");
    CHECK(all_zero(&expanded, sizeof(expanded)) && expanded.pixels == NULL,
          "blank expanded preview zeroed");
    memset(&apply_info, 0xA5, sizeof(apply_info));
    apply_info.struct_size = sizeof(apply_info);
    CHECK(qw_pdf_edit_scan_apply_expanded(edit, 0u, &apply_info, NULL, NULL) ==
              QW_STATUS_ERR_UNSUPPORTED,
          "blank expanded apply refused");
    CHECK(all_zero(&apply_info, sizeof(apply_info)),
          "blank expanded apply zeroed");
    CHECK(qw_pdf_edit_can_undo(edit) == 0,
          "blank expanded apply adds no history");
    qw_pdf_edit_close(edit);
    free(input); input = NULL; input_size = 0u;

    CHECK(read_file(QW_PDF_EDIT_EXPANDED_RGB, &input, &input_size),
          "read rgb fixture");
    edit = open_edit(input, input_size);
    CHECK(edit != NULL, "open rgb editor");
    {
        QwPdfEditScanDetection rgbdet;
        memset(&rgbdet, 0, sizeof(rgbdet));
        rgbdet.struct_size = sizeof(rgbdet);
        CHECK(qw_pdf_edit_scan_detect(edit, 0u, &rgbdet, NULL) ==
                  QW_STATUS_OK &&
                  rgbdet.eligible == 1 && rgbdet.width == 64u &&
                  rgbdet.height == 64u,
              "RGB detect supported for the 64x64 fixture");
        memset(&expanded, 0, sizeof(expanded));
        expanded.struct_size = sizeof(expanded);
        if (rgbdet.detected == 1) {
            CHECK(qw_pdf_edit_scan_preview_expanded(edit, 0u, &expanded,
                                                    NULL) == QW_STATUS_OK &&
                      expanded.crop_x == 0u && expanded.crop_y == 0u &&
                      expanded.pixels != NULL &&
                      expanded.pixels_size ==
                          (size_t)expanded.width * expanded.height * 3u,
                  "RGB expanded preview returns the full RGB canvas");
            qw_pdf_edit_scan_preview_destroy(&expanded);
        } else {
            CHECK(qw_pdf_edit_scan_preview_expanded(edit, 0u, &expanded,
                                                    NULL) ==
                      QW_STATUS_ERR_UNSUPPORTED &&
                      all_zero(&expanded, sizeof(expanded)),
                  "RGB expanded preview refuses without FOUND and zeroes "
                  "output");
        }
    }
    qw_pdf_edit_close(edit);
    free(input); input = NULL; input_size = 0u;

    CHECK(read_file(QW_PDF_EDIT_EXPANDED_RGB_GRAY, &input, &input_size),
          "read rgb-and-gray fixture");
    edit = open_edit(input, input_size);
    CHECK(edit != NULL, "open non-eligible editor");
    memset(&expanded, 0xA5, sizeof(expanded));
    expanded.struct_size = sizeof(expanded);
    CHECK(qw_pdf_edit_scan_preview_expanded(edit, 0u, &expanded, NULL) ==
              QW_STATUS_ERR_UNSUPPORTED,
          "non-eligible expanded preview refused");
    CHECK(all_zero(&expanded, sizeof(expanded)),
          "non-eligible expanded preview zeroed");
    qw_pdf_edit_close(edit);
    free(input);

    if (failures != 0) {
        fprintf(stderr, "pdf_edit_scan_expanded_test: %d failure(s)\n",
                failures);
        return 1;
    }
    printf("pdf_edit_scan_expanded_test passed\n");
    return 0;
}
