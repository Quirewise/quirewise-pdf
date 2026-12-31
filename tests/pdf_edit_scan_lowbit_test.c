/* ALG3 low-bit DeviceGray expansion:
 * 1/2/4-bit DeviceGray images are presented as expanded 8-bit Gray views for
 * editing and are eligible scan targets; the original packed stream is
 * preserved until a replacement commits an 8-bit image.  4-bit RGB and 1-bit
 * Gray with /Decode stay rejected with the documented contracts. */
#include "quirewise/pdf/pdf_edit.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef QW_SCAN_LOWBIT_DIR
#  define QW_SCAN_LOWBIT_DIR "tests/fixtures/edit"
#endif
#ifndef QW_SCAN_LOWBIT_ORIG
#  define QW_SCAN_LOWBIT_ORIG "tests/tools/data/scan-lowbit-gray.orig.raw"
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

static void test_lowbit_scan(const char *name, int bits)
{
    char path[1024];
    char label[192];
    uint8_t *orig = NULL, *input = NULL, *baseline = NULL, *written = NULL;
    uint8_t *undone = NULL, *expected = NULL, *custom = NULL;
    size_t orig_size = 0u, input_size = 0u, baseline_size = 0u;
    size_t written_size = 0u, undone_size = 0u;
    QwPdfEdit *edit;
    QwPdfEditDraw draw, after;
    QwPdfEditScanEligibility elig;
    QwPdfEditScanDetection det;
    QwPdfEditScanPreview preview, expanded;
    QwPdfEditScanApplyInfo info;
    QwPdfEditChange change;
    QwPdfEditImage8 image8;
    const uint8_t *pixels = NULL;
    size_t pixel_size = 0u;
    unsigned maxval = (1u << (unsigned)bits) - 1u;
    size_t i;
    int mismatch = 0;
    int expanded_ok;

    snprintf(path, sizeof(path), "%s/%s", QW_SCAN_LOWBIT_DIR, name);
    snprintf(label, sizeof(label), "%s: %d-bit DeviceGray", name, bits);
    CHECK(read_file(QW_SCAN_LOWBIT_ORIG, &orig, &orig_size) &&
              orig_size == 160u * 120u,
          label);
    CHECK(read_file(path, &input, &input_size), label);
    edit = input != NULL ? open_edit(input, input_size) : NULL;
    CHECK(edit != NULL, label);
    if (edit == NULL || orig == NULL) { free(orig); free(input); return; }
    CHECK(write_pdf(edit, &baseline, &baseline_size), label);
    memset(&draw, 0, sizeof(draw));
    CHECK(qw_pdf_edit_draw_at(edit, 0u, &draw) == QW_STATUS_OK &&
              draw.editable == 1 && draw.bits_per_component == 8 &&
              draw.components == 1 && draw.width == 160u &&
              draw.height == 120u && draw.unsupported_reason == NULL,
          "low-bit Gray is exposed as editable 8-bit Gray");
    {
        char token[48];
        snprintf(token, sizeof(token), "/BitsPerComponent %d", bits);
        CHECK(contains(baseline, baseline_size, token),
              "baseline keeps the original packed BitsPerComponent");
    }
    expected = (uint8_t *)malloc(160u * 120u);
    CHECK(expected != NULL, "allocate expected expansion");
    if (expected != NULL) {
        for (i = 0u; i < 160u * 120u; i++) {
            unsigned quantized = (unsigned)orig[i] >> (8 - bits);
            expected[i] = (uint8_t)((quantized * 255u + maxval / 2u) / maxval);
        }
        CHECK(qw_pdf_edit_read_pixels(edit, draw.instance_id, &pixels,
                                      &pixel_size, NULL) == QW_STATUS_OK &&
                  pixel_size == 160u * 120u && pixels != NULL,
              "read_pixels returns the expanded Gray view");
        if (pixels != NULL && pixel_size == 160u * 120u) {
            for (i = 0u; i < pixel_size; i++) {
                if (pixels[i] != expected[i]) mismatch++;
            }
        }
        CHECK(mismatch == 0,
              "expanded samples equal the scaled quantized source");
    }

    memset(&elig, 0, sizeof(elig));
    elig.struct_size = sizeof(elig);
    CHECK(qw_pdf_edit_scan_eligibility(edit, 0u, &elig, NULL) ==
              QW_STATUS_OK && elig.eligible == 1 &&
              elig.draw_instance_id == draw.instance_id,
          "low-bit Gray scan page is eligible");
    memset(&det, 0, sizeof(det));
    det.struct_size = sizeof(det);
    CHECK(qw_pdf_edit_scan_detect(edit, 0u, &det, NULL) == QW_STATUS_OK &&
              det.eligible == 1 && det.detected == 1 &&
              det.detection_state == 2u && det.width == 160u &&
              det.height == 120u && det.reason != NULL &&
              strcmp(det.reason, "scan.detected") == 0,
          "expanded low-bit Gray scan detects FOUND");
    memset(&preview, 0, sizeof(preview));
    preview.struct_size = sizeof(preview);
    CHECK(qw_pdf_edit_scan_preview(edit, 0u, &preview, NULL) == QW_STATUS_OK &&
              preview.pixels != NULL && preview.width == 160u &&
              preview.height == 120u &&
              preview.pixels_size == 160u * 120u &&
              strcmp(preview.reason, "scan.preview_ready") == 0,
          "cropped preview of the expanded page");
    memset(&info, 0, sizeof(info));
    info.struct_size = sizeof(info);
    memset(&change, 0, sizeof(change));
    CHECK(qw_pdf_edit_scan_apply(edit, 0u, &info, &change, NULL) ==
              QW_STATUS_OK && info.width == 160u && info.height == 120u &&
              info.draw_instance_id == draw.instance_id,
          "scan apply commits the expanded Gray page as 8-bit");
    CHECK(qw_pdf_edit_read_pixels(edit, draw.instance_id, &pixels,
                                  &pixel_size, NULL) == QW_STATUS_OK &&
              pixel_size == preview.pixels_size && pixels != NULL &&
              memcmp(pixels, preview.pixels, pixel_size) == 0,
          "apply readback equals the preview");
    CHECK(qw_pdf_edit_draw_at(edit, 0u, &after) == QW_STATUS_OK &&
              after.editable == 1 && after.components == 1 &&
              after.bits_per_component == 8 &&
              after.image_object == change.new_image_object &&
              after.width == 160u && after.height == 120u,
          "replacement image is a conventional 8-bit Gray image");
    /* The replaced image is a new 8-bit object; an unreferenced copy of the
     * old low-bit object may remain in the file and is not used by the page. */
    CHECK(write_pdf(edit, &written, &written_size) &&
              written_size != baseline_size &&
              contains(written, written_size, "/BitsPerComponent 8"),
          "written PDF references the new 8-bit image object");
    free(written);
    written = NULL;
    written_size = 0u;
    CHECK(qw_pdf_edit_undo(edit, NULL) == QW_STATUS_OK &&
              write_pdf(edit, &undone, &undone_size) &&
              bytes_equal(undone, undone_size, baseline, baseline_size),
          "undo restores the packed low-bit baseline bytes");
    free(undone);
    undone = NULL;
    undone_size = 0u;
    qw_pdf_edit_scan_preview_destroy(&preview);

    memset(&expanded, 0, sizeof(expanded));
    expanded.struct_size = sizeof(expanded);
    expanded_ok = qw_pdf_edit_scan_preview_expanded(edit, 0u, &expanded,
                                                    NULL) == QW_STATUS_OK;
    CHECK(expanded_ok && expanded.pixels != NULL &&
              expanded.crop_x == 0u && expanded.crop_y == 0u &&
              expanded.pixels_size ==
                  (size_t)expanded.width * expanded.height &&
              strcmp(expanded.reason, "scan.preview_expanded_ready") == 0,
          "expanded preview of the expanded page");
    if (expanded_ok) {
        memset(&info, 0, sizeof(info));
        info.struct_size = sizeof(info);
        memset(&change, 0, sizeof(change));
        CHECK(qw_pdf_edit_scan_apply_expanded(edit, 0u, &info, &change,
                                              NULL) == QW_STATUS_OK &&
                  info.width == expanded.width &&
                  info.height == expanded.height,
              "expanded apply succeeds on the expanded page");
        CHECK(qw_pdf_edit_read_pixels(edit, draw.instance_id, &pixels,
                                      &pixel_size, NULL) == QW_STATUS_OK &&
                  pixel_size == expanded.pixels_size && pixels != NULL &&
                  memcmp(pixels, expanded.pixels, pixel_size) == 0,
              "expanded apply readback equals the expanded preview");
        CHECK(qw_pdf_edit_undo(edit, NULL) == QW_STATUS_OK &&
                  write_pdf(edit, &undone, &undone_size) &&
                  bytes_equal(undone, undone_size, baseline, baseline_size),
              "undo expanded apply restores the baseline bytes");
        free(undone);
        undone = NULL;
        undone_size = 0u;
    }
    qw_pdf_edit_scan_preview_destroy(&expanded);

    custom = (uint8_t *)malloc(160u * 120u);
    CHECK(custom != NULL, "allocate custom Gray samples");
    if (custom != NULL) {
        for (i = 0u; i < 160u * 120u; i++) {
            custom[i] = (uint8_t)((i * 7u + (size_t)bits * 13u + 5u) & 0xFFu);
        }
        memset(&image8, 0, sizeof(image8));
        image8.struct_size = sizeof(image8);
        image8.width = 160u;
        image8.height = 120u;
        image8.components = 1;
        image8.samples = custom;
        image8.samples_size = 160u * 120u;
        image8.encoding = QW_PDF_EDIT_IMAGE_ENCODING_LOSSLESS;
        memset(&change, 0, sizeof(change));
        CHECK(qw_pdf_edit_replace_draw_image8(edit, draw.instance_id, &image8,
                                              &change, NULL) == QW_STATUS_OK,
              "image8 replacement succeeds on the expanded draw");
        CHECK(qw_pdf_edit_read_pixels(edit, draw.instance_id, &pixels,
                                      &pixel_size, NULL) == QW_STATUS_OK &&
                  pixel_size == 160u * 120u && pixels != NULL &&
                  memcmp(pixels, custom, pixel_size) == 0,
              "image8 readback equals the replacement samples");
        CHECK(qw_pdf_edit_undo(edit, NULL) == QW_STATUS_OK &&
                  write_pdf(edit, &undone, &undone_size) &&
                  bytes_equal(undone, undone_size, baseline, baseline_size),
              "undo image8 restores the low-bit baseline bytes");
        free(undone);
        undone = NULL;
    }
    free(custom);
    free(expected);
    free(baseline);
    free(input);
    free(orig);
    qw_pdf_edit_close(edit);
}

static void test_small_gray4(void)
{
    char path[1024];
    uint8_t *input = NULL, *baseline = NULL, *undone = NULL;
    size_t input_size = 0u, baseline_size = 0u, undone_size = 0u;
    QwPdfEdit *edit;
    QwPdfEditDraw draw;
    const uint8_t *pixels = NULL;
    size_t pixel_size = 0u;
    uint8_t expected[64];
    uint8_t custom[64];
    size_t i;
    int mismatch = 0;

    snprintf(path, sizeof(path), "%s/scan-reject-gray4.pdf", QW_SCAN_LOWBIT_DIR);
    CHECK(read_file(path, &input, &input_size), "read 8x8 4-bit Gray fixture");
    edit = input != NULL ? open_edit(input, input_size) : NULL;
    CHECK(edit != NULL, "open 8x8 4-bit Gray fixture");
    if (edit == NULL) { free(input); return; }
    CHECK(write_pdf(edit, &baseline, &baseline_size), "4-bit baseline bytes");
    memset(&draw, 0, sizeof(draw));
    CHECK(qw_pdf_edit_draw_at(edit, 0u, &draw) == QW_STATUS_OK &&
              draw.editable == 1 && draw.bits_per_component == 8 &&
              draw.components == 1 && draw.width == 8u && draw.height == 8u,
          "8x8 4-bit Gray draw is exposed as editable 8-bit Gray");
    for (i = 0u; i < 32u; i++) {
        unsigned raw = (unsigned)((i * 5u + 3u) & 0xFFu);
        expected[i * 2u] = (uint8_t)((raw >> 4) * 17u);
        expected[i * 2u + 1u] = (uint8_t)((raw & 0x0Fu) * 17u);
    }
    CHECK(qw_pdf_edit_read_pixels(edit, draw.instance_id, &pixels,
                                  &pixel_size, NULL) == QW_STATUS_OK &&
              pixel_size == 64u && pixels != NULL,
          "8x8 4-bit Gray read_pixels returns 64 expanded bytes");
    if (pixels != NULL && pixel_size == 64u) {
        for (i = 0u; i < 64u; i++) {
            if (pixels[i] != expected[i]) mismatch++;
        }
    }
    CHECK(mismatch == 0, "nibble expansion (MSB first, x17) is exact");
    for (i = 0u; i < 64u; i++) custom[i] = (uint8_t)(i * 3u + 1u);
    {
        QwPdfEditImage8 image8;
        QwPdfEditChange change;
        memset(&image8, 0, sizeof(image8));
        image8.struct_size = sizeof(image8);
        image8.width = 8u;
        image8.height = 8u;
        image8.components = 1;
        image8.samples = custom;
        image8.samples_size = 64u;
        image8.encoding = QW_PDF_EDIT_IMAGE_ENCODING_LOSSLESS;
        memset(&change, 0, sizeof(change));
        CHECK(qw_pdf_edit_replace_draw_image8(edit, draw.instance_id, &image8,
                                              &change, NULL) == QW_STATUS_OK,
              "replace the 4-bit Gray image with 8-bit samples");
        CHECK(qw_pdf_edit_read_pixels(edit, draw.instance_id, &pixels,
                                      &pixel_size, NULL) == QW_STATUS_OK &&
                  pixel_size == 64u && pixels != NULL &&
                  memcmp(pixels, custom, 64u) == 0,
              "readback of the 8-bit replacement");
        CHECK(qw_pdf_edit_undo(edit, NULL) == QW_STATUS_OK &&
                  write_pdf(edit, &undone, &undone_size) &&
                  bytes_equal(undone, undone_size, baseline, baseline_size),
              "undo restores the 4-bit baseline bytes");
    }
    free(undone);
    free(baseline);
    free(input);
    qw_pdf_edit_close(edit);
}

static void test_reject(const char *name, const char *needle)
{
    char path[1024];
    char label[160];
    uint8_t *input = NULL, *baseline = NULL, *after = NULL;
    size_t input_size = 0u, baseline_size = 0u, after_size = 0u;
    QwPdfEdit *edit;
    QwPdfEditDraw draw;
    QwPdfEditScanEligibility elig;
    QwPdfEditScanPreview preview;
    QwReport *report;
    const uint8_t *pixels = NULL;
    size_t pixel_size = 0u;

    snprintf(path, sizeof(path), "%s/%s", QW_SCAN_LOWBIT_DIR, name);
    snprintf(label, sizeof(label), "%s", name);
    CHECK(read_file(path, &input, &input_size), label);
    edit = input != NULL ? open_edit(input, input_size) : NULL;
    CHECK(edit != NULL, label);
    if (edit == NULL) { free(input); return; }
    memset(&draw, 0, sizeof(draw));
    CHECK(qw_pdf_edit_draw_at(edit, 0u, &draw) == QW_STATUS_OK &&
              draw.editable == 0 && draw.unsupported_reason != NULL &&
              strstr(draw.unsupported_reason, needle) != NULL,
          "rejected draw carries the documented unsupported reason");
    CHECK(write_pdf(edit, &baseline, &baseline_size), label);
    report = qw_report_create();
    expect_code(qw_pdf_edit_read_pixels(edit, draw.instance_id, &pixels,
                                        &pixel_size, report),
                report, QW_STATUS_ERR_UNSUPPORTED,
                "pdf/edit_image_unsupported",
                "read_pixels keeps rejecting the unsupported conversion");
    CHECK(pixels == NULL && pixel_size == 0u, "rejected read clears outputs");
    qw_report_reset(report);
    memset(&elig, 0, sizeof(elig));
    elig.struct_size = sizeof(elig);
    CHECK(qw_pdf_edit_scan_eligibility(edit, 0u, &elig, NULL) ==
              QW_STATUS_OK && elig.eligible == 0 && elig.reason != NULL &&
              strcmp(elig.reason, "scan.draw_unsupported") == 0,
          "scan eligibility keeps rejecting the unsupported draw");
    memset(&preview, 0xA5, sizeof(preview));
    preview.struct_size = sizeof(preview);
    expect_code(qw_pdf_edit_scan_preview(edit, 0u, &preview, report),
                report, QW_STATUS_ERR_UNSUPPORTED, "pdf/scan_not_eligible",
                "scan preview rejects the unsupported draw");
    CHECK(all_zero(&preview, sizeof(preview)), "rejected preview zeroed");
    CHECK(write_pdf(edit, &after, &after_size) &&
              bytes_equal(after, after_size, baseline, baseline_size),
          "rejections leave the PDF bytes unchanged");
    qw_report_reset(report);
    qw_report_destroy(report);
    free(after);
    free(baseline);
    free(input);
    qw_pdf_edit_close(edit);
}

int main(void)
{
    test_lowbit_scan("scan-lowbit-gray1.pdf", 1);
    test_lowbit_scan("scan-lowbit-gray2.pdf", 2);
    test_lowbit_scan("scan-lowbit-gray4.pdf", 4);
    test_lowbit_scan("scan-lowbit-gray4-flate.pdf", 4);
    test_small_gray4();
    test_reject("scan-reject-rgb4.pdf", "only 8-bit image samples");
    test_reject("scan-reject-gray1-decode.pdf", "/Decode arrays");
    if (failures != 0) {
        fprintf(stderr, "pdf_edit_scan_lowbit_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("pdf_edit_scan_lowbit_test: all checks passed\n");
    return 0;
}
