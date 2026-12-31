/* ALG3 CCITTFaxDecode 1-bit DeviceGray expansion (G4, G3 1D/2D):
 * DecodeParms K/Columns/Rows mapping, /BlackIs1 accepted without visual flip
 * (decoded bits are ink, matching the repository IR CCITT decoder), EOL
 * tolerated, wrapper filter chain stripped; editing/scan/apply/image8 all use
 * the expanded 8-bit Gray view and undo restores the CCITT baseline bytes.
 * EncodedByteAlign, DamagedRowsBeforeError, /Columns mismatch, /ImageMask and
 * 8-bit CCITT keep their documented rejections. */
#include "quirewise/pdf/pdf_edit.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef QW_CCITT_DIR
#  define QW_CCITT_DIR "tests/fixtures/edit"
#endif
#ifndef QW_CCITT_ORIG
#  define QW_CCITT_ORIG "tests/tools/data/scan-lowbit-gray.orig.raw"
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

static void test_ccitt_positive(const char *name, const uint8_t *orig,
                                size_t orig_size)
{
    char path[1024];
    uint8_t *input = NULL, *baseline = NULL, *written = NULL, *undone = NULL;
    uint8_t *custom = NULL;
    size_t input_size = 0u, baseline_size = 0u, written_size = 0u;
    size_t undone_size = 0u;
    QwPdfEdit *edit;
    QwPdfEditDraw draw, after;
    QwPdfEditScanEligibility elig;
    QwPdfEditScanDetection det;
    QwPdfEditScanPreview preview;
    QwPdfEditScanApplyInfo info;
    QwPdfEditChange change;
    QwPdfEditImage8 image8;
    const uint8_t *pixels = NULL;
    size_t pixel_size = 0u;
    size_t i;
    int mismatch = 0;

    snprintf(path, sizeof(path), "%s/%s", QW_CCITT_DIR, name);
    CHECK(read_file(path, &input, &input_size), name);
    edit = input != NULL ? open_edit(input, input_size) : NULL;
    CHECK(edit != NULL, name);
    if (edit == NULL) { free(input); return; }
    CHECK(write_pdf(edit, &baseline, &baseline_size) &&
              contains(baseline, baseline_size, "/CCITTFaxDecode"),
          "baseline keeps the CCITTFaxDecode stream");
    memset(&draw, 0, sizeof(draw));
    CHECK(qw_pdf_edit_draw_at(edit, 0u, &draw) == QW_STATUS_OK &&
              draw.editable == 1 && draw.bits_per_component == 8 &&
              draw.components == 1 && draw.width == 160u &&
              draw.height == 120u && draw.unsupported_reason == NULL,
          "CCITT 1-bit Gray is exposed as editable 8-bit Gray");
    CHECK(qw_pdf_edit_read_pixels(edit, draw.instance_id, &pixels,
                                  &pixel_size, NULL) == QW_STATUS_OK &&
              pixel_size == 160u * 120u && pixels != NULL,
          "CCITT read_pixels returns 160x120 expanded bytes");
    if (pixels != NULL && pixel_size == orig_size) {
        for (i = 0u; i < pixel_size; i++) {
            uint8_t expected = orig[i] < 128u ? 0u : 255u;
            if (pixels[i] != expected) mismatch++;
        }
    }
    CHECK(mismatch == 0,
          "CCITT decoded bits map ink to 0 and paper to 255 (same as 1-bit source)");

    memset(&elig, 0, sizeof(elig));
    elig.struct_size = sizeof(elig);
    CHECK(qw_pdf_edit_scan_eligibility(edit, 0u, &elig, NULL) ==
              QW_STATUS_OK && elig.eligible == 1 &&
              elig.draw_instance_id == draw.instance_id,
          "CCITT scan page is eligible");
    memset(&det, 0, sizeof(det));
    det.struct_size = sizeof(det);
    CHECK(qw_pdf_edit_scan_detect(edit, 0u, &det, NULL) == QW_STATUS_OK &&
              det.eligible == 1 && det.detected == 1 &&
              det.detection_state == 2u && det.width == 160u &&
              det.height == 120u && det.reason != NULL &&
              strcmp(det.reason, "scan.detected") == 0,
          "CCITT scan detect reports FOUND");
    memset(&preview, 0, sizeof(preview));
    preview.struct_size = sizeof(preview);
    CHECK(qw_pdf_edit_scan_preview(edit, 0u, &preview, NULL) == QW_STATUS_OK &&
              preview.pixels != NULL && preview.width == 160u &&
              preview.height == 120u &&
              preview.pixels_size == 160u * 120u &&
              strcmp(preview.reason, "scan.preview_ready") == 0,
          "CCITT cropped preview");
    CHECK(write_pdf(edit, &written, &written_size) &&
              bytes_equal(written, written_size, baseline, baseline_size),
          "CCITT preview leaves the bytes unchanged");
    free(written);
    written = NULL;
    written_size = 0u;
    memset(&info, 0, sizeof(info));
    info.struct_size = sizeof(info);
    memset(&change, 0, sizeof(change));
    CHECK(qw_pdf_edit_scan_apply(edit, 0u, &info, &change, NULL) ==
              QW_STATUS_OK && info.width == 160u && info.height == 120u &&
              info.draw_instance_id == draw.instance_id,
          "CCITT scan apply commits an 8-bit Gray replacement");
    CHECK(qw_pdf_edit_read_pixels(edit, draw.instance_id, &pixels,
                                  &pixel_size, NULL) == QW_STATUS_OK &&
              pixel_size == preview.pixels_size && pixels != NULL &&
              memcmp(pixels, preview.pixels, pixel_size) == 0,
          "CCITT apply readback equals the preview");
    CHECK(qw_pdf_edit_draw_at(edit, 0u, &after) == QW_STATUS_OK &&
              after.editable == 1 && after.bits_per_component == 8 &&
              after.components == 1 &&
              after.image_object == change.new_image_object,
          "CCITT replacement is a conventional 8-bit Gray image");
    CHECK(write_pdf(edit, &written, &written_size) &&
              written_size != baseline_size &&
              contains(written, written_size, "/BitsPerComponent 8"),
          "written CCITT replacement is 8-bit");
    free(written);
    written = NULL;
    written_size = 0u;
    CHECK(qw_pdf_edit_undo(edit, NULL) == QW_STATUS_OK &&
              write_pdf(edit, &undone, &undone_size) &&
              bytes_equal(undone, undone_size, baseline, baseline_size),
          "undo restores the CCITT baseline bytes");
    free(undone);
    undone = NULL;
    undone_size = 0u;
    qw_pdf_edit_scan_preview_destroy(&preview);

    custom = (uint8_t *)malloc(160u * 120u);
    CHECK(custom != NULL, "allocate replacement samples");
    if (custom != NULL) {
        for (i = 0u; i < 160u * 120u; i++) {
            custom[i] = (uint8_t)((i * 9u + 11u) & 0xFFu);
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
              "image8 replacement succeeds on the CCITT draw");
        CHECK(qw_pdf_edit_read_pixels(edit, draw.instance_id, &pixels,
                                      &pixel_size, NULL) == QW_STATUS_OK &&
                  pixel_size == 160u * 120u && pixels != NULL &&
                  memcmp(pixels, custom, pixel_size) == 0,
              "image8 readback equals the replacement samples");
        CHECK(qw_pdf_edit_undo(edit, NULL) == QW_STATUS_OK &&
                  write_pdf(edit, &undone, &undone_size) &&
                  bytes_equal(undone, undone_size, baseline, baseline_size),
              "undo image8 restores the CCITT baseline bytes");
        free(undone);
    }
    free(custom);
    free(baseline);
    free(input);
    qw_pdf_edit_close(edit);
}

static void test_ccitt_reject(const char *name, const char *needle)
{
    char path[1024];
    uint8_t *input = NULL, *baseline = NULL, *after = NULL;
    size_t input_size = 0u, baseline_size = 0u, after_size = 0u;
    QwPdfEdit *edit;
    QwPdfEditDraw draw;
    QwPdfEditScanEligibility elig;
    QwPdfEditScanPreview preview;
    QwReport *report;
    const uint8_t *pixels = NULL;
    size_t pixel_size = 0u;

    snprintf(path, sizeof(path), "%s/%s", QW_CCITT_DIR, name);
    CHECK(read_file(path, &input, &input_size), name);
    edit = input != NULL ? open_edit(input, input_size) : NULL;
    CHECK(edit != NULL, name);
    if (edit == NULL) { free(input); return; }
    memset(&draw, 0, sizeof(draw));
    CHECK(qw_pdf_edit_draw_at(edit, 0u, &draw) == QW_STATUS_OK &&
              draw.editable == 0 && draw.unsupported_reason != NULL &&
              strstr(draw.unsupported_reason, needle) != NULL,
          name);
    CHECK(write_pdf(edit, &baseline, &baseline_size), name);
    report = qw_report_create();
    expect_code(qw_pdf_edit_read_pixels(edit, draw.instance_id, &pixels,
                                        &pixel_size, report),
                report, QW_STATUS_ERR_UNSUPPORTED,
                "pdf/edit_image_unsupported",
                "read_pixels rejects the unsupported CCITT variant");
    CHECK(pixels == NULL && pixel_size == 0u, "rejected read clears outputs");
    qw_report_reset(report);
    memset(&elig, 0, sizeof(elig));
    elig.struct_size = sizeof(elig);
    CHECK(qw_pdf_edit_scan_eligibility(edit, 0u, &elig, NULL) ==
              QW_STATUS_OK && elig.eligible == 0 && elig.reason != NULL &&
              strcmp(elig.reason, "scan.draw_unsupported") == 0,
          "scan eligibility rejects the unsupported CCITT variant");
    memset(&preview, 0xA5, sizeof(preview));
    preview.struct_size = sizeof(preview);
    expect_code(qw_pdf_edit_scan_preview(edit, 0u, &preview, report),
                report, QW_STATUS_ERR_UNSUPPORTED, "pdf/scan_not_eligible",
                "scan preview rejects the unsupported CCITT variant");
    CHECK(all_zero(&preview, sizeof(preview)), "rejected preview zeroed");
    CHECK(write_pdf(edit, &after, &after_size) &&
              bytes_equal(after, after_size, baseline, baseline_size),
          "rejections leave the bytes unchanged");
    qw_report_reset(report);
    qw_report_destroy(report);
    free(after);
    free(baseline);
    free(input);
    qw_pdf_edit_close(edit);
}

int main(void)
{
    uint8_t *orig = NULL;
    size_t orig_size = 0u;

    CHECK(read_file(QW_CCITT_ORIG, &orig, &orig_size) &&
              orig_size == 160u * 120u,
          "read 160x120 bilevel source");
    if (orig != NULL) {
        test_ccitt_positive("scan-ccitt-g4-gray.pdf", orig, orig_size);
        test_ccitt_positive("scan-ccitt-g3-1d-gray.pdf", orig, orig_size);
        test_ccitt_positive("scan-ccitt-g3-2d-gray.pdf", orig, orig_size);
        test_ccitt_positive("scan-ccitt-g4-flate-gray.pdf", orig, orig_size);
        free(orig);
    }
    test_ccitt_reject("scan-reject-ccitt-align.pdf",
                      "EncodedByteAlign is not supported");
    test_ccitt_reject("scan-reject-ccitt-damaged.pdf",
                      "DamagedRowsBeforeError is not supported");
    test_ccitt_reject("scan-reject-ccitt-columns.pdf",
                      "/Columns does not match");
    test_ccitt_reject("scan-reject-ccitt-imagemask.pdf",
                      "image masks are not supported");
    test_ccitt_reject("scan-reject-ccitt.pdf",
                      "CCITTFaxDecode images are not supported");
    if (failures != 0) {
        fprintf(stderr, "pdf_edit_scan_ccitt_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("pdf_edit_scan_ccitt_test: all checks passed\n");
    return 0;
}
