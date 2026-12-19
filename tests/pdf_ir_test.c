/* QWIR PDF dialect tests: registration, C API + QWIR text creation, positioned
 * text/image output, strict validation and diagnostics. Built only when the
 * optional Quirewise::PdfIr target is enabled. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/core/core.h"
#include "quirewise/ir/ir.h"
#include "quirewise/ir/text.h"
#include "quirewise/pdf/pdf.h"
#include "quirewise/pdf/pdf_ir.h"

static int g_failures;

#define CHECK(condition)                                                        \
    do {                                                                        \
        if (!(condition)) {                                                     \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
            g_failures++;                                                       \
        }                                                                       \
    } while (0)

typedef struct QwHostHandles {
    QwirObjectId page;
    QwirObjectId item1;
    QwirObjectId item2;
    QwirObjectId resource;
    QwirObjectId first;
    QwirObjectId second;
    QwirBlockId block;
} QwHostHandles;

static QwStatus set_length(QwirTransaction *txn, QwirObjectId object,
                           const char *key, double value) {
    QwirValue v = qwir_value_length(value);
    return qwir_txn_set_property(txn, object, key, &v);
}

static QwStatus set_pixels(QwirTransaction *txn, QwirObjectId object,
                           const char *key, double value) {
    QwirValue v = qwir_value_pixels(value);
    return qwir_txn_set_property(txn, object, key, &v);
}

static QwStatus set_int(QwirTransaction *txn, QwirObjectId object,
                        const char *key, int64_t value) {
    QwirValue v = qwir_value_int(value);
    return qwir_txn_set_property(txn, object, key, &v);
}

static QwStatus set_string(QwirTransaction *txn, QwirObjectId object,
                           const char *key, const char *text) {
    QwirValue v = qwir_value_string(text, strlen(text));
    return qwir_txn_set_property(txn, object, key, &v);
}

static QwStatus set_ref(QwirTransaction *txn, QwirObjectId object,
                        const char *key, QwirTypeId type, QwirObjectId target) {
    QwirValue v = qwir_value_object_ref(type, target);
    return qwir_txn_set_property(txn, object, key, &v);
}

static void fill_red_rgba(uint8_t *rgba, size_t pixels) {
    size_t i;
    for (i = 0; i < pixels; i++) {
        rgba[i * 4u + 0u] = 255u;
        rgba[i * 4u + 1u] = 0u;
        rgba[i * 4u + 2u] = 0u;
        rgba[i * 4u + 3u] = 255u;
    }
}

static QwStatus add_page_object(QwirTransaction *txn,
                                const QwirPdfDialectIds *ids,
                                const char *symbol, QwirObjectId *out) {
    QwStatus status = qwir_txn_add_object(txn, ids->page, "page", symbol, out);
    if (status != QWIR_OK) return status;
    if ((status = set_length(txn, *out, "width", 595.0)) != QWIR_OK) return status;
    if ((status = set_length(txn, *out, "height", 842.0)) != QWIR_OK) return status;
    if ((status = set_string(txn, *out, "title", "Quirewise 中文标题")) != QWIR_OK)
        return status;
    if ((status = set_length(txn, *out, "title_x", 72.0)) != QWIR_OK) return status;
    if ((status = set_length(txn, *out, "title_y", 770.0)) != QWIR_OK) return status;
    return set_length(txn, *out, "title_size", 20.0);
}

/*
 * Canonical host page from CONTRACT.md section 3, built with the C API.
 * Object order matches the QWIR text fixture so the two outputs can be
 * compared byte for byte.
 */
static QwirSnapshot *build_host_snapshot(QwirContext *context,
                                       const QwirPdfDialectIds *ids,
                                       QwHostHandles *handles) {
    QwirSnapshot *root = NULL;
    QwirSnapshot *snapshot = NULL;
    QwirTransaction *txn = NULL;
    uint8_t rgba[16u * 16u * 4u];
    QwirValue value;

    memset(handles, 0, sizeof(*handles));
    fill_red_rgba(rgba, 16u * 16u);
    if (qwir_snapshot_create(context, &root) != QWIR_OK) return NULL;
    if (qwir_txn_begin(context, root, &txn) != QWIR_OK) {
        qwir_snapshot_release(root);
        return NULL;
    }
    if (qwir_txn_add_object(txn, ids->page, "page", "page", &handles->page) !=
            QWIR_OK ||
        qwir_txn_add_object(txn, ids->list_item, "page", "item1",
                            &handles->item1) != QWIR_OK ||
        qwir_txn_add_object(txn, ids->list_item, "page", "item2",
                            &handles->item2) != QWIR_OK ||
        qwir_txn_add_object(txn, ids->image_resource, "page", "source",
                            &handles->resource) != QWIR_OK ||
        qwir_txn_add_object(txn, ids->image_placement, "page", "first",
                            &handles->first) != QWIR_OK ||
        qwir_txn_add_object(txn, ids->image_placement, "page", "second",
                            &handles->second) != QWIR_OK) {
        qwir_txn_release(txn);
        qwir_snapshot_release(root);
        return NULL;
    }
    if (qwir_txn_block_create(txn, QWIR_TYPE_BYTES, &handles->block) !=
            QWIR_OK ||
        qwir_txn_block_append(txn, handles->block, rgba, sizeof(rgba)) !=
            QWIR_OK) {
        qwir_txn_release(txn);
        qwir_snapshot_release(root);
        return NULL;
    }
    /* Page. */
    if (set_length(txn, handles->page, "width", 595.0) != QWIR_OK ||
        set_length(txn, handles->page, "height", 842.0) != QWIR_OK ||
        set_string(txn, handles->page, "title", "Quirewise 中文标题") !=
            QWIR_OK ||
        set_length(txn, handles->page, "title_x", 72.0) != QWIR_OK ||
        set_length(txn, handles->page, "title_y", 770.0) != QWIR_OK ||
        set_length(txn, handles->page, "title_size", 20.0) != QWIR_OK) {
        qwir_txn_release(txn);
        qwir_snapshot_release(root);
        return NULL;
    }
    /* Two list items, same bullet marker, ordered 0 and 1. */
    if (set_ref(txn, handles->item1, "page", ids->page, handles->page) !=
            QWIR_OK ||
        set_string(txn, handles->item1, "marker", "\xE2\x80\xA2") != QWIR_OK ||
        set_string(txn, handles->item1, "text", "第一项") != QWIR_OK ||
        set_length(txn, handles->item1, "marker_x", 72.0) != QWIR_OK ||
        set_length(txn, handles->item1, "baseline_y", 720.0) != QWIR_OK ||
        set_length(txn, handles->item1, "text_x", 88.0) != QWIR_OK ||
        set_length(txn, handles->item1, "font_size", 11.0) != QWIR_OK ||
        set_int(txn, handles->item1, "order", 0) != QWIR_OK ||
        set_ref(txn, handles->item2, "page", ids->page, handles->page) !=
            QWIR_OK ||
        set_string(txn, handles->item2, "marker", "\xE2\x80\xA2") != QWIR_OK ||
        set_string(txn, handles->item2, "text", "第二项") != QWIR_OK ||
        set_length(txn, handles->item2, "marker_x", 72.0) != QWIR_OK ||
        set_length(txn, handles->item2, "baseline_y", 704.0) != QWIR_OK ||
        set_length(txn, handles->item2, "text_x", 88.0) != QWIR_OK ||
        set_length(txn, handles->item2, "font_size", 11.0) != QWIR_OK ||
        set_int(txn, handles->item2, "order", 1) != QWIR_OK) {
        qwir_txn_release(txn);
        qwir_snapshot_release(root);
        return NULL;
    }
    /* 16x16 opaque red resource, referenced twice by placements. */
    if (set_pixels(txn, handles->resource, "width", 16.0) != QWIR_OK ||
        set_pixels(txn, handles->resource, "height", 16.0) != QWIR_OK) {
        qwir_txn_release(txn);
        qwir_snapshot_release(root);
        return NULL;
    }
    value = qwir_value_block_ref(QWIR_TYPE_BYTES, handles->block, 0,
                                 sizeof(rgba));
    if (qwir_txn_set_property(txn, handles->resource, "rgba", &value) !=
            QWIR_OK ||
        set_ref(txn, handles->first, "page", ids->page, handles->page) !=
            QWIR_OK ||
        set_ref(txn, handles->first, "image", ids->image_resource,
                handles->resource) != QWIR_OK ||
        set_length(txn, handles->first, "x", 72.0) != QWIR_OK ||
        set_length(txn, handles->first, "y", 120.0) != QWIR_OK ||
        set_int(txn, handles->first, "order", 0) != QWIR_OK ||
        set_ref(txn, handles->second, "page", ids->page, handles->page) !=
            QWIR_OK ||
        set_ref(txn, handles->second, "image", ids->image_resource,
                handles->resource) != QWIR_OK ||
        set_length(txn, handles->second, "x", 88.0) != QWIR_OK ||
        set_length(txn, handles->second, "y", 120.0) != QWIR_OK ||
        set_int(txn, handles->second, "order", 1) != QWIR_OK) {
        qwir_txn_release(txn);
        qwir_snapshot_release(root);
        return NULL;
    }
    if (qwir_txn_commit(txn, &snapshot) != QWIR_OK) {
        qwir_snapshot_release(root);
        return NULL;
    }
    qwir_snapshot_release(root);
    return snapshot;
}

static char *build_qwir_text(void) {
    QwBuffer text;
    char *result;
    size_t i;
    qw_buffer_init(&text);
    qw_buffer_append_cstr(&text, "qwir 0.1;\n\nblock $rgba : bytes = hex \"");
    for (i = 0; i < 256u; i++) {
        qw_buffer_append_cstr(&text, "ff0000ff");
    }
    qw_buffer_append_cstr(
        &text,
        "\";\n\n"
        "module page {\n"
        "  export @page, @item1, @item2, @source, @first, @second;\n"
        "  @page : org.quirewise.pdf:Page@1 {\n"
        "    width = 595pt;\n"
        "    height = 842pt;\n"
        "    title = \"Quirewise 中文标题\";\n"
        "    title_x = 72pt;\n"
        "    title_y = 770pt;\n"
        "    title_size = 20pt;\n"
        "  }\n"
        "  @item1 : org.quirewise.pdf:ListItem@1 {\n"
        "    page = @page;\n"
        "    marker = \"\xE2\x80\xA2\";\n"
        "    text = \"第一项\";\n"
        "    marker_x = 72pt;\n"
        "    baseline_y = 720pt;\n"
        "    text_x = 88pt;\n"
        "    font_size = 11pt;\n"
        "    order = 0;\n"
        "  }\n"
        "  @item2 : org.quirewise.pdf:ListItem@1 {\n"
        "    page = @page;\n"
        "    marker = \"\xE2\x80\xA2\";\n"
        "    text = \"第二项\";\n"
        "    marker_x = 72pt;\n"
        "    baseline_y = 704pt;\n"
        "    text_x = 88pt;\n"
        "    font_size = 11pt;\n"
        "    order = 1;\n"
        "  }\n"
        "  @source : org.quirewise.pdf:ImageResource@1 {\n"
        "    width = 16px;\n"
        "    height = 16px;\n"
        "    rgba = $rgba[0, 1024];\n"
        "  }\n"
        "  @first : org.quirewise.pdf:ImagePlacement@1 {\n"
        "    page = @page;\n"
        "    image = @source;\n"
        "    x = 72pt;\n"
        "    y = 120pt;\n"
        "    order = 0;\n"
        "  }\n"
        "  @second : org.quirewise.pdf:ImagePlacement@1 {\n"
        "    page = @page;\n"
        "    image = @source;\n"
        "    x = 88pt;\n"
        "    y = 120pt;\n"
        "    order = 1;\n"
        "  }\n"
        "}\n");
    if (qw_buffer_append_byte(&text, 0) != QW_STATUS_OK) {
        qw_buffer_free(&text);
        return NULL;
    }
    result = (char *)malloc(text.size);
    if (result != NULL) {
        memcpy(result, text.data, text.size);
    }
    qw_buffer_free(&text);
    return result;
}

static QwStatus write_snapshot(QwirContext *context,
                               const QwirSnapshot *snapshot, QwBuffer *out,
                               QwReport *report) {
    QwSink sink;
    QwStatus status;
    qw_buffer_init(out);
    if (qw_sink_memory(out, &sink) != QW_STATUS_OK) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    status = qwir_pdf_write_snapshot(context, snapshot, &sink, report);
    qw_sink_close(&sink);
    return status;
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

static int buffer_contains_bytes(const QwBuffer *buffer, const void *needle,
                                 size_t needle_size) {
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

static int buffer_count(const QwBuffer *buffer, const char *needle) {
    size_t needle_size = strlen(needle);
    size_t index;
    int count = 0;
    if (buffer == NULL || needle_size == 0u || buffer->size < needle_size) {
        return 0;
    }
    for (index = 0; index + needle_size <= buffer->size; index++) {
        if (memcmp(buffer->data + index, needle, needle_size) == 0) {
            count++;
            index += needle_size - 1u;
        }
    }
    return count;
}

static QwDocument *read_pdf_document(const QwBuffer *pdf) {
    QwReadOptions options;
    QwSource source;
    QwDocument *document = NULL;
    qw_read_options_init(&options);
    options.format_hint = "pdf";
    options.view_hints =
        QW_VIEW_MASK(QW_VIEW_FIXED) | QW_VIEW_MASK(QW_VIEW_FLOW);
    /* Fixed view may synthesize bitmap glyph runs for readers; those are not
     * source images and would hide the two positioned image blocks. */
    options.skip_glyph_images = 1;
    if (qw_source_memory(pdf->data, pdf->size, &source) != QW_STATUS_OK) {
        return NULL;
    }
    if (qw_read(&source, &options, &document, NULL) != QW_STATUS_OK) {
        qw_source_close(&source);
        return NULL;
    }
    qw_source_close(&source);
    return document;
}

static void collect_fixed_text(const QwFixedView *fixed, char *out,
                               size_t capacity) {
    size_t used = 0;
    size_t p;
    size_t b;
    size_t r;
    if (capacity == 0) {
        return;
    }
    out[0] = '\0';
    for (p = 0; p < fixed->page_count; p++) {
        for (b = 0; b < fixed->pages[p].block_count; b++) {
            const QwFixedBlock *block = &fixed->pages[p].blocks[b];
            for (r = 0; r < block->text_run_count; r++) {
                const char *text = block->text_runs[r].text;
                size_t length = text != NULL ? strlen(text) : 0u;
                if (used + length + 2u >= capacity) {
                    return;
                }
                if (length > 0u) {
                    memcpy(out + used, text, length);
                    used += length;
                }
                out[used++] = ' ';
                out[used] = '\0';
            }
        }
    }
}

static QwStatus mutate_begin(QwirContext *context, const QwirSnapshot *base,
                             QwirTransaction **out_txn) {
    QwirTransaction *txn = NULL;
    QwStatus status = qwir_txn_begin(context, base, &txn);
    if (status != QWIR_OK) {
        return status;
    }
    *out_txn = txn;
    return QWIR_OK;
}

static QwirSnapshot *mutate_commit(QwirTransaction *txn) {
    QwirSnapshot *snapshot = NULL;
    if (qwir_txn_commit(txn, &snapshot) != QWIR_OK) {
        return NULL;
    }
    return snapshot;
}

static void expect_rejection(QwirContext *context,
                             const QwirSnapshot *snapshot,
                             const char *expected_code) {
    QwBuffer out;
    QwSink sink;
    QwReport *report = qw_report_create();
    QwStatus status;
    const QwError *error;
    qw_buffer_init(&out);
    CHECK(report != NULL);
    CHECK(qw_sink_memory(&out, &sink) == QW_STATUS_OK);
    status = qwir_pdf_write_snapshot(context, snapshot, &sink, report);
    qw_sink_close(&sink);
    CHECK(status != QW_STATUS_OK);
    CHECK(out.size == 0u);
    error = qw_report_error(report);
    CHECK(error != NULL);
    if (error != NULL) {
        CHECK(error->status == status);
        CHECK(strcmp(error->code, expected_code) == 0);
        if (strcmp(error->code, expected_code) != 0) {
            fprintf(stderr, "  expected %s, got %s (%s)\n", expected_code,
                    error->code, error->message);
        }
    }
    qw_report_destroy(report);
    qw_buffer_free(&out);
}

/* --------------------------------------------------------------- positives --- */

static void check_host_page_output(QwirContext *context,
                                   const QwirPdfDialectIds *ids) {
    QwirSnapshot *snapshot;
    QwHostHandles handles;
    QwBuffer output;
    QwReport *report;
    QwStatus status;
    uint8_t red[16u * 16u * 3u];
    QwDocument *parsed;
    const QwFixedView *fixed;
    char text[8192];
    const char *title_pos;
    const char *first_pos;
    const char *second_pos;

    snapshot = build_host_snapshot(context, ids, &handles);
    CHECK(snapshot != NULL);
    if (snapshot == NULL) {
        return;
    }
    report = qw_report_create();
    status = write_snapshot(context, snapshot, &output, report);
    CHECK(status == QW_STATUS_OK);
    if (status != QW_STATUS_OK) {
        const QwError *error = qw_report_error(report);
        fprintf(stderr, "  write failed: %s\n",
                error != NULL ? error->message : "unknown");
    }
    CHECK(output.size > 1000u);
    CHECK(memcmp(output.data, "%PDF-1.7", 8) == 0);
    CHECK(!qw_report_failed(report));
    CHECK(buffer_contains(&output, "/MediaBox [0 0 595 842]"));
    CHECK(buffer_contains(&output, "/BaseFont /NotoSans"));
    CHECK(buffer_contains(&output, "/BaseFont /NotoSansSC"));
    CHECK(buffer_contains(&output, "/FontFile2"));
    CHECK(buffer_contains(&output, "/ToUnicode"));
    CHECK(buffer_contains(&output, "/Identity-H"));
    CHECK(buffer_contains(&output, "/Subtype /Image"));
    CHECK(buffer_contains(&output, "/DeviceRGB"));
    CHECK(buffer_contains(&output, "/Width 16 /Height 16"));
    CHECK(buffer_count(&output, "/Subtype /Image") == 1);
    /* Title at (72, 770) on baseline, 20pt; list markers at x=72 and text at
     * x=88 sharing baselines 720 and 704. */
    CHECK(buffer_contains(&output, "BT /F9 20.00 Tf 72.00 770.00 Td <"));
    CHECK(buffer_contains(&output, "BT /F8 11.00 Tf 72.00 720.00 Td (\x95) Tj ET"));
    CHECK(buffer_contains(&output, "BT /F9 11.00 Tf 88.00 720.00 Td <"));
    CHECK(buffer_contains(&output, "BT /F8 11.00 Tf 72.00 704.00 Td (\x95) Tj ET"));
    CHECK(buffer_contains(&output, "BT /F9 11.00 Tf 88.00 704.00 Td <"));
    /* Two placements of the shared resource use the same XObject. */
    CHECK(buffer_contains(&output,
                          "q 16.00 0 0 16.00 72.00 120.00 cm /Im1 Do Q"));
    CHECK(buffer_contains(&output,
                          "q 16.00 0 0 16.00 88.00 120.00 cm /Im1 Do Q"));
    /* Raw RGB samples: 16x16 opaque red, no alpha channel in the XObject. */
    memset(red, 0, sizeof(red));
    {
        size_t i;
        for (i = 0; i < 16u * 16u; i++) {
            red[i * 3u] = 255u;
        }
    }
    CHECK(buffer_contains(&output, "/Length 768"));
    CHECK(buffer_contains_bytes(&output, red, sizeof(red)));
    CHECK(!buffer_contains(&output, "/SMask"));
    /* Text is drawn as text, not rasterized: no page-sized image. */
    CHECK(!buffer_contains(&output, "/Width 595"));
    CHECK(!buffer_contains(&output, "/Width 842"));

    /* Independent readback through the normal PDF provider. */
    {
        QwBuffer again;
        QwReport *again_report = qw_report_create();
        status = write_snapshot(context, snapshot, &again, again_report);
        CHECK(status == QW_STATUS_OK);
        /* Deterministic output for the same snapshot. */
        CHECK(again.size > 0u && again.size == output.size);
        CHECK(again.size == 0u ||
              memcmp(again.data, output.data, again.size) == 0);
        qw_buffer_free(&again);
        qw_report_destroy(again_report);
    }

    parsed = read_pdf_document(&output);
    CHECK(parsed != NULL);
    if (parsed != NULL) {
        fixed = qw_document_fixed(parsed);
        CHECK(fixed != NULL && fixed->page_count == 1u);
        if (fixed != NULL && fixed->page_count == 1u) {
            size_t p;
            size_t b;
            size_t r;
            size_t images = 0;
            CHECK(fixed->pages[0].width == 595.0);
            CHECK(fixed->pages[0].height == 842.0);
            collect_fixed_text(fixed, text, sizeof(text));
            CHECK(strstr(text, "Quirewise 中文标题") != NULL);
            CHECK(strstr(text, "第一项") != NULL);
            CHECK(strstr(text, "第二项") != NULL);
            CHECK(strstr(text, "\xE2\x80\xA2") != NULL);
            title_pos = strstr(text, "中文标题");
            first_pos = strstr(text, "第一项");
            second_pos = strstr(text, "第二项");
            CHECK(title_pos != NULL && first_pos != NULL &&
                  second_pos != NULL);
            if (title_pos != NULL && first_pos != NULL &&
                second_pos != NULL) {
                CHECK(title_pos < first_pos);
                CHECK(first_pos < second_pos);
            }
            for (p = 0; p < fixed->page_count; p++) {
                for (b = 0; b < fixed->pages[p].block_count; b++) {
                    const QwFixedBlock *block = &fixed->pages[p].blocks[b];
                    if (block->kind == QW_FIXED_IMAGE) {
                        images++;
                        CHECK(block->image.pixel_width == 16u);
                        CHECK(block->image.pixel_height == 16u);
                    }
                    for (r = 0; r < block->text_run_count; r++) {
                        CHECK(block->text_runs[r].text != NULL);
                    }
                }
            }
            CHECK(images == 2u);
            {
                const QwFlowView *flow = qw_document_flow(parsed);
                CHECK(flow != NULL);
            }
        }
        qw_document_free(parsed);
    }
    qw_buffer_free(&output);
    qw_report_destroy(report);
    qwir_snapshot_release(snapshot);
}

static void check_text_and_c_api_agree(QwirContext *context,
                                       const QwirPdfDialectIds *ids) {
    QwirSnapshot *c_snapshot;
    QwirSnapshot *text_snapshot = NULL;
    QwHostHandles handles;
    char *text;
    QwBuffer c_output;
    QwBuffer text_output;
    QwReport *report = qw_report_create();
    QwStatus status;
    size_t text_size;

    c_snapshot = build_host_snapshot(context, ids, &handles);
    CHECK(c_snapshot != NULL);
    if (c_snapshot == NULL) {
        qw_report_destroy(report);
        return;
    }
    text = build_qwir_text();
    CHECK(text != NULL);
    if (text != NULL) {
        text_size = strlen(text);
        CHECK(qwir_text_decode(context, text, text_size, &text_snapshot) ==
              QWIR_OK);
        CHECK(text_snapshot != NULL);
        free(text);
    }
    if (text_snapshot == NULL) {
        qw_report_destroy(report);
        qwir_snapshot_release(c_snapshot);
        return;
    }
    status = write_snapshot(context, c_snapshot, &c_output, report);
    CHECK(status == QW_STATUS_OK);
    {
        QwReport *text_report = qw_report_create();
        status = write_snapshot(context, text_snapshot, &text_output,
                                text_report);
        CHECK(status == QW_STATUS_OK);
        qw_report_destroy(text_report);
    }
    CHECK(c_output.size > 0u);
    CHECK(c_output.size == text_output.size);
    CHECK(c_output.size == 0u ||
          memcmp(c_output.data, text_output.data, c_output.size) == 0);
    qw_buffer_free(&c_output);
    qw_buffer_free(&text_output);
    qwir_snapshot_release(text_snapshot);
    qwir_snapshot_release(c_snapshot);
    qw_report_destroy(report);
}

static void check_custom_page_size(QwirContext *context,
                                   const QwirPdfDialectIds *ids) {
    QwirSnapshot *base;
    QwirSnapshot *variant;
    QwirTransaction *txn = NULL;
    QwHostHandles handles;
    QwBuffer output;
    QwReport *report = qw_report_create();
    QwStatus status;

    base = build_host_snapshot(context, ids, &handles);
    CHECK(base != NULL);
    if (base == NULL) {
        qw_report_destroy(report);
        return;
    }
    CHECK(mutate_begin(context, base, &txn) == QWIR_OK);
    CHECK(set_length(txn, handles.page, "width", 300.0) == QWIR_OK);
    CHECK(set_length(txn, handles.page, "height", 200.0) == QWIR_OK);
    CHECK(set_string(txn, handles.page, "title", "Tiny") == QWIR_OK);
    CHECK(set_length(txn, handles.page, "title_x", 10.0) == QWIR_OK);
    CHECK(set_length(txn, handles.page, "title_y", 150.0) == QWIR_OK);
    CHECK(set_length(txn, handles.page, "title_size", 12.0) == QWIR_OK);
    CHECK(set_string(txn, handles.item1, "text", "One") == QWIR_OK);
    CHECK(set_length(txn, handles.item1, "marker_x", 10.0) == QWIR_OK);
    CHECK(set_length(txn, handles.item1, "text_x", 26.0) == QWIR_OK);
    CHECK(set_length(txn, handles.item1, "baseline_y", 120.0) == QWIR_OK);
    CHECK(set_length(txn, handles.item1, "font_size", 10.0) == QWIR_OK);
    CHECK(set_string(txn, handles.item2, "text", "Two") == QWIR_OK);
    CHECK(set_length(txn, handles.item2, "marker_x", 10.0) == QWIR_OK);
    CHECK(set_length(txn, handles.item2, "text_x", 26.0) == QWIR_OK);
    CHECK(set_length(txn, handles.item2, "baseline_y", 100.0) == QWIR_OK);
    CHECK(set_length(txn, handles.item2, "font_size", 10.0) == QWIR_OK);
    CHECK(set_length(txn, handles.first, "x", 5.0) == QWIR_OK);
    CHECK(set_length(txn, handles.first, "y", 5.0) == QWIR_OK);
    CHECK(set_length(txn, handles.second, "x", 22.0) == QWIR_OK);
    CHECK(set_length(txn, handles.second, "y", 5.0) == QWIR_OK);
    variant = mutate_commit(txn);
    CHECK(variant != NULL);
    if (variant != NULL) {
        status = write_snapshot(context, variant, &output, report);
        CHECK(status == QW_STATUS_OK);
        CHECK(buffer_contains(&output, "/MediaBox [0 0 300 200]"));
        CHECK(buffer_contains(&output, "BT /F8 12.00 Tf 10.00 150.00 Td (Tiny) Tj ET"));
        CHECK(buffer_contains(&output, "BT /F8 10.00 Tf 10.00 120.00 Td (\x95) Tj ET"));
        CHECK(buffer_contains(&output, "BT /F8 10.00 Tf 26.00 120.00 Td (One) Tj ET"));
        CHECK(buffer_contains(&output, "BT /F8 10.00 Tf 10.00 100.00 Td (\x95) Tj ET"));
        CHECK(buffer_contains(&output, "BT /F8 10.00 Tf 26.00 100.00 Td (Two) Tj ET"));
        CHECK(buffer_contains(&output,
                              "q 16.00 0 0 16.00 5.00 5.00 cm /Im1 Do Q"));
        CHECK(buffer_contains(&output,
                              "q 16.00 0 0 16.00 22.00 5.00 cm /Im1 Do Q"));
        /* No CJK text: the CJK font is not used as a page resource. */
        CHECK(!buffer_contains(&output, "/F9 "));
        qw_buffer_free(&output);
        qwir_snapshot_release(variant);
    }
    qwir_snapshot_release(base);
    qw_report_destroy(report);
}

/* --------------------------------------------------------------- negatives --- */

static void check_rejections(QwirContext *context,
                             const QwirPdfDialectIds *ids) {
    QwirSnapshot *base;
    QwirSnapshot *variant;
    QwirTransaction *txn = NULL;
    QwHostHandles handles;
    QwStatus status;

    base = build_host_snapshot(context, ids, &handles);
    CHECK(base != NULL);
    if (base == NULL) {
        return;
    }

    /* Transparent pixel: build a second block with alpha 254 at pixel 0. */
    {
        uint8_t rgba[16u * 16u * 4u];
        QwirBlockId block = 0;
        QwirValue value;
        fill_red_rgba(rgba, 16u * 16u);
        rgba[3] = 254u;
        CHECK(mutate_begin(context, base, &txn) == QWIR_OK);
        CHECK(qwir_txn_block_create(txn, QWIR_TYPE_BYTES, &block) == QWIR_OK);
        CHECK(qwir_txn_block_append(txn, block, rgba, sizeof(rgba)) ==
              QWIR_OK);
        value = qwir_value_block_ref(QWIR_TYPE_BYTES, block, 0, sizeof(rgba));
        CHECK(qwir_txn_set_property(txn, handles.resource, "rgba", &value) ==
              QWIR_OK);
        variant = mutate_commit(txn);
        CHECK(variant != NULL);
        if (variant != NULL) {
            expect_rejection(context, variant, "pdf/ir_image_alpha");
            qwir_snapshot_release(variant);
        }
    }
    /* Wrong rgba byte length (1023 instead of 1024). */
    {
        QwirValue value;
        CHECK(mutate_begin(context, base, &txn) == QWIR_OK);
        value = qwir_value_block_ref(QWIR_TYPE_BYTES, handles.block, 0, 1023);
        CHECK(qwir_txn_set_property(txn, handles.resource, "rgba", &value) ==
              QWIR_OK);
        variant = mutate_commit(txn);
        CHECK(variant != NULL);
        if (variant != NULL) {
            expect_rejection(context, variant, "pdf/ir_image_size");
            qwir_snapshot_release(variant);
        }
    }
    /* Non-integer placement coordinate. */
    {
        CHECK(mutate_begin(context, base, &txn) == QWIR_OK);
        CHECK(set_length(txn, handles.first, "x", 72.5) == QWIR_OK);
        variant = mutate_commit(txn);
        CHECK(variant != NULL);
        if (variant != NULL) {
            expect_rejection(context, variant, "pdf/ir_image_alignment");
            qwir_snapshot_release(variant);
        }
    }
    /* Non-integer pixel dimensions in the resource itself. */
    {
        CHECK(mutate_begin(context, base, &txn) == QWIR_OK);
        CHECK(set_pixels(txn, handles.resource, "width", 16.5) == QWIR_OK);
        variant = mutate_commit(txn);
        CHECK(variant != NULL);
        if (variant != NULL) {
            expect_rejection(context, variant, "pdf/ir_image_alignment");
            qwir_snapshot_release(variant);
        }
    }
    /* Zero pixel dimension. */
    {
        CHECK(mutate_begin(context, base, &txn) == QWIR_OK);
        CHECK(set_pixels(txn, handles.resource, "height", 0.0) == QWIR_OK);
        variant = mutate_commit(txn);
        CHECK(variant != NULL);
        if (variant != NULL) {
            expect_rejection(context, variant, "pdf/ir_image_size");
            qwir_snapshot_release(variant);
        }
    }
    /* Image leaves the page (x=590 + 16 > 595). */
    {
        CHECK(mutate_begin(context, base, &txn) == QWIR_OK);
        CHECK(set_length(txn, handles.second, "x", 590.0) == QWIR_OK);
        variant = mutate_commit(txn);
        CHECK(variant != NULL);
        if (variant != NULL) {
            expect_rejection(context, variant, "pdf/ir_image_out_of_page");
            qwir_snapshot_release(variant);
        }
    }
    /* Duplicate image placement order. */
    {
        CHECK(mutate_begin(context, base, &txn) == QWIR_OK);
        CHECK(set_int(txn, handles.second, "order", 0) == QWIR_OK);
        variant = mutate_commit(txn);
        CHECK(variant != NULL);
        if (variant != NULL) {
            expect_rejection(context, variant, "pdf/ir_duplicate_order");
            qwir_snapshot_release(variant);
        }
    }
    /* Duplicate list order. */
    {
        CHECK(mutate_begin(context, base, &txn) == QWIR_OK);
        CHECK(set_int(txn, handles.item2, "order", 0) == QWIR_OK);
        variant = mutate_commit(txn);
        CHECK(variant != NULL);
        if (variant != NULL) {
            expect_rejection(context, variant, "pdf/ir_duplicate_order");
            qwir_snapshot_release(variant);
        }
    }
    /* Second page: rejected as multi-page output. */
    {
        QwirObjectId page2 = 0;
        CHECK(mutate_begin(context, base, &txn) == QWIR_OK);
        status = add_page_object(txn, ids, "page2", &page2);
        CHECK(status == QWIR_OK);
        variant = mutate_commit(txn);
        CHECK(variant != NULL);
        if (variant != NULL) {
            expect_rejection(context, variant, "pdf/ir_multiple_pages");
            qwir_snapshot_release(variant);
        }
    }
    /* Unknown object type (valid in IR, outside this dialect). */
    {
        QwirTypeDecl unknown;
        QwirTypeId unknown_type = 0;
        QwirObjectId stray = 0;
        memset(&unknown, 0, sizeof(unknown));
        unknown.struct_size = (uint32_t)sizeof(unknown);
        unknown.abi_version = (uint32_t)QWIR_ABI_VERSION;
        unknown.namespace_name = "org.example.other";
        unknown.name = "Stray";
        unknown.version = 1u;
        unknown.kind = QWIR_TYPE_KIND_OBJECT;
        CHECK(qwir_context_define_type(context, &unknown, &unknown_type) ==
              QWIR_OK);
        CHECK(mutate_begin(context, base, &txn) == QWIR_OK);
        CHECK(qwir_txn_add_object(txn, unknown_type, "other", "stray",
                                  &stray) == QWIR_OK);
        variant = mutate_commit(txn);
        CHECK(variant != NULL);
        if (variant != NULL) {
            expect_rejection(context, variant, "pdf/ir_unknown_object");
            qwir_snapshot_release(variant);
        }
    }
    /* Unrepresentable character in the title (emoji is absent from the
     * embedded faces). */
    {
        CHECK(mutate_begin(context, base, &txn) == QWIR_OK);
        CHECK(set_string(txn, handles.page, "title",
                         "Title \xF0\x9F\x98\x80") == QWIR_OK);
        variant = mutate_commit(txn);
        CHECK(variant != NULL);
        if (variant != NULL) {
            expect_rejection(context, variant, "pdf/ir_text_unrepresentable");
            qwir_snapshot_release(variant);
        }
    }
    /* Text leaving the page. */
    {
        CHECK(mutate_begin(context, base, &txn) == QWIR_OK);
        CHECK(set_length(txn, handles.page, "title_x", 560.0) == QWIR_OK);
        variant = mutate_commit(txn);
        CHECK(variant != NULL);
        if (variant != NULL) {
            expect_rejection(context, variant, "pdf/ir_text_out_of_page");
            qwir_snapshot_release(variant);
        }
    }
    /* Invalid page geometry. */
    {
        CHECK(mutate_begin(context, base, &txn) == QWIR_OK);
        CHECK(set_length(txn, handles.page, "width", 0.0) == QWIR_OK);
        variant = mutate_commit(txn);
        CHECK(variant != NULL);
        if (variant != NULL) {
            expect_rejection(context, variant, "pdf/ir_page_geometry");
            qwir_snapshot_release(variant);
        }
    }
    /* List anchor outside the page. */
    {
        CHECK(mutate_begin(context, base, &txn) == QWIR_OK);
        CHECK(set_length(txn, handles.item1, "text_x", 600.0) == QWIR_OK);
        variant = mutate_commit(txn);
        CHECK(variant != NULL);
        if (variant != NULL) {
            expect_rejection(context, variant, "pdf/ir_list_item_geometry");
            qwir_snapshot_release(variant);
        }
    }
    /* An empty snapshot has no Page. */
    {
        QwirSnapshot *empty = NULL;
        CHECK(qwir_snapshot_create(context, &empty) == QWIR_OK);
        if (empty != NULL) {
            expect_rejection(context, empty, "pdf/ir_page_missing");
            qwir_snapshot_release(empty);
        }
    }
    qwir_snapshot_release(base);
}

static void check_unregistered(void) {
    QwirContext *context = NULL;
    QwirSnapshot *snapshot = NULL;
    QwBuffer out;
    QwSink sink;
    QwReport *report = qw_report_create();
    QwStatus status;
    const QwError *error;
    CHECK(qwir_context_create(NULL, &context) == QWIR_OK);
    if (context == NULL) {
        qw_report_destroy(report);
        return;
    }
    CHECK(qwir_snapshot_create(context, &snapshot) == QWIR_OK);
    qw_buffer_init(&out);
    CHECK(qw_sink_memory(&out, &sink) == QW_STATUS_OK);
    status = qwir_pdf_write_snapshot(context, snapshot, &sink, report);
    qw_sink_close(&sink);
    CHECK(status == QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(out.size == 0u);
    error = qw_report_error(report);
    CHECK(error != NULL && strcmp(error->code, "pdf/ir_not_registered") == 0);
    qw_buffer_free(&out);
    qw_report_destroy(report);
    qwir_snapshot_release(snapshot);
    qwir_context_release(context);
}

static void check_registration(void) {
    QwirContext *context = NULL;
    QwirPdfDialectIds first;
    QwirPdfDialectIds second;
    QwirPdfDialectIds before;
    CHECK(qwir_context_create(NULL, &context) == QWIR_OK);
    if (context == NULL) {
        return;
    }
    memset(&first, 0xAB, sizeof(first));
    CHECK(qwir_pdf_register_dialect(context, &first) == QWIR_OK);
    CHECK(first.page != QWIR_TYPE_ID_NONE);
    CHECK(first.list_item != QWIR_TYPE_ID_NONE);
    CHECK(first.image_resource != QWIR_TYPE_ID_NONE);
    CHECK(first.image_placement != QWIR_TYPE_ID_NONE);
    CHECK(first.page != first.list_item);
    CHECK(first.list_item != first.image_resource);
    CHECK(first.image_resource != first.image_placement);
    /* Idempotent on the same live context. */
    CHECK(qwir_pdf_register_dialect(context, &second) == QWIR_OK);
    CHECK(memcmp(&first, &second, sizeof(first)) == 0);
    /* A second context gets a fresh set of ids. */
    {
        QwirContext *other = NULL;
        QwirPdfDialectIds other_ids;
        CHECK(qwir_context_create(NULL, &other) == QWIR_OK);
        if (other != NULL) {
            CHECK(qwir_pdf_register_dialect(other, &other_ids) == QWIR_OK);
            CHECK(other_ids.page != QWIR_TYPE_ID_NONE);
            qwir_context_release(other);
        }
    }
    /* Argument validation. */
    memset(&before, 0xCD, sizeof(before));
    CHECK(qwir_pdf_register_dialect(NULL, &before) == QWIR_E_INVALID_ARGUMENT);
    CHECK(qwir_pdf_register_dialect(context, NULL) == QWIR_E_INVALID_ARGUMENT);
    qwir_context_release(context);
}

/*
 * A released context's address may be reused by a fresh context. If the cache
 * still holds the old record, writing on the new context must not use those
 * stale ids: it must report pdf/ir_not_registered. The fresh context here
 * defines an unrelated type (whose first id collides with a cached Page id
 * when the address is reused) and never registers the PDF dialect.
 */
static void check_stale_registration(void) {
    QwirContext *first = NULL;
    QwirPdfDialectIds first_ids;
    size_t round;
    CHECK(qwir_context_create(NULL, &first) == QWIR_OK);
    if (first == NULL) {
        return;
    }
    CHECK(qwir_pdf_register_dialect(first, &first_ids) == QWIR_OK);
    CHECK(first_ids.page != QWIR_TYPE_ID_NONE);
    qwir_context_release(first);
    for (round = 0u; round < 8u; round++) {
        QwirContext *context = NULL;
        QwirTypeDecl decl;
        QwirPropertyDecl property;
        QwirTypeId other = 0;
        QwirSnapshot *root = NULL;
        QwirSnapshot *snapshot = NULL;
        QwirTransaction *txn = NULL;
        QwirObjectId object = 0;
        QwirValue value;
        QwBuffer out;
        QwSink sink;
        QwReport *report = qw_report_create();
        QwStatus status;
        const QwError *error;

        CHECK(qwir_context_create(NULL, &context) == QWIR_OK);
        if (context == NULL) {
            qw_report_destroy(report);
            break;
        }
        property.name = "value";
        property.type = QWIR_TYPE_INT;
        property.flags = QWIR_PROPERTY_REQUIRED;
        memset(&decl, 0, sizeof(decl));
        decl.struct_size = (uint32_t)sizeof(decl);
        decl.abi_version = (uint32_t)QWIR_ABI_VERSION;
        decl.namespace_name = "org.example.stale";
        decl.name = "Other";
        decl.version = 1u;
        decl.kind = QWIR_TYPE_KIND_OBJECT;
        decl.properties = &property;
        decl.property_count = 1u;
        CHECK(qwir_context_define_type(context, &decl, &other) == QWIR_OK);
        CHECK(qwir_snapshot_create(context, &root) == QWIR_OK);
        CHECK(qwir_txn_begin(context, root, &txn) == QWIR_OK);
        CHECK(qwir_txn_add_object(txn, other, "other", "stray", &object) ==
              QWIR_OK);
        value = qwir_value_int(1);
        CHECK(qwir_txn_set_property(txn, object, "value", &value) == QWIR_OK);
        CHECK(qwir_txn_commit(txn, &snapshot) == QWIR_OK);
        qwir_snapshot_release(root);
        qw_buffer_init(&out);
        CHECK(qw_sink_memory(&out, &sink) == QW_STATUS_OK);
        status = qwir_pdf_write_snapshot(context, snapshot, &sink, report);
        qw_sink_close(&sink);
        CHECK(status == QW_STATUS_ERR_INVALID_ARGUMENT);
        CHECK(out.size == 0u);
        error = qw_report_error(report);
        CHECK(error != NULL);
        if (error != NULL) {
            CHECK(strcmp(error->code, "pdf/ir_not_registered") == 0);
        }
        qw_buffer_free(&out);
        qw_report_destroy(report);
        qwir_snapshot_release(snapshot);
        qwir_context_release(context);
    }
}

/*
 * Sequential create/register/write/release cycles must neither accumulate
 * table entries nor run out of slots. 200 cycles exceed the 128-entry LRU
 * cache, so entries are recycled during the loop.
 */
static void check_context_cycles(void) {
    size_t cycle;
    for (cycle = 0u; cycle < 200u; cycle++) {
        QwirContext *context = NULL;
        QwirPdfDialectIds ids;
        QwHostHandles handles;
        QwirSnapshot *snapshot = NULL;
        QwBuffer out;
        QwReport *report = qw_report_create();
        QwStatus status;
        CHECK(qwir_context_create(NULL, &context) == QWIR_OK);
        if (context == NULL) {
            qw_report_destroy(report);
            break;
        }
        CHECK(qwir_pdf_register_dialect(context, &ids) == QWIR_OK);
        snapshot = build_host_snapshot(context, &ids, &handles);
        CHECK(snapshot != NULL);
        if (snapshot != NULL) {
            status = write_snapshot(context, snapshot, &out, report);
            CHECK(status == QW_STATUS_OK);
            CHECK(out.size > 10000u);
            CHECK(memcmp(out.data, "%PDF-1.7", 8) == 0);
            qw_buffer_free(&out);
            qwir_snapshot_release(snapshot);
        }
        qw_report_destroy(report);
        qwir_context_release(context);
    }
}

/*
 * Hold more live contexts than the 128-entry cache so distinct addresses force
 * LRU recycling of real entries; the most recent context must still register,
 * write and re-register idempotently.
 */
static void check_cache_recycling(void) {
    QwirContext *contexts[140];
    QwirPdfDialectIds ids[140];
    QwirPdfDialectIds again;
    QwHostHandles handles;
    QwirSnapshot *snapshot = NULL;
    QwBuffer out;
    QwReport *report = qw_report_create();
    QwStatus status;
    size_t index;

    memset(contexts, 0, sizeof(contexts));
    for (index = 0u; index < 140u; index++) {
        CHECK(qwir_context_create(NULL, &contexts[index]) == QWIR_OK);
        if (contexts[index] == NULL) {
            break;
        }
        CHECK(qwir_pdf_register_dialect(contexts[index], &ids[index]) ==
              QWIR_OK);
    }
    if (index == 140u) {
        snapshot =
            build_host_snapshot(contexts[139], &ids[139], &handles);
        CHECK(snapshot != NULL);
        if (snapshot != NULL) {
            status = write_snapshot(contexts[139], snapshot, &out, report);
            CHECK(status == QW_STATUS_OK);
            CHECK(out.size > 10000u);
            qw_buffer_free(&out);
            qwir_snapshot_release(snapshot);
        }
        CHECK(qwir_pdf_register_dialect(contexts[139], &again) == QWIR_OK);
        CHECK(memcmp(&again, &ids[139], sizeof(again)) == 0);
    }
    for (index = 0u; index < 140u; index++) {
        if (contexts[index] != NULL) {
            qwir_context_release(contexts[index]);
        }
    }
    qw_report_destroy(report);
}

int main(void) {
    QwirContext *context = NULL;
    QwirPdfDialectIds ids;
    QwError error;

    qw_error_clear(&error);
    CHECK(quirewise_pdf_register(&error) == QW_STATUS_OK);
    check_unregistered();
    check_registration();
    check_stale_registration();
    check_context_cycles();
    check_cache_recycling();
    CHECK(qwir_context_create(NULL, &context) == QWIR_OK);
    if (context != NULL) {
        CHECK(qwir_pdf_register_dialect(context, &ids) == QWIR_OK);
        check_host_page_output(context, &ids);
        check_text_and_c_api_agree(context, &ids);
        check_custom_page_size(context, &ids);
        check_rejections(context, &ids);
        qwir_context_release(context);
    }
    if (g_failures != 0) {
        fprintf(stderr, "%d pdf IR check(s) failed\n", g_failures);
        return 1;
    }
    printf("quirewise_pdf_ir: all checks passed\n");
    return 0;
}
