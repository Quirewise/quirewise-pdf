/* ALG3 embedded-image rewrite through public image interfaces:
 * DCT (JPEG) read/decode, lossless and JPEG re-encoding with explicit lossy
 * permission, SMask target replacement, shared-reference isolation, nested
 * Form preservation, project journal event 13 replay. */
#include "quirewise/pdf/pdf_edit.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef QW_PDF_EDIT_JPEG_RGB
#  define QW_PDF_EDIT_JPEG_RGB "tests/fixtures/image-jpeg.pdf"
#endif
#ifndef QW_PDF_EDIT_JPEG_SHARED
#  define QW_PDF_EDIT_JPEG_SHARED "tests/fixtures/edit/two-pages-shared.pdf"
#endif
#ifndef QW_PDF_EDIT_JPEG_SCAN_GRAY
#  define QW_PDF_EDIT_JPEG_SCAN_GRAY "tests/fixtures/edit/scan-gray.pdf"
#endif
#ifndef QW_PDF_EDIT_JPEG_RGB_GRAY
#  define QW_PDF_EDIT_JPEG_RGB_GRAY "tests/fixtures/edit/rgb-and-gray.pdf"
#endif
#ifndef QW_PDF_EDIT_JPEG_NESTED
#  define QW_PDF_EDIT_JPEG_NESTED "tests/fixtures/edit/unsupported-and-nested.pdf"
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

static int history_equal(const QwPdfEdit *edit, const QwPdfEditHistoryInfo *h)
{
    QwPdfEditHistoryInfo now;
    return qw_pdf_edit_history_info(edit, &now) == QW_STATUS_OK &&
           memcmp(h, &now, sizeof(now)) == 0;
}

static const char *report_code(QwReport *report)
{
    const QwError *error = report != NULL ? qw_report_error(report) : NULL;
    return error != NULL && error->code[0] != '\0' ? error->code : "";
}

static void expect_code(QwStatus status, QwReport *report,
                        QwStatus expected_status, const char *expected_code,
                        const char *what)
{
    CHECK(status == expected_status, what);
    CHECK(strcmp(report_code(report), expected_code) == 0, what);
}

static void fill_rgb_gradient(uint8_t *samples, uint32_t w, uint32_t h)
{
    uint32_t x, y;
    for (y = 0u; y < h; y++) {
        for (x = 0u; x < w; x++) {
            size_t o = ((size_t)y * w + x) * 3u;
            samples[o + 0u] = (uint8_t)(x * 255u / (w > 1u ? w - 1u : 1u));
            samples[o + 1u] = (uint8_t)(y * 255u / (h > 1u ? h - 1u : 1u));
            samples[o + 2u] = (uint8_t)((x + y) * 255u /
                                        (w + h > 2u ? w + h - 2u : 1u));
        }
    }
}

static void fill_gray_gradient(uint8_t *samples, uint32_t w, uint32_t h)
{
    uint32_t x, y;
    for (y = 0u; y < h; y++) {
        for (x = 0u; x < w; x++) {
            samples[(size_t)y * w + x] =
                (uint8_t)(32u + (x * 180u / (w > 1u ? w - 1u : 1u)) +
                          ((y / 8u) * 4u));
        }
    }
}

static double mean_abs_error(const uint8_t *a, const uint8_t *b, size_t n)
{
    size_t i;
    double sum = 0.0;
    for (i = 0u; i < n; i++) {
        int d = (int)a[i] - (int)b[i];
        sum += d < 0 ? -d : d;
    }
    return n != 0u ? sum / (double)n : 0.0;
}

static void test_rgb_dct_lossless_project(void)
{
    uint8_t *input = NULL, *before = NULL, *baseline = NULL, *edited = NULL;
    uint8_t *undone = NULL, *redone = NULL, *reopened_bytes = NULL;
    size_t input_size = 0u, before_size = 0u, baseline_size = 0u;
    size_t edited_size = 0u, undone_size = 0u, redone_size = 0u;
    size_t reopened_bytes_size = 0u;
    QwPdfEdit *edit, *replayed;
    QwPdfEditDraw draw, draw_after;
    QwPdfEditChange change;
    QwPdfEditHistoryInfo h0, h1;
    QwPdfEditImage8 block;
    QwReport *report;
    const uint8_t *pixels = NULL;
    size_t pixel_size = 0u;
    uint8_t *orig = NULL;
    size_t w, h, n;
    uint8_t *synth = NULL;
    const uint8_t *new_pixels = NULL;
    size_t new_pixel_size = 0u;
    QwBuffer project;
    QwStatus st;

    CHECK(read_file(QW_PDF_EDIT_JPEG_RGB, &input, &input_size),
          "read image-jpeg fixture");
    edit = open_edit(input, input_size);
    CHECK(edit != NULL, "open image-jpeg fixture");
    if (edit == NULL) { free(input); return; }
    before = (uint8_t *)malloc(input_size);
    CHECK(before != NULL && memcpy(before, input, input_size) != NULL,
          "snapshot input");
    before_size = input_size;
    CHECK(qw_pdf_edit_history_info(edit, &h0) == QW_STATUS_OK, "history0");
    memset(&draw, 0, sizeof(draw));
    CHECK(qw_pdf_edit_draw_at(edit, 0u, &draw) == QW_STATUS_OK,
          "image-jpeg draw enumerated");
    CHECK(draw.editable == 1 && draw.width == 32u && draw.height == 24u &&
              draw.components == 3,
          "DCT draw is editable 32x24 RGB");
    CHECK(qw_pdf_edit_read_pixels(edit, draw.instance_id, &pixels,
                                  &pixel_size, NULL) == QW_STATUS_OK &&
              pixels != NULL && pixel_size == 32u * 24u * 3u,
          "DCT source pixels decode via the JPEG decoder");
    orig = (uint8_t *)malloc(pixel_size);
    CHECK(orig != NULL && memcpy(orig, pixels, pixel_size) != NULL,
          "copy original decoded pixels");
    w = draw.width;
    h = draw.height;
    n = (size_t)w * (size_t)h * 3u;
    synth = (uint8_t *)malloc(n);
    CHECK(synth != NULL, "allocate synthetic RGB samples");
    fill_rgb_gradient(synth, w, h);
    CHECK(write_pdf(edit, &baseline, &baseline_size), "write baseline");

    report = qw_report_create();
    memset(&block, 0, sizeof(block));
    block.struct_size = sizeof(block);
    block.width = w;
    block.height = h;
    block.components = 3;
    block.samples = synth;
    block.samples_size = n;
    block.encoding = QW_PDF_EDIT_IMAGE_ENCODING_JPEG;
    block.allow_lossy = 0;
    memset(&change, 0xA5, sizeof(change));
    st = qw_pdf_edit_replace_draw_image8(edit, draw.instance_id, &block,
                                         &change, report);
    expect_code(st, report, QW_STATUS_ERR_UNSUPPORTED,
                QW_PDF_EDIT_LOSSY_ERROR,
                "JPEG encoding without allow_lossy is rejected");
    CHECK(report_code(report) != NULL &&
              strcmp(report_code(report), QW_PDF_EDIT_LOSSY_ERROR) == 0,
          "lossy rejection code");
    qw_report_destroy(report);
    CHECK(history_equal(edit, &h0), "rejected lossy keeps history");
    CHECK(qw_pdf_edit_read_pixels(edit, draw.instance_id, &pixels,
                                  &pixel_size, NULL) == QW_STATUS_OK &&
              pixels != NULL && memcmp(pixels, orig, n) == 0,
          "rejected lossy keeps the original pixels");
    CHECK(write_pdf(edit, &redone, &redone_size) &&
              bytes_equal(redone, redone_size, baseline, baseline_size),
          "rejected lossy keeps the original PDF bytes");
    free(redone); redone = NULL; redone_size = 0u;

    /* Lossless replacement (unfiltered samples, event 13). */
    report = qw_report_create();
    block.encoding = QW_PDF_EDIT_IMAGE_ENCODING_LOSSLESS;
    block.allow_lossy = 0;
    memset(&change, 0, sizeof(change));
    st = qw_pdf_edit_replace_draw_image8(edit, draw.instance_id, &block,
                                         &change, report);
    CHECK(st == QW_STATUS_OK && !qw_report_failed(report),
          "lossless image8 replacement succeeds");
    CHECK(change.instance_id == draw.instance_id &&
              change.new_image_object != 0 &&
              change.new_image_object != draw.image_object &&
              change.content_offset == draw.content_offset,
          "lossless replacement change record");
    qw_report_destroy(report);
    CHECK(qw_pdf_edit_history_info(edit, &h1) == QW_STATUS_OK &&
              h1.undo_depth == h0.undo_depth + 1u,
          "lossless replacement adds one revision");
    CHECK(qw_pdf_edit_draw_at(edit, 0u, &draw_after) == QW_STATUS_OK &&
              draw_after.editable == 1 &&
              draw_after.image_object == change.new_image_object &&
              draw_after.width == w && draw_after.height == h &&
              draw_after.components == 3,
          "replaced draw carries the new RGB image");
    CHECK(qw_pdf_edit_read_pixels(edit, draw.instance_id, &new_pixels,
                                  &new_pixel_size, NULL) == QW_STATUS_OK &&
              new_pixel_size == n && new_pixels != NULL &&
              memcmp(new_pixels, synth, n) == 0,
          "lossless readback equals the supplied samples");
    CHECK(write_pdf(edit, &edited, &edited_size), "write lossless edited PDF");

    /* Old snapshot and original input remain unchanged. */
    CHECK(bytes_equal(input, input_size, before, before_size),
          "lossless replacement does not modify the input buffer");

    /* Reopen the written PDF: pixels decode exactly. */
    {
        QwPdfEdit *reopened = open_edit(edited, edited_size);
        const uint8_t *rp = NULL;
        size_t rs = 0u;
        CHECK(reopened != NULL, "reopen lossless edited PDF");
        if (reopened != NULL) {
            CHECK(qw_pdf_edit_read_pixels(reopened, draw.instance_id, &rp,
                                          &rs, NULL) == QW_STATUS_OK &&
                      rs == n && rp != NULL && memcmp(rp, synth, n) == 0,
                  "reopened lossless draw pixels equal the samples");
            qw_pdf_edit_close(reopened);
        }
    }

    /* Undo/redo byte identity. */
    CHECK(qw_pdf_edit_undo(edit, NULL) == QW_STATUS_OK, "undo lossless");
    CHECK(write_pdf(edit, &undone, &undone_size) &&
              bytes_equal(undone, undone_size, baseline, baseline_size),
          "undo restores baseline bytes");
    CHECK(qw_pdf_edit_read_pixels(edit, draw.instance_id, &pixels,
                                  &pixel_size, NULL) == QW_STATUS_OK &&
              pixels != NULL && memcmp(pixels, orig, n) == 0,
          "undo restores original DCT pixels");
    CHECK(qw_pdf_edit_redo(edit, NULL) == QW_STATUS_OK, "redo lossless");
    CHECK(write_pdf(edit, &redone, &redone_size) &&
              bytes_equal(redone, redone_size, edited, edited_size),
          "redo restores lossless bytes");

    /* Project save/open: event 13 replay, footer history equality. */
    qw_buffer_init(&project);
    report = qw_report_create();
    CHECK(qw_pdf_edit_save_project(edit, &project, report) == QW_STATUS_OK &&
              project.size > 0u, "save project after image8");
    qw_report_destroy(report);
    replayed = NULL;
    if (project.size > 0u) {
        report = qw_report_create();
        CHECK(qw_pdf_edit_open_project(project.data, project.size, NULL,
                                       report, &replayed) == QW_STATUS_OK &&
                  replayed != NULL, "replay project with event 13");
        qw_report_destroy(report);
    }
    if (replayed != NULL) {
        QwPdfEditHistoryInfo expect;
        CHECK(qw_pdf_edit_history_info(edit, &expect) == QW_STATUS_OK &&
                  history_equal(replayed, &expect),
              "replayed history matches");
        CHECK(write_pdf(replayed, &reopened_bytes, &reopened_bytes_size) &&
                  bytes_equal(reopened_bytes, reopened_bytes_size, edited,
                              edited_size),
              "replayed lossless PDF bytes equal");
        CHECK(qw_pdf_edit_undo(replayed, NULL) == QW_STATUS_OK &&
                  write_pdf(replayed, &reopened_bytes, &reopened_bytes_size) &&
                  bytes_equal(reopened_bytes, reopened_bytes_size, baseline,
                              baseline_size),
              "replayed undo returns to baseline");
        CHECK(qw_pdf_edit_read_pixels(replayed, draw.instance_id, &pixels,
                                      &pixel_size, NULL) == QW_STATUS_OK &&
                  pixels != NULL && memcmp(pixels, orig, n) == 0,
              "replayed undo decodes the original DCT pixels");
        qw_pdf_edit_close(replayed);
    }
    qw_buffer_free(&project);
    free(reopened_bytes);
    free(redone);
    free(undone);
    free(edited);
    free(baseline);
    free(orig);
    free(synth);
    free(before);
    free(input);
    qw_pdf_edit_close(edit);
}

static void test_jpeg_lossy_rgb_and_gray(void)
{
    uint8_t *input = NULL;
    size_t input_size = 0u;
    QwPdfEdit *edit;
    QwPdfEditDraw draw;
    QwPdfEditImage8 block;
    QwPdfEditChange change;
    QwPdfEditHistoryInfo h0, h1;
    uint8_t *baseline = NULL, *edited = NULL, *undone = NULL, *redone = NULL;
    size_t baseline_size = 0u, edited_size = 0u, undone_size = 0u, redone_size = 0u;
    uint8_t *synth = NULL;
    const uint8_t *pixels = NULL;
    size_t pixel_size = 0u;
    uint8_t *decoded = NULL;
    QwReport *report;
    QwStatus st;
    uint32_t w, h;
    size_t n;
    size_t i;

    /* RGB JPEG re-encode. */
    CHECK(read_file(QW_PDF_EDIT_JPEG_RGB, &input, &input_size),
          "read image-jpeg fixture (lossy)");
    edit = open_edit(input, input_size);
    CHECK(edit != NULL, "open image-jpeg fixture (lossy)");
    if (edit == NULL) { free(input); return; }
    CHECK(qw_pdf_edit_draw_at(edit, 0u, &draw) == QW_STATUS_OK &&
              draw.editable && draw.width == 32u && draw.height == 24u &&
              draw.components == 3, "lossy RGB draw info");
    w = draw.width;
    h = draw.height;
    n = (size_t)w * (size_t)h * 3u;
    synth = (uint8_t *)malloc(n);
    CHECK(synth != NULL, "allocate RGB synth");
    fill_rgb_gradient(synth, w, h);
    CHECK(qw_pdf_edit_history_info(edit, &h0) == QW_STATUS_OK, "lossy history0");
    CHECK(write_pdf(edit, &baseline, &baseline_size), "write lossy baseline");
    report = qw_report_create();
    memset(&block, 0, sizeof(block));
    block.struct_size = sizeof(block);
    block.width = w;
    block.height = h;
    block.components = 3;
    block.samples = synth;
    block.samples_size = n;
    block.encoding = QW_PDF_EDIT_IMAGE_ENCODING_JPEG;
    block.allow_lossy = 1;
    st = qw_pdf_edit_replace_draw_image8(edit, draw.instance_id, &block,
                                         &change, report);
    CHECK(st == QW_STATUS_OK && !qw_report_failed(report),
          "RGB JPEG re-encode succeeds when allow_lossy is set");
    qw_report_destroy(report);
    CHECK(qw_pdf_edit_history_info(edit, &h1) == QW_STATUS_OK &&
              h1.undo_depth == h0.undo_depth + 1u,
          "JPEG replace adds one revision");
    CHECK(qw_pdf_edit_read_pixels(edit, draw.instance_id, &pixels,
                                  &pixel_size, NULL) == QW_STATUS_OK &&
              pixels != NULL && pixel_size == n,
          "JPEG replacement reads back 32x24 RGB");
    decoded = (uint8_t *)malloc(n);
    CHECK(decoded != NULL && memcpy(decoded, pixels, n) != NULL,
          "copy decoded JPEG pixels");
    CHECK(mean_abs_error(decoded, synth, n) <= 12.0,
          "JPEG q85 decoded pixels stay close to the input");
    CHECK(write_pdf(edit, &edited, &edited_size) &&
              contains(edited, edited_size, "/DCTDecode") &&
              contains(edited, edited_size, "/Filter"),
          "written image uses /DCTDecode");
    {
        QwPdfEdit *reopened = open_edit(edited, edited_size);
        const uint8_t *rp = NULL;
        size_t rs = 0u;
        CHECK(reopened != NULL, "reopen JPEG-replaced PDF");
        if (reopened != NULL) {
            CHECK(qw_pdf_edit_read_pixels(reopened, draw.instance_id, &rp,
                                          &rs, NULL) == QW_STATUS_OK &&
                      rs == n && rp != NULL && memcmp(rp, decoded, n) == 0,
                  "reopened JPEG draw decodes to identical pixels");
            qw_pdf_edit_close(reopened);
        }
    }
    CHECK(qw_pdf_edit_undo(edit, NULL) == QW_STATUS_OK &&
              write_pdf(edit, &undone, &undone_size) &&
              bytes_equal(undone, undone_size, baseline, baseline_size),
          "undo JPEG replace restores baseline bytes");
    CHECK(qw_pdf_edit_redo(edit, NULL) == QW_STATUS_OK &&
              write_pdf(edit, &redone, &redone_size) &&
              bytes_equal(redone, redone_size, edited, edited_size),
          "redo JPEG replace restores edited bytes");
    {
        QwBuffer project;
        QwPdfEdit *replayed = NULL;
        qw_buffer_init(&project);
        report = qw_report_create();
        CHECK(qw_pdf_edit_save_project(edit, &project, report) == QW_STATUS_OK &&
                  project.size > 0u, "save project after JPEG replace");
        CHECK(qw_pdf_edit_open_project(project.data, project.size, NULL,
                                       report, &replayed) == QW_STATUS_OK &&
                  replayed != NULL, "replay project with JPEG event 13");
        qw_report_destroy(report);
        if (replayed != NULL) {
            uint8_t *rb = NULL;
            size_t rbs = 0u;
            const uint8_t *rp = NULL;
            size_t rs = 0u;
            CHECK(write_pdf(replayed, &rb, &rbs) &&
                      bytes_equal(rb, rbs, edited, edited_size),
                  "deterministic JPEG replay writes identical bytes");
            CHECK(qw_pdf_edit_read_pixels(replayed, draw.instance_id, &rp,
                                          &rs, NULL) == QW_STATUS_OK &&
                      rs == n && rp != NULL && memcmp(rp, decoded, n) == 0,
                  "replayed JPEG pixels equal");
            free(rb);
            qw_pdf_edit_close(replayed);
        }
        qw_buffer_free(&project);
    }
    free(decoded); decoded = NULL;
    free(redone); redone = NULL; redone_size = 0u;
    free(undone); undone = NULL; undone_size = 0u;
    free(edited); edited = NULL; edited_size = 0u;
    free(baseline); baseline = NULL; baseline_size = 0u;
    free(synth); synth = NULL;
    free(input); input = NULL;
    qw_pdf_edit_close(edit);

    /* Gray JPEG re-encode on the unfiltered gray scan fixture. */
    CHECK(read_file(QW_PDF_EDIT_JPEG_SCAN_GRAY, &input, &input_size),
          "read scan-gray fixture (gray JPEG)");
    edit = open_edit(input, input_size);
    CHECK(edit != NULL, "open scan-gray fixture (gray JPEG)");
    if (edit == NULL) { free(input); return; }
    CHECK(qw_pdf_edit_draw_at(edit, 0u, &draw) == QW_STATUS_OK &&
              draw.editable && draw.components == 1,
          "gray target draw info");
    w = draw.width;
    h = draw.height;
    n = (size_t)w * (size_t)h;
    synth = (uint8_t *)malloc(n);
    CHECK(synth != NULL, "allocate gray synth");
    fill_gray_gradient(synth, w, h);
    CHECK(write_pdf(edit, &baseline, &baseline_size), "write gray baseline");
    report = qw_report_create();
    memset(&block, 0, sizeof(block));
    block.struct_size = sizeof(block);
    block.width = w;
    block.height = h;
    block.components = 1;
    block.samples = synth;
    block.samples_size = n;
    block.encoding = QW_PDF_EDIT_IMAGE_ENCODING_JPEG;
    block.allow_lossy = 1;
    st = qw_pdf_edit_replace_draw_image8(edit, draw.instance_id, &block,
                                         &change, report);
    CHECK(st == QW_STATUS_OK && !qw_report_failed(report),
          "gray JPEG re-encode succeeds");
    qw_report_destroy(report);
    CHECK(qw_pdf_edit_read_pixels(edit, draw.instance_id, &pixels,
                                  &pixel_size, NULL) == QW_STATUS_OK &&
              pixels != NULL && pixel_size == n,
          "gray JPEG replacement reads back");
    decoded = (uint8_t *)malloc(n);
    CHECK(decoded != NULL && memcpy(decoded, pixels, n) != NULL,
          "copy decoded gray JPEG");
    CHECK(mean_abs_error(decoded, synth, n) <= 12.0,
          "gray JPEG decoded pixels stay close to the input");
    CHECK(write_pdf(edit, &edited, &edited_size) &&
              contains(edited, edited_size, "/DCTDecode") &&
              contains(edited, edited_size, "/DeviceGray"),
          "written gray image uses DeviceGray /DCTDecode");
    for (i = 0u; i < edited_size; i++) {
        if (i + 2u < edited_size && edited[i] == 0xffu &&
            edited[i + 1u] == 0xd8u && edited[i + 2u] == 0xffu) {
            break;
        }
    }
    CHECK(i < edited_size, "written PDF embeds a JPEG SOI marker");
    free(decoded); decoded = NULL;
    free(edited); edited = NULL; edited_size = 0u;
    free(baseline); baseline = NULL; baseline_size = 0u;
    free(synth); synth = NULL;
    free(input); input = NULL;
    qw_pdf_edit_close(edit);
}

static void test_smask_nested_and_errors(void)
{
    uint8_t *input = NULL;
    size_t input_size = 0u;
    QwPdfEdit *edit;
    QwPdfEditDraw draws[3];
    QwPdfEditDraw after;
    QwPdfEditChange change;
    QwPdfEditImage8 block;
    QwReport *report;
    uint8_t *baseline = NULL, *edited = NULL;
    size_t baseline_size = 0u, edited_size = 0u;
    const uint8_t *pixels = NULL;
    size_t pixel_size = 0u;
    size_t index;
    QwStatus st;

    /* SMask target: alpha replacement creates an SMask, image8 accepts the
     * SMask target and replaces it with a plain opaque image (SMask gone). */
    CHECK(read_file(QW_PDF_EDIT_JPEG_RGB_GRAY, &input, &input_size),
          "read rgb-and-gray fixture");
    edit = open_edit(input, input_size);
    CHECK(edit != NULL, "open rgb-and-gray fixture");
    if (edit != NULL) {
        uint32_t w, h;
        QwPdfEditDraw rgba_draw, gray_draw;
        uint8_t *rgba;
        uint8_t *rgb_synth;
        uint8_t *other_before;
        size_t other_before_size = 0u;
        uint32_t x, y;
        size_t n;

        CHECK(qw_pdf_edit_draw_count(edit) == 2u &&
                  qw_pdf_edit_draw_at(edit, 0u, &rgba_draw) == QW_STATUS_OK &&
                  qw_pdf_edit_draw_at(edit, 1u, &gray_draw) == QW_STATUS_OK &&
                  rgba_draw.components == 3 && rgba_draw.editable &&
                  gray_draw.components == 1 && gray_draw.editable,
              "rgb-and-gray has editable RGB and Gray draws");
        w = rgba_draw.width;
        h = rgba_draw.height;
        n = (size_t)w * (size_t)h;
        rgba = (uint8_t *)malloc(n * 4u);
        rgb_synth = (uint8_t *)malloc(n * 3u);
        CHECK(rgba != NULL && rgb_synth != NULL, "allocate SMask test buffers");
        fill_rgb_gradient(rgb_synth, w, h);
        for (y = 0u; y < h; y++) {
            for (x = 0u; x < w; x++) {
                size_t o = ((size_t)y * w + x);
                rgba[o * 4u + 0u] = rgb_synth[o * 3u + 0u];
                rgba[o * 4u + 1u] = rgb_synth[o * 3u + 1u];
                rgba[o * 4u + 2u] = rgb_synth[o * 3u + 2u];
                rgba[o * 4u + 3u] = (uint8_t)(64u + (x * 3u + y * 2u) % 160u);
            }
        }
        CHECK(qw_pdf_edit_read_pixels(edit, gray_draw.instance_id, &pixels,
                                      &pixel_size, NULL) == QW_STATUS_OK &&
                  pixels != NULL && pixel_size == (size_t)gray_draw.width *
                                                    (size_t)gray_draw.height,
              "gray sibling pixels readable before SMask edit");
        other_before = (uint8_t *)malloc(pixel_size);
        other_before_size = pixel_size;
        CHECK(other_before != NULL &&
                  memcpy(other_before, pixels, pixel_size) != NULL,
              "copy gray sibling pixels");
        CHECK(write_pdf(edit, &baseline, &baseline_size),
              "write rgb-and-gray baseline");
        report = qw_report_create();
        {
            QwPdfEditRgba8 alpha_block;
            memset(&alpha_block, 0, sizeof(alpha_block));
            alpha_block.width = w;
            alpha_block.height = h;
            alpha_block.pixels = rgba;
            alpha_block.size = n * 4u;
            st = qw_pdf_edit_replace_draw_rgba8_alpha(
                edit, rgba_draw.instance_id, &alpha_block, NULL, report);
        }
        CHECK(st == QW_STATUS_OK && !qw_report_failed(report),
              "alpha replacement creates an SMask target");
        qw_report_destroy(report);
        CHECK(qw_pdf_edit_draw_at(edit, 0u, &after) == QW_STATUS_OK &&
                  after.editable == 0 && after.unsupported_reason != NULL,
              "SMask target is not readable via read_pixels");
        CHECK(write_pdf(edit, &edited, &edited_size) &&
                  contains(edited, edited_size, "/SMask"),
              "written PDF contains /SMask");

        report = qw_report_create();
        memset(&block, 0, sizeof(block));
        block.struct_size = sizeof(block);
        block.width = w;
        block.height = h;
        block.components = 3;
        block.samples = rgb_synth;
        block.samples_size = n * 3u;
        block.encoding = QW_PDF_EDIT_IMAGE_ENCODING_LOSSLESS;
        st = qw_pdf_edit_replace_draw_image8(edit, rgba_draw.instance_id,
                                             &block, &change, report);
        CHECK(st == QW_STATUS_OK && !qw_report_failed(report),
              "image8 accepts an existing-SMask target");
        qw_report_destroy(report);
        CHECK(qw_pdf_edit_draw_at(edit, 0u, &after) == QW_STATUS_OK &&
                  after.editable == 1 &&
                  after.image_object == change.new_image_object,
              "replacement removes the SMask and becomes editable");
        CHECK(qw_pdf_edit_read_pixels(edit, rgba_draw.instance_id, &pixels,
                                      &pixel_size, NULL) == QW_STATUS_OK &&
                  pixel_size == n * 3u && pixels != NULL &&
                  memcmp(pixels, rgb_synth, n * 3u) == 0,
              "SMask replacement pixels equal the samples");
        free(edited); edited = NULL; edited_size = 0u;
        CHECK(write_pdf(edit, &edited, &edited_size),
              "write SMask-replaced PDF");
        {
            QwPdfEdit *reopened = open_edit(edited, edited_size);
            const uint8_t *rp = NULL;
            size_t rs = 0u;
            CHECK(reopened != NULL &&
                      qw_pdf_edit_read_pixels(reopened, rgba_draw.instance_id,
                                              &rp, &rs, NULL) ==
                          QW_STATUS_OK &&
                      rs == n * 3u && rp != NULL &&
                      memcmp(rp, rgb_synth, n * 3u) == 0,
                  "reopened SMask replacement is a plain readable RGB image");
            qw_pdf_edit_close(reopened);
        }
        CHECK(qw_pdf_edit_undo(edit, NULL) == QW_STATUS_OK,
              "undo SMask removal");
        CHECK(qw_pdf_edit_draw_at(edit, 0u, &after) == QW_STATUS_OK &&
                  after.editable == 0,
              "undo restores the SMask target");
        CHECK(qw_pdf_edit_read_pixels(edit, gray_draw.instance_id, &pixels,
                                      &pixel_size, NULL) == QW_STATUS_OK &&
                  pixel_size == other_before_size && pixels != NULL &&
                  memcmp(pixels, other_before, other_before_size) == 0,
              "sibling Gray draw is unchanged");
        free(other_before);
        free(rgba);
        free(rgb_synth);
        free(edited); edited = NULL; edited_size = 0u;
        free(baseline); baseline = NULL; baseline_size = 0u;
        qw_pdf_edit_close(edit);
    }
    free(input); input = NULL;

    /* Nested Form fixture: the DCT placeholder draw is editable/replaceable
     * without decoding; Form content, inline image and CMYK draw stay put. */
    CHECK(read_file(QW_PDF_EDIT_JPEG_NESTED, &input, &input_size),
          "read unsupported-and-nested fixture");
    edit = open_edit(input, input_size);
    CHECK(edit != NULL, "open unsupported-and-nested fixture");
    if (edit == NULL) { free(input); return; }
    CHECK(qw_pdf_edit_draw_count(edit) == 3u, "three direct draws");
    for (index = 0u; index < 3u; index++) {
        memset(&draws[index], 0, sizeof(draws[index]));
        CHECK(qw_pdf_edit_draw_at(edit, index, &draws[index]) == QW_STATUS_OK,
              "read nested fixture draw");
    }
    CHECK(draws[1].editable == 1 && draws[1].components == 3 &&
              draws[1].width == 8u && draws[1].height == 8u,
          "placeholder DCT draw is structurally editable");
    CHECK(draws[2].editable == 0, "CMYK draw is not editable");
    {
        uint8_t rgb[8u * 8u * 3u];
        uint8_t *base = NULL, *out = NULL;
        size_t base_size = 0u, out_size = 0u;
        fill_rgb_gradient(rgb, 8u, 8u);
        CHECK(write_pdf(edit, &base, &base_size), "write nested baseline");
        report = qw_report_create();
        memset(&block, 0, sizeof(block));
        block.struct_size = sizeof(block);
        block.width = 8u;
        block.height = 8u;
        block.components = 3;
        block.samples = rgb;
        block.samples_size = sizeof(rgb);
        block.encoding = QW_PDF_EDIT_IMAGE_ENCODING_LOSSLESS;
        memset(&change, 0, sizeof(change));
        st = qw_pdf_edit_replace_draw_image8(edit, draws[1].instance_id,
                                             &block, &change, report);
        CHECK(st == QW_STATUS_OK && !qw_report_failed(report),
              "replace DCT placeholder without decoding it");
        qw_report_destroy(report);
        CHECK(qw_pdf_edit_read_pixels(edit, draws[1].instance_id, &pixels,
                                      &pixel_size, NULL) == QW_STATUS_OK &&
                  pixel_size == sizeof(rgb) && pixels != NULL &&
                  memcmp(pixels, rgb, sizeof(rgb)) == 0,
              "replaced placeholder pixels equal samples");
        CHECK(write_pdf(edit, &out, &out_size) &&
                  !contains(out, out_size, "/ImDCT Do") &&
                  contains(out, out_size, "/ImCMYK Do") &&
                  contains(out, out_size, "/Fm1 Do") &&
                  change.new_resource_name[0] != '\0',
              "target token replaced; nested Form, inline image and CMYK "
              "draw remain");
        {
            QwPdfEdit *reopened = open_edit(out, out_size);
            uint8_t *again = NULL;
            size_t again_size = 0u;
            CHECK(reopened != NULL && write_pdf(reopened, &again, &again_size) &&
                      bytes_equal(again, again_size, out, out_size),
                  "nested edited PDF round-trips byte-identically");
            free(again);
            qw_pdf_edit_close(reopened);
        }
        CHECK(qw_pdf_edit_draw_count(edit) == 3u, "draw count unchanged");
        CHECK(qw_pdf_edit_draw_at(edit, 2u, &after) == QW_STATUS_OK &&
                  after.image_object == draws[2].image_object &&
                  after.editable == 0,
              "CMYK draw untouched");
        CHECK(qw_pdf_edit_undo(edit, NULL) == QW_STATUS_OK, "undo nested edit");
        free(out); out = NULL; out_size = 0u;
        CHECK(write_pdf(edit, &out, &out_size) &&
                  bytes_equal(out, out_size, base, base_size),
              "undo restores nested baseline bytes");
        free(out); out = NULL; out_size = 0u;
        free(base);
    }

    /* Error handling. */
    {
    uint8_t *err_base = NULL;
    size_t err_base_size = 0u;
    QwPdfEditHistoryInfo err_h0;
    CHECK(qw_pdf_edit_history_info(edit, &err_h0) == QW_STATUS_OK &&
              write_pdf(edit, &err_base, &err_base_size),
          "capture pre-error state");
    report = qw_report_create();
    memset(&block, 0, sizeof(block));
    block.struct_size = sizeof(block);
    block.width = 8u;
    block.height = 8u;
    block.components = 3;
    block.samples = (const uint8_t *)"x";
    block.samples_size = 1u;
    expect_code(qw_pdf_edit_replace_draw_image8(NULL, 0u, &block, NULL,
                                                report),
                report, QW_STATUS_ERR_INVALID_ARGUMENT,
                "pdf/edit_invalid_argument", "NULL edit rejected");
    qw_report_reset(report);
    expect_code(qw_pdf_edit_replace_draw_image8(edit, draws[1].instance_id,
                                                NULL, NULL, report),
                report, QW_STATUS_ERR_INVALID_ARGUMENT,
                "pdf/edit_invalid_argument", "NULL image block rejected");
    qw_report_reset(report);
    block.struct_size = 7u;
    expect_code(qw_pdf_edit_replace_draw_image8(edit, draws[1].instance_id,
                                                &block, NULL, report),
                report, QW_STATUS_ERR_INVALID_ARGUMENT,
                "pdf/edit_invalid_argument", "bad struct_size rejected");
    qw_report_reset(report);
    block.struct_size = sizeof(block);
    block.width = 0u;
    expect_code(qw_pdf_edit_replace_draw_image8(edit, draws[1].instance_id,
                                                &block, NULL, report),
                report, QW_STATUS_ERR_INVALID_ARGUMENT,
                "pdf/edit_invalid_argument", "zero dimensions rejected");
    qw_report_reset(report);
    block.width = 8u;
    block.components = 2;
    expect_code(qw_pdf_edit_replace_draw_image8(edit, draws[1].instance_id,
                                                &block, NULL, report),
                report, QW_STATUS_ERR_INVALID_ARGUMENT,
                "pdf/edit_invalid_argument", "bad components rejected");
    qw_report_reset(report);
    block.components = 3;
    block.samples_size = 10u;
    expect_code(qw_pdf_edit_replace_draw_image8(edit, draws[1].instance_id,
                                                &block, NULL, report),
                report, QW_STATUS_ERR_INVALID_ARGUMENT,
                "pdf/edit_size_mismatch", "sample size mismatch rejected");
    qw_report_reset(report);
    block.samples_size = sizeof(uint8_t) * 8u * 8u * 3u;
    block.encoding = 9u;
    expect_code(qw_pdf_edit_replace_draw_image8(edit, draws[1].instance_id,
                                                &block, NULL, report),
                report, QW_STATUS_ERR_INVALID_ARGUMENT,
                "pdf/edit_invalid_argument", "bad encoding rejected");
    qw_report_reset(report);
    block.encoding = QW_PDF_EDIT_IMAGE_ENCODING_LOSSLESS;
    {
        uint8_t rgb[8u * 8u * 3u] = {0};
        block.samples = rgb;
        expect_code(qw_pdf_edit_replace_draw_image8(edit, draws[2].instance_id,
                                                    &block, NULL, report),
                    report, QW_STATUS_ERR_UNSUPPORTED,
                    "pdf/edit_image_unsupported", "CMYK target rejected");
        qw_report_reset(report);
        expect_code(qw_pdf_edit_replace_draw_image8(edit,
                                                    QW_PDF_EDIT_DRAW_ID(0u, 9u),
                                                    &block, NULL, report),
                    report, QW_STATUS_ERR_INVALID_ARGUMENT,
                    "pdf/edit_not_found", "unknown instance rejected");
        qw_report_reset(report);
    }
    qw_report_destroy(report);
    {
        uint8_t *out = NULL;
        size_t out_size = 0u;
        QwPdfEditHistoryInfo err_h1;
        CHECK(write_pdf(edit, &out, &out_size) &&
                  bytes_equal(out, out_size, err_base, err_base_size),
              "failed edits leave the PDF bytes unchanged");
        CHECK(qw_pdf_edit_history_info(edit, &err_h1) == QW_STATUS_OK &&
                  memcmp(&err_h0, &err_h1, sizeof(err_h0)) == 0,
              "failed edits leave the history unchanged");
        free(out);
        free(err_base);
    }
    }
    free(input);
    qw_pdf_edit_close(edit);
}

static void test_shared_two_pages(void)
{
    uint8_t *input = NULL;
    size_t input_size = 0u;
    QwPdfEdit *edit;
    QwPdfEditDraw draws[4];
    QwPdfEditDraw after[4];
    QwPdfEditImage8 block;
    QwPdfEditChange change;
    QwReport *report;
    uint8_t *baseline = NULL, *edited = NULL, *undone = NULL;
    size_t baseline_size = 0u, edited_size = 0u, undone_size = 0u;
    uint8_t *orig_pixels[4] = {NULL, NULL, NULL, NULL};
    size_t orig_sizes[4] = {0u, 0u, 0u, 0u};
    uint8_t *synth;
    size_t index;
    uint32_t w, h;
    size_t n;
    QwStatus st;

    CHECK(read_file(QW_PDF_EDIT_JPEG_SHARED, &input, &input_size),
          "read two-pages-shared fixture");
    edit = open_edit(input, input_size);
    CHECK(edit != NULL, "open two-pages-shared fixture");
    if (edit == NULL) { free(input); return; }
    CHECK(qw_pdf_edit_draw_count(edit) == 4u, "shared fixture has four draws");
    for (index = 0u; index < 4u; index++) {
        const uint8_t *p = NULL;
        size_t ps = 0u;
        memset(&draws[index], 0, sizeof(draws[index]));
        CHECK(qw_pdf_edit_draw_at(edit, index, &draws[index]) == QW_STATUS_OK &&
                  draws[index].editable &&
                  draws[index].image_object == draws[0].image_object,
              "all four draws share one editable image");
        CHECK(qw_pdf_edit_read_pixels(edit, draws[index].instance_id, &p, &ps,
                                      NULL) == QW_STATUS_OK &&
                  p != NULL, "read shared draw pixels");
        orig_pixels[index] = (uint8_t *)malloc(ps);
        orig_sizes[index] = ps;
        CHECK(orig_pixels[index] != NULL &&
                  memcpy(orig_pixels[index], p, ps) != NULL,
              "copy shared draw pixels");
    }
    w = draws[1].width;
    h = draws[1].height;
    n = (size_t)w * (size_t)h * 3u;
    CHECK(draws[1].components == 3 && orig_sizes[1] == n,
          "shared RGB draw shape");
    synth = (uint8_t *)malloc(n);
    CHECK(synth != NULL, "allocate shared synth");
    fill_rgb_gradient(synth, w, h);
    CHECK(write_pdf(edit, &baseline, &baseline_size), "write shared baseline");
    report = qw_report_create();
    memset(&block, 0, sizeof(block));
    block.struct_size = sizeof(block);
    block.width = w;
    block.height = h;
    block.components = 3;
    block.samples = synth;
    block.samples_size = n;
    block.encoding = QW_PDF_EDIT_IMAGE_ENCODING_LOSSLESS;
    st = qw_pdf_edit_replace_draw_image8(edit, draws[1].instance_id, &block,
                                         &change, report);
    CHECK(st == QW_STATUS_OK && !qw_report_failed(report),
          "replace one shared draw");
    qw_report_destroy(report);
    for (index = 0u; index < 4u; index++) {
        const uint8_t *p = NULL;
        size_t ps = 0u;
        CHECK(qw_pdf_edit_draw_at(edit, index, &after[index]) == QW_STATUS_OK,
              "read draw after shared edit");
        CHECK(qw_pdf_edit_read_pixels(edit, draws[index].instance_id, &p, &ps,
                                      NULL) == QW_STATUS_OK &&
                  ps == orig_sizes[index] && p != NULL,
              "read pixels after shared edit");
        if (index == 1u) {
            CHECK(after[index].image_object == change.new_image_object &&
                      memcmp(p, synth, n) == 0,
                  "selected draw uses the new private image");
        } else {
            CHECK(after[index].image_object == draws[index].image_object &&
                      memcmp(p, orig_pixels[index], ps) == 0,
                  "every other shared reference keeps the old image/pixels");
        }
    }
    free(orig_pixels[0]); free(orig_pixels[1]);
    free(orig_pixels[2]); free(orig_pixels[3]);
    CHECK(write_pdf(edit, &edited, &edited_size), "write shared edited PDF");
    CHECK(qw_pdf_edit_undo(edit, NULL) == QW_STATUS_OK &&
              write_pdf(edit, &undone, &undone_size) &&
              bytes_equal(undone, undone_size, baseline, baseline_size),
          "undo shared edit restores baseline");
    free(undone); free(edited); free(baseline); free(synth);
    free(input);
    qw_pdf_edit_close(edit);
}

int main(void)
{
    test_rgb_dct_lossless_project();
    test_jpeg_lossy_rgb_and_gray();
    test_smask_nested_and_errors();
    test_shared_two_pages();
    if (failures != 0) {
        fprintf(stderr, "pdf_edit_jpeg_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("pdf_edit_jpeg_test: all checks passed\n");
    return 0;
}
