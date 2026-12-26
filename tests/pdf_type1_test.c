/*
 * Type 1 font program outlines.
 *
 * The fixture is a synthetic /FontFile program assembled here: a clear-text
 * header followed by an eexec-encrypted private section holding a set of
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

#if defined(QW_PDF_TYPE1_TEST_WRAP_ALLOC)
/*
 * The allocation-failure test wraps malloc/realloc at link time (GNU ld
 * --wrap) so every allocation failure inside the outline builder can be
 * injected without adding a test hook to the library.
 */
void *__real_malloc(size_t size);
void *__real_realloc(void *ptr, size_t size);
static int g_fail_enabled;
static unsigned g_fail_at;
static unsigned g_attempts;

void *__wrap_malloc(size_t size) {
    g_attempts++;
    if (g_fail_enabled && g_attempts == g_fail_at) {
        return NULL;
    }
    return __real_malloc(size);
}

void *__wrap_realloc(void *ptr, size_t size) {
    g_attempts++;
    if (g_fail_enabled && g_attempts == g_fail_at) {
        return NULL;
    }
    return __real_realloc(ptr, size);
}
#endif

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

/*
 * "/.notdef" carries no drawing, so it doubles as the empty-glyph fixture.
 * "square" is the straight-line square from the original fixture.
 * "curve": one cubic that starts at (100,100) and ends at (400,100).
 * "two": two disjoint squares, separated by closepath and rmoveto.
 * "moves": consecutive rmoveto operators before the first drawn edge.
 * "empty": a moveto followed by endchar and no drawing at all.
 * "emptycontour": an empty contour closed before the drawn square.
 * "broken": a rlineto whose final byte is a truncated 32-bit number.
 * "dense": eight cubics, i.e. 129 points, to pass the 128-point capacity.
 */
static const T1Step notdef_ops[] = {
    {0, 0}, {0, 500}, {1, 13}, {0, 0}, {0, 0}, {1, 21}, {1, 14}};
static const T1Step square_ops[] = {
    {0, 0},   {0, 500}, {1, 13}, {0, 100}, {0, 100}, {1, 21},
    {0, 300}, {0, 0},   {1, 5},  {0, 0},   {0, 300}, {1, 5},
    {0, -300}, {0, 0},  {1, 5},  {1, 9},   {1, 14}};
static const T1Step curve_ops[] = {
    {0, 0},   {0, 500}, {1, 13}, {0, 100}, {0, 100}, {1, 21},
    {0, 0},   {0, 300}, {0, 300}, {0, 0},  {0, 0},   {0, -300},
    {1, 8},   {1, 9},   {1, 14}};
static const T1Step two_ops[] = {
    {0, 0},   {0, 500}, {1, 13}, {0, 100}, {0, 100}, {1, 21},
    {0, 300}, {0, 0},   {1, 5},  {0, 0},   {0, 300}, {1, 5},
    {0, -300}, {0, 0},  {1, 5},  {1, 9},   {0, 400}, {0, 0},
    {1, 21},  {0, 100}, {0, 0},  {1, 5},   {0, 0},   {0, 100},
    {1, 5},   {0, -100}, {0, 0}, {1, 5},   {1, 9},   {1, 14}};
static const T1Step moves_ops[] = {
    {0, 0},   {0, 500}, {1, 13}, {0, 10},  {0, 20}, {1, 21},
    {0, 90},  {0, 80},  {1, 21}, {0, 0},   {0, 0},  {1, 21},
    {0, 100}, {0, 0},   {1, 5},  {0, 0},   {0, 100}, {1, 5},
    {0, -100}, {0, 0},  {1, 5},  {1, 9},   {1, 14}};
static const T1Step empty_ops[] = {
    {0, 0}, {0, 500}, {1, 13}, {0, 0}, {0, 0}, {1, 21}, {1, 14}};
static const T1Step emptycontour_ops[] = {
    {0, 0},   {0, 500}, {1, 13}, {0, 0},   {0, 0},  {1, 21},
    {1, 9},   {0, 100}, {0, 100}, {1, 21}, {0, 100}, {0, 0},
    {1, 5},   {0, 0},   {0, 100}, {1, 5},  {0, -100}, {0, 0},
    {1, 5},   {1, 9},   {1, 14}};
static const T1Step broken_ops[] = {
    {0, 0}, {0, 500}, {1, 13}, {0, 100}, {0, 100}, {1, 21},
    {0, 300}, {0, 0}, {1, 5}, {1, 255}};
static const T1Step dense_ops[] = {
    {0, 0}, {0, 500}, {1, 13}, {0, 100}, {0, 100}, {1, 21},
    {0, 0}, {0, 10}, {0, 10}, {0, 0},  {0, 0},   {0, -10},
    {0, 0}, {0, 10}, {0, 10}, {0, 0},  {0, 0},   {0, -10},
    {0, 0}, {0, 10}, {0, 10}, {0, 0},  {0, 0},   {0, -10},
    {0, 0}, {0, 10}, {0, 10}, {0, 0},  {0, 0},   {0, -10},
    {0, 0}, {0, 10}, {0, 10}, {0, 0},  {0, 0},   {0, -10},
    {0, 0}, {0, 10}, {0, 10}, {0, 0},  {0, 0},   {0, -10},
    {0, 0}, {0, 10}, {0, 10}, {0, 0},  {0, 0},   {0, -10},
    {0, 0}, {0, 10}, {0, 10}, {0, 0},  {0, 0},   {0, -10},
    {1, 8}, {1, 9}, {1, 14}};

#define GLYPH_COUNT 9u

static const char *const glyph_names[GLYPH_COUNT] = {
    ".notdef", "square", "curve", "two", "moves", "empty", "emptycontour",
    "broken", "dense"};
static const T1Step *const glyph_steps[GLYPH_COUNT] = {
    notdef_ops, square_ops, curve_ops,     two_ops,
    moves_ops,  empty_ops,  emptycontour_ops, broken_ops, dense_ops};
static const size_t glyph_step_counts[GLYPH_COUNT] = {
    sizeof(notdef_ops) / sizeof(notdef_ops[0]),
    sizeof(square_ops) / sizeof(square_ops[0]),
    sizeof(curve_ops) / sizeof(curve_ops[0]),
    sizeof(two_ops) / sizeof(two_ops[0]),
    sizeof(moves_ops) / sizeof(moves_ops[0]),
    sizeof(empty_ops) / sizeof(empty_ops[0]),
    sizeof(emptycontour_ops) / sizeof(emptycontour_ops[0]),
    sizeof(broken_ops) / sizeof(broken_ops[0]),
    sizeof(dense_ops) / sizeof(dense_ops[0])};

/* Appends "/name <size> RD <payload>" or its " ND\n/name ..." continuation. */
static size_t append_glyph(uint8_t *program, size_t capacity, size_t used,
                           const char *name, const uint8_t *payload,
                           size_t payload_size, int first) {
    char header[128];
    int written;
    if (first) {
        written = snprintf(header, sizeof(header), "/%s %zu RD ", name,
                           payload_size);
    } else {
        written = snprintf(header, sizeof(header), " ND\n/%s %zu RD ", name,
                           payload_size);
    }
    if (written < 0 || (size_t)written >= sizeof(header) ||
        used + (size_t)written + payload_size >= capacity) {
        return 0u;
    }
    memcpy(program + used, header, (size_t)written);
    used += (size_t)written;
    memcpy(program + used, payload, payload_size);
    return used + payload_size;
}

/* ------------------------------------------------------ geometry checks --- */

#define T1_EPS 0.05

static int near_value(double a, double b) {
    double delta = a - b;
    if (delta < 0.0) {
        delta = -delta;
    }
    return delta <= T1_EPS;
}

/* Returns the inclusive point range of one contour, or 0 if it is invalid. */
static int contour_bounds(const QwPdfType1Glyph *glyph, size_t contour,
                          size_t *first, size_t *last) {
    size_t start;
    size_t end;
    if (contour >= glyph->contour_count || glyph->count == 0u) {
        return 0;
    }
    start = contour == 0u ? 0u : glyph->contour_end[contour - 1u] + 1u;
    end = glyph->contour_end[contour];
    if (end >= glyph->count || start > end) {
        return 0;
    }
    *first = start;
    *last = end;
    return 1;
}

/*
 * A contour may close either implicitly (the last point differs from the
 * first) or by repeating the first vertex. Both are equivalent, so drop a
 * repeated closing vertex and collapse repeated consecutive coordinates.
 */
static size_t normalize_vertices(const QwPdfType1Glyph *glyph, size_t first,
                                 size_t last, double out[][2],
                                 size_t capacity) {
    size_t count = 0u;
    size_t i;
    for (i = first; i <= last; ++i) {
        double x = (double)glyph->x[i];
        double y = (double)glyph->y[i];
        if (count > 0u && near_value(out[count - 1u][0], x) &&
            near_value(out[count - 1u][1], y)) {
            continue;
        }
        if (count == capacity) {
            return 0u;
        }
        out[count][0] = x;
        out[count][1] = y;
        count++;
    }
    if (count > 1u && near_value(out[0][0], out[count - 1u][0]) &&
        near_value(out[0][1], out[count - 1u][1])) {
        count--;
    }
    return count;
}

static double polygon_twice_area(const double vertices[][2], size_t count) {
    double twice = 0.0;
    size_t i;
    for (i = 0u; i < count; ++i) {
        size_t next = (i + 1u) % count;
        twice += vertices[i][0] * vertices[next][1] -
                 vertices[next][0] * vertices[i][1];
    }
    return twice;
}

/* Exact ordered vertices plus the signed area of a closed polygon. */
static void check_polygon(const char *label, const QwPdfType1Glyph *glyph,
                          size_t contour, const double expected[][2],
                          size_t expected_count, double expected_twice_area) {
    double vertices[16][2];
    size_t first = 0u;
    size_t last = 0u;
    size_t count;
    size_t i;
    double twice;
    if (!contour_bounds(glyph, contour, &first, &last)) {
        fprintf(stderr, "%s: contour %zu is outside the glyph\n", label,
                contour);
        g_failures++;
        return;
    }
    count = normalize_vertices(glyph, first, last, vertices, 16u);
    if (count != expected_count) {
        twice = polygon_twice_area(vertices, count);
        fprintf(stderr,
                "%s: contour %zu has %zu distinct vertices (twice area "
                "%.2f), expected %zu (twice area %.2f)\n",
                label, contour, count, twice, expected_count,
                expected_twice_area);
        g_failures++;
        return;
    }
    for (i = 0u; i < expected_count; ++i) {
        if (!near_value(vertices[i][0], expected[i][0]) ||
            !near_value(vertices[i][1], expected[i][1])) {
            fprintf(stderr,
                    "%s: vertex %zu is (%.2f, %.2f), expected (%.2f, %.2f)\n",
                    label, i, vertices[i][0], vertices[i][1], expected[i][0],
                    expected[i][1]);
            g_failures++;
            return;
        }
    }
    twice = polygon_twice_area(vertices, count);
    if (!near_value(twice, expected_twice_area)) {
        fprintf(stderr, "%s: twice area is %.2f, expected %.2f\n", label,
                twice, expected_twice_area);
        g_failures++;
    }
}

/* The cubic must begin at the moveto point and enclose the arch's area. */
static void check_curve_start(const char *label,
                              const QwPdfType1Glyph *glyph, size_t contour) {
    double vertices[64][2];
    size_t first = 0u;
    size_t last = 0u;
    size_t count;
    size_t i;
    double twice;
    double max_y = -1e9;
    if (!contour_bounds(glyph, contour, &first, &last)) {
        fprintf(stderr, "%s: contour %zu is outside the glyph\n", label,
                contour);
        g_failures++;
        return;
    }
    if (!near_value((double)glyph->x[first], 100.0) ||
        !near_value((double)glyph->y[first], 100.0)) {
        fprintf(stderr,
                "%s: contour starts at (%.2f, %.2f), expected (100, 100)\n",
                label, (double)glyph->x[first], (double)glyph->y[first]);
        g_failures++;
        return;
    }
    count = normalize_vertices(glyph, first, last, vertices, 64u);
    if (count < 9u) {
        fprintf(stderr, "%s: flattened curve has only %zu vertices\n", label,
                count);
        g_failures++;
        return;
    }
    if (!near_value(vertices[count - 1u][0], 400.0) ||
        !near_value(vertices[count - 1u][1], 100.0)) {
        fprintf(stderr, "%s: curve ends at (%.2f, %.2f), expected (400, 100)\n",
                label, vertices[count - 1u][0], vertices[count - 1u][1]);
        g_failures++;
    }
    for (i = 0u; i < count; ++i) {
        if (vertices[i][1] > max_y) {
            max_y = vertices[i][1];
        }
    }
    if (max_y < 300.0 || max_y > 360.0) {
        fprintf(stderr, "%s: curve peak is %.2f, expected about 325\n", label,
                max_y);
        g_failures++;
    }
    twice = polygon_twice_area(vertices, count);
    if (twice > -102000.0 || twice < -112000.0) {
        fprintf(stderr, "%s: twice area is %.2f, expected about -107300\n",
                label, twice);
        g_failures++;
    }
}

int main(void) {
    static const char header[] =
        "%!PS-AdobeFont-1.0: TestSquare 001.001\n"
        "/FontType 1 def\n"
        "/FontMatrix [0.001 0 0 0.001 0 0] def\n"
        "/Private 8 dict dup begin\n"
        "eexec\n";
    static const uint8_t seed[4] = {0x10u, 0xbfu, 0x31u, 0x70u};
    static const double square_vertices[4][2] = {
        {100.0, 100.0}, {400.0, 100.0}, {400.0, 400.0}, {100.0, 400.0}};
    static const double small_square[4][2] = {
        {100.0, 100.0}, {200.0, 100.0}, {200.0, 200.0}, {100.0, 200.0}};
    static const double second_square[4][2] = {
        {500.0, 400.0}, {600.0, 400.0}, {600.0, 500.0}, {500.0, 500.0}};
    uint8_t encoded[GLYPH_COUNT][256];
    size_t encoded_size[GLYPH_COUNT];
    char private_text[512];
    int private_size;
    uint8_t program[4096];
    size_t used = 0u;
    size_t square_payload_offset = 0u;
    size_t square_cut = 0u;
    size_t square_size = 0u;
    size_t g;
    QwPdfType1Glyph glyph;
    uint32_t gid = 0u;
    uint32_t gid_curve = 0u;
    uint32_t gid_two = 0u;
    uint32_t gid_moves = 0u;
    uint32_t gid_empty = 0u;
    uint32_t gid_emptycontour = 0u;
    uint32_t gid_broken = 0u;
    uint32_t gid_dense = 0u;

    for (g = 0u; g < GLYPH_COUNT; ++g) {
        encoded_size[g] =
            make_charstring(encoded[g], glyph_steps[g], glyph_step_counts[g]);
        CHECK(encoded_size[g] > 0u);
    }
    square_size = encoded_size[1u];

    private_size = snprintf(private_text, sizeof(private_text),
                            "/lenIV 4 def\n"
                            "/Subrs 0 array\n"
                            "/CharStrings %u dict dup begin\n",
                            (unsigned)GLYPH_COUNT);
    CHECK(private_size > 0 && (size_t)private_size < sizeof(private_text));
    memcpy(program + used, private_text, (size_t)private_size);
    used += (size_t)private_size;
    for (g = 0u; g < GLYPH_COUNT; ++g) {
        used = append_glyph(program, sizeof(program), used, glyph_names[g],
                            encoded[g], encoded_size[g], g == 0u);
        CHECK(used != 0u);
        if (g == 1u) {
            square_payload_offset = used - square_size;
        }
    }
    private_size =
        snprintf(private_text, sizeof(private_text), " ND\nend\nend\n");
    CHECK(private_size > 0 && (size_t)private_size < sizeof(private_text));
    memcpy(program + used, private_text, (size_t)private_size);
    used += (size_t)private_size;
    CHECK(used < sizeof(program) - 8u);

    /*
     * eexec encrypts four random leading bytes along with the private
     * section: the decoder consumes them as part of the cipher stream and
     * then drops the four garbage bytes they produce.
     */
    {
        uint8_t assembled[sizeof(header) + sizeof(seed) + sizeof(program)];
        size_t header_size = sizeof(header) - 1u;
        size_t total = header_size;
        memcpy(assembled, header, header_size);
        memcpy(assembled + total, seed, sizeof(seed));
        total += sizeof(seed);
        memcpy(assembled + total, program, used);
        total += used;
        if (total > sizeof(program)) {
            fprintf(stderr, "type1 test: assembled program exceeds program[]\n");
            return 1;
        }
        /* Encrypt the seed together with the private section. */
        encrypt_block(assembled + header_size, total - header_size, 55665u);
        memcpy(program, assembled, total);
        used = total;
        /* One byte short of the complete "square" charstring binary. */
        square_cut = header_size + sizeof(seed) + square_payload_offset +
                     square_size - 1u;
    }
    CHECK(square_cut > 0u && square_cut < used);

    CHECK(qw_pdf_type1_probe(program, used) == 1);
    CHECK(qw_pdf_type1_probe((const uint8_t *)"\x00\x01\x00\x00", 4u) == 0);
    CHECK(qw_pdf_type1_glyph_count(program, used) == GLYPH_COUNT);

    CHECK(qw_pdf_type1_gid_for_name(program, used, "square", &gid) == 1);
    CHECK(gid == 1u);
    CHECK(qw_pdf_type1_gid_for_name(program, used, "curve", &gid_curve) == 1);
    CHECK(qw_pdf_type1_gid_for_name(program, used, "two", &gid_two) == 1);
    CHECK(qw_pdf_type1_gid_for_name(program, used, "moves", &gid_moves) == 1);
    CHECK(qw_pdf_type1_gid_for_name(program, used, "empty", &gid_empty) == 1);
    CHECK(qw_pdf_type1_gid_for_name(program, used, "emptycontour",
                                    &gid_emptycontour) == 1);
    CHECK(qw_pdf_type1_gid_for_name(program, used, "broken", &gid_broken) == 1);
    CHECK(qw_pdf_type1_gid_for_name(program, used, "dense", &gid_dense) == 1);
    CHECK(qw_pdf_type1_gid_for_name(program, used, "missing", &gid) == 0);

    /* The square starts at (100,100); all four vertices must be present. */
    memset(&glyph, 0, sizeof(glyph));
    CHECK(qw_pdf_type1_glyph_outline(program, used, 1u, &glyph) == 1);
    CHECK(glyph.contour_count == 1u);
    CHECK(glyph.units_per_em == 1000);
    check_polygon("square", &glyph, 0u, square_vertices, 4u, 180000.0);
    qw_pdf_type1_glyph_free(&glyph);

    /* A curve that draws first must still begin at its moveto point. */
    memset(&glyph, 0, sizeof(glyph));
    CHECK(qw_pdf_type1_glyph_outline(program, used, gid_curve, &glyph) == 1);
    CHECK(glyph.contour_count == 1u);
    check_curve_start("curve", &glyph, 0u);
    qw_pdf_type1_glyph_free(&glyph);

    /* Two contours keep their own start points and signed areas. */
    memset(&glyph, 0, sizeof(glyph));
    CHECK(qw_pdf_type1_glyph_outline(program, used, gid_two, &glyph) == 1);
    CHECK(glyph.contour_count == 2u);
    if (glyph.contour_count == 2u) {
        CHECK(glyph.contour_end[0] < glyph.contour_end[1]);
    }
    check_polygon("two", &glyph, 0u, square_vertices, 4u, 180000.0);
    check_polygon("two", &glyph, 1u, second_square, 4u, 20000.0);
    qw_pdf_type1_glyph_free(&glyph);

    /* Consecutive moves before the first edge must not create contours. */
    memset(&glyph, 0, sizeof(glyph));
    CHECK(qw_pdf_type1_glyph_outline(program, used, gid_moves, &glyph) == 1);
    CHECK(glyph.contour_count == 1u);
    check_polygon("moves", &glyph, 0u, small_square, 4u, 20000.0);
    qw_pdf_type1_glyph_free(&glyph);

    /* A moveto with no drawing is an empty glyph, not a one-point contour. */
    memset(&glyph, 0, sizeof(glyph));
    CHECK(qw_pdf_type1_glyph_outline(program, used, gid_empty, &glyph) == 0);
    CHECK(glyph.count == 0u);
    CHECK(glyph.contour_count == 0u);
    qw_pdf_type1_glyph_free(&glyph);
    memset(&glyph, 0, sizeof(glyph));
    CHECK(qw_pdf_type1_glyph_outline(program, used, 0u, &glyph) == 0);
    CHECK(glyph.count == 0u);
    CHECK(glyph.contour_count == 0u);
    qw_pdf_type1_glyph_free(&glyph);

    /* A closed empty contour is discarded before the real square. */
    memset(&glyph, 0, sizeof(glyph));
    CHECK(qw_pdf_type1_glyph_outline(program, used, gid_emptycontour, &glyph) ==
          1);
    CHECK(glyph.contour_count == 1u);
    check_polygon("emptycontour", &glyph, 0u, small_square, 4u, 20000.0);
    qw_pdf_type1_glyph_free(&glyph);

    /* A charstring truncated mid-number fails cleanly and frees its points. */
    memset(&glyph, 0, sizeof(glyph));
    CHECK(qw_pdf_type1_glyph_outline(program, used, gid_broken, &glyph) == 0);
    CHECK(glyph.count == 0u);
    CHECK(glyph.contour_count == 0u);
    qw_pdf_type1_glyph_free(&glyph);

    /* Unknown glyph ids and truncated programs must fail cleanly. */
    memset(&glyph, 0, sizeof(glyph));
    CHECK(qw_pdf_type1_glyph_outline(program, used, 99u, &glyph) == 0);
    CHECK(qw_pdf_type1_glyph_outline(program, 8u, 0u, &glyph) == 0);
    CHECK(qw_pdf_type1_glyph_count((const uint8_t *)"x", 1u) == 0u);

    /* Cutting the square's binary drops that glyph but keeps the first one. */
    CHECK(qw_pdf_type1_glyph_count(program, square_cut) == 1u);
    CHECK(qw_pdf_type1_gid_for_name(program, square_cut, "square", &gid) == 0);
    memset(&glyph, 0, sizeof(glyph));
    CHECK(qw_pdf_type1_glyph_outline(program, square_cut, 1u, &glyph) == 0);
    CHECK(glyph.count == 0u);
    CHECK(glyph.contour_count == 0u);
    qw_pdf_type1_glyph_free(&glyph);
    memset(&glyph, 0, sizeof(glyph));
    CHECK(qw_pdf_type1_glyph_outline(program, square_cut, 0u, &glyph) == 0);

    /* More than 128 points grows both coordinate arrays. */
    memset(&glyph, 0, sizeof(glyph));
    CHECK(qw_pdf_type1_glyph_outline(program, used, gid_dense, &glyph) == 1);
    CHECK(glyph.count == 129u);
    CHECK(glyph.contour_count == 1u);
    qw_pdf_type1_glyph_free(&glyph);

#if defined(QW_PDF_TYPE1_TEST_WRAP_ALLOC)
    /*
     * Fail every allocation of a successful outline in turn: the call must
     * report an error and leave no pointers, points or contours behind. The
     * square covers the private buffer, charstring buffer, both point arrays
     * and the contour-end array; "two" repeats it after one contour is
     * already committed, and "dense" adds the 128-point array growth.
     */
    {
        const uint32_t alloc_gids[3] = {1u, gid_two, gid_dense};
        size_t index;
        for (index = 0u; index < 3u; ++index) {
            unsigned total;
            unsigned fail;
            memset(&glyph, 0, sizeof(glyph));
            g_fail_enabled = 0;
            g_attempts = 0u;
            g_fail_at = 0u;
            CHECK(qw_pdf_type1_glyph_outline(program, used,
                                             alloc_gids[index], &glyph) == 1);
            total = g_attempts;
            qw_pdf_type1_glyph_free(&glyph);
            CHECK(total > 0u);
            for (fail = 1u; fail <= total; ++fail) {
                int status;
                memset(&glyph, 0xa5, sizeof(glyph));
                g_attempts = 0u;
                g_fail_at = fail;
                g_fail_enabled = 1;
                status = qw_pdf_type1_glyph_outline(program, used,
                                                    alloc_gids[index], &glyph);
                g_fail_enabled = 0;
                if (status != 0 || glyph.x != NULL || glyph.y != NULL ||
                    glyph.contour_end != NULL || glyph.count != 0u ||
                    glyph.contour_count != 0u) {
                    fprintf(stderr,
                            "allocation failure %u of %u for gid %u was not "
                            "cleaned up\n",
                            fail, total, alloc_gids[index]);
                    g_failures++;
                }
                qw_pdf_type1_glyph_free(&glyph);
            }
        }
    }
#endif

    if (g_failures != 0) {
        fprintf(stderr, "pdf_type1_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("pdf_type1_test: ok\n");
    return 0;
}
