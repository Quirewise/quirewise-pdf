/* A leading joiner must select the same contextual Arabic glyph as it
 * does when the word follows a Latin prefix. */
static void check_leading_joiner(void) {
    QwError error;
    QwDocumentBuilder *builder;
    QwDocument *doc;
    QwSection *section;
    QwBlock *block;
    QwBuffer output;
    int status;
    qw_error_clear(&error);
    builder = qw_document_builder_create(&error);
    CHECK(builder != NULL);
    if (!builder) return;
    section = qw_builder_add_flow_section(builder);
    block = section ? qw_flow_section_add_block(section, QW_BLOCK_PARAGRAPH) : NULL;
    CHECK(block && add_run(builder, block, "\xE2\x80\x8D\xD8\xA8"));
    doc = qw_document_builder_finish(builder, &error);
    CHECK(doc != NULL);
    if (!doc) return;
    output = write_pdf(doc, &status);
    CHECK(status == QW_STATUS_OK);
    CHECK(buffer_contains(&output, "/ActualText <FEFF200D0628>"));
    CHECK(buffer_contains(&output, "BT /F11 "));
    CHECK(!buffer_contains(&output, "BT /F10 "));
    qw_buffer_free(&output);
    qw_document_free(doc);
}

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
    char boundary[64 * 3 + 1];
    const char *samples[] = {
        boundary,
        "\xD8\xB3\xD9\x84\xD8\xA7\xD9\x85",
        "\xE0\xA4\x95\xE0\xA5\x8D\xE0\xA4\xB7\xE0\xA4\xBF",
        "e\xCC\x81" "a\xCC\x80",
        "\xE4\xB8\xAD\xE2\x80\x8D\xE6\x96\x87",
        "\xD8\xA8\xE2\x80\x8D\xD8\xA8",
        "\xD9\x84\xD8\xA7\xD9\x8E",
        "abc\xD8\xB3\xD9\x84\xD8\xA7\xD9\x85\xE0\xA4\x95",
        "\xE4\xB8\xAD\xD8\xA8",
        "foo \xD8\xB3\xD9\x84\xD8\xA7\xD9\x85 "
        "\xD9\x83\xD8\xAA\xD8\xA7\xD8\xA8 bar",
        "Hello \xD8\xB3\xD9\x84\xD8\xA7\xD9\x85 "
        "\xE0\xA4\x95\xE0\xA5\x8D\xE0\xA4\xB7\xE0\xA4\xBF "
        "\xE4\xB8\xAD\xE5\x9B\xBD"
    };
    /* A 64-scalar cluster can shorten by one glyph. The CMap limit
     * applies to an individual CID, not the whole cluster. */
    memcpy(boundary, "\xE0\xA4\x95", 3);
    for (i = 1; i < 64; ++i) memcpy(boundary + 3 * i, "\xE0\xA4\xBC", 3);
    boundary[192] = 0;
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
#ifdef QW_TEST_FORWARD_SHAPING
    CHECK(buffer_contains(&output, "> <093C093C>"));
#endif
    CHECK(buffer_contains(&output, "/F11 "));
    CHECK(buffer_contains(&output, "/BaseFont /NotoSansArabic-Regular"));
    CHECK(buffer_contains(&output, "/F10 "));
    CHECK(buffer_contains(&output, "/ActualText <FEFF0633064406270645>"));
    CHECK(buffer_contains(&output, "/ActualText <FEFF0915094D0937093F>"));
#ifndef QUIREWISE_PDF_USE_UNICODE_NORMALIZATION
    CHECK(buffer_contains(&output, "/ActualText <FEFF0065030100610300>"));
#endif
    CHECK(buffer_contains(&output, "/ActualText <FEFF4E2D200D6587>"));
    CHECK(buffer_contains(&output, "/ActualText <FEFF00610062006306330644062706450915>"));
    CHECK(buffer_contains(&output, "/ActualText <FEFF4E2D0628>"));
    CHECK(buffer_contains(&output, "/ActualText <FEFF0628200D0628>"));
    CHECK(buffer_contains(&output, "/ActualText <FEFF06440627064E>"));
    CHECK(buffer_contains(&output, "> <200D>"));
    CHECK(!buffer_contains(&output, "> <FE91>"));
    CHECK(!buffer_contains(&output, "> <FE8F>"));
    again = read_pdf(&output, &status);
    CHECK(status == QW_STATUS_OK && again);
    if (again) {
        const QwFlowView *flow = qw_document_flow(again);
        int found = 0, arabic_words = 0;
        size_t section_index;
        for (section_index = 0; flow && section_index < flow->section_count; ++section_index) {
            const QwSection *part = flow->sections + section_index;
            size_t b;
            for (b = 0; b < part->block_count; ++b) {
                const QwBlock *block = part->blocks + b;
                size_t r;
                QwBuffer line;
                qw_buffer_init(&line);
                for (r = 0; r < block->run_count; ++r)
                    if (block->runs[r].text)
                        CHECK(qw_buffer_append_cstr(&line, block->runs[r].text) == QW_STATUS_OK);
                if (buffer_contains(&line, samples[sizeof(samples) / sizeof(samples[0]) - 1]))
                    found = 1;
                if (buffer_contains(&line, samples[sizeof(samples) / sizeof(samples[0]) - 2]))
                    arabic_words = 1;
                qw_buffer_free(&line);
            }
        }
        CHECK(found);
        CHECK(arabic_words);
    }
    qw_document_free(again);
    qw_buffer_free(&output);
    qw_document_free(doc);
}
