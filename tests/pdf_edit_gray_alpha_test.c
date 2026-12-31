/* ALG3 R1: PDF Edit DeviceGray (+ optional SMask) replacement test. */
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

static int contains_bytes(const uint8_t *data, size_t size, const char *needle)
{
    size_t n = strlen(needle);
    size_t i;
    if (n == 0u || size < n) return 0;
    for (i = 0u; i + n <= size; i++) {
        if (memcmp(data + i, needle, n) == 0) return 1;
    }
    return 0;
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

int main(void)
{
    uint8_t *input = NULL;
    size_t input_size = 0u;
    QwPdfEdit *edit = NULL;
    QwPdfEditDraw gray_draw;
    uint64_t gray_id;
    uint8_t *gray = NULL;
    uint8_t *alpha = NULL;
    size_t pixels;
    size_t i;
    QwPdfEditGray8Alpha block;
    QwReport *report;
    uint8_t *out = NULL;
    size_t out_size = 0u;

    CHECK(read_file(QW_PDF_EDIT_GRAY_ALPHA_FIXTURE, &input, &input_size),
          "read fixture");
    edit = open_edit(input, input_size);
    CHECK(edit != NULL, "open fixture");
    {
        size_t count = 0u;
        QwPdfEditDraw draws[2];
        int found = 0;
        CHECK(qw_pdf_edit_draw_count(edit) == 2u, "two draws in fixture");
        CHECK(qw_pdf_edit_draw_at(edit, 0u, &draws[0]) == QW_STATUS_OK &&
                  qw_pdf_edit_draw_at(edit, 1u, &draws[1]) == QW_STATUS_OK,
              "read draws");
        for (count = 0u; count < 2u; count++) {
            if (draws[count].components == 1 && draws[count].editable) {
                gray_draw = draws[count];
                found = 1;
                break;
            }
        }
        CHECK(found, "found editable gray draw");
    }
    gray_id = gray_draw.instance_id;
    pixels = (size_t)gray_draw.width * (size_t)gray_draw.height;
    gray = (uint8_t *)malloc(pixels);
    alpha = (uint8_t *)malloc(pixels);
    CHECK(gray != NULL && alpha != NULL, "alloc gray/alpha blocks");
    for (i = 0u; i < pixels; i++) {
        gray[i] = (uint8_t)((i * 17u + 5u) & 255u);
        alpha[i] = (uint8_t)(i % 7u == 0u ? 0u : (i % 7u == 1u ? 255u : 64u + (i % 128u)));
    }
    memset(&block, 0, sizeof(block));
    block.width = gray_draw.width;
    block.height = gray_draw.height;
    block.gray = gray;
    block.gray_size = pixels;
    block.alpha = alpha;
    block.alpha_size = pixels;
    report = qw_report_create();
    CHECK(qw_pdf_edit_replace_draw_gray8_alpha(edit, gray_id, &block, NULL,
                                               report) == QW_STATUS_OK,
          "gray+alpha replacement succeeds");
    CHECK(!qw_report_failed(report), "gray+alpha report clean");
    qw_report_destroy(report);
    {
        QwPdfEditDraw after;
        CHECK(qw_pdf_edit_find_draw(edit, gray_id, &after) == QW_STATUS_OK &&
                  after.components == 1 && after.width == block.width &&
                  after.height == block.height,
              "replacement remains DeviceGray with same dimensions");
    }
    CHECK(write_pdf(edit, &out, &out_size), "write gray alpha PDF");
    CHECK(contains_bytes(out, out_size, "/SMask"), "gray alpha PDF has SMask");
    CHECK(contains_bytes(out, out_size, "/DeviceGray"), "gray alpha PDF has DeviceGray");
    free(out); out = NULL;

    /* Undo removes SMask and keeps DeviceGray; redo restores. */
    report = qw_report_create();
    CHECK(qw_pdf_edit_undo(edit, report) == QW_STATUS_OK, "undo gray replace");
    qw_report_destroy(report);
    CHECK(write_pdf(edit, &out, &out_size), "write after gray undo");
    CHECK(!contains_bytes(out, out_size, "/SMask"), "undo removes gray SMask");
    free(out); out = NULL;
    {
        QwPdfEditDraw after;
        CHECK(qw_pdf_edit_find_draw(edit, gray_id, &after) == QW_STATUS_OK &&
                  after.components == 1 && after.editable,
              "undo restores editable DeviceGray");
    }
    report = qw_report_create();
    CHECK(qw_pdf_edit_redo(edit, report) == QW_STATUS_OK, "redo gray replace");
    qw_report_destroy(report);
    CHECK(write_pdf(edit, &out, &out_size), "write after gray redo");
    CHECK(contains_bytes(out, out_size, "/SMask"), "redo restores gray SMask");
    free(out); out = NULL;

    /* Project save/open replay preserves event 11 and gray/SMask. */
    {
        QwBuffer project;
        QwPdfEdit *replay = NULL;
        qw_buffer_init(&project);
        report = qw_report_create();
        CHECK(qw_pdf_edit_save_project(edit, &project, report) == QW_STATUS_OK,
              "save project with gray event");
        CHECK(qw_pdf_edit_open_project(project.data, project.size, NULL, report,
                                       &replay) == QW_STATUS_OK,
              "open project with gray event");
        qw_report_destroy(report);
        if (replay != NULL) {
            CHECK(write_pdf(replay, &out, &out_size), "write gray replay PDF");
            CHECK(contains_bytes(out, out_size, "/SMask"),
                  "gray replay restores SMask");
            free(out); out = NULL;
            report = qw_report_create();
            CHECK(qw_pdf_edit_undo(replay, report) == QW_STATUS_OK,
                  "undo gray replay");
            qw_report_destroy(report);
            CHECK(write_pdf(replay, &out, &out_size), "write gray replay undo");
            CHECK(!contains_bytes(out, out_size, "/SMask"),
                  "gray replay undo removes SMask");
            free(out); out = NULL;
            qw_pdf_edit_close(replay);
        }
        qw_buffer_free(&project);
    }
    qw_pdf_edit_close(edit);

    /* Opaque gray replacement stays DeviceGray without SMask. */
    edit = open_edit(input, input_size);
    CHECK(edit != NULL, "open opaque editor");
    block.alpha = NULL;
    block.alpha_size = 0u;
    report = qw_report_create();
    CHECK(qw_pdf_edit_replace_draw_gray8_alpha(edit, gray_id, &block, NULL,
                                               report) == QW_STATUS_OK,
          "opaque gray replacement succeeds");
    qw_report_destroy(report);
    {
        QwPdfEditDraw after;
        CHECK(qw_pdf_edit_find_draw(edit, gray_id, &after) == QW_STATUS_OK &&
                  after.editable && after.components == 1,
              "opaque gray replacement remains editable DeviceGray");
    }
    CHECK(write_pdf(edit, &out, &out_size), "write opaque gray PDF");
    CHECK(!contains_bytes(out, out_size, "/SMask"), "opaque gray has no SMask");
    free(out); out = NULL;

    /* Error paths. */
    block.alpha = alpha;
    block.alpha_size = pixels;
    block.gray_size = pixels - 1u;
    report = qw_report_create();
    CHECK(qw_pdf_edit_replace_draw_gray8_alpha(edit, gray_id, &block, NULL,
                                               report) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "gray_size mismatch rejected");
    qw_report_destroy(report);
    block.gray_size = pixels;
    report = qw_report_create();
    CHECK(qw_pdf_edit_replace_draw_gray8_alpha(edit, 999999u, &block, NULL,
                                               report) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "unknown gray id rejected");
    qw_report_destroy(report);
    CHECK(qw_pdf_edit_replace_draw_gray8_alpha(NULL, 0u, &block, NULL, NULL) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "null gray edit rejected");
    block.gray = NULL;
    CHECK(qw_pdf_edit_replace_draw_gray8_alpha(edit, gray_id, &block, NULL, NULL) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "null gray samples rejected");
    qw_pdf_edit_close(edit);

    free(gray);
    free(alpha);
    free(input);
    if (failures != 0) {
        fprintf(stderr, "pdf_edit_gray_alpha_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("pdf_edit_gray_alpha_test passed\n");
    return 0;
}
