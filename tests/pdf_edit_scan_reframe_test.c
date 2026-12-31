/* ALG3 page-box reframe over the expanded-canvas scan contract. */
#include "quirewise/pdf/pdf_edit.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef QW_PDF_EDIT_REFRAME_SCAN
#ifndef QW_PDF_EDIT_REFRAME_SKEW
#  error "QW_PDF_EDIT_REFRAME_SKEW must be defined with QW_PDF_EDIT_REFRAME_SCAN"
#endif
#endif
#ifndef QW_PDF_EDIT_REFRAME_INHERITED
#  define QW_PDF_EDIT_REFRAME_INHERITED "tests/fixtures/edit/reframe-inherited-crop.pdf"
#endif
#ifndef QW_PDF_EDIT_REFRAME_CROP_ONLY
#  define QW_PDF_EDIT_REFRAME_CROP_ONLY "tests/fixtures/edit/reframe-crop-only.pdf"
#endif
#ifndef QW_PDF_EDIT_REFRAME_RGB_GRAY
#  define QW_PDF_EDIT_REFRAME_RGB_GRAY "tests/fixtures/edit/rgb-and-gray.pdf"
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
    QwStatus st = qw_pdf_edit_open(data, size, NULL, report, &edit);
    qw_report_destroy(report);
    return st == QW_STATUS_OK ? edit : NULL;
}

static char last_code[128];

static const char *call_error(QwStatus st, QwReport *report)
{
    (void)st;
    last_code[0] = '\0';
    if (report != NULL) {
        const QwError *error = qw_report_error(report);
        if (error != NULL && error->code[0] != '\0') {
            strncpy(last_code, error->code, sizeof(last_code) - 1u);
            last_code[sizeof(last_code) - 1u] = '\0';
        }
    }
    return last_code;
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

static int bytes_equal(const uint8_t *a, size_t as, const uint8_t *b, size_t bs)
{
    return as == bs && (as == 0u || memcmp(a, b, as) == 0);
}

static int near_value(double a, double b)
{
    double d = a - b;
    if (d < 0.0) d = -d;
    return d <= 1e-4;
}

static int box_near(const double box[4], double x0, double y0, double x1, double y1)
{
    return near_value(box[0], x0) && near_value(box[1], y0) &&
           near_value(box[2], x1) && near_value(box[3], y1);
}

static int placed_near(const QwPdfEditScanReframeInfo *info,
                       double x0, double y0, double x1, double y1)
{
    return near_value(info->placed_x0, x0) && near_value(info->placed_y0, y0) &&
           near_value(info->placed_x1, x1) && near_value(info->placed_y1, y1);
}

static int save_project(QwPdfEdit *edit, uint8_t **out_data, size_t *out_size)
{
    QwBuffer buffer;
    QwReport *report = qw_report_create();
    QwStatus st;
    uint8_t *copy = NULL;
    *out_data = NULL;
    *out_size = 0u;
    qw_buffer_init(&buffer);
    st = qw_pdf_edit_save_project(edit, &buffer, report);
    qw_report_destroy(report);
    if (st == QW_STATUS_OK && buffer.size > 0u) {
        copy = (uint8_t *)malloc(buffer.size);
        if (copy != NULL) {
            memcpy(copy, buffer.data, buffer.size);
            *out_data = copy;
            *out_size = buffer.size;
        }
    }
    qw_buffer_free(&buffer);
    return copy != NULL;
}

static QwPdfEdit *open_project(const uint8_t *data, size_t size)
{
    QwReport *report = qw_report_create();
    QwPdfEdit *edit = NULL;
    QwStatus st = qw_pdf_edit_open_project(data, size, NULL, report, &edit);
    qw_report_destroy(report);
    return st == QW_STATUS_OK ? edit : NULL;
}

static int history_equal(const QwPdfEdit *edit, const QwPdfEditHistoryInfo *h)
{
    QwPdfEditHistoryInfo now;
    return qw_pdf_edit_history_info(edit, &now) == QW_STATUS_OK &&
           memcmp(h, &now, sizeof(now)) == 0;
}

/* Inherited MediaBox [0 0 100 100] and CropBox [10 10 90 90]; placed
 * rectangle [5 5 105 105] -> both boxes grow, both become explicit. */
static void test_inherited_boxes(void)
{
    uint8_t *input = NULL;
    size_t input_size = 0u;
    QwPdfEdit *edit;
    QwPdfEditScanReframeInfo info;
    QwPdfEditHistoryInfo h0, h1;
    uint8_t *baseline = NULL, *framed = NULL, *undone = NULL, *redone = NULL;
    size_t baseline_size = 0u, framed_size = 0u, undone_size = 0u, redone_size = 0u;
    uint8_t *project = NULL;
    size_t project_size = 0u;
    QwPdfEdit *replay;
    QwStatus st;

    CHECK(read_file(QW_PDF_EDIT_REFRAME_INHERITED, &input, &input_size),
          "read inherited-crop fixture");
    edit = open_edit(input, input_size);
    CHECK(edit != NULL, "open inherited-crop fixture");
    if (edit == NULL) { free(input); return; }
    CHECK(qw_pdf_edit_history_info(edit, &h0) == QW_STATUS_OK, "history0");
    CHECK(write_pdf(edit, &baseline, &baseline_size), "write baseline");

    memset(&info, 0xA5, sizeof(info));
    info.struct_size = sizeof(info);
    st = qw_pdf_edit_scan_reframe_expanded(edit, 0u, &info, NULL);
    CHECK(st == QW_STATUS_OK, "reframe status");
    CHECK(info.reason != NULL && strcmp(info.reason, "scan.reframe_ready") == 0,
          "reframe reason ready");
    CHECK(placed_near(&info, 5.0, 5.0, 105.0, 105.0), "placed rect");
    CHECK(box_near(info.media_box, 0.0, 0.0, 100.0, 100.0), "old media box");
    CHECK(box_near(info.crop_box, 10.0, 10.0, 90.0, 90.0), "old crop box");
    CHECK(box_near(info.new_media_box, 0.0, 0.0, 105.0, 105.0), "new media box");
    CHECK(box_near(info.new_crop_box, 5.0, 5.0, 105.0, 105.0), "new crop box");
    CHECK(info.media_expanded == 1, "media expanded flag");
    CHECK(info.crop_expanded == 1, "crop expanded flag");
    CHECK(info.crop_written == 1, "crop written flag");
    CHECK(qw_pdf_edit_history_info(edit, &h1) == QW_STATUS_OK, "history1");
    CHECK(h1.undo_depth == h0.undo_depth + 1u, "one history revision");
    CHECK(write_pdf(edit, &framed, &framed_size), "write framed");
    CHECK(contains(framed, framed_size, "/MediaBox [0 0 105 105]"),
          "written MediaBox expanded");
    CHECK(contains(framed, framed_size, "/CropBox [5 5 105 105]"),
          "written CropBox explicit");

    /* Idempotent second call: no revision, no event, identical bytes. */
    memset(&info, 0, sizeof(info));
    info.struct_size = sizeof(info);
    st = qw_pdf_edit_scan_reframe_expanded(edit, 0u, &info, NULL);
    CHECK(st == QW_STATUS_OK, "second reframe status");
    CHECK(info.reason != NULL &&
          strcmp(info.reason, "scan.reframe_unchanged") == 0,
          "second reframe unchanged");
    CHECK(info.media_expanded == 0 && info.crop_expanded == 0 &&
          info.crop_written == 0, "unchanged flags");
    CHECK(box_near(info.new_crop_box, 5.0, 5.0, 105.0, 105.0),
          "unchanged crop stays framed value");
    CHECK(history_equal(edit, &h1), "unchanged adds no revision");

    /* Undo/redo of the reframe: boxes return to the inherited originals. */
    CHECK(qw_pdf_edit_undo(edit, NULL) == QW_STATUS_OK, "undo reframe");
    CHECK(write_pdf(edit, &undone, &undone_size), "write undone");
    CHECK(bytes_equal(undone, undone_size, baseline, baseline_size),
          "undo restores baseline bytes/boxes");
    CHECK(qw_pdf_edit_redo(edit, NULL) == QW_STATUS_OK, "redo reframe");
    CHECK(write_pdf(edit, &redone, &redone_size), "write redone");
    CHECK(bytes_equal(redone, redone_size, framed, framed_size),
          "redo restores framed bytes");

    /* Project replay: event 12 reproduces boxes and history. */
    CHECK(save_project(edit, &project, &project_size), "save project");
    replay = open_project(project, project_size);
    CHECK(replay != NULL, "open project");
    if (replay != NULL) {
        QwPdfEditHistoryInfo expect;
        uint8_t *reopened = NULL;
        size_t reopened_size = 0u;
        CHECK(qw_pdf_edit_history_info(edit, &expect) == QW_STATUS_OK,
              "expected history");
        CHECK(history_equal(replay, &expect), "replayed history equals");
        CHECK(write_pdf(replay, &reopened, &reopened_size), "write reopened");
        CHECK(bytes_equal(reopened, reopened_size, framed, framed_size),
              "reopened bytes equal framed");
        CHECK(qw_pdf_edit_undo(replay, NULL) == QW_STATUS_OK, "replay undo");
        free(reopened);
        reopened = NULL;
        CHECK(write_pdf(replay, &reopened, &reopened_size), "write replay undo");
        CHECK(bytes_equal(reopened, reopened_size, baseline, baseline_size),
              "replay undo returns to baseline");
        free(reopened);
        qw_pdf_edit_close(replay);
    }
    free(project);
    free(undone);
    free(redone);
    free(baseline);
    free(framed);
    free(input);
    qw_pdf_edit_close(edit);
}

/* Inherited MediaBox [0 0 100 100] and CropBox [20 20 80 80]; the placed
 * rectangle [0 0 100 100] fits the MediaBox but grows only the CropBox. */
static void test_crop_only(void)
{
    uint8_t *input = NULL;
    size_t input_size = 0u;
    QwPdfEdit *edit;
    QwPdfEditScanReframeInfo info;
    QwPdfEditHistoryInfo h0, h1;
    uint8_t *framed = NULL, *baseline = NULL;
    size_t framed_size = 0u, baseline_size = 0u;
    QwStatus st;

    CHECK(read_file(QW_PDF_EDIT_REFRAME_CROP_ONLY, &input, &input_size),
          "read crop-only fixture");
    edit = open_edit(input, input_size);
    CHECK(edit != NULL, "open crop-only fixture");
    if (edit == NULL) { free(input); return; }
    CHECK(qw_pdf_edit_history_info(edit, &h0) == QW_STATUS_OK, "crop history0");
    CHECK(write_pdf(edit, &baseline, &baseline_size), "crop write baseline");
    memset(&info, 0, sizeof(info));
    info.struct_size = sizeof(info);
    st = qw_pdf_edit_scan_reframe_expanded(edit, 0u, &info, NULL);
    CHECK(st == QW_STATUS_OK, "crop reframe status");
    CHECK(info.reason != NULL && strcmp(info.reason, "scan.reframe_ready") == 0,
          "crop reason ready");
    CHECK(placed_near(&info, 0.0, 0.0, 100.0, 100.0), "crop placed");
    CHECK(box_near(info.media_box, 0.0, 0.0, 100.0, 100.0), "crop old media");
    CHECK(box_near(info.crop_box, 20.0, 20.0, 80.0, 80.0), "crop old crop");
    CHECK(box_near(info.new_media_box, 0.0, 0.0, 100.0, 100.0),
          "crop media unchanged");
    CHECK(box_near(info.new_crop_box, 0.0, 0.0, 100.0, 100.0),
          "crop new crop");
    CHECK(info.media_expanded == 0, "crop media flag 0");
    CHECK(info.crop_expanded == 1, "crop expanded flag 1");
    CHECK(info.crop_written == 1, "crop written flag 1");
    CHECK(qw_pdf_edit_history_info(edit, &h1) == QW_STATUS_OK, "crop history1");
    CHECK(h1.undo_depth == h0.undo_depth + 1u, "crop one revision");
    CHECK(write_pdf(edit, &framed, &framed_size), "crop write framed");
    CHECK(contains(framed, framed_size, "/MediaBox [0 0 100 100]"),
          "crop media box kept");
    CHECK(contains(framed, framed_size, "/CropBox [0 0 100 100]"),
          "crop box explicit expanded");
    CHECK(qw_pdf_edit_undo(edit, NULL) == QW_STATUS_OK, "crop undo");
    {
        uint8_t *undone = NULL;
        size_t undone_size = 0u;
        CHECK(write_pdf(edit, &undone, &undone_size), "crop write undone");
        CHECK(bytes_equal(undone, undone_size, baseline, baseline_size),
              "crop undo restores baseline bytes");
        free(undone);
    }
    free(framed);
    free(baseline);
    free(input);
    qw_pdf_edit_close(edit);
}

static void test_errors(void)
{
    uint8_t *input = NULL;
    size_t input_size = 0u;
    QwPdfEdit *edit;
    QwPdfEditScanReframeInfo info;
    QwReport *report;
    QwPdfEditHistoryInfo h0, h1;
    uint8_t *before = NULL, *after = NULL;
    size_t before_size = 0u, after_size = 0u;
    QwStatus st;

    report = qw_report_create();
    CHECK(qw_pdf_edit_scan_reframe_expanded(NULL, 0u, &info, report) ==
          QW_STATUS_ERR_INVALID_ARGUMENT, "NULL edit rejected");
    CHECK(call_error(QW_STATUS_OK, report) != NULL &&
          strcmp(last_code, "pdf/edit_invalid_argument") == 0,
          "NULL edit code");
    qw_report_reset(report);

    CHECK(read_file(QW_PDF_EDIT_REFRAME_INHERITED, &input, &input_size),
          "read error fixture");
    edit = open_edit(input, input_size);
    CHECK(edit != NULL, "open error fixture");
    if (edit == NULL) { free(input); qw_report_destroy(report); return; }
    CHECK(qw_pdf_edit_history_info(edit, &h0) == QW_STATUS_OK, "err history0");
    CHECK(write_pdf(edit, &before, &before_size), "err write before");

    CHECK(qw_pdf_edit_scan_reframe_expanded(edit, 0u, NULL, report) ==
          QW_STATUS_ERR_INVALID_ARGUMENT, "NULL out rejected");
    qw_report_reset(report);

    memset(&info, 0xA5, sizeof(info));
    info.struct_size = 7u;
    CHECK(qw_pdf_edit_scan_reframe_expanded(edit, 0u, &info, report) ==
          QW_STATUS_ERR_INVALID_ARGUMENT, "bad struct_size rejected");
    CHECK(all_zero(&info, sizeof(info)), "bad struct_size zeroes output");
    CHECK(call_error(QW_STATUS_OK, report) != NULL &&
          strcmp(last_code, "pdf/edit_invalid_argument") == 0,
          "bad struct_size code");
    qw_report_reset(report);

    memset(&info, 0xA5, sizeof(info));
    info.struct_size = sizeof(info);
    CHECK(qw_pdf_edit_scan_reframe_expanded(edit, 3u, &info, report) ==
          QW_STATUS_ERR_INVALID_ARGUMENT, "bad page rejected");
    CHECK(all_zero(&info, sizeof(info)), "bad page zeroes output");
    qw_report_reset(report);

    /* ID-less sanity: an ineligible page (two direct draws) is rejected and
     * leaves bytes/history/output untouched. */
    free(input);
    input = NULL;
    CHECK(read_file(QW_PDF_EDIT_REFRAME_RGB_GRAY, &input, &input_size),
          "read rgb-gray fixture");
    {
        QwPdfEdit *edit2 = open_edit(input, input_size);
        uint8_t *b2 = NULL, *a2 = NULL;
        size_t b2s = 0u, a2s = 0u;
        QwPdfEditHistoryInfo e2h0, e2h1;
        CHECK(edit2 != NULL, "open rgb-gray fixture");
        if (edit2 != NULL) {
            CHECK(qw_pdf_edit_history_info(edit2, &e2h0) == QW_STATUS_OK,
                  "rgbgray history0");
            CHECK(write_pdf(edit2, &b2, &b2s), "rgbgray write before");
            memset(&info, 0xA5, sizeof(info));
            info.struct_size = sizeof(info);
            st = qw_pdf_edit_scan_reframe_expanded(edit2, 0u, &info, report);
            CHECK(st == QW_STATUS_ERR_UNSUPPORTED, "ineligible rejected");
            CHECK(all_zero(&info, sizeof(info)), "ineligible zeroes output");
            CHECK(call_error(QW_STATUS_OK, report) != NULL &&
                  strcmp(last_code, "pdf/scan_not_eligible") == 0,
                  "ineligible code");
            CHECK(history_equal(edit2, &e2h0), "ineligible history unchanged");
            qw_report_reset(report);
            CHECK(write_pdf(edit2, &a2, &a2s), "rgbgray write after");
            CHECK(bytes_equal(b2, b2s, a2, a2s), "ineligible bytes unchanged");
            CHECK(qw_pdf_edit_history_info(edit2, &e2h1) == QW_STATUS_OK,
                  "rgbgray history1");
            free(b2);
            free(a2);
            qw_pdf_edit_close(edit2);
        }
    }

    CHECK(history_equal(edit, &h0), "error fixture history unchanged");
    CHECK(write_pdf(edit, &after, &after_size), "err write after");
    CHECK(bytes_equal(before, before_size, after, after_size),
          "error fixture bytes unchanged");
    CHECK(qw_pdf_edit_history_info(edit, &h1) == QW_STATUS_OK, "err history1");
    free(before);
    free(after);
    free(input);
    qw_pdf_edit_close(edit);
    qw_report_destroy(report);
}

#ifdef QW_PDF_EDIT_REFRAME_SCAN
/* End-to-end: skewed Gray scan -> expanded preview/apply (R2 wrapper) ->
 * reframe expands MediaBox to the placed rotated canvas. */
static void test_scan_flow(void)
{
    uint8_t *input = NULL;
    size_t input_size = 0u;
    QwPdfEdit *edit;
    QwPdfEditScanDetection det;
    QwPdfEditScanPreview preview;
    QwPdfEditScanApplyInfo apply;
    QwPdfEditScanReframeInfo info;
    QwPdfEditHistoryInfo h0, h1, h2;
    uint8_t *baseline = NULL, *after_apply = NULL, *framed = NULL;
    size_t baseline_size = 0u, after_apply_size = 0u, framed_size = 0u;
    QwStatus st;

    CHECK(read_file(QW_PDF_EDIT_REFRAME_SKEW, &input, &input_size),
          "read skew fixture");
    edit = open_edit(input, input_size);
    CHECK(edit != NULL, "open skew fixture");
    if (edit == NULL) { free(input); return; }
    CHECK(qw_pdf_edit_history_info(edit, &h0) == QW_STATUS_OK, "skew history0");
    CHECK(write_pdf(edit, &baseline, &baseline_size), "skew write baseline");

    memset(&det, 0, sizeof(det));
    det.struct_size = sizeof(det);
    st = qw_pdf_edit_scan_detect(edit, 0u, &det, NULL);
    CHECK(st == QW_STATUS_OK && det.eligible == 1 && det.detected == 1,
          "skew detect found");
    memset(&preview, 0, sizeof(preview));
    preview.struct_size = sizeof(preview);
    st = qw_pdf_edit_scan_preview_expanded(edit, 0u, &preview, NULL);
    CHECK(st == QW_STATUS_OK, "skew expanded preview");
    CHECK(preview.width == 165u && preview.height == 127u,
          "expanded preview 165x127");
    qw_pdf_edit_scan_preview_destroy(&preview);

    memset(&apply, 0, sizeof(apply));
    apply.struct_size = sizeof(apply);
    st = qw_pdf_edit_scan_apply_expanded(edit, 0u, &apply, NULL, NULL);
    CHECK(st == QW_STATUS_OK && apply.width == 165u && apply.height == 127u,
          "expanded apply 165x127");
    CHECK(qw_pdf_edit_history_info(edit, &h1) == QW_STATUS_OK,
          "skew history1");
    CHECK(h1.undo_depth == h0.undo_depth + 1u, "apply adds one revision");
    CHECK(write_pdf(edit, &after_apply, &after_apply_size),
          "skew write after apply");

    memset(&info, 0, sizeof(info));
    info.struct_size = sizeof(info);
    st = qw_pdf_edit_scan_reframe_expanded(edit, 0u, &info, NULL);
    CHECK(st == QW_STATUS_OK, "skew reframe status");
    CHECK(info.reason != NULL && strcmp(info.reason, "scan.reframe_ready") == 0,
          "skew reframe ready");
    CHECK(placed_near(&info, -2.5, -3.50004, 162.5, 123.49992),
          "skew placed rect from R2 wrapper CTM");
    CHECK(box_near(info.media_box, 0.0, 0.0, 160.0, 120.0),
          "skew old MediaBox");
    CHECK(box_near(info.new_media_box, -2.5, -3.50004, 162.5, 123.49992),
          "skew new MediaBox");
    CHECK(box_near(info.new_crop_box, -2.5, -3.50004, 162.5, 123.49992),
          "skew implicit CropBox follows");
    CHECK(info.media_expanded == 1 && info.crop_expanded == 0 &&
          info.crop_written == 0, "skew reframe flags");
    CHECK(qw_pdf_edit_history_info(edit, &h2) == QW_STATUS_OK,
          "skew history2");
    CHECK(h2.undo_depth == h1.undo_depth + 1u, "reframe adds one revision");
    CHECK(write_pdf(edit, &framed, &framed_size), "skew write framed");
    CHECK(contains(framed, framed_size,
                   "/MediaBox [-2.5 -3.50004 162.5 123.49992]"),
          "written expanded MediaBox");
    CHECK(!contains(framed, framed_size, "/CropBox"),
          "no explicit CropBox when the page had none");

    /* Reframe again: unchanged, no revision. */
    memset(&info, 0, sizeof(info));
    info.struct_size = sizeof(info);
    CHECK(qw_pdf_edit_scan_reframe_expanded(edit, 0u, &info, NULL) ==
          QW_STATUS_OK && info.reason != NULL &&
          strcmp(info.reason, "scan.reframe_unchanged") == 0,
          "skew reframe idempotent");
    CHECK(history_equal(edit, &h2), "skew unchanged adds no revision");

    /* Undo reframe -> post-apply bytes; redo -> framed bytes. */
    CHECK(qw_pdf_edit_undo(edit, NULL) == QW_STATUS_OK, "skew undo reframe");
    {
        uint8_t *undone = NULL;
        size_t undone_size = 0u;
        CHECK(write_pdf(edit, &undone, &undone_size), "skew write undone");
        CHECK(bytes_equal(undone, undone_size, after_apply, after_apply_size),
              "undo reframe restores post-apply bytes");
        free(undone);
    }
    CHECK(qw_pdf_edit_redo(edit, NULL) == QW_STATUS_OK, "skew redo reframe");
    {
        uint8_t *redone = NULL;
        size_t redone_size = 0u;
        CHECK(write_pdf(edit, &redone, &redone_size), "skew write redone");
        CHECK(bytes_equal(redone, redone_size, framed, framed_size),
              "redo reframe restores framed bytes");
        free(redone);
    }

    /* Project save/open with events 11 + 12; undo twice returns to baseline. */
    {
        QwBuffer project;
        QwReport *report = qw_report_create();
        qw_buffer_init(&project);
        st = qw_pdf_edit_save_project(edit, &project, report);
        qw_report_destroy(report);
        CHECK(st == QW_STATUS_OK && project.size > 0u, "skew save project");
        if (st == QW_STATUS_OK && project.size > 0u) {
            QwPdfEdit *replay = open_project(project.data, project.size);
            CHECK(replay != NULL, "skew open project");
            if (replay != NULL) {
                QwPdfEditHistoryInfo expect;
                uint8_t *reopened = NULL;
                size_t reopened_size = 0u;
                CHECK(qw_pdf_edit_history_info(edit, &expect) == QW_STATUS_OK,
                      "skew expected history");
                CHECK(history_equal(replay, &expect),
                      "skew replay history equals");
                CHECK(write_pdf(replay, &reopened, &reopened_size),
                      "skew write reopened");
                CHECK(bytes_equal(reopened, reopened_size, framed, framed_size),
                      "skew reopened bytes equal framed");
                free(reopened);
                reopened = NULL;
                CHECK(qw_pdf_edit_undo(replay, NULL) == QW_STATUS_OK,
                      "skew replay undo 1");
                CHECK(write_pdf(replay, &reopened, &reopened_size),
                      "skew write undo1");
                CHECK(bytes_equal(reopened, reopened_size, after_apply,
                                  after_apply_size),
                      "skew replay undo1 == post-apply");
                free(reopened);
                reopened = NULL;
                CHECK(qw_pdf_edit_undo(replay, NULL) == QW_STATUS_OK,
                      "skew replay undo 2");
                CHECK(write_pdf(replay, &reopened, &reopened_size),
                      "skew write undo2");
                CHECK(bytes_equal(reopened, reopened_size, baseline,
                                  baseline_size),
                      "skew replay undo2 == baseline");
                free(reopened);
                qw_pdf_edit_close(replay);
            }
        }
        qw_buffer_free(&project);
    }

    free(baseline);
    free(after_apply);
    free(framed);
    free(input);
    qw_pdf_edit_close(edit);
}
#endif

int main(void)
{
    test_inherited_boxes();
    test_crop_only();
    test_errors();
#ifdef QW_PDF_EDIT_REFRAME_SCAN
    test_scan_flow();
#endif
    if (failures != 0) {
        fprintf(stderr, "pdf_edit_scan_reframe_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("pdf_edit_scan_reframe_test: all checks passed\n");
    return 0;
}
