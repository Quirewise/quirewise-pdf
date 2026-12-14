#include "pdf_cff_glyph.h"

#include <stdlib.h>
#include <string.h>

#define CFF_MAX_OPERANDS 48
#define CFF_MAX_STACK 513
#define CFF_MAX_SUBR_DEPTH 10
#define CFF_CURVE_STEPS 8

typedef struct CffIndex {
    size_t offset;
    size_t length;
    size_t count;
    size_t data_offset;
} CffIndex;

typedef struct CffContext {
    const uint8_t *data;
    size_t size;
    size_t char_strings;
    size_t char_strings_count;
    size_t global_subrs;
    size_t global_subr_count;
    size_t local_subrs;
    size_t local_subr_count;
    size_t private_offset;
    int global_bias;
    int local_bias;
    size_t default_width;
    size_t nominal_width;
    double matrix[6];
} CffContext;

typedef struct CffStack {
    double values[CFF_MAX_STACK];
    size_t count;
} CffStack;

typedef struct CffSink {
    QwPdfCffGlyph *glyph;
    double x;
    double y;
    double start_x;
    double start_y;
    int have_start;
    int contour_started;
} CffSink;


static int cff_read_index(const uint8_t *data, size_t size, size_t offset,
                          CffIndex *index) {
    size_t count;
    size_t off_size;
    size_t i;
    size_t data_start;
    size_t total = 0u;
    if (offset + 2u > size) {
        return 0;
    }
    count = ((size_t)data[offset] << 8) | data[offset + 1u];
    if (count == 0u) {
        index->count = 0u;
        index->offset = offset;
        index->data_offset = offset + 2u;
        index->length = 2u;
        return 1;
    }
    off_size = data[offset + 2u];
    if (off_size < 1u || off_size > 4u) {
        return 0;
    }
    index->offset = offset;
    index->count = count;
    index->data_offset = offset + 3u + (count + 1u) * off_size;
    data_start = index->data_offset;
    for (i = 0u; i < count; ++i) {
        size_t entry = offset + 3u + i * off_size;
        size_t next;
        size_t j;
        size_t value = 0u;
        size_t value_next = 0u;
        if (entry + off_size * 2u > size) {
            return 0;
        }
        for (j = 0u; j < off_size; ++j) {
            value = (value << 8) | data[entry + j];
            value_next = (value_next << 8) | data[entry + off_size + j];
        }
        next = value_next;
        if (next < value || next < 1u ||
            (size_t)(next - 1u) > size - data_start) {
            return 0;
        }
        total = next;
    }
    if (total < 1u) {
        return 0;
    }
    /* INDEX offsets are 1-based: the payload is (last_offset - 1) octets. */
    index->length = data_start + (total - 1u) - offset;
    return 1;
}

static int cff_index_get(const uint8_t *data, size_t size,
                         const CffIndex *index, size_t position,
                         const uint8_t **out_data, size_t *out_size) {
    size_t off_size;
    size_t entry;
    size_t start;
    size_t end;
    size_t i;
    size_t value = 0u;
    if (position >= index->count) {
        return 0;
    }
    off_size = data[index->offset + 2u];
    entry = index->offset + 3u + position * off_size;
    for (i = 0u; i < off_size; ++i) {
        value = (value << 8) | data[entry + i];
    }
    start = value;
    value = 0u;
    entry += off_size;
    for (i = 0u; i < off_size; ++i) {
        value = (value << 8) | data[entry + i];
    }
    end = value;
    if (end < start || start < 1u || end - 1u > size - index->data_offset) {
        return 0;
    }
    *out_data = data + index->data_offset + (start - 1u);
    *out_size = end - start;
    return 1;
}

/* Parses a DICT entry value (number) at *position. Returns 1 on success. */
static int cff_dict_number(const uint8_t *data, size_t size, size_t *position,
                           double *out) {
    uint8_t b0;
    if (*position >= size) {
        return 0;
    }
    b0 = data[*position];
    if (b0 == 30) { /* real number */
        char buffer[64];
        size_t length = 0u;
        size_t cursor = *position + 1u;
        for (;;) {
            uint8_t byte;
            int nibble;
            if (cursor >= size || length + 2u >= sizeof(buffer)) {
                return 0;
            }
            byte = data[cursor++];
            for (nibble = 0; nibble < 2; ++nibble) {
                int value = nibble == 0 ? (byte >> 4) : (byte & 0x0F);
                if (value == 0x0F) {
                    buffer[length] = '\0';
                    *out = strtod(buffer, NULL);
                    *position = cursor;
                    return 1;
                }
                if (value <= 9) {
                    buffer[length++] = (char)('0' + value);
                } else if (value == 0x0A) {
                    buffer[length++] = '.';
                } else if (value == 0x0B) {
                    buffer[length++] = 'e';
                } else if (value == 0x0C) {
                    buffer[length++] = 'e';
                    buffer[length++] = '-';
                } else if (value == 0x0D) {
                    /* reserved */
                } else if (value == 0x0E) {
                    buffer[length++] = '-';
                }
            }
        }
    }
    if (b0 == 28) {
        if (*position + 3u > size) {
            return 0;
        }
        *out = (double)(int16_t)((data[*position + 1u] << 8) |
                                 data[*position + 2u]);
        *position += 3u;
        return 1;
    }
    if (b0 >= 32 && b0 <= 246) {
        *out = (double)((int)b0 - 139);
        *position += 1u;
        return 1;
    }
    if (b0 >= 247 && b0 <= 250) {
        if (*position + 2u > size) {
            return 0;
        }
        *out = (double)(((int)b0 - 247) * 256 + data[*position + 1u] + 108);
        *position += 2u;
        return 1;
    }
    if (b0 >= 251 && b0 <= 254) {
        if (*position + 2u > size) {
            return 0;
        }
        *out = (double)(-((int)b0 - 251) * 256 - data[*position + 1u] - 108);
        *position += 2u;
        return 1;
    }
    if (b0 == 29) {
        if (*position + 5u > size) {
            return 0;
        }
        *out = (double)(int32_t)(((uint32_t)data[*position + 1u] << 24) |
                                 ((uint32_t)data[*position + 2u] << 16) |
                                 ((uint32_t)data[*position + 3u] << 8) |
                                 (uint32_t)data[*position + 4u]);
        *position += 5u;
        return 1;
    }
    return 0;
}

/* Parses Top DICT operators of interest. */
static void cff_parse_top_dict(CffContext *context, const uint8_t *dict,
                               size_t size) {
    size_t position = 0u;
    double operands[CFF_MAX_OPERANDS];
    size_t operand_count = 0u;
    while (position < size) {
        uint8_t b0 = dict[position];
        if (b0 <= 21u) {
            /* operator */
            size_t operator = b0;
            position++;
            if (b0 == 12u) {
                if (position < size) {
                    operator = 1200u + dict[position];
                    position++;
                }
            }
            switch (operator) {
            case 17u: /* CharStrings */
                if (operand_count >= 1u) {
                    context->char_strings = (size_t)operands[0];
                }
                break;
            case 18u: /* Private: size, offset */
                if (operand_count >= 2u) {
                    size_t private_size = (size_t)operands[0];
                    size_t private_offset = (size_t)operands[1];
                    if (private_offset <= context->size &&
                        private_size <= context->size - private_offset) {
                        context->private_offset = private_offset;
                        {
                            /* The Private DICT lives in the CFF stream, not in
                             * the Top DICT buffer. */
                            const uint8_t *private_dict =
                                context->data + private_offset;
                            size_t cursor = 0u;
                            double priv_operands[CFF_MAX_OPERANDS];
                            size_t priv_count = 0u;
                            while (cursor < private_size) {
                                uint8_t pb0 = private_dict[cursor];
                                if (pb0 <= 21u) {
                                    size_t op = pb0;
                                    cursor++;
                                    if (pb0 == 12u &&
                                        cursor < private_size) {
                                        op = 1200u + private_dict[cursor];
                                        cursor++;
                                    }
                                    if (op == 19u && priv_count >= 1u) {
                                        context->local_subrs =
                                            private_offset +
                                            (size_t)priv_operands[0];
                                    }
                                    priv_count = 0u;
                                } else {
                                    double value;
                                    if (priv_count >= CFF_MAX_OPERANDS) {
                                        priv_count = 0u;
                                    }
                                    if (!cff_dict_number(private_dict,
                                                         private_size,
                                                         &cursor,
                                                         &value)) {
                                        cursor++;
                                        priv_count = 0u;
                                        continue;
                                    }
                                    priv_operands[priv_count++] = value;
                                }
                            }
                        }
                    }
                }
                break;
            case 19u: /* Subrs (inside Private DICT) */
                if (operand_count >= 1u) {
                    context->local_subrs = (size_t)operands[0];
                }
                break;
            case 20u: /* defaultWidthX */
                if (operand_count >= 1u) {
                    context->default_width = (size_t)operands[0];
                }
                break;
            case 21u: /* nominalWidthX */
                if (operand_count >= 1u) {
                    context->nominal_width = (size_t)operands[0];
                }
                break;
            case 1207u: /* FontMatrix */
                if (operand_count >= 6u) {
                    memcpy(context->matrix, operands, sizeof(context->matrix));
                }
                break;
            default:
                break;
            }
            operand_count = 0u;
        } else {
            double value;
            if (operand_count >= CFF_MAX_OPERANDS) {
                operand_count = 0u;
            }
            if (!cff_dict_number(dict, size, &position, &value)) {
                position++;
                operand_count = 0u;
                continue;
            }
            operands[operand_count++] = value;
        }
    }
}

/* Bounds lookup for global subrs index. */
static int cff_find_char_strings(const CffContext *context, CffIndex *out) {
    return cff_read_index(context->data, context->size, context->char_strings,
                          out);
}

static int cff_sink_line(CffSink *sink, double x, double y);

static int cff_sink_move(CffSink *sink, double x, double y) {
    /* The move point is the contour's first vertex: a filled outline needs it,
     * otherwise the closing edge runs from the last point back to the second
     * one and the polygon is clipped by a diagonal. */
    if (!cff_sink_line(sink, x, y)) {
        return 0;
    }
    sink->start_x = x;
    sink->start_y = y;
    sink->have_start = 1;
    sink->contour_started = 1;
    return 1;
}

static int cff_sink_line(CffSink *sink, double x, double y) {
    QwPdfCffGlyph *glyph = sink->glyph;
    if (glyph->count == glyph->capacity) {
        size_t capacity = glyph->capacity ? glyph->capacity * 2u : 64u;
        float *grown_x =
            (float *)realloc(glyph->x, capacity * sizeof(float));
        float *grown_y;
        if (grown_x == NULL) {
            return 0;
        }
        glyph->x = grown_x;
        grown_y = (float *)realloc(glyph->y, capacity * sizeof(float));
        if (grown_y == NULL) {
            return 0;
        }
        glyph->y = grown_y;
        glyph->capacity = capacity;
    }
    glyph->x[glyph->count] = (float)x;
    glyph->y[glyph->count] = (float)y;
    glyph->count++;
    sink->x = x;
    sink->y = y;
    return 1;
}

static int cff_sink_curve(CffSink *sink, double x1, double y1, double x2,
                          double y2, double x3, double y3) {
    int step;
    double start_x = sink->x;
    double start_y = sink->y;
    for (step = 1; step <= CFF_CURVE_STEPS; ++step) {
        double t = (double)step / (double)CFF_CURVE_STEPS;
        double u = 1.0 - t;
        double x = u * u * u * start_x + 3.0 * u * u * t * x1 +
                   3.0 * u * t * t * x2 + t * t * t * x3;
        double y = u * u * u * start_y + 3.0 * u * u * t * y1 +
                   3.0 * u * t * t * y2 + t * t * t * y3;
        if (!cff_sink_line(sink, x, y)) {
            return 0;
        }
    }
    return 1;
}

static int cff_sink_close(CffSink *sink) {
    QwPdfCffGlyph *glyph = sink->glyph;
    if (!sink->contour_started) {
        return 1;
    }
    if (glyph->contour_count == glyph->contour_capacity) {
        size_t capacity =
            glyph->contour_capacity ? glyph->contour_capacity * 2u : 8u;
        size_t *grown = (size_t *)realloc(glyph->contour_end,
                                          capacity * sizeof(size_t));
        if (grown == NULL) {
            return 0;
        }
        glyph->contour_end = grown;
        glyph->contour_capacity = capacity;
    }
    if (glyph->count > 0u) {
        glyph->contour_end[glyph->contour_count++] = glyph->count - 1u;
    }
    sink->contour_started = 0;
    return 1;
}

static int cff_charstring(CffContext *context, const uint8_t *charstring,
                          size_t size, const CffIndex *local_subrs,
                          CffSink *sink, CffStack *operand_stack, int depth) {
    double *stack = operand_stack->values;
    size_t position = 0u;
    size_t stems = 0u;
    if (depth > CFF_MAX_SUBR_DEPTH) {
        return 0;
    }
    while (position < size) {
        uint8_t b0 = charstring[position];
        if (b0 >= 32u || b0 == 28u) {
            double value;
            if (b0 == 255) {
                if (position + 5u > size) {
                    return 0;
                }
                {
                    int32_t fixed = (int32_t)(((uint32_t)charstring[position + 1u] << 24) |
                                              ((uint32_t)charstring[position + 2u] << 16) |
                                              ((uint32_t)charstring[position + 3u] << 8) |
                                              (uint32_t)charstring[position + 4u]);
                    value = (double)fixed / 65536.0;
                }
                position += 5u;
            } else if (b0 == 28) {
                if (position + 3u > size) {
                    return 0;
                }
                value = (double)(int16_t)((charstring[position + 1u] << 8) |
                                          charstring[position + 2u]);
                position += 3u;
            } else {
                if (!cff_dict_number(charstring, size, &position, &value)) {
                    return 0;
                }
            }
            if (operand_stack->count < CFF_MAX_STACK) {
                stack[operand_stack->count++] = value;
            }
            continue;
        }
        position++;
        switch (b0) {
        case 1: /* hstem */
        case 3: /* vstem */
        case 18: /* hstemhm */
        case 23: /* vstemhm */
            stems += operand_stack->count / 2u;
            operand_stack->count = 0u;
            break;
        case 19: /* hintmask */
        case 20: { /* cntrmask */
            size_t mask_bytes;
            stems += operand_stack->count / 2u;
            operand_stack->count = 0u;
            mask_bytes = (stems + 7u) / 8u;
            if (mask_bytes > 0u) {
                position += mask_bytes;
            }
            break;
        }
        /* A Type 2 charstring may put its optional width before the
         * first move. The displacement is always at the end of the stack. */
        case 21: /* rmoveto */
            if (operand_stack->count >= 2u) {
                size_t offset = operand_stack->count - 2u;
                cff_sink_close(sink);
                if (!cff_sink_move(sink, sink->x + stack[offset],
                                   sink->y + stack[offset + 1u])) {
                    return 0;
                }
            }
            operand_stack->count = 0u;
            break;
        case 22: /* hmoveto */
            if (operand_stack->count >= 1u) {
                cff_sink_close(sink);
                if (!cff_sink_move(sink, sink->x + stack[operand_stack->count - 1u],
                                   sink->y)) {
                    return 0;
                }
            }
            operand_stack->count = 0u;
            break;
        case 4: /* vmoveto */
            if (operand_stack->count >= 1u) {
                cff_sink_close(sink);
                if (!cff_sink_move(sink, sink->x,
                                   sink->y + stack[operand_stack->count - 1u])) {
                    return 0;
                }
            }
            operand_stack->count = 0u;
            break;
        case 5: /* rlineto */
            {
                size_t index;
                for (index = 0u; index + 1u < operand_stack->count; index += 2u) {
                    if (!cff_sink_line(sink, sink->x + stack[index],
                                       sink->y + stack[index + 1u])) {
                        return 0;
                    }
                }
            }
            operand_stack->count = 0u;
            break;
        case 6: /* hlineto */
        case 7: /* vlineto */
            {
                size_t index;
                int horizontal = b0 == 6;
                for (index = 0u; index < operand_stack->count; ++index) {
                    double dx = horizontal ? stack[index] : 0.0;
                    double dy = horizontal ? 0.0 : stack[index];
                    if (!cff_sink_line(sink, sink->x + dx, sink->y + dy)) {
                        return 0;
                    }
                    horizontal = !horizontal;
                }
            }
            operand_stack->count = 0u;
            break;
        case 8: /* rrcurveto */
            {
                size_t index;
                for (index = 0u; index + 5u < operand_stack->count; index += 6u) {
                    double c1x = sink->x + stack[index];
                    double c1y = sink->y + stack[index + 1u];
                    double c2x = c1x + stack[index + 2u];
                    double c2y = c1y + stack[index + 3u];
                    if (!cff_sink_curve(sink, c1x, c1y, c2x, c2y,
                                        c2x + stack[index + 4u],
                                        c2y + stack[index + 5u])) {
                        return 0;
                    }
                }
            }
            operand_stack->count = 0u;
            break;
        case 24: /* rcurveline */
            {
                size_t index;
                for (index = 0u; index + 5u < operand_stack->count - 2u;
                     index += 6u) {
                    double c1x = sink->x + stack[index];
                    double c1y = sink->y + stack[index + 1u];
                    double c2x = c1x + stack[index + 2u];
                    double c2y = c1y + stack[index + 3u];
                    if (!cff_sink_curve(sink, c1x, c1y, c2x, c2y,
                                        c2x + stack[index + 4u],
                                        c2y + stack[index + 5u])) {
                        return 0;
                    }
                }
                if (operand_stack->count >= 2u) {
                    if (!cff_sink_line(sink, sink->x + stack[operand_stack->count - 2u],
                                       sink->y + stack[operand_stack->count - 1u])) {
                        return 0;
                    }
                }
            }
            operand_stack->count = 0u;
            break;
        case 25: /* rlinecurve */
            {
                size_t index;
                size_t curves = operand_stack->count >= 6u ? (operand_stack->count - 6u) / 2u
                                                  : 0u;
                for (index = 0u; index < curves; ++index) {
                    if (!cff_sink_line(sink, sink->x + stack[index * 2u],
                                       sink->y + stack[index * 2u + 1u])) {
                        return 0;
                    }
                }
                if (operand_stack->count >= 6u) {
                    size_t base = curves * 2u;
                    double c1x = sink->x + stack[base];
                    double c1y = sink->y + stack[base + 1u];
                    double c2x = c1x + stack[base + 2u];
                    double c2y = c1y + stack[base + 3u];
                    if (!cff_sink_curve(sink, c1x, c1y, c2x, c2y,
                                        c2x + stack[base + 4u],
                                        c2y + stack[base + 5u])) {
                        return 0;
                    }
                }
            }
            operand_stack->count = 0u;
            break;
        case 26: /* vvcurveto */
        case 27: /* hhcurveto */
            {
                size_t index = 0u;
                double dx1 = 0.0;
                double dy1 = 0.0;
                if (operand_stack->count % 2u == 1u) {
                    if (b0 == 26) {
                        dx1 = stack[0];
                    } else {
                        dy1 = stack[0];
                    }
                    index = 1u;
                }
                while (index + 3u < operand_stack->count) {
                    double c1x;
                    double c1y;
                    double c2x;
                    double c2y;
                    if (b0 == 26) { /* vvcurveto */
                        c1x = sink->x + dx1;
                        c1y = sink->y + stack[index];
                        c2x = c1x + stack[index + 1u];
                        c2y = c1y + stack[index + 2u];
                        if (!cff_sink_curve(sink, c1x, c1y, c2x, c2y, c2x,
                                            c2y + stack[index + 3u])) {
                            return 0;
                        }
                    } else { /* hhcurveto */
                        c1x = sink->x + stack[index];
                        c1y = sink->y + dy1;
                        c2x = c1x + stack[index + 1u];
                        c2y = c1y + stack[index + 2u];
                        if (!cff_sink_curve(sink, c1x, c1y, c2x, c2y,
                                            c2x + stack[index + 3u], c2y)) {
                            return 0;
                        }
                    }
                    dx1 = 0.0;
                    dy1 = 0.0;
                    index += 4u;
                }
            }
            operand_stack->count = 0u;
            break;
        case 30: /* vhcurveto: dy1 dx2 dy2 dx3 [dy3] ... */
        case 31: /* hvcurveto: dx1 dx2 dy2 dy3 [dx3] ... */
            {
                size_t index = 0u;
                int starts_horizontal = b0 == 31;
                while (index + 3u < operand_stack->count) {
                    int has_extra = (index + 5u == operand_stack->count);
                    double c1x;
                    double c1y;
                    double c2x;
                    double c2y;
                    double endx;
                    double endy;
                    if (starts_horizontal) {
                        /* dx1 dx2 dy2 dy3 [dx3] */
                        c1x = sink->x + stack[index];
                        c1y = sink->y;
                        c2x = c1x + stack[index + 1u];
                        c2y = c1y + stack[index + 2u];
                        endx = c2x + (has_extra ? stack[index + 4u] : 0.0);
                        endy = c2y + stack[index + 3u];
                    } else {
                        /* dy1 dx2 dy2 dx3 [dy3] */
                        c1x = sink->x;
                        c1y = sink->y + stack[index];
                        c2x = c1x + stack[index + 1u];
                        c2y = c1y + stack[index + 2u];
                        endx = c2x + stack[index + 3u];
                        endy = c2y + (has_extra ? stack[index + 4u] : 0.0);
                    }
                    if (!cff_sink_curve(sink, c1x, c1y, c2x, c2y, endx, endy)) {
                        return 0;
                    }
                    starts_horizontal = !starts_horizontal;
                    index += has_extra ? 5u : 4u;
                }
            }
            operand_stack->count = 0u;
            break;
        case 10: /* callsubr */
            if (operand_stack->count >= 1u) {
                int32_t subr = (int32_t)stack[operand_stack->count - 1u] +
                               context->local_bias;
                const uint8_t *subr_data;
                size_t subr_size;
                operand_stack->count--;
                if (local_subrs != NULL && local_subrs->count > 0u &&
                    subr >= 0 &&
                    cff_index_get(context->data, context->size, local_subrs,
                                  (size_t)subr, &subr_data, &subr_size)) {
                    if (!cff_charstring(context, subr_data, subr_size,
                                        local_subrs, sink, operand_stack,
                                        depth + 1)) {
                        return 0;
                    }
                }
            }
            break;
        case 29: /* callgsubr */
            if (operand_stack->count >= 1u) {
                int32_t subr = (int32_t)stack[operand_stack->count - 1u] +
                               context->global_bias;
                const uint8_t *subr_data;
                size_t subr_size;
                operand_stack->count--;
                if (subr >= 0) {
                    CffIndex gsubrs;
                    if (cff_read_index(context->data, context->size,
                                       context->global_subrs, &gsubrs) &&
                        cff_index_get(context->data, context->size, &gsubrs,
                                      (size_t)subr, &subr_data, &subr_size)) {
                        if (!cff_charstring(context, subr_data, subr_size,
                                            local_subrs, sink, operand_stack,
                                            depth + 1)) {
                            return 0;
                        }
                    }
                }
            }
            break;
        case 11: /* return */
            return 1;
        case 14: /* endchar */
            cff_sink_close(sink);
            return 1;
        case 12: /* escape */
            if (position >= size) {
                return 0;
            }
            {
                uint8_t escape = charstring[position++];
                if (escape == 35u) { /* flex */
                    if (operand_stack->count >= 13u) {
                        double c1x = sink->x + stack[0];
                        double c1y = sink->y + stack[1u];
                        double c2x = c1x + stack[2u];
                        double c2y = c1y + stack[3u];
                        double ex = c2x + stack[4u];
                        double ey = c2y + stack[5u];
                        if (!cff_sink_curve(sink, c1x, c1y, c2x, c2y, ex, ey)) {
                            return 0;
                        }
                        c1x = ex + stack[6u];
                        c1y = ey + stack[7u];
                        c2x = c1x + stack[8u];
                        c2y = c1y + stack[9u];
                        if (!cff_sink_curve(sink, c1x, c1y, c2x, c2y,
                                            c2x + stack[10u],
                                            c2y + stack[11u])) {
                            return 0;
                        }
                    }
                } else if (escape == 34u) { /* hflex */
                    if (operand_stack->count >= 7u) {
                        double c1x = sink->x + stack[0];
                        double c1y = sink->y;
                        double c2x = c1x + stack[1u];
                        double c2y = c1y + stack[2u];
                        double ex = c2x + stack[3u];
                        double ey = c2y;
                        if (!cff_sink_curve(sink, c1x, c1y, c2x, c2y, ex, ey)) {
                            return 0;
                        }
                        c1x = ex + stack[4u];
                        c1y = ey;
                        c2x = c1x + stack[5u];
                        c2y = c1y + stack[6u];
                        if (!cff_sink_curve(sink, c1x, c1y, c2x, c2y,
                                            c2x + stack[7u], c2y)) {
                            return 0;
                        }
                    }
                } else if (escape == 36u) { /* hflex1 */
                    if (operand_stack->count >= 9u) {
                        double c1x = sink->x + stack[0];
                        double c1y = sink->y + stack[1u];
                        double c2x = c1x + stack[2u];
                        double c2y = c1y + stack[3u];
                        double ex = c2x + stack[4u];
                        double ey = c2y;
                        if (!cff_sink_curve(sink, c1x, c1y, c2x, c2y, ex, ey)) {
                            return 0;
                        }
                        c1x = ex + stack[5u];
                        c1y = ey + stack[6u];
                        c2x = c1x + stack[7u];
                        c2y = c1y + stack[8u];
                        if (!cff_sink_curve(sink, c1x, c1y, c2x, c2y, c2x,
                                            c2y + stack[5u])) {
                            return 0;
                        }
                    }
                } else if (escape == 37u) { /* flex1 */
                    if (operand_stack->count >= 11u) {
                        double dx = 0.0;
                        double dy = 0.0;
                        size_t index;
                        double start_x = sink->x;
                        double start_y = sink->y;
                        for (index = 0u; index < 10u; index += 2u) {
                            dx += stack[index];
                            dy += stack[index + 1u];
                        }
                        {
                            double c1x = start_x + stack[0];
                            double c1y = start_y + stack[1u];
                            double c2x = c1x + stack[2u];
                            double c2y = c1y + stack[3u];
                            double ex = c2x + stack[4u];
                            double ey = c2y + stack[5u];
                            double c3x;
                            double c3y;
                            double c4x;
                            double c4y;
                            double fx;
                            double fy;
                            if (!cff_sink_curve(sink, c1x, c1y, c2x, c2y, ex,
                                                ey)) {
                                return 0;
                            }
                            c3x = ex + stack[6u];
                            c3y = ey + stack[7u];
                            c4x = c3x + stack[8u];
                            c4y = c3y + stack[9u];
                            if (abs((int)(dx)) > abs((int)(dy))) {
                                fx = c4x + stack[10u];
                                fy = start_y + dy;
                            } else {
                                fx = start_x + dx;
                                fy = c4y + stack[10u];
                            }
                            if (!cff_sink_curve(sink, c3x, c3y, c4x, c4y, fx,
                                                fy)) {
                                return 0;
                            }
                        }
                    }
                }
            }
            operand_stack->count = 0u;
            break;
        default:
            operand_stack->count = 0u;
            break;
        }
    }
    cff_sink_close(sink);
    return 1;
}

static int cff_open(const uint8_t *cff, size_t cff_size, CffContext *context) {
    CffIndex name_index;
    CffIndex top_index;
    size_t position;
    const uint8_t *top_dict;
    size_t top_dict_size;
    memset(context, 0, sizeof(*context));
    context->data = cff;
    context->size = cff_size;
    context->matrix[0] = 0.001;
    context->matrix[3] = 0.001;
    if (cff_size < 4u || cff[0] != 1u) {
        return 0;
    }
    /* header: major minor hdrSize offSize */
    position = cff[2];
    if (!cff_read_index(cff, cff_size, position, &name_index)) {
        return 0;
    }
    position += name_index.length;
    if (!cff_read_index(cff, cff_size, position, &top_index) ||
        top_index.count < 1u) {
        return 0;
    }
    if (!cff_index_get(cff, cff_size, &top_index, 0u, &top_dict,
                       &top_dict_size)) {
        return 0;
    }
    cff_parse_top_dict(context, top_dict, top_dict_size);
    if (context->char_strings == 0u) {
        return 0;
    }
    {
        CffIndex subrs;
        if (context->global_subrs != 0u &&
            cff_read_index(cff, cff_size, context->global_subrs, &subrs)) {
            context->global_subr_count = subrs.count;
        }
        if (context->local_subrs != 0u &&
            cff_read_index(cff, cff_size, context->local_subrs, &subrs)) {
            context->local_subr_count = subrs.count;
        }
        context->global_bias = context->global_subr_count < 1240u
                                   ? 107
                                   : (context->global_subr_count < 33900u
                                          ? 1131
                                          : 32768);
        context->local_bias = context->local_subr_count < 1240u
                                  ? 107
                                  : (context->local_subr_count < 33900u ? 1131
                                                                        : 32768);
    }
    return 1;
}

uint32_t qw_pdf_cff_glyph_count(const uint8_t *cff, size_t cff_size) {
    CffContext context;
    CffIndex char_strings;
    if (!cff_open(cff, cff_size, &context) ||
        !cff_find_char_strings(&context, &char_strings)) {
        return 0u;
    }
    return (uint32_t)char_strings.count;
}

void qw_pdf_cff_font_transform(const uint8_t *cff, size_t cff_size,
                               double matrix[6]) {
    static const double default_matrix[6] = {0.001, 0, 0, 0.001, 0, 0};
    CffContext context;
    if (matrix == NULL) return;
    memcpy(matrix, cff_open(cff, cff_size, &context) ? context.matrix : default_matrix,
           sizeof(context.matrix));
}

void qw_pdf_cff_font_matrix(const uint8_t *cff, size_t cff_size, double *a,
                            double *d) {
    double matrix[6];
    qw_pdf_cff_font_transform(cff, cff_size, matrix);
    if (a != NULL) *a = matrix[0];
    if (d != NULL) *d = matrix[3];
}

void qw_pdf_cff_glyph_free(QwPdfCffGlyph *glyph) {
    if (glyph == NULL) {
        return;
    }
    free(glyph->x);
    free(glyph->y);
    free(glyph->contour_end);
    memset(glyph, 0, sizeof(*glyph));
}

int qw_pdf_cff_glyph_outline(const uint8_t *cff, size_t cff_size, uint32_t gid,
                             QwPdfCffGlyph *glyph) {
    CffContext context;
    CffIndex char_strings;
    CffIndex local_subrs;
    const uint8_t *charstring;
    size_t charstring_size;
    CffSink sink;
    if (cff == NULL || glyph == NULL || cff_size < 4u) {
        return 0;
    }
    memset(glyph, 0, sizeof(*glyph));
    glyph->units_per_em = 1000;
    if (!cff_open(cff, cff_size, &context) ||
        !cff_find_char_strings(&context, &char_strings) ||
        !cff_index_get(cff, cff_size, &char_strings, gid, &charstring,
                       &charstring_size)) {
        return 0;
    }
    memset(&local_subrs, 0, sizeof(local_subrs));
    if (context.local_subrs != 0u) {
        cff_read_index(cff, cff_size, context.local_subrs, &local_subrs);
    }
    memset(&sink, 0, sizeof(sink));
    sink.glyph = glyph;
    {
        CffStack operand_stack;
        memset(&operand_stack, 0, sizeof(operand_stack));
        if (!cff_charstring(&context, charstring, charstring_size,
                            &local_subrs, &sink, &operand_stack, 0)) {
            qw_pdf_cff_glyph_free(glyph);
            return 0;
        }
    }
    if (0) {
        qw_pdf_cff_glyph_free(glyph);
        return 0;
    }
    return 1;
}

/* The first 95 standard strings (SID 0..94), covering ASCII names. */
static const char *const cff_standard_names[96] = {
    ".notdef", "space", "exclam", "quotedbl", "numbersign", "dollar",
    "percent", "ampersand", "quoteright", "parenleft", "parenright",
    "asterisk", "plus", "comma", "hyphen", "period", "slash", "zero", "one",
    "two", "three", "four", "five", "six", "seven", "eight", "nine", "colon",
    "semicolon", "less", "equal", "greater", "question", "at", "A", "B", "C",
    "D", "E", "F", "G", "H", "I", "J", "K", "L", "M", "N", "O", "P", "Q",
    "R", "S", "T", "U", "V", "W", "X", "Y", "Z", "bracketleft", "backslash",
    "bracketright", "asciicircum", "underscore", "quoteleft", "a", "b", "c",
    "d", "e", "f", "g", "h", "i", "j", "k", "l", "m", "n", "o", "p", "q",
    "r", "s", "t", "u", "v", "w", "x", "y", "z", "braceleft", "bar",
    "braceright", "asciitilde"};

static int cff_sid_name(const uint8_t *cff, size_t cff_size, size_t strings,
                        unsigned sid, char *buffer, size_t capacity) {
    if (sid < 96u) {
        size_t length = strlen(cff_standard_names[sid]);
        if (length + 1u > capacity) {
            return 0;
        }
        memcpy(buffer, cff_standard_names[sid], length + 1u);
        return 1;
    }
    if (strings == 0u) {
        return 0;
    }
    {
        CffIndex index;
        const uint8_t *data;
        size_t size;
        if (!cff_read_index(cff, cff_size, strings, &index) ||
            sid - 95u >= index.count ||
            !cff_index_get(cff, cff_size, &index, (size_t)(sid - 95u), &data,
                           &size)) {
            return 0;
        }
        if (size + 1u > capacity) {
            return 0;
        }
        memcpy(buffer, data, size);
        buffer[size] = '\0';
        return 1;
    }
}


int qw_pdf_cff_gid_for_cid(const uint8_t *cff, size_t cff_size, uint32_t cid,
                           uint32_t *out_gid) {
    CffContext context;
    CffIndex char_strings;
    size_t charset = 0u;
    int cid_keyed = 0;
    CffIndex top_index;
    const uint8_t *top_dict;
    size_t top_dict_size;
    size_t position;
    size_t gid;

    if (cff == NULL || out_gid == NULL) {
        return 0;
    }
    if (!cff_open(cff, cff_size, &context) ||
        !cff_find_char_strings(&context, &char_strings)) {
        return 0;
    }
    position = cff[2];
    {
        CffIndex name_index;
        if (!cff_read_index(cff, cff_size, position, &name_index)) {
            return 0;
        }
        position += name_index.length;
    }
    if (!cff_read_index(cff, cff_size, position, &top_index) ||
        top_index.count < 1u ||
        !cff_index_get(cff, cff_size, &top_index, 0u, &top_dict,
                       &top_dict_size)) {
        return 0;
    }
    {
        size_t cursor = 0u;
        double operands[CFF_MAX_OPERANDS];
        size_t operand_count = 0u;
        while (cursor < top_dict_size) {
            uint8_t b0 = top_dict[cursor];
            if (b0 <= 21u) {
                size_t operator = b0;
                cursor++;
                if (b0 == 12u && cursor < top_dict_size) {
                    operator = 1200u + top_dict[cursor];
                    cursor++;
                }
                if (operator == 15u && operand_count > 0u) {
                    charset = (size_t)operands[0];
                }
                if (operator == 1230u && operand_count == 3u) {
                    cid_keyed = 1; /* ROS (Registry, Ordering, Supplement) */
                }
                operand_count = 0u;
            } else {
                {
                    double value;
                    if (operand_count >= CFF_MAX_OPERANDS) {
                        operand_count = 0u;
                    }
                    if (!cff_dict_number(top_dict, top_dict_size, &cursor,
                                         &value)) {
                        cursor++;
                        operand_count = 0u;
                        continue;
                    }
                    operands[operand_count++] = value;
                }
            }
        }
    }
    /* Some Identity-H PDFs wrap a name-keyed CFF in CIDFontType0C.
     * Without ROS, charset contains string IDs, not character IDs. */
    if (!cid_keyed) {
        if (cid >= char_strings.count) return 0;
        *out_gid = cid;
        return 1;
    }
    if (charset == 0u) {
        if (cid < 96u && cid < char_strings.count) {
            *out_gid = cid;
            return 1;
        }
        return 0;
    }
    if (charset + 1u > cff_size) {
        return 0;
    }
    {
        uint8_t format = cff[charset];
        uint32_t current_gid = 1u;
        size_t cursor = charset + 1u;
        if (format == 0u) {
            while (cursor + 2u <= cff_size && current_gid < char_strings.count) {
                unsigned value = ((unsigned)cff[cursor] << 8) | cff[cursor + 1u];
                cursor += 2u;
                if ((uint32_t)value == cid) {
                    *out_gid = current_gid;
                    return 1;
                }
                ++current_gid;
            }
        } else if (format == 1u || format == 2u) {
            while (cursor + (format == 1u ? 3u : 4u) <= cff_size &&
                   current_gid < char_strings.count) {
                unsigned first = ((unsigned)cff[cursor] << 8) | cff[cursor + 1u];
                unsigned count;
                cursor += 2u;
                if (format == 1u) {
                    count = cff[cursor];
                    cursor += 1u;
                } else {
                    count = ((unsigned)cff[cursor] << 8) | cff[cursor + 1u];
                    cursor += 2u;
                }
                if (cid >= first && cid <= first + count) {
                    *out_gid = current_gid + (cid - first);
                    return 1;
                }
                current_gid += count + 1u;
            }
        }
    }
    for (gid = 1u; gid < char_strings.count; ++gid) {
        (void)gid;
    }
    return 0;
}

int qw_pdf_cff_gid_for_name(const uint8_t *cff, size_t cff_size,
                            const char *name, uint32_t *out_gid) {
    CffContext context;
    CffIndex char_strings;
    size_t strings = 0u;
    size_t charset = 0u;
    size_t gid;
    CffIndex top_index;
    const uint8_t *top_dict;
    size_t top_dict_size;
    size_t position;
    if (cff == NULL || name == NULL || out_gid == NULL) {
        return 0;
    }
    if (!cff_open(cff, cff_size, &context) ||
        !cff_find_char_strings(&context, &char_strings)) {
        return 0;
    }
    /* Re-read the Top DICT for the charset and Strings offsets. */
    position = cff[2];
    {
        CffIndex name_index;
        if (!cff_read_index(cff, cff_size, position, &name_index)) {
            return 0;
        }
        position += name_index.length;
    }
    if (!cff_read_index(cff, cff_size, position, &top_index) ||
        top_index.count < 1u ||
        !cff_index_get(cff, cff_size, &top_index, 0u, &top_dict,
                       &top_dict_size)) {
        return 0;
    }
    {
        size_t cursor = 0u;
        double operands[CFF_MAX_OPERANDS];
        size_t operand_count = 0u;
        while (cursor < top_dict_size) {
            uint8_t b0 = top_dict[cursor];
            if (b0 <= 21u) {
                size_t operator = b0;
                cursor++;
                if (b0 == 12u && cursor < top_dict_size) {
                    operator = 1200u + top_dict[cursor];
                    cursor++;
                }
                if (operator == 17u && operand_count >= 1u) {
                    strings = 0u;
                } else if (operator == 15u && operand_count >= 1u) {
                    charset = (size_t)operands[0];
                } else if (operator == 18u && operand_count >= 1u) {
                    strings = (size_t)operands[0];
                }
                operand_count = 0u;
            } else {
                double value;
                if (operand_count >= CFF_MAX_OPERANDS) {
                    operand_count = 0u;
                }
                if (!cff_dict_number(top_dict, top_dict_size, &cursor,
                                     &value)) {
                    cursor++;
                    operand_count = 0u;
                    continue;
                }
                operands[operand_count++] = value;
            }
        }
    }
    if (charset == 0u) {
        /* ISOAdobe charset: gid 1..94 map to standard SIDs (gid + 65? no:
         * ISOAdobe SIDs are 0..228 in order, so SID == gid for 0..94). */
        for (gid = 0u; gid < 96u; ++gid) {
            char buffer[64];
            if (!cff_sid_name(cff, cff_size, strings, (unsigned)gid, buffer,
                              sizeof(buffer))) {
                continue;
            }
            if (strcmp(buffer, name) == 0) {
                *out_gid = (uint32_t)gid;
                return 1;
            }
        }
        return 0;
    }
    if (charset + 1u > cff_size) {
        return 0;
    }
    {
        uint8_t format = cff[charset];
        uint32_t current_gid = 1u;
        size_t cursor = charset + 1u;
        if (format == 0u) {
            while (cursor + 2u <= cff_size && current_gid < char_strings.count) {
                unsigned sid = ((unsigned)cff[cursor] << 8) | cff[cursor + 1u];
                char buffer[64];
                cursor += 2u;
                if (cff_sid_name(cff, cff_size, strings, sid, buffer,
                                 sizeof(buffer)) &&
                    strcmp(buffer, name) == 0) {
                    *out_gid = current_gid;
                    return 1;
                }
                current_gid++;
            }
        } else if (format == 1u || format == 2u) {
            while (cursor + (format == 1u ? 3u : 4u) <= cff_size &&
                   current_gid < char_strings.count) {
                unsigned first = ((unsigned)cff[cursor] << 8) | cff[cursor + 1u];
                unsigned count;
                cursor += 2u;
                if (format == 1u) {
                    count = cff[cursor];
                    cursor += 1u;
                } else {
                    count = ((unsigned)cff[cursor] << 8) | cff[cursor + 1u];
                    cursor += 2u;
                }
                {
                    unsigned offset;
                    for (offset = 0u; offset <= count; ++offset) {
                        char candidate[128];
                        size_t length = strlen(name);
                        if (cff_sid_name(cff, cff_size, strings,
                                         first + offset, candidate,
                                         sizeof(candidate)) &&
                            strncmp(candidate, name, length) == 0 &&
                            (candidate[length] == '\0' ||
                             (candidate[length] >= '0' &&
                              candidate[length] <= '9'))) {
                            *out_gid = current_gid + offset;
                            return 1;
                        }
                    }
                }
                current_gid += count + 1u;
            }
        }
    }
    return 0;
}
