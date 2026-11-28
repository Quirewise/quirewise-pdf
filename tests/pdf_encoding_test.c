/*
 * Tests for the private PDF text-encoding contract (pdf_encoding.h):
 * simple-font encodings and /Differences, Adobe glyph names, PDFDocEncoding
 * and BOM-tagged Unicode strings, and ToUnicode CMap parsing/decoding.
 *
 * Plain C, no fixture files: every input is a byte literal in this file.
 */

#include <stdio.h>
#include <string.h>

#include "../src/pdf_encoding.h"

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

static void expect_bytes(const QwBuffer *buffer, const char *expected,
                         size_t expected_size) {
    CHECK(buffer->size == expected_size);
    if (buffer->size == expected_size && expected_size > 0u) {
        CHECK(memcmp(buffer->data, expected, expected_size) == 0);
    }
}

#define EXPECT_LITERAL(buffer, literal) \
    expect_bytes((buffer), (literal), sizeof(literal) - 1u)

static QwPdfEncoding *create_encoding(const char *base_name, int first_code,
                                      const char *const *glyph_names,
                                      size_t glyph_count) {
    QwPdfEncoding *encoding = NULL;

    CHECK(qw_pdf_encoding_create(g_arena, base_name, first_code, glyph_names,
                                 glyph_count, &encoding) == QW_STATUS_OK);
    CHECK(encoding != NULL);
    return encoding;
}

static void check_encoding_decode(const QwPdfEncoding *encoding,
                                  const uint8_t *bytes, size_t size,
                                  const char *expected, size_t expected_size) {
    QwBuffer out;

    qw_buffer_init(&out);
    CHECK(qw_pdf_encoding_decode(encoding, bytes, size, &out) == QW_STATUS_OK);
    expect_bytes(&out, expected, expected_size);
    qw_buffer_free(&out);
}

#define CHECK_ENCODING_DECODE(encoding, bytes, expected)                      \
    check_encoding_decode((encoding), (bytes), sizeof(bytes), (expected),     \
                          sizeof(expected) - 1u)

static void check_glyph(const char *name, size_t length, const char *expected,
                        size_t expected_size) {
    QwBuffer out;

    qw_buffer_init(&out);
    CHECK(qw_pdf_glyph_to_utf8(name, length, &out) == QW_STATUS_OK);
    expect_bytes(&out, expected, expected_size);
    qw_buffer_free(&out);
}

#define CHECK_GLYPH(name_literal, expected_literal)                           \
    check_glyph((name_literal), sizeof(name_literal) - 1u, (expected_literal), \
                sizeof(expected_literal) - 1u)

static QwPdfCMap *parse_cmap(const char *text) {
    QwPdfCMap *cmap = NULL;

    CHECK(qw_pdf_cmap_parse(g_arena, (const uint8_t *)text, strlen(text),
                            &cmap) == QW_STATUS_OK);
    CHECK(cmap != NULL);
    return cmap;
}

static void check_cmap_decode(const QwPdfCMap *cmap, const uint8_t *bytes,
                              size_t size, const char *expected,
                              size_t expected_size) {
    QwBuffer out;

    qw_buffer_init(&out);
    CHECK(qw_pdf_cmap_decode(cmap, bytes, size, &out) == QW_STATUS_OK);
    expect_bytes(&out, expected, expected_size);
    qw_buffer_free(&out);
}

#define CHECK_CMAP_DECODE(cmap, bytes, expected)                              \
    check_cmap_decode((cmap), (bytes), sizeof(bytes), (expected),             \
                      sizeof(expected) - 1u)

static void check_pdfdoc_decode(const uint8_t *data, size_t size,
                                const char *expected, size_t expected_size) {
    QwBuffer out;

    qw_buffer_init(&out);
    CHECK(qw_pdf_decode_pdfdoc(data, size, &out) == QW_STATUS_OK);
    expect_bytes(&out, expected, expected_size);
    qw_buffer_free(&out);
}

#define CHECK_PDFDOC(bytes, expected)                                         \
    check_pdfdoc_decode((bytes), sizeof(bytes), (expected),                   \
                        sizeof(expected) - 1u)

/* ------------------------------------------------------- argument checks -- */

static void check_arguments(void) {
    QwPdfEncoding *encoding = create_encoding(NULL, 0, NULL, 0);
    QwPdfCMap *cmap = NULL;
    QwBuffer out;
    static const uint8_t bytes[] = {0x41u};
    static const char *const differences[] = {"eacute"};
    QwPdfCMap *empty_cmap = NULL;

    CHECK(qw_pdf_encoding_create(NULL, NULL, 0, NULL, 0, &encoding) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(qw_pdf_encoding_create(g_arena, NULL, 0, NULL, 0, NULL) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(qw_pdf_encoding_create(g_arena, NULL, 0, NULL, 1, &encoding) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(qw_pdf_encoding_decode(NULL, bytes, sizeof(bytes), &out) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(qw_pdf_encoding_decode(encoding, NULL, 1u, &out) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(qw_pdf_encoding_decode(encoding, bytes, sizeof(bytes), NULL) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(qw_pdf_glyph_to_utf8(NULL, 0u, &out) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(qw_pdf_glyph_to_utf8("A", 1u, NULL) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(qw_pdf_decode_pdfdoc(NULL, 1u, &out) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(qw_pdf_decode_pdfdoc(bytes, sizeof(bytes), NULL) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(qw_pdf_cmap_parse(NULL, bytes, sizeof(bytes), &cmap) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(qw_pdf_cmap_parse(g_arena, bytes, sizeof(bytes), NULL) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(qw_pdf_cmap_parse(g_arena, NULL, 1u, &cmap) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(qw_pdf_cmap_code_length(NULL) == 2u);

    /* Empty input is not an error: it yields an empty encoding/CMap. */
    qw_buffer_init(&out);
    CHECK(qw_pdf_encoding_decode(encoding, NULL, 0u, &out) == QW_STATUS_OK);
    CHECK(out.size == 0u);
    qw_buffer_free(&out);
    qw_buffer_init(&out);
    CHECK(qw_pdf_decode_pdfdoc(NULL, 0u, &out) == QW_STATUS_OK);
    CHECK(out.size == 0u);
    qw_buffer_free(&out);

    CHECK(qw_pdf_cmap_parse(g_arena, NULL, 0u, &empty_cmap) == QW_STATUS_OK);
    CHECK(empty_cmap != NULL);
    CHECK(qw_pdf_cmap_code_length(empty_cmap) == 2u);
    qw_buffer_init(&out);
    CHECK(qw_pdf_cmap_decode(empty_cmap, NULL, 0u, &out) == QW_STATUS_OK);
    CHECK(out.size == 0u);
    qw_buffer_free(&out);
    CHECK(qw_pdf_cmap_decode(NULL, bytes, sizeof(bytes), &out) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(qw_pdf_cmap_decode(empty_cmap, NULL, 1u, &out) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(qw_pdf_cmap_decode(empty_cmap, bytes, sizeof(bytes), NULL) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);

    /* A malformed differences array (names missing) is rejected. */
    CHECK(qw_pdf_encoding_create(g_arena, "WinAnsiEncoding", 65, NULL, 1,
                                 &encoding) == QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(qw_pdf_encoding_create(g_arena, "WinAnsiEncoding", 65, differences, 0,
                                 &encoding) == QW_STATUS_OK);
}

/* ------------------------------------------------------------- WinAnsi --- */

static void check_winansi(void) {
    static const uint8_t bytes[] = {0x00u, 0x01u, 0x1Fu, 0x41u,
                                    0x80u, 0x82u, 0x83u, 0x84u,
                                    0x85u, 0x91u, 0x92u, 0x93u,
                                    0x94u, 0x96u, 0x97u, 0x9Fu,
                                    0xE9u, 0x81u};
    QwPdfEncoding *encoding = create_encoding("WinAnsiEncoding", 0, NULL, 0);
    QwPdfEncoding *default_encoding = create_encoding(NULL, 0, NULL, 0);
    QwPdfEncoding *unknown_encoding =
        create_encoding("NoSuchEncoding", 0, NULL, 0);
    static const uint8_t euro[] = {0x80u};

    /* ASCII/controls are Latin-1; the 0x80..0x9F range carries the Windows
     * specials; 0x81 is undefined in CP1252 and falls back to Latin-1. */
    CHECK_ENCODING_DECODE(encoding, bytes,
                          "\x00\x01\x1F"
                          "A"
                          "\xE2\x82\xAC" /* 0x80 euro */
                          "\xE2\x80\x9A" /* 0x82 quotesinglbase */
                          "\xC6\x92"     /* 0x83 florin */
                          "\xE2\x80\x9E" /* 0x84 quotedblbase */
                          "\xE2\x80\xA6" /* 0x85 ellipsis */
                          "\xE2\x80\x98" /* 0x91 quoteleft */
                          "\xE2\x80\x99" /* 0x92 quoteright */
                          "\xE2\x80\x9C" /* 0x93 quotedblleft */
                          "\xE2\x80\x9D" /* 0x94 quotedblright */
                          "\xE2\x80\x93" /* 0x96 endash */
                          "\xE2\x80\x94" /* 0x97 emdash */
                          "\xC5\xB8"     /* 0x9F Ydieresis */
                          "\xC3\xA9"     /* 0xE9 eacute */
                          "\xC2\x81");   /* fallback */
    CHECK_ENCODING_DECODE(default_encoding, euro, "\xE2\x82\xAC");
    CHECK_ENCODING_DECODE(unknown_encoding, euro, "\xE2\x82\xAC");
}

/* ----------------------------------------------------------- MacRoman --- */

static void check_macroman(void) {
    static const uint8_t bytes[] = {0x41u, 0x8Eu, 0x8Au, 0xA5u, 0xDBu, 0xC9u};
    QwPdfEncoding *encoding = create_encoding("MacRomanEncoding", 0, NULL, 0);

    CHECK_ENCODING_DECODE(encoding, bytes,
                          "A"
                          "\xC3\xA9"     /* 0x8E eacute */
                          "\xC3\xA4"     /* 0x8A adieresis */
                          "\xE2\x80\xA2" /* 0xA5 bullet */
                          "\xE2\x82\xAC" /* 0xDB euro */
                          "\xE2\x80\xA6"); /* 0xC9 ellipsis */
}

/* ------------------------------------------------------- StandardEncoding -- */

static void check_standard(void) {
    static const uint8_t bytes[] = {0x27u, 0x60u, 0xE1u, 0xB7u,
                                    0x41u, 0xA0u, 0xFBu};
    QwPdfEncoding *encoding = create_encoding("StandardEncoding", 0, NULL, 0);

    CHECK_ENCODING_DECODE(encoding, bytes,
                          "\xE2\x80\x99" /* 0x27 quoteright */
                          "\xE2\x80\x98" /* 0x60 quoteleft */
                          "\xC3\x86"     /* 0xE1 AE */
                          "\xE2\x80\xA2" /* 0xB7 bullet */
                          "A"
                          "\xC2\xA0" /* unmapped code falls back to Latin-1 */
                          "\xC3\x9F"); /* 0xFB germandbls */
}

/* ----------------------------------------------------------- Differences -- */

static void check_differences(void) {
    static const char *const differences[] = {NULL, "Aacute", "eacute"};
    static const uint8_t bytes[] = {65u, 66u, 67u, 68u};
    QwPdfEncoding *encoding =
        create_encoding("WinAnsiEncoding", 65, differences, 3);
    static const char *const skip_names[] = {"", "zzz", "notaglyph"};
    QwPdfEncoding *skip_encoding =
        create_encoding("WinAnsiEncoding", 65, skip_names, 3);
    static const char *const negative_names[] = {"Aacute", "eacute"};
    QwPdfEncoding *negative_encoding =
        create_encoding("WinAnsiEncoding", -2, negative_names, 2);
    static const char *const high_names[] = {"Aacute", "eacute"};
    QwPdfEncoding *high_encoding =
        create_encoding("WinAnsiEncoding", 254, high_names, 2);
    static const char *const high_byte_names[] = {"eacute"};
    QwPdfEncoding *override_encoding =
        create_encoding("WinAnsiEncoding", 0x80, high_byte_names, 1);
    static const char *const cjk_names[] = {"uni4E2D"};
    QwPdfEncoding *cjk_encoding =
        create_encoding("WinAnsiEncoding", 65, cjk_names, 1);
    static const uint8_t high_bytes[] = {254u, 255u, 65u};
    static const uint8_t euro_code[] = {0x80u};
    static const uint8_t letter_a[] = {65u};

    /* [NULL, "Aacute", "eacute"] at first_code 65: A, Á, é, then base D. */
    CHECK_ENCODING_DECODE(encoding, bytes,
                          "A"
                          "\xC3\x81"
                          "\xC3\xA9"
                          "D");
    /* Empty and unknown glyph names leave the base mapping alone. */
    CHECK_ENCODING_DECODE(skip_encoding, bytes, "ABCD");
    /* Codes outside 0..255 are ignored rather than rejected. */
    CHECK_ENCODING_DECODE(negative_encoding, bytes, "ABCD");
    CHECK_ENCODING_DECODE(high_encoding, high_bytes,
                          "\xC3\x81" "\xC3\xA9" "A");
    /* A difference may override the encoding-specific upper range too. */
    CHECK_ENCODING_DECODE(override_encoding, euro_code, "\xC3\xA9");
    CHECK_ENCODING_DECODE(cjk_encoding, letter_a, "\xE4\xB8\xAD");
}

/* --------------------------------------------------------- glyph names --- */

static void check_glyph_names(void) {
    QwBuffer out;
    static const char two_byte_name[] = {'A', 'X'};

    CHECK_GLYPH("A", "A");
    CHECK_GLYPH("Z", "Z");
    CHECK_GLYPH("z", "z");
    CHECK_GLYPH("zero", "0");
    CHECK_GLYPH("nine", "9");
    CHECK_GLYPH("space", " ");
    CHECK_GLYPH("quotesingle", "'");
    CHECK_GLYPH("quotedblleft", "\xE2\x80\x9C");
    CHECK_GLYPH("quoteleft", "\xE2\x80\x98");
    CHECK_GLYPH("endash", "\xE2\x80\x93");
    CHECK_GLYPH("emdash", "\xE2\x80\x94");
    CHECK_GLYPH("bullet", "\xE2\x80\xA2");
    CHECK_GLYPH("ellipsis", "\xE2\x80\xA6");
    CHECK_GLYPH("dagger", "\xE2\x80\xA0");
    CHECK_GLYPH("perthousand", "\xE2\x80\xB0");
    CHECK_GLYPH("trademark", "\xE2\x84\xA2");
    CHECK_GLYPH("copyright", "\xC2\xA9");
    CHECK_GLYPH("registered", "\xC2\xAE");
    CHECK_GLYPH("degree", "\xC2\xB0");
    CHECK_GLYPH("plusminus", "\xC2\xB1");
    CHECK_GLYPH("multiply", "\xC3\x97");
    CHECK_GLYPH("divide", "\xC3\xB7");
    CHECK_GLYPH("fraction", "\xE2\x81\x84");
    CHECK_GLYPH("florin", "\xC6\x92");
    CHECK_GLYPH("Euro", "\xE2\x82\xAC");
    CHECK_GLYPH("eacute", "\xC3\xA9");
    CHECK_GLYPH("udieresis", "\xC3\xBC");
    CHECK_GLYPH("oslash", "\xC3\xB8");
    CHECK_GLYPH("germandbls", "\xC3\x9F");
    CHECK_GLYPH("ae", "\xC3\xA6");
    CHECK_GLYPH("AE", "\xC3\x86");
    CHECK_GLYPH("ccedilla", "\xC3\xA7");
    CHECK_GLYPH("ntilde", "\xC3\xB1");
    CHECK_GLYPH("Aacute", "\xC3\x81");
    CHECK_GLYPH("Omega", "\xE2\x84\xA6");
    CHECK_GLYPH("Omegagreek", "\xCE\xA9");
    CHECK_GLYPH("uni4E2D", "\xE4\xB8\xAD");
    CHECK_GLYPH("uni00E9", "\xC3\xA9");
    CHECK_GLYPH("u1F600", "\xF0\x9F\x98\x80");
    CHECK_GLYPH("u4E2D", "\xE4\xB8\xAD");
    CHECK_GLYPH("u0041", "A");
    /* Length is honoured, the name need not be NUL terminated. */
    check_glyph(two_byte_name, 1u, "A", 1u);

    qw_buffer_init(&out);
    CHECK(qw_pdf_glyph_to_utf8("notaglyph", sizeof("notaglyph") - 1u, &out) ==
          QW_STATUS_ERR_FORMAT);
    CHECK(out.size == 0u);
    CHECK(qw_pdf_glyph_to_utf8("", 0u, &out) == QW_STATUS_ERR_FORMAT);
    CHECK(out.size == 0u);
    CHECK(qw_pdf_glyph_to_utf8("uni12", sizeof("uni12") - 1u, &out) ==
          QW_STATUS_ERR_FORMAT);
    CHECK(qw_pdf_glyph_to_utf8("uni12345", sizeof("uni12345") - 1u, &out) ==
          QW_STATUS_ERR_FORMAT);
    CHECK(qw_pdf_glyph_to_utf8("u110000", sizeof("u110000") - 1u, &out) ==
          QW_STATUS_ERR_FORMAT);
    CHECK(qw_pdf_glyph_to_utf8("uniD800", sizeof("uniD800") - 1u, &out) ==
          QW_STATUS_ERR_FORMAT);
    CHECK(out.size == 0u);
    qw_buffer_free(&out);
}

/* -------------------------------------------------------- PDFDocEncoding -- */

static void check_pdfdoc(void) {
    static const uint8_t text[] = {0x80u, 0xE9u, 0x41u};
    static const uint8_t accents[] = {0x18u};
    static const uint8_t ligature[] = {0x93u};
    static const uint8_t euro[] = {0xA0u};
    static const uint8_t dashes[] = {0x84u, 0x85u};
    static const uint8_t control[] = {0x00u};
    static const uint8_t utf16_cjk[] = {0xFEu, 0xFFu, 0x4Eu, 0x2Du};
    static const uint8_t utf16_ascii[] = {0xFEu, 0xFFu, 0x00u, 0x48u,
                                          0x00u, 0x69u};
    static const uint8_t utf16_emoji[] = {0xFEu, 0xFFu, 0xD8u, 0x3Du,
                                          0xDEu, 0x00u};
    static const uint8_t utf16_high_only[] = {0xFEu, 0xFFu, 0xD8u, 0x3Du};
    static const uint8_t utf16_one_byte[] = {0xFEu, 0xFFu, 0x00u};
    static const uint8_t utf16_low_only[] = {0xFEu, 0xFFu, 0xDEu, 0x00u};
    static const uint8_t utf16_truncated[] = {0xFEu, 0xFFu, 0x00u, 0x41u,
                                              0x00u};
    static const uint8_t utf8_bom[] = {0xEFu, 0xBBu, 0xBFu, 0xE4u, 0xB8u,
                                       0xADu};

    CHECK_PDFDOC(text, "\xE2\x80\xA2" /* 0x80 bullet */
                      "\xC3\xA9"     /* 0xE9 eacute */
                      "A");
    CHECK_PDFDOC(accents, "\xCB\x98");
    CHECK_PDFDOC(ligature, "\xEF\xAC\x81");
    CHECK_PDFDOC(euro, "\xE2\x82\xAC");
    CHECK_PDFDOC(dashes, "\xE2\x80\x94" "\xE2\x80\x93");
    CHECK_PDFDOC(control, "\x00");
    CHECK_PDFDOC(utf16_cjk, "\xE4\xB8\xAD");
    CHECK_PDFDOC(utf16_ascii, "Hi");
    CHECK_PDFDOC(utf16_emoji, "\xF0\x9F\x98\x80");
    CHECK_PDFDOC(utf16_high_only, "\xEF\xBF\xBD");
    CHECK_PDFDOC(utf16_one_byte, "\xEF\xBF\xBD");
    CHECK_PDFDOC(utf16_low_only, "\xEF\xBF\xBD");
    CHECK_PDFDOC(utf16_truncated, "A" "\xEF\xBF\xBD");
    CHECK_PDFDOC(utf8_bom, "\xE4\xB8\xAD");
}

/* ---------------------------------------------------------------- CMaps --- */

static const char qw_cmap_basic[] =
    "%!PS-Adobe-3.0 Resource-CMap\n"
    "%%DocumentNeededResources: ProcSet (CIDInit)\n"
    "/CIDInit /ProcSet findresource begin\n"
    "12 dict begin\n"
    "begincmap\n"
    "/CIDSystemInfo << /Registry (Adobe) /Ordering (UCS) /Supplement 0 >> def\n"
    "/CMapName /Adobe-Identity-UCS def\n"
    "/CMapType 2 def\n"
    "1 begincodespacerange\n"
    "<0000> <FFFF>\n"
    "endcodespacerange\n"
    "2 beginbfchar\n"
    "<0001> <0048>\n"
    "<0005> <D83DDE00>\n"
    "endbfchar\n"
    "2 beginbfrange\n"
    "<0002> <0004> <0061>\n"
    "<0006> <0008> [<0041> <0042> <0043>]\n"
    "endbfrange\n"
    "endcmap\n"
    "CMapName currentdict /CMap defineresource pop\n"
    "end\n"
    "end\n";

static void check_cmap_basic(void) {
    QwPdfCMap *cmap = parse_cmap(qw_cmap_basic);
    static const uint8_t bfchar[] = {0x00u, 0x01u};
    static const uint8_t bfrange[] = {0x00u, 0x02u, 0x00u, 0x03u, 0x00u, 0x04u};
    static const uint8_t range_array[] = {0x00u, 0x06u, 0x00u, 0x07u,
                                          0x00u, 0x08u};
    static const uint8_t emoji_code[] = {0x00u, 0x05u};
    static const uint8_t unmapped_zero[] = {0x00u, 0x00u};
    static const uint8_t unmapped_nine[] = {0x00u, 0x09u};
    static const uint8_t combined[] = {0x00u, 0x01u, 0x00u, 0x02u, 0x00u,
                                       0x03u, 0x00u, 0x04u, 0x00u, 0x05u,
                                       0x00u, 0x06u, 0x00u, 0x07u, 0x00u,
                                       0x08u};
    static const uint8_t trailing[] = {0x00u, 0x01u, 0x02u};

    CHECK(cmap != NULL);
    if (cmap == NULL) {
        return;
    }
    CHECK(qw_pdf_cmap_code_length(cmap) == 2u);
    CHECK_CMAP_DECODE(cmap, bfchar, "H");
    CHECK_CMAP_DECODE(cmap, bfrange, "abc");
    CHECK_CMAP_DECODE(cmap, range_array, "ABC");
    CHECK_CMAP_DECODE(cmap, emoji_code, "\xF0\x9F\x98\x80");
    CHECK_CMAP_DECODE(cmap, unmapped_zero, "\xEF\xBF\xBD");
    CHECK_CMAP_DECODE(cmap, unmapped_nine, "\xEF\xBF\xBD");
    CHECK_CMAP_DECODE(cmap, combined,
                      "Habc" "\xF0\x9F\x98\x80" "ABC");
    CHECK_CMAP_DECODE(cmap, trailing, "H");
}

static void check_cmap_codespaces(void) {
    static const char no_codespace[] =
        "begincmap\n"
        "1 beginbfchar\n"
        "<0001> <0048>\n"
        "endbfchar\n"
        "endcmap\n";
    static const char one_byte[] =
        "begincmap\n"
        "1 begincodespacerange\n"
        "<00> <FF>\n"
        "endcodespacerange\n"
        "2 beginbfchar\n"
        "<41> <0041>\n"
        "<42> <D83DDE00>\n"
        "endbfchar\n"
        "endcmap\n";
    static const char multiple_ranges[] =
        "begincmap\n"
        "2 begincodespacerange\n"
        "<00> <FF>\n"
        "<0000> <FFFF>\n"
        "endcodespacerange\n"
        "1 beginbfchar\n"
        "<41> <0041>\n"
        "endbfchar\n"
        "endcmap\n";
    static const uint8_t two_byte_code[] = {0x00u, 0x01u};
    static const uint8_t one_byte_codes[] = {0x41u, 0x42u, 0x43u};
    static const uint8_t one_byte_letter[] = {0x41u};
    QwPdfCMap *default_cmap = parse_cmap(no_codespace);
    QwPdfCMap *one_byte_cmap = parse_cmap(one_byte);
    QwPdfCMap *min_cmap = parse_cmap(multiple_ranges);

    /* No codespacerange: the decoder assumes 2-byte codes. */
    CHECK(default_cmap != NULL);
    if (default_cmap != NULL) {
        CHECK(qw_pdf_cmap_code_length(default_cmap) == 2u);
        CHECK_CMAP_DECODE(default_cmap, two_byte_code, "H");
    }
    CHECK(one_byte_cmap != NULL);
    if (one_byte_cmap != NULL) {
        CHECK(qw_pdf_cmap_code_length(one_byte_cmap) == 1u);
        CHECK_CMAP_DECODE(one_byte_cmap, one_byte_codes,
                          "A" "\xF0\x9F\x98\x80" "\xEF\xBF\xBD");
    }
    /* The narrowest codespace range defines the code width. */
    CHECK(min_cmap != NULL);
    if (min_cmap != NULL) {
        CHECK(qw_pdf_cmap_code_length(min_cmap) == 1u);
        CHECK_CMAP_DECODE(min_cmap, one_byte_letter, "A");
    }
}

static void check_cmap_ranges(void) {
    static const char multi_unit[] =
        "begincmap\n"
        "1 begincodespacerange\n"
        "<0000> <FFFF>\n"
        "endcodespacerange\n"
        "1 beginbfrange\n"
        "<0010> <0012> <D83DDE00>\n"
        "endbfrange\n"
        "endcmap\n";
    static const char partial_array[] =
        "begincmap\n"
        "1 begincodespacerange\n"
        "<0000> <FFFF>\n"
        "endcodespacerange\n"
        "1 beginbfrange\n"
        "<0006> <0008> [<0041> <0042>]\n"
        "endbfrange\n"
        "endcmap\n";
    static const char multi_unit_destination[] =
        "begincmap\n"
        "1 begincodespacerange\n"
        "<0000> <FFFF>\n"
        "endcodespacerange\n"
        "1 beginbfchar\n"
        "<0007> <00480069>\n"
        "endbfchar\n"
        "endcmap\n";
    static const char descending[] =
        "begincmap\n"
        "1 beginbfrange\n"
        "<0005> <0002> <0061>\n"
        "endbfrange\n"
        "endcmap\n";
    static const char absurd_span[] =
        "begincmap\n"
        "1 beginbfrange\n"
        "<0000> <FFFFFFFF> <0041>\n"
        "endbfrange\n"
        "endcmap\n";
    static const char absurd_array_span[] =
        "begincmap\n"
        "1 beginbfrange\n"
        "<0000> <FFFFFFFF> [<0041>]\n"
        "endbfrange\n"
        "endcmap\n";
    static const uint8_t step_codes[] = {0x00u, 0x10u, 0x00u, 0x11u,
                                         0x00u, 0x12u};
    static const uint8_t array_codes[] = {0x00u, 0x06u, 0x00u, 0x07u,
                                          0x00u, 0x08u};
    static const uint8_t multi_unit_code[] = {0x00u, 0x07u};
    QwPdfCMap *steps = parse_cmap(multi_unit);
    QwPdfCMap *partial = parse_cmap(partial_array);
    QwPdfCMap *multi = parse_cmap(multi_unit_destination);
    QwPdfCMap *bad = NULL;

    CHECK(steps != NULL);
    if (steps != NULL) {
        CHECK_CMAP_DECODE(steps, step_codes,
                          "\xF0\x9F\x98\x80"
                          "\xF0\x9F\x98\x81"
                          "\xF0\x9F\x98\x82");
    }
    CHECK(partial != NULL);
    if (partial != NULL) {
        CHECK_CMAP_DECODE(partial, array_codes, "AB" "\xEF\xBF\xBD");
    }
    CHECK(multi != NULL);
    if (multi != NULL) {
        CHECK_CMAP_DECODE(multi, multi_unit_code, "Hi");
    }
    /* Descending and absurd ranges are rejected with FORMAT. */
    CHECK(qw_pdf_cmap_parse(g_arena, (const uint8_t *)descending,
                            strlen(descending), &bad) ==
          QW_STATUS_ERR_FORMAT);
    CHECK(bad == NULL);
    CHECK(qw_pdf_cmap_parse(g_arena, (const uint8_t *)absurd_span,
                            strlen(absurd_span), &bad) ==
          QW_STATUS_ERR_FORMAT);
    CHECK(qw_pdf_cmap_parse(g_arena, (const uint8_t *)absurd_array_span,
                            strlen(absurd_array_span), &bad) ==
          QW_STATUS_ERR_FORMAT);
}

static void check_cmap_tolerance(void) {
    static const char unterminated[] =
        "1 begincodespacerange\n"
        "<0000> <FFFF>\n"
        "endcodespacerange\n"
        "2 beginbfchar\n"
        "<0001> <0048>\n"
        "<0002> <0049>\n";
    static const char malformed_pairs[] =
        "begincmap\n"
        "1 beginbfchar\n"
        "<00000000FFFF> <0048>\n"
        "<0001> <0049>\n"
        "endbfchar\n"
        "endcmap\n";
    static const char comments[] =
        "% beginbfchar <0001> <FFFF>\n"
        "begincmap\n"
        "begincodespacerange <0000> <FFFF> endcodespacerange\n"
        "(% a literal string mentioning beginbfrange)\n"
        "endcmap\n";
    static const uint8_t code_one[] = {0x00u, 0x01u};
    static const uint8_t code_two[] = {0x00u, 0x02u};
    static const uint8_t junk[] = {0xFFu, 0xFEu, 0x00u, 0x7Fu, '<', '>',
                                   '[',   ']',   '(',  ')',   0x80u, 0x01u};
    QwPdfCMap *cmap = parse_cmap(unterminated);
    QwPdfCMap *malformed = parse_cmap(malformed_pairs);
    QwPdfCMap *commented = parse_cmap(comments);
    QwPdfCMap *junk_cmap = NULL;
    int status;

    /* An unterminated section keeps whatever was already parsed. */
    CHECK(cmap != NULL);
    if (cmap != NULL) {
        CHECK_CMAP_DECODE(cmap, code_one, "H");
        CHECK_CMAP_DECODE(cmap, code_two, "I");
    }
    /* A malformed bfchar pair is skipped instead of failing the CMap. */
    CHECK(malformed != NULL);
    if (malformed != NULL) {
        CHECK_CMAP_DECODE(malformed, code_one, "I");
    }
    /* Comments and literal strings never introduce mappings. */
    CHECK(commented != NULL);
    if (commented != NULL) {
        CHECK_CMAP_DECODE(commented, code_one, "\xEF\xBF\xBD");
    }
    /* Arbitrary binary junk must not crash or read out of bounds. */
    status = qw_pdf_cmap_parse(g_arena, junk, sizeof(junk), &junk_cmap);
    CHECK(status == QW_STATUS_OK || status == QW_STATUS_ERR_FORMAT);
    if (status == QW_STATUS_OK) {
        QwBuffer out;

        CHECK(junk_cmap != NULL);
        CHECK(qw_pdf_cmap_code_length(junk_cmap) == 2u);
        qw_buffer_init(&out);
        CHECK(qw_pdf_cmap_decode(junk_cmap, junk, sizeof(junk), &out) ==
              QW_STATUS_OK);
        qw_buffer_free(&out);
    }
}

/* Deterministic pseudo-random smoke test: malformed input must never crash and
 * every decoder must return a status. This also exercises CMap sections that
 * appear in random order. */
static void check_fuzz_smoke(void) {
    QwPdfEncoding *encoding = create_encoding("WinAnsiEncoding", 0, NULL, 0);
    uint32_t state = 0x5EED1234u;
    uint8_t data[64];
    int iteration;

    for (iteration = 0; iteration < 512; iteration++) {
        size_t length;
        size_t index;
        QwBuffer out;

        state = state * 1664525u + 1013904223u;
        length = (size_t)(state % (uint32_t)sizeof(data));
        for (index = 0u; index < length; index++) {
            state = state * 1664525u + 1013904223u;
            data[index] = (uint8_t)(state >> 24);
        }
        qw_buffer_init(&out);
        CHECK_OK(qw_pdf_encoding_decode(encoding, data, length, &out));
        qw_buffer_free(&out);
        qw_buffer_init(&out);
        CHECK_OK(qw_pdf_decode_pdfdoc(data, length, &out));
        qw_buffer_free(&out);
        {
            QwPdfCMap *cmap = NULL;
            int status = qw_pdf_cmap_parse(g_arena, data, length, &cmap);

            CHECK(status == QW_STATUS_OK || status == QW_STATUS_ERR_FORMAT);
            if (status == QW_STATUS_OK) {
                CHECK(cmap != NULL);
                if (cmap != NULL) {
                    qw_buffer_init(&out);
                    CHECK_OK(qw_pdf_cmap_decode(cmap, data, length, &out));
                    qw_buffer_free(&out);
                }
            }
        }
        {
            char name[16];
            size_t name_length = (size_t)(state % (uint32_t)sizeof(name));
            int glyph_status;

            state = state * 1664525u + 1013904223u;
            for (index = 0u; index < name_length; index++) {
                state = state * 1664525u + 1013904223u;
                name[index] = (char)(32 + (state % 95u));
            }
            qw_buffer_init(&out);
            glyph_status = qw_pdf_glyph_to_utf8(name, name_length, &out);
            CHECK(glyph_status == QW_STATUS_OK ||
                  glyph_status == QW_STATUS_ERR_FORMAT);
            qw_buffer_free(&out);
        }
    }
}

static void check_determinism(void) {
    QwPdfEncoding *first = create_encoding("WinAnsiEncoding", 0, NULL, 0);
    QwPdfEncoding *second = create_encoding("WinAnsiEncoding", 0, NULL, 0);
    QwPdfCMap *first_cmap = parse_cmap(qw_cmap_basic);
    QwPdfCMap *second_cmap = parse_cmap(qw_cmap_basic);
    static const uint8_t bytes[] = {0x80u, 0xE9u, 0x41u};
    QwBuffer first_out;
    QwBuffer second_out;
    static const uint8_t code[] = {0x00u, 0x01u};
    QwBuffer first_cmap_out;
    QwBuffer second_cmap_out;

    qw_buffer_init(&first_out);
    qw_buffer_init(&second_out);
    CHECK_OK(qw_pdf_encoding_decode(first, bytes, sizeof(bytes), &first_out));
    CHECK_OK(qw_pdf_encoding_decode(second, bytes, sizeof(bytes), &second_out));
    CHECK(first_out.size == second_out.size);
    CHECK(first_out.size > 0u &&
          memcmp(first_out.data, second_out.data, first_out.size) == 0);
    qw_buffer_free(&first_out);
    qw_buffer_free(&second_out);

    CHECK(first_cmap != NULL && second_cmap != NULL);
    if (first_cmap != NULL && second_cmap != NULL) {
        qw_buffer_init(&first_cmap_out);
        qw_buffer_init(&second_cmap_out);
        CHECK_OK(qw_pdf_cmap_decode(first_cmap, code, sizeof(code),
                                    &first_cmap_out));
        CHECK_OK(qw_pdf_cmap_decode(second_cmap, code, sizeof(code),
                                    &second_cmap_out));
        CHECK(first_cmap_out.size == second_cmap_out.size);
        CHECK(first_cmap_out.size > 0u &&
              memcmp(first_cmap_out.data, second_cmap_out.data,
                     first_cmap_out.size) == 0);
        qw_buffer_free(&first_cmap_out);
        qw_buffer_free(&second_cmap_out);
    }
}

int main(void) {
    g_arena = qw_arena_create(16384u);
    if (g_arena == NULL) {
        fprintf(stderr, "FAIL: could not create the test arena\n");
        return 1;
    }
    check_arguments();
    check_winansi();
    check_macroman();
    check_standard();
    check_differences();
    check_glyph_names();
    check_pdfdoc();
    check_cmap_basic();
    check_cmap_codespaces();
    check_cmap_ranges();
    check_cmap_tolerance();
    check_fuzz_smoke();
    check_determinism();
    qw_arena_destroy(g_arena);
    if (g_failures != 0) {
        fprintf(stderr, "%d pdf encoding check(s) failed\n", g_failures);
        return 1;
    }
    printf("quirewise_pdf_encoding: all checks passed\n");
    return 0;
}
