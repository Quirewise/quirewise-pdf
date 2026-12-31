/* ALG3 PDF embedded-image alpha/SMask vertical slice test. */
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
    const char *path = QW_PDF_EDIT_ALPHA_FIXTURE;
    uint8_t *input = NULL;
    size_t input_size = 0u;
    QwPdfEdit *edit = NULL;
    QwPdfEditDraw draw;
    uint8_t *rgba = NULL;
    size_t pixels;
    size_t i;
    QwReport *report;
    QwStatus st;
    QwPdfEditRgba8 block;
    uint8_t *out = NULL;
    size_t out_size = 0u;
    int input_has_smask;

    CHECK(read_file(path, &input, &input_size), "read fixture");
    input_has_smask = contains_bytes(input, input_size, "/SMask");
    CHECK(!input_has_smask, "fixture has no pre-existing SMask");
    edit = open_edit(input, input_size);
    CHECK(edit != NULL, "open fixture");
    CHECK(qw_pdf_edit_draw_at(edit, 0u, &draw) == QW_STATUS_OK && draw.editable,
          "first draw editable");
    pixels = (size_t)draw.width * (size_t)draw.height;
    rgba = (uint8_t *)malloc(pixels * 4u);
    CHECK(rgba != NULL, "allocate RGBA block");
    for (i = 0u; i < pixels; i++) {
        rgba[i * 4u + 0u] = (uint8_t)((i * 13u + 7u) & 255u);
        rgba[i * 4u + 1u] = (uint8_t)((i * 29u + 3u) & 255u);
        rgba[i * 4u + 2u] = (uint8_t)((i * 41u + 11u) & 255u);
        rgba[i * 4u + 3u] = (uint8_t)(i % 5u == 0u ? 0u : 128u + (i % 128u));
    }
    memset(&block, 0, sizeof(block));
    block.width = draw.width;
    block.height = draw.height;
    block.pixels = rgba;
    block.size = pixels * 4u;

    /* Existing opaque-only API must keep rejecting non-opaque input. */
    {
        QwPdfEdit *probe = open_edit(input, input_size);
        QwReport *probe_report = qw_report_create();
        CHECK(probe != NULL, "open probe editor");
        st = qw_pdf_edit_replace_draw_rgba8(probe, draw.instance_id, &block, NULL,
                                            probe_report);
        CHECK(st == QW_STATUS_ERR_UNSUPPORTED, "old API still rejects non-opaque");
        CHECK(qw_report_failed(probe_report), "old API reports alpha error");
        qw_report_destroy(probe_report);
        qw_pdf_edit_close(probe);
    }

    /* New API: non-opaque RGBA creates RGB + /SMask. */
    report = qw_report_create();
    st = qw_pdf_edit_replace_draw_rgba8_alpha(edit, draw.instance_id, &block,
                                              NULL, report);
    CHECK(st == QW_STATUS_OK, "alpha replacement succeeds");
    CHECK(!qw_report_failed(report), "alpha replacement report clean");
    qw_report_destroy(report);
    CHECK(write_pdf(edit, &out, &out_size), "write alpha PDF");
    CHECK(contains_bytes(out, out_size, "/SMask"), "written PDF has /SMask");
    CHECK(contains_bytes(out, out_size, "/DeviceGray"), "written PDF has DeviceGray SMask");
    CHECK(contains_bytes(out, out_size, "/DeviceRGB"), "written PDF has DeviceRGB image");
    free(out); out = NULL;

    /* Reopen written PDF: the draw remains enumerable with same dims. */
    {
        QwPdfEdit *reopened;
        uint8_t *written = NULL;
        size_t written_size = 0u;
        CHECK(write_pdf(edit, &written, &written_size), "write for reopen");
        reopened = open_edit(written, written_size);
        CHECK(reopened != NULL, "reopen written alpha PDF");
        if (reopened != NULL) {
            QwPdfEditDraw after;
            QwReport *rr;
            CHECK(qw_pdf_edit_find_draw(reopened, draw.instance_id, &after) == QW_STATUS_OK &&
                      after.width == draw.width && after.height == draw.height,
                  "reopened draw keeps dimensions");
            rr = qw_report_create();
            CHECK(qw_pdf_edit_replace_draw_rgba8_alpha(reopened, draw.instance_id,
                                                       &block, NULL, rr) == QW_STATUS_OK,
                  "alpha API edits an existing SMask target");
            qw_report_destroy(rr);
            {
                uint8_t *rewritten = NULL;
                size_t rewritten_size = 0u;
                CHECK(write_pdf(reopened, &rewritten, &rewritten_size),
                      "write SMask-target rewrite");
                CHECK(contains_bytes(rewritten, rewritten_size, "/SMask"),
                      "SMask-target rewrite keeps SMask");
                free(rewritten);
            }
            {
                uint8_t *opaque = (uint8_t *)malloc(pixels * 4u);
                QwPdfEditRgba8 opaque_block;
                QwPdfEditDraw after_opaque;
                CHECK(opaque != NULL, "allocate opaque rewrite");
                if (opaque != NULL) {
                    for (i = 0u; i < pixels; i++) {
                        opaque[i * 4u + 0u] = rgba[i * 4u + 0u];
                        opaque[i * 4u + 1u] = rgba[i * 4u + 1u];
                        opaque[i * 4u + 2u] = rgba[i * 4u + 2u];
                        opaque[i * 4u + 3u] = 255u;
                    }
                    memset(&opaque_block, 0, sizeof(opaque_block));
                    opaque_block.width = draw.width;
                    opaque_block.height = draw.height;
                    opaque_block.pixels = opaque;
                    opaque_block.size = pixels * 4u;
                    rr = qw_report_create();
                    CHECK(qw_pdf_edit_replace_draw_rgba8_alpha(
                              reopened, draw.instance_id, &opaque_block, NULL,
                              rr) == QW_STATUS_OK,
                          "opaque input removes SMask from an SMask target");
                    qw_report_destroy(rr);
                    CHECK(qw_pdf_edit_find_draw(reopened, draw.instance_id,
                                                &after_opaque) ==
                              QW_STATUS_OK &&
                              after_opaque.editable &&
                              after_opaque.components == 3,
                          "opaque-on-SMask target becomes editable without SMask");
                    rr = qw_report_create();
                    CHECK(qw_pdf_edit_undo(reopened, rr) == QW_STATUS_OK,
                          "undo opaque-on-SMask replacement");
                    qw_report_destroy(rr);
                    CHECK(qw_pdf_edit_find_draw(reopened, draw.instance_id,
                                                &after_opaque) ==
                              QW_STATUS_OK &&
                              !after_opaque.editable,
                          "undo restores the SMask target");
                    free(opaque);
                }
            }
            qw_pdf_edit_close(reopened);
        }
        free(written);
    }

    /* Undo/redo preserve SMask presence. */
    report = qw_report_create();
    CHECK(qw_pdf_edit_undo(edit, report) == QW_STATUS_OK, "undo alpha replace");
    qw_report_destroy(report);
    CHECK(write_pdf(edit, &out, &out_size), "write after undo");
    CHECK(!contains_bytes(out, out_size, "/SMask"), "undo removes SMask");
    free(out); out = NULL;
    report = qw_report_create();
    CHECK(qw_pdf_edit_redo(edit, report) == QW_STATUS_OK, "redo alpha replace");
    qw_report_destroy(report);
    CHECK(write_pdf(edit, &out, &out_size), "write after redo");
    CHECK(contains_bytes(out, out_size, "/SMask"), "redo restores SMask");
    free(out); out = NULL;

    /* Project save/open replay (journal event 10) preserves SMask and undo. */
    {
        QwBuffer project;
        QwPdfEdit *replay = NULL;
        qw_buffer_init(&project);
        report = qw_report_create();
        CHECK(qw_pdf_edit_save_project(edit, &project, report) == QW_STATUS_OK,
              "save project with alpha event");
        CHECK(qw_pdf_edit_open_project(project.data, project.size, NULL, report,
                                       &replay) == QW_STATUS_OK,
              "open project with alpha event");
        qw_report_destroy(report);
        CHECK(replay != NULL, "replay editor created");
        if (replay != NULL) {
            CHECK(write_pdf(replay, &out, &out_size), "write replay PDF");
            CHECK(contains_bytes(out, out_size, "/SMask"), "replay restores SMask");
            free(out); out = NULL;
            report = qw_report_create();
            CHECK(qw_pdf_edit_undo(replay, report) == QW_STATUS_OK, "undo replay");
            qw_report_destroy(report);
            CHECK(write_pdf(replay, &out, &out_size), "write replay after undo");
            CHECK(!contains_bytes(out, out_size, "/SMask"), "replay undo removes SMask");
            free(out); out = NULL;
            qw_pdf_edit_close(replay);
        }
        qw_buffer_free(&project);
    }
    qw_pdf_edit_close(edit);
    edit = NULL;

    /* Opaque input through the alpha API behaves like the old API (no SMask). */
    edit = open_edit(input, input_size);
    CHECK(edit != NULL && qw_pdf_edit_draw_at(edit, 0u, &draw) == QW_STATUS_OK,
          "open opaque editor");
    for (i = 0u; i < pixels; i++) {
        rgba[i * 4u + 3u] = 255u;
    }
    block.width = draw.width;
    block.height = draw.height;
    report = qw_report_create();
    CHECK(qw_pdf_edit_replace_draw_rgba8_alpha(edit, draw.instance_id, &block,
                                               NULL, report) == QW_STATUS_OK,
          "opaque alpha API path succeeds");
    qw_report_destroy(report);
    CHECK(write_pdf(edit, &out, &out_size), "write opaque alpha-path PDF");
    CHECK(!contains_bytes(out, out_size, "/SMask"), "opaque path creates no SMask");
    free(out); out = NULL;

    /* Error paths. */
    report = qw_report_create();
    block.width = draw.width + 1u;
    CHECK(qw_pdf_edit_replace_draw_rgba8_alpha(edit, draw.instance_id, &block,
                                               NULL, report) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "wrong dimensions rejected");
    qw_report_destroy(report);
    block.width = draw.width;
    report = qw_report_create();
    CHECK(qw_pdf_edit_replace_draw_rgba8_alpha(edit, 999999u, &block, NULL,
                                               report) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "unknown instance rejected");
    qw_report_destroy(report);
    CHECK(qw_pdf_edit_replace_draw_rgba8_alpha(NULL, 0u, &block, NULL, NULL) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "null edit rejected");
    qw_pdf_edit_close(edit);

    free(rgba);
    free(input);
    if (failures != 0) {
        fprintf(stderr, "pdf_edit_alpha_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("pdf_edit_alpha_test passed\n");
    return 0;
}
