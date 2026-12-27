#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf.h"

static int g_failures;

#define CHECK(condition)                                                        \
    do {                                                                        \
        if (!(condition)) {                                                     \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
            g_failures++;                                                       \
        }                                                                       \
    } while (0)
static QwRun *add_run(QwDocumentBuilder *builder, QwBlock *block,
                      const char *text) {
    QwRun *run = qw_block_add_run(block);
    if (run != NULL) {
        run->text = qw_arena_strdup(qw_document_builder_arena(builder), text);
    }
    return run;
}
static QwBuffer write_pdf(const QwDocument *document, int *status_out) {
    QwBuffer output;
    QwSink sink;
    QwWriteOptions options;
    int status;
    qw_buffer_init(&output);
    qw_write_options_init(&options);
    if (qw_sink_memory(&output, &sink) != QW_STATUS_OK) {
        status = QW_STATUS_ERR_IO;
    } else {
        status = qw_write(document, "pdf", &options, &sink, NULL);
        qw_sink_close(&sink);
    }
    if (status_out != NULL) {
        *status_out = status;
    }
    return output;
}

static QwDocument *read_pdf(const QwBuffer *input, int *status_out) {
    QwReadOptions options;
    QwSource source;
    QwDocument *document = NULL;
    int status;
    qw_read_options_init(&options);
    options.format_hint = "pdf";
    options.view_hints = QW_VIEW_MASK(QW_VIEW_FLOW) | QW_VIEW_MASK(QW_VIEW_FIXED);
    if (qw_source_memory(input->data, input->size, &source) != QW_STATUS_OK) {
        return NULL;
    }
    status = qw_read(&source, &options, &document, NULL);
    qw_source_close(&source);
    if (status_out != NULL) {
        *status_out = status;
    }
    return document;
}

static int buffer_contains(const QwBuffer *buffer, const char *needle) {
    size_t needle_size = strlen(needle);
    size_t index;
    if (buffer == NULL || needle_size == 0u || buffer->size < needle_size) {
        return 0;
    }
    for (index = 0; index + needle_size <= buffer->size; index++) {
        if (memcmp(buffer->data + index, needle, needle_size) == 0) {
            return 1;
        }
    }
    return 0;
}


#include "pdf_flow_fallback.h"

int main(void) {
    QwError error;
    qw_error_clear(&error);
    CHECK(quirewise_pdf_register(&error) == QW_STATUS_OK);
    check_flow_fallback();
    check_leading_joiner();
    return g_failures ? 1 : 0;
}
