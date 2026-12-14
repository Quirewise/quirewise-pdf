/*
 * Type 1 font program outlines.
 *
 * The fixture is a synthetic /FontFile program assembled here: a clear-text
 * header followed by an eexec-encrypted private section holding two
 * charstrings. Both encryption passes and the number encoding follow the
 * PostScript Type 1 specification, so the test exercises the real decoder
 * rather than a mock.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/pdf/internal/pdf_internal.h"

static int g_failures;

#define CHECK(cond)                                                           \
    do {                                                                      \
        if (!(cond)) {                                                        \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);   \
            g_failures++;                                                     \
        }                                                                     \
    } while (0)

/* The PostScript cipher, used here in the encryption direction. */
static void encrypt_block(uint8_t *data, size_t size, unsigned short key) {
    unsigned short r = key;
    size_t i;
    for (i = 0; i < size; i++) {
        uint8_t plain = data[i];
        data[i] = (uint8_t)(plain ^ (r >> 8));
        r = (unsigned short)((data[i] + r) * 52845u + 22719u);
    }
}

static size_t encode_number(uint8_t *out, long value) {
    if (value >= -107 && value <= 107) {
        out[0] = (uint8_t)(value + 139);
        return 1u;
    }
    if (value >= 108 && value <= 1131) {
        long adjusted = value - 108;
        out[0] = (uint8_t)((adjusted >> 8) + 247);
        out[1] = (uint8_t)(adjusted & 0xff);
        return 2u;
    }
    if (value <= -108 && value >= -1131) {
        long adjusted = -value - 108;
        out[0] = (uint8_t)((adjusted >> 8) + 251);
        out[1] = (uint8_t)(adjusted & 0xff);
        return 2u;
    }
    out[0] = 255u;
    out[1] = (uint8_t)((value >> 24) & 0xff);
    out[2] = (uint8_t)((value >> 16) & 0xff);
    out[3] = (uint8_t)((value >> 8) & 0xff);
    out[4] = (uint8_t)(value & 0xff);
    return 5u;
}

/* One charstring element: a number operand or a raw operator byte. */
typedef struct T1Step {
    int is_operator;
    long value;
} T1Step;

/* Builds one encrypted charstring with the standard lenIV prefix. */
static size_t make_charstring(uint8_t *out, const T1Step *steps,
                              size_t count) {
    size_t used = 0u;
    size_t i;
    static const uint8_t prefix[4] = {0x10u, 0xbfu, 0x31u, 0x70u};
    memcpy(out, prefix, sizeof(prefix));
    used = sizeof(prefix);
    for (i = 0; i < count; i++) {
        if (steps[i].is_operator) {
            out[used++] = (uint8_t)steps[i].value;
        } else {
            used += encode_number(out + used, steps[i].value);
        }
    }
    encrypt_block(out, used, 4330u);
    return used;
}

int main(void) {
    /* ".notdef": hsbw 0 500, rmoveto 0 0, endchar. */
    static const T1Step notdef_ops[] = {
        {0, 0}, {0, 500}, {1, 13}, {0, 0}, {0, 0}, {1, 21}, {1, 14}};
    /* "square": hsbw 0 500, rmoveto 100 100, rlineto 300 0, rlineto 0 300,
     * rlineto -300 0, closepath, endchar. */
    static const T1Step square_ops[] = {
        {0, 0},   {0, 500}, {1, 13}, {0, 100}, {0, 100}, {1, 21},
        {0, 300}, {0, 0},   {1, 5},  {0, 0},   {0, 300}, {1, 5},
        {0, -300}, {0, 0},  {1, 5},  {1, 9},   {1, 14}};
    uint8_t notdef[64];
    uint8_t square[64];
    size_t notdef_size = make_charstring(notdef, notdef_ops,
                                         sizeof(notdef_ops) / sizeof(notdef_ops[0]));
    size_t square_size = make_charstring(square, square_ops,
                                         sizeof(square_ops) / sizeof(square_ops[0]));
    char private_text[512];
    int private_size;
    uint8_t program[2048];
    size_t used = 0u;
    size_t i;
    QwPdfType1Glyph glyph;
    uint32_t gid = 0u;

    private_size = snprintf(
        private_text, sizeof(private_text),
        "/lenIV 4 def\n"
        "/Subrs 0 array\n"
        "/CharStrings 2 dict dup begin\n"
        "/.notdef %zu RD ",
        notdef_size);
    memcpy(program + used, private_text, (size_t)private_size);
    used += (size_t)private_size;
    memcpy(program + used, notdef, notdef_size);
    used += notdef_size;
    private_size = snprintf(private_text, sizeof(private_text),
                            " ND\n/square %zu RD ", square_size);
    memcpy(program + used, private_text, (size_t)private_size);
    used += (size_t)private_size;
    memcpy(program + used, square, square_size);
    used += square_size;
    private_size = snprintf(private_text, sizeof(private_text),
                            " ND\nend\nend\n");
    memcpy(program + used, private_text, (size_t)private_size);
    used += (size_t)private_size;
    CHECK(used < sizeof(program) - 8u);

    /*
     * eexec encrypts four random leading bytes along with the private
     * section: the decoder consumes them as part of the cipher stream and
     * then drops the four garbage bytes they produce.
     */
    {
        uint8_t assembled[2048];
        static const char header[] =
            "%!PS-AdobeFont-1.0: TestSquare 001.001\n"
            "/FontType 1 def\n"
            "/FontMatrix [0.001 0 0 0.001 0 0] def\n"
            "/Private 8 dict dup begin\n"
            "eexec\n";
        static const uint8_t seed[4] = {0x10u, 0xbfu, 0x31u, 0x70u};
        size_t header_size = sizeof(header) - 1u;
        size_t total = header_size;
        memcpy(assembled, header, header_size);
        memcpy(assembled + total, seed, sizeof(seed));
        total += sizeof(seed);
        memcpy(assembled + total, program, used);
        total += used;
        /* Encrypt the seed together with the private section. */
        encrypt_block(assembled + header_size, total - header_size, 55665u);
        memcpy(program, assembled, total);
        used = total;
    }

    CHECK(qw_pdf_type1_probe(program, used) == 1);
    CHECK(qw_pdf_type1_probe((const uint8_t *)"\x00\x01\x00\x00", 4u) == 0);
    CHECK(qw_pdf_type1_glyph_count(program, used) == 2u);

    CHECK(qw_pdf_type1_gid_for_name(program, used, "square", &gid) == 1);
    CHECK(gid == 1u);
    CHECK(qw_pdf_type1_gid_for_name(program, used, "missing", &gid) == 0);

    memset(&glyph, 0, sizeof(glyph));
    CHECK(qw_pdf_type1_glyph_outline(program, used, 1u, &glyph) == 1);
    CHECK(glyph.contour_count == 1u);
    /* Three line-to points: the closing edge back to the start is implicit. */
    CHECK(glyph.count == 3u);
    CHECK(glyph.units_per_em == 1000);
    /* The square spans 100..400 in both axes, y up. */
    {
        size_t point;
        double min_x = 1e9, max_x = -1e9, min_y = 1e9, max_y = -1e9;
        for (point = 0; point < glyph.count; point++) {
            double x = (double)glyph.x[point];
            double y = (double)glyph.y[point];
            if (x < min_x) min_x = x;
            if (x > max_x) max_x = x;
            if (y < min_y) min_y = y;
            if (y > max_y) max_y = y;
        }
        CHECK(min_x > 99.0 && min_x < 101.0);
        CHECK(max_x > 399.0 && max_x < 401.0);
        CHECK(min_y > 99.0 && min_y < 101.0);
        CHECK(max_y > 399.0 && max_y < 401.0);
    }
    qw_pdf_type1_glyph_free(&glyph);

    /* Unknown glyph ids and truncated programs must fail cleanly. */
    memset(&glyph, 0, sizeof(glyph));
    CHECK(qw_pdf_type1_glyph_outline(program, used, 99u, &glyph) == 0);
    CHECK(qw_pdf_type1_glyph_outline(program, 8u, 0u, &glyph) == 0);
    CHECK(qw_pdf_type1_glyph_count((const uint8_t *)"x", 1u) == 0u);

    /* The fixture is not a CFF or TrueType program. */
    for (i = 0; i < used; i++) {
        (void)program[i];
    }

    if (g_failures != 0) {
        fprintf(stderr, "pdf_type1_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("pdf_type1_test: ok\n");
    return 0;
}
