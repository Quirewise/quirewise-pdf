/* ALG3 R2: resized Gray replacement with draw-local scale/center wrapper. */
#include "quirewise/pdf/pdf_edit.h"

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

static void fill_pattern(uint8_t *data, size_t count, unsigned seed)
{
    size_t i;
    for (i = 0u; i < count; i++) {
        data[i] = (uint8_t)((i * 37u + seed * 11u + (i >> 3)) & 255u);
    }
}

int main(void)
{
    uint8_t *input = NULL;
    size_t input_size = 0u;
    uint8_t *baseline = NULL;
    size_t baseline_size = 0u;
    QwPdfEdit *edit = NULL;
    QwPdfEditDraw before;
    QwPdfEditDraw after;
    QwPdfEditGray8Alpha block;
    QwPdfEditChange change;
    QwPdfEditChange unchanged;
    const uint8_t *pixels = NULL;
    size_t pixel_size = 0u;
    uint8_t *gray = NULL;
    uint8_t *alpha = NULL;
    uint8_t *out = NULL;
    size_t out_size = 0u;
    QwReport *report;
    QwStatus st;

    CHECK(read_file(QW_PDF_EDIT_RESIZE_SKEW, &input, &input_size),
          "read scan-skew fixture");
    edit = open_edit(input, input_size);
    CHECK(edit != NULL, "open scan-skew editor");
    CHECK(qw_pdf_edit_find_draw(edit, 0u, &before) == QW_STATUS_OK,
          "find original draw");
    CHECK(before.width == 160u && before.height == 120u &&
              before.components == 1 && before.editable,
          "original draw is 160x120 DeviceGray");
    CHECK(write_pdf(edit, &baseline, &baseline_size), "write baseline PDF");

    gray = (uint8_t *)malloc(165u * 127u);
    alpha = (uint8_t *)malloc(165u * 127u);
    CHECK(gray != NULL && alpha != NULL, "allocate resized blocks");
    fill_pattern(gray, 165u * 127u, 3u);
    fill_pattern(alpha, 165u * 127u, 9u);
    memset(&block, 0, sizeof(block));
    block.width = 165u;
    block.height = 127u;
    block.gray = gray;
    block.gray_size = 165u * 127u;
    block.alpha = NULL;
    block.alpha_size = 0u;

    report = qw_report_create();
    st = qw_pdf_edit_replace_draw_gray8_alpha_resized(
        edit, before.instance_id, &block, &change, report);
    CHECK(st == QW_STATUS_OK && !qw_report_failed(report),
          "resized gray+alpha replacement succeeds");
    qw_report_destroy(report);
    CHECK(change.instance_id == before.instance_id,
          "change reports the target draw id");
    CHECK(change.content_offset > before.content_offset,
          "content offset shifts after the inserted wrapper");
    CHECK(change.new_image_object != 0 && change.new_resource_name[0] != '\0',
          "new image and fresh resource name are reported");
    CHECK(qw_pdf_edit_find_draw(edit, before.instance_id, &after) == QW_STATUS_OK,
          "find draw after resize");
    CHECK(after.width == 165u && after.height == 127u &&
              after.components == 1 && after.editable,
          "resized draw is 165x127 DeviceGray and editable");
    CHECK(after.content_offset == change.content_offset &&
              after.operator_offset > before.operator_offset,
          "enumeration reflects shifted wrapper offsets");
    CHECK(strlen(after.resource_name) == strlen(before.resource_name),
          "resource token length is preserved");
    CHECK(qw_pdf_edit_read_pixels(edit, before.instance_id, &pixels,
                                  &pixel_size, NULL) == QW_STATUS_OK &&
              pixel_size == 165u * 127u &&
              memcmp(pixels, gray, pixel_size) == 0,
          "resized gray pixels read back exactly");

    CHECK(write_pdf(edit, &out, &out_size), "write resized PDF");
    CHECK(contains(out, out_size, " cm /") && contains(out, out_size, " Q"),
          "written content carries the scale wrapper");
    CHECK(contains(out, out_size, "/DeviceGray") &&
              !contains(out, out_size, "/SMask"),
          "opaque resized PDF stays plain DeviceGray without SMask");
    free(out); out = NULL; out_size = 0u;

    report = qw_report_create();
    CHECK(qw_pdf_edit_undo(edit, report) == QW_STATUS_OK,
          "undo resized replacement");
    qw_report_destroy(report);
    CHECK(write_pdf(edit, &out, &out_size), "write after undo");
    CHECK(out_size == baseline_size &&
              memcmp(out, baseline, baseline_size) == 0,
          "undo restores baseline PDF bytes exactly");
    free(out); out = NULL; out_size = 0u;
    report = qw_report_create();
    CHECK(qw_pdf_edit_redo(edit, report) == QW_STATUS_OK,
          "redo resized replacement");
    qw_report_destroy(report);
    CHECK(qw_pdf_edit_read_pixels(edit, before.instance_id, &pixels,
                                  &pixel_size, NULL) == QW_STATUS_OK &&
              memcmp(pixels, gray, pixel_size) == 0,
          "redo restores resized pixels");

    /* The same-size API still rejects a different-size block. */
    block.width = 160u;
    block.height = 120u;
    block.gray_size = 160u * 120u;
    block.alpha = NULL;
    block.alpha_size = 0u;
    memset(&unchanged, 0x5A, sizeof(unchanged));
    memcpy(&change, &unchanged, sizeof(change));
    CHECK(qw_pdf_edit_replace_draw_gray8_alpha(edit, before.instance_id,
                                               &block, &change, NULL) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "same-size API still rejects dimension mismatch");
    CHECK(memcmp(&change, &unchanged, sizeof(change)) == 0,
          "failed same-size replacement leaves out_change untouched");
    CHECK(qw_pdf_edit_read_pixels(edit, before.instance_id, &pixels,
                                  &pixel_size, NULL) == QW_STATUS_OK &&
              pixel_size == 165u * 127u,
          "failed same-size replacement does not mutate the draw");

    /* Project replay stores the new dimensions in event 11 and rebuilds the
     * wrapper deterministically. */
    {
        QwBuffer project;
        QwPdfEdit *replay = NULL;
        qw_buffer_init(&project);
        report = qw_report_create();
        CHECK(qw_pdf_edit_save_project(edit, &project, report) == QW_STATUS_OK,
              "save project with resized event 11");
        CHECK(qw_pdf_edit_open_project(project.data, project.size, NULL, report,
                                       &replay) == QW_STATUS_OK,
              "open project with resized event 11");
        qw_report_destroy(report);
        if (replay != NULL) {
            const uint8_t *rp = NULL;
            size_t rs = 0u;
            CHECK(qw_pdf_edit_read_pixels(replay, before.instance_id, &rp, &rs,
                                          NULL) == QW_STATUS_OK &&
                      rs == 165u * 127u &&
                      memcmp(rp, gray, rs) == 0,
                  "project replay reconstructs resized pixels");
            report = qw_report_create();
            CHECK(qw_pdf_edit_undo(replay, report) == QW_STATUS_OK,
                  "undo replayed resized event");
            qw_report_destroy(report);
            CHECK(write_pdf(replay, &out, &out_size), "write replay undo");
            CHECK(out_size == baseline_size &&
                      memcmp(out, baseline, baseline_size) == 0,
                  "replay undo restores baseline bytes");
            free(out); out = NULL; out_size = 0u;
            qw_pdf_edit_close(replay);
        }
        qw_buffer_free(&project);
    }

    /* Invalid resized inputs are atomic. */
    {
        QwPdfEditGray8Alpha bad;
        uint8_t dummy[4] = {1u, 2u, 3u, 4u};
        memset(&bad, 0, sizeof(bad));
        bad.gray = dummy;
        bad.width = 0u;
        bad.height = 1u;
        bad.gray_size = 0u;
        CHECK(qw_pdf_edit_replace_draw_gray8_alpha_resized(
                  edit, before.instance_id, &bad, NULL, NULL) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT,
              "zero width rejected");
        bad.width = 4u;
        bad.height = 4u;
        bad.gray_size = 4u;
        CHECK(qw_pdf_edit_replace_draw_gray8_alpha_resized(
                  edit, before.instance_id, &bad, NULL, NULL) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT,
              "short gray size rejected");
        bad.width = 4u;
        bad.height = 4u;
        bad.gray_size = 16u;
        CHECK(qw_pdf_edit_replace_draw_gray8_alpha_resized(
                  edit, 999u, &bad, NULL, NULL) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT,
              "unknown id rejected");
    }
    {
        QwPdfEdit *alpha_edit = open_edit(input, input_size);
        QwPdfEditDraw alpha_draw;
        const uint8_t *alpha_pixels = NULL;
        size_t alpha_pixels_size = 0u;
        CHECK(alpha_edit != NULL, "open fresh editor for resized SMask");
        block.width = 165u;
        block.height = 127u;
        block.gray = gray;
        block.gray_size = 165u * 127u;
        block.alpha = alpha;
        block.alpha_size = 165u * 127u;
        CHECK(qw_pdf_edit_replace_draw_gray8_alpha_resized(
                  alpha_edit, 0u, &block, NULL, NULL) == QW_STATUS_OK,
              "resized gray+alpha replacement succeeds");
        CHECK(qw_pdf_edit_find_draw(alpha_edit, 0u, &alpha_draw) ==
                      QW_STATUS_OK &&
                  alpha_draw.width == 165u && alpha_draw.height == 127u &&
                  alpha_draw.components == 1 && alpha_draw.editable == 0,
              "resized SMask target is DeviceGray and non-editable");
        CHECK(write_pdf(alpha_edit, &out, &out_size), "write resized SMask");
        CHECK(contains(out, out_size, "/DeviceGray") &&
                  contains(out, out_size, "/SMask"),
              "resized SMask PDF carries DeviceGray and SMask");
        free(out); out = NULL; out_size = 0u;
        CHECK(qw_pdf_edit_read_pixels(alpha_edit, 0u, &alpha_pixels,
                                      &alpha_pixels_size, NULL) ==
                  QW_STATUS_ERR_UNSUPPORTED,
              "resized SMask target refuses pixel reads");
        report = qw_report_create();
        CHECK(qw_pdf_edit_undo(alpha_edit, report) == QW_STATUS_OK,
              "undo resized SMask replacement");
        qw_report_destroy(report);
        CHECK(write_pdf(alpha_edit, &out, &out_size) &&
                  out_size == baseline_size &&
                  memcmp(out, baseline, baseline_size) == 0,
              "undo resized SMask restores baseline bytes");
        free(out); out = NULL; out_size = 0u;
        qw_pdf_edit_close(alpha_edit);
    }
    qw_pdf_edit_close(edit);
    free(gray); free(alpha);
    free(baseline); baseline = NULL; baseline_size = 0u;
    free(input); input = NULL; input_size = 0u;

    /* Multi-draw page: resizing one draw migrates offsets and leaves the
     * other draw readable. */
    {
        uint8_t *multi = NULL;
        size_t multi_size = 0u;
        QwPdfEdit *multi_edit;
        QwPdfEditDraw gray_draw;
        QwPdfEditDraw rgb_draw;
        int found_gray = 0, found_rgb = 0;
        size_t i;
        uint8_t rgb_before[16u * 16u * 3u];
        const uint8_t *rgb_pixels = NULL;
        size_t rgb_size = 0u;
        uint8_t *small_gray = NULL;
        QwPdfEditGray8Alpha small;
        QwPdfEditChange multi_change;
        CHECK(read_file(QW_PDF_EDIT_RESIZE_RGB_GRAY, &multi, &multi_size),
              "read rgb-and-gray fixture");
        multi_edit = open_edit(multi, multi_size);
        CHECK(multi_edit != NULL, "open multi-draw editor");
        memset(&gray_draw, 0, sizeof(gray_draw));
        memset(&rgb_draw, 0, sizeof(rgb_draw));
        for (i = 0u; i < 2u; i++) {
            QwPdfEditDraw item;
            if (qw_pdf_edit_draw_at(multi_edit, i, &item) == QW_STATUS_OK) {
                if (item.components == 1 && item.editable) {
                    gray_draw = item; found_gray = 1;
                } else if (item.components == 3 && item.editable) {
                    rgb_draw = item; found_rgb = 1;
                }
            }
        }
        CHECK(found_gray && found_rgb, "found both editable draws");
        if (found_gray && found_rgb) {
            CHECK(qw_pdf_edit_read_pixels(multi_edit, rgb_draw.instance_id,
                                          &rgb_pixels, &rgb_size, NULL) ==
                      QW_STATUS_OK && rgb_size == sizeof(rgb_before),
                  "read RGB draw before resize");
            if (rgb_size == sizeof(rgb_before)) {
                memcpy(rgb_before, rgb_pixels, sizeof(rgb_before));
            }
            small_gray = (uint8_t *)malloc(12u * 10u);
            CHECK(small_gray != NULL, "allocate gray resize block");
            fill_pattern(small_gray, 12u * 10u, 5u);
            memset(&small, 0, sizeof(small));
            small.width = 12u;
            small.height = 10u;
            small.gray = small_gray;
            small.gray_size = 12u * 10u;
            memset(&multi_change, 0, sizeof(multi_change));
            CHECK(qw_pdf_edit_replace_draw_gray8_alpha_resized(
                      multi_edit, gray_draw.instance_id, &small,
                      &multi_change, NULL) ==
                      QW_STATUS_OK,
                  "resize gray draw in two-draw page");
            {
                QwPdfEditDraw gray_after;
                CHECK(qw_pdf_edit_find_draw(multi_edit, gray_draw.instance_id,
                                            &gray_after) == QW_STATUS_OK &&
                          gray_after.width == 12u && gray_after.height == 10u,
                      "resized gray draw remains findable");
                CHECK(gray_after.content_offset == multi_change.content_offset &&
                          multi_change.content_offset >
                              gray_draw.content_offset,
                      "resized gray offset matches the reported shift");
            }
            CHECK(qw_pdf_edit_read_pixels(multi_edit, rgb_draw.instance_id,
                                          &rgb_pixels, &rgb_size, NULL) ==
                      QW_STATUS_OK && rgb_size == sizeof(rgb_before) &&
                      memcmp(rgb_pixels, rgb_before, sizeof(rgb_before)) == 0,
                  "other RGB draw stays readable with unchanged pixels");
            CHECK(write_pdf(multi_edit, &out, &out_size),
                  "write multi-draw resized PDF");
            free(out); out = NULL; out_size = 0u;
            free(small_gray);
        }
        qw_pdf_edit_close(multi_edit);
        free(multi);
    }

    if (failures != 0) {
        fprintf(stderr, "pdf_edit_resize_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("pdf_edit_resize_test passed\n");
    return 0;
}
