/* ALG3 image rewrite orientation/interpolation semantics:
 * - /Interpolate on the target image is preserved on every replacement
 *   (image8 lossless/JPEG path and the RGBA+SMask path), untouched when absent;
 * - orientation stays placement-driven: replacing a draw with a flipped CTM
 *   keeps the original `q ... cm` placement bytes and only renames the draw
 *   token;
 * - crop/perspective/dewarp are not applicable to non-eligible pages:
 *   scan preview/apply refuse with pdf/scan_not_eligible and no state change. */
#include "quirewise/pdf/pdf_edit.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef QW_PDF_EDIT_FLAGS_DIR
#  define QW_PDF_EDIT_FLAGS_DIR "tests/fixtures/edit"
#endif
#ifndef QW_PDF_EDIT_FLAG_FLIPPED
#  define QW_PDF_EDIT_FLAG_FLIPPED "tests/fixtures/edit/flipped-draw.pdf"
#endif
#ifndef QW_PDF_EDIT_FLAG_RGB_GRAY
#  define QW_PDF_EDIT_FLAG_RGB_GRAY "tests/fixtures/edit/rgb-and-gray.pdf"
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

static int bytes_equal(const uint8_t *a, size_t as, const uint8_t *b, size_t bs)
{
    return as == bs && (as == 0u || memcmp(a, b, as) == 0);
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

static void test_interpolate(const char *file, const char *needle)
{
    char path[1024];
    uint8_t *input = NULL, *baseline = NULL, *out = NULL, *again = NULL;
    uint8_t *after_alpha = NULL;
    size_t input_size = 0u, baseline_size = 0u, out_size = 0u, again_size = 0u;
    size_t after_alpha_size = 0u;
    QwPdfEdit *edit;
    QwPdfEditDraw draw, after;
    QwPdfEditImage8 image8;
    QwPdfEditRgba8 rgba;
    QwPdfEditChange change;
    uint8_t *synth, *rgba_pixels;
    const uint8_t *pixels = NULL;
    size_t pixel_size = 0u, n;
    size_t i;
    QwStatus st;

    snprintf(path, sizeof(path), "%s/%s", QW_PDF_EDIT_FLAGS_DIR, file);
    CHECK(read_file(path, &input, &input_size) != 0, "read interpolate fixture");
    edit = open_edit(input, input_size);
    CHECK(edit != NULL, "open interpolate fixture");
    if (edit == NULL) { free(input); return; }
    memset(&draw, 0, sizeof(draw));
    CHECK(qw_pdf_edit_draw_at(edit, 0u, &draw) == QW_STATUS_OK &&
              draw.editable == 1 && draw.width == 8u && draw.height == 8u &&
              draw.components == 3,
          "interpolate fixture draw is editable 8x8 RGB");
    n = (size_t)draw.width * draw.height * 3u;
    synth = (uint8_t *)malloc(n);
    rgba_pixels = (uint8_t *)malloc((size_t)draw.width * draw.height * 4u);
    CHECK(synth != NULL && rgba_pixels != NULL, "allocate replacement samples");
    for (i = 0u; i < n; i++) synth[i] = (uint8_t)((i * 11u + 3u) & 0xFFu);
    for (i = 0u; i < (size_t)draw.width * draw.height; i++) {
        rgba_pixels[i * 4u + 0u] = synth[i * 3u + 0u];
        rgba_pixels[i * 4u + 1u] = synth[i * 3u + 1u];
        rgba_pixels[i * 4u + 2u] = synth[i * 3u + 2u];
        rgba_pixels[i * 4u + 3u] = (uint8_t)(96u + (i * 7u) % 100u);
    }
    CHECK(write_pdf(edit, &baseline, &baseline_size) &&
              contains(baseline, baseline_size, needle),
          "baseline image XObject carries the interpolate flag");

    memset(&image8, 0, sizeof(image8));
    image8.struct_size = sizeof(image8);
    image8.width = draw.width;
    image8.height = draw.height;
    image8.components = 3;
    image8.samples = synth;
    image8.samples_size = n;
    image8.encoding = QW_PDF_EDIT_IMAGE_ENCODING_LOSSLESS;
    memset(&change, 0, sizeof(change));
    st = qw_pdf_edit_replace_draw_image8(edit, draw.instance_id, &image8,
                                         &change, NULL);
    CHECK(st == QW_STATUS_OK, "image8 lossless replace on flag fixture");
    CHECK(qw_pdf_edit_read_pixels(edit, draw.instance_id, &pixels,
                                  &pixel_size, NULL) == QW_STATUS_OK &&
              pixel_size == n && pixels != NULL &&
              memcmp(pixels, synth, n) == 0,
          "replacement pixels equal samples");
    CHECK(write_pdf(edit, &out, &out_size) &&
              contains(out, out_size, needle),
          "image8 replacement keeps the interpolate flag");
    /* Reopen the written PDF and replace again: the flag must survive the
     * second generation as well (it is taken from the current target image). */
    {
        QwPdfEdit *reopened = open_edit(out, out_size);
        QwPdfEditDraw rd;
        QwPdfEditImage8 second;
        CHECK(reopened != NULL &&
                  qw_pdf_edit_draw_at(reopened, 0u, &rd) == QW_STATUS_OK,
              "reopen flagged PDF");
        if (reopened != NULL) {
            memset(&second, 0, sizeof(second));
            second.struct_size = sizeof(second);
            second.width = rd.width;
            second.height = rd.height;
            second.components = 3;
            second.samples = synth;
            second.samples_size = n;
            second.encoding = QW_PDF_EDIT_IMAGE_ENCODING_LOSSLESS;
            CHECK(qw_pdf_edit_replace_draw_image8(reopened, rd.instance_id,
                                                  &second, NULL, NULL) ==
                      QW_STATUS_OK,
                  "second-generation image8 replace");
            CHECK(write_pdf(reopened, &again, &again_size) &&
                      contains(again, again_size, needle),
                  "second-generation replacement keeps the interpolate flag");
            qw_pdf_edit_close(reopened);
        }
    }
    CHECK(qw_pdf_edit_undo(edit, NULL) == QW_STATUS_OK, "undo lossless replace");
    CHECK(write_pdf(edit, &again, &again_size) &&
              bytes_equal(again, again_size, baseline, baseline_size),
          "undo restores baseline bytes");
    free(again); again = NULL; again_size = 0u;

    /* RGBA+SMask replacement path also preserves the flag. */
    memset(&rgba, 0, sizeof(rgba));
    rgba.width = draw.width;
    rgba.height = draw.height;
    rgba.pixels = rgba_pixels;
    rgba.size = (size_t)draw.width * draw.height * 4u;
    st = qw_pdf_edit_replace_draw_rgba8_alpha(edit, draw.instance_id, &rgba,
                                              NULL, NULL);
    CHECK(st == QW_STATUS_OK, "alpha replacement on flag fixture");
    CHECK(write_pdf(edit, &after_alpha, &after_alpha_size) &&
              contains(after_alpha, after_alpha_size, needle) &&
              contains(after_alpha, after_alpha_size, "/SMask"),
          "alpha replacement keeps the flag and writes /SMask");
    CHECK(qw_pdf_edit_undo(edit, NULL) == QW_STATUS_OK &&
              qw_pdf_edit_draw_at(edit, 0u, &after) == QW_STATUS_OK &&
              after.editable == 1,
          "undo restores the readable flag fixture");
    free(after_alpha);
    free(synth);
    free(rgba_pixels);
    free(out);
    free(again);
    free(baseline);
    free(input);
    qw_pdf_edit_close(edit);
}

static void test_flipped_orientation(void)
{
    uint8_t *input = NULL, *baseline = NULL, *out = NULL, *undone = NULL;
    size_t input_size = 0u, baseline_size = 0u, out_size = 0u, undone_size = 0u;
    QwPdfEdit *edit;
    QwPdfEditDraw draw;
    QwPdfEditImage8 image8;
    QwPdfEditChange change;
    uint8_t *synth;
    const uint8_t *pixels = NULL;
    size_t pixel_size = 0u, n, i;

    CHECK(read_file(QW_PDF_EDIT_FLAG_FLIPPED, &input, &input_size),
          "read flipped-draw fixture");
    edit = open_edit(input, input_size);
    CHECK(edit != NULL, "open flipped-draw fixture");
    if (edit == NULL) { free(input); return; }
    memset(&draw, 0, sizeof(draw));
    CHECK(qw_pdf_edit_draw_at(edit, 0u, &draw) == QW_STATUS_OK &&
              draw.editable == 1,
          "flipped-CTM draw is editable");
    n = (size_t)draw.width * draw.height * (size_t)draw.components;
    synth = (uint8_t *)malloc(n);
    CHECK(synth != NULL, "allocate flipped replacement samples");
    for (i = 0u; i < n; i++) synth[i] = (uint8_t)((i * 13u + 5u) & 0xFFu);
    CHECK(write_pdf(edit, &baseline, &baseline_size) &&
              contains(baseline, baseline_size, "q 16 0 0 -16 10 50 cm"),
          "baseline keeps the flipped placement CTM");
    memset(&image8, 0, sizeof(image8));
    image8.struct_size = sizeof(image8);
    image8.width = draw.width;
    image8.height = draw.height;
    image8.components = draw.components;
    image8.samples = synth;
    image8.samples_size = n;
    image8.encoding = QW_PDF_EDIT_IMAGE_ENCODING_LOSSLESS;
    memset(&change, 0, sizeof(change));
    CHECK(qw_pdf_edit_replace_draw_image8(edit, draw.instance_id, &image8,
                                          &change, NULL) == QW_STATUS_OK,
          "replace the flipped-CTM draw");
    CHECK(change.new_resource_name[0] != '\0', "fresh same-length resource name");
    CHECK(qw_pdf_edit_read_pixels(edit, draw.instance_id, &pixels,
                                  &pixel_size, NULL) == QW_STATUS_OK &&
              pixel_size == n && pixels != NULL &&
              memcmp(pixels, synth, n) == 0,
          "readback keeps the supplied sample orientation (no implicit flip)");
    CHECK(write_pdf(edit, &out, &out_size) &&
              contains(out, out_size, "q 16 0 0 -16 10 50 cm") &&
              contains(out, out_size, change.new_resource_name),
          "placement CTM stays as the orientation source; only the draw "
          "token changes");
    CHECK(qw_pdf_edit_undo(edit, NULL) == QW_STATUS_OK &&
              write_pdf(edit, &undone, &undone_size) &&
              bytes_equal(undone, undone_size, baseline, baseline_size),
          "undo restores the flipped-draw baseline");
    free(synth);
    free(undone);
    free(out);
    free(baseline);
    free(input);
    qw_pdf_edit_close(edit);
}

#ifdef QW_PDF_EDIT_FLAGS_SCAN
static void test_non_applicable_crop_perspective(void)
{
    uint8_t *input = NULL, *baseline = NULL, *after = NULL;
    size_t input_size = 0u, baseline_size = 0u, after_size = 0u;
    QwPdfEdit *edit;
    QwPdfEditScanPreview preview;
    QwPdfEditScanApplyInfo info;
    QwPdfEditHistoryInfo h0, h1;
    QwReport *report;
    QwStatus st;

    CHECK(read_file(QW_PDF_EDIT_FLAG_RGB_GRAY, &input, &input_size),
          "read multi-draw fixture");
    edit = open_edit(input, input_size);
    CHECK(edit != NULL && qw_pdf_edit_draw_count(edit) == 2u,
          "open multi-draw fixture");
    if (edit == NULL) { free(input); return; }
    report = qw_report_create();
    CHECK(qw_pdf_edit_history_info(edit, &h0) == QW_STATUS_OK &&
              write_pdf(edit, &baseline, &baseline_size),
          "capture non-applicable baseline");
    memset(&preview, 0xA5, sizeof(preview));
    preview.struct_size = sizeof(preview);
    st = qw_pdf_edit_scan_preview(edit, 0u, &preview, report);
    CHECK(st == QW_STATUS_ERR_UNSUPPORTED &&
              all_zero(&preview, sizeof(preview)) &&
              strcmp(qw_report_error(report)->code, "pdf/scan_not_eligible") == 0,
          "vector/multi-draw page refuses scan crop preview");
    qw_report_reset(report);
    memset(&preview, 0xA5, sizeof(preview));
    preview.struct_size = sizeof(preview);
    st = qw_pdf_edit_scan_preview_expanded(edit, 0u, &preview, report);
    CHECK(st == QW_STATUS_ERR_UNSUPPORTED &&
              all_zero(&preview, sizeof(preview)) &&
              strcmp(qw_report_error(report)->code, "pdf/scan_not_eligible") == 0,
          "vector/multi-draw page refuses expanded preview (no perspective/"
          "dewarp fallback)");
    qw_report_reset(report);
    memset(&info, 0xA5, sizeof(info));
    info.struct_size = sizeof(info);
    st = qw_pdf_edit_scan_apply(edit, 0u, &info, NULL, report);
    CHECK(st == QW_STATUS_ERR_UNSUPPORTED &&
              all_zero(&info, sizeof(info)) &&
              strcmp(qw_report_error(report)->code, "pdf/scan_not_eligible") == 0,
          "vector/multi-draw page refuses scan apply without flattening");
    qw_report_reset(report);
    memset(&info, 0xA5, sizeof(info));
    info.struct_size = sizeof(info);
    st = qw_pdf_edit_scan_apply_expanded(edit, 0u, &info, NULL, report);
    CHECK(st == QW_STATUS_ERR_UNSUPPORTED &&
              all_zero(&info, sizeof(info)) &&
              strcmp(qw_report_error(report)->code, "pdf/scan_not_eligible") == 0,
          "vector/multi-draw page refuses expanded apply");
    qw_report_destroy(report);
    CHECK(qw_pdf_edit_history_info(edit, &h1) == QW_STATUS_OK &&
              memcmp(&h0, &h1, sizeof(h0)) == 0 &&
              write_pdf(edit, &after, &after_size) &&
              bytes_equal(after, after_size, baseline, baseline_size),
          "refusals leave history and bytes unchanged");
    free(after);
    free(baseline);
    free(input);
    qw_pdf_edit_close(edit);
}
#endif

int main(void)
{
    test_interpolate("interpolate-true.pdf", "/Interpolate true");
    test_interpolate("interpolate-false.pdf", "/Interpolate false");
    test_flipped_orientation();
#ifdef QW_PDF_EDIT_FLAGS_SCAN
    test_non_applicable_crop_perspective();
#endif
    if (failures != 0) {
        fprintf(stderr, "pdf_edit_image_flags_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("pdf_edit_image_flags_test: all checks passed\n");
    return 0;
}
