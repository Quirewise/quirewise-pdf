/* ALG3 S0 foundation: PDF Edit scan eligibility (read-only page analysis). */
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
    if ((size_t)length != 0u && fread(data, 1u, (size_t)length, file) != (size_t)length) {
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

int main(void)
{
    uint8_t *input = NULL;
    size_t input_size = 0u;
    QwPdfEdit *edit = NULL;
    QwPdfEditScanEligibility info;
    QwPdfEditDraw draw;
    QwStatus st;

    CHECK(read_file(QW_PDF_EDIT_SCAN_GRAY, &input, &input_size),
          "read scan-gray fixture");
    edit = open_edit(input, input_size);
    CHECK(edit != NULL, "open scan-gray");
    memset(&info, 0, sizeof(info));
    info.struct_size = sizeof(info);
    st = qw_pdf_edit_scan_eligibility(edit, 0u, &info, NULL);
    CHECK(st == QW_STATUS_OK, "scan eligibility call");
    CHECK(info.eligible == 1, "scan-gray page is eligible");
    CHECK(info.page_class == 3u, "scan-gray page class IMAGE_ONLY");
    CHECK((info.flags & (1u << 6)) != 0u, "scan candidate flag");
    CHECK(info.visible_text_bytes == 0u, "no visible text bytes");
    CHECK(info.page_image_coverage > 0.9, "page covered by image");
    CHECK(info.reason != NULL && strcmp(info.reason, "scan.eligible") == 0,
          "eligible reason token");
    CHECK(qw_pdf_edit_draw_at(edit, 0u, &draw) == QW_STATUS_OK &&
              draw.instance_id == info.draw_instance_id,
          "eligible draw id matches direct draw");
    {
        uint8_t *before = NULL;
        uint8_t *after = NULL;
        size_t before_size = 0u, after_size = 0u;
        CHECK(write_pdf(edit, &before, &before_size), "write before scan query");
        memset(&info, 0, sizeof(info));
        info.struct_size = sizeof(info);
        CHECK(qw_pdf_edit_scan_eligibility(edit, 0u, &info, NULL) ==
                  QW_STATUS_OK,
              "repeat scan eligibility");
        CHECK(write_pdf(edit, &after, &after_size), "write after scan query");
        CHECK(before_size == after_size &&
                  memcmp(before, after, before_size) == 0,
              "scan eligibility is read-only");
        free(before);
        free(after);
    }
    /* Invalid inputs. */
    memset(&info, 0xA5, sizeof(info));
    info.struct_size = 1u;
    CHECK(qw_pdf_edit_scan_eligibility(edit, 0u, &info, NULL) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "bad struct_size rejected");
    CHECK(all_zero(&info, sizeof(info)), "bad struct_size zeroes out_info");
    memset(&info, 0xA5, sizeof(info));
    info.struct_size = sizeof(info);
    CHECK(qw_pdf_edit_scan_eligibility(edit, 5u, &info, NULL) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "out-of-range page rejected");
    CHECK(all_zero(&info, sizeof(info)), "out-of-range page zeroes out_info");
    memset(&info, 0xA5, sizeof(info));
    info.struct_size = sizeof(info);
    CHECK(qw_pdf_edit_scan_eligibility(NULL, 0u, &info, NULL) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "null edit rejected");
    CHECK(all_zero(&info, sizeof(info)), "null edit zeroes out_info");
    CHECK(qw_pdf_edit_scan_eligibility(edit, 0u, NULL, NULL) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "null out rejected");
    qw_pdf_edit_close(edit);

    /* Two-image page (rgb-and-gray) is not a single-draw scan candidate. */
    free(input);
    input = NULL;
    input_size = 0u;
    CHECK(read_file(QW_PDF_EDIT_SCAN_RGB_GRAY, &input, &input_size),
          "read rgb-and-gray fixture");
    edit = open_edit(input, input_size);
    CHECK(edit != NULL, "open rgb-and-gray");
    memset(&info, 0, sizeof(info));
    info.struct_size = sizeof(info);
    CHECK(qw_pdf_edit_scan_eligibility(edit, 0u, &info, NULL) ==
              QW_STATUS_OK,
          "scan eligibility on two-draw page");
    CHECK(info.eligible == 0, "two-draw page is not eligible");
    CHECK(info.reason != NULL, "ineligible page has reason");
    qw_pdf_edit_close(edit);
    free(input);
    if (failures != 0) {
        fprintf(stderr, "pdf_edit_scan_eligibility_test: %d failure(s)\n",
                failures);
        return 1;
    }
    printf("pdf_edit_scan_eligibility_test passed\n");
    return 0;
}
