#include "pdf_glyph.h"

#include <stdlib.h>
#include <string.h>

static uint16_t rd_u16(const uint8_t *bytes, size_t size, size_t offset,
                       int *ok) {
    if (offset + 2u > size) {
        *ok = 0;
        return 0u;
    }
    return (uint16_t)((bytes[offset] << 8) | bytes[offset + 1u]);
}

static uint32_t rd_u32(const uint8_t *bytes, size_t size, size_t offset,
                       int *ok) {
    if (offset + 4u > size) {
        *ok = 0;
        return 0u;
    }
    return ((uint32_t)bytes[offset] << 24) |
           ((uint32_t)bytes[offset + 1u] << 16) |
           ((uint32_t)bytes[offset + 2u] << 8) | (uint32_t)bytes[offset + 3u];
}

static int find_table(const uint8_t *font, size_t size, const char *tag,
                      size_t *out_offset, size_t *out_length) {
    int ok = 1;
    uint16_t table_count;
    size_t index;
    if (size < 12u ||
        (memcmp(font, "\x00\x01\x00\x00", 4u) != 0 &&
         memcmp(font, "OTTO", 4u) != 0)) {
        return 0;
    }
    table_count = rd_u16(font, size, 4u, &ok);
    if (!ok) {
        return 0;
    }
    for (index = 0u; index < table_count; ++index) {
        size_t record = 12u + index * 16u;
        uint32_t offset;
        uint32_t length;
        if (record + 16u > size) {
            return 0;
        }
        if (memcmp(font + record, tag, 4u) != 0) {
            continue;
        }
        offset = rd_u32(font, size, record + 8u, &ok);
        length = rd_u32(font, size, record + 12u, &ok);
        if (!ok || (size_t)offset > size || (size_t)length > size - offset) {
            return 0;
        }
        *out_offset = (size_t)offset;
        *out_length = (size_t)length;
        return 1;
    }
    return 0;
}

void qw_pdf_glyph_outline_free(QwPdfGlyphOutline *outline) {
    if (outline == NULL) {
        return;
    }
    free(outline->x);
    free(outline->y);
    free(outline->on_curve);
    free(outline->contour_end);
    memset(outline, 0, sizeof(*outline));
}

static int outline_push(QwPdfGlyphOutline *outline, int32_t x, int32_t y,
                        int on_curve) {
    if (outline->count == outline->capacity) {
        size_t capacity = outline->capacity ? outline->capacity * 2u : 64u;
        int16_t *grown_x =
            (int16_t *)realloc(outline->x, capacity * sizeof(int16_t));
        int16_t *grown_y;
        uint8_t *grown_on;
        if (grown_x == NULL) {
            return 0;
        }
        outline->x = grown_x;
        grown_y = (int16_t *)realloc(outline->y, capacity * sizeof(int16_t));
        if (grown_y == NULL) {
            return 0;
        }
        outline->y = grown_y;
        grown_on = (uint8_t *)realloc(outline->on_curve, capacity);
        if (grown_on == NULL) {
            return 0;
        }
        outline->on_curve = grown_on;
        outline->capacity = capacity;
    }
    if (x < -32768) x = -32768;
    if (x > 32767) x = 32767;
    if (y < -32768) y = -32768;
    if (y > 32767) y = 32767;
    outline->x[outline->count] = (int16_t)x;
    outline->y[outline->count] = (int16_t)y;
    outline->on_curve[outline->count] = (uint8_t)(on_curve ? 1 : 0);
    outline->count++;
    return 1;
}


uint16_t qw_pdf_glyph_advance_1000(const uint8_t *font, size_t font_size,
                                   uint32_t gid) {
    size_t hhea = 0u, hhea_length = 0u;
    size_t hmtx = 0u, hmtx_length = 0u;
    const uint8_t *data = font;
    uint16_t number_of_hmetrics;
    uint16_t units;
    uint16_t advance;

    if (font == NULL || font_size < 12u) return 0u;
    if (!find_table(data, font_size, "hhea", &hhea, &hhea_length) ||
        hhea_length < 36u) {
        return 0u;
    }
    if (!find_table(data, font_size, "hmtx", &hmtx, &hmtx_length)) {
        return 0u;
    }
    units = qw_pdf_glyph_units_per_em(data, font_size);
    if (units == 0u) units = 1000u;
    number_of_hmetrics =
        (uint16_t)(((uint16_t)data[hhea + 34u] << 8) | data[hhea + 35u]);
    if (number_of_hmetrics == 0u) return 0u;
    if (gid >= (uint32_t)number_of_hmetrics) {
        gid = (uint32_t)number_of_hmetrics - 1u;
    }
    advance = (uint16_t)(((uint16_t)data[hmtx + gid * 4u] << 8) |
                         data[hmtx + gid * 4u + 1u]);
    return (uint16_t)((uint32_t)advance * 1000u / units);
}

uint16_t qw_pdf_glyph_units_per_em(const uint8_t *font, size_t font_size) {
    size_t offset;
    size_t length;
    int ok = 1;
    uint16_t units;
    if (!find_table(font, font_size, "head", &offset, &length) ||
        length < 20u) {
        return 1000u;
    }
    units = rd_u16(font, font_size, offset + 18u, &ok);
    return ok && units ? units : 1000u;
}

uint32_t qw_pdf_glyph_gid_for_code(const uint8_t *font, size_t font_size,
                                   uint32_t code) {
    size_t offset;
    size_t length;
    int ok = 1;
    uint16_t record_count;
    size_t index;
    if (!find_table(font, font_size, "cmap", &offset, &length)) {
        return 0u;
    }
    record_count = rd_u16(font, font_size, offset + 2u, &ok);
    if (!ok) {
        return 0u;
    }
    for (index = 0u; index < record_count; ++index) {
        size_t record = offset + 4u + index * 8u;
        uint16_t platform;
        uint16_t encoding;
        uint32_t subtable;
        uint16_t format;
        if (record + 8u > font_size) {
            return 0u;
        }
        platform = rd_u16(font, font_size, record, &ok);
        encoding = rd_u16(font, font_size, record + 2u, &ok);
        subtable = offset + rd_u32(font, font_size, record + 4u, &ok);
        if (!ok || ((platform != 3u || (encoding != 1u && encoding != 10u)) &&
                    platform != 0u)) {
            continue;
        }
        if ((size_t)subtable + 4u > font_size) {
            continue;
        }
        format = rd_u16(font, font_size, subtable, &ok);
        if (format == 4u) {
            uint16_t segment_count_x2 =
                rd_u16(font, font_size, subtable + 6u, &ok);
            size_t segment_count = segment_count_x2 / 2u;
            size_t ends = (size_t)subtable + 14u;
            size_t starts = ends + segment_count * 2u + 2u;
            size_t deltas = starts + segment_count * 2u;
            size_t ranges = deltas + segment_count * 2u;
            size_t segment;
            if (!ok || ranges + segment_count * 2u > font_size) {
                continue;
            }
            for (segment = 0u; segment < segment_count; ++segment) {
                uint16_t end =
                    rd_u16(font, font_size, ends + segment * 2u, &ok);
                uint16_t start;
                uint16_t delta;
                uint16_t range_offset;
                if (!ok) {
                    break;
                }
                if (code > end) {
                    continue;
                }
                start = rd_u16(font, font_size, starts + segment * 2u, &ok);
                if (!ok) {
                    break;
                }
                if (code < start) {
                    return 0u;
                }
                delta = rd_u16(font, font_size, deltas + segment * 2u, &ok);
                range_offset =
                    rd_u16(font, font_size, ranges + segment * 2u, &ok);
                if (!ok) {
                    return 0u;
                }
                if (range_offset == 0u) {
                    return ((uint32_t)code + delta) & 0xFFFFu;
                }
                {
                    size_t address = ranges + segment * 2u + range_offset +
                                     (size_t)(code - start) * 2u;
                    uint32_t glyph;
                    if (address + 2u > font_size) {
                        return 0u;
                    }
                    glyph = rd_u16(font, font_size, address, &ok);
                    if (!ok || glyph == 0u) {
                        return 0u;
                    }
                    return (glyph + delta) & 0xFFFFu;
                }
            }
        }
    }
    return 0u;
}

/* Reads the glyph record bounds from loca. Returns 0 when the glyph is empty
 * or the tables are unusable. */
static int glyph_record(const uint8_t *font, size_t font_size, uint32_t gid,
                        size_t *glyf_offset, size_t *glyf_length,
                        size_t *start, size_t *end) {
    size_t loca_offset;
    size_t loca_length;
    size_t head_offset;
    size_t head_length;
    int ok = 1;
    int16_t index_to_loc_format;
    if (!find_table(font, font_size, "loca", &loca_offset, &loca_length) ||
        !find_table(font, font_size, "head", &head_offset, &head_length) ||
        !find_table(font, font_size, "glyf", glyf_offset, glyf_length) ||
        head_length < 52u) {
        return 0;
    }
    index_to_loc_format =
        (int16_t)rd_u16(font, font_size, head_offset + 50u, &ok);
    if (!ok) {
        return 0;
    }
    if (index_to_loc_format == 0) {
        uint16_t start16;
        uint16_t end16;
        if (loca_offset + (size_t)gid * 2u + 4u > font_size ||
            (size_t)gid * 2u + 4u > loca_length) {
            return 0;
        }
        start16 = rd_u16(font, font_size, loca_offset + (size_t)gid * 2u, &ok);
        end16 =
            rd_u16(font, font_size, loca_offset + (size_t)gid * 2u + 2u, &ok);
        *start = (size_t)start16 * 2u;
        *end = (size_t)end16 * 2u;
    } else {
        uint32_t start32;
        uint32_t end32;
        if (loca_offset + (size_t)gid * 4u + 8u > font_size ||
            (size_t)gid * 4u + 8u > loca_length) {
            return 0;
        }
        start32 = rd_u32(font, font_size, loca_offset + (size_t)gid * 4u, &ok);
        end32 =
            rd_u32(font, font_size, loca_offset + (size_t)gid * 4u + 4u, &ok);
        *start = start32;
        *end = end32;
    }
    if (!ok || *end <= *start || *end > *glyf_length) {
        return 0;
    }
    return 1;
}

static int glyph_simple(const uint8_t *glyf, size_t glyf_size, size_t start,
                        int16_t contour_count, QwPdfGlyphOutline *outline) {
    int ok = 1;
    size_t end_points = start + 10u;
    size_t point_count;
    size_t contour;
    int16_t last_end = -1;
    size_t flags_offset;
    size_t x_offset;
    size_t y_offset;
    uint8_t *flags;
    int32_t x = 0;
    int32_t y = 0;
    size_t point;

    if (contour_count == 0) {
        return 1;
    }
    if (end_points + (size_t)contour_count * 2u + 2u > glyf_size) {
        return 0;
    }
    for (contour = 0u; contour < (size_t)contour_count; ++contour) {
        int16_t end = (int16_t)((glyf[end_points + contour * 2u] << 8) |
                                glyf[end_points + contour * 2u + 1u]);
        if (end <= last_end) {
            return 0;
        }
        last_end = end;
        if (outline->contour_count == outline->contour_capacity) {
            size_t capacity =
                outline->contour_capacity ? outline->contour_capacity * 2u
                                          : 8u;
            size_t *grown = (size_t *)realloc(
                outline->contour_end, capacity * sizeof(size_t));
            if (grown == NULL) {
                return 0;
            }
            outline->contour_end = grown;
            outline->contour_capacity = capacity;
        }
        outline->contour_end[outline->contour_count++] = (size_t)end;
    }
    point_count = (size_t)last_end + 1u;
    if (point_count == 0u || point_count > 8192u) {
        return 0;
    }
    flags_offset = end_points + (size_t)contour_count * 2u;
    {
        uint16_t instruction_length =
            (uint16_t)((glyf[flags_offset] << 8) | glyf[flags_offset + 1u]);
        flags_offset += 2u + instruction_length;
    }
    if (flags_offset >= glyf_size) {
        return 0;
    }
    flags = (uint8_t *)malloc(point_count);
    if (flags == NULL) {
        return 0;
    }
    {
        size_t read = 0u;
        size_t position = flags_offset;
        while (read < point_count) {
            uint8_t flag;
            uint8_t repeat = 0u;
            if (position >= glyf_size) {
                free(flags);
                return 0;
            }
            flag = glyf[position++];
            if (flag & 0x08u) {
                if (position >= glyf_size) {
                    free(flags);
                    return 0;
                }
                repeat = glyf[position++];
            }
            {
                size_t total = (size_t)repeat + 1u;
                size_t k;
                for (k = 0u; k < total && read < point_count; ++k) {
                    flags[read++] = flag;
                }
            }
        }
        flags_offset = position;
    }
    x_offset = flags_offset;
    y_offset = flags_offset;
    for (point = 0u; point < point_count; ++point) {
        uint8_t flag = flags[point];
        if (flag & 0x02u) {
            y_offset += 1u;
        } else if (!(flag & 0x10u)) {
            y_offset += 2u;
        }
    }
    for (point = 0u; point < point_count; ++point) {
        uint8_t flag = flags[point];
        if (flag & 0x02u) {
            int dx;
            if (x_offset >= glyf_size) {
                free(flags);
                return 0;
            }
            dx = glyf[x_offset++];
            x += (flag & 0x10u) ? dx : -dx;
        } else if (!(flag & 0x10u)) {
            int16_t dx;
            if (x_offset + 2u > glyf_size) {
                free(flags);
                return 0;
            }
            dx = (int16_t)((glyf[x_offset] << 8) | glyf[x_offset + 1u]);
            x_offset += 2u;
            x += dx;
        }
        if (flag & 0x04u) {
            int dy;
            if (y_offset >= glyf_size) {
                free(flags);
                return 0;
            }
            dy = glyf[y_offset++];
            y += (flag & 0x20u) ? dy : -dy;
        } else if (!(flag & 0x20u)) {
            int16_t dy;
            if (y_offset + 2u > glyf_size) {
                free(flags);
                return 0;
            }
            dy = (int16_t)((glyf[y_offset] << 8) | glyf[y_offset + 1u]);
            y_offset += 2u;
            y += dy;
        }
        if (!outline_push(outline, x, y, (flag & 0x01u) != 0)) {
            free(flags);
            return 0;
        }
    }
    free(flags);
    (void)ok;
    return 1;
}

static int glyph_inner(const uint8_t *font, size_t font_size, uint32_t gid,
                       QwPdfGlyphOutline *outline, int depth) {
    size_t glyf_offset;
    size_t glyf_length;
    size_t start;
    size_t end;
    const uint8_t *glyf;
    int16_t contour_count;

    if (depth > 8) {
        return 0;
    }
    if (!glyph_record(font, font_size, gid, &glyf_offset, &glyf_length, &start,
                      &end)) {
        return 0;
    }
    glyf = font + glyf_offset;
    if (start + 10u > glyf_length) {
        return 0;
    }
    contour_count = (int16_t)((glyf[start] << 8) | glyf[start + 1u]);
    if (contour_count >= 0) {
        return glyph_simple(glyf, glyf_length, start, contour_count, outline);
    }
    {
        size_t offset = start + 10u;
        for (;;) {
            uint16_t flags;
            uint16_t component_gid;
            int32_t dx = 0;
            int32_t dy = 0;
            if (offset + 4u > glyf_length) {
                return 0;
            }
            flags = (uint16_t)((glyf[offset] << 8) | glyf[offset + 1u]);
            component_gid =
                (uint16_t)((glyf[offset + 2u] << 8) | glyf[offset + 3u]);
            offset += 4u;
            if (flags & 0x0001u) {
                if (offset + 4u > glyf_length) {
                    return 0;
                }
                if (flags & 0x0002u) {
                    dx = (int16_t)((glyf[offset] << 8) | glyf[offset + 1u]);
                    dy = (int16_t)((glyf[offset + 2u] << 8) |
                                   glyf[offset + 3u]);
                }
                offset += 4u;
            } else {
                if (offset + 2u > glyf_length) {
                    return 0;
                }
                if (flags & 0x0002u) {
                    dx = (int8_t)glyf[offset];
                    dy = (int8_t)glyf[offset + 1u];
                }
                offset += 2u;
            }
            if (flags & 0x0008u) {
                offset += 2u;
            } else if (flags & 0x0040u) {
                offset += 4u;
            } else if (flags & 0x0080u) {
                offset += 8u;
            }
            {
                QwPdfGlyphOutline inner;
                size_t index;
                memset(&inner, 0, sizeof(inner));
                if (glyph_inner(font, font_size, component_gid, &inner,
                                depth + 1)) {
                    size_t base = outline->count;
                    for (index = 0u; index < inner.count; ++index) {
                        if (!outline_push(outline, inner.x[index] + dx,
                                          inner.y[index] + dy,
                                          inner.on_curve[index])) {
                            qw_pdf_glyph_outline_free(&inner);
                            return 0;
                        }
                    }
                    for (index = 0u; index < inner.contour_count; ++index) {
                        if (outline->contour_count ==
                            outline->contour_capacity) {
                            size_t capacity =
                                outline->contour_capacity
                                    ? outline->contour_capacity * 2u
                                    : 8u;
                            size_t *grown = (size_t *)realloc(
                                outline->contour_end,
                                capacity * sizeof(size_t));
                            if (grown == NULL) {
                                qw_pdf_glyph_outline_free(&inner);
                                return 0;
                            }
                            outline->contour_end = grown;
                            outline->contour_capacity = capacity;
                        }
                        outline->contour_end[outline->contour_count++] =
                            base + inner.contour_end[index];
                    }
                }
                qw_pdf_glyph_outline_free(&inner);
            }
            if (!(flags & 0x0020u)) {
                break;
            }
        }
    }
    return 1;
}

int qw_pdf_glyph_outline(const uint8_t *font, size_t font_size, uint32_t gid,
                         QwPdfGlyphOutline *outline) {
    if (font == NULL || outline == NULL) {
        return 0;
    }
    memset(outline, 0, sizeof(*outline));
    if (!glyph_inner(font, font_size, gid, outline, 0)) {
        qw_pdf_glyph_outline_free(outline);
        return 0;
    }
    return 1;
}