/* ALG3 PDF scan codec/colour corpus:
 * - DCTDecode (JPEG) Gray/RGB scan pages are editable scan targets (detect,
 *   cropped/expanded preview, apply, undo);
 * - SMask, 16-bit Gray, ICCBased, DeviceCMYK, /Decode, JPX, CCITT and
 *   JBIG2 draws stay non-editable and every scan entry point rejects the page
 *   with a stable reason/error while leaving state and bytes unchanged.
 *   1/2/4-bit DeviceGray is covered by pdf_edit_scan_lowbit_test.c; valid
 *   /Indexed PLTE images by pdf_edit_scan_indexed_test.c (this table keeps an
 *   Indexed image whose sample indices exceed hival). */
#include "quirewise/pdf/pdf_edit.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef QW_SCAN_DCT_GRAY
#  define QW_SCAN_DCT_GRAY "tests/fixtures/edit/scan-skew-dct-gray.pdf"
#endif
#ifndef QW_SCAN_DCT_RGB
#  define QW_SCAN_DCT_RGB "tests/fixtures/edit/scan-skew-dct-rgb.pdf"
#endif
#ifndef QW_SCAN_REJECT_DIR
#  define QW_SCAN_REJECT_DIR "tests/fixtures/edit"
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

static int history_equal(const QwPdfEdit *edit, const QwPdfEditHistoryInfo *h)
{
    QwPdfEditHistoryInfo now;
    return qw_pdf_edit_history_info(edit, &now) == QW_STATUS_OK &&
           memcmp(h, &now, sizeof(now)) == 0;
}

static void scan_dct_supported(const char *path, int components)
{
    uint8_t *input = NULL, *baseline = NULL, *written = NULL, *undone = NULL;
    size_t input_size = 0u, baseline_size = 0u, written_size = 0u, undone_size = 0u;
    QwPdfEdit *edit;
    QwPdfEditDraw draw, after;
    QwPdfEditScanEligibility elig;
    QwPdfEditScanDetection det;
    QwPdfEditScanPreview preview, expanded;
    QwPdfEditScanApplyInfo info;
    QwPdfEditChange change;
    const uint8_t *pixels = NULL;
    size_t pixel_size = 0u;
    size_t expected;
    int expanded_ok;
    char label[128];

    snprintf(label, sizeof(label), "DCT %d-component scan fixture", components);
    CHECK(read_file(path, &input, &input_size), label);
    edit = open_edit(input, input_size);
    CHECK(edit != NULL, "open DCT scan fixture");
    if (edit == NULL) { free(input); return; }
    memset(&draw, 0, sizeof(draw));
    CHECK(qw_pdf_edit_draw_at(edit, 0u, &draw) == QW_STATUS_OK &&
              draw.editable == 1 && draw.components == components &&
              draw.width == 160u && draw.height == 120u,
          "DCT draw is editable with the expected components");
    expected = (size_t)160u * 120u * (size_t)components;
    CHECK(write_pdf(edit, &baseline, &baseline_size), "write DCT baseline");

    memset(&elig, 0, sizeof(elig));
    elig.struct_size = sizeof(elig);
    CHECK(qw_pdf_edit_scan_eligibility(edit, 0u, &elig, NULL) ==
              QW_STATUS_OK && elig.eligible == 1 &&
              elig.draw_instance_id == draw.instance_id,
          "DCT scan page is eligible");
    memset(&det, 0, sizeof(det));
    det.struct_size = sizeof(det);
    CHECK(qw_pdf_edit_scan_detect(edit, 0u, &det, NULL) == QW_STATUS_OK &&
              det.eligible == 1 && det.detected == 1 &&
              det.detection_state == 2u && det.width == 160u &&
              det.height == 120u && det.reason != NULL &&
              strcmp(det.reason, "scan.detected") == 0,
          "DCT scan detect reports FOUND");
    CHECK(fabs(det.baseline_angle_degrees - 2.35) <= 0.8,
          "DCT scan angle near the source skew");

    memset(&preview, 0, sizeof(preview));
    preview.struct_size = sizeof(preview);
    CHECK(qw_pdf_edit_scan_preview(edit, 0u, &preview, NULL) == QW_STATUS_OK &&
              preview.pixels != NULL && preview.width == 160u &&
              preview.height == 120u && preview.pixels_size == expected &&
              strcmp(preview.reason, "scan.preview_ready") == 0,
          "DCT cropped preview size/layout");
    memset(&info, 0, sizeof(info));
    info.struct_size = sizeof(info);
    memset(&change, 0, sizeof(change));
    CHECK(qw_pdf_edit_scan_apply(edit, 0u, &info, &change, NULL) ==
              QW_STATUS_OK,
          "DCT cropped apply");
    CHECK(info.width == 160u && info.height == 120u &&
              info.draw_instance_id == draw.instance_id,
          "DCT cropped apply info");
    CHECK(qw_pdf_edit_read_pixels(edit, draw.instance_id, &pixels,
                                  &pixel_size, NULL) == QW_STATUS_OK &&
              pixel_size == expected && pixels != NULL &&
              memcmp(pixels, preview.pixels, expected) == 0,
          "DCT apply readback equals the preview");
    CHECK(write_pdf(edit, &written, &written_size) &&
              written_size != baseline_size,
          "DCT applied PDF differs from baseline");
    CHECK(qw_pdf_edit_draw_at(edit, 0u, &after) == QW_STATUS_OK &&
              after.editable == 1 && after.components == components &&
              after.image_object == change.new_image_object,
          "DCT draw stays editable after apply");
    CHECK(qw_pdf_edit_undo(edit, NULL) == QW_STATUS_OK &&
              write_pdf(edit, &undone, &undone_size) &&
              bytes_equal(undone, undone_size, baseline, baseline_size),
          "undo DCT apply restores baseline bytes");
    free(written); written = NULL; written_size = 0u;
    free(undone); undone = NULL; undone_size = 0u;
    qw_pdf_edit_scan_preview_destroy(&preview);

    memset(&expanded, 0, sizeof(expanded));
    expanded.struct_size = sizeof(expanded);
    expanded_ok = qw_pdf_edit_scan_preview_expanded(edit, 0u, &expanded,
                                                    NULL) == QW_STATUS_OK;
    CHECK(expanded_ok && expanded.pixels != NULL &&
              expanded.crop_x == 0u && expanded.crop_y == 0u &&
              expanded.pixels_size ==
                  (size_t)expanded.width * expanded.height *
                      (size_t)components &&
              strcmp(expanded.reason, "scan.preview_expanded_ready") == 0,
          "DCT expanded preview full canvas");
    if (expanded_ok) {
        memset(&info, 0, sizeof(info));
        info.struct_size = sizeof(info);
        memset(&change, 0, sizeof(change));
        CHECK(qw_pdf_edit_scan_apply_expanded(edit, 0u, &info, &change, NULL) ==
                  QW_STATUS_OK &&
                  info.width == expanded.width &&
                  info.height == expanded.height,
              "DCT expanded apply succeeds with rotated dimensions");
        CHECK(qw_pdf_edit_read_pixels(edit, draw.instance_id, &pixels,
                                      &pixel_size, NULL) == QW_STATUS_OK &&
                  pixel_size == expanded.pixels_size && pixels != NULL &&
                  memcmp(pixels, expanded.pixels, pixel_size) == 0,
              "DCT expanded apply readback equals the expanded preview");
        CHECK(qw_pdf_edit_undo(edit, NULL) == QW_STATUS_OK &&
                  write_pdf(edit, &undone, &undone_size) &&
                  bytes_equal(undone, undone_size, baseline, baseline_size),
              "undo DCT expanded apply restores baseline bytes");
    }
    qw_pdf_edit_scan_preview_destroy(&expanded);
    free(undone);
    free(written);
    free(baseline);
    free(input);
    qw_pdf_edit_close(edit);
}

typedef struct RejectCase {
    const char *file;
    const char *needle;
    int draw_reason_required;
    int image8_allowed;
} RejectCase;

static void scan_reject_case(const RejectCase *rc)
{
    char path[1024];
    uint8_t *input = NULL, *baseline = NULL, *after = NULL;
    size_t input_size = 0u, baseline_size = 0u, after_size = 0u;
    QwPdfEdit *edit;
    QwPdfEditDraw draw;
    QwPdfEditScanEligibility elig;
    QwPdfEditScanDetection det;
    QwPdfEditScanPreview preview;
    QwPdfEditScanApplyInfo info;
    QwPdfEditImage8 image8;
    QwPdfEditHistoryInfo h0, h1;
    QwReport *report;
    const uint8_t *pixels = NULL;
    size_t pixel_size = 0u;
    int elligible_reason_ok;
    const char *what = rc->file;

    snprintf(path, sizeof(path), "%s/%s", QW_SCAN_REJECT_DIR, rc->file);
    CHECK(read_file(path, &input, &input_size), what);
    edit = open_edit(input, input_size);
    CHECK(edit != NULL, what);
    if (edit == NULL) { free(input); return; }
    memset(&draw, 0, sizeof(draw));
    CHECK(qw_pdf_edit_draw_at(edit, 0u, &draw) == QW_STATUS_OK, what);
    CHECK(draw.editable == 0 && draw.unsupported_reason != NULL &&
              strstr(draw.unsupported_reason, rc->needle) != NULL,
          "draw is non-editable with the expected unsupported reason");
    CHECK(qw_pdf_edit_history_info(edit, &h0) == QW_STATUS_OK &&
              write_pdf(edit, &baseline, &baseline_size),
          "capture baseline for rejection case");

    memset(&elig, 0xA5, sizeof(elig));
    elig.struct_size = sizeof(elig);
    CHECK(qw_pdf_edit_scan_eligibility(edit, 0u, &elig, NULL) ==
              QW_STATUS_OK,
          "eligibility runs for rejection case");
    elligible_reason_ok =
        elig.eligible == 0 && elig.reason != NULL &&
        (rc->draw_reason_required
             ? strcmp(elig.reason, "scan.draw_unsupported") == 0
             : (strcmp(elig.reason, "scan.draw_unsupported") == 0 ||
                strcmp(elig.reason, "scan.no_page_covering_image") == 0 ||
                strcmp(elig.reason, "scan.not_scan_candidate") == 0 ||
                strcmp(elig.reason, "scan.page_not_image_only") == 0));
    CHECK(elligible_reason_ok, "eligibility rejects the scan target");

    memset(&det, 0xA5, sizeof(det));
    det.struct_size = sizeof(det);
    CHECK(qw_pdf_edit_scan_detect(edit, 0u, &det, NULL) == QW_STATUS_OK &&
              det.eligible == 0 && det.detected == 0 &&
              det.reason != NULL && strcmp(det.reason, elig.reason) == 0,
          "detect reports the eligibility rejection reason");
    memset(&preview, 0xA5, sizeof(preview));
    preview.struct_size = sizeof(preview);
    report = qw_report_create();
    expect_code(qw_pdf_edit_scan_preview(edit, 0u, &preview, report),
                report, QW_STATUS_ERR_UNSUPPORTED, "pdf/scan_not_eligible",
                "cropped preview rejects the non-eligible scan target");
    CHECK(all_zero(&preview, sizeof(preview)), "rejected preview zeroed");
    qw_report_reset(report);
    memset(&preview, 0xA5, sizeof(preview));
    preview.struct_size = sizeof(preview);
    expect_code(qw_pdf_edit_scan_preview_expanded(edit, 0u, &preview, report),
                report, QW_STATUS_ERR_UNSUPPORTED, "pdf/scan_not_eligible",
                "expanded preview rejects the non-eligible scan target");
    CHECK(all_zero(&preview, sizeof(preview)),
          "rejected expanded preview zeroed");
    qw_report_reset(report);
    memset(&info, 0xA5, sizeof(info));
    info.struct_size = sizeof(info);
    expect_code(qw_pdf_edit_scan_apply(edit, 0u, &info, NULL, report),
                report, QW_STATUS_ERR_UNSUPPORTED, "pdf/scan_not_eligible",
                "cropped apply rejects the non-eligible scan target");
    CHECK(all_zero(&info, sizeof(info)), "rejected apply zeroed");
    qw_report_reset(report);
    memset(&info, 0xA5, sizeof(info));
    info.struct_size = sizeof(info);
    expect_code(qw_pdf_edit_scan_apply_expanded(edit, 0u, &info, NULL,
                                                report),
                report, QW_STATUS_ERR_UNSUPPORTED, "pdf/scan_not_eligible",
                "expanded apply rejects the non-eligible scan target");
    CHECK(all_zero(&info, sizeof(info)), "rejected expanded apply zeroed");
    qw_report_reset(report);
    expect_code(qw_pdf_edit_read_pixels(edit, draw.instance_id, &pixels,
                                        &pixel_size, report),
                report, QW_STATUS_ERR_UNSUPPORTED,
                "pdf/edit_image_unsupported",
                "read_pixels rejects the unsupported image kind");
    CHECK(pixels == NULL && pixel_size == 0u,
          "rejected read_pixels clears outputs");
    qw_report_reset(report);
    memset(&image8, 0, sizeof(image8));
    {
        uint8_t dummy[4] = {1u, 2u, 3u, 4u};
        image8.struct_size = sizeof(image8);
        image8.width = 1u;
        image8.height = 1u;
        image8.components = 1;
        image8.samples = dummy;
        image8.samples_size = 1u;
        image8.encoding = QW_PDF_EDIT_IMAGE_ENCODING_LOSSLESS;
    }
    if (rc->image8_allowed) {
        QwPdfEditChange  change;
        /* Existing-SMask targets are accepted by the opaque image8 API (the
         * old SMask no longer applies to the selected draw); undo restores. */
        CHECK(qw_pdf_edit_replace_draw_image8(edit, draw.instance_id,
                                              &image8, &change, report) ==
                  QW_STATUS_OK,
              "image8 accepts the existing-SMask target");
        qw_report_reset(report);
        CHECK(qw_pdf_edit_undo(edit, NULL) == QW_STATUS_OK,
              "undo the SMask-accepting image8 replacement");
        /* Undo returns the cursor to the baseline state but keeps the
         * branch in history; rebase the reference snapshot for the
         * remaining unchanged-state checks. */
        CHECK(qw_pdf_edit_history_info(edit, &h0) == QW_STATUS_OK &&
                  h0.undo_depth == 0u,
              "undo restores the baseline cursor");
    } else {
        expect_code(qw_pdf_edit_replace_draw_image8(edit, draw.instance_id,
                                                    &image8, NULL, report),
                    report, QW_STATUS_ERR_UNSUPPORTED,
                    "pdf/edit_image_unsupported",
                    "image8 rejects the unsupported target");
    }
    qw_report_reset(report);
    qw_report_destroy(report);
    CHECK(history_equal(edit, &h0), "rejections add no history revision");
    CHECK(qw_pdf_edit_history_info(edit, &h1) == QW_STATUS_OK &&
              memcmp(&h0, &h1, sizeof(h0)) == 0,
          "history is unchanged after rejections");
    CHECK(write_pdf(edit, &after, &after_size) &&
              bytes_equal(after, after_size, baseline, baseline_size),
          "rejections leave the PDF bytes unchanged");
    free(after);
    free(baseline);
    free(input);
    qw_pdf_edit_close(edit);
}

int main(void)
{
    static const RejectCase cases[] = {
        {"scan-reject-gray-smask.pdf", "soft masks (/SMask)", 1, 1},
        {"scan-reject-gray16.pdf", "only 8-bit image samples", 1, 0},
        {"scan-reject-indexed.pdf", "above hival", 1, 0},
        {"scan-reject-icc.pdf", "DeviceRGB and DeviceGray", 1, 0},
        {"scan-reject-cmyk.pdf", "DeviceRGB and DeviceGray", 1, 0},
        {"scan-reject-decode.pdf", "/Decode arrays", 1, 0},
        {"scan-reject-jpx.pdf", "JPXDecode", 1, 0},
        {"scan-reject-ccitt.pdf", "CCITTFaxDecode", 1, 0},
        {"scan-reject-jbig2.pdf", "JBIG2Decode", 1, 0},
    };
    size_t i;

    scan_dct_supported(QW_SCAN_DCT_GRAY, 1);
    scan_dct_supported(QW_SCAN_DCT_RGB, 3);
    for (i = 0u; i < sizeof(cases) / sizeof(cases[0]); i++) {
        scan_reject_case(&cases[i]);
    }
    if (failures != 0) {
        fprintf(stderr, "pdf_edit_scan_codec_color_test: %d failure(s)\n",
                failures);
        return 1;
    }
    printf("pdf_edit_scan_codec_color_test: all checks passed\n");
    return 0;
}
