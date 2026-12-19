/*
 * T04 PDF fixture tests: real repository fixtures and self-made mapping
 * fixtures through the mapping engine, public font query helpers, and K1
 * snapshot construction through the T04 builder adapters.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/internal/pdf_internal.h"
#include "quirewise/pdf/pdf.h"
#include "pdf_font_mapping.h"

#ifndef QW_PDF_FIXTURE_DIR
#define QW_PDF_FIXTURE_DIR "tests/fixtures"
#endif
#ifndef QW_PDF_MAPPING_DIR
#define QW_PDF_MAPPING_DIR "tests/fixtures/mapping"
#endif

static int g_failures;
static int g_checks;

#define CHECK(condition)                                                        \
    do {                                                                        \
        g_checks++;                                                             \
        if (!(condition)) {                                                     \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
            g_failures++;                                                       \
        }                                                                       \
    } while (0)

#define NO_CID QW_PDF_LAYOUT_NO_CID
#define NO_GID QW_PDF_LAYOUT_NO_GID
#define UNMAPPED QW_PDF_LAYOUT_SOURCE_FLAG_UNMAPPED
#define TO_UNICODE QW_PDF_LAYOUT_MAP_TO_UNICODE
#define BASE QW_PDF_LAYOUT_MAP_ENCODING_BASE
#define DIFF QW_PDF_LAYOUT_MAP_ENCODING_DIFFERENCES
#define FONT_CMAP QW_PDF_LAYOUT_MAP_FONT_CMAP
#define NONE QW_PDF_LAYOUT_MAP_NONE
#define EXACT QW_PDF_LAYOUT_CONFIDENCE_EXACT
#define DERIVED QW_PDF_LAYOUT_CONFIDENCE_DERIVED
#define FALLBACK QW_PDF_LAYOUT_CONFIDENCE_FALLBACK
#define UNKNOWN QW_PDF_LAYOUT_CONFIDENCE_UNKNOWN

typedef struct ExpectedCode {
    uint32_t code;
    uint8_t length;
    const char *bytes;
    uint32_t cid;
    uint32_t gid;
    uint32_t unicode[4];
    uint32_t unicode_count;
    QwPdfLayoutMappingSource source;
    QwPdfLayoutConfidence confidence;
    uint32_t flags;
    const char *glyph;
    uint32_t offset;
    uint32_t span;
} ExpectedCode;

typedef struct Run {
    QwArena *arena;
    unsigned char *pdf;
    QwSource source;
    QwPdfDocument *document;
    QwReport *report;
    QwPdfFontMapping *mapping;
    QwPdfDecodedString decoded;
    QwError error;
    int status;
    QwPdfMappingFontInfo info;
} Run;

static unsigned char *read_file(const char *path, size_t *out_size) {
    FILE *file = fopen(path, "rb");
    long size;
    unsigned char *data;

    if (file == NULL) {
        fprintf(stderr, "cannot open fixture %s\n", path);
        return NULL;
    }
    if (fseek(file, 0, SEEK_END) != 0 || (size = ftell(file)) < 0 ||
        fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return NULL;
    }
    data = (unsigned char *)malloc((size_t)size + 1u);
    if (data == NULL) {
        fclose(file);
        return NULL;
    }
    if (fread(data, 1u, (size_t)size, file) != (size_t)size) {
        free(data);
        fclose(file);
        return NULL;
    }
    fclose(file);
    *out_size = (size_t)size;
    return data;
}

static void run_close(Run *run) {
    if (run->report != NULL) {
        qw_report_destroy(run->report);
    }
    if (run->document != NULL) {
        qw_pdf_close(run->document);
    }
    if (run->arena != NULL) {
        qw_arena_destroy(run->arena);
    }
    if (run->pdf != NULL) {
        qw_source_close(&run->source);
        free(run->pdf);
    }
}

/* Opens a fixture, creates the font mapping and decodes one token. */
static int run_token(Run *run, const char *path, const char *font_resource,
                     size_t page_index, size_t token_offset,
                     size_t token_length) {
    QwLimits limits;
    QwPdfMappingOptions options;
    QwError open_error;
    const QwPdfPage *page;
    QwPdfObj *fonts;
    QwPdfObj *font;
    size_t pdf_size = 0u;

    memset(run, 0, sizeof(*run));
    run->pdf = read_file(path, &pdf_size);
    if (run->pdf == NULL) {
        return 0;
    }
    if (qw_source_memory(run->pdf, pdf_size, &run->source) != QW_STATUS_OK) {
        free(run->pdf);
        run->pdf = NULL;
        return 0;
    }
    run->arena = qw_arena_create(65536u);
    if (run->arena == NULL) {
        run_close(run);
        return 0;
    }
    qw_limits_init(&limits);
    qw_error_clear(&open_error);
    if (qw_pdf_open(&run->source, &limits, 0, NULL, run->arena,
                    &run->document, NULL) != QW_STATUS_OK ||
        run->document == NULL) {
        run_close(run);
        return 0;
    }
    page = qw_pdf_page(run->document, page_index);
    if (page == NULL || token_offset + token_length > page->content.size) {
        run_close(run);
        return 0;
    }
    fonts = qw_pdf_dict_get(run->document, page->resources, "Font");
    font = fonts != NULL ? qw_pdf_dict_get(run->document, fonts, font_resource)
                         : NULL;
    if (font == NULL || font->kind != QW_PDF_DICT) {
        run_close(run);
        return 0;
    }
    run->report = qw_report_create();
    memset(&options, 0, sizeof(options));
    options.struct_size = sizeof(options);
    qw_error_clear(&run->error);
    run->status = qw_pdf_font_mapping_create(
        run->document, page->resources, font, run->arena, &options,
        run->report, &run->mapping, &run->error);
    if (run->status == QW_STATUS_OK) {
        run->status = qw_pdf_font_mapping_decode_token(
            run->mapping, page->content.data + token_offset, token_length,
            (uint64_t)token_offset, run->arena, &run->decoded, &run->error);
    }
    memset(&run->info, 0, sizeof(run->info));
    if (run->mapping != NULL) {
        qw_pdf_font_mapping_info(run->mapping, &run->info);
    }
    return 1;
}

static void check_warnings(const QwReport *report, const char *const *expected,
                           size_t count) {
    size_t actual = qw_report_warning_count(report);
    size_t index;

    CHECK(actual == count);
    for (index = 0u; index < count && index < actual; index++) {
        const QwWarning *warning = qw_report_warning(report, index);
        CHECK(warning != NULL && strcmp(warning->code, expected[index]) == 0);
    }
}

static void check_codes(const Run *run, const ExpectedCode *expected,
                        size_t count, const char *label) {
    size_t index;

    if (run->status != QW_STATUS_OK) {
        fprintf(stderr, "%s: status %d (%s)\n", label, run->status,
                run->error.code);
    }
    CHECK(run->status == QW_STATUS_OK);
    CHECK(run->decoded.count == count);
    if (run->status != QW_STATUS_OK || run->decoded.count != count) {
        return;
    }
    for (index = 0u; index < count; index++) {
        const QwPdfMappedCode *got = &run->decoded.codes[index];
        const ExpectedCode *want = &expected[index];
        char hex[16];
        size_t byte_index;
        uint32_t u;

        for (byte_index = 0u; byte_index < got->byte_length; byte_index++) {
            (void)snprintf(hex + byte_index * 2u, sizeof(hex) - byte_index * 2u,
                           "%02X", got->code_bytes[byte_index]);
        }
        hex[got->byte_length * 2u] = '\0';
        if (got->code != want->code || got->byte_length != want->length ||
            strcmp(hex, want->bytes) != 0 || got->cid != want->cid ||
            got->gid != want->gid ||
            got->unicode_count != want->unicode_count ||
            got->mapping_source != want->source ||
            got->confidence != want->confidence || got->flags != want->flags ||
            got->source_offset != want->offset ||
            got->source_span != want->span ||
            strcmp(got->glyph_name_present ? got->glyph_name : "",
                   want->glyph) != 0) {
            fprintf(stderr,
                    "%s[%zu]: got code=%X len=%u bytes=%s cid=%u gid=%u "
                    "uni=%u src=%d conf=%d flags=%u glyph=%s off=%llu span=%u\n",
                    label, index, got->code, got->byte_length, hex,
                    (unsigned)got->cid, (unsigned)got->gid,
                    (unsigned)got->unicode_count, (int)got->mapping_source,
                    (int)got->confidence, (unsigned)got->flags,
                    got->glyph_name_present ? got->glyph_name : "",
                    (unsigned long long)got->source_offset,
                    (unsigned)got->source_span);
        }
        CHECK(got->code == want->code);
        CHECK(got->byte_length == want->length);
        CHECK(strcmp(hex, want->bytes) == 0);
        CHECK(got->cid == want->cid);
        CHECK(got->gid == want->gid);
        CHECK(got->unicode_count == want->unicode_count);
        for (u = 0u; u < want->unicode_count && u < got->unicode_count; u++) {
            CHECK(got->unicode[u] == want->unicode[u]);
        }
        CHECK(got->mapping_source == want->source);
        CHECK(got->confidence == want->confidence);
        CHECK(got->flags == want->flags);
        CHECK(strcmp(got->glyph_name_present ? got->glyph_name : "",
                     want->glyph) == 0);
        CHECK(got->source_offset == want->offset);
        CHECK(got->source_span == want->span);
    }
}

static void check_error(const Run *run, int status, const char *code,
                        const char *label) {
    if (run->status != status || strcmp(run->error.code, code) != 0) {
        fprintf(stderr, "%s: got status %d code %s, expected %d %s\n", label,
                run->status, run->error.code, status, code);
    }
    CHECK(run->status == status);
    CHECK(strcmp(run->error.code, code) == 0);
    CHECK(run->decoded.count == 0u);
}

static const char *fixture_path(const char *name) {
    static char buffer[1024];
    (void)snprintf(buffer, sizeof(buffer), "%s/%s", QW_PDF_MAPPING_DIR, name);
    return buffer;
}

static const char *repo_path(const char *name) {
    static char buffer[1024];
    (void)snprintf(buffer, sizeof(buffer), "%s/%s", QW_PDF_FIXTURE_DIR, name);
    return buffer;
}

/* ------------------------------------------------------- layout fixtures -- */

static void check_layout_mapping(void) {
    static const ExpectedCode f1[] = {
        {0x41, 1, "41", 0x10, 1, {0x41}, 1, TO_UNICODE, EXACT, 0, "", 32, 2},
        {0x42, 1, "42", 0x11, 2, {0x42}, 1, TO_UNICODE, EXACT, 0, "", 35, 2},
        {0x43, 1, "43", 0x12, 3, {0x43}, 1, TO_UNICODE, EXACT, 0, "", 38, 2},
        {0x44, 1, "44", 0x13, 0x51, {0x58}, 1, TO_UNICODE, EXACT, 0, "", 41, 2},
        {0x45, 1, "45", 0x14, 0x52, {0x59}, 1, TO_UNICODE, EXACT, 0, "", 44, 2},
        {0x46, 1, "46", 0x15, 0x53, {0x5A}, 1, TO_UNICODE, EXACT, 0, "", 47, 2},
        {0x8001, 2, "8001", 0x20, 0x22, {0x1F600}, 1, TO_UNICODE, EXACT, 0, "", 50, 4},
        {0x8002, 2, "8002", 0x21, 0x23, {0x66, 0x69}, 2, TO_UNICODE, EXACT, 0, "", 55, 4},
        {0x8003, 2, "8003", 0x22, 0x24, {0x61}, 1, TO_UNICODE, EXACT, 0, "", 60, 4},
        {0x8004, 2, "8004", 0x23, 0x25, {0x62}, 1, TO_UNICODE, EXACT, 0, "", 65, 4},
        {0x8005, 2, "8005", 0, NO_GID, {0}, 0, NONE, UNKNOWN, UNMAPPED, "", 70, 4},
        {0x8006, 2, "8006", 0x99, NO_GID, {0}, 0, NONE, UNKNOWN, UNMAPPED, "", 75, 4},
        {0x900002, 3, "900002", 0x30, 0x33, {0x4E2D}, 1, TO_UNICODE, EXACT, 0, "", 80, 6},
        {0x91000003, 4, "91000003", 0x40, 0x44, {0x1F600, 0x41}, 2, TO_UNICODE, EXACT, 0, "", 87, 8},
    };
    static const ExpectedCode f2[] = {
        {0x0001, 2, "0001", 1, 1, {0x4E2D}, 1, TO_UNICODE, EXACT, 0, "", 130, 4},
        {0x0002, 2, "0002", 2, 2, {0x6587}, 1, TO_UNICODE, EXACT, 0, "", 134, 4},
    };
    static const ExpectedCode f3[] = {
        {0x41, 1, "41", NO_CID, NO_GID, {0xC1}, 1, DIFF, EXACT, 0, "Aacute", 171, 1},
        {0x42, 1, "42", NO_CID, NO_GID, {0xE9}, 1, DIFF, EXACT, 0, "eacute", 172, 4},
        {0x44, 1, "44", NO_CID, NO_GID, {0x58}, 1, TO_UNICODE, EXACT, 0, "g17", 176, 1},
        {0x80, 1, "80", NO_CID, NO_GID, {0x20AC}, 1, DIFF, EXACT, 0, "Euro", 177, 4},
        {0x81, 1, "81", NO_CID, NO_GID, {0}, 0, NONE, UNKNOWN, UNMAPPED, "", 181, 4},
        {0x67, 1, "67", NO_CID, NO_GID, {0x67}, 1, BASE, FALLBACK, 0, "g99", 185, 1},
    };
    static const ExpectedCode f4[] = {
        {0x41, 1, "41", NO_CID, 5, {0x41}, 1, FONT_CMAP, DERIVED, 0, "", 220, 1},
        {0x42, 1, "42", NO_CID, 6, {0x42}, 1, FONT_CMAP, DERIVED, 0, "", 221, 1},
        {0xE9, 1, "E9", NO_CID, 7, {0xE9}, 1, FONT_CMAP, DERIVED, 0, "", 222, 4},
        {0x43, 1, "43", NO_CID, NO_GID, {0}, 0, NONE, UNKNOWN, UNMAPPED, "", 226, 1},
    };
    static const char *const f1_warnings[] = {
        QW_PDF_MAPPING_WARN_UNMAPPED_CID,
        QW_PDF_MAPPING_WARN_CID_TO_GID_RANGE};
    Run run;

    if (run_token(&run, fixture_path("layout-mapping.pdf"), "F1", 0u, 31u,
                  65u)) {
        check_codes(&run, f1, sizeof(f1) / sizeof(f1[0]), "F1");
        check_warnings(run.report, f1_warnings,
                       sizeof(f1_warnings) / sizeof(f1_warnings[0]));
        CHECK(run.info.kind == QW_PDF_LAYOUT_FONT_TYPE0_CID);
        CHECK(run.info.writing_mode == QW_PDF_LAYOUT_WRITING_HORIZONTAL);
        CHECK(run.info.has_cid == 1);
        CHECK(strcmp(run.info.resource_name, "F1") == 0);
        run_close(&run);
    } else {
        CHECK(0);
    }
    if (run_token(&run, fixture_path("layout-mapping.pdf"), "F2", 0u, 129u,
                  10u)) {
        check_codes(&run, f2, sizeof(f2) / sizeof(f2[0]), "F2");
        CHECK(run.info.writing_mode == QW_PDF_LAYOUT_WRITING_VERTICAL);
        CHECK((run.info.flags & QW_PDF_LAYOUT_FONT_FLAG_VERTICAL) != 0u);
        check_warnings(run.report, NULL, 0u);
        run_close(&run);
    } else {
        CHECK(0);
    }
    if (run_token(&run, fixture_path("layout-mapping.pdf"), "F3", 0u, 170u,
                  17u)) {
        check_codes(&run, f3, sizeof(f3) / sizeof(f3[0]), "F3");
        CHECK(run.info.kind == QW_PDF_LAYOUT_FONT_TYPE1);
        CHECK(run.info.has_cid == 0);
        check_warnings(run.report, NULL, 0u);
        run_close(&run);
    } else {
        CHECK(0);
    }
    if (run_token(&run, fixture_path("layout-mapping.pdf"), "F4", 0u, 219u,
                  9u)) {
        check_codes(&run, f4, sizeof(f4) / sizeof(f4[0]), "F4");
        CHECK(run.info.kind == QW_PDF_LAYOUT_FONT_TRUETYPE);
        CHECK(run.info.embedding == QW_PDF_LAYOUT_FONT_EMBEDDING_EMBEDDED);
        CHECK(run.info.has_font_program == 1u);
        check_warnings(run.report, NULL, 0u);
        run_close(&run);
    } else {
        CHECK(0);
    }
}

static void check_other_fixtures(void) {
    static const ExpectedCode usecmap[] = {
        {0x0001, 2, "0001", 1, 1, {0x41}, 1, TO_UNICODE, EXACT, 0, "", 24, 4},
        {0x0005, 2, "0005", 0x20, 0x20, {0x58}, 1, TO_UNICODE, EXACT, 0, "", 28, 4},
        {0x0006, 2, "0006", 6, 6, {0x42}, 1, TO_UNICODE, EXACT, 0, "", 32, 4},
    };
    static const ExpectedCode depth_ok[] = {
        {0x0001, 2, "0001", 1, 1, {0}, 0, NONE, UNKNOWN, UNMAPPED, "", 24, 4},
    };
    static const ExpectedCode macroman[] = {
        {0x41, 1, "41", NO_CID, NO_GID, {0x41}, 1, BASE, DERIVED, 0, "A", 24, 1},
        {0x8E, 1, "8E", NO_CID, NO_GID, {0xE9}, 1, BASE, DERIVED, 0, "eacute", 25, 4},
        {0x8A, 1, "8A", NO_CID, NO_GID, {0xE4}, 1, BASE, DERIVED, 0, "adieresis", 29, 4},
        {0xA5, 1, "A5", NO_CID, NO_GID, {0x2022}, 1, BASE, DERIVED, 0, "bullet", 33, 4},
        {0xDB, 1, "DB", NO_CID, NO_GID, {0x20AC}, 1, BASE, DERIVED, 0, "Euro", 37, 4},
    };
    static const ExpectedCode symbol[] = {
        {0x41, 1, "41", NO_CID, NO_GID, {0}, 0, NONE, UNKNOWN, UNMAPPED, "", 24, 1},
        {0x42, 1, "42", NO_CID, NO_GID, {0}, 0, NONE, UNKNOWN, UNMAPPED, "", 25, 1},
    };
    static const ExpectedCode tr_cmap[] = {
        {0x41, 1, "41", NO_CID, 5, {0x41}, 1, FONT_CMAP, DERIVED, 0, "", 24, 1},
        {0x42, 1, "42", NO_CID, 6, {0x42}, 1, FONT_CMAP, DERIVED, 0, "", 25, 1},
        {0xE9, 1, "E9", NO_CID, 7, {0xE9}, 1, FONT_CMAP, DERIVED, 0, "", 26, 4},
        {0x43, 1, "43", NO_CID, NO_GID, {0}, 0, NONE, UNKNOWN, UNMAPPED, "", 30, 1},
    };
    static const ExpectedCode symbolic[] = {
        {0x41, 1, "41", NO_CID, 5, {0}, 0, NONE, UNKNOWN, UNMAPPED, "", 24, 1},
        {0x42, 1, "42", NO_CID, 6, {0x42}, 1, FONT_CMAP, DERIVED, 0, "", 25, 1},
        {0x57, 1, "57", NO_CID, 7, {0x3A9}, 1, FONT_CMAP, DERIVED, 0, "", 26, 1},
    };
    static const ExpectedCode cidfont_cff[] = {
        {0x0000, 2, "0000", 0, NO_GID, {0}, 0, NONE, UNKNOWN, UNMAPPED, "", 24, 4},
        {0x0001, 2, "0001", 1, 1, {0}, 0, NONE, UNKNOWN, UNMAPPED, "", 28, 4},
        {0x0002, 2, "0002", 2, NO_GID, {0}, 0, NONE, UNKNOWN, UNMAPPED, "", 32, 4},
    };
    static const ExpectedCode no_tounicode[] = {
        {0x0001, 2, "0001", 1, 1, {0}, 0, NONE, UNKNOWN, UNMAPPED, "", 24, 4},
        {0x0002, 2, "0002", 2, 2, {0}, 0, NONE, UNKNOWN, UNMAPPED, "", 28, 4},
    };
    static const ExpectedCode type3_tounicode[] = {
        {0x41, 1, "41", NO_CID, NO_GID, {0x41}, 1, TO_UNICODE, EXACT, 0, "gA", 24, 1},
        {0x42, 1, "42", NO_CID, NO_GID, {0x42}, 1, TO_UNICODE, EXACT, 0, "gB", 25, 1},
        {0x43, 1, "43", NO_CID, NO_GID, {0x43}, 1, TO_UNICODE, EXACT, 0, "gC", 26, 1},
    };
    static const char *const symbol_warnings[] = {
        QW_PDF_MAPPING_WARN_SYMBOL_FONT};
    Run run;

#define RUN_CASE(file, font, off, len, expected, label)                       \
    do {                                                                      \
        if (run_token(&run, fixture_path(file), font, 0u, off, len)) {        \
            check_codes(&run, expected, sizeof(expected) / sizeof((expected)[0]), \
                        label);                                                   \
            run_close(&run);                                                  \
        } else {                                                              \
            CHECK(0);                                                         \
        }                                                                     \
    } while (0)

    RUN_CASE("cmap-usecmap.pdf", "F1", 23u, 14u, usecmap, "usecmap");
    RUN_CASE("cmap-depth-ok.pdf", "F1", 23u, 6u, depth_ok, "depth-ok");
    RUN_CASE("simple-macroman.pdf", "F1", 23u, 19u, macroman, "macroman");
    RUN_CASE("simple-font-cmap-tr.pdf", "F1", 23u, 9u, tr_cmap, "tr-cmap");
    RUN_CASE("simple-font-cmap-symbolic.pdf", "F1", 23u, 5u, symbolic,
             "symbolic-cmap");
    RUN_CASE("type0-cidfont-cff.pdf", "F1", 23u, 14u, cidfont_cff,
             "cidfont-cff");
    RUN_CASE("type0-no-tounicode.pdf", "F1", 23u, 10u, no_tounicode,
             "no-tounicode");
    RUN_CASE("type3-tounicode.pdf", "F1", 23u, 5u, type3_tounicode,
             "type3-tounicode");
#undef RUN_CASE

    if (run_token(&run, fixture_path("simple-symbol.pdf"), "F1", 0u, 23u, 4u)) {
        check_codes(&run, symbol, sizeof(symbol) / sizeof(symbol[0]), "symbol");
        check_warnings(run.report, symbol_warnings,
                       sizeof(symbol_warnings) / sizeof(symbol_warnings[0]));
        run_close(&run);
    } else {
        CHECK(0);
    }
    /* Failure cases: no partial codes and stable error tokens. */
    if (run_token(&run, fixture_path("cmap-cycle.pdf"), "F1", 0u, 23u, 6u)) {
        check_error(&run, QW_STATUS_ERR_FORMAT, QW_PDF_MAPPING_ERROR_CMAP_CYCLE,
                    "cycle");
        run_close(&run);
    } else {
        CHECK(0);
    }
    if (run_token(&run, fixture_path("cmap-depth-too-deep.pdf"), "F1", 0u,
                  23u, 6u)) {
        check_error(&run, QW_STATUS_ERR_RESOURCE_LIMIT,
                    QW_PDF_MAPPING_ERROR_CMAP_DEPTH, "depth");
        run_close(&run);
    } else {
        CHECK(0);
    }
    if (run_token(&run, fixture_path("cmap-unsupported-base.pdf"), "F1", 0u,
                  23u, 6u)) {
        check_error(&run, QW_STATUS_ERR_UNSUPPORTED,
                    QW_PDF_MAPPING_ERROR_UNSUPPORTED_BASE_CMAP, "unsupported");
        run_close(&run);
    } else {
        CHECK(0);
    }
    if (run_token(&run, fixture_path("bad-tounicode-surrogate.pdf"), "F1", 0u,
                  23u, 6u)) {
        check_error(&run, QW_STATUS_ERR_FORMAT,
                    QW_PDF_MAPPING_ERROR_INVALID_UNICODE, "bad-tounicode");
        run_close(&run);
    } else {
        CHECK(0);
    }
}

/* --------------------------------------------------------- repo fixtures -- */

static void check_repo_fixtures(void) {
    static const ExpectedCode simple1[] = {
        {0x01, 1, "01", NO_CID, 1, {0x44}, 1, TO_UNICODE, EXACT, 0, "", 73, 2},
        {0x02, 1, "02", NO_CID, 2, {0x75}, 1, TO_UNICODE, EXACT, 0, "", 75, 2},
        {0x03, 1, "03", NO_CID, 3, {0x6D}, 1, TO_UNICODE, EXACT, 0, "", 77, 2},
        {0x03, 1, "03", NO_CID, 3, {0x6D}, 1, TO_UNICODE, EXACT, 0, "", 79, 2},
    };
    static const ExpectedCode simple2[] = {
        {0x04, 1, "04", NO_CID, 4, {0x79}, 1, TO_UNICODE, EXACT, 0, "", 97, 2},
    };
    static const ExpectedCode simple3[] = {
        {0x05, 1, "05", NO_CID, 5, {0x20}, 1, TO_UNICODE, EXACT, 0, "", 112, 2},
    };
    static const ExpectedCode simple4[] = {
        {0x06, 1, "06", NO_CID, 6, {0x50}, 1, TO_UNICODE, EXACT, 0, "", 129, 2},
        {0x01, 1, "01", NO_CID, 1, {0x44}, 1, TO_UNICODE, EXACT, 0, "", 131, 2},
        {0x07, 1, "07", NO_CID, 7, {0x46}, 1, TO_UNICODE, EXACT, 0, "", 133, 2},
    };
    static const ExpectedCode simple5[] = {
        {0x05, 1, "05", NO_CID, 5, {0x20}, 1, TO_UNICODE, EXACT, 0, "", 151, 2},
        {0x08, 1, "08", NO_CID, 8, {0x66}, 1, TO_UNICODE, EXACT, 0, "", 153, 2},
        {0x09, 1, "09", NO_CID, 9, {0x69}, 1, TO_UNICODE, EXACT, 0, "", 155, 2},
    };
    static const ExpectedCode simple6[] = {
        {0x0A, 1, "0A", NO_CID, 10, {0x6C}, 1, TO_UNICODE, EXACT, 0, "", 173, 2},
        {0x0B, 1, "0B", NO_CID, 11, {0x65}, 1, TO_UNICODE, EXACT, 0, "", 175, 2},
    };
    static const ExpectedCode type0[] = {
        {0x0001, 2, "0001", 1, 1, {0x48}, 1, TO_UNICODE, EXACT, 0, "", 24, 4},
        {0x0002, 2, "0002", 2, 2, {0x69}, 1, TO_UNICODE, EXACT, 0, "", 28, 4},
        {0x0003, 2, "0003", 3, 3, {0x21}, 1, TO_UNICODE, EXACT, 0, "", 32, 4},
    };
    static const ExpectedCode cjk1[] = {
        {0x0001, 2, "0001", 1, 1, {0x4F60}, 1, TO_UNICODE, EXACT, 0, "", 33, 4},
        {0x0002, 2, "0002", 2, 2, {0x597D}, 1, TO_UNICODE, EXACT, 0, "", 37, 4},
    };
    static const ExpectedCode cjk2[] = {
        {0x0003, 2, "0003", 3, 3, {0x4E16}, 1, TO_UNICODE, EXACT, 0, "", 46, 4},
    };
    static const ExpectedCode ttf[] = {
        {0x41, 1, "41", NO_CID, 36, {0x41}, 1, BASE, DERIVED, 0, "A", 21, 1},
        {0x42, 1, "42", NO_CID, 37, {0x42}, 1, BASE, DERIVED, 0, "B", 22, 1},
    };
    static const ExpectedCode cff[] = {
        {0x41, 1, "41", NO_CID, 1, {0x41}, 1, BASE, DERIVED, 0, "A", 21, 1},
        {0x42, 1, "42", NO_CID, 2, {0x42}, 1, BASE, DERIVED, 0, "B", 22, 1},
    };
    static const ExpectedCode t3_glyph[] = {
        {0x41, 1, "41", NO_CID, NO_GID, {0x41}, 1, BASE, FALLBACK, 0, "square", 21, 1},
    };
    static const ExpectedCode t3_two[] = {
        {0x41, 1, "41", NO_CID, NO_GID, {0x41}, 1, BASE, FALLBACK, 0, "square", 21, 1},
        {0x42, 1, "42", NO_CID, NO_GID, {0x42}, 1, BASE, FALLBACK, 0, "mixed", 22, 1},
    };
    Run run;

#define CHECK_REPO(file, off, len, expected, label)                           \
    do {                                                                      \
        if (run_token(&run, repo_path(file), "F1", 0u, off, len)) {           \
            check_codes(&run, expected, sizeof(expected) / sizeof((expected)[0]), \
                        label);                                                   \
            run_close(&run);                                                  \
        } else {                                                              \
            CHECK(0);                                                         \
        }                                                                     \
    } while (0)

    CHECK_REPO("simple-tounicode.pdf", 72u, 10u, simple1, "simple-1");
    CHECK_REPO("simple-tounicode.pdf", 96u, 4u, simple2, "simple-2");
    CHECK_REPO("simple-tounicode.pdf", 111u, 4u, simple3, "simple-3");
    CHECK_REPO("simple-tounicode.pdf", 128u, 8u, simple4, "simple-4");
    CHECK_REPO("simple-tounicode.pdf", 150u, 8u, simple5, "simple-5");
    CHECK_REPO("simple-tounicode.pdf", 172u, 6u, simple6, "simple-6");
    CHECK_REPO("tounicode.pdf", 23u, 14u, type0, "type0-tounicode");
    CHECK_REPO("tex_cjk.pdf", 32u, 10u, cjk1, "cjk-1");
    CHECK_REPO("tex_cjk.pdf", 45u, 6u, cjk2, "cjk-2");
    CHECK_REPO("ttf-text.pdf", 20u, 4u, ttf, "ttf");
    CHECK_REPO("cff-text.pdf", 20u, 4u, cff, "cff");
    CHECK_REPO("type3-glyph.pdf", 20u, 3u, t3_glyph, "type3-glyph");
    CHECK_REPO("type3-two.pdf", 20u, 4u, t3_two, "type3-two");
#undef CHECK_REPO
}

/* ------------------------------------------------------ public helpers ---- */

static void check_public_helpers(void) {
    unsigned char *pdf;
    size_t pdf_size = 0u;
    QwSource source;
    QwArena *arena;
    QwPdfDocument *document = NULL;
    QwLimits limits;
    QwError error;
    const QwPdfPage *page;
    QwPdfObj *fonts;
    QwPdfObj *font;
    uint32_t codepoint = 0u;
    char name[64];

    pdf = read_file(repo_path("simple-tounicode.pdf"), &pdf_size);
    CHECK(pdf != NULL);
    if (pdf == NULL) {
        return;
    }
    arena = qw_arena_create(65536u);
    CHECK(arena != NULL);
    if (arena == NULL) {
        free(pdf);
        return;
    }
    CHECK(qw_source_memory(pdf, pdf_size, &source) == QW_STATUS_OK);
    qw_limits_init(&limits);
    qw_error_clear(&error);
    CHECK(qw_pdf_open_ex(&source, &limits, 0, NULL, 0, arena, &document,
                         NULL) == QW_STATUS_OK);
    CHECK(document != NULL);
    if (document != NULL) {
        page = qw_pdf_page(document, 0u);
        fonts = qw_pdf_dict_get(document, page->resources, "Font");
        font = qw_pdf_dict_get(document, fonts, "F1");
        CHECK(qw_pdf_font_code_unicode(document, font, 0x01u, &codepoint) ==
              QW_STATUS_OK);
        CHECK(codepoint == 0x44u);
        CHECK(qw_pdf_font_code_unicode(document, font, 0x0Bu, &codepoint) ==
              QW_STATUS_OK);
        CHECK(codepoint == 0x65u);
        memset(name, 0, sizeof(name));
        CHECK(qw_pdf_font_code_glyph_name(document, font, 0x01u, name,
                                          sizeof(name)) == QW_STATUS_OK);
        CHECK(strcmp(name, "D") == 0);
        qw_pdf_close(document);
    }
    qw_source_close(&source);
    qw_arena_destroy(arena);
    free(pdf);

    /* Type0 Identity-H with ToUnicode: the public query resolves 2-byte codes. */
    pdf = read_file(repo_path("tounicode.pdf"), &pdf_size);
    CHECK(pdf != NULL);
    if (pdf == NULL) {
        return;
    }
    arena = qw_arena_create(65536u);
    CHECK(arena != NULL);
    if (arena != NULL) {
        CHECK(qw_source_memory(pdf, pdf_size, &source) == QW_STATUS_OK);
        qw_limits_init(&limits);
        qw_error_clear(&error);
        document = NULL;
        CHECK(qw_pdf_open_ex(&source, &limits, 0, NULL, 0, arena, &document,
                             NULL) == QW_STATUS_OK);
        if (document != NULL) {
            page = qw_pdf_page(document, 0u);
            fonts = qw_pdf_dict_get(document, page->resources, "Font");
            font = qw_pdf_dict_get(document, fonts, "F1");
            CHECK(qw_pdf_font_code_unicode(document, font, 0x0003u,
                                           &codepoint) == QW_STATUS_OK);
            CHECK(codepoint == 0x21u);
            memset(name, 0, sizeof(name));
            CHECK(qw_pdf_font_code_glyph_name(document, font, 0x0001u, name,
                                              sizeof(name)) == QW_STATUS_OK);
            CHECK(strcmp(name, "H") == 0);
            qw_pdf_close(document);
        }
        qw_source_close(&source);
        qw_arena_destroy(arena);
    }
    free(pdf);

    /* Type3 /Differences names and WinAnsi base names through the helpers. */
    pdf = read_file(repo_path("type3-glyph.pdf"), &pdf_size);
    CHECK(pdf != NULL);
    if (pdf != NULL) {
        arena = qw_arena_create(65536u);
        CHECK(arena != NULL);
        if (arena != NULL) {
            CHECK(qw_source_memory(pdf, pdf_size, &source) == QW_STATUS_OK);
            qw_limits_init(&limits);
            qw_error_clear(&error);
            document = NULL;
            CHECK(qw_pdf_open_ex(&source, &limits, 0, NULL, 0, arena,
                                 &document, NULL) == QW_STATUS_OK);
            if (document != NULL) {
                page = qw_pdf_page(document, 0u);
                fonts = qw_pdf_dict_get(document, page->resources, "Font");
                font = qw_pdf_dict_get(document, fonts, "F1");
                CHECK(qw_pdf_font_code_unicode(document, font, 0x41u,
                                               &codepoint) == QW_STATUS_OK);
                CHECK(codepoint == 0x41u);
                memset(name, 0, sizeof(name));
                CHECK(qw_pdf_font_code_glyph_name(document, font, 0x41u, name,
                                                  sizeof(name)) ==
                      QW_STATUS_OK);
                CHECK(strcmp(name, "square") == 0);
                qw_pdf_close(document);
            }
            qw_source_close(&source);
            qw_arena_destroy(arena);
        }
        free(pdf);
    }

    /* /Differences override and WinAnsi base through the helpers (F3). */
    pdf = read_file(fixture_path("layout-mapping.pdf"), &pdf_size);
    CHECK(pdf != NULL);
    if (pdf != NULL) {
        arena = qw_arena_create(65536u);
        CHECK(arena != NULL);
        if (arena != NULL) {
            CHECK(qw_source_memory(pdf, pdf_size, &source) == QW_STATUS_OK);
            qw_limits_init(&limits);
            qw_error_clear(&error);
            document = NULL;
            CHECK(qw_pdf_open_ex(&source, &limits, 0, NULL, 0, arena,
                                 &document, NULL) == QW_STATUS_OK);
            if (document != NULL) {
                page = qw_pdf_page(document, 0u);
                fonts = qw_pdf_dict_get(document, page->resources, "Font");
                font = qw_pdf_dict_get(document, fonts, "F3");
                CHECK(qw_pdf_font_code_unicode(document, font, 0x41u,
                                               &codepoint) == QW_STATUS_OK);
                CHECK(codepoint == 0xC1u);
                CHECK(qw_pdf_font_code_unicode(document, font, 0x44u,
                                               &codepoint) == QW_STATUS_OK);
                CHECK(codepoint == 0x58u);
                CHECK(qw_pdf_font_code_unicode(document, font, 0x67u,
                                               &codepoint) == QW_STATUS_OK);
                CHECK(codepoint == 0x67u);
                CHECK(qw_pdf_font_code_unicode(document, font, 0x80u,
                                               &codepoint) == QW_STATUS_OK);
                CHECK(codepoint == 0x20ACu);
                memset(name, 0, sizeof(name));
                CHECK(qw_pdf_font_code_glyph_name(document, font, 0x41u, name,
                                                  sizeof(name)) ==
                      QW_STATUS_OK);
                CHECK(strcmp(name, "Aacute") == 0);
                memset(name, 0, sizeof(name));
                CHECK(qw_pdf_font_code_glyph_name(document, font, 0x80u, name,
                                                  sizeof(name)) ==
                      QW_STATUS_OK);
                CHECK(strcmp(name, "Euro") == 0);
                memset(name, 0, sizeof(name));
                CHECK(qw_pdf_font_code_glyph_name(document, font, 0x67u, name,
                                                  sizeof(name)) ==
                      QW_STATUS_OK);
                CHECK(strcmp(name, "g99") == 0);
                qw_pdf_close(document);
            }
            qw_source_close(&source);
            qw_arena_destroy(arena);
        }
        free(pdf);
    }
}

/* ------------------------------------------------------- K1 integration -- */

typedef struct SnapshotBuilder {
    QwArena *arena;
    QwPdfDocument *document;
    QwPdfLayoutBuilder *builder;
    uint32_t scope;
    uint32_t font_id;
} SnapshotBuilder;

/* Builds a K1 snapshot from a decoded token: one glyph + one cluster per
 * source; geometry is a fixed placeholder so mapping fields can be checked
 * through the public layout API (T07 owns real geometry). */
static int build_snapshot(const Run *run, size_t source_count,
                          QwPdfLayoutSnapshot **out_snapshot,
                          QwError *error) {
    QwPdfLayoutPageInfo page;
    QwPdfLayoutScopeDesc scope;
    QwPdfLayoutFontDesc font;
    SnapshotBuilder state;
    const QwPdfPage *pdf_page = qw_pdf_page(run->document, 0u);
    size_t index;
    int status;

    memset(&page, 0, sizeof(page));
    page.struct_size = sizeof(page);
    page.page_count = 1u;
    page.media_box.x0 = 0.0;
    page.media_box.y0 = 0.0;
    page.media_box.x1 = 300.0;
    page.media_box.y1 = 200.0;
    page.crop_box = page.media_box;
    page.user_unit = 1.0;
    status = qw_pdf_layout_builder_create(&page, NULL, &state.builder, error);
    if (status != QW_STATUS_OK) {
        return status;
    }
    memset(&scope, 0, sizeof(scope));
    scope.kind = QW_PDF_LAYOUT_SCOPE_PAGE_CONTENT;
    scope.parent = QW_PDF_LAYOUT_NO_SCOPE;
    scope.content = pdf_page->content.data;
    scope.content_size = pdf_page->content.size;
    scope.form_matrix.a = 1.0;
    scope.form_matrix.d = 1.0;
    status = qw_pdf_layout_builder_add_scope(state.builder, &scope,
                                             &state.scope, error);
    if (status != QW_STATUS_OK) {
        qw_pdf_layout_builder_destroy(state.builder);
        return status;
    }
    memset(&font, 0, sizeof(font));
    font.kind = run->info.kind;
    font.embedding = run->info.embedding;
    font.source = run->info.source;
    font.units_per_em = run->info.units_per_em;
    font.flags = run->info.flags;
    font.resource_name = run->info.resource_name;
    font.base_name = run->info.base_name;
    status = qw_pdf_layout_builder_add_font(state.builder, &font,
                                            &state.font_id, error);
    if (status != QW_STATUS_OK) {
        qw_pdf_layout_builder_destroy(state.builder);
        return status;
    }
    state.arena = run->arena;
    state.document = run->document;
    /* Source records are added in content order. */
    for (index = 0u; index < source_count; index++) {
        QwPdfLayoutSourceDesc source;
        uint32_t id = 0u;
        qw_pdf_mapped_code_fill_source_desc(&run->decoded.codes[index],
                                            state.scope, state.font_id,
                                            (uint32_t)index, 1u, &source);
        status = qw_pdf_layout_builder_add_source(state.builder, &source, &id,
                                                  error);
        if (status != QW_STATUS_OK) {
            qw_pdf_layout_builder_destroy(state.builder);
            return status;
        }
    }
    /* Glyphs: one per source, placeholder geometry. */
    for (index = 0u; index < source_count; index++) {
        QwPdfLayoutGlyphDesc glyph;
        const QwPdfMappedCode *code = &run->decoded.codes[index];
        uint32_t id = 0u;
        int valid = code->gid != QW_PDF_LAYOUT_NO_GID;
        int vertical = run->info.writing_mode == QW_PDF_LAYOUT_WRITING_VERTICAL;
        double x = vertical ? 200.0 + (double)index * 10.0
                            : 12.0 + (double)index * 10.0;
        double y = vertical ? 160.0 : 60.0;
        double dx = vertical ? 0.0 : 8.0;
        double dy = vertical ? -8.0 : 0.0;
        memset(&glyph, 0, sizeof(glyph));
        qw_pdf_mapped_code_fill_glyph_desc(code, state.font_id, &glyph);
        glyph.origin.x = x;
        glyph.origin.y = y;
        glyph.advance.dx = dx;
        glyph.advance.dy = dy;
        glyph.baseline.dx = vertical ? 0.0 : 1.0;
        glyph.baseline.dy = vertical ? -1.0 : 0.0;
        glyph.matrix.a = 1.0;
        glyph.matrix.d = 1.0;
        glyph.matrix.e = x;
        glyph.matrix.f = y;
        glyph.selection_quad.corner[0].x = x;
        glyph.selection_quad.corner[0].y = y;
        glyph.selection_quad.corner[1].x = x + dx;
        glyph.selection_quad.corner[1].y = y + dy;
        glyph.selection_quad.corner[2].x = x + dx + (vertical ? 8.0 : 0.0);
        glyph.selection_quad.corner[2].y = y + dy + (vertical ? 0.0 : 10.0);
        glyph.selection_quad.corner[3].x = x + (vertical ? 8.0 : 0.0);
        glyph.selection_quad.corner[3].y = y + (vertical ? 0.0 : 10.0);
        if (valid) {
            glyph.ink_bounds.x0 = x;
            glyph.ink_bounds.y0 = vertical ? y - 8.0 : y;
            glyph.ink_bounds.x1 = x + 8.0;
            glyph.ink_bounds.y1 = vertical ? y : y + 8.0;
            glyph.ink_flags = QW_PDF_LAYOUT_INK_VALID;
            glyph.visibility = QW_PDF_LAYOUT_VISIBILITY_VISIBLE;
        } else {
            glyph.ink_flags = QW_PDF_LAYOUT_INK_UNKNOWN;
            glyph.visibility = QW_PDF_LAYOUT_VISIBILITY_UNKNOWN;
        }
        glyph.writing_mode = vertical ? QW_PDF_LAYOUT_WRITING_VERTICAL
                                      : QW_PDF_LAYOUT_WRITING_HORIZONTAL;
        glyph.direction = vertical ? QW_PDF_LAYOUT_DIRECTION_TTB
                                   : QW_PDF_LAYOUT_DIRECTION_LTR;
        glyph.source_first = (uint32_t)index;
        glyph.source_count = 1u;
        glyph.cluster = QW_PDF_LAYOUT_NO_CLUSTER;
        glyph.logical_index = QW_PDF_LAYOUT_NO_INDEX;
        glyph.paint_index = QW_PDF_LAYOUT_NO_INDEX;
        status = qw_pdf_layout_builder_add_glyph(state.builder, &glyph, &id,
                                                 error);
        if (status != QW_STATUS_OK) {
            qw_pdf_layout_builder_destroy(state.builder);
            return status;
        }
    }
    /* One cluster per source, mirroring the source mapping. */
    for (index = 0u; index < source_count; index++) {
        QwPdfLayoutClusterDesc cluster;
        const QwPdfMappedCode *code = &run->decoded.codes[index];
        uint32_t id = 0u;
        int vertical = run->info.writing_mode == QW_PDF_LAYOUT_WRITING_VERTICAL;
        double x = vertical ? 200.0 + (double)index * 10.0
                            : 12.0 + (double)index * 10.0;
        double y = vertical ? 160.0 : 60.0;
        double dx = vertical ? 0.0 : 8.0;
        double dy = vertical ? -8.0 : 0.0;
        memset(&cluster, 0, sizeof(cluster));
        cluster.origin.x = x;
        cluster.origin.y = y;
        cluster.advance.dx = dx;
        cluster.advance.dy = dy;
        cluster.baseline.dx = vertical ? 0.0 : 1.0;
        cluster.baseline.dy = vertical ? -1.0 : 0.0;
        cluster.selection_quad.corner[0] = cluster.origin;
        cluster.selection_quad.corner[1].x = x + dx;
        cluster.selection_quad.corner[1].y = y + dy;
        cluster.selection_quad.corner[2].x = x + dx + (vertical ? 8.0 : 0.0);
        cluster.selection_quad.corner[2].y = y + dy + (vertical ? 0.0 : 10.0);
        cluster.selection_quad.corner[3].x = x + (vertical ? 8.0 : 0.0);
        cluster.selection_quad.corner[3].y = y + (vertical ? 0.0 : 10.0);
        if (code->gid != QW_PDF_LAYOUT_NO_GID) {
            cluster.ink_bounds.x0 = x;
            cluster.ink_bounds.y0 = vertical ? y - 8.0 : y;
            cluster.ink_bounds.x1 = x + 8.0;
            cluster.ink_bounds.y1 = vertical ? y : y + 8.0;
            cluster.ink_flags = QW_PDF_LAYOUT_INK_VALID;
        } else {
            cluster.ink_flags = QW_PDF_LAYOUT_INK_UNKNOWN;
        }
        cluster.visibility = QW_PDF_LAYOUT_VISIBILITY_UNSPECIFIED;
        cluster.writing_mode = vertical ? QW_PDF_LAYOUT_WRITING_VERTICAL
                                        : QW_PDF_LAYOUT_WRITING_HORIZONTAL;
        cluster.direction = vertical ? QW_PDF_LAYOUT_DIRECTION_TTB
                                     : QW_PDF_LAYOUT_DIRECTION_LTR;
        cluster.mapping_source = code->mapping_source;
        cluster.confidence = code->confidence;
        cluster.unicode = code->unicode_count > 0u ? code->unicode : NULL;
        cluster.unicode_count = code->unicode_count;
        cluster.logical_index = (uint32_t)index;
        cluster.paint_index = (uint32_t)index;
        cluster.source_first = (uint32_t)index;
        cluster.source_count = 1u;
        cluster.glyph_first = (uint32_t)index;
        cluster.glyph_count = 1u;
        status = qw_pdf_layout_builder_add_cluster(state.builder, &cluster,
                                                   &id, error);
        if (status != QW_STATUS_OK) {
            qw_pdf_layout_builder_destroy(state.builder);
            return status;
        }
    }
    status = qw_pdf_layout_builder_finish(state.builder, out_snapshot, error);
    qw_pdf_layout_builder_destroy(state.builder);
    return status;
}

static void check_k1_snapshot(void) {
    QwPdfLayoutSnapshot *snapshot = NULL;
    QwError error;
    QwPdfLayoutInfo info;

    /* F1 mixed: 3/4-byte codes, surrogate/multi-codepoint, span > byte_length,
     * unmapped valid glyph, unmapped missing glyph. */
    {
        Run run;
        if (run_token(&run, fixture_path("layout-mapping.pdf"), "F1", 0u, 31u,
                      65u)) {
            const QwPdfLayoutSourceChar *source;
            const QwPdfLayoutGlyph *glyph;
            size_t span = 0u;
            const uint8_t *bytes;
            qw_error_clear(&error);
            snapshot = NULL;
            CHECK(build_snapshot(&run, run.decoded.count, &snapshot, &error) ==
                  QW_STATUS_OK);
            CHECK(snapshot != NULL);
            if (snapshot != NULL) {
                CHECK(qw_pdf_layout_snapshot_validate(snapshot, &error) ==
                      QW_STATUS_OK);
                memset(&info, 0, sizeof(info));
                CHECK(qw_pdf_layout_snapshot_info(snapshot, &info) ==
                      QW_STATUS_OK);
                CHECK(info.source_count == 14u && info.glyph_count == 14u &&
                      info.cluster_count == 14u);
                /* 0x8001: two code bytes from four raw hex digits. */
                source = qw_pdf_layout_source(snapshot, 6u);
                glyph = qw_pdf_layout_glyph(snapshot, 6u);
                CHECK(source != NULL);
                CHECK(glyph != NULL);
                if (source != NULL && glyph != NULL) {
                    CHECK(source->code == 0x8001u);
                    CHECK(source->byte_length == 2u);
                    CHECK(source->span == 4u && source->offset == 50u);
                    CHECK(source->cid == 0x20u && glyph->gid == 0x22u);
                    CHECK(source->unicode_count == 1u &&
                          source->unicode_offset < info.unicode_count);
                    bytes = qw_pdf_layout_source_bytes(snapshot, 6u, &span);
                    CHECK(bytes != NULL && span == 4u &&
                          memcmp(bytes, "8001", 4u) == 0);
                }
                /* 0x8005: unmapped, CID 0, no GID: glyph kept but UNKNOWN. */
                source = qw_pdf_layout_source(snapshot, 10u);
                glyph = qw_pdf_layout_glyph(snapshot, 10u);
                CHECK(source != NULL && glyph != NULL);
                if (source != NULL && glyph != NULL) {
                    CHECK(source->cid == 0u);
                    CHECK(source->unicode_count == 0u);
                    CHECK(source->mapping_source == QW_PDF_LAYOUT_MAP_NONE);
                    CHECK(source->confidence ==
                          QW_PDF_LAYOUT_CONFIDENCE_UNKNOWN);
                    CHECK((source->flags & UNMAPPED) != 0u);
                    CHECK(glyph->gid == NO_GID);
                    CHECK(glyph->visibility ==
                          QW_PDF_LAYOUT_VISIBILITY_UNKNOWN);
                    CHECK((glyph->flags & QW_PDF_LAYOUT_GLYPH_FLAG_UNMAPPED) != 0u);
                }
                /* 0x91000003: four-byte code with two Unicode scalars. */
                source = qw_pdf_layout_source(snapshot, 13u);
                glyph = qw_pdf_layout_glyph(snapshot, 13u);
                CHECK(source != NULL);
                CHECK(glyph != NULL);
                if (source != NULL && glyph != NULL) {
                    const uint32_t *unicode;
                    CHECK(source->code == 0x91000003u &&
                          source->byte_length == 4u);
                    CHECK(source->span == 8u && source->offset == 87u);
                    CHECK(source->cid == 0x40u && glyph->gid == 0x44u);
                    CHECK(source->mapping_source ==
                          QW_PDF_LAYOUT_MAP_TO_UNICODE);
                    CHECK(source->confidence ==
                          QW_PDF_LAYOUT_CONFIDENCE_EXACT);
                    CHECK(source->unicode_count == 2u);
                    unicode = qw_pdf_layout_unicode(snapshot,
                                                    source->unicode_offset,
                                                    source->unicode_count);
                    CHECK(unicode != NULL && unicode[0] == 0x1F600u &&
                          unicode[1] == 0x41u);
                }
                qw_pdf_layout_snapshot_destroy(&snapshot);
            }
            run_close(&run);
        } else {
            CHECK(0);
        }
    }
    /* type0-no-tounicode: no Unicode, but CID/GID valid and the glyph is
     * VISIBLE with ink so T11 can paint and T07 can position it. */
    {
        Run run;
        if (run_token(&run, fixture_path("type0-no-tounicode.pdf"), "F1", 0u,
                      23u, 10u)) {
            const QwPdfLayoutSourceChar *source;
            const QwPdfLayoutGlyph *glyph;
            const QwPdfLayoutCluster *cluster;
            qw_error_clear(&error);
            snapshot = NULL;
            CHECK(build_snapshot(&run, run.decoded.count, &snapshot, &error) ==
                  QW_STATUS_OK);
            CHECK(snapshot != NULL);
            if (snapshot != NULL) {
                CHECK(qw_pdf_layout_snapshot_validate(snapshot, &error) ==
                      QW_STATUS_OK);
                source = qw_pdf_layout_source(snapshot, 0u);
                glyph = qw_pdf_layout_glyph(snapshot, 0u);
                cluster = qw_pdf_layout_cluster(snapshot, 0u);
                CHECK(source != NULL && glyph != NULL && cluster != NULL);
                if (source != NULL && glyph != NULL && cluster != NULL) {
                    CHECK(source->cid == 1u && glyph->gid == 1u);
                    CHECK(source->unicode_count == 0u);
                    CHECK(source->mapping_source == QW_PDF_LAYOUT_MAP_NONE);
                    CHECK(source->confidence ==
                          QW_PDF_LAYOUT_CONFIDENCE_UNKNOWN);
                    CHECK((source->flags & UNMAPPED) != 0u);
                    CHECK(glyph->visibility ==
                          QW_PDF_LAYOUT_VISIBILITY_VISIBLE);
                    CHECK(glyph->ink_flags == QW_PDF_LAYOUT_INK_VALID);
                    CHECK(cluster->visibility ==
                          QW_PDF_LAYOUT_VISIBILITY_VISIBLE);
                    CHECK(glyph->advance.dx == 8.0);
                }
                qw_pdf_layout_snapshot_destroy(&snapshot);
            }
            run_close(&run);
        } else {
            CHECK(0);
        }
    }
    /* Identity-V: vertical writing mode reaches glyph and cluster records. */
    {
        Run run;
        if (run_token(&run, fixture_path("layout-mapping.pdf"), "F2", 0u,
                      129u, 10u)) {
            const QwPdfLayoutGlyph *glyph;
            const QwPdfLayoutCluster *cluster;
            qw_error_clear(&error);
            snapshot = NULL;
            CHECK(build_snapshot(&run, run.decoded.count, &snapshot, &error) ==
                  QW_STATUS_OK);
            CHECK(snapshot != NULL);
            if (snapshot != NULL) {
                CHECK(qw_pdf_layout_snapshot_validate(snapshot, &error) ==
                      QW_STATUS_OK);
                glyph = qw_pdf_layout_glyph(snapshot, 0u);
                cluster = qw_pdf_layout_cluster(snapshot, 0u);
                CHECK(glyph != NULL && cluster != NULL);
                if (glyph != NULL && cluster != NULL) {
                    CHECK(glyph->writing_mode ==
                          QW_PDF_LAYOUT_WRITING_VERTICAL);
                    CHECK(glyph->direction == QW_PDF_LAYOUT_DIRECTION_TTB);
                    CHECK(glyph->baseline.dy == -1.0);
                    CHECK(glyph->advance.dy == -8.0);
                    CHECK(cluster->writing_mode ==
                          QW_PDF_LAYOUT_WRITING_VERTICAL);
                    CHECK(cluster->direction == QW_PDF_LAYOUT_DIRECTION_TTB);
                }
                qw_pdf_layout_snapshot_destroy(&snapshot);
            }
            run_close(&run);
        } else {
            CHECK(0);
        }
    }
}

int main(void) {
    check_layout_mapping();
    check_other_fixtures();
    check_repo_fixtures();
    check_public_helpers();
    check_k1_snapshot();
    if (g_failures != 0) {
        fprintf(stderr, "%d mapping fixture check(s) failed (%d checks)\n",
                g_failures, g_checks);
        return 1;
    }
    printf("quirewise_pdf_mapping_fixture: %d checks passed\n", g_checks);
    return 0;
}
