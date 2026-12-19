/*
 * T06 face-buffer helpers: Unicode cmap -> GID, hmtx advance and the
 * single-face TrueType outline bridge.  See pdf_font_facebuf.h.
 */
#include "pdf_font_facebuf.h"

#include <string.h>

#define QW_FB_TABLE_LIMIT 256u

typedef struct QwFbTables {
    size_t count;
    const char *tags[QW_FB_TABLE_LIMIT];
    uint32_t offsets[QW_FB_TABLE_LIMIT];
    uint32_t lengths[QW_FB_TABLE_LIMIT];
} QwFbTables;

static uint16_t fb_u16(const uint8_t *data, size_t size, size_t offset,
                       int *ok) {
    if (offset + 2u > size) {
        *ok = 0;
        return 0u;
    }
    return (uint16_t)(((uint16_t)data[offset] << 8) | data[offset + 1u]);
}

static uint32_t fb_u32(const uint8_t *data, size_t size, size_t offset,
                       int *ok) {
    if (offset + 4u > size) {
        *ok = 0;
        return 0u;
    }
    return ((uint32_t)data[offset] << 24) | ((uint32_t)data[offset + 1u] << 16) |
           ((uint32_t)data[offset + 2u] << 8) | (uint32_t)data[offset + 3u];
}

/* Locates the table directory of face_index inside a single sfnt or TTC.
 * `base` receives the directory offset; table record offsets stay absolute
 * (file-relative), which is what both sfnt and TTC use. */
static int fb_directory(const QwPdfFontSourceFace *face, const uint8_t *data,
                        size_t size, size_t *out_dir) {
    size_t dir = 0u;
    unsigned index = face != NULL ? face->face_index : 0u;
    if (face == NULL || data == NULL || size < 12u || out_dir == NULL) {
        return 0;
    }
    if (memcmp(data, "ttcf", 4u) == 0) {
        uint32_t num_fonts;
        int ok = 1;
        if (size < 16u) {
            return 0;
        }
        num_fonts = fb_u32(data, size, 8u, &ok);
        if (!ok || num_fonts == 0u || num_fonts > 256u || index >= num_fonts) {
            return 0;
        }
        dir = (size_t)fb_u32(data, size, 12u + (size_t)index * 4u, &ok);
        if (!ok || dir + 12u > size) {
            return 0;
        }
    }
    *out_dir = dir;
    return 1;
}

static int fb_read_tables(const QwPdfFontSourceFace *face,
                          const uint8_t *data, size_t size, QwFbTables *out) {
    size_t dir;
    uint16_t num_tables;
    size_t i;
    int ok = 1;

    memset(out, 0, sizeof(*out));
    if (!fb_directory(face, data, size, &dir)) {
        return 0;
    }
    num_tables = fb_u16(data, size, dir + 4u, &ok);
    if (!ok || num_tables == 0u || (size_t)num_tables > QW_FB_TABLE_LIMIT) {
        return 0;
    }
    for (i = 0u; i < num_tables; i++) {
        size_t rec = dir + 12u + i * 16u;
        uint32_t offset;
        uint32_t length;
        if (rec + 16u > size) {
            return 0;
        }
        offset = fb_u32(data, size, rec + 8u, &ok);
        length = fb_u32(data, size, rec + 12u, &ok);
        if (!ok) {
            return 0;
        }
        out->tags[out->count] = (const char *)(data + rec);
        out->offsets[out->count] = offset;
        out->lengths[out->count] = length;
        out->count++;
    }
    return 1;
}

static int fb_find(const QwFbTables *tables, const char *tag,
                   uint32_t *offset, uint32_t *length) {
    size_t i;
    for (i = 0u; i < tables->count; i++) {
        if (memcmp(tables->tags[i], tag, 4u) == 0) {
            if (offset != NULL) {
                *offset = tables->offsets[i];
            }
            if (length != NULL) {
                *length = tables->lengths[i];
            }
            return 1;
        }
    }
    return 0;
}

static int fb_lookup_format4(const uint8_t *data, size_t size,
                             size_t subtable, uint32_t cp, uint32_t *out_gid) {
    int ok = 1;
    uint16_t seg_count_x2;
    size_t seg_count;
    size_t end_codes;
    size_t start_codes;
    size_t id_deltas;
    size_t id_range_offsets;
    size_t lo;
    size_t hi;
    size_t seg;

    if (cp > 0xFFFFu) {
        return 0;
    }
    seg_count_x2 = fb_u16(data, size, subtable + 6u, &ok);
    if (!ok || seg_count_x2 == 0u || (seg_count_x2 & 1u) != 0u) {
        return 0;
    }
    seg_count = (size_t)seg_count_x2 / 2u;
    end_codes = subtable + 14u;
    start_codes = end_codes + seg_count * 2u + 2u;
    id_deltas = start_codes + seg_count * 2u;
    id_range_offsets = id_deltas + seg_count * 2u;
    if (id_range_offsets + seg_count * 2u > size) {
        return 0;
    }
    /* Binary search the segment whose endCode covers cp. */
    lo = 0u;
    hi = seg_count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2u;
        uint16_t end = fb_u16(data, size, end_codes + mid * 2u, &ok);
        if (!ok) {
            return 0;
        }
        if ((uint32_t)end < cp) {
            lo = mid + 1u;
        } else {
            hi = mid;
        }
    }
    seg = lo;
    if (seg >= seg_count) {
        return 0;
    }
    {
        uint16_t start = fb_u16(data, size, start_codes + seg * 2u, &ok);
        uint16_t end = fb_u16(data, size, end_codes + seg * 2u, &ok);
        uint16_t delta;
        uint16_t range_offset;
        if (!ok || cp < (uint32_t)start || cp > (uint32_t)end) {
            return 0;
        }
        delta = fb_u16(data, size, id_deltas + seg * 2u, &ok);
        range_offset = fb_u16(data, size, id_range_offsets + seg * 2u, &ok);
        if (!ok) {
            return 0;
        }
        if (range_offset == 0u) {
            uint16_t gid = (uint16_t)((cp + delta) & 0xFFFFu);
            if (gid == 0u) {
                return 0;
            }
            *out_gid = gid;
            return 1;
        } else {
            size_t glyph_index = id_range_offsets + seg * 2u + range_offset +
                                 (size_t)(cp - (uint32_t)start) * 2u;
            uint16_t gid = fb_u16(data, size, glyph_index, &ok);
            if (!ok || gid == 0u) {
                return 0;
            }
            gid = (uint16_t)((gid + delta) & 0xFFFFu);
            if (gid == 0u) {
                return 0;
            }
            *out_gid = gid;
            return 1;
        }
    }
}

static int fb_lookup_format12(const uint8_t *data, size_t size, size_t sub,
                              uint32_t cp, uint32_t *out_gid) {
    int ok = 1;
    uint32_t groups = fb_u32(data, size, sub + 12u, &ok);
    uint32_t i;
    if (!ok || groups > 0x100000u) {
        return 0;
    }
    for (i = 0u; i < groups; i++) {
        size_t rec = sub + 16u + (size_t)i * 12u;
        uint32_t start = fb_u32(data, size, rec, &ok);
        uint32_t end = fb_u32(data, size, rec + 4u, &ok);
        uint32_t start_gid = fb_u32(data, size, rec + 8u, &ok);
        if (!ok) {
            return 0;
        }
        if (cp >= start && cp <= end) {
            uint32_t gid = start_gid + (cp - start);
            if (gid == 0u) {
                return 0;
            }
            *out_gid = gid;
            return 1;
        }
    }
    return 0;
}

static int fb_lookup_format6(const uint8_t *data, size_t size, size_t sub,
                             uint32_t cp, uint32_t *out_gid) {
    int ok = 1;
    uint16_t first = fb_u16(data, size, sub + 6u, &ok);
    uint16_t count = fb_u16(data, size, sub + 8u, &ok);
    if (!ok || cp < (uint32_t)first || cp >= (uint32_t)first + (uint32_t)count) {
        return 0;
    }
    {
        uint16_t gid = fb_u16(data, size,
                              sub + 10u + (size_t)(cp - (uint32_t)first) * 2u,
                              &ok);
        if (!ok || gid == 0u) {
            return 0;
        }
        *out_gid = gid;
        return 1;
    }
}

static int fb_lookup_format0(const uint8_t *data, size_t size, size_t sub,
                             uint32_t cp, uint32_t *out_gid) {
    if (cp > 255u || sub + 6u + 256u > size) {
        return 0;
    }
    {
        uint8_t gid = data[sub + 6u + cp];
        if (gid == 0u) {
            return 0;
        }
        *out_gid = gid;
        return 1;
    }
}

static int fb_lookup_subtable(const uint8_t *data, size_t size, size_t sub,
                              uint32_t cp, uint32_t *out_gid) {
    int ok = 1;
    uint16_t format;
    if (sub + 4u > size) {
        return 0;
    }
    format = fb_u16(data, size, sub, &ok);
    if (!ok) {
        return 0;
    }
    if (format == 4u) {
        return fb_lookup_format4(data, size, sub, cp, out_gid);
    }
    if (format == 12u) {
        return fb_lookup_format12(data, size, sub, cp, out_gid);
    }
    if (format == 6u) {
        return fb_lookup_format6(data, size, sub, cp, out_gid);
    }
    if (format == 0u) {
        return fb_lookup_format0(data, size, sub, cp, out_gid);
    }
    return 0;
}

static int fb_cmap_lookup(const uint8_t *data, size_t size,
                          const QwFbTables *tables, uint32_t cp,
                          uint32_t *out_gid) {
    int ok = 1;
    uint32_t cmap_offset = 0u;
    uint32_t cmap_length = 0u;
    uint16_t records;
    uint16_t i;
    if (!fb_find(tables, "cmap", &cmap_offset, &cmap_length) ||
        (size_t)cmap_offset + 4u > size) {
        return 0;
    }
    records = fb_u16(data, size, (size_t)cmap_offset + 2u, &ok);
    if (!ok) {
        return 0;
    }
    for (i = 0u; i < records; i++) {
        size_t rec = (size_t)cmap_offset + 4u + (size_t)i * 8u;
        uint16_t platform;
        uint16_t encoding;
        uint32_t sub_offset;
        size_t sub;
        int unicode;
        if (rec + 8u > size) {
            return 0;
        }
        platform = fb_u16(data, size, rec, &ok);
        encoding = fb_u16(data, size, rec + 2u, &ok);
        sub_offset = fb_u32(data, size, rec + 4u, &ok);
        if (!ok) {
            return 0;
        }
        unicode = platform == 0u ||
                  (platform == 3u && (encoding == 1u || encoding == 10u));
        if (!unicode) {
            continue;
        }
        sub = (size_t)cmap_offset + (size_t)sub_offset;
        if (sub >= size || sub < (size_t)cmap_offset) {
            continue;
        }
        if (fb_lookup_subtable(data, size, sub, cp, out_gid)) {
            return 1;
        }
    }
    return 0;
}

int qw_pdf_font_facebuf_is_single_sfnt(const QwPdfFontSourceFace *face) {
    if (face == NULL || face->bytes == NULL || face->bytes_size < 12u) {
        return 0;
    }
    if (memcmp(face->bytes, "ttcf", 4u) == 0) {
        return 0;
    }
    /* Only TrueType sfnt is bridged by qw_pdf_glyph_outline here. */
    return face->bytes[0] == 0x00 && face->bytes[1] == 0x01 &&
                   face->bytes[2] == 0x00 && face->bytes[3] == 0x00
               ? 1
               : 0;
}

int qw_pdf_font_facebuf_cmap_gid(const QwPdfFontSourceFace *face,
                                 uint32_t codepoint, uint32_t *out_gid) {
    const uint8_t *data;
    size_t size = 0u;
    QwFbTables tables;
    if (face == NULL || out_gid == NULL || !face->coverage_known) {
        return 0;
    }
    data = qw_pdf_font_source_face_bytes(face, &size);
    if (data == NULL || size < 12u) {
        return 0;
    }
    if (!fb_read_tables(face, data, size, &tables)) {
        return 0;
    }
    return fb_cmap_lookup(data, size, &tables, codepoint, out_gid);
}

int qw_pdf_font_facebuf_advance_1000(const QwPdfFontSourceFace *face,
                                     uint32_t gid, double *out_advance) {
    const uint8_t *data;
    size_t size = 0u;
    QwFbTables tables;
    uint32_t hhea_offset = 0u;
    uint32_t hhea_length = 0u;
    uint32_t hmtx_offset = 0u;
    uint32_t hmtx_length = 0u;
    uint16_t num_h_metrics;
    unsigned upem;
    int ok = 1;
    uint32_t index;
    if (face == NULL || out_advance == NULL) {
        return 0;
    }
    data = qw_pdf_font_source_face_bytes(face, &size);
    if (data == NULL || size < 12u) {
        return 0;
    }
    if (!fb_read_tables(face, data, size, &tables) ||
        !fb_find(&tables, "hhea", &hhea_offset, &hhea_length) ||
        !fb_find(&tables, "hmtx", &hmtx_offset, &hmtx_length) ||
        (size_t)hhea_offset + 36u > size) {
        return 0;
    }
    num_h_metrics = fb_u16(data, size, (size_t)hhea_offset + 34u, &ok);
    if (!ok || num_h_metrics == 0u) {
        return 0;
    }
    upem = face->units_per_em;
    if (upem == 0u) {
        uint32_t head_offset = 0u;
        uint32_t head_length = 0u;
        if (fb_find(&tables, "head", &head_offset, &head_length) &&
            (size_t)head_offset + 20u <= size) {
            upem = fb_u16(data, size, (size_t)head_offset + 18u, &ok);
        }
        if (!ok || upem == 0u) {
            return 0;
        }
    }
    index = gid;
    if (index >= (uint32_t)num_h_metrics) {
        index = (uint32_t)num_h_metrics - 1u;
    }
    if ((size_t)hmtx_offset + (size_t)index * 4u + 2u > size ||
        (size_t)index * 4u + 2u > (size_t)hmtx_length) {
        return 0;
    }
    {
        uint16_t advance = fb_u16(data, size,
                                  (size_t)hmtx_offset + (size_t)index * 4u,
                                  &ok);
        if (!ok) {
            return 0;
        }
        *out_advance = (double)advance * 1000.0 / (double)upem;
        return 1;
    }
}

int qw_pdf_font_facebuf_ttf_outline(const QwPdfFontSourceFace *face,
                                    uint32_t gid, QwPdfGlyphOutline *outline) {
    size_t size = 0u;
    const uint8_t *data;
    if (face == NULL || outline == NULL ||
        face->outline != QW_PDF_FONT_OUTLINE_TRUETYPE) {
        return 0;
    }
    if (!qw_pdf_font_facebuf_is_single_sfnt(face)) {
        return 0;
    }
    data = qw_pdf_font_source_face_bytes(face, &size);
    if (data == NULL || size < 12u) {
        return 0;
    }
    return qw_pdf_glyph_outline(data, size, gid, outline) == 0 ? 0 : 1;
}
