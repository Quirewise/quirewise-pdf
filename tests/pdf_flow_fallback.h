/* Combined and isolated runs must reference real embedded programs.
 * Verify the encoded logical strings independently of glyph reordering. */
static void check_flow_fallback(void) {
    QwError error;
    QwDocumentBuilder *builder;
    QwSection *section;
    QwDocument *doc, *again;
    QwBuffer output;
    int status;
    size_t i;
    const char *samples[] = {
        "\xD8\xB3\xD9\x84\xD8\xA7\xD9\x85",
        "\xE0\xA4\x95\xE0\xA5\x8D\xE0\xA4\xB7\xE0\xA4\xBF",
        "e\xCC\x81" "a\xCC\x80"
    };
    qw_error_clear(&error);
    builder = qw_document_builder_create(&error);
    CHECK(builder != NULL);
    if (!builder) return;
    section = qw_builder_add_flow_section(builder);
    CHECK(section != NULL);
    for (i = 0; section && i < sizeof(samples) / sizeof(samples[0]); ++i) {
        QwBlock *block = qw_flow_section_add_block(section, QW_BLOCK_PARAGRAPH);
        CHECK(block && add_run(builder, block, samples[i]));
    }
    doc = qw_document_builder_finish(builder, &error);
    CHECK(doc != NULL);
    if (!doc) return;
    output = write_pdf(doc, &status);
    CHECK(status == QW_STATUS_OK);
    CHECK(buffer_contains(&output, "/F11 "));
    CHECK(buffer_contains(&output, "/BaseFont /NotoSansArabic-Regular"));
    CHECK(buffer_contains(&output, "/F10 "));
    CHECK(buffer_contains(&output, "/ActualText <FEFF0633064406270645>"));
    CHECK(buffer_contains(&output, "/ActualText <FEFF0915094D0937093F>"));
#ifndef QUIREWISE_PDF_USE_UNICODE_NORMALIZATION
    CHECK(buffer_contains(&output, "/ActualText <FEFF0065030100610300>"));
#endif
    again = read_pdf(&output, &status);
    CHECK(status == QW_STATUS_OK && again);
    qw_document_free(again);
    qw_buffer_free(&output);
    qw_document_free(doc);
}
