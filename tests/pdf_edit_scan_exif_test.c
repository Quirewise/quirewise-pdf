/* EXIF-tagged DCT image: PDF image XObjects have no EXIF semantics.
 * A baseline grayscale JPEG carrying APP1 Exif Orientation = 6 (rotate 90 CW)
 * must read exactly like the untagged reference JPEG (stored sample
 * orientation), stay editable, scan and apply, and undo to the EXIF-bearing
 * baseline bytes. */
#include "quirewise/pdf/pdf_edit.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef QW_SCAN_EXIF_GRAY
#  define QW_SCAN_EXIF_GRAY "tests/fixtures/edit/scan-exif-gray.pdf"
#endif
#ifndef QW_SCAN_EXIF_REF
#  define QW_SCAN_EXIF_REF "tests/fixtures/edit/scan-skew-dct-gray.pdf"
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
    uint8_t *ref_in = NULL, *ref_pixels = NULL;
    uint8_t *input = NULL, *baseline = NULL, *written = NULL, *undone = NULL;
    size_t ref_size = 0u, ref_pixel_size = 0u, input_size = 0u;
    size_t baseline_size = 0u, written_size = 0u, undone_size = 0u;
    QwPdfEdit *ref_edit, *edit;
    QwPdfEditDraw ref_draw, draw, after;
    QwPdfEditScanEligibility elig;
    QwPdfEditScanDetection det;
    QwPdfEditScanPreview preview;
    QwPdfEditScanApplyInfo info;
    QwPdfEditChange change;
    QwPdfEditImage8 image8;
    const uint8_t *pixels = NULL;
    size_t pixel_size = 0u;
    uint8_t *custom = NULL;
    size_t i;

    /* Untagged reference JPEG (same stored samples, no APP1 Exif). */
    CHECK(read_file(QW_SCAN_EXIF_REF, &ref_in, &ref_size),
          "read untagged DCT reference fixture");
    ref_edit = ref_in != NULL ? open_edit(ref_in, ref_size) : NULL;
    CHECK(ref_edit != NULL, "open untagged DCT reference");
    if (ref_edit == NULL) { free(ref_in); return 1; }
    memset(&ref_draw, 0, sizeof(ref_draw));
    CHECK(qw_pdf_edit_draw_at(ref_edit, 0u, &ref_draw) == QW_STATUS_OK &&
              qw_pdf_edit_read_pixels(ref_edit, ref_draw.instance_id, &pixels,
                                      &pixel_size, NULL) == QW_STATUS_OK &&
              pixel_size == 160u * 120u && pixels != NULL,
          "decode the untagged reference JPEG samples");
    ref_pixels = (uint8_t *)malloc(pixel_size != 0u ? pixel_size : 1u);
    CHECK(ref_pixels != NULL &&
              (pixel_size == 0u || memcpy(ref_pixels, pixels, pixel_size)),
          "copy reference samples");
    ref_pixel_size = pixel_size;
    qw_pdf_edit_close(ref_edit);
    free(ref_in);

    CHECK(read_file(QW_SCAN_EXIF_GRAY, &input, &input_size),
          "read EXIF-tagged DCT fixture");
    edit = input != NULL ? open_edit(input, input_size) : NULL;
    CHECK(edit != NULL, "open EXIF-tagged DCT fixture");
    if (edit == NULL) { free(input); free(ref_pixels); return 1; }
    memset(&draw, 0, sizeof(draw));
    CHECK(qw_pdf_edit_draw_at(edit, 0u, &draw) == QW_STATUS_OK &&
              draw.editable == 1 && draw.bits_per_component == 8 &&
              draw.components == 1 && draw.width == 160u &&
              draw.height == 120u && draw.unsupported_reason == NULL,
          "EXIF-tagged DCT draw is editable 160x120 Gray");
    CHECK(write_pdf(edit, &baseline, &baseline_size) &&
              contains(baseline, baseline_size, "Exif"),
          "baseline keeps the APP1 Exif payload");
    CHECK(qw_pdf_edit_read_pixels(edit, draw.instance_id, &pixels,
                                  &pixel_size, NULL) == QW_STATUS_OK &&
              pixel_size == 160u * 120u && pixels != NULL,
          "read_pixels returns the stored 160x120 sample grid");
    CHECK(ref_pixels != NULL && pixel_size == ref_pixel_size &&
              memcmp(pixels, ref_pixels, pixel_size) == 0,
          "EXIF Orientation=6 is ignored: samples equal the untagged reference");

    memset(&elig, 0, sizeof(elig));
    elig.struct_size = sizeof(elig);
    CHECK(qw_pdf_edit_scan_eligibility(edit, 0u, &elig, NULL) ==
              QW_STATUS_OK && elig.eligible == 1 &&
              elig.draw_instance_id == draw.instance_id,
          "EXIF-tagged scan page is eligible");
    memset(&det, 0, sizeof(det));
    det.struct_size = sizeof(det);
    CHECK(qw_pdf_edit_scan_detect(edit, 0u, &det, NULL) == QW_STATUS_OK &&
              det.eligible == 1 && det.detected == 1 &&
              det.detection_state == 2u && det.width == 160u &&
              det.height == 120u && det.reason != NULL &&
              strcmp(det.reason, "scan.detected") == 0,
          "EXIF-tagged DCT scan detect reports FOUND at stored orientation");
    memset(&preview, 0, sizeof(preview));
    preview.struct_size = sizeof(preview);
    CHECK(qw_pdf_edit_scan_preview(edit, 0u, &preview, NULL) == QW_STATUS_OK &&
              preview.pixels != NULL && preview.width == 160u &&
              preview.height == 120u &&
              preview.pixels_size == 160u * 120u &&
              strcmp(preview.reason, "scan.preview_ready") == 0,
          "cropped preview of the EXIF-tagged page");
    CHECK(write_pdf(edit, &written, &written_size) &&
              bytes_equal(written, written_size, baseline, baseline_size),
          "scan preview leaves the EXIF-tagged bytes unchanged");
    free(written);
    written = NULL;
    written_size = 0u;
    memset(&info, 0, sizeof(info));
    info.struct_size = sizeof(info);
    memset(&change, 0, sizeof(change));
    CHECK(qw_pdf_edit_scan_apply(edit, 0u, &info, &change, NULL) ==
              QW_STATUS_OK && info.width == 160u && info.height == 120u &&
              info.draw_instance_id == draw.instance_id,
          "scan apply commits the EXIF-tagged draw as 8-bit Gray");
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
          "replacement is a new lossless 8-bit Gray image");
    CHECK(write_pdf(edit, &written, &written_size) &&
              written_size != baseline_size,
          "applied PDF differs from the EXIF baseline");
    free(written);
    written = NULL;
    written_size = 0u;
    CHECK(qw_pdf_edit_undo(edit, NULL) == QW_STATUS_OK &&
              write_pdf(edit, &undone, &undone_size) &&
              bytes_equal(undone, undone_size, baseline, baseline_size),
          "undo restores the EXIF-bearing baseline bytes");
    free(undone);
    undone = NULL;
    undone_size = 0u;
    qw_pdf_edit_scan_preview_destroy(&preview);

    custom = (uint8_t *)malloc(160u * 120u);
    CHECK(custom != NULL, "allocate replacement samples");
    if (custom != NULL) {
        for (i = 0u; i < 160u * 120u; i++) {
            custom[i] = (uint8_t)((i * 11u + 7u) & 0xFFu);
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
              "image8 lossless replacement succeeds on the EXIF draw");
        CHECK(qw_pdf_edit_read_pixels(edit, draw.instance_id, &pixels,
                                      &pixel_size, NULL) == QW_STATUS_OK &&
                  pixel_size == 160u * 120u && pixels != NULL &&
                  memcmp(pixels, custom, pixel_size) == 0,
              "replacement readback equals the supplied samples");
        CHECK(qw_pdf_edit_undo(edit, NULL) == QW_STATUS_OK &&
                  write_pdf(edit, &undone, &undone_size) &&
                  bytes_equal(undone, undone_size, baseline, baseline_size),
              "undo restores the EXIF baseline bytes after image8");
        free(undone);
    }
    free(custom);
    free(ref_pixels);
    free(baseline);
    free(input);
    qw_pdf_edit_close(edit);
    if (failures != 0) {
        fprintf(stderr, "pdf_edit_scan_exif_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("pdf_edit_scan_exif_test: all checks passed\n");
    return 0;
}
