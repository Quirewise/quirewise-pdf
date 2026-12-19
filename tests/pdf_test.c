/* PDF provider tests over synthesized fixtures. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf.h"
#include "pdf_fixtures.h"

static const char *const test_writer_targets[] = {"txt"};

static int test_writer_run(const QwProvider *provider, const QwDocument *document,
                           const QwWriteOptions *options, QwSink *sink,
                           QwReport *report) {
    const QwFlowView *flow = qw_document_flow(document);
    size_t section_index;
    size_t block_index;
    int first = 1;
    (void)provider;
    (void)options;
    (void)report;
    if (flow == NULL) {
        return QW_STATUS_ERR_UNSUPPORTED;
    }
    for (section_index = 0; section_index < flow->section_count; section_index++) {
        const QwSection *section = &flow->sections[section_index];
        for (block_index = 0; block_index < section->block_count; block_index++) {
            const QwBlock *block = &section->blocks[block_index];
            size_t run_index;
            if (block->kind == QW_BLOCK_PAGE_BREAK) {
                if (sink->write(sink->ctx, "\f", 1) != QW_STATUS_OK) {
                    return QW_STATUS_ERR_IO;
                }
                continue;
            }
            if (!first) {
                if (sink->write(sink->ctx, "\n", 1) != QW_STATUS_OK) {
                    return QW_STATUS_ERR_IO;
                }
            }
            first = 0;
            for (run_index = 0; run_index < block->run_count; run_index++) {
                const QwRun *run = &block->runs[run_index];
                if (run->text != NULL &&
                    sink->write(sink->ctx, run->text, strlen(run->text)) !=
                        QW_STATUS_OK) {
                    return QW_STATUS_ERR_IO;
                }
            }
        }
    }
    return QW_STATUS_OK;
}

static const QwProvider test_writer = {
    "pdfcheck",
    "1",
    NULL,
    0,
    NULL,
    0,
    {0, 0, 0, 0, NULL},
    {test_writer_targets, 1, QW_VIEW_MASK(QW_VIEW_FLOW),
     QW_VIEW_MASK(QW_VIEW_FLOW), QW_FEATURE_TEXT | QW_FEATURE_LAYOUT,
     QW_TIER_T2, QW_QUALITY_B, test_writer_run},
    {0, 0, 0, 0, 0, 0},
    {"corpus/quirewise-pdf/pdf@1.0", NULL, 0, "reports/quirewise-pdf/pdf.json"},
    NULL,
    0};

static int g_failures;

#define CHECK(condition)                                                        \
    do {                                                                        \
        if (!(condition)) {                                                     \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
            g_failures++;                                                       \
        }                                                                       \
    } while (0)

static QwDocument *read_pdf(const unsigned char *data, size_t size,
                            int repair_level, QwReport *report,
                            int *status_out) {
    QwReadOptions options;
    QwSource source;
    QwDocument *document = NULL;
    int status;

    qw_read_options_init(&options);
    options.format_hint = "pdf";
    options.repair_level = repair_level;
    qw_source_memory(data, size, &source);
    status = qw_read(&source, &options, &document, report);
    qw_source_close(&source);
    if (status_out != NULL) {
        *status_out = status;
    }
    return document;
}

static size_t document_text(const QwDocument *document, char *out,
                            size_t capacity) {
    const QwFixedView *fixed = qw_document_fixed(document);
    size_t used = 0;
    size_t page_index;
    if (fixed == NULL) {
        return 0;
    }
    for (page_index = 0; page_index < fixed->page_count; page_index++) {
        const QwFixedPage *page = &fixed->pages[page_index];
        size_t block_index;
        for (block_index = 0; block_index < page->block_count; block_index++) {
            const QwFixedBlock *block = &page->blocks[block_index];
            size_t run_index;
            for (run_index = 0; run_index < block->text_run_count; run_index++) {
                const char *text = block->text_runs[run_index].text;
                size_t length;
                if (text == NULL) {
                    continue;
                }
                length = strlen(text);
                if (used + length + 1u >= capacity) {
                    length = capacity - used - 1u;
                }
                memcpy(out + used, text, length);
                used += length;
                out[used] = '\0';
            }
            if (block->kind == QW_FIXED_IMAGE) {
                const char *marker = "[image]";
                size_t length = strlen(marker);
                if (used + length + 1u < capacity) {
                    memcpy(out + used, marker, length);
                    used += length;
                    out[used] = '\0';
                }
            }
        }
    }
    return used;
}

static void check_registry(void) {
    QwError error;
    QwBuffer json;
    qw_error_clear(&error);
    qw_registry_clear();
    CHECK(qw_registry_register(&test_writer, &error) == QW_STATUS_OK);
    CHECK(quirewise_pdf_register(&error) == QW_STATUS_OK);
    CHECK(quirewise_pdf_register(&error) == QW_STATUS_OK);
    CHECK(qw_registry_find_reader_for_format("pdf") == quirewise_pdf_provider());
    qw_buffer_init(&json);
    CHECK(qw_registry_describe_json(&json, &error) == QW_STATUS_OK);
    CHECK(strstr((const char *)json.data, "\"pdf\"") != NULL);
    CHECK(strstr((const char *)json.data, "\"fixed\"") != NULL);
    qw_buffer_free(&json);
}

static void check_minimal(void) {
    QwReport *report = qw_report_create();
    QwDocument *document;
    int status = 0;
    char text[512];

    document = read_pdf(qw_pdf_fixture_minimal, qw_pdf_fixture_minimal_size,
                        QW_REPAIR_NONE, report, &status);
    CHECK(status == QW_STATUS_OK);
    CHECK(document != NULL);
    if (document != NULL) {
        const QwFixedView *fixed = qw_document_fixed(document);
        const QwFlowView *flow = qw_document_flow(document);
        memset(text, 0, sizeof(text));
        document_text(document, text, sizeof(text));
        CHECK(strcmp(qw_document_source(document)->format, "pdf") == 0);
        CHECK(fixed != NULL && fixed->page_count == 1);
        CHECK(fixed != NULL && fixed->pages[0].width == 612);
        CHECK(fixed != NULL && fixed->pages[0].height == 792);
        CHECK(strstr(text, "Hello PDF") != NULL);
        CHECK(flow == NULL);
        CHECK(qw_document_provenance(document)->has_confidence == 1);
        qw_document_free(document);
    }
    qw_report_destroy(report);
}

static void check_compressed(void) {
    QwReport *report = qw_report_create();
    QwDocument *document;
    int status = 0;
    char text[1024];

    document = read_pdf(qw_pdf_fixture_compressed, qw_pdf_fixture_compressed_size,
                        QW_REPAIR_NONE, report, &status);
    CHECK(status == QW_STATUS_OK);
    CHECK(document != NULL);
    if (document != NULL) {
        const QwFixedView *fixed = qw_document_fixed(document);
        const QwMetadata *metadata = qw_document_metadata(document);
        memset(text, 0, sizeof(text));
        document_text(document, text, sizeof(text));
        CHECK(fixed != NULL && fixed->page_count == 2);
        CHECK(strstr(text, "Page one") != NULL);
        CHECK(strstr(text, "Page two") != NULL);
        CHECK(strstr(text, "caf\xC3\xA9") != NULL);
        CHECK(metadata->title != NULL &&
              strcmp(metadata->title, "Compressed sample") == 0);
        CHECK(metadata->author != NULL &&
              strcmp(metadata->author, "Quirewise") == 0);
        qw_document_free(document);
    }
    qw_report_destroy(report);
}

static void check_convert_to_text(void) {
    QwConvertOptions options;
    QwBuffer output;
    QwSink sink;
    QwSource source;
    QwReport *report = qw_report_create();
    int status;

    qw_convert_options_init(&options);
    options.format_hint = "pdf";
    qw_buffer_init(&output);
    CHECK(qw_sink_memory(&output, &sink) == QW_STATUS_OK);
    CHECK(qw_source_memory(qw_pdf_fixture_minimal, qw_pdf_fixture_minimal_size,
                           &source) == QW_STATUS_OK);
    status = qw_convert(&source, "txt", &options, &sink, report);
    qw_source_close(&source);
    CHECK(qw_sink_close(&sink) == QW_STATUS_OK);
    CHECK(status == QW_STATUS_OK);
    CHECK(output.size > 0 && output.data != NULL);
    if (output.data != NULL) {
        CHECK(strstr((const char *)output.data, "Hello PDF") != NULL);
    }
    CHECK(qw_report_loss_severity(report, QW_FEATURE_LAYOUT) ==
          QW_LOSS_STRUCTURAL);
    qw_buffer_free(&output);
    qw_report_destroy(report);
}

static void check_page_break_and_columns(void) {
    QwConvertOptions options;
    QwBuffer output;
    QwSink sink;
    QwSource source;
    int status;

    qw_convert_options_init(&options);
    options.format_hint = "pdf";
    qw_buffer_init(&output);
    CHECK(qw_sink_memory(&output, &sink) == QW_STATUS_OK);
    CHECK(qw_source_memory(qw_pdf_fixture_compressed,
                           qw_pdf_fixture_compressed_size, &source) ==
          QW_STATUS_OK);
    status = qw_convert(&source, "txt", &options, &sink, NULL);
    qw_source_close(&source);
    CHECK(qw_sink_close(&sink) == QW_STATUS_OK);
    CHECK(status == QW_STATUS_OK);
    if (output.data != NULL) {
        CHECK(strstr((const char *)output.data, "Page one") != NULL);
        CHECK(strstr((const char *)output.data, "Page two") != NULL);
        CHECK(memchr(output.data, '\f', output.size) != NULL);
    }
    qw_buffer_free(&output);

    qw_buffer_init(&output);
    CHECK(qw_sink_memory(&output, &sink) == QW_STATUS_OK);
    CHECK(qw_source_memory(qw_pdf_fixture_two_columns,
                           qw_pdf_fixture_two_columns_size, &source) ==
          QW_STATUS_OK);
    status = qw_convert(&source, "txt", &options, &sink, NULL);
    qw_source_close(&source);
    CHECK(qw_sink_close(&sink) == QW_STATUS_OK);
    CHECK(status == QW_STATUS_OK);
    if (output.data != NULL) {
        char *left = strstr((const char *)output.data, "Left one");
        char *right = strstr((const char *)output.data, "Right one");
        CHECK(left != NULL);
        CHECK(right != NULL);
        CHECK(left != NULL && right != NULL && left < right);
    }
    qw_buffer_free(&output);
}

static void check_tounicode(void) {
    QwReport *report = qw_report_create();
    QwDocument *document;
    int status = 0;
    char text[256];

    document = read_pdf(qw_pdf_fixture_tounicode,
                        qw_pdf_fixture_tounicode_size, QW_REPAIR_NONE, report,
                        &status);
    CHECK(status == QW_STATUS_OK);
    CHECK(document != NULL);
    if (document != NULL) {
        memset(text, 0, sizeof(text));
        document_text(document, text, sizeof(text));
        CHECK(strcmp(text, "Hi!") == 0);
        qw_document_free(document);
    }
    qw_report_destroy(report);
}

/* Uncompressed catalog, compressed page tree, implicit /Index [0 6]. */
static void check_implicit_index(void) {
    static const unsigned char data[] =
        "%PDF-1.6\n"
        "1 0 obj\n"
        "<</Type/Catalog/Pages 2 0 R>>\n"
        "endobj\n"
        "4 0 obj\n"
        "<</Type/ObjStm/N 2/First 9/Length 94>>\n"
        "stream\n"
        "2 0 3 36 <</Type/Pages/Count 1/Kids[3 0 R]>> <</Type/Page/Parent 2 0 R/MediaBox[0 0 123 456]>>\n"
        "endstream\n"
        "endobj\n"
        "5 0 obj\n"
        "<</Type/XRef/Size 6/Root 1 0 R/W[1 2 1]/Length 24>>\n"
        "stream\n"
        "\x00\x00\x00\xff\x01\x00\x09\x00\x02\x00\x04\x00\x02\x00\x04\x01\x01\x00\x36\x00\x01\x00\xdc\x00"
        "\nendstream\nendobj\nstartxref\n220\n%%EOF\n";
    QwReport *report = qw_report_create();
    int status = 0;
    QwDocument *doc = read_pdf(data, sizeof(data) - 1, QW_REPAIR_NONE, report, &status);
    CHECK(status == QW_STATUS_OK && doc != NULL);
    if (doc != NULL) {
        const QwFixedView *fixed = qw_document_fixed(doc);
        CHECK(fixed != NULL && fixed->page_count == 1 && fixed->pages[0].width == 123);
        qw_document_free(doc);
    }
    qw_report_destroy(report);
}

static void check_xref_stream(void) {
    QwReport *report = qw_report_create();
    QwDocument *document;
    int status = 0;
    char text[256];

    document = read_pdf(qw_pdf_fixture_xrefstream,
                        qw_pdf_fixture_xrefstream_size, QW_REPAIR_NONE, report,
                        &status);
    CHECK(status == QW_STATUS_OK);
    CHECK(document != NULL);
    if (document != NULL) {
        memset(text, 0, sizeof(text));
        document_text(document, text, sizeof(text));
        CHECK(strstr(text, "Xref stream") != NULL);
        qw_document_free(document);
    }
    qw_report_destroy(report);
}

static void check_repair(void) {
    QwReport *report = qw_report_create();
    QwDocument *document;
    int status = 0;

    document = read_pdf(qw_pdf_fixture_damaged_xref,
                        qw_pdf_fixture_damaged_xref_size, QW_REPAIR_NONE,
                        report, &status);
    CHECK(status != QW_STATUS_OK);
    CHECK(document == NULL);
    CHECK(qw_report_failed(report));
    qw_document_free(document);

    qw_report_reset(report);
    document = read_pdf(qw_pdf_fixture_damaged_xref,
                        qw_pdf_fixture_damaged_xref_size, QW_REPAIR_R1, report,
                        &status);
    CHECK(status == QW_STATUS_OK);
    CHECK(document != NULL);
    if (document != NULL) {
        const QwFixedView *fixed = qw_document_fixed(document);
        CHECK(fixed != NULL && fixed->page_count == 1);
        qw_document_free(document);
    }
    CHECK(qw_report_repair_action_count(report) >= 1);
    if (qw_report_repair_action_count(report) >= 1) {
        CHECK(strcmp(qw_report_repair_action(report, 0)->code,
                     "pdf/rebuild_xref") == 0);
    }
    qw_report_destroy(report);
}

static void check_encrypted(void) {
    QwReport *report = qw_report_create();
    QwDocument *document;
    int status = 0;

    document = read_pdf(qw_pdf_fixture_encrypted, qw_pdf_fixture_encrypted_size,
                        QW_REPAIR_NONE, report, &status);
    CHECK(status == QW_STATUS_ERR_FORMAT);
    CHECK(document == NULL);
    CHECK(qw_report_failed(report));
    CHECK(qw_report_error(report) != NULL &&
          strcmp(qw_report_error(report)->code, "pdf/encrypt_dict") == 0);
    qw_report_destroy(report);
}

static void check_determinism(void) {
    QwReport *report = qw_report_create();
    QwDocument *first;
    QwDocument *second;
    QwBuffer first_json;
    QwBuffer second_json;
    int status = 0;

    first = read_pdf(qw_pdf_fixture_compressed, qw_pdf_fixture_compressed_size,
                     QW_REPAIR_NONE, report, &status);
    CHECK(status == QW_STATUS_OK);
    second = read_pdf(qw_pdf_fixture_compressed, qw_pdf_fixture_compressed_size,
                      QW_REPAIR_NONE, report, &status);
    CHECK(status == QW_STATUS_OK);
    CHECK(first != NULL && second != NULL);
    if (first != NULL && second != NULL) {
        qw_buffer_init(&first_json);
        qw_buffer_init(&second_json);
        CHECK(qw_document_serialize(first, QW_IR_FORMAT_JSON, &first_json) ==
              QW_STATUS_OK);
        CHECK(qw_document_serialize(second, QW_IR_FORMAT_JSON, &second_json) ==
              QW_STATUS_OK);
        CHECK(first_json.size == second_json.size);
        CHECK(first_json.size > 0 &&
              memcmp(first_json.data, second_json.data, first_json.size) == 0);
        qw_buffer_free(&first_json);
        qw_buffer_free(&second_json);
    }
    qw_document_free(first);
    qw_document_free(second);
    qw_report_destroy(report);
}

static void check_garbage(void) {
    unsigned char garbage[256];
    size_t i;
    QwReport *report = qw_report_create();
    QwDocument *document;
    int status = 0;

    for (i = 0; i < sizeof(garbage); i++) {
        garbage[i] = (unsigned char)((i * 37u + 11u) & 0xFFu);
    }
    memcpy(garbage, "%PDF-1.4\n", 9);
    document = read_pdf(garbage, sizeof(garbage), QW_REPAIR_R1, report,
                        &status);
    CHECK(status != QW_STATUS_OK);
    CHECK(document == NULL);
    qw_report_destroy(report);
}

int main(void) {
    check_registry();
    check_minimal();
    check_compressed();
    check_convert_to_text();
    check_page_break_and_columns();
    check_tounicode();
    check_implicit_index();
    check_xref_stream();
    check_repair();
    check_encrypted();
    check_determinism();
    check_garbage();
    if (g_failures != 0) {
        fprintf(stderr, "%d pdf check(s) failed\n", g_failures);
        return 1;
    }
    printf("quirewise_pdf: all checks passed\n");
    return 0;
}
