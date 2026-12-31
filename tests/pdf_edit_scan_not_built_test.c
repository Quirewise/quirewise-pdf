/* ALG3 scan API when QUIREWISE_PDF_BUILD_SCAN is OFF: symbols exist but
 * return pdf/scan_not_built and leave outputs zeroed. */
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

static int all_zero(const void *data, size_t size)
{
    const uint8_t *bytes = (const uint8_t *)data;
    size_t i;
    for (i = 0u; i < size; i++) {
        if (bytes[i] != 0u) return 0;
    }
    return 1;
}

int main(void)
{
    uint8_t *input = NULL;
    size_t input_size = 0u;
    QwReport *report;
    QwPdfEdit *edit = NULL;
    QwPdfEditScanDetection detection;
    QwPdfEditScanPreview preview;
    QwPdfEditScanApplyInfo info;
    QwPdfEditChange change;
    QwPdfEditChange sentinel;

    CHECK(read_file(QW_PDF_EDIT_SCAN_GRAY, &input, &input_size),
          "read scan-gray fixture");
    report = qw_report_create();
    CHECK(qw_pdf_edit_open(input, input_size, NULL, report, &edit) ==
              QW_STATUS_OK,
          "open scan-gray editor");
    qw_report_destroy(report);
    CHECK(edit != NULL, "editor handle");

    memset(&detection, 0xA5, sizeof(detection));
    detection.struct_size = sizeof(detection);
    CHECK(qw_pdf_edit_scan_detect(edit, 0u, &detection, NULL) ==
              QW_STATUS_ERR_UNSUPPORTED,
          "detect returns UNSUPPORTED when scan is not built");
    CHECK(all_zero(&detection, sizeof(detection)),
          "detect leaves no output when scan is not built");

    memset(&preview, 0xA5, sizeof(preview));
    preview.struct_size = sizeof(preview);
    CHECK(qw_pdf_edit_scan_preview(edit, 0u, &preview, NULL) ==
              QW_STATUS_ERR_UNSUPPORTED,
          "preview returns UNSUPPORTED when scan is not built");
    CHECK(all_zero(&preview, sizeof(preview)),
          "preview leaves no output when scan is not built");

    memset(&info, 0xA5, sizeof(info));
    info.struct_size = sizeof(info);
    memset(&sentinel, 0x5A, sizeof(sentinel));
    memcpy(&change, &sentinel, sizeof(change));
    CHECK(qw_pdf_edit_scan_apply(edit, 0u, &info, &change, NULL) ==
              QW_STATUS_ERR_UNSUPPORTED,
          "apply returns UNSUPPORTED when scan is not built");
    CHECK(all_zero(&info, sizeof(info)),
          "apply leaves no output when scan is not built");
    CHECK(memcmp(&change, &sentinel, sizeof(change)) == 0,
          "apply leaves out_change untouched when scan is not built");
    CHECK(qw_pdf_edit_can_undo(edit) == 0, "no history revision is added");

    CHECK(qw_pdf_edit_scan_detect(edit, 0u, NULL, NULL) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "null output is still rejected");
    qw_pdf_edit_scan_preview_destroy(NULL);
    qw_pdf_edit_close(edit);
    free(input);
    if (failures != 0) {
        fprintf(stderr, "pdf_edit_scan_not_built_test: %d failure(s)\n",
                failures);
        return 1;
    }
    printf("pdf_edit_scan_not_built_test passed\n");
    return 0;
}
