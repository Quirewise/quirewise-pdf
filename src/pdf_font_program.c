/*
 * T04 embedded font program loader and glyph-id lookups.  See
 * pdf_font_program.h for the contract.
 */

#include "pdf_font_program.h"

#include <string.h>

#include "pdf_cmap.h"
#include "quirewise/pdf/internal/pdf_internal.h"

/* ------------------------------------------------------------- helpers --- */

static uint16_t program_u16(const uint8_t *data, size_t size, size_t offset,
                            int *ok) {
    if (offset + 2u > size) {
        *ok = 0;
        return 0u;
    }
    return (uint16_t)((data[offset] << 8) | data[offset + 1u]);
}

static uint32_t program_u32(const uint8_t *data, size_t size, size_t offset,
                            int *ok) {
    if (offset + 4u > size) {
        *ok = 0;
        return 0u;
    }
    return ((uint32_t)data[offset] << 24) |
           ((uint32_t)data[offset + 1u] << 16) |
           ((uint32_t)data[offset + 2u] << 8) | (uint32_t)data[offset + 3u];
}

static int sfnt_magic(const uint8_t *data, size_t size) {
    if (size < 12u) {
        return 0;
    }
    return memcmp(data, "\x00\x01\x00\x00", 4u) == 0 ||
           memcmp(data, "true", 4u) == 0 || memcmp(data, "typ1", 4u) == 0 ||
           memcmp(data, "OTTO", 4u) == 0;
}

static int sfnt_find_table(const uint8_t *font, size_t size, const char *tag,
                           size_t *out_offset, size_t *out_length) {
    int ok = 1;
    uint16_t table_count;
    size_t index;

    if (!sfnt_magic(font, size)) {
        return 0;
    }
    table_count = program_u16(font, size, 4u, &ok);
    if (!ok) {
        return 0;
    }
    for (index = 0u; index < (size_t)table_count; index++) {
        size_t record = 12u + index * 16u;
        uint32_t offset;
        uint32_t length;
        if (record + 16u > size) {
            return 0;
        }
        if (memcmp(font + record, tag, 4u) != 0) {
            continue;
        }
        offset = program_u32(font, size, record + 8u, &ok);
        length = program_u32(font, size, record + 12u, &ok);
        if (!ok || (size_t)offset > size ||
            (size_t)length > size - (size_t)offset) {
            return 0;
        }
        *out_offset = (size_t)offset;
        *out_length = (size_t)length;
        return 1;
    }
    return 0;
}

/* ------------------------------------------------------- program load ---- */

static int stream_to_arena(QwPdfDocument *document, QwPdfObj *stream,
                           QwArena *arena, const uint8_t **out_data,
                           size_t *out_size) {
    QwBuffer decoded;
    QwError error;
    uint8_t *copy;
    int status;

    qw_error_clear(&error);
    qw_buffer_init(&decoded);
    status = qw_pdf_stream_decode(document, stream, &decoded, &error);
    if (status != QW_STATUS_OK || decoded.size == 0u) {
        qw_buffer_free(&decoded);
        return 0;
    }
    copy = (uint8_t *)qw_arena_alloc(arena, decoded.size, 1);
    if (copy == NULL) {
        qw_buffer_free(&decoded);
        return -1;
    }
    memcpy(copy, decoded.data, decoded.size);
    *out_data = copy;
    *out_size = decoded.size;
    qw_buffer_free(&decoded);
    return 1;
}

int qw_pdf_font_program_load(QwPdfDocument *document, QwPdfObj *font_dict,
                             QwArena *arena, QwPdfProgram *out,
                             QwError *error) {
    static const char *const keys[] = {"FontFile2", "FontFile3", "FontFile"};
    QwPdfObj *descriptor;
    QwPdfObj *file = NULL;
    size_t key_index;
    const uint8_t *data = NULL;
    size_t size = 0u;
    int status;

    if (out == NULL) {
        if (error != NULL) {
            qw_error_set(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                         QW_PDF_MAPPING_ERROR_RANGE,
                         "missing font program output");
        }
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    memset(out, 0, sizeof(*out));
    out->kind = QW_PDF_PROGRAM_NONE;
    if (document == NULL || font_dict == NULL || arena == NULL) {
        if (error != NULL) {
            qw_error_set(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                         QW_PDF_MAPPING_ERROR_RANGE,
                         "invalid font program arguments");
        }
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    descriptor = qw_pdf_dict_get(document, font_dict, "FontDescriptor");
    if (descriptor == NULL || descriptor->kind != QW_PDF_DICT) {
        return QW_STATUS_OK;
    }
    for (key_index = 0u; key_index < sizeof(keys) / sizeof(keys[0]);
         key_index++) {
        QwPdfObj *candidate = qw_pdf_dict_get(document, descriptor,
                                              keys[key_index]);
        if (candidate != NULL && candidate->kind == QW_PDF_STREAM) {
            file = candidate;
            break;
        }
    }
    if (file == NULL) {
        return QW_STATUS_OK;
    }
    out->present = 1;
    status = stream_to_arena(document, file, arena, &data, &size);
    if (status < 0) {
        if (error != NULL) {
            qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                         QW_PDF_MAPPING_ERROR_OUT_OF_MEMORY,
                         "cannot copy the font program");
        }
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    if (status == 0) {
        out->stream_failed = 1;
        out->kind = QW_PDF_PROGRAM_UNUSABLE;
        return QW_STATUS_OK;
    }
    out->data = data;
    out->size = size;
    if (qw_pdf_type1_probe(data, size)) {
        out->kind = QW_PDF_PROGRAM_TYPE1;
        out->units_per_em = 1000u;
        return QW_STATUS_OK;
    }
    if (size > 4u && data[0] == 1u) {
        out->kind = QW_PDF_PROGRAM_CFF;
        out->cff = data;
        out->cff_size = size;
        out->units_per_em = 1000u;
        return QW_STATUS_OK;
    }
    if (size >= 12u && memcmp(data, "OTTO", 4u) == 0) {
        size_t cff_offset = 0u;
        size_t cff_length = 0u;
        if (sfnt_find_table(data, size, "CFF ", &cff_offset, &cff_length)) {
            out->kind = QW_PDF_PROGRAM_CFF;
            out->cff = data + cff_offset;
            out->cff_size = cff_length;
            out->units_per_em = 1000u;
        } else {
            out->kind = QW_PDF_PROGRAM_UNUSABLE;
        }
        return QW_STATUS_OK;
    }
    if (sfnt_magic(data, size)) {
        out->kind = QW_PDF_PROGRAM_TRUETYPE;
        out->units_per_em = qw_pdf_glyph_units_per_em(data, size);
        if (out->units_per_em == 0u) {
            out->units_per_em = 1000u;
        }
        return QW_STATUS_OK;
    }
    out->kind = QW_PDF_PROGRAM_UNUSABLE;
    return QW_STATUS_OK;
}

/* ---------------------------------------------------------- TTF cmap ----- */

typedef struct QwPdfTtfCmap {
    const uint8_t *table;
    size_t size;
} QwPdfTtfCmap;

static int ttf_cmap_open(const QwPdfProgram *program, QwPdfTtfCmap *out) {
    size_t offset = 0u;
    size_t length = 0u;

    if (program == NULL || program->kind != QW_PDF_PROGRAM_TRUETYPE ||
        program->data == NULL) {
        return 0;
    }
    if (!sfnt_find_table(program->data, program->size, "cmap", &offset,
                         &length) ||
        length < 4u) {
        return 0;
    }
    out->table = program->data + offset;
    out->size = length;
    return 1;
}

static int ttf_cmap_record(const QwPdfTtfCmap *cmap, size_t index,
                           uint16_t *out_platform, uint16_t *out_encoding,
                           size_t *out_subtable) {
    int ok = 1;
    uint16_t count;
    size_t record;
    uint32_t offset;

    if (cmap == NULL || cmap->size < 4u) {
        return 0;
    }
    count = program_u16(cmap->table, cmap->size, 2u, &ok);
    if (!ok || index >= (size_t)count) {
        return 0;
    }
    record = 4u + index * 8u;
    if (record + 8u > cmap->size) {
        return 0;
    }
    *out_platform = program_u16(cmap->table, cmap->size, record, &ok);
    *out_encoding = program_u16(cmap->table, cmap->size, record + 2u, &ok);
    offset = program_u32(cmap->table, cmap->size, record + 4u, &ok);
    if (!ok || (size_t)offset >= cmap->size) {
        return 0;
    }
    *out_subtable = (size_t)offset;
    return 1;
}

/* Maps one code through a cmap subtable (formats 0, 4, 6, 12). */
static uint32_t ttf_subtable_gid(const QwPdfTtfCmap *cmap, size_t subtable,
                                 uint32_t code) {
    const uint8_t *t = cmap->table;
    size_t size = cmap->size;
    int ok = 1;
    uint16_t format;

    if (subtable + 2u > size) {
        return 0u;
    }
    format = program_u16(t, size, subtable, &ok);
    if (!ok) {
        return 0u;
    }
    if (format == 0u) {
        if (code > 255u || subtable + 6u + 256u > size) {
            return 0u;
        }
        return t[subtable + 6u + (size_t)code];
    }
    if (format == 6u) {
        uint16_t first;
        uint16_t count;
        size_t entry;
        if (subtable + 10u > size) {
            return 0u;
        }
        first = program_u16(t, size, subtable + 6u, &ok);
        count = program_u16(t, size, subtable + 8u, &ok);
        if (!ok || code < (uint32_t)first || code - first >= (uint32_t)count) {
            return 0u;
        }
        entry = subtable + 10u + (size_t)(code - first) * 2u;
        if (entry + 2u > size) {
            return 0u;
        }
        return program_u16(t, size, entry, &ok);
    }
    if (format == 4u) {
        uint16_t seg_x2;
        size_t seg_count;
        size_t ends;
        size_t starts;
        size_t deltas;
        size_t ranges;
        size_t segment;
        if (subtable + 14u > size) {
            return 0u;
        }
        seg_x2 = program_u16(t, size, subtable + 6u, &ok);
        seg_count = (size_t)seg_x2 / 2u;
        if (!ok || seg_count == 0u) {
            return 0u;
        }
        ends = subtable + 14u;
        starts = ends + seg_count * 2u + 2u;
        deltas = starts + seg_count * 2u;
        ranges = deltas + seg_count * 2u;
        if (ranges + seg_count * 2u > size) {
            return 0u;
        }
        for (segment = 0u; segment < seg_count; segment++) {
            uint16_t end = program_u16(t, size, ends + segment * 2u, &ok);
            uint16_t start;
            uint16_t delta;
            uint16_t range_offset;
            if (!ok) {
                return 0u;
            }
            if (code > (uint32_t)end) {
                continue;
            }
            start = program_u16(t, size, starts + segment * 2u, &ok);
            if (!ok) {
                return 0u;
            }
            if (code < (uint32_t)start) {
                return 0u;
            }
            delta = program_u16(t, size, deltas + segment * 2u, &ok);
            range_offset = program_u16(t, size, ranges + segment * 2u, &ok);
            if (!ok) {
                return 0u;
            }
            if (range_offset == 0u) {
                return ((uint32_t)code + (uint32_t)delta) & 0xFFFFu;
            }
            {
                size_t address = ranges + segment * 2u + (size_t)range_offset +
                                 (size_t)(code - start) * 2u;
                uint32_t glyph;
                if (address + 2u > size) {
                    return 0u;
                }
                glyph = program_u16(t, size, address, &ok);
                if (!ok || glyph == 0u) {
                    return 0u;
                }
                return (glyph + (uint32_t)delta) & 0xFFFFu;
            }
        }
        return 0u;
    }
    if (format == 12u) {
        uint32_t group_count;
        uint32_t group;
        if (subtable + 16u > size) {
            return 0u;
        }
        group_count = program_u32(t, size, subtable + 12u, &ok);
        if (!ok || (uint64_t)subtable + 16u + (uint64_t)group_count * 12u >
                       (uint64_t)size) {
            return 0u;
        }
        for (group = 0u; group < group_count; group++) {
            size_t at = subtable + 16u + (size_t)group * 12u;
            uint32_t first = program_u32(t, size, at, &ok);
            uint32_t last = program_u32(t, size, at + 4u, &ok);
            uint32_t glyph = program_u32(t, size, at + 8u, &ok);
            if (!ok || first > last) {
                return 0u;
            }
            if (code >= first && code <= last) {
                return glyph + (code - first);
            }
        }
        return 0u;
    }
    return 0u;
}

static int ttf_platform_kind(uint16_t platform, uint16_t encoding) {
    /* 1 = Unicode, 2 = symbol (3,0), 3 = legacy MacRoman (1,0) */
    if (platform == 0u) {
        return 1;
    }
    if (platform == 3u && encoding == 1u) {
        return 1;
    }
    if (platform == 3u && encoding == 10u) {
        return 1;
    }
    if (platform == 3u && encoding == 0u) {
        return 2;
    }
    if (platform == 1u && encoding == 0u) {
        return 3;
    }
    return 0;
}

static uint32_t ttf_gid_by_kind(const QwPdfProgram *program, uint32_t code,
                                int kind) {
    QwPdfTtfCmap cmap;
    uint16_t count = 0u;
    int ok = 1;
    size_t index;

    if (!ttf_cmap_open(program, &cmap)) {
        return 0u;
    }
    count = program_u16(cmap.table, cmap.size, 2u, &ok);
    if (!ok) {
        return 0u;
    }
    for (index = 0u; index < (size_t)count; index++) {
        uint16_t platform;
        uint16_t encoding;
        size_t subtable;
        if (!ttf_cmap_record(&cmap, index, &platform, &encoding, &subtable)) {
            continue;
        }
        if (ttf_platform_kind(platform, encoding) != kind) {
            continue;
        }
        {
            uint32_t gid = ttf_subtable_gid(&cmap, subtable, code);
            if (gid != 0u) {
                return gid;
            }
        }
    }
    return 0u;
}

uint32_t qw_pdf_program_ttf_gid_unicode(const QwPdfProgram *program,
                                        uint32_t scalar) {
    return ttf_gid_by_kind(program, scalar, 1);
}

uint32_t qw_pdf_program_ttf_gid_symbol(const QwPdfProgram *program,
                                       uint32_t code) {
    uint32_t gid;

    if (code > 0xFFFFu) {
        return 0u;
    }
    gid = ttf_gid_by_kind(program, 0xF000u + code, 2);
    if (gid == 0u) {
        gid = ttf_gid_by_kind(program, code, 2);
    }
    return gid;
}

uint32_t qw_pdf_program_ttf_gid_mac(const QwPdfProgram *program,
                                    uint32_t code) {
    uint32_t gid;

    if (code > 255u) {
        return 0u;
    }
    gid = ttf_gid_by_kind(program, code, 3);
    if (gid == 0u) {
        gid = ttf_gid_by_kind(program, code, 2);
    }
    return gid;
}

int qw_pdf_program_has_cmap(const QwPdfProgram *program) {
    QwPdfTtfCmap cmap;
    int ok = 1;
    uint16_t count;

    if (!ttf_cmap_open(program, &cmap)) {
        return 0;
    }
    count = program_u16(cmap.table, cmap.size, 2u, &ok);
    return ok && count > 0u;
}

typedef struct QwPdfReverseScan {
    uint32_t want;
    uint32_t scalar;
    int found;
    int ambiguous;
    uint64_t budget;
} QwPdfReverseScan;

static void reverse_note(QwPdfReverseScan *scan, uint32_t scalar) {
    if (scan->ambiguous) {
        return;
    }
    if (!scan->found) {
        scan->found = 1;
        scan->scalar = scalar;
    } else if (scan->scalar != scalar) {
        scan->ambiguous = 1;
    }
}

static void scan_subtable_reverse(const QwPdfTtfCmap *cmap, size_t subtable,
                                  QwPdfReverseScan *scan) {
    const uint8_t *t = cmap->table;
    size_t size = cmap->size;
    int ok = 1;
    uint16_t format;

    if (subtable + 2u > size) {
        return;
    }
    format = program_u16(t, size, subtable, &ok);
    if (!ok) {
        return;
    }
    if (format == 0u) {
        size_t code;
        if (subtable + 6u + 256u > size) {
            return;
        }
        for (code = 0u; code < 256u; code++) {
            if (t[subtable + 6u + code] == scan->want) {
                reverse_note(scan, (uint32_t)code);
            }
        }
        return;
    }
    if (format == 6u) {
        uint16_t first;
        uint16_t count;
        uint32_t code;
        if (subtable + 10u > size) {
            return;
        }
        first = program_u16(t, size, subtable + 6u, &ok);
        count = program_u16(t, size, subtable + 8u, &ok);
        if (!ok || subtable + 10u + (size_t)count * 2u > size) {
            return;
        }
        for (code = 0u; code < (uint32_t)count; code++) {
            uint16_t gid = program_u16(t, size,
                                       subtable + 10u + (size_t)code * 2u, &ok);
            if (ok && gid == scan->want) {
                reverse_note(scan, (uint32_t)first + code);
            }
        }
        return;
    }
    if (format == 4u) {
        uint16_t seg_x2;
        size_t seg_count;
        size_t ends;
        size_t starts;
        size_t deltas;
        size_t ranges;
        size_t segment;
        if (subtable + 14u > size) {
            return;
        }
        seg_x2 = program_u16(t, size, subtable + 6u, &ok);
        seg_count = (size_t)seg_x2 / 2u;
        if (!ok || seg_count == 0u) {
            return;
        }
        ends = subtable + 14u;
        starts = ends + seg_count * 2u + 2u;
        deltas = starts + seg_count * 2u;
        ranges = deltas + seg_count * 2u;
        if (ranges + seg_count * 2u > size) {
            return;
        }
        for (segment = 0u; segment < seg_count && !scan->ambiguous;
             segment++) {
            uint16_t end = program_u16(t, size, ends + segment * 2u, &ok);
            uint16_t start;
            uint16_t delta;
            uint16_t range_offset;
            uint32_t code;
            if (!ok) {
                return;
            }
            start = program_u16(t, size, starts + segment * 2u, &ok);
            delta = program_u16(t, size, deltas + segment * 2u, &ok);
            range_offset = program_u16(t, size, ranges + segment * 2u, &ok);
            if (!ok || start > end) {
                return;
            }
            if (start == 0xFFFFu && end == 0xFFFFu) {
                continue;
            }
            for (code = start; code <= end; code++) {
                uint32_t gid;
                if (++scan->budget > 2000000u) {
                    scan->ambiguous = 1;
                    return;
                }
                if (range_offset == 0u) {
                    gid = (code + (uint32_t)delta) & 0xFFFFu;
                } else {
                    size_t address = ranges + segment * 2u +
                                     (size_t)range_offset +
                                     (size_t)(code - start) * 2u;
                    uint32_t glyph;
                    if (address + 2u > size) {
                        break;
                    }
                    glyph = program_u16(t, size, address, &ok);
                    if (!ok || glyph == 0u) {
                        continue;
                    }
                    gid = (glyph + (uint32_t)delta) & 0xFFFFu;
                }
                if (gid == scan->want) {
                    reverse_note(scan, code);
                }
            }
        }
        return;
    }
    if (format == 12u) {
        uint32_t group_count;
        uint32_t group;
        if (subtable + 16u > size) {
            return;
        }
        group_count = program_u32(t, size, subtable + 12u, &ok);
        if (!ok || (uint64_t)subtable + 16u + (uint64_t)group_count * 12u >
                       (uint64_t)size) {
            return;
        }
        for (group = 0u; group < group_count && !scan->ambiguous; group++) {
            size_t at = subtable + 16u + (size_t)group * 12u;
            uint32_t first = program_u32(t, size, at, &ok);
            uint32_t last = program_u32(t, size, at + 4u, &ok);
            uint32_t glyph = program_u32(t, size, at + 8u, &ok);
            if (!ok || first > last) {
                return;
            }
            if (scan->want >= glyph &&
                scan->want - glyph <= last - first) {
                reverse_note(scan, first + (scan->want - glyph));
            }
        }
        return;
    }
}

int qw_pdf_program_ttf_unicode_for_gid(const QwPdfProgram *program,
                                       uint32_t gid, uint32_t *out_scalar) {
    QwPdfTtfCmap cmap;
    QwPdfReverseScan scan;
    uint16_t count = 0u;
    int ok = 1;
    size_t index;

    if (gid == 0u || !ttf_cmap_open(program, &cmap)) {
        return 0;
    }
    count = program_u16(cmap.table, cmap.size, 2u, &ok);
    if (!ok) {
        return 0;
    }
    memset(&scan, 0, sizeof(scan));
    scan.want = gid;
    for (index = 0u; index < (size_t)count && !scan.ambiguous; index++) {
        uint16_t platform;
        uint16_t encoding;
        size_t subtable;
        if (!ttf_cmap_record(&cmap, index, &platform, &encoding, &subtable)) {
            continue;
        }
        if (ttf_platform_kind(platform, encoding) != 1) {
            continue;
        }
        scan_subtable_reverse(&cmap, subtable, &scan);
    }
    if (scan.found && !scan.ambiguous) {
        *out_scalar = scan.scalar;
        return 1;
    }
    return 0;
}

/* ---------------------------------------------------- CFF / Type1 GID ---- */

int qw_pdf_program_gid_by_name(const QwPdfProgram *program, const char *name,
                               uint32_t *out_gid) {
    uint32_t gid = 0u;

    if (program == NULL || name == NULL || name[0] == '\0' ||
        out_gid == NULL) {
        return 0;
    }
    if (program->kind == QW_PDF_PROGRAM_CFF && program->cff != NULL &&
        program->cff_size > 0u) {
        if (qw_pdf_cff_gid_for_name(program->cff, program->cff_size, name,
                                    &gid) &&
            gid != 0u) {
            *out_gid = gid;
            return 1;
        }
        return 0;
    }
    if (program->kind == QW_PDF_PROGRAM_TYPE1 && program->data != NULL &&
        program->size > 0u) {
        if (qw_pdf_type1_gid_for_name(program->data, program->size, name,
                                      &gid) &&
            gid != 0u) {
            *out_gid = gid;
            return 1;
        }
        return 0;
    }
    return 0;
}

int qw_pdf_program_gid_for_cid(const QwPdfProgram *program, uint32_t cid,
                               uint32_t *out_gid) {
    uint32_t gid = 0u;

    if (program == NULL || out_gid == NULL ||
        program->kind != QW_PDF_PROGRAM_CFF || program->cff == NULL ||
        program->cff_size == 0u) {
        return 0;
    }
    if (!qw_pdf_cff_gid_for_cid(program->cff, program->cff_size, cid, &gid) ||
        gid == 0u) {
        return 0;
    }
    *out_gid = gid;
    return 1;
}
