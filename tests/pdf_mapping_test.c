/*
 * T04 direct tests: base encoding / AGL tables, PDF string-token raw spans,
 * CMap codespace parsing, bfchar/bfrange/cidchar/cidrange/Identity/usecmap,
 * cycles, depth limits and malformed input.  No PDF files are needed.
 */

#include <stdio.h>
#include <string.h>

#include "../src/pdf_cmap.h"
#include "../src/pdf_mapping_tables.h"
#include "../src/pdf_string_source.h"

static int g_failures;
static QwArena *g_arena;

#define CHECK(condition)                                                        \
    do {                                                                        \
        if (!(condition)) {                                                     \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
            g_failures++;                                                       \
        }                                                                       \
    } while (0)

#define CHECK_OK(expression) CHECK((expression) == QW_STATUS_OK)

static int error_is(const QwError *error, int status, const char *code) {
    return error->status == (QwStatus)status && strcmp(error->code, code) == 0;
}

/* ----------------------------------------------------------- tables ----- */

static void check_tables(void) {
    uint32_t unicode = 0u;
    const char *name = NULL;
    uint32_t scalars[8];
    uint32_t count = 0u;

    CHECK(qw_pdf_base_encoding_from_name("WinAnsiEncoding") ==
          QW_PDF_BASE_WINANSI);
    CHECK(qw_pdf_base_encoding_from_name("MacRomanEncoding") ==
          QW_PDF_BASE_MACROMAN);
    CHECK(qw_pdf_base_encoding_from_name("StandardEncoding") ==
          QW_PDF_BASE_STANDARD);
    CHECK(qw_pdf_base_encoding_from_name("Nope") == QW_PDF_BASE_NONE);
    CHECK(qw_pdf_base_encoding_from_name(NULL) == QW_PDF_BASE_NONE);

    CHECK(qw_pdf_base_lookup(QW_PDF_BASE_WINANSI, 0x41u, &unicode, &name) == 1);
    CHECK(unicode == 0x41u && name != NULL && strcmp(name, "A") == 0);
    CHECK(qw_pdf_base_lookup(QW_PDF_BASE_WINANSI, 0x80u, &unicode, &name) == 1);
    CHECK(unicode == 0x20ACu && strcmp(name, "Euro") == 0);
    CHECK(qw_pdf_base_lookup(QW_PDF_BASE_WINANSI, 0xE9u, &unicode, &name) == 1);
    CHECK(unicode == 0xE9u && strcmp(name, "eacute") == 0);
    CHECK(qw_pdf_base_lookup(QW_PDF_BASE_WINANSI, 0xA0u, &unicode, &name) == 1);
    CHECK(unicode == 0xA0u && strcmp(name, "space") == 0);
    CHECK(qw_pdf_base_lookup(QW_PDF_BASE_WINANSI, 0xADu, &unicode, &name) == 1);
    CHECK(unicode == 0xADu && strcmp(name, "hyphen") == 0);
    /* Undefined codes are not silently turned into Latin-1 bytes. */
    CHECK(qw_pdf_base_lookup(QW_PDF_BASE_WINANSI, 0x81u, NULL, NULL) == 0);
    CHECK(qw_pdf_base_lookup(QW_PDF_BASE_WINANSI, 0x1Fu, NULL, NULL) == 0);
    CHECK(qw_pdf_base_lookup(QW_PDF_BASE_WINANSI, 0x7Fu, NULL, NULL) == 0);

    CHECK(qw_pdf_base_lookup(QW_PDF_BASE_MACROMAN, 0x8Eu, &unicode, &name) == 1);
    CHECK(unicode == 0xE9u && strcmp(name, "eacute") == 0);
    CHECK(qw_pdf_base_lookup(QW_PDF_BASE_MACROMAN, 0x8Au, &unicode, &name) == 1);
    CHECK(unicode == 0xE4u && strcmp(name, "adieresis") == 0);
    CHECK(qw_pdf_base_lookup(QW_PDF_BASE_MACROMAN, 0xA5u, &unicode, &name) == 1);
    CHECK(unicode == 0x2022u && strcmp(name, "bullet") == 0);
    CHECK(qw_pdf_base_lookup(QW_PDF_BASE_MACROMAN, 0xDBu, &unicode, &name) == 1);
    CHECK(unicode == 0x20ACu && strcmp(name, "Euro") == 0);
    CHECK(qw_pdf_base_lookup(QW_PDF_BASE_MACROMAN, 0x7Fu, NULL, NULL) == 0);
    CHECK(qw_pdf_base_lookup(QW_PDF_BASE_MACROMAN, 0x1Fu, NULL, NULL) == 0);

    CHECK(qw_pdf_base_lookup(QW_PDF_BASE_STANDARD, 0x27u, &unicode, &name) == 1);
    CHECK(unicode == 0x2019u && strcmp(name, "quoteright") == 0);
    CHECK(qw_pdf_base_lookup(QW_PDF_BASE_STANDARD, 0x60u, &unicode, &name) == 1);
    CHECK(unicode == 0x2018u && strcmp(name, "quoteleft") == 0);
    CHECK(qw_pdf_base_lookup(QW_PDF_BASE_STANDARD, 0x41u, &unicode, &name) == 1);
    CHECK(unicode == 0x41u && strcmp(name, "A") == 0);
    CHECK(qw_pdf_base_lookup(QW_PDF_BASE_STANDARD, 0xA4u, &unicode, &name) == 1);
    CHECK(unicode == 0x2044u && strcmp(name, "fraction") == 0);
    CHECK(qw_pdf_base_lookup(QW_PDF_BASE_STANDARD, 0xE1u, &unicode, &name) == 1);
    CHECK(unicode == 0x00C6u && strcmp(name, "AE") == 0);
    CHECK(qw_pdf_base_lookup(QW_PDF_BASE_STANDARD, 0xFBu, &unicode, &name) == 1);
    CHECK(unicode == 0x00DFu && strcmp(name, "germandbls") == 0);
    CHECK(qw_pdf_base_lookup(QW_PDF_BASE_STANDARD, 0x80u, NULL, NULL) == 0);
    CHECK(qw_pdf_base_lookup(QW_PDF_BASE_STANDARD, 0xC0u, NULL, NULL) == 0);
    CHECK(qw_pdf_base_lookup(QW_PDF_BASE_STANDARD, 0x1Fu, NULL, NULL) == 0);
    CHECK(qw_pdf_base_lookup(QW_PDF_BASE_NONE, 0x41u, NULL, NULL) == 0);

    CHECK(qw_pdf_agl_lookup("Aacute", 6u, scalars, 8u, &count) == 1);
    CHECK(count == 1u && scalars[0] == 0x00C1u);
    CHECK(qw_pdf_agl_lookup("eacute", 6u, scalars, 8u, &count) == 1);
    CHECK(count == 1u && scalars[0] == 0x00E9u);
    CHECK(qw_pdf_agl_lookup("two", 3u, scalars, 8u, &count) == 1);
    CHECK(count == 1u && scalars[0] == 0x0032u);
    CHECK(qw_pdf_agl_lookup("Euro", 4u, scalars, 8u, &count) == 1);
    CHECK(count == 1u && scalars[0] == 0x20ACu);
    CHECK(qw_pdf_agl_lookup("uni4E2D", 7u, scalars, 8u, &count) == 1);
    CHECK(count == 1u && scalars[0] == 0x4E2Du);
    CHECK(qw_pdf_agl_lookup("u1F600", 6u, scalars, 8u, &count) == 1);
    CHECK(count == 1u && scalars[0] == 0x1F600u);
    CHECK(qw_pdf_agl_lookup("u0041", 5u, scalars, 8u, &count) == 1);
    CHECK(count == 1u && scalars[0] == 0x0041u);
    /* Unknown names must stay unknown (not guessed). */
    CHECK(qw_pdf_agl_lookup("g17", 3u, scalars, 8u, &count) == 0);
    CHECK(qw_pdf_agl_lookup("g99", 3u, scalars, 8u, &count) == 0);
    CHECK(qw_pdf_agl_lookup("gA", 2u, scalars, 8u, &count) == 0);
    CHECK(qw_pdf_agl_lookup("square", 6u, scalars, 8u, &count) == 0);
    CHECK(qw_pdf_agl_lookup("curve", 5u, scalars, 8u, &count) == 0);
    CHECK(qw_pdf_agl_lookup("notaglyph", 9u, scalars, 8u, &count) == 0);
    CHECK(qw_pdf_agl_lookup("uniD800", 7u, scalars, 8u, &count) == 0);
    CHECK(qw_pdf_agl_lookup("u110000", 7u, scalars, 8u, &count) == 0);
    CHECK(qw_pdf_agl_lookup("uni12", 5u, scalars, 8u, &count) == 0);
    CHECK(qw_pdf_agl_lookup("uni12345", 8u, scalars, 8u, &count) == 0);
    CHECK(qw_pdf_agl_lookup("", 0u, scalars, 8u, &count) == 0);

    CHECK(strcmp(qw_pdf_agl_name_for_unicode(0x0041u), "A") == 0);
    CHECK(strcmp(qw_pdf_agl_name_for_unicode(0x20ACu), "Euro") == 0);
    CHECK(strcmp(qw_pdf_agl_name_for_unicode(0x00E9u), "eacute") == 0);
    CHECK(qw_pdf_agl_name_for_unicode(0x1F600u) == NULL);
}

/* ------------------------------------------------------ string tokens ---- */

static void check_string_token(const char *literal, const uint8_t *bytes,
                               const uint32_t *offsets, const uint16_t *spans,
                               size_t count) {
    QwPdfStringSource source;
    QwError error;
    size_t index;

    qw_error_clear(&error);
    CHECK_OK(qw_pdf_source_string_decode(g_arena, (const uint8_t *)literal,
                                         strlen(literal), &source, &error));
    CHECK(source.count == count);
    if (source.count != count) {
        return;
    }
    for (index = 0u; index < count; index++) {
        if (source.bytes[index] != bytes[index] ||
            source.raw_offsets[index] != offsets[index] ||
            source.raw_spans[index] != spans[index]) {
            fprintf(stderr,
                    "token %s byte %zu: got %02X off %u span %u, expected "
                    "%02X off %u span %u\n",
                    literal, index, source.bytes[index],
                    source.raw_offsets[index], source.raw_spans[index],
                    bytes[index], offsets[index], spans[index]);
        }
        CHECK(source.bytes[index] == bytes[index]);
        CHECK(source.raw_offsets[index] == offsets[index]);
        CHECK(source.raw_spans[index] == spans[index]);
    }
}

static void check_strings(void) {
    static const uint8_t plain_bytes[] = {'A', 'B'};
    static const uint32_t plain_offsets[] = {1u, 2u};
    static const uint16_t plain_spans[] = {1u, 1u};
    static const uint8_t esc_bytes[] = {'A', 0x42u, 'D', 0x80u, 0x81u, 'g'};
    static const uint32_t esc_offsets[] = {1u, 2u, 6u, 7u, 11u, 15u};
    static const uint16_t esc_spans[] = {1u, 4u, 1u, 4u, 4u, 1u};
    static const uint8_t oct_bytes[] = {0x41u, 0x42u};
    static const uint32_t oct_offsets[] = {1u, 5u};
    static const uint16_t oct_spans[] = {4u, 4u};
    static const uint8_t paren_bytes[] = {'a', '(', 'b', ')', 'c'};
    static const uint32_t paren_offsets[] = {1u, 2u, 3u, 4u, 5u};
    static const uint16_t paren_spans[] = {1u, 1u, 1u, 1u, 1u};
    static const uint8_t hex_bytes[] = {0x41u, 0x42u};
    static const uint32_t hex_offsets[] = {1u, 4u};
    static const uint16_t hex_spans[] = {2u, 2u};
    static const uint8_t odd_bytes[] = {0x41u, 0x40u};
    static const uint32_t odd_offsets[] = {1u, 3u};
    static const uint16_t odd_spans[] = {2u, 1u};
    static const uint8_t crlf_bytes[] = {'A', '\n', 'B'};
    static const uint32_t crlf_offsets[] = {1u, 2u, 4u};
    static const uint16_t crlf_spans[] = {1u, 2u, 1u};
    static const uint8_t cr_bytes[] = {'A', '\n', 'B'};
    static const uint32_t cr_offsets[] = {1u, 2u, 3u};
    static const uint16_t cr_spans[] = {1u, 1u, 1u};
    QwPdfStringSource source;
    QwError error;

    check_string_token("(AB)", plain_bytes, plain_offsets, plain_spans, 2u);
    check_string_token("(A\\102D\\200\\201g)", esc_bytes, esc_offsets,
                       esc_spans, 6u);
    check_string_token("(\\101\\102)", oct_bytes, oct_offsets, oct_spans, 2u);
    check_string_token("(a(b)c)", paren_bytes, paren_offsets, paren_spans, 5u);
    check_string_token("<41 42>", hex_bytes, hex_offsets, hex_spans, 2u);
    check_string_token("<414>", odd_bytes, odd_offsets, odd_spans, 2u);
    check_string_token("(A\r\nB)", crlf_bytes, crlf_offsets, crlf_spans, 3u);
    check_string_token("(A\rB)", cr_bytes, cr_offsets, cr_spans, 3u);
    check_string_token("()", NULL, NULL, NULL, 0u);
    check_string_token("<>", NULL, NULL, NULL, 0u);

    /* Line continuation produces no byte; the later byte keeps its own span. */
    {
        static const uint8_t bytes[] = {'A', 'B'};
        static const uint32_t offsets[] = {1u, 5u};
        static const uint16_t spans[] = {1u, 1u};
        check_string_token("(A\\\r\nB)", bytes, offsets, spans, 2u);
    }
    /* Escaped parentheses and backslash are two raw bytes each. */
    {
        static const uint8_t bytes[] = {'(', ')', '\\'};
        static const uint32_t offsets[] = {1u, 3u, 5u};
        static const uint16_t spans[] = {2u, 2u, 2u};
        check_string_token("(\\(\\)\\\\)", bytes, offsets, spans, 3u);
    }
    /* Octal overflow wraps to a byte; three digits are consumed. */
    {
        static const uint8_t bytes[] = {0x00u, 0xFFu, 0x00u, 0x0Au};
        static const uint32_t offsets[] = {1u, 3u, 7u, 11u};
        static const uint16_t spans[] = {2u, 4u, 4u, 2u};
        check_string_token("(\\0\\377\\400\\n)", bytes, offsets, spans, 4u);
    }

    /* Unterminated literal/hex strings fail with truncated. */
    qw_error_clear(&error);
    CHECK(qw_pdf_source_string_decode(g_arena, (const uint8_t *)"(AB", 3u,
                                       &source, &error) ==
          QW_STATUS_ERR_FORMAT);
    CHECK(error_is(&error, QW_STATUS_ERR_FORMAT,
                   QW_PDF_MAPPING_ERROR_TRUNCATED));
    CHECK(source.count == 0u);
    qw_error_clear(&error);
    CHECK(qw_pdf_source_string_decode(g_arena, (const uint8_t *)"<41", 3u,
                                       &source, &error) ==
          QW_STATUS_ERR_FORMAT);
    CHECK(error_is(&error, QW_STATUS_ERR_FORMAT,
                   QW_PDF_MAPPING_ERROR_TRUNCATED));
    qw_error_clear(&error);
    CHECK(qw_pdf_source_string_decode(g_arena, (const uint8_t *)"(\\", 2u,
                                       &source, &error) ==
          QW_STATUS_ERR_FORMAT);
    CHECK(error_is(&error, QW_STATUS_ERR_FORMAT,
                   QW_PDF_MAPPING_ERROR_TRUNCATED));
    qw_error_clear(&error);
    CHECK(qw_pdf_source_string_decode(g_arena, (const uint8_t *)"A", 1u,
                                       &source, &error) ==
          QW_STATUS_ERR_FORMAT);
    CHECK(error_is(&error, QW_STATUS_ERR_FORMAT,
                   QW_PDF_MAPPING_ERROR_STRING));
    qw_error_clear(&error);
    CHECK(qw_pdf_source_string_decode(g_arena, NULL, 0u, &source, &error) ==
          QW_STATUS_ERR_FORMAT);
    CHECK(qw_pdf_source_string_decode(NULL, (const uint8_t *)"(A)", 3u,
                                       &source, &error) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(qw_pdf_source_string_decode(g_arena, (const uint8_t *)"(A)", 3u,
                                       NULL, &error) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
}

/* ------------------------------------------------------------- CMaps ---- */

static const char qw_mixed_bf[] =
    "begincmap\n"
    "4 begincodespacerange\n"
    "<00> <7F>\n"
    "<8000> <8FFF>\n"
    "<900000> <90FFFF>\n"
    "<91000000> <91FFFFFF>\n"
    "endcodespacerange\n"
    "4 beginbfrange\n"
    "<42> <43> <0042>\n"
    "<44> <46> [<0058> <0059> <005A>]\n"
    "<8003> <8004> <0061>\n"
    "<91000006> <91000007> <D83DDE00>\n"
    "endbfrange\n"
    "8 beginbfchar\n"
    "<41> <0041>\n"
    "<8001> <D83DDE00>\n"
    "<8002> <00660069>\n"
    "<900002> <4E2D>\n"
    "<900003> <D83DDE000041>\n"
    "<91000003> <D83DDE000041>\n"
    "<91000004> <00660069>\n"
    "<91000005> <00E9>\n"
    "endbfchar\n"
    "endcmap\n";

static QwPdfCMap *parse_ok(const char *text, const QwPdfCMapUseResolver *resolver) {
    QwPdfCMap *cmap = NULL;
    QwPdfCMapParseOptions options;
    QwError error;

    memset(&options, 0, sizeof(options));
    options.resolver = resolver;
    qw_error_clear(&error);
    CHECK(qw_pdf_t04_cmap_parse(g_arena, (const uint8_t *)text,
                                strlen(text), &options, &cmap, &error) ==
          QW_STATUS_OK);
    CHECK(cmap != NULL);
    return cmap;
}

static int parse_fail(const char *text, const QwPdfCMapUseResolver *resolver,
                      const char *root_name, int expected_status,
                      const char *expected_code) {
    QwPdfCMap *cmap = NULL;
    QwPdfCMapParseOptions options;
    QwError error;

    memset(&options, 0, sizeof(options));
    options.resolver = resolver;
    options.root_name = root_name;
    qw_error_clear(&error);
    CHECK(qw_pdf_t04_cmap_parse(g_arena, (const uint8_t *)text, strlen(text),
                                &options, &cmap, &error) ==
          expected_status);
    CHECK(cmap == NULL);
    CHECK(error_is(&error, expected_status, expected_code));
    return cmap == NULL;
}

static void check_unicode_lookup(const QwPdfCMap *cmap, uint8_t length,
                                 uint32_t code, const uint32_t *expected,
                                 uint32_t expected_count) {
    uint32_t scalars[QW_PDF_T04_CMAP_MAX_UNICODE_PER_CODE];
    uint32_t count = 0u;
    QwError error;
    int found;

    qw_error_clear(&error);
    found = qw_pdf_cmap_lookup_unicode(cmap, length, code, scalars,
                                       QW_PDF_T04_CMAP_MAX_UNICODE_PER_CODE,
                                       &count, &error);
    if (expected_count == 0u) {
        CHECK(found == 0);
    } else {
        CHECK(found == 1);
        CHECK(count == expected_count);
        if (count == expected_count) {
            if (memcmp(scalars, expected,
                       expected_count * sizeof(uint32_t)) != 0) {
                uint32_t i;
                fprintf(stderr, "lookup len %u code 0x%X: got", length, code);
                for (i = 0u; i < count; i++) {
                    fprintf(stderr, " %X", scalars[i]);
                }
                fprintf(stderr, " expected");
                for (i = 0u; i < expected_count; i++) {
                    fprintf(stderr, " %X", expected[i]);
                }
                fprintf(stderr, "\n");
            }
            CHECK(memcmp(scalars, expected,
                         expected_count * sizeof(uint32_t)) == 0);
        }
    }
}

static void check_next_code(const QwPdfCMap *cmap, const uint8_t *bytes,
                            size_t size, size_t offset, uint32_t expected_code,
                            uint8_t expected_length) {
    uint32_t code = 0u;
    uint8_t length = 0u;
    QwError error;

    qw_error_clear(&error);
    CHECK(qw_pdf_cmap_next_code(cmap, bytes, size, offset, &code, &length,
                                &error) == QW_STATUS_OK);
    CHECK(code == expected_code);
    CHECK(length == expected_length);
}

static void check_cmap_decode(void) {
    QwPdfCMap *mixed = parse_ok(qw_mixed_bf, NULL);
    static const uint8_t mixed_bytes[] = {0x41u, 0x80u, 0x01u, 0x90u, 0x00u,
                                          0x02u, 0x91u, 0x00u, 0x00u, 0x03u};
    static const uint32_t a[] = {0x41u};
    static const uint32_t b[] = {0x42u};
    static const uint32_t c_upper[] = {0x43u};
    static const uint32_t x[] = {0x58u};
    static const uint32_t z[] = {0x5Au};
    static const uint32_t emoji[] = {0x1F600u};
    static const uint32_t emoji1[] = {0x1F601u};
    static const uint32_t fi[] = {0x66u, 0x69u};
    static const uint32_t low_a[] = {0x61u};
    static const uint32_t low_b[] = {0x62u};
    static const uint32_t zhong[] = {0x4E2Du};
    static const uint32_t emoji_a[] = {0x1F600u, 0x41u};
    static const uint32_t eacute[] = {0xE9u};
    QwPdfCMap *invalid_step;
    QwPdfCMap *precedence;
    QwPdfCMap *overlap;
    static const char invalid_step_text[] =
        "begincmap\n1 begincodespacerange\n<0000> <FFFF>\n"
        "endcodespacerange\n1 beginbfrange\n<0010> <0011> <D83DDFFF>\n"
        "endbfrange\nendcmap\n";
    static const char precedence_text[] =
        "begincmap\n1 begincodespacerange\n<0000> <FFFF>\n"
        "endcodespacerange\n2 beginbfrange\n<0001> <0002> <0061>\n"
        "endbfrange\n2 beginbfchar\n<0001> <0042>\n<0001> <0043>\n"
        "endbfchar\nendcmap\n";
    static const char overlap_text[] =
        "begincmap\n2 begincodespacerange\n<00> <FF>\n<0000> <FFFF>\n"
        "endcodespacerange\nendcmap\n";
    static const uint8_t overlap_bytes[] = {0x41u, 0x42u};
    uint32_t scalars[QW_PDF_T04_CMAP_MAX_UNICODE_PER_CODE];
    uint32_t count = 0u;
    QwError error;

    CHECK(mixed != NULL);
    if (mixed == NULL) {
        return;
    }
    CHECK(qw_pdf_cmap_codespace_count(mixed) == 4u);
    CHECK(qw_pdf_cmap_wmode(mixed) == -1);
    check_next_code(mixed, mixed_bytes, sizeof(mixed_bytes), 0u, 0x41u, 1u);
    check_next_code(mixed, mixed_bytes, sizeof(mixed_bytes), 1u, 0x8001u, 2u);
    check_next_code(mixed, mixed_bytes, sizeof(mixed_bytes), 3u, 0x900002u, 3u);
    check_next_code(mixed, mixed_bytes, sizeof(mixed_bytes), 6u, 0x91000003u,
                    4u);
    {
        uint32_t bad_code = 0u;
        uint8_t bad_length = 0u;
        qw_error_clear(&error);
        CHECK(qw_pdf_cmap_next_code(mixed, mixed_bytes, sizeof(mixed_bytes),
                                    10u, &bad_code, &bad_length, &error) ==
              QW_STATUS_ERR_INVALID_ARGUMENT);
    }
    /* Truncated final code and a byte outside every codespace. */
    {
        static const uint8_t truncated2[] = {0x80u};
        static const uint8_t truncated3[] = {0x90u, 0x00u};
        static const uint8_t truncated4[] = {0x91u, 0x00u, 0x00u};
        static const uint8_t outside[] = {0x92u};
        uint32_t code = 0u;
        uint8_t length = 0u;
        qw_error_clear(&error);
        CHECK(qw_pdf_cmap_next_code(mixed, truncated2, 1u, 0u, &code, &length,
                                    &error) == QW_STATUS_ERR_FORMAT);
        CHECK(error_is(&error, QW_STATUS_ERR_FORMAT,
                       QW_PDF_MAPPING_ERROR_TRUNCATED));
        qw_error_clear(&error);
        CHECK(qw_pdf_cmap_next_code(mixed, truncated3, 2u, 0u, &code, &length,
                                    &error) == QW_STATUS_ERR_FORMAT);
        CHECK(error_is(&error, QW_STATUS_ERR_FORMAT,
                       QW_PDF_MAPPING_ERROR_TRUNCATED));
        qw_error_clear(&error);
        CHECK(qw_pdf_cmap_next_code(mixed, truncated4, 3u, 0u, &code, &length,
                                    &error) == QW_STATUS_ERR_FORMAT);
        CHECK(error_is(&error, QW_STATUS_ERR_FORMAT,
                       QW_PDF_MAPPING_ERROR_TRUNCATED));
        qw_error_clear(&error);
        CHECK(qw_pdf_cmap_next_code(mixed, outside, 1u, 0u, &code, &length,
                                    &error) == QW_STATUS_ERR_FORMAT);
        CHECK(error_is(&error, QW_STATUS_ERR_FORMAT,
                       QW_PDF_MAPPING_ERROR_CODESPACE));
    }

    /* bfchar / bfrange: step, array, surrogate pair, multi-codepoint,
     * unmapped and length-sensitive lookup. */
    check_unicode_lookup(mixed, 1u, 0x41u, a, 1u);
    check_unicode_lookup(mixed, 1u, 0x42u, b, 1u);
    check_unicode_lookup(mixed, 1u, 0x43u, c_upper, 1u);
    check_unicode_lookup(mixed, 1u, 0x44u, x, 1u);
    check_unicode_lookup(mixed, 1u, 0x46u, z, 1u);
    check_unicode_lookup(mixed, 1u, 0x47u, NULL, 0u);
    check_unicode_lookup(mixed, 2u, 0x8001u, emoji, 1u);
    check_unicode_lookup(mixed, 2u, 0x8002u, fi, 2u);
    check_unicode_lookup(mixed, 2u, 0x8003u, low_a, 1u);
    check_unicode_lookup(mixed, 2u, 0x8004u, low_b, 1u);
    check_unicode_lookup(mixed, 2u, 0x8005u, NULL, 0u);
    check_unicode_lookup(mixed, 2u, 0x8006u, NULL, 0u);
    check_unicode_lookup(mixed, 3u, 0x900002u, zhong, 1u);
    check_unicode_lookup(mixed, 3u, 0x900003u, emoji_a, 2u);
    check_unicode_lookup(mixed, 4u, 0x91000003u, emoji_a, 2u);
    check_unicode_lookup(mixed, 4u, 0x91000004u, fi, 2u);
    check_unicode_lookup(mixed, 4u, 0x91000005u, eacute, 1u);
    check_unicode_lookup(mixed, 4u, 0x91000006u, emoji, 1u);
    check_unicode_lookup(mixed, 4u, 0x91000007u, emoji1, 1u);
    /* The same numeric code at another length must not match. */
    check_unicode_lookup(mixed, 1u, 0x01u, NULL, 0u);
    check_unicode_lookup(mixed, 2u, 0x0041u, NULL, 0u);

    /* bfrange increment that leaves the surrogate range is an error, not
     * guessed text. */
    invalid_step = parse_ok(invalid_step_text, NULL);
    CHECK(invalid_step != NULL);
    if (invalid_step != NULL) {
        qw_error_clear(&error);
        CHECK(qw_pdf_cmap_lookup_unicode(invalid_step, 2u, 0x10u, scalars,
                                         QW_PDF_T04_CMAP_MAX_UNICODE_PER_CODE,
                                         &count, &error) == 1);
        CHECK(count == 1u && scalars[0] == 0x1F7FFu);
        CHECK(qw_pdf_cmap_lookup_unicode(invalid_step, 2u, 0x11u, scalars,
                                         QW_PDF_T04_CMAP_MAX_UNICODE_PER_CODE,
                                         &count, &error) ==
              QW_STATUS_ERR_FORMAT);
        CHECK(error_is(&error, QW_STATUS_ERR_FORMAT,
                       QW_PDF_MAPPING_ERROR_INVALID_UNICODE));
    }
    /* bfchar entries win over ranges; later entries win over earlier ones. */
    precedence = parse_ok(precedence_text, NULL);
    CHECK(precedence != NULL);
    if (precedence != NULL) {
        static const uint32_t c[] = {0x43u};
        static const uint32_t low_x[] = {0x62u};
        check_unicode_lookup(precedence, 2u, 0x0001u, c, 1u);
        check_unicode_lookup(precedence, 2u, 0x0002u, low_x, 1u);
    }
    /* Overlapping codespaces: the shortest matching length wins. */
    overlap = parse_ok(overlap_text, NULL);
    CHECK(overlap != NULL);
    if (overlap != NULL) {
        uint32_t code = 0u;
        uint8_t length = 0u;
        QwError next_error;
        qw_error_clear(&next_error);
        CHECK(qw_pdf_cmap_next_code(overlap, overlap_bytes, 2u, 0u, &code,
                                    &length, &next_error) == QW_STATUS_OK);
        CHECK(code == 0x41u && length == 1u);
    }

    CHECK(qw_pdf_cmap_wmode(NULL) == -1);
    CHECK(qw_pdf_cmap_codespace_count(NULL) == 0u);
    CHECK(qw_pdf_cmap_codespace(NULL, 0u) == NULL);
    CHECK(qw_pdf_cmap_codespace(mixed, 99u) == NULL);
    CHECK(qw_pdf_cmap_lookup_cid(NULL, 2u, 1u, &count) == 0);
}

static void check_cmap_cid(void) {
    static const char text[] =
        "begincmap\n"
        "3 begincodespacerange\n<41> <5A>\n<8000> <8FFF>\n<900000> <90FFFF>\n"
        "endcodespacerange\n"
        "2 begincidrange\n<41> <43> 16\n<8001> <8004> 32\nendcidrange\n"
        "2 begincidchar\n<8006> 153\n<900002> 64\nendcidchar\n"
        "endcmap\n";
    QwPdfCMap *cmap = parse_ok(text, NULL);
    QwPdfCMap *identity = NULL;
    QwPdfCMap *vertical = NULL;
    uint32_t cid = 0u;
    QwError error;

    CHECK(cmap != NULL);
    if (cmap != NULL) {
        CHECK(qw_pdf_cmap_lookup_cid(cmap, 1u, 0x41u, &cid) == 1 &&
              cid == 16u);
        CHECK(qw_pdf_cmap_lookup_cid(cmap, 1u, 0x43u, &cid) == 1 &&
              cid == 18u);
        CHECK(qw_pdf_cmap_lookup_cid(cmap, 1u, 0x44u, &cid) == 0);
        CHECK(qw_pdf_cmap_lookup_cid(cmap, 2u, 0x8001u, &cid) == 1 &&
              cid == 32u);
        CHECK(qw_pdf_cmap_lookup_cid(cmap, 2u, 0x8004u, &cid) == 1 &&
              cid == 35u);
        CHECK(qw_pdf_cmap_lookup_cid(cmap, 2u, 0x8006u, &cid) == 1 &&
              cid == 153u);
        CHECK(qw_pdf_cmap_lookup_cid(cmap, 2u, 0x8005u, &cid) == 0);
        CHECK(qw_pdf_cmap_lookup_cid(cmap, 3u, 0x900002u, &cid) == 1 &&
              cid == 64u);
    }
    qw_error_clear(&error);
    CHECK(qw_pdf_cmap_create_identity(g_arena, 0, &identity, &error) ==
          QW_STATUS_OK);
    CHECK(identity != NULL);
    if (identity != NULL) {
        CHECK(qw_pdf_cmap_wmode(identity) == 0);
        CHECK(qw_pdf_cmap_codespace_count(identity) == 1u);
        CHECK(qw_pdf_cmap_codespace(identity, 0u) != NULL &&
              qw_pdf_cmap_codespace(identity, 0u)->length == 2u);
        CHECK(qw_pdf_cmap_lookup_cid(identity, 2u, 0x1234u, &cid) == 1 &&
              cid == 0x1234u);
        CHECK(qw_pdf_cmap_lookup_cid(identity, 1u, 0x41u, &cid) == 0);
        {
            uint32_t out_scalars[1];
            uint32_t count = 0u;
            QwError lookup_error;
            qw_error_clear(&lookup_error);
            CHECK(qw_pdf_cmap_lookup_unicode(identity, 2u, 1u, out_scalars, 1u,
                                             &count, &lookup_error) == 0);
        }
    }
    qw_error_clear(&error);
    CHECK(qw_pdf_cmap_create_identity(g_arena, 1, &vertical, &error) ==
          QW_STATUS_OK);
    CHECK(vertical != NULL && qw_pdf_cmap_wmode(vertical) == 1);
}

/* usecmap resolver for API tests. */
typedef struct UseEntry {
    const char *name;
    const char *text;
    const void *identity;
} UseEntry;

typedef struct UseContext {
    const UseEntry *entries;
    size_t count;
} UseContext;

static int use_resolve(void *context, const char *name, const uint8_t **out_data,
                       size_t *out_size, const void **out_identity) {
    UseContext *ctx = (UseContext *)context;
    size_t index;
    for (index = 0u; index < ctx->count; index++) {
        if (strcmp(ctx->entries[index].name, name) == 0) {
            *out_data = (const uint8_t *)ctx->entries[index].text;
            *out_size = strlen(ctx->entries[index].text);
            *out_identity = ctx->entries[index].identity;
            return 1;
        }
    }
    return 0;
}

static void check_usecmap(void) {
    static const char child_text[] =
        "/Identity-H usecmap\n"
        "begincmap\n/CMapName /Child def\n"
        "1 begincidchar\n<0005> 32\nendcidchar\n"
        "endcmap\n";
    static const char mid_text[] =
        "/Identity-H usecmap\n"
        "begincmap\n/CMapName /Mid def\n"
        "1 begincidchar\n<0003> 77\nendcidchar\n"
        "endcmap\n";
    static const char top_text[] =
        "/Mid usecmap\n"
        "begincmap\n/CMapName /Top def\n"
        "1 begincidchar\n<0001> 11\nendcidchar\n"
        "endcmap\n";
    static const char cycle_a[] =
        "/B usecmap\nbegincmap\n/CMapName /A def\n"
        "1 begincidchar\n<0001> 17\nendcidchar\nendcmap\n";
    static const char cycle_b[] =
        "/A usecmap\nbegincmap\n/CMapName /B def\n"
        "1 begincidchar\n<0002> 34\nendcidchar\nendcmap\n";
    static const char self_cycle[] =
        "/Self usecmap\nbegincmap\n/CMapName /Self def\nendcmap\n";
    static const char unsupported[] =
        "/Adobe-Japan1-4 usecmap\nbegincmap\nendcmap\n";
    static const char hop_to_c1[] = "/C1 usecmap\nbegincmap\nendcmap\n";
    static const char c1_to_c2[] =
        "/C2 usecmap\nbegincmap\n/CMapName /C1 def\nendcmap\n";
    static const char c2_to_c3[] =
        "/C3 usecmap\nbegincmap\n/CMapName /C2 def\nendcmap\n";
    static const char c3_to_c4[] =
        "/C4 usecmap\nbegincmap\n/CMapName /C3 def\nendcmap\n";
    static const char c4_to_c5[] =
        "/C5 usecmap\nbegincmap\n/CMapName /C4 def\nendcmap\n";
    static const char c5_to_c6[] =
        "/C6 usecmap\nbegincmap\n/CMapName /C5 def\nendcmap\n";
    static const char c6_to_c7[] =
        "/C7 usecmap\nbegincmap\n/CMapName /C6 def\nendcmap\n";
    static const char c7_identity[] =
        "/Identity-H usecmap\nbegincmap\n/CMapName /C7 def\nendcmap\n";
    static const char c8_identity[] =
        "/Identity-H usecmap\nbegincmap\n/CMapName /C8 def\nendcmap\n";
    static const char c7_to_c8[] =
        "/C8 usecmap\nbegincmap\n/CMapName /C7 def\nendcmap\n";
    static const UseEntry entries[] = {
        {"Child", child_text, (const void *)1},
        {"Mid", mid_text, (const void *)2},
        {"Top", top_text, (const void *)3},
        {"A", cycle_a, (const void *)4},
        {"B", cycle_b, (const void *)5},
        {"Self", self_cycle, (const void *)6},
        {"C1", c1_to_c2, (const void *)7},
        {"C2", c2_to_c3, (const void *)8},
        {"C3", c3_to_c4, (const void *)9},
        {"C4", c4_to_c5, (const void *)10},
        {"C5", c5_to_c6, (const void *)11},
        {"C6", c6_to_c7, (const void *)12},
        {"C7", c7_identity, (const void *)13},
        {"C8", c8_identity, (const void *)14},
    };
    UseContext context;
    QwPdfCMapUseResolver resolver;
    QwPdfCMap *cmap;
    QwPdfCMapParseOptions options;
    QwError error;
    uint32_t cid = 0u;

    context.entries = entries;
    context.count = sizeof(entries) / sizeof(entries[0]);
    memset(&resolver, 0, sizeof(resolver));
    resolver.context = &context;
    resolver.resolve = use_resolve;

    cmap = parse_ok(child_text, &resolver);
    CHECK(cmap != NULL);
    if (cmap != NULL) {
        static const uint8_t bytes[] = {0x00u, 0x05u, 0x00u, 0x06u};
        uint32_t code = 0u;
        uint8_t length = 0u;
        CHECK(qw_pdf_cmap_wmode(cmap) == 0);
        CHECK(qw_pdf_cmap_codespace_count(cmap) == 1u);
        qw_error_clear(&error);
        CHECK(qw_pdf_cmap_next_code(cmap, bytes, sizeof(bytes), 0u, &code,
                                    &length, &error) == QW_STATUS_OK);
        CHECK(code == 5u && length == 2u);
        CHECK(qw_pdf_cmap_lookup_cid(cmap, 2u, 5u, &cid) == 1 && cid == 32u);
        CHECK(qw_pdf_cmap_lookup_cid(cmap, 2u, 6u, &cid) == 1 && cid == 6u);
    }
    /* Chain: Top -> Mid -> Identity-H; child mappings override the base. */
    cmap = parse_ok(top_text, &resolver);
    CHECK(cmap != NULL);
    if (cmap != NULL) {
        CHECK(qw_pdf_cmap_lookup_cid(cmap, 2u, 1u, &cid) == 1 && cid == 11u);
        CHECK(qw_pdf_cmap_lookup_cid(cmap, 2u, 3u, &cid) == 1 && cid == 77u);
        CHECK(qw_pdf_cmap_lookup_cid(cmap, 2u, 4u, &cid) == 1 && cid == 4u);
    }
    /* Identity-V inherited through usecmap sets vertical WMode. */
    {
        static const char vertical_child[] =
            "/Identity-V usecmap\nbegincmap\nendcmap\n";
        UseContext vertical_context;
        QwPdfCMapUseResolver vertical_resolver;
        QwPdfCMapParseOptions vertical_options;
        QwPdfCMap *vertical_cmap = NULL;
        memset(&vertical_resolver, 0, sizeof(vertical_resolver));
        vertical_resolver.context = &vertical_context;
        vertical_resolver.resolve = use_resolve;
        memset(&vertical_options, 0, sizeof(vertical_options));
        vertical_options.resolver = &vertical_resolver;
        qw_error_clear(&error);
        CHECK(qw_pdf_t04_cmap_parse(g_arena,
                                    (const uint8_t *)vertical_child,
                                    strlen(vertical_child), &vertical_options,
                                    &vertical_cmap, &error) == QW_STATUS_OK);
        CHECK(vertical_cmap != NULL &&
              qw_pdf_cmap_wmode(vertical_cmap) == 1);
    }
    /* Cycles and self references. */
    parse_fail(cycle_a, &resolver, "A", QW_STATUS_ERR_FORMAT,
               QW_PDF_MAPPING_ERROR_CMAP_CYCLE);
    parse_fail(self_cycle, &resolver, "Self", QW_STATUS_ERR_FORMAT,
               QW_PDF_MAPPING_ERROR_CMAP_CYCLE);
    /* Unsupported predefined CJK base CMap. */
    parse_fail(unsupported, &resolver, "Jp", QW_STATUS_ERR_UNSUPPORTED,
               QW_PDF_MAPPING_ERROR_UNSUPPORTED_BASE_CMAP);
    /* Depth: C0 -> C1..C7 -> Identity-H (8 hops) is accepted; adding C8
     * makes 9 hops and must fail with cmap_depth. */
    {
        QwPdfCMapParseOptions depth_options;
        QwPdfCMap *depth_cmap = NULL;
        memset(&depth_options, 0, sizeof(depth_options));
        depth_options.resolver = &resolver;
        depth_options.root_name = "C0";
        qw_error_clear(&error);
        CHECK(qw_pdf_t04_cmap_parse(g_arena, (const uint8_t *)hop_to_c1,
                                    strlen(hop_to_c1), &depth_options,
                                    &depth_cmap, &error) == QW_STATUS_OK);
        CHECK(depth_cmap != NULL);
        /* C7 now points to C8, so C0 -> C1..C8 -> Identity-H = 9 hops. */
        {
            static const UseEntry deep_entries[] = {
                {"C1", c1_to_c2, (const void *)40},
                {"C2", c2_to_c3, (const void *)41},
                {"C3", c3_to_c4, (const void *)42},
                {"C4", c4_to_c5, (const void *)43},
                {"C5", c5_to_c6, (const void *)44},
                {"C6", c6_to_c7, (const void *)45},
                {"C7", c7_to_c8, (const void *)46},
                {"C8", c8_identity, (const void *)47},
            };
            UseContext deep_context;
            QwPdfCMapUseResolver deep_resolver;
            deep_context.entries = deep_entries;
            deep_context.count =
                sizeof(deep_entries) / sizeof(deep_entries[0]);
            memset(&deep_resolver, 0, sizeof(deep_resolver));
            deep_resolver.context = &deep_context;
            deep_resolver.resolve = use_resolve;
            memset(&depth_options, 0, sizeof(depth_options));
            depth_options.resolver = &deep_resolver;
            depth_options.root_name = "C0";
            qw_error_clear(&error);
            depth_cmap = NULL;
            CHECK(qw_pdf_t04_cmap_parse(g_arena, (const uint8_t *)hop_to_c1,
                                        strlen(hop_to_c1), &depth_options,
                                        &depth_cmap, &error) ==
                  QW_STATUS_ERR_RESOURCE_LIMIT);
            CHECK(error_is(&error, QW_STATUS_ERR_RESOURCE_LIMIT,
                           QW_PDF_MAPPING_ERROR_CMAP_DEPTH));
        }
        /* Custom smaller limit: the 8-hop chain fails at depth 4. */
        depth_options = (QwPdfCMapParseOptions){0};
        depth_options.resolver = &resolver;
        depth_options.root_name = "C0";
        depth_options.max_use_depth = 3u;
        qw_error_clear(&error);
        depth_cmap = NULL;
        CHECK(qw_pdf_t04_cmap_parse(g_arena, (const uint8_t *)hop_to_c1,
                                    strlen(hop_to_c1), &depth_options,
                                    &depth_cmap, &error) ==
              QW_STATUS_ERR_RESOURCE_LIMIT);
        CHECK(error_is(&error, QW_STATUS_ERR_RESOURCE_LIMIT,
                       QW_PDF_MAPPING_ERROR_CMAP_DEPTH));
    }
    /* Resolver not provided for a non-builtin base. */
    memset(&options, 0, sizeof(options));
    qw_error_clear(&error);
    cmap = NULL;
    CHECK(qw_pdf_t04_cmap_parse(g_arena, (const uint8_t *)"/SomeBase usecmap\nbegincmap\nendcmap\n",
                                strlen("/SomeBase usecmap\nbegincmap\nendcmap\n"),
                                &options, &cmap, &error) ==
          QW_STATUS_ERR_UNSUPPORTED);
    CHECK(error_is(&error, QW_STATUS_ERR_UNSUPPORTED,
                   QW_PDF_MAPPING_ERROR_UNSUPPORTED_BASE_CMAP));
}

static void check_cmap_malformed(void) {
    QwPdfCMap *cmap = NULL;
    QwPdfCMapParseOptions options;
    QwError error;
    uint32_t junk_state = 0x12345678u;
    uint8_t junk[64];
    int iteration;

    memset(&options, 0, sizeof(options));
    parse_fail("begincmap\n1 beginbfrange\n<0005> <0002> <0061>\n"
               "endbfrange\nendcmap\n", NULL, NULL, QW_STATUS_ERR_FORMAT,
               QW_PDF_MAPPING_ERROR_CMAP_FORMAT);
    parse_fail("begincmap\n1 beginbfrange\n<0000> <FFFFFFFF> <0041>\n"
               "endbfrange\nendcmap\n", NULL, NULL, QW_STATUS_ERR_FORMAT,
               QW_PDF_MAPPING_ERROR_CMAP_FORMAT);
    parse_fail("begincmap\n1 beginbfrange\n<0000> <0002> [<0041> <0042>]\n"
               "endbfrange\nendcmap\n", NULL, NULL, QW_STATUS_ERR_FORMAT,
               QW_PDF_MAPPING_ERROR_CMAP_FORMAT);
    parse_fail("begincmap\n1 beginbfrange\n<0000> <0000> [<0041> <0042>]\n"
               "endbfrange\nendcmap\n", NULL, NULL, QW_STATUS_ERR_FORMAT,
               QW_PDF_MAPPING_ERROR_CMAP_FORMAT);
    parse_fail("begincmap\n1 beginbfchar\n<0001> <D800>\nendbfchar\n"
               "endcmap\n", NULL, NULL, QW_STATUS_ERR_FORMAT,
               QW_PDF_MAPPING_ERROR_INVALID_UNICODE);
    parse_fail("begincmap\n1 beginbfchar\n<0001> <DC00>\nendbfchar\n"
               "endcmap\n", NULL, NULL, QW_STATUS_ERR_FORMAT,
               QW_PDF_MAPPING_ERROR_INVALID_UNICODE);
    parse_fail("begincmap\n1 beginbfchar\n<0001> <0>\nendbfchar\nendcmap\n",
               NULL, NULL, QW_STATUS_ERR_FORMAT,
               QW_PDF_MAPPING_ERROR_INVALID_UNICODE);
    parse_fail("begincmap\n1 beginbfchar\n<0001> <0041>\n", NULL, NULL,
               QW_STATUS_ERR_FORMAT, QW_PDF_MAPPING_ERROR_TRUNCATED);
    parse_fail("begincmap\n1 begincodespacerange\n<0000> <FFFF>\n", NULL, NULL,
               QW_STATUS_ERR_FORMAT, QW_PDF_MAPPING_ERROR_TRUNCATED);
    parse_fail("begincmap\n1 beginbfchar\n<0001> hello\nendbfchar\nendcmap\n",
               NULL, NULL, QW_STATUS_ERR_FORMAT,
               QW_PDF_MAPPING_ERROR_CMAP_FORMAT);
    parse_fail("begincmap\n1 beginbfrange\n<0000> <FFFF> [<0041>]\n"
               "endbfrange\nendcmap\n", NULL, NULL, QW_STATUS_ERR_FORMAT,
               QW_PDF_MAPPING_ERROR_CMAP_FORMAT);
    parse_fail("begincmap\n1 begincidrange\n<0000> <FFFF> 65535\n"
               "endcidrange\nendcmap\n", NULL, NULL, QW_STATUS_ERR_FORMAT,
               QW_PDF_MAPPING_ERROR_CMAP_FORMAT);
    parse_fail("begincmap\n1 begincodespacerange\n<00> <0000>\n"
               "endcodespacerange\nendcmap\n", NULL, NULL,
               QW_STATUS_ERR_FORMAT, QW_PDF_MAPPING_ERROR_CMAP_FORMAT);
    /* Bad arguments. */
    qw_error_clear(&error);
    CHECK(qw_pdf_t04_cmap_parse(NULL, (const uint8_t *)"x", 1u, &options,
                                &cmap, &error) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(qw_pdf_t04_cmap_parse(g_arena, NULL, 0u, &options, NULL, &error) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    qw_error_clear(&error);
    CHECK(qw_pdf_t04_cmap_parse(g_arena, NULL, 0u, &options, &cmap, &error) ==
          QW_STATUS_OK);
    CHECK(cmap != NULL);
    if (cmap != NULL) {
        CHECK(qw_pdf_cmap_codespace_count(cmap) == 0u);
        CHECK(qw_pdf_cmap_wmode(cmap) == -1);
    }
    /* Deterministic random bytes never crash; only OK or FORMAT is allowed. */
    for (iteration = 0; iteration < 256; iteration++) {
        size_t length;
        size_t index;
        junk_state = junk_state * 1664525u + 1013904223u;
        length = (size_t)(junk_state % (uint32_t)sizeof(junk));
        for (index = 0u; index < length; index++) {
            junk_state = junk_state * 1664525u + 1013904223u;
            junk[index] = (uint8_t)(junk_state >> 24);
        }
        {
            QwPdfCMap *junk_cmap = NULL;
            QwError junk_error;
            int status;
            qw_error_clear(&junk_error);
            status = qw_pdf_t04_cmap_parse(g_arena, junk, length, &options,
                                           &junk_cmap, &junk_error);
            CHECK(status == QW_STATUS_OK || status == QW_STATUS_ERR_FORMAT);
            if (status == QW_STATUS_OK) {
                uint32_t code = 0u;
                uint8_t code_length = 0u;
                uint32_t cid = 0u;
                uint32_t scalars[4];
                uint32_t count = 0u;
                QwError lookup_error;
                qw_error_clear(&lookup_error);
                (void)qw_pdf_cmap_next_code(junk_cmap, junk, length, 0u, &code,
                                            &code_length, &lookup_error);
                (void)qw_pdf_cmap_lookup_cid(junk_cmap, 2u, 1u, &cid);
                (void)qw_pdf_cmap_lookup_unicode(junk_cmap, 2u, 1u, scalars,
                                                 4u, &count, &lookup_error);
            } else {
                CHECK(junk_cmap == NULL);
            }
        }
    }
}

int main(void) {
    g_arena = qw_arena_create(65536u);
    if (g_arena == NULL) {
        fprintf(stderr, "FAIL: cannot create test arena\n");
        return 1;
    }
    check_tables();
    check_strings();
    check_cmap_decode();
    check_cmap_cid();
    check_usecmap();
    check_cmap_malformed();
    qw_arena_destroy(g_arena);
    if (g_failures != 0) {
        fprintf(stderr, "%d pdf mapping check(s) failed\n", g_failures);
        return 1;
    }
    puts("quirewise_pdf_mapping: all checks passed");
    return 0;
}
