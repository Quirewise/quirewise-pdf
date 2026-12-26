/* Exercise Flow -> measured glyphs -> embedded CID subset -> native reader. */
#include <stdio.h>
#include <string.h>
#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf.h"
#include "quirewise/pdf/pdf_layout_extract.h"

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "Failed line %d: %s\n", __LINE__, #x); ++failed; \
} } while (0)

static int contains(const QwBuffer *buf, const char *needle) {
    size_t n = strlen(needle), i;
    for (i = 0; i + n <= buf->size; ++i)
        if (memcmp(buf->data + i, needle, n) == 0) return 1;
    return 0;
}

static int read_back(const QwBuffer *out, uint32_t a, uint32_t b) {
    int failed = 0;
    QwError error;
    QwArena *arena = qw_arena_create(262144u);
    QwSource source;
    QwLimits limits;
    QwPdfDocument *pdf = NULL;
    QwPdfLayoutSnapshot *snapshot = NULL;
    QwPdfLayoutInfo info;
    const QwPdfLayoutCluster *cluster;
    const uint32_t *scalars;
    qw_error_clear(&error);
    qw_limits_init(&limits);
    if (!arena) return 1;
    CHECK(qw_source_memory(out->data, out->size, &source) == QW_STATUS_OK);
    CHECK(qw_pdf_open_ex(&source, &limits, 0, NULL, 0, arena, &pdf, NULL) ==
          QW_STATUS_OK);
    if (pdf) {
        CHECK(qw_pdf_page_count(pdf) == 1);
        CHECK(qw_pdf_layout_extract_page(pdf, qw_pdf_page(pdf, 0), arena,
                                         NULL, &snapshot, &error) == QW_STATUS_OK);
        qw_pdf_close(pdf);
    }
    qw_source_close(&source);
    qw_arena_destroy(arena);
    if (!snapshot) return 1;
    CHECK(qw_pdf_layout_snapshot_validate(snapshot, &error) == QW_STATUS_OK);
    CHECK(qw_pdf_layout_snapshot_info(snapshot, &info) == QW_STATUS_OK);
    CHECK(info.cluster_count == 1 && info.glyph_count == 2 && info.source_count == 2);
    cluster = qw_pdf_layout_cluster(snapshot, 0);
    CHECK(cluster && cluster->mapping_source == QW_PDF_LAYOUT_MAP_ACTUAL_TEXT);
    if (cluster) {
        CHECK(cluster->source_count == 2 && cluster->glyph_count == 2);
        CHECK(cluster->logical_index == 0 && cluster->unicode_count == 2);
        scalars = qw_pdf_layout_unicode(snapshot, cluster->unicode_offset,
                                        cluster->unicode_count);
        CHECK(scalars && cluster->unicode_count == 2 &&
              scalars[0] == a && scalars[1] == b);
    }
    qw_pdf_layout_snapshot_release(snapshot);
    return failed;
}

static int write_flow(const char *text, QwBuffer *out) {
    int failed = 0;
    QwError error;
    QwDocumentBuilder *builder;
    QwSection *section;
    QwBlock *block;
    QwRun *run;
    QwDocument *doc;
    QwWriteOptions options;
    QwSink sink;
    qw_error_clear(&error);
    qw_buffer_init(out);
    builder = qw_document_builder_create(&error);
    if (!builder) return 1;
    section = qw_builder_add_flow_section(builder);
    block = qw_flow_section_add_block(section, QW_BLOCK_PARAGRAPH);
    run = qw_block_add_run(block);
    run->text = qw_arena_strdup(qw_document_builder_arena(builder), text);
    doc = qw_document_builder_finish(builder, &error);
    if (!doc) return 1;
    qw_write_options_init(&options);
    CHECK(qw_sink_memory(out, &sink) == QW_STATUS_OK);
    CHECK(qw_write(doc, "pdf", &options, &sink, NULL) == QW_STATUS_OK);
    qw_sink_close(&sink);
    qw_document_free(doc);
    return failed;
}

int main(void) {
    QwError error;
    QwBuffer out;
    int failed = 0;
    qw_error_clear(&error);
    CHECK(quirewise_pdf_register(&error) == QW_STATUS_OK);
    CHECK(write_flow("\xE0\xA4\x95\xE0\xA4\xBF", &out) == 0);
    CHECK(contains(&out, "/F10 "));
    CHECK(contains(&out, "/ActualText <FEFF0915093F>"));
    CHECK(contains(&out, "<0002> <093F>\n<0003> <0915>"));
    CHECK(contains(&out, "Td <00020003> Tj ET"));
    CHECK(read_back(&out, 0x0915u, 0x093Fu) == 0);
    qw_buffer_free(&out);
    /* RTL glyphs missing from the embedded face still retain their source. */
    CHECK(write_flow("\xD7\x90\xD7\x91", &out) == 0);
    CHECK(contains(&out, "/ActualText <FEFF05D005D1>"));
    CHECK(read_back(&out, 0x05D0u, 0x05D1u) == 0);
    qw_buffer_free(&out);
#ifdef QUIREWISE_PDF_USE_UAX14_LINE_BREAK
    CHECK(write_flow("co\xC2\xAD" "operate", &out) == 0);
    CHECK(contains(&out, "(co) Tj") && contains(&out, "(operate) Tj"));
    CHECK(!contains(&out, "(-) Tj"));
    qw_buffer_free(&out);
    CHECK(write_flow("WWWWWWWWWWWWWWWWWWWWWWWWW\xC2\xAD"
                     "WWWWWWWWWWWWWWWWWWWWWWWWW", &out) == 0);
    CHECK(contains(&out, "(-) Tj"));
    qw_buffer_free(&out);
#endif
    return failed ? 1 : 0;
}
