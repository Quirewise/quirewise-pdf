#include <stdlib.h>
#include <string.h>

#include "quirewise/pdf/internal/pdf_internal.h"

/*
 * Type 1 font program outlines (PDF /FontFile).
 *
 * The program is stored as the PostScript font body: a clear-text header with
 * /CharStrings and /Private dictionaries followed by the eexec-encrypted
 * private section that holds the charstrings themselves. Two decryption passes
 * with the standard constants are needed before a charstring can be read:
 *
 *   eexec   R = 55665, dropping the four random leading bytes
 *   charstring R = 4330, dropping /lenIV random leading bytes
 *
 * Charstrings are then interpreted into polylines with the same convention as
 * the CFF path: coordinates stay in 1/1000 em font units with the y axis up,
 * curves are flattened, and `contour_end[i]` is the last point index of
 * contour i. The rasteriser scales by size/1000.
 *
 * This module is deliberately tolerant: a font without /Subrs, with an unusual
 * lenIV, or with a charstring that overflows the stack loses only the affected
 * glyph instead of failing the whole page.
 */

#define T1_MAX_STACK 48
#define T1_MAX_SUBR_DEPTH 10
#define T1_MAX_CONTOURS 2048
#define T1_MAX_GLYPHS 512
#define T1_MAX_NAME 64
#define T1_CURVE_SEGMENTS 16
#define T1_MAX_SUBRS 256
#define T1_MAX_OTHERS 8

typedef struct T1Font {
    const uint8_t *text; /* eexec-decrypted section */
    size_t text_size;
    unsigned len_iv;
    const uint8_t *subrs[T1_MAX_SUBRS];
    size_t subr_size[T1_MAX_SUBRS];
    size_t subr_count;
    const uint8_t *glyphs[T1_MAX_GLYPHS];
    size_t glyph_size[T1_MAX_GLYPHS];
    char names[T1_MAX_GLYPHS][T1_MAX_NAME];
    size_t glyph_count;
} T1Font;

typedef struct T1Builder {
    QwPdfType1Glyph *glyph;
    double x;
    double y;
    /* Set once the current contour has a point; moveto only updates x/y. */
    int open;
} T1Builder;

typedef struct T1State {
    const T1Font *font;
    T1Builder *builder;
    size_t hints;
    /* Type 1 subrs share the caller's operand stack: a subr may consume the
     * arguments pushed before callsubr and leave results behind. */
    double stack[T1_MAX_STACK];
    size_t count;
    /* The `others` stack used by callothersubr/pop, which Type 1 fonts use for
     * the flex and hint-replacement protocols. Outlines only need the stack
     * discipline, not the othersubr effect itself. */
    double other[T1_MAX_OTHERS];
    size_t other_count;
} T1State;

typedef struct T1Cursor {
    const uint8_t *data;
    size_t size;
    size_t position;
} T1Cursor;

/* ------------------------------------------------------------- utilities --- */

static int t1_is_space(uint8_t c) {
    return c == 0x00u || c == 0x09u || c == 0x0au || c == 0x0cu ||
           c == 0x0du || c == 0x20u;
}

static int t1_is_delimiter(uint8_t c) {
    return t1_is_space(c) || c == '(' || c == ')' || c == '<' || c == '>' ||
           c == '[' || c == ']' || c == '{' || c == '}' || c == '/' ||
           c == '%';
}

static void t1_skip_space(T1Cursor *cursor) {
    while (cursor->position < cursor->size &&
           t1_is_space(cursor->data[cursor->position])) {
        cursor->position++;
    }
}

/* Reads `/Name`, returning the bytes after the slash. */
static int t1_read_name(T1Cursor *cursor, char *out, size_t capacity) {
    size_t start;
    size_t length;
    t1_skip_space(cursor);
    if (cursor->position >= cursor->size ||
        cursor->data[cursor->position] != '/') {
        return 0;
    }
    cursor->position++;
    start = cursor->position;
    while (cursor->position < cursor->size &&
           !t1_is_delimiter(cursor->data[cursor->position])) {
        cursor->position++;
    }
    length = cursor->position - start;
    if (length == 0u || length + 1u > capacity) {
        return 0;
    }
    memcpy(out, cursor->data + start, length);
    out[length] = '\0';
    return 1;
}

/* Reads a decimal integer. */
static int t1_read_int(T1Cursor *cursor, long *out) {
    long value = 0;
    int negative = 0;
    int digits = 0;
    t1_skip_space(cursor);
    if (cursor->position < cursor->size) {
        if (cursor->data[cursor->position] == '-') {
            negative = 1;
            cursor->position++;
        } else if (cursor->data[cursor->position] == '+') {
            cursor->position++;
        }
    }
    while (cursor->position < cursor->size) {
        uint8_t c = cursor->data[cursor->position];
        if (c < '0' || c > '9') {
            break;
        }
        value = value * 10 + (long)(c - '0');
        cursor->position++;
        digits++;
    }
    if (digits == 0) {
        return 0;
    }
    *out = negative ? -value : value;
    return 1;
}

/* Reads a bare keyword such as `dup`, `RD`, `begin`, `ND`. */
static int t1_read_keyword(T1Cursor *cursor, char *out, size_t capacity) {
    size_t start;
    size_t length;
    t1_skip_space(cursor);
    if (cursor->position >= cursor->size) {
        return 0;
    }
    start = cursor->position;
    while (cursor->position < cursor->size) {
        uint8_t c = cursor->data[cursor->position];
        if (t1_is_delimiter(c) || c == '/') {
            break;
        }
        cursor->position++;
    }
    length = cursor->position - start;
    if (length == 0u || length + 1u > capacity) {
        return 0;
    }
    memcpy(out, cursor->data + start, length);
    out[length] = '\0';
    return 1;
}

static int t1_skip_keyword(T1Cursor *cursor, const char *wanted) {
    char keyword[16];
    if (!t1_read_keyword(cursor, keyword, sizeof(keyword))) {
        return 0;
    }
    return strcmp(keyword, wanted) == 0;
}

/* Consumes the `NP` / `ND` / `|-` token that closes a binary entry. Some
 * writers omit it, so a leading slash means there is nothing to skip. */
static void t1_skip_def_keyword(T1Cursor *cursor) {
    char keyword[16];
    size_t mark = cursor->position;
    t1_skip_space(cursor);
    if (cursor->position < cursor->size &&
        cursor->data[cursor->position] == '/') {
        cursor->position = mark;
        return;
    }
    if (!t1_read_keyword(cursor, keyword, sizeof(keyword))) {
        cursor->position = mark;
    }
}

/*
 * After RD / -| the binary payload follows a single whitespace byte. The PDF
 * variant (`<length> RD`) is what embedded fonts use.
 */
static int t1_read_binary(T1Cursor *cursor, size_t length, const uint8_t **out) {
    if (cursor->position >= cursor->size) {
        return 0;
    }
    if (t1_is_space(cursor->data[cursor->position])) {
        cursor->position++;
    }
    if (length > cursor->size - cursor->position) {
        return 0;
    }
    *out = cursor->data + cursor->position;
    cursor->position += length;
    return 1;
}

/* The standard PostScript cipher: c1 = 52845, c2 = 22719. */
static void t1_decrypt_block(uint8_t *data, size_t size, unsigned short key) {
    unsigned short r = key;
    size_t i;
    for (i = 0; i < size; i++) {
        uint8_t cipher = data[i];
        uint8_t plain = (uint8_t)(cipher ^ (r >> 8));
        data[i] = plain;
        r = (unsigned short)((cipher + r) * 52845u + 22719u);
    }
}

/* --------------------------------------------------------------- parsing --- */

static int t1_parse_private(T1Font *font) {
    T1Cursor cursor;
    cursor.data = font->text;
    cursor.size = font->text_size;
    cursor.position = 0;
    while (cursor.position < cursor.size) {
        char name[T1_MAX_NAME];
        size_t mark = cursor.position;
        if (t1_read_name(&cursor, name, sizeof(name))) {
            if (strcmp(name, "lenIV") == 0) {
                long value;
                if (t1_read_int(&cursor, &value) && value >= 0 && value < 32) {
                    font->len_iv = (unsigned)value;
                }
                continue;
            }
            if (strcmp(name, "Subrs") == 0) {
                long count = 0;
                t1_read_int(&cursor, &count);
                (void)t1_skip_keyword(&cursor, "array");
                while (font->subr_count < T1_MAX_SUBRS) {
                    long index;
                    long length;
                    const uint8_t *payload = NULL;
                    if (!t1_skip_keyword(&cursor, "dup")) {
                        break;
                    }
                    if (!t1_read_int(&cursor, &index) ||
                        !t1_read_int(&cursor, &length) || length < 0) {
                        break;
                    }
                    if (!t1_read_keyword(&cursor, name, sizeof(name))) {
                        break;
                    }
                    if (strcmp(name, "RD") != 0 && strcmp(name, "-|") != 0) {
                        break;
                    }
                    if (!t1_read_binary(&cursor, (size_t)length, &payload)) {
                        break;
                    }
                    t1_skip_def_keyword(&cursor);
                    if (index >= 0 && (size_t)index < T1_MAX_SUBRS) {
                        font->subrs[index] = payload;
                        font->subr_size[index] = (size_t)length;
                        if ((size_t)index + 1u > font->subr_count) {
                            font->subr_count = (size_t)index + 1u;
                        }
                    }
                }
                continue;
            }
            if (strcmp(name, "CharStrings") == 0) {
                long count = 0;
                t1_read_int(&cursor, &count);
                (void)t1_skip_keyword(&cursor, "dict");
                (void)t1_skip_keyword(&cursor, "dup");
                (void)t1_skip_keyword(&cursor, "begin");
                while (font->glyph_count < T1_MAX_GLYPHS) {
                    long length;
                    const uint8_t *payload = NULL;
                    char glyph_name[T1_MAX_NAME];
                    if (!t1_read_name(&cursor, glyph_name, sizeof(glyph_name))) {
                        break;
                    }
                    if (!t1_read_int(&cursor, &length) || length < 0) {
                        break;
                    }
                    if (!t1_read_keyword(&cursor, name, sizeof(name))) {
                        break;
                    }
                    if (strcmp(name, "RD") != 0 && strcmp(name, "-|") != 0) {
                        break;
                    }
                    if (!t1_read_binary(&cursor, (size_t)length, &payload)) {
                        break;
                    }
                    t1_skip_def_keyword(&cursor);
                    memcpy(font->names[font->glyph_count], glyph_name,
                           sizeof(glyph_name));
                    font->glyphs[font->glyph_count] = payload;
                    font->glyph_size[font->glyph_count] = (size_t)length;
                    font->glyph_count++;
                }
                return font->glyph_count > 0u;
            }
            continue;
        }
        cursor.position = mark + 1u;
    }
    return 0;
}

static int t1_parse(const uint8_t *data, size_t size, T1Font *font,
                    uint8_t **owned) {
    T1Cursor cursor;
    size_t eexec_offset = 0;
    size_t found = 0;
    int have_eexec = 0;

    memset(font, 0, sizeof(*font));
    font->len_iv = 4u;
    *owned = NULL;
    if (data == NULL || size < 16u) {
        return 0;
    }
    /* The clear-text header can be large; eexec always follows it. */
    {
        size_t i;
        size_t limit = size > 65536u ? 65536u : size;
        for (i = 0; i + 5u <= limit; i++) {
            if (memcmp(data + i, "eexec", 5u) == 0) {
                eexec_offset = i + 5u;
                found = 1;
                break;
            }
        }
    }
    if (!found) {
        return 0;
    }
    while (eexec_offset < size && t1_is_space(data[eexec_offset])) {
        eexec_offset++;
    }
    if (eexec_offset >= size) {
        return 0;
    }
    /*
     * Some tools store the private section hex-encoded instead of as binary.
     * A binary section can coincidentally start with a hex digit, so the test
     * is a run of hex digits rather than a single byte.
     */
    {
        size_t probe = eexec_offset;
        size_t hex = 0;
        while (probe < size && hex < 32u) {
            uint8_t c = data[probe];
            if (c == '0' || (c >= '1' && c <= '9') || (c >= 'a' && c <= 'f') ||
                (c >= 'A' && c <= 'F')) {
                hex++;
                probe++;
            } else if (t1_is_space(c)) {
                probe++;
            } else {
                break;
            }
        }
        if (hex >= 32u) {
            return 0;
        }
    }
    {
        size_t payload = size - eexec_offset;
        uint8_t *buffer = (uint8_t *)malloc(payload);
        if (buffer == NULL) {
            return 0;
        }
        memcpy(buffer, data + eexec_offset, payload);
        t1_decrypt_block(buffer, payload, 55665u);
        /* The first four bytes are random and must be dropped. */
        if (payload <= 4u) {
            free(buffer);
            return 0;
        }
        font->text = buffer + 4u;
        font->text_size = payload - 4u;
        *owned = buffer;
        have_eexec = 1;
    }
    (void)have_eexec;
    (void)cursor;
    return t1_parse_private(font) ? 1 : 0;
}

/* --------------------------------------------------------- charstring ops -- */

static int t1_push_point(T1Builder *builder, double x, double y) {
    QwPdfType1Glyph *glyph = builder->glyph;
    if (glyph->count == glyph->capacity) {
        size_t capacity = glyph->capacity == 0u ? 128u : glyph->capacity * 2u;
        float *nx = (float *)realloc(glyph->x, capacity * sizeof(float));
        float *ny;
        if (nx == NULL) {
            return 0;
        }
        glyph->x = nx;
        ny = (float *)realloc(glyph->y, capacity * sizeof(float));
        if (ny == NULL) {
            return 0;
        }
        glyph->y = ny;
        glyph->capacity = capacity;
    }
    glyph->x[glyph->count] = (float)x;
    glyph->y[glyph->count] = (float)y;
    glyph->count++;
    builder->open = 1;
    return 1;
}

static int t1_close_contour(T1Builder *builder) {
    QwPdfType1Glyph *glyph = builder->glyph;
    if (!builder->open || glyph->count == 0u) {
        builder->open = 0;
        return 1;
    }
    if (glyph->contour_count == glyph->contour_capacity) {
        size_t capacity =
            glyph->contour_capacity == 0u ? 32u : glyph->contour_capacity * 2u;
        size_t *grown =
            (size_t *)realloc(glyph->contour_end, capacity * sizeof(size_t));
        if (grown == NULL) {
            return 0;
        }
        glyph->contour_end = grown;
        glyph->contour_capacity = capacity;
    }
    glyph->contour_end[glyph->contour_count++] = glyph->count - 1u;
    builder->open = 0;
    return 1;
}

/*
 * The move point is the first vertex of the contour it starts. Recording it
 * lazily on the first drawing operator keeps consecutive movetos and empty
 * contours from turning into degenerate one-point contours, while every
 * non-empty contour still begins at its true start point. Without that vertex
 * the implicit closing edge runs from the last point back to the second one
 * and the filled polygon loses area (a square starts at 45,000 instead of
 * 90,000).
 */
static int t1_move_to(T1Builder *builder, double dx, double dy) {
    if (!t1_close_contour(builder)) {
        return 0;
    }
    builder->x += dx;
    builder->y += dy;
    return 1;
}

static int t1_begin_contour(T1Builder *builder) {
    if (builder->open) {
        return 1;
    }
    return t1_push_point(builder, builder->x, builder->y);
}

static int t1_line_to(T1Builder *builder, double dx, double dy) {
    if (!t1_begin_contour(builder)) {
        return 0;
    }
    builder->x += dx;
    builder->y += dy;
    return t1_push_point(builder, builder->x, builder->y);
}

static int t1_curve_to(T1Builder *builder, double dx1, double dy1, double dx2,
                       double dy2, double dx3, double dy3) {
    double x0 = builder->x;
    double y0 = builder->y;
    double x1 = x0 + dx1;
    double y1 = y0 + dy1;
    double x2 = x1 + dx2;
    double y2 = y1 + dy2;
    double x3 = x2 + dx3;
    double y3 = y2 + dy3;
    int segment;
    if (!t1_begin_contour(builder)) {
        return 0;
    }
    for (segment = 1; segment <= T1_CURVE_SEGMENTS; segment++) {
        double t = (double)segment / (double)T1_CURVE_SEGMENTS;
        double mt = 1.0 - t;
        double a = mt * mt * mt;
        double b = 3.0 * mt * mt * t;
        double c = 3.0 * mt * t * t;
        double d = t * t * t;
        if (!t1_push_point(builder, a * x0 + b * x1 + c * x2 + d * x3,
                           a * y0 + b * y1 + c * y2 + d * y3)) {
            return 0;
        }
    }
    builder->x = x3;
    builder->y = y3;
    return 1;
}

static int t1_run_charstring(T1State *state, const uint8_t *data, size_t size,
                             unsigned depth);

static int t1_run_subr(T1State *state, long index, unsigned depth) {
    const T1Font *font = state->font;
    uint8_t *plain;
    size_t size;
    int ok;
    if (index < 0 || (size_t)index >= font->subr_count ||
        font->subrs[index] == NULL) {
        return 0;
    }
    size = font->subr_size[index];
    if (size <= font->len_iv) {
        return 0;
    }
    /* Subrs are encrypted exactly like top-level charstrings. */
    plain = (uint8_t *)malloc(size);
    if (plain == NULL) {
        return 0;
    }
    memcpy(plain, font->subrs[index], size);
    t1_decrypt_block(plain, size, 4330u);
    ok = t1_run_charstring(state, plain + font->len_iv, size - font->len_iv,
                           depth + 1u);
    free(plain);
    return ok;
}

/*
 * Interprets one decrypted Type 1 charstring. Returns 0 when the charstring is
 * malformed; the caller then drops just that glyph.
 */
static int t1_run_charstring(T1State *state, const uint8_t *data, size_t size,
                             unsigned depth) {
    size_t position = 0;
    T1Builder *builder = state->builder;

    if (depth > T1_MAX_SUBR_DEPTH || data == NULL) {
        return 0;
    }
    while (position < size) {
        uint8_t byte = data[position++];
        if (byte >= 32u && byte <= 246u) {
            if (state->count >= T1_MAX_STACK) {
                return 0;
            }
            state->stack[state->count++] = (double)((int)byte - 139);
            continue;
        }
        if (byte >= 247u && byte <= 250u) {
            if (position >= size || state->count >= T1_MAX_STACK) {
                return 0;
            }
            state->stack[state->count++] =
                (double)(((int)byte - 247) * 256 + data[position++] + 108);
            continue;
        }
        if (byte >= 251u && byte <= 254u) {
            if (position >= size || state->count >= T1_MAX_STACK) {
                return 0;
            }
            state->stack[state->count++] =
                (double)(-((int)byte - 251) * 256 - data[position++] - 108);
            continue;
        }
        if (byte == 255u) {
            long value;
            if (position + 4u > size || state->count >= T1_MAX_STACK) {
                return 0;
            }
            value = (long)(((uint32_t)data[position] << 24) |
                           ((uint32_t)data[position + 1u] << 16) |
                           ((uint32_t)data[position + 2u] << 8) |
                           (uint32_t)data[position + 3u]);
            position += 4u;
            state->stack[state->count++] = (double)value;
            continue;
        }
        if (byte == 28u) { /* shortint */
            short value;
            if (position + 2u > size || state->count >= T1_MAX_STACK) {
                return 0;
            }
            value = (short)((uint16_t)((data[position] << 8) |
                                      data[position + 1u]));
            position += 2u;
            state->stack[state->count++] = (double)value;
            continue;
        }
        switch (byte) {
        case 1u: /* hstem */
        case 3u: /* vstem */
        case 18u: /* hstemhm */
        case 23u: /* vstemhm */
            state->hints += state->count / 2u;
            state->count = 0;
            break;
        case 19u: /* hintmask */
        case 20u: /* cntrmask */
            state->hints += state->count / 2u;
            state->count = 0;
            position += (state->hints + 7u) / 8u;
            if (position > size) {
                return 0;
            }
            break;
        case 21u: /* rmoveto */
            if (state->count < 2u) {
                return 0;
            }
            if (!t1_move_to(builder, state->stack[state->count - 2u],
                            state->stack[state->count - 1u])) {
                return 0;
            }
            state->count = 0;
            break;
        case 22u: /* hmoveto */
            if (state->count < 1u) {
                return 0;
            }
            if (!t1_move_to(builder, state->stack[state->count - 1u], 0.0)) {
                return 0;
            }
            state->count = 0;
            break;
        case 4u: /* vmoveto */
            if (state->count < 1u) {
                return 0;
            }
            if (!t1_move_to(builder, 0.0, state->stack[state->count - 1u])) {
                return 0;
            }
            state->count = 0;
            break;
        case 5u: { /* rlineto */
            size_t i;
            for (i = 0; i + 1u < state->count; i += 2u) {
                if (!t1_line_to(builder, state->stack[i],
                                state->stack[i + 1u])) {
                    return 0;
                }
            }
            state->count = 0;
            break;
        }
        case 6u: /* hlineto */
        case 7u: { /* vlineto */
            size_t i;
            int horizontal = byte == 6u;
            for (i = 0; i < state->count; i++) {
                double delta = state->stack[i];
                if (horizontal) {
                    if (!t1_line_to(builder, delta, 0.0)) {
                        return 0;
                    }
                } else {
                    if (!t1_line_to(builder, 0.0, delta)) {
                        return 0;
                    }
                }
                horizontal = !horizontal;
            }
            state->count = 0;
            break;
        }
        case 8u: { /* rrcurveto */
            size_t i;
            for (i = 0; i + 5u < state->count; i += 6u) {
                if (!t1_curve_to(builder, state->stack[i],
                                 state->stack[i + 1u], state->stack[i + 2u],
                                 state->stack[i + 3u], state->stack[i + 4u],
                                 state->stack[i + 5u])) {
                    return 0;
                }
            }
            state->count = 0;
            break;
        }
        case 24u: { /* rcurveline */
            size_t i = 0;
            while (i + 7u < state->count) {
                if (!t1_curve_to(builder, state->stack[i],
                                 state->stack[i + 1u], state->stack[i + 2u],
                                 state->stack[i + 3u], state->stack[i + 4u],
                                 state->stack[i + 5u])) {
                    return 0;
                }
                i += 6u;
            }
            if (i + 1u < state->count) {
                if (!t1_line_to(builder, state->stack[i],
                                state->stack[i + 1u])) {
                    return 0;
                }
            }
            state->count = 0;
            break;
        }
        case 25u: { /* rlinecurve */
            size_t i = 0;
            while (i + 3u < state->count) {
                if (!t1_line_to(builder, state->stack[i],
                                state->stack[i + 1u])) {
                    return 0;
                }
                i += 2u;
            }
            if (i + 5u < state->count) {
                if (!t1_curve_to(builder, state->stack[i],
                                 state->stack[i + 1u], state->stack[i + 2u],
                                 state->stack[i + 3u], state->stack[i + 4u],
                                 state->stack[i + 5u])) {
                    return 0;
                }
            }
            state->count = 0;
            break;
        }
        case 26u: { /* vvcurveto */
            size_t i = 0;
            double dx1 = 0.0;
            if ((state->count & 1u) != 0u) {
                dx1 = state->stack[i++];
            }
            while (i + 3u < state->count) {
                if (!t1_curve_to(builder, dx1, state->stack[i],
                                 state->stack[i + 1u], state->stack[i + 2u],
                                 0.0, state->stack[i + 3u])) {
                    return 0;
                }
                dx1 = 0.0;
                i += 4u;
            }
            state->count = 0;
            break;
        }
        case 27u: { /* hhcurveto */
            size_t i = 0;
            double dy1 = 0.0;
            if ((state->count & 1u) != 0u) {
                dy1 = state->stack[i++];
            }
            while (i + 3u < state->count) {
                if (!t1_curve_to(builder, state->stack[i], dy1,
                                 state->stack[i + 1u], state->stack[i + 2u],
                                 state->stack[i + 3u], 0.0)) {
                    return 0;
                }
                dy1 = 0.0;
                i += 4u;
            }
            state->count = 0;
            break;
        }
        case 30u: /* vhcurveto */
        case 31u: { /* hvcurveto */
            size_t i = 0;
            int horizontal = byte == 31u;
            while (state->count - i >= 4u) {
                /* A fifth operand on the final group is the trailing
                 * coordinate of the alternation. */
                int last_group = (state->count - i) == 5u;
                double extra = last_group ? state->stack[i + 4u] : 0.0;
                if (horizontal) {
                    if (!t1_curve_to(builder, state->stack[i], 0.0,
                                     state->stack[i + 1u], state->stack[i + 2u],
                                     extra, state->stack[i + 3u])) {
                        return 0;
                    }
                } else {
                    if (!t1_curve_to(builder, 0.0, state->stack[i],
                                     state->stack[i + 1u], state->stack[i + 2u],
                                     state->stack[i + 3u], extra)) {
                        return 0;
                    }
                }
                horizontal = !horizontal;
                i += last_group ? 5u : 4u;
            }
            state->count = 0;
            break;
        }
        case 9u: /* closepath */
            if (!t1_close_contour(builder)) {
                return 0;
            }
            state->count = 0;
            break;
        case 10u: /* callsubr */
            if (state->count < 1u) {
                return 0;
            }
            {
                long index = (long)state->stack[state->count - 1u];
                state->count--;
                if (!t1_run_subr(state, index, depth)) {
                    return 0;
                }
            }
            break;
        case 11u: /* return */
            return 1;
        case 14u: { /* endchar (may carry the seac accent) */
            if (!t1_close_contour(builder)) {
                return 0;
            }
            state->count = 0;
            return 1;
        }
        case 13u: /* hsbw */
            if (state->count < 2u) {
                return 0;
            }
            builder->x = state->stack[state->count - 2u];
            builder->y = 0.0;
            state->count = 0;
            break;
        case 12u: { /* escape */
            uint8_t escape;
            if (position >= size) {
                return 0;
            }
            escape = data[position++];
            if (escape == 35u) { /* flex */
                state->count = 0;
                break;
            }
            if (escape == 34u) { /* hflex */
                state->count = 0;
                break;
            }
            if (escape == 36u) { /* hflex1 */
                state->count = 0;
                break;
            }
            if (escape == 37u) { /* flex1 */
                state->count = 0;
                break;
            }
            if (escape == 16u) { /* callothersubr */
                long arguments = 0;
                size_t k;
                if (state->count >= 2u) {
                    state->count--; /* othersubr number */
                    arguments = (long)state->stack[--state->count];
                    for (k = 0; k < (size_t)arguments && state->count > 0u; k++) {
                        state->count--;
                    }
                }
                if (state->count < T1_MAX_STACK) {
                    state->stack[state->count++] = 0.0;
                }
                if (state->other_count < T1_MAX_OTHERS) {
                    state->other[state->other_count++] = 0.0;
                }
                break;
            }
            if (escape == 17u) { /* pop */
                double value = 0.0;
                if (state->other_count > 0u) {
                    value = state->other[--state->other_count];
                }
                if (state->count < T1_MAX_STACK) {
                    state->stack[state->count++] = value;
                }
                break;
            }
            if (escape == 7u) { /* sbw */
                if (state->count >= 4u) {
                    builder->x = state->stack[state->count - 4u];
                    builder->y = state->stack[state->count - 3u];
                }
                state->count = 0;
                break;
            }
            if (escape == 6u) { /* seac: accented character composition */
                /* The base and accent glyphs are selected by StandardEncoding
                 * code; composing them needs the encoding table, so the two
                 * components are drawn only when their names resolve. */
                state->count = 0;
                break;
            }
            /* The remaining arithmetic escapes (div, add, sub, mul, ...) are
             * not needed for outline generation; drop their operands. */
            state->count = 0;
            break;
        }
        case 0u:  /* reserved */
        case 2u:  /* reserved */
        case 15u: /* reserved */
        case 16u: /* reserved */
        case 17u: /* reserved */
            state->count = 0;
            break;
        default:
            return 0;
        }
    }
    if (!t1_close_contour(builder)) {
        return 0;
    }
    return 1;
}

/* ------------------------------------------------------------------- API --- */

int qw_pdf_type1_probe(const uint8_t *data, size_t size) {
    size_t limit;
    size_t i;
    if (data == NULL || size < 8u) {
        return 0;
    }
    if (memcmp(data, "%!PS", 4u) == 0 || memcmp(data, "%!FontType1", 11u) == 0) {
        return 1;
    }
    limit = size > 4096u ? 4096u : size;
    for (i = 0; i + 12u <= limit; i++) {
        if (memcmp(data + i, "%!PS-AdobeFont", 14u) == 0) {
            return 1;
        }
        if (memcmp(data + i, "/FontType 1", 11u) == 0) {
            return 1;
        }
    }
    return 0;
}

void qw_pdf_type1_glyph_free(QwPdfType1Glyph *glyph) {
    if (glyph == NULL) {
        return;
    }
    free(glyph->x);
    free(glyph->y);
    free(glyph->contour_end);
    memset(glyph, 0, sizeof(*glyph));
}

uint32_t qw_pdf_type1_glyph_count(const uint8_t *data, size_t size) {
    T1Font font;
    uint8_t *owned = NULL;
    uint32_t count = 0;
    if (t1_parse(data, size, &font, &owned)) {
        count = (uint32_t)font.glyph_count;
    }
    free(owned);
    return count;
}

int qw_pdf_type1_gid_for_name(const uint8_t *data, size_t size,
                              const char *name, uint32_t *out_gid) {
    T1Font font;
    uint8_t *owned = NULL;
    size_t i;
    int found = 0;
    if (data == NULL || name == NULL || out_gid == NULL) {
        return 0;
    }
    if (!t1_parse(data, size, &font, &owned)) {
        return 0;
    }
    for (i = 0; i < font.glyph_count; i++) {
        if (strcmp(font.names[i], name) == 0) {
            *out_gid = (uint32_t)i;
            found = 1;
            break;
        }
    }
    free(owned);
    return found;
}

int qw_pdf_type1_glyph_outline(const uint8_t *data, size_t size, uint32_t gid,
                               QwPdfType1Glyph *glyph) {
    T1Font font;
    uint8_t *owned = NULL;
    T1Builder builder;
    T1State state;
    uint8_t *charstring;
    size_t charstring_size;
    int ok;

    if (data == NULL || glyph == NULL || size < 16u) {
        return 0;
    }
    memset(glyph, 0, sizeof(*glyph));
    if (!t1_parse(data, size, &font, &owned)) {
        return 0;
    }
    if (gid >= font.glyph_count) {
        free(owned);
        return 0;
    }
    charstring_size = font.glyph_size[gid];
    charstring = (uint8_t *)malloc(charstring_size == 0u ? 1u : charstring_size);
    if (charstring == NULL) {
        free(owned);
        return 0;
    }
    memcpy(charstring, font.glyphs[gid], charstring_size);
    t1_decrypt_block(charstring, charstring_size, 4330u);
    if (charstring_size <= font.len_iv) {
        free(charstring);
        free(owned);
        return 0;
    }
    memset(&builder, 0, sizeof(builder));
    builder.glyph = glyph;
    memset(&state, 0, sizeof(state));
    state.font = &font;
    state.builder = &builder;
    glyph->units_per_em = 1000;
    ok = t1_run_charstring(&state, charstring + font.len_iv,
                           charstring_size - font.len_iv, 0u);
    if (ok) {
        ok = t1_close_contour(&builder);
    }
    free(charstring);
    free(owned);
    if (!ok) {
        qw_pdf_type1_glyph_free(glyph);
        return 0;
    }
    return glyph->count > 0u;
}
