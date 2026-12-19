#if defined(_MSC_VER)
#  define _CRT_SECURE_NO_WARNINGS 1
#endif

#include "pdf_font_source_parse.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pdf_font_source_fs.h"

#define QW_PDF_FS_MAX_TABLES 128u
#define QW_PDF_FS_MAX_FACES 64u
#define QW_PDF_FS_MAX_TABLE_BYTES ((size_t)16u * 1024u * 1024u)
#define QW_PDF_FS_MAX_RANGES 65536u

typedef struct QwPdfFontReader {
    FILE *file;
    const uint8_t *mem;
    uint64_t size;
} QwPdfFontReader;

typedef struct QwPdfFontTable {
    char tag[4];
    uint32_t offset;
    uint32_t length;
} QwPdfFontTable;

typedef struct QwPdfFontRange {
    uint32_t first;
    uint32_t last;
} QwPdfFontRange;

typedef struct QwPdfFontRangeVec {
    QwPdfFontRange *items;
    size_t count;
    size_t capacity;
} QwPdfFontRangeVec;

static uint16_t qw_pdf_fs_u16(const uint8_t *data, size_t offset)
{
    return (uint16_t)(((uint16_t)data[offset] << 8) | data[offset + 1u]);
}

static uint32_t qw_pdf_fs_u32(const uint8_t *data, size_t offset)
{
    return ((uint32_t)data[offset] << 24) | ((uint32_t)data[offset + 1u] << 16) |
           ((uint32_t)data[offset + 2u] << 8) | data[offset + 3u];
}

static int32_t qw_pdf_fs_s32(const uint8_t *data, size_t offset)
{
    uint32_t value = qw_pdf_fs_u32(data, offset);
    if (value >= 0x80000000u) {
        return -(int32_t)(0x100000000u - value);
    }
    return (int32_t)value;
}

static int qw_pdf_fs_reader_read(const QwPdfFontReader *reader,
                                 uint64_t offset, void *out, size_t length)
{
    if (offset > reader->size || (uint64_t)length > reader->size - offset) {
        return 0;
    }
    if (reader->mem != NULL) {
        memcpy(out, reader->mem + (size_t)offset, length);
        return 1;
    }
    if (reader->file == NULL) {
        return 0;
    }
    if (fseek(reader->file, (long)offset, SEEK_SET) != 0) {
        return 0;
    }
    return fread(out, 1u, length, reader->file) == length;
}

static uint8_t *qw_pdf_fs_reader_alloc(const QwPdfFontReader *reader,
                                       uint32_t offset, uint32_t length)
{
    uint8_t *buf;
    if (length == 0u || (size_t)length > QW_PDF_FS_MAX_TABLE_BYTES) {
        return NULL;
    }
    buf = (uint8_t *)malloc((size_t)length);
    if (buf == NULL) {
        return NULL;
    }
    if (!qw_pdf_fs_reader_read(reader, offset, buf, (size_t)length)) {
        free(buf);
        return NULL;
    }
    return buf;
}

static const QwPdfFontTable *qw_pdf_fs_find(const QwPdfFontTable *tables,
                                            size_t count, const char *tag)
{
    size_t i;
    for (i = 0u; i < count; i++) {
        if (memcmp(tables[i].tag, tag, 4u) == 0) {
            return &tables[i];
        }
    }
    return NULL;
}

/* --------------------------------------------------------------- UTF-8 --- */

static char *qw_pdf_fs_utf16be_to_utf8(const uint8_t *data, size_t length)
{
    size_t units = length / 2u;
    size_t i;
    size_t used = 0u;
    char *out = (char *)malloc(units * 3u + 1u);
    if (out == NULL) {
        return NULL;
    }
    for (i = 0u; i < units; i++) {
        uint32_t cp = (uint32_t)qw_pdf_fs_u16(data, i * 2u);
        if (cp >= 0xD800u && cp <= 0xDBFFu && i + 1u < units) {
            uint32_t low = (uint32_t)qw_pdf_fs_u16(data, (i + 1u) * 2u);
            if (low >= 0xDC00u && low <= 0xDFFFu) {
                cp = 0x10000u + ((cp - 0xD800u) << 10) + (low - 0xDC00u);
                i++;
            } else {
                cp = 0xFFFDu;
            }
        } else if (cp >= 0xD800u && cp <= 0xDFFFu) {
            cp = 0xFFFDu;
        }
        if (cp < 0x80u) {
            out[used++] = (char)cp;
        } else if (cp < 0x800u) {
            out[used++] = (char)(0xC0u | (cp >> 6));
            out[used++] = (char)(0x80u | (cp & 0x3Fu));
        } else if (cp < 0x10000u) {
            out[used++] = (char)(0xE0u | (cp >> 12));
            out[used++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
            out[used++] = (char)(0x80u | (cp & 0x3Fu));
        } else {
            out[used++] = (char)(0xF0u | (cp >> 18));
            out[used++] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
            out[used++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
            out[used++] = (char)(0x80u | (cp & 0x3Fu));
        }
    }
    out[used] = '\0';
    return out;
}

/* Mac Roman names are legacy-only; keep ASCII and replace high bytes so a
 * non-Unicode name never produces mojibake that could collide with a real
 * family name. */
static char *qw_pdf_fs_macroman_to_utf8(const uint8_t *data, size_t length)
{
    size_t i;
    char *out = (char *)malloc(length + 1u);
    if (out == NULL) {
        return NULL;
    }
    for (i = 0u; i < length; i++) {
        out[i] = data[i] < 0x80u ? (char)data[i] : '?';
    }
    out[length] = '\0';
    return out;
}

/* --------------------------------------------------------------- names --- */

static unsigned int qw_pdf_fs_name_score(unsigned platform,
                                         unsigned encoding,
                                         unsigned language)
{
    unsigned score = 10u;
    if (platform == 3u) {
        score = (encoding == 1u || encoding == 10u) ? 100u : 80u;
        if (language == 0x0409u) {
            score += 10u;
        }
    } else if (platform == 0u) {
        score = 70u;
    } else if (platform == 1u && encoding == 0u) {
        score = 40u;
    }
    return score;
}

static int qw_pdf_fs_parse_name(const uint8_t *data, size_t length,
                                char **out_family, char **out_family_legacy,
                                char **out_subfamily,
                                char **out_subfamily_legacy,
                                char **out_full_name,
                                char **out_postscript_name,
                                char **out_copyright, char **out_license,
                                const char **out_code,
                                const char **out_message)
{
    static const unsigned wanted[] = {0u, 1u, 2u, 4u, 6u, 13u, 16u, 17u};
    char *best[18];
    unsigned best_score[18];
    size_t i;
    unsigned format;
    unsigned count;
    unsigned string_offset;
    memset(best, 0, sizeof(best));
    memset(best_score, 0, sizeof(best_score));
    if (length < 6u) {
        *out_code = "pdf/font/corrupt_name";
        *out_message = "name table is truncated";
        return 0;
    }
    format = qw_pdf_fs_u16(data, 0u);
    count = qw_pdf_fs_u16(data, 2u);
    string_offset = qw_pdf_fs_u16(data, 4u);
    if ((format != 0u && format != 1u) || 6u + (size_t)count * 12u > length ||
        (size_t)string_offset > length) {
        *out_code = "pdf/font/corrupt_name";
        *out_message = "name table header or records are invalid";
        return 0;
    }
    for (i = 0u; i < count; i++) {
        size_t record = 6u + i * 12u;
        unsigned platform = qw_pdf_fs_u16(data, record);
        unsigned encoding = qw_pdf_fs_u16(data, record + 2u);
        unsigned language = qw_pdf_fs_u16(data, record + 4u);
        unsigned name_id = qw_pdf_fs_u16(data, record + 6u);
        unsigned name_length = qw_pdf_fs_u16(data, record + 8u);
        unsigned name_offset = qw_pdf_fs_u16(data, record + 10u);
        size_t start = (size_t)string_offset + name_offset;
        char *decoded;
        unsigned score;
        size_t w;
        int wanted_id = 0;
        for (w = 0u; w < sizeof(wanted) / sizeof(wanted[0]); w++) {
            if (wanted[w] == name_id) {
                wanted_id = 1;
                break;
            }
        }
        if (!wanted_id || name_id >= 18u || name_length == 0u) {
            continue;
        }
        if (start > length || (size_t)name_length > length - start) {
            *out_code = "pdf/font/corrupt_name";
            *out_message = "name record points outside the name table";
            for (w = 0u; w < 18u; w++) {
                free(best[w]);
            }
            return 0;
        }
        if (platform == 0u || platform == 3u) {
            decoded = qw_pdf_fs_utf16be_to_utf8(data + start, name_length);
        } else if (platform == 1u) {
            decoded = qw_pdf_fs_macroman_to_utf8(data + start, name_length);
        } else {
            decoded = NULL;
        }
        if (decoded == NULL) {
            for (w = 0u; w < 18u; w++) {
                free(best[w]);
            }
            *out_code = "pdf/font/out_of_memory";
            *out_message = "out of memory while decoding the name table";
            return 0;
        }
        score = qw_pdf_fs_name_score(platform, encoding, language);
        if (best[name_id] == NULL || score > best_score[name_id]) {
            free(best[name_id]);
            best[name_id] = decoded;
            best_score[name_id] = score;
        } else {
            free(decoded);
        }
    }
    /* Duplicate legacy and typographic spellings are the common case; keep
     * the legacy copy only when it actually differs. */
    if (best[16] != NULL && best[1] != NULL &&
        strcmp(best[16], best[1]) == 0) {
        free(best[1]);
        best[1] = NULL;
    }
    if (best[17] != NULL && best[2] != NULL &&
        strcmp(best[17], best[2]) == 0) {
        free(best[2]);
        best[2] = NULL;
    }
    *out_family = best[16] != NULL ? best[16] : best[1];
    *out_family_legacy = (best[16] != NULL) ? best[1] : NULL;
    *out_subfamily = best[17] != NULL ? best[17] : best[2];
    *out_subfamily_legacy = (best[17] != NULL) ? best[2] : NULL;
    *out_full_name = best[4];
    *out_postscript_name = best[6];
    *out_copyright = best[0];
    *out_license = best[13];
    for (i = 0u; i < 18u; i++) {
        if (best[i] != NULL && best[i] != *out_family &&
            best[i] != *out_family_legacy && best[i] != *out_subfamily &&
            best[i] != *out_subfamily_legacy && best[i] != *out_full_name &&
            best[i] != *out_postscript_name && best[i] != *out_copyright &&
            best[i] != *out_license) {
            free(best[i]);
        }
    }
    if (*out_family == NULL) {
        *out_code = "pdf/font/corrupt_name";
        *out_message = "name table has no family name";
        return 0;
    }
    return 1;
}

/* ---------------------------------------------------------------- cmap --- */

static int qw_pdf_fs_rv_add(QwPdfFontRangeVec *vec, uint32_t first,
                            uint32_t last)
{
    if (first > last) {
        return 1;
    }
    if (vec->count > 0u && first <= vec->items[vec->count - 1u].last + 1u) {
        /* Overlapping or adjacent to the previous range; merging here is only
         * valid because each subtable is walked in ascending code order. */
        if (last > vec->items[vec->count - 1u].last) {
            vec->items[vec->count - 1u].last = last;
        }
        return 1;
    }
    if (vec->count >= QW_PDF_FS_MAX_RANGES) {
        return 0;
    }
    if (vec->count == vec->capacity) {
        size_t grown = vec->capacity == 0u ? 64u : vec->capacity * 2u;
        QwPdfFontRange *items =
            (QwPdfFontRange *)realloc(vec->items, grown * sizeof(*items));
        if (items == NULL) {
            return 0;
        }
        vec->items = items;
        vec->capacity = grown;
    }
    vec->items[vec->count].first = first;
    vec->items[vec->count].last = last;
    vec->count++;
    return 1;
}

static int qw_pdf_fs_range_compare(const void *left, const void *right)
{
    const QwPdfFontRange *a = (const QwPdfFontRange *)left;
    const QwPdfFontRange *b = (const QwPdfFontRange *)right;
    if (a->first < b->first) {
        return -1;
    }
    if (a->first > b->first) {
        return 1;
    }
    if (a->last < b->last) {
        return -1;
    }
    if (a->last > b->last) {
        return 1;
    }
    return 0;
}

static int qw_pdf_fs_parse_cmap4(const uint8_t *cmap, size_t cmap_length,
                                 size_t offset, QwPdfFontRangeVec *vec)
{
    unsigned seg_count_x2;
    unsigned seg_count;
    size_t end_off;
    size_t start_off;
    size_t delta_off;
    size_t range_off;
    unsigned seg;
    if (offset + 16u > cmap_length) {
        return 0;
    }
    if (qw_pdf_fs_u16(cmap, offset) != 4u) {
        return 0;
    }
    seg_count_x2 = qw_pdf_fs_u16(cmap, offset + 6u);
    if (seg_count_x2 == 0u || (seg_count_x2 & 1u) != 0u) {
        return 0;
    }
    seg_count = seg_count_x2 / 2u;
    if (16u + (size_t)seg_count * 8u > cmap_length - offset) {
        return 0;
    }
    end_off = offset + 14u;
    start_off = end_off + seg_count_x2 + 2u;
    delta_off = start_off + seg_count_x2;
    range_off = delta_off + seg_count_x2;
    for (seg = 0u; seg < seg_count; seg++) {
        unsigned end_code = qw_pdf_fs_u16(cmap, end_off + seg * 2u);
        unsigned start_code = qw_pdf_fs_u16(cmap, start_off + seg * 2u);
        unsigned delta = qw_pdf_fs_u16(cmap, delta_off + seg * 2u);
        unsigned range_offset = qw_pdf_fs_u16(cmap, range_off + seg * 2u);
        size_t base = range_off + seg * 2u;
        unsigned code;
        if (start_code > end_code) {
            return 0;
        }
        for (code = start_code; code <= end_code; code++) {
            unsigned gid;
            if (code == 0xFFFFu) {
                break;
            }
            if (range_offset == 0u) {
                gid = (code + delta) & 0xFFFFu;
            } else {
                size_t glyph_address =
                    base + (size_t)range_offset + (size_t)(code - start_code) * 2u;
                if (glyph_address + 2u > cmap_length) {
                    return 0;
                }
                gid = qw_pdf_fs_u16(cmap, glyph_address);
                if (gid != 0u) {
                    gid = (gid + delta) & 0xFFFFu;
                }
            }
            if (gid != 0u && !qw_pdf_fs_rv_add(vec, code, code)) {
                return 0;
            }
        }
    }
    return 1;
}

static int qw_pdf_fs_parse_cmap12(const uint8_t *cmap, size_t cmap_length,
                                  size_t offset, QwPdfFontRangeVec *vec)
{
    uint32_t groups;
    uint32_t i;
    if (offset + 16u > cmap_length) {
        return 0;
    }
    if (qw_pdf_fs_u16(cmap, offset) != 12u) {
        return 0;
    }
    groups = qw_pdf_fs_u32(cmap, offset + 12u);
    if (groups == 0u || groups > 100000u ||
        offset + 16u + (size_t)groups * 12u > cmap_length) {
        return 0;
    }
    for (i = 0u; i < groups; i++) {
        size_t group = offset + 16u + (size_t)i * 12u;
        uint32_t first = qw_pdf_fs_u32(cmap, group);
        uint32_t last = qw_pdf_fs_u32(cmap, group + 4u);
        uint32_t start_gid = qw_pdf_fs_u32(cmap, group + 8u);
        uint32_t code;
        if (first > last || last > 0x10FFFFu) {
            return 0;
        }
        for (code = first; code <= last; code++) {
            uint32_t gid = start_gid + (code - first);
            if (gid != 0u && !qw_pdf_fs_rv_add(vec, code, code)) {
                return 0;
            }
            if (code == last) {
                break; /* avoid uint32 overflow at 0x10FFFF */
            }
        }
    }
    return 1;
}

static int qw_pdf_fs_parse_cmap6(const uint8_t *cmap, size_t cmap_length,
                                 size_t offset, QwPdfFontRangeVec *vec)
{
    unsigned first;
    unsigned count;
    unsigned i;
    if (offset + 10u > cmap_length) {
        return 0;
    }
    first = qw_pdf_fs_u16(cmap, offset + 6u);
    count = qw_pdf_fs_u16(cmap, offset + 8u);
    if (offset + 10u + (size_t)count * 2u > cmap_length) {
        return 0;
    }
    for (i = 0u; i < count; i++) {
        unsigned gid = qw_pdf_fs_u16(cmap, offset + 10u + (size_t)i * 2u);
        if (gid != 0u && !qw_pdf_fs_rv_add(vec, first + i, first + i)) {
            return 0;
        }
    }
    return 1;
}

static int qw_pdf_fs_parse_cmap0(const uint8_t *cmap, size_t cmap_length,
                                 size_t offset, QwPdfFontRangeVec *vec)
{
    unsigned code;
    if (offset + 262u > cmap_length) {
        return 0;
    }
    for (code = 0u; code < 256u; code++) {
        if (cmap[offset + 6u + code] != 0u &&
            !qw_pdf_fs_rv_add(vec, code, code)) {
            return 0;
        }
    }
    return 1;
}

static int qw_pdf_fs_parse_cmap(const uint8_t *cmap, size_t cmap_length,
                                uint32_t **out_first, uint32_t **out_last,
                                size_t *out_count, uint32_t *out_mapped,
                                int *out_symbolic, const char **out_code,
                                const char **out_message)
{
    QwPdfFontRangeVec vec;
    unsigned tables;
    unsigned i;
    int unicode_seen = 0;
    int symbol_seen = 0;
    memset(&vec, 0, sizeof(vec));
    if (cmap_length < 4u || qw_pdf_fs_u16(cmap, 0u) != 0u) {
        *out_code = "pdf/font/corrupt_cmap";
        *out_message = "cmap header is invalid";
        return 0;
    }
    tables = qw_pdf_fs_u16(cmap, 2u);
    if (tables == 0u || tables > 64u || 4u + (size_t)tables * 8u > cmap_length) {
        *out_code = "pdf/font/corrupt_cmap";
        *out_message = "cmap encoding records are invalid";
        return 0;
    }
    for (i = 0u; i < tables; i++) {
        size_t record = 4u + (size_t)i * 8u;
        unsigned platform = qw_pdf_fs_u16(cmap, record);
        unsigned encoding = qw_pdf_fs_u16(cmap, record + 2u);
        uint32_t sub_offset = qw_pdf_fs_u32(cmap, record + 4u);
        unsigned format;
        int is_unicode = platform == 0u ||
                         (platform == 3u && (encoding == 1u || encoding == 10u));
        int is_symbol = platform == 3u && encoding == 0u;
        int ok = 1;
        if ((size_t)sub_offset + 4u > cmap_length) {
            *out_code = "pdf/font/corrupt_cmap";
            *out_message = "cmap subtable offset points outside the table";
            free(vec.items);
            return 0;
        }
        format = qw_pdf_fs_u16(cmap, sub_offset);
        if (!is_unicode && !is_symbol) {
            continue;
        }
        if (format == 14u) {
            /* Variation selectors are not default character mappings; ignore
             * them for coverage, matching the default-cmap lookup. */
            continue;
        }
        if (format != 0u && format != 4u && format != 6u && format != 12u) {
            /* Format 2/8/10/13 are legacy or rare; ignore them and rely on
             * the remaining subtables (a font with only unsupported formats
             * has no usable Unicode table and is rejected below). */
            continue;
        }
        if (is_unicode) {
            unicode_seen = 1;
        } else {
            symbol_seen = 1;
        }
        switch (format) {
        case 4u:
            ok = qw_pdf_fs_parse_cmap4(cmap, cmap_length, sub_offset, &vec);
            break;
        case 12u:
            ok = qw_pdf_fs_parse_cmap12(cmap, cmap_length, sub_offset, &vec);
            break;
        case 6u:
            ok = qw_pdf_fs_parse_cmap6(cmap, cmap_length, sub_offset, &vec);
            break;
        case 0u:
            ok = qw_pdf_fs_parse_cmap0(cmap, cmap_length, sub_offset, &vec);
            break;
        default:
            ok = 1;
            break;
        }
        if (!ok) {
            *out_code = "pdf/font/corrupt_cmap";
            *out_message = "cmap subtable is malformed or truncated";
            free(vec.items);
            return 0;
        }
    }
    if (!unicode_seen && !symbol_seen) {
        *out_code = "pdf/font/corrupt_cmap";
        *out_message = "cmap has no Unicode or symbol subtable";
        free(vec.items);
        return 0;
    }
    if (vec.count > 1u) {
        qsort(vec.items, vec.count, sizeof(vec.items[0]),
              qw_pdf_fs_range_compare);
    }
    /* Merge after sorting across subtables. */
    {
        size_t read_index;
        size_t write_index = 0u;
        for (read_index = 0u; read_index < vec.count; read_index++) {
            if (write_index > 0u &&
                vec.items[read_index].first <=
                    vec.items[write_index - 1u].last + 1u) {
                if (vec.items[read_index].last >
                    vec.items[write_index - 1u].last) {
                    vec.items[write_index - 1u].last =
                        vec.items[read_index].last;
                }
            } else {
                vec.items[write_index++] = vec.items[read_index];
            }
        }
        vec.count = write_index;
    }
    if (vec.count == 0u) {
        *out_first = NULL;
        *out_last = NULL;
        *out_count = 0u;
        *out_mapped = 0u;
        *out_symbolic = symbol_seen && !unicode_seen;
        free(vec.items);
        return 1;
    }
    {
        uint32_t *first = (uint32_t *)malloc(vec.count * sizeof(uint32_t));
        uint32_t *last = (uint32_t *)malloc(vec.count * sizeof(uint32_t));
        uint32_t mapped = 0u;
        size_t r;
        if (first == NULL || last == NULL) {
            free(first);
            free(last);
            free(vec.items);
            *out_code = "pdf/font/out_of_memory";
            *out_message = "out of memory while storing cmap ranges";
            return 0;
        }
        for (r = 0u; r < vec.count; r++) {
            first[r] = vec.items[r].first;
            last[r] = vec.items[r].last;
            mapped += vec.items[r].last - vec.items[r].first + 1u;
        }
        *out_first = first;
        *out_last = last;
        *out_count = vec.count;
        *out_mapped = mapped;
        *out_symbolic = symbol_seen && !unicode_seen;
    }
    free(vec.items);
    return 1;
}

/* ---------------------------------------------------------------- face --- */

static void qw_pdf_fs_face_zero(QwPdfFontParsedFace *face)
{
    memset(face, 0, sizeof(*face));
    face->weight = 400u;
    face->outline = QW_PDF_FONT_OUTLINE_UNKNOWN;
}

static int qw_pdf_fs_parse_face(const QwPdfFontReader *reader,
                                uint64_t face_offset, unsigned face_index,
                                int require_name,
                                QwPdfFontParsedFace *out,
                                const char **out_code,
                                const char **out_message)
{
    uint8_t header[12];
    QwPdfFontTable tables[QW_PDF_FS_MAX_TABLES];
    unsigned table_count;
    unsigned i;
    uint32_t sfnt_version;
    const QwPdfFontTable *table;
    uint8_t *head = NULL;
    uint8_t *maxp = NULL;
    uint8_t *os2 = NULL;
    uint8_t *post = NULL;
    uint8_t *name = NULL;
    uint8_t *cmap_data = NULL;
    uint32_t head_len = 0u;
    uint32_t maxp_len = 0u;
    uint32_t os2_len = 0u;
    uint32_t post_len = 0u;
    uint32_t name_len = 0u;
    uint32_t cmap_len = 0u;
    uint8_t *hhea = NULL;
    uint32_t hhea_len = 0u;
    unsigned mac_style = 0u;
    int italic_angle_nonzero = 0;
    int bold = 0;
    int italic = 0;
    int has_fs_selection = 0;
    unsigned fs_selection = 0u;
    int ok = 0;

    qw_pdf_fs_face_zero(out);
    if (!qw_pdf_fs_reader_read(reader, face_offset, header, 12u)) {
        *out_code = "pdf/font/truncated";
        *out_message = "sfnt header is truncated";
        return 0;
    }
    sfnt_version = qw_pdf_fs_u32(header, 0u);
    if (sfnt_version != 0x00010000u && sfnt_version != 0x4F54544Fu &&
        sfnt_version != 0x74727565u) {
        *out_code = "pdf/font/not_font";
        *out_message = "unsupported sfnt version";
        return 0;
    }
    table_count = qw_pdf_fs_u16(header, 4u);
    if (table_count == 0u || table_count > QW_PDF_FS_MAX_TABLES ||
        (uint64_t)face_offset + 12u + (uint64_t)table_count * 16u >
            reader->size) {
        *out_code = "pdf/font/truncated";
        *out_message = "sfnt table directory is truncated";
        return 0;
    }
    {
        uint8_t *dir = (uint8_t *)malloc((size_t)table_count * 16u);
        if (dir == NULL) {
            *out_code = "pdf/font/out_of_memory";
            *out_message = "out of memory while reading the table directory";
            return 0;
        }
        if (!qw_pdf_fs_reader_read(reader, face_offset + 12u, dir,
                                   (size_t)table_count * 16u)) {
            free(dir);
            *out_code = "pdf/font/truncated";
            *out_message = "sfnt table directory is truncated";
            return 0;
        }
        for (i = 0u; i < table_count; i++) {
            size_t record = (size_t)i * 16u;
            memcpy(tables[i].tag, dir + record, 4u);
            tables[i].offset = qw_pdf_fs_u32(dir, record + 8u);
            tables[i].length = qw_pdf_fs_u32(dir, record + 12u);
            if ((uint64_t)tables[i].offset + tables[i].length > reader->size) {
                free(dir);
                *out_code = "pdf/font/truncated";
                *out_message = "sfnt table range points outside the file";
                return 0;
            }
        }
        free(dir);
    }
    table = qw_pdf_fs_find(tables, table_count, "head");
    if (table == NULL || table->length < 54u) {
        *out_code = "pdf/font/corrupt_metrics";
        *out_message = "head table is missing or too short";
        return 0;
    }
    head_len = table->length;
    head = qw_pdf_fs_reader_alloc(reader, table->offset, head_len);
    if (head == NULL) {
        *out_code = "pdf/font/truncated";
        *out_message = "head table cannot be read";
        goto cleanup;
    }
    if (qw_pdf_fs_u32(head, 12u) != 0x5F0F3CF5u) {
        *out_code = "pdf/font/corrupt_metrics";
        *out_message = "head table magic is invalid";
        goto cleanup;
    }
    {
        unsigned upem = qw_pdf_fs_u16(head, 18u);
        if (upem < 16u || upem > 16384u) {
            *out_code = "pdf/font/corrupt_metrics";
            *out_message = "unitsPerEm is outside 16..16384";
            goto cleanup;
        }
        out->units_per_em = upem;
    }
    mac_style = qw_pdf_fs_u16(head, 44u);
    {
        int16_t index_to_loc = (int16_t)qw_pdf_fs_u16(head, 50u);
        if (index_to_loc != 0 && index_to_loc != 1) {
            *out_code = "pdf/font/corrupt_metrics";
            *out_message = "indexToLocFormat is invalid";
            goto cleanup;
        }
    }

    table = qw_pdf_fs_find(tables, table_count, "maxp");
    if (table == NULL || table->length < 6u) {
        *out_code = "pdf/font/corrupt_metrics";
        *out_message = "maxp table is missing or too short";
        goto cleanup;
    }
    maxp_len = table->length;
    maxp = qw_pdf_fs_reader_alloc(reader, table->offset, maxp_len);
    if (maxp == NULL) {
        *out_code = "pdf/font/truncated";
        *out_message = "maxp table cannot be read";
        goto cleanup;
    }
    {
        uint32_t version = qw_pdf_fs_u32(maxp, 0u);
        unsigned glyphs = qw_pdf_fs_u16(maxp, 4u);
        if ((version != 0x00005000u && version != 0x00010000u) ||
            glyphs == 0u) {
            *out_code = "pdf/font/corrupt_metrics";
            *out_message = "maxp version or glyph count is invalid";
            goto cleanup;
        }
        out->glyph_count = glyphs;
    }

    table = qw_pdf_fs_find(tables, table_count, "hhea");
    if (table == NULL || table->length < 36u) {
        *out_code = "pdf/font/corrupt_metrics";
        *out_message = "hhea table is missing or too short";
        goto cleanup;
    }
    hhea_len = table->length;
    hhea = qw_pdf_fs_reader_alloc(reader, table->offset, hhea_len);
    if (hhea == NULL) {
        *out_code = "pdf/font/truncated";
        *out_message = "hhea table cannot be read";
        goto cleanup;
    }
    if (qw_pdf_fs_u16(hhea, 34u) == 0u) {
        *out_code = "pdf/font/corrupt_metrics";
        *out_message = "hhea numberOfHMetrics is zero";
        goto cleanup;
    }

    if (qw_pdf_fs_find(tables, table_count, "hmtx") == NULL) {
        *out_code = "pdf/font/corrupt_metrics";
        *out_message = "hmtx table is missing";
        goto cleanup;
    }

    table = qw_pdf_fs_find(tables, table_count, "OS/2");
    if (table != NULL && table->length >= 64u) {
        os2_len = table->length;
        os2 = qw_pdf_fs_reader_alloc(reader, table->offset, os2_len);
        if (os2 != NULL) {
            unsigned weight = qw_pdf_fs_u16(os2, 4u);
            out->fs_type = qw_pdf_fs_u16(os2, 8u);
            if (weight >= 1u && weight <= 1000u) {
                out->weight = weight;
            }
            fs_selection = qw_pdf_fs_u16(os2, 62u);
            has_fs_selection = 1;
        }
    }

    table = qw_pdf_fs_find(tables, table_count, "post");
    if (table != NULL && table->length >= 32u) {
        post_len = table->length;
        post = qw_pdf_fs_reader_alloc(reader, table->offset, post_len);
        if (post != NULL) {
            int32_t angle = qw_pdf_fs_s32(post, 4u);
            italic_angle_nonzero = angle != 0;
            out->monospace = qw_pdf_fs_u32(post, 12u) != 0u;
        }
    }

    table = qw_pdf_fs_find(tables, table_count, "name");
    if (table != NULL && table->length > 0u) {
        name_len = table->length;
        name = qw_pdf_fs_reader_alloc(reader, table->offset, name_len);
    }
    if (table == NULL || name == NULL) {
        if (require_name) {
            *out_code = "pdf/font/corrupt_name";
            *out_message = "name table is missing or unreadable";
            goto cleanup;
        }
    } else {
        const char *name_code = NULL;
        const char *name_message = NULL;
        if (!qw_pdf_fs_parse_name(name, name_len, &out->family,
                                  &out->family_legacy, &out->subfamily,
                                  &out->subfamily_legacy, &out->full_name,
                                  &out->postscript_name, &out->copyright,
                                  &out->license, &name_code, &name_message)) {
            if (require_name) {
                *out_code = name_code;
                *out_message = name_message;
                goto cleanup;
            }
            out->family = NULL;
            out->family_legacy = NULL;
            out->subfamily = NULL;
            out->subfamily_legacy = NULL;
            out->full_name = NULL;
            out->postscript_name = NULL;
            out->copyright = NULL;
            out->license = NULL;
        }
    }

    table = qw_pdf_fs_find(tables, table_count, "cmap");
    if (table == NULL || table->length < 4u) {
        *out_code = "pdf/font/corrupt_cmap";
        *out_message = "cmap table is missing or too short";
        goto cleanup;
    }
    cmap_len = table->length;
    cmap_data = qw_pdf_fs_reader_alloc(reader, table->offset, cmap_len);
    if (cmap_data == NULL) {
        *out_code = "pdf/font/truncated";
        *out_message = "cmap table cannot be read";
        goto cleanup;
    }
    if (!qw_pdf_fs_parse_cmap(cmap_data, cmap_len, &out->range_first,
                              &out->range_last, &out->range_count,
                              &out->mapped_count, &out->symbolic, out_code,
                              out_message)) {
        goto cleanup;
    }
    out->coverage_known = 1;

    if (qw_pdf_fs_find(tables, table_count, "CFF2") != NULL) {
        out->outline = QW_PDF_FONT_OUTLINE_CFF2;
    } else if (qw_pdf_fs_find(tables, table_count, "CFF ") != NULL) {
        out->outline = QW_PDF_FONT_OUTLINE_CFF;
    } else if (qw_pdf_fs_find(tables, table_count, "glyf") != NULL &&
               qw_pdf_fs_find(tables, table_count, "loca") != NULL) {
        out->outline = QW_PDF_FONT_OUTLINE_TRUETYPE;
    } else {
        *out_code = "pdf/font/corrupt_outline";
        *out_message = "font has neither glyf/loca nor CFF/CFF2 outlines";
        goto cleanup;
    }
    out->variable = qw_pdf_fs_find(tables, table_count, "fvar") != NULL;
    italic = (mac_style & 2u) != 0u || italic_angle_nonzero;
    bold = (mac_style & 1u) != 0u;
    if (has_fs_selection) {
        if ((fs_selection & 1u) != 0u) {
            italic = 1;
        }
        if ((fs_selection & 32u) != 0u) {
            bold = 1;
        }
    }
    out->italic = italic;
    out->bold = bold;
    out->face_index = face_index;
    out->source_size = reader->size;
    ok = 1;

cleanup:
    free(head);
    free(maxp);
    free(hhea);
    free(os2);
    free(post);
    free(name);
    free(cmap_data);
    if (!ok) {
        qw_pdf_font_parsed_face_free(out);
    }
    return ok;
}

void qw_pdf_font_parsed_face_free(QwPdfFontParsedFace *face)
{
    if (face == NULL) {
        return;
    }
    free(face->family);
    free(face->family_legacy);
    free(face->subfamily);
    free(face->subfamily_legacy);
    free(face->full_name);
    free(face->postscript_name);
    free(face->copyright);
    free(face->license);
    free(face->range_first);
    free(face->range_last);
    memset(face, 0, sizeof(*face));
}

void qw_pdf_font_parsed_faces_free(QwPdfFontParsedFace *faces, size_t count)
{
    size_t i;
    if (faces == NULL) {
        return;
    }
    for (i = 0u; i < count; i++) {
        qw_pdf_font_parsed_face_free(&faces[i]);
    }
    free(faces);
}

/* ----------------------------------------------------------- entry points --- */

static QwStatus qw_pdf_fs_parse_sfnt(const QwPdfFontReader *reader,
                                     unsigned max_faces, int require_name,
                                     QwPdfFontParsedFace **out_faces,
                                     size_t *out_count, const char **out_code,
                                     const char **out_message)
{
    uint8_t header[12];
    uint32_t version;
    unsigned face_count = 1u;
    uint32_t face_offsets[QW_PDF_FS_MAX_FACES];
    QwPdfFontParsedFace *faces;
    size_t parsed = 0u;
    unsigned i;
    const char *last_code = "pdf/font/not_font";
    const char *last_message = "not a font program";
    *out_faces = NULL;
    *out_count = 0u;
    if (!qw_pdf_fs_reader_read(reader, 0u, header, 12u)) {
        *out_code = "pdf/font/truncated";
        *out_message = "sfnt header is truncated";
        return QW_STATUS_ERR_FORMAT;
    }
    version = qw_pdf_fs_u32(header, 0u);
    if (version == 0x74746366u) { /* 'ttcf' */
        uint32_t count = qw_pdf_fs_u32(header, 8u);
        if (count == 0u || (uint64_t)12u + (uint64_t)count * 4u > reader->size) {
            *out_code = "pdf/font/truncated";
            *out_message = "TTC header is truncated";
            return QW_STATUS_ERR_FORMAT;
        }
        if (count > max_faces) {
            count = max_faces;
        }
        if (count > QW_PDF_FS_MAX_FACES) {
            count = QW_PDF_FS_MAX_FACES;
        }
        {
            uint8_t offset_bytes[QW_PDF_FS_MAX_FACES * 4u];
            if (!qw_pdf_fs_reader_read(reader, 12u, offset_bytes,
                                       (size_t)count * 4u)) {
                *out_code = "pdf/font/truncated";
                *out_message = "TTC face offsets are truncated";
                return QW_STATUS_ERR_FORMAT;
            }
            for (i = 0u; i < count; i++) {
                face_offsets[i] = qw_pdf_fs_u32(offset_bytes, (size_t)i * 4u);
                if ((uint64_t)face_offsets[i] + 12u > reader->size) {
                    *out_code = "pdf/font/truncated";
                    *out_message = "TTC face offset points outside the file";
                    return QW_STATUS_ERR_FORMAT;
                }
            }
        }
        face_count = (unsigned)count;
    } else if (version == 0x00010000u || version == 0x4F54544Fu ||
               version == 0x74727565u) {
        face_offsets[0] = 0u;
    } else {
        *out_code = "pdf/font/not_font";
        *out_message = "file does not start with a TrueType/OpenType/TTC signature";
        return QW_STATUS_ERR_FORMAT;
    }
    faces = (QwPdfFontParsedFace *)calloc(face_count, sizeof(*faces));
    if (faces == NULL) {
        *out_code = "pdf/font/out_of_memory";
        *out_message = "out of memory while parsing font faces";
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    for (i = 0u; i < face_count; i++) {
        const char *code = NULL;
        const char *message = NULL;
        if (qw_pdf_fs_parse_face(reader, face_offsets[i], i, require_name,
                                 &faces[parsed], &code, &message)) {
            parsed++;
        } else {
            last_code = code != NULL ? code : "pdf/font/not_font";
            last_message = message != NULL ? message : "font face is invalid";
        }
    }
    if (parsed == 0u) {
        free(faces);
        *out_code = last_code;
        *out_message = last_message;
        return QW_STATUS_ERR_FORMAT;
    }
    *out_faces = faces;
    *out_count = parsed;
    *out_code = NULL;
    *out_message = NULL;
    return QW_STATUS_OK;
}

/* Bare CFF (Type1C) header or Type1/PFB program: valid program bytes for the
 * existing outline readers, but not an sfnt with a cmap. */
static int qw_pdf_fs_is_opaque_program(const uint8_t *data, size_t size)
{
    if (size >= 4u && data[0] == 1u && data[1] == 0u &&
        data[2] >= 4u && data[2] <= (uint8_t)size && data[3] >= 1u &&
        data[3] <= 4u) {
        return 1; /* CFF header: major=1 minor=0 hdrSize offSize */
    }
    if (size >= 2u && data[0] == 0x80u && data[1] == 0x01u) {
        return 1; /* PFB: ASCII segment tag then Type1 */
    }
    if (size >= 11u && memcmp(data, "%!PS-Adobe", 10u) == 0) {
        return 1; /* PFA Type1 header */
    }
    if (size >= 10u && memcmp(data, "%!FontType", 10u) == 0) {
        return 1;
    }
    return 0;
}

QwStatus qw_pdf_font_parse_program(const uint8_t *data, size_t size,
                                   unsigned max_faces,
                                   QwPdfFontParsedFace **out_faces,
                                   size_t *out_count, const char **out_code,
                                   const char **out_message)
{
    QwPdfFontReader reader;
    uint32_t version;
    if (out_faces != NULL) {
        *out_faces = NULL;
    }
    if (out_count != NULL) {
        *out_count = 0u;
    }
    if (out_code != NULL) {
        *out_code = "pdf/font/not_font";
    }
    if (out_message != NULL) {
        *out_message = "font program is empty or unreadable";
    }
    if (data == NULL || size == 0u || out_faces == NULL || out_count == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (max_faces == 0u) {
        max_faces = 1u;
    }
    if (size < 4u) {
        if (out_code != NULL) {
            *out_code = "pdf/font/not_font";
        }
        if (out_message != NULL) {
            *out_message = "font program is too short";
        }
        return QW_STATUS_ERR_FORMAT;
    }
    reader.file = NULL;
    reader.mem = data;
    reader.size = size;
    version = qw_pdf_fs_u32(data, 0u);
    if (version == 0x00010000u || version == 0x4F54544Fu ||
        version == 0x74727565u || version == 0x74746366u) {
        QwStatus status = qw_pdf_fs_parse_sfnt(&reader, max_faces, 0,
                                               out_faces, out_count, out_code,
                                               out_message);
        if (status == QW_STATUS_OK) {
            return status;
        }
        if (*out_code != NULL && strcmp(*out_code, "pdf/font/not_font") != 0) {
            return status;
        }
    }
    if (qw_pdf_fs_is_opaque_program(data, size)) {
        QwPdfFontParsedFace *face =
            (QwPdfFontParsedFace *)calloc(1u, sizeof(*face));
        if (face == NULL) {
            if (out_code != NULL) {
                *out_code = "pdf/font/out_of_memory";
            }
            if (out_message != NULL) {
                *out_message = "out of memory while creating an opaque face";
            }
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        qw_pdf_fs_face_zero(face);
        face->outline = QW_PDF_FONT_OUTLINE_OPAQUE_EMBEDDED;
        face->coverage_known = 0;
        face->weight = 400u;
        face->source_size = size;
        *out_faces = face;
        *out_count = 1u;
        if (out_code != NULL) {
            *out_code = NULL;
        }
        if (out_message != NULL) {
            *out_message = NULL;
        }
        return QW_STATUS_OK;
    }
    if (out_code != NULL) {
        *out_code = "pdf/font/not_font";
    }
    if (out_message != NULL) {
        *out_message = "font program is not TrueType/OpenType/TTC, CFF or Type1";
    }
    return QW_STATUS_ERR_FORMAT;
}

QwStatus qw_pdf_font_probe_file(const char *utf8_path, size_t max_bytes,
                                unsigned max_faces,
                                QwPdfFontParsedFace **out_faces,
                                size_t *out_count, const char **out_code,
                                const char **out_message)
{
    FILE *file;
    long length;
    QwPdfFontReader reader;
    uint8_t header[12];
    QwStatus status;
    size_t limit = max_bytes != 0u ? max_bytes : (size_t)64u * 1024u * 1024u;
    if (out_faces != NULL) {
        *out_faces = NULL;
    }
    if (out_count != NULL) {
        *out_count = 0u;
    }
    if (out_code != NULL) {
        *out_code = "pdf/font/unreadable";
    }
    if (out_message != NULL) {
        *out_message = "font file cannot be read";
    }
    if (utf8_path == NULL || out_faces == NULL || out_count == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (max_faces == 0u) {
        max_faces = 1u;
    }
    file = qw_pdf_font_source_open(utf8_path);
    if (file == NULL) {
        return QW_STATUS_ERR_IO;
    }
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return QW_STATUS_ERR_IO;
    }
    length = ftell(file);
    if (length < 0) {
        fclose(file);
        return QW_STATUS_ERR_IO;
    }
    if (length == 0) {
        fclose(file);
        if (out_code != NULL) {
            *out_code = "pdf/font/empty";
        }
        if (out_message != NULL) {
            *out_message = "font file is empty";
        }
        return QW_STATUS_ERR_EMPTY;
    }
    if ((unsigned long)length > (unsigned long)limit) {
        fclose(file);
        if (out_code != NULL) {
            *out_code = "pdf/font/too_large";
        }
        if (out_message != NULL) {
            *out_message = "font file is larger than the configured limit";
        }
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    if (fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return QW_STATUS_ERR_IO;
    }
    reader.file = file;
    reader.mem = NULL;
    reader.size = (uint64_t)length;
    if (!qw_pdf_fs_reader_read(&reader, 0u, header, 4u)) {
        fclose(file);
        *out_code = "pdf/font/truncated";
        *out_message = "font file is shorter than 4 bytes";
        return QW_STATUS_ERR_FORMAT;
    }
    {
        uint32_t magic = qw_pdf_fs_u32(header, 0u);
        if (magic != 0x00010000u && magic != 0x4F54544Fu &&
            magic != 0x74727565u && magic != 0x74746366u) {
            fclose(file);
            if (out_code != NULL) {
                *out_code = "pdf/font/not_font";
            }
            if (out_message != NULL) {
                *out_message = "file does not start with a TrueType/OpenType/TTC signature";
            }
            return QW_STATUS_ERR_FORMAT;
        }
    }
    if (length < 12) {
        fclose(file);
        if (out_code != NULL) {
            *out_code = "pdf/font/truncated";
        }
        if (out_message != NULL) {
            *out_message = "sfnt header is truncated";
        }
        return QW_STATUS_ERR_FORMAT;
    }
    status = qw_pdf_fs_parse_sfnt(&reader, max_faces, 1, out_faces, out_count,
                                  out_code, out_message);
    fclose(file);
    return status;
}
