/* CFF2 -> CFF 1 conversion for static instances. */

#include <stdlib.h>
#include <string.h>

#include "pdf_cff.h"
#include "pdf_cff_private.h"

/* ---------------------------------------------------------------------------
 * CFF2 -> CFF 1 conversion (static instances only)
 * ------------------------------------------------------------------------- */

typedef struct Cff2Index {
    size_t count;
    unsigned off_size;
    size_t offsets;
    size_t data;
    size_t end;
} Cff2Index;

/* CFF2 stores the INDEX count as a 32-bit value. */
static int cff2_index(const uint8_t *cff, size_t size, size_t pos,
                      Cff2Index *index)
{
    uint32_t last;
    if (pos + 5u > size) return 0;
    index->count = cff_u32(cff + pos);
    if (index->count == 0u) {
        index->off_size = 1u;
        index->offsets = pos + 5u;
        index->data = pos + 5u;
        index->end = pos + 5u;
        return 1;
    }
    index->off_size = cff[pos + 4u];
    if (index->off_size < 1u || index->off_size > 4u) return 0;
    index->offsets = pos + 5u;
    if (index->offsets + (index->count + 1u) * index->off_size > size)
        return 0;
    index->data = index->offsets + (index->count + 1u) * index->off_size;
    last = cff_read_offset(cff + index->offsets +
                               index->count * index->off_size,
                           index->off_size);
    if (last == 0u || index->data + last - 1u > size) return 0;
    index->end = index->data + last - 1u;
    return 1;
}

static const uint8_t *cff2_object(const uint8_t *cff, const Cff2Index *index,
                                  size_t object, size_t *length)
{
    uint32_t start;
    uint32_t stop;
    if (object >= index->count) return NULL;
    start = cff_read_offset(cff + index->offsets + object * index->off_size,
                            index->off_size);
    stop = cff_read_offset(cff + index->offsets +
                               (object + 1u) * index->off_size,
                           index->off_size);
    if (stop < start) return NULL;
    *length = stop - start;
    return cff + index->data + start - 1u;
}

static int cff2_find_table(const uint8_t *font, size_t size, const char *tag,
                           size_t *offset, size_t *length)
{
    size_t count;
    size_t index;
    if (size < 12u) return 0;
    count = cff_u16(font + 4u);
    for (index = 0u; index < count; ++index) {
        const uint8_t *record = font + 12u + index * 16u;
        if (memcmp(record, tag, 4u) == 0) {
            uint32_t table_offset = cff_u32(record + 8u);
            uint32_t table_length = cff_u32(record + 12u);
            if ((size_t)table_offset + table_length > size) return 0;
            *offset = table_offset;
            *length = table_length;
            return 1;
        }
    }
    return 0;
}

static void cff2_put_fixed(uint8_t *p, uint32_t value)
{
    p[0] = 29u;
    cff_put_u32(p + 1u, value);
}

/* CFF2's vstore operator is 24, above the CFF 1 operator range, so the
   generic operand scanner stops on it. Walk the DICT with the CFF2 rules. */
static int cff2_has_vstore(const uint8_t *dict, size_t size)
{
    size_t pos = 0u;
    while (pos < size) {
        uint8_t b = dict[pos];
        if (b == 24u) return 1;
        if (b == 12u) {
            if (pos + 1u >= size) return 0;
            pos += 2u;
            continue;
        }
        if (b <= 21u) {
            pos += 1u;
            continue;
        }
        if (b == 28u) {
            pos += 3u;
            continue;
        }
        if (b == 29u) {
            pos += 5u;
            continue;
        }
        if (b == 30u) {
            pos += 1u;
            while (pos < size) {
                uint8_t value = dict[pos++];
                if ((value & 0x0fu) == 0x0fu || (value >> 4) == 0x0fu) break;
            }
            continue;
        }
        if (b >= 32u && b <= 246u) {
            pos += 1u;
            continue;
        }
        if (b >= 247u && b <= 254u) {
            pos += 2u;
            continue;
        }
        if (b == 255u) {
            pos += 5u;
            continue;
        }
        return 0;
    }
    return 0;
}
/* The Type2 width operand is only recognised in front of a stem, mask, moveto
   or endchar, so a program that starts with a drawing operator needs an empty
   rmoveto first. */
static unsigned cff2_first_operator(const uint8_t *program, size_t size)
{
    size_t pos = 0u;
    while (pos < size) {
        uint8_t b = program[pos];
        if (b == 12u) return pos + 1u < size ? 1200u + program[pos + 1u] : 0u;
        if (b <= 21u) return b;
        if (b == 28u) pos += 3u;
        else if (b == 29u) pos += 5u;
        else if (b == 30u) {
            pos += 1u;
            while (pos < size) {
                uint8_t value = program[pos++];
                if ((value & 0x0fu) == 0x0fu || (value >> 4) == 0x0fu) break;
            }
        } else if (b == 255u) pos += 5u;
        else if (b >= 32u && b <= 246u) pos += 1u;
        else if (b >= 247u && b <= 254u) pos += 2u;
        else return 0u;
    }
    return 0u;
}

static int cff2_width_allowed(unsigned op)
{
    return op == 1u || op == 3u || op == 18u || op == 19u || op == 20u ||
           op == 23u || op == 21u || op == 22u || op == 4u || op == 14u ||
           op == 0u;
}
static int cff2_flatten_program(const uint8_t *in, size_t in_size,
                                uint8_t **out, size_t *out_size);

static int cff2_advance(const uint8_t *font, size_t font_size, size_t gid)
{
    size_t hhea_offset = 0u;
    size_t hhea_size = 0u;
    size_t hmtx_offset = 0u;
    size_t hmtx_size = 0u;
    unsigned metrics;
    size_t entry;
    if (!cff2_find_table(font, font_size, "hhea", &hhea_offset, &hhea_size) ||
        hhea_size < 36u ||
        !cff2_find_table(font, font_size, "hmtx", &hmtx_offset, &hmtx_size))
        return 0;
    metrics = cff_u16(font + hhea_offset + 34u);
    if (!metrics || hmtx_size < 2u) return 0;
    entry = gid < metrics ? gid : (size_t)(metrics - 1u);
    if (entry * 4u + 2u > hmtx_size) return 0;
    return (int)cff_u16(font + hmtx_offset + entry * 4u);
}

static size_t cff2_width_length(int advance)
{
    if (advance >= -107 && advance <= 107) return 1u;
    if (advance >= -32768 && advance <= 32767) return 3u;
    return 5u;
}

static size_t cff2_width_write(uint8_t *out, int advance)
{
    size_t length = cff2_width_length(advance);
    if (length == 1u) {
        out[0] = (uint8_t)(advance + 139);
    } else if (length == 3u) {
        out[0] = 28u;
        out[1] = (uint8_t)((advance >> 8) & 0xFF);
        out[2] = (uint8_t)(advance & 0xFF);
    } else {
        int32_t fixed_value = (int32_t)((double)advance * 65536.0);
        out[0] = 255u;
        cff_put_u32(out + 1u, (uint32_t)fixed_value);
    }
    return length;
}

int qw_pdf_cff2_to_cff(const uint8_t *font, size_t font_size,
                       uint8_t **out_font, size_t *out_size)
{
    static const char name[] = "QwCFF2";
    static const char registry_text[] = "Adobe";
    static const char ordering_text[] = "Identity";
    size_t cff2_offset = 0u;
    size_t cff2_size = 0u;
    size_t header_size;
    size_t top_dict_size;
    size_t top_dict_offset;
    const uint8_t *top_dict;
    uint32_t values[8];
    size_t value_count;
    size_t charstrings_offset;
    size_t private_offset = 0u;
    size_t private_size = 0u;
    Cff2Index charstrings_index;
    Cff2Index subrs_index;
    size_t glyph_count;
    size_t glyph;
    size_t charstrings_total = 0u;
    size_t charstrings_off_size = 1u;
    size_t name_len;
    size_t string_len;
    size_t top_index_len;
    size_t charstrings_len;
    size_t charset_len;
    size_t fdselect_len;
    size_t fdarray_len;
    size_t cff_size = 0u;
    size_t offset;
    int variable = 0;
    uint8_t *cff = NULL;
    /* Top DICT: ROS (2-byte op) 5+5+5+2, charset 5+1, CharStrings 5+1,
       FDArray 5+2, FDSelect 5+2. Every number is the fixed 5-byte form, so the
       length does not depend on the offsets it will hold. */
    const size_t top_dict_len = 17u + 6u + 6u + 7u + 7u;
    const size_t font_dict_len = 11u;

    if (!out_font || !out_size) return 0;
    *out_font = NULL;
    *out_size = 0u;
    if (!font || font_size < 12u) return 0;
    if (!cff2_find_table(font, font_size, "CFF2", &cff2_offset, &cff2_size))
        return 0;
    if (cff2_offset + cff2_size > font_size || cff2_size < 5u) return 0;
    {
        const uint8_t *cff2 = font + cff2_offset;
        header_size = cff2[2];
        top_dict_size = cff_u16(cff2 + 3u);
        if (header_size < 5u || header_size + top_dict_size > cff2_size)
            return 0;
        top_dict_offset = header_size;
        top_dict = cff2 + top_dict_offset;
        if (cff2_has_vstore(top_dict, top_dict_size)) variable = 1;
        value_count = 8u;
        if (!cff_dict_operands(top_dict, top_dict_size, 17u, values,
                               &value_count) ||
            value_count != 1u)
            return 0;
        charstrings_offset = values[0];
        value_count = 8u;
        if (cff_dict_operands(top_dict, top_dict_size, 18u, values,
                              &value_count) &&
            value_count == 2u) {
            private_size = values[0];
            private_offset = values[1];
        }
        value_count = 8u;
        if (cff_dict_operands(top_dict, top_dict_size, 1236u, values,
                              &value_count) ||
            cff_dict_operands(top_dict, top_dict_size, 1237u, values,
                              &value_count))
            return 0; /* fonts with their own FDArray need a real instancer */
        if (charstrings_offset >= cff2_size ||
            !cff2_index(cff2, cff2_size, charstrings_offset,
                        &charstrings_index) ||
            !charstrings_index.count)
            return 0;
        if (private_size &&
            (private_offset >= cff2_size ||
             private_offset + private_size > cff2_size))
            return 0;
        if (header_size + top_dict_size < cff2_size) {
            if (!cff2_index(cff2, cff2_size, header_size + top_dict_size,
                            &subrs_index))
                return 0;
            if (subrs_index.count) return 0; /* global subrs need flattening */
        }
        glyph_count = charstrings_index.count;
        for (glyph = 0u; glyph < glyph_count; ++glyph) {
            size_t length = 0u;
            const uint8_t *program =
                cff2_object(cff2, &charstrings_index, glyph, &length);
            if (!program) return 0;
            if (variable) {
                uint8_t *flat = NULL;
                size_t flat_size = 0u;
                unsigned op;
                if (!cff2_flatten_program(program, length, &flat, &flat_size))
                    return 0;
                op = cff2_first_operator(flat, flat_size);
                free(flat);
                length = flat_size;
                if (!cff2_width_allowed(op)) length += 3u; /* 0 0 rmoveto */
            }
            charstrings_total +=
                cff2_width_length(cff2_advance(font, font_size, glyph)) +
                length + 1u; /* width operand + endchar */
        }
        while (charstrings_total + 1u > ((uint32_t)1u << (8u *
                                                           charstrings_off_size)))
            ++charstrings_off_size;
    }

    name_len = 2u + 1u + 2u * 1u + (sizeof(name) - 1u);
    string_len = 2u + 1u + 3u * 1u + (sizeof(registry_text) - 1u) +
                 (sizeof(ordering_text) - 1u);
    top_index_len = 2u + 1u + 2u * 1u + top_dict_len;
    charstrings_len = 2u + 1u + (glyph_count + 1u) * charstrings_off_size +
                      charstrings_total;
    charset_len = 1u + (glyph_count - 1u) * 2u;
    fdselect_len = 1u + glyph_count;
    fdarray_len = 2u + 1u + 2u * 1u + font_dict_len;

    offset = 4u;                 /* header */
    offset += name_len;
    {
        size_t top_index_start = offset;
        size_t strings_start = top_index_start + top_index_len;
        size_t subrs_start = strings_start + string_len;
        size_t charstrings_start = subrs_start + 2u;
        size_t charset_start = charstrings_start + charstrings_len;
        size_t fdselect_start = charset_start + charset_len;
        size_t fdarray_start = fdselect_start + fdselect_len;
        size_t private_start = fdarray_start + fdarray_len;
        cff_size = private_start + private_size;
        size_t pos;
        uint8_t *dict;

        cff = (uint8_t *)calloc(cff_size, 1u);
        if (!cff) return 0;
        /* header */
        cff[0] = 1u;
        cff[1] = 0u;
        cff[2] = 4u;
        cff[3] = 1u;
        /* Name INDEX */
        pos = 4u;
        cff[pos++] = 0u;
        cff[pos++] = 1u;
        cff[pos++] = 1u;
        cff[pos++] = 1u;
        cff[pos++] = (uint8_t)(1u + sizeof(name) - 1u);
        memcpy(cff + pos, name, sizeof(name) - 1u);
        pos += sizeof(name) - 1u;
        /* Top DICT INDEX */
        cff[pos++] = 0u;
        cff[pos++] = 1u;
        cff[pos++] = 1u;
        cff[pos++] = 1u;
        cff[pos++] = (uint8_t)(1u + top_dict_len);
        dict = cff + pos;
        {
            size_t at = 0u;
            cff2_put_fixed(dict + at, 391u); at += 5u;   /* registry */
            cff2_put_fixed(dict + at, 392u); at += 5u;   /* ordering */
            cff2_put_fixed(dict + at, 0u);   at += 5u;   /* supplement */
            dict[at++] = 12u;
            dict[at++] = 30u;
            cff2_put_fixed(dict + at, (uint32_t)charset_start); at += 5u;
            dict[at++] = 15u;
            cff2_put_fixed(dict + at, (uint32_t)charstrings_start); at += 5u;
            dict[at++] = 17u;
            cff2_put_fixed(dict + at, (uint32_t)fdarray_start); at += 5u;
            dict[at++] = 12u;
            dict[at++] = 36u;
            cff2_put_fixed(dict + at, (uint32_t)fdselect_start); at += 5u;
            dict[at++] = 12u;
            dict[at++] = 37u;
            if (at != top_dict_len) { free(cff); cff = NULL; return 0; }
        }
        pos += top_dict_len;
        /* String INDEX: registry + ordering */
        cff[pos++] = 0u;
        cff[pos++] = 2u;
        cff[pos++] = 1u;
        cff[pos++] = 1u;
        cff[pos++] = (uint8_t)(1u + sizeof(registry_text) - 1u);
        cff[pos++] = (uint8_t)(1u + (sizeof(registry_text) - 1u) +
                               (sizeof(ordering_text) - 1u));
        memcpy(cff + pos, registry_text, sizeof(registry_text) - 1u);
        pos += sizeof(registry_text) - 1u;
        memcpy(cff + pos, ordering_text, sizeof(ordering_text) - 1u);
        pos += sizeof(ordering_text) - 1u;
        /* Global Subr INDEX: empty */
        cff[pos++] = 0u;
        cff[pos++] = 0u;
        /* CharStrings INDEX, with endchar appended to each program */
        cff[pos++] = 0u;
        cff[pos++] = (uint8_t)glyph_count;
        cff[pos++] = (uint8_t)charstrings_off_size;
        {
            uint32_t running = 1u;
            size_t gid;
            size_t entry = 0u;
            for (gid = 0u; gid < glyph_count; ++gid) {
                size_t length = 0u;
                size_t width_bytes = 0u;
                cff2_object(font + cff2_offset, &charstrings_index, gid,
                            &length);
                cff_write_offset(cff + pos + entry * charstrings_off_size,
                                 running, (unsigned)charstrings_off_size);
                width_bytes =
                    cff2_width_length(cff2_advance(font, font_size, gid));
                running += (uint32_t)(width_bytes + length + 1u);
                ++entry;
            }
            cff_write_offset(cff + pos + entry * charstrings_off_size, running,
                             (unsigned)charstrings_off_size);
        }
        pos += (glyph_count + 1u) * charstrings_off_size;
        {
            size_t gid;
            for (gid = 0u; gid < glyph_count; ++gid) {
                size_t length = 0u;
                const uint8_t *program =
                    cff2_object(font + cff2_offset, &charstrings_index, gid,
                                &length);
                pos += cff2_width_write(cff + pos,
                                          cff2_advance(font, font_size, gid));
                {
                    const uint8_t *first = program;
                    size_t first_size = length;
                    unsigned op;
                    if (variable) {
                        uint8_t *probe = NULL;
                        size_t probe_size = 0u;
                        if (!cff2_flatten_program(program, length, &probe,
                                                  &probe_size)) {
                            free(cff);
                            cff = NULL;
                            return 0;
                        }
                        first = probe;
                        first_size = probe_size;
                        op = cff2_first_operator(probe, probe_size);
                        free(probe);
                    } else {
                        op = cff2_first_operator(program, length);
                    }
                    (void)first;
                    (void)first_size;
                    if (!cff2_width_allowed(op)) {
                        cff[pos++] = 139u; /* 0 */
                        cff[pos++] = 139u; /* 0 */
                        cff[pos++] = 21u;  /* rmoveto */
                    }
                }
                if (variable) {
                    uint8_t *flat = NULL;
                    size_t flat_size = 0u;
                    if (!cff2_flatten_program(program, length, &flat,
                                              &flat_size)) {
                        free(cff);
                        cff = NULL;
                        return 0;
                    }
                    memcpy(cff + pos, flat, flat_size);
                    pos += flat_size;
                    free(flat);
                } else {
                    memcpy(cff + pos, program, length);
                    pos += length;
                }
                cff[pos++] = 14u; /* endchar */
            }
        }
        /* charset: CID 0 for .notdef, then 1..n-1 */
        cff[pos++] = 0u;
        {
            size_t gid;
            for (gid = 1u; gid < glyph_count; ++gid) {
                cff[pos++] = (uint8_t)(gid >> 8);
                cff[pos++] = (uint8_t)gid;
            }
        }
        /* FDSelect: every glyph uses FD 0 */
        cff[pos++] = 0u;
        memset(cff + pos, 0, glyph_count);
        pos += glyph_count;
        /* FDArray: one Font DICT with the Private block */
        cff[pos++] = 0u;
        cff[pos++] = 1u;
        cff[pos++] = 1u;
        cff[pos++] = 1u;
        cff[pos++] = (uint8_t)(1u + font_dict_len);
        cff2_put_fixed(cff + pos, (uint32_t)private_size);
        pos += 5u;
        cff2_put_fixed(cff + pos, (uint32_t)private_start);
        pos += 5u;
        cff[pos++] = 18u;
        /* Private block */
        if (private_size) {
            memcpy(cff + pos, font + cff2_offset + private_offset,
                   private_size);
            pos += private_size;
        }
        if (pos != cff_size) { free(cff); cff = NULL; return 0; }
    }

    {
        /* Rebuild the sfnt with the converted table renamed to "CFF ". */
        size_t table_count;
        size_t table;
        size_t dir_size;
        size_t data_size = 0u;
        uint8_t *result;
        size_t result_offset;
        table_count = cff_u16(font + 4u);
        dir_size = 12u + table_count * 16u;
        for (table = 0u; table < table_count; ++table) {
            const uint8_t *record = font + 12u + table * 16u;
            uint32_t length = cff_u32(record + 12u);
            if (memcmp(record, "CFF2", 4u) == 0)
                data_size += align4(cff_size);
            else
                data_size += align4(length);
        }
        result = (uint8_t *)malloc(dir_size + data_size);
        if (!result) { free(cff); return 0; }
        memcpy(result, font, 12u);
        result_offset = dir_size;
        for (table = 0u; table < table_count; ++table) {
            const uint8_t *record = font + 12u + table * 16u;
            uint8_t *target = result + 12u + table * 16u;
            memcpy(target, record, 16u);
            if (memcmp(record, "CFF2", 4u) == 0) {
                memcpy(target, "CFF ", 4u);
                cff_put_u32(target + 8u, (uint32_t)result_offset);
                cff_put_u32(target + 12u, (uint32_t)cff_size);
                cff_put_u32(target + 4u, sfnt_checksum(cff, cff_size));
                memcpy(result + result_offset, cff, cff_size);
                result_offset += align4(cff_size);
            } else {
                uint32_t table_offset = cff_u32(record + 8u);
                uint32_t length = cff_u32(record + 12u);
                cff_put_u32(target + 8u, (uint32_t)result_offset);
                memcpy(result + result_offset, font + table_offset, length);
                result_offset += align4(length);
            }
        }
        free(cff);
        *out_font = result;
        *out_size = dir_size + data_size;
        return 1;
    }
}
/* --- Type2 charstring flattening for variable CFF2 -------------------------
 * A variable CFF2 charstring can contain `blend`; at the default instance the
 * deltas all evaluate to zero, so flattening means keeping the first
 * numBlends operands and dropping the operator. Operands are copied verbatim,
 * so only their spans (and integer values, for numBlends) are tracked. */

typedef struct Cff2Operand {
    size_t start;
    size_t length;
    int32_t value;
} Cff2Operand;

#define CFF2_STACK_LIMIT 96u

static int cff2_operand_at(const uint8_t *in, size_t in_size, size_t pos,
                           Cff2Operand *operand, size_t *next)
{
    uint8_t b = in[pos];
    if (b == 28u) {
        if (pos + 3u > in_size) return 0;
        operand->value = (int32_t)(int16_t)(((uint16_t)in[pos + 1u] << 8) |
                                            in[pos + 2u]);
        operand->start = pos;
        operand->length = 3u;
        *next = pos + 3u;
        return 1;
    }
    if (b == 29u) {
        if (pos + 5u > in_size) return 0;
        operand->value = (int32_t)(((uint32_t)in[pos + 1u] << 24) |
                                   ((uint32_t)in[pos + 2u] << 16) |
                                   ((uint32_t)in[pos + 3u] << 8) |
                                   in[pos + 4u]);
        operand->start = pos;
        operand->length = 5u;
        *next = pos + 5u;
        return 1;
    }
    if (b == 30u) {
        size_t at = pos + 1u;
        while (at < in_size) {
            uint8_t value = in[at++];
            if ((value & 0x0fu) == 0x0fu || (value >> 4) == 0x0fu) break;
        }
        operand->value = 0;
        operand->start = pos;
        operand->length = at - pos;
        *next = at;
        return 1;
    }
    if (b == 255u) {
        int32_t fixed;
        if (pos + 5u > in_size) return 0;
        fixed = (int32_t)(((uint32_t)in[pos + 1u] << 24) |
                          ((uint32_t)in[pos + 2u] << 16) |
                          ((uint32_t)in[pos + 3u] << 8) | in[pos + 4u]);
        operand->value = fixed / 65536;
        operand->start = pos;
        operand->length = 5u;
        *next = pos + 5u;
        return 1;
    }
    if (b >= 32u && b <= 246u) {
        operand->value = (int32_t)b - 139;
        operand->start = pos;
        operand->length = 1u;
        *next = pos + 1u;
        return 1;
    }
    if (b >= 247u && b <= 250u) {
        if (pos + 2u > in_size) return 0;
        operand->value = (int32_t)(b - 247u) * 256 + in[pos + 1u] + 108;
        operand->start = pos;
        operand->length = 2u;
        *next = pos + 2u;
        return 1;
    }
    if (b >= 251u && b <= 254u) {
        if (pos + 2u > in_size) return 0;
        operand->value = -((int32_t)(b - 251u) * 256) - in[pos + 1u] - 108;
        operand->start = pos;
        operand->length = 2u;
        *next = pos + 2u;
        return 1;
    }
    return 0;
}

static int cff2_flatten_program(const uint8_t *in, size_t in_size,
                                uint8_t **out, size_t *out_size)
{
    Cff2Operand stack[CFF2_STACK_LIMIT];
    size_t stack_count = 0u;
    size_t stems = 0u;
    size_t pos = 0u;
    size_t used = 0u;
    uint8_t *buffer = (uint8_t *)malloc(in_size + 1u);
    if (!buffer) return 0;
    while (pos < in_size) {
        uint8_t b = in[pos];
        if (b == 12u) {
            size_t index;
            if (pos + 1u >= in_size) goto fail;
            for (index = 0u; index < stack_count; ++index)
                memcpy(buffer + used, in + stack[index].start,
                       stack[index].length), used += stack[index].length;
            buffer[used++] = 12u;
            buffer[used++] = in[pos + 1u];
            stack_count = 0u;
            pos += 2u;
            continue;
        }
        if (b <= 21u) {
            switch (b) {
            case 16u: { /* blend: keep the default operands only */
                size_t index;
                int32_t count;
                size_t rest;
                if (stack_count == 0u) goto fail;
                count = stack[stack_count - 1u].value;
                if (count <= 0 || (size_t)count > stack_count - 1u) goto fail;
                rest = stack_count - 1u - (size_t)count;
                if (rest % (size_t)count != 0u) goto fail;
                for (index = 0u; index < (size_t)count; ++index) {
                    memcpy(buffer + used, in + stack[index].start,
                           stack[index].length);
                    used += stack[index].length;
                }
                stack_count = (size_t)count;
                pos += 1u;
                break;
            }
            case 19u:
            case 20u: { /* hintmask/cntrmask: operand stack holds vstems */
                size_t index;
                size_t mask_bytes;
                if (stack_count) stems += stack_count / 2u;
                for (index = 0u; index < stack_count; ++index) {
                    memcpy(buffer + used, in + stack[index].start,
                           stack[index].length);
                    used += stack[index].length;
                }
                buffer[used++] = b;
                mask_bytes = (stems + 7u) / 8u;
                if (pos + 1u + mask_bytes > in_size) goto fail;
                memcpy(buffer + used, in + pos + 1u, mask_bytes);
                used += mask_bytes;
                stack_count = 0u;
                pos += 1u + mask_bytes;
                break;
            }
            case 10u:
            case 29u: /* callsubr/callgsubr: subr programs are not flattened */
                goto fail;
            case 1u:
            case 3u:
            case 18u:
            case 23u: {
                size_t index;
                for (index = 0u; index < stack_count; ++index) {
                    memcpy(buffer + used, in + stack[index].start,
                           stack[index].length);
                    used += stack[index].length;
                }
                buffer[used++] = b;
                stems += stack_count / 2u;
                stack_count = 0u;
                pos += 1u;
                break;
            }
            default: {
                size_t index;
                for (index = 0u; index < stack_count; ++index) {
                    memcpy(buffer + used, in + stack[index].start,
                           stack[index].length);
                    used += stack[index].length;
                }
                buffer[used++] = b;
                stack_count = 0u;
                pos += 1u;
                break;
            }
            }
            continue;
        }
        if (cff2_operand_at(in, in_size, pos, &stack[stack_count], &pos)) {
            if (stack_count + 1u >= CFF2_STACK_LIMIT) goto fail;
            ++stack_count;
            continue;
        }
        goto fail;
    }
    if (stack_count) goto fail;
    *out = buffer;
    *out_size = used;
    return 1;
fail:
    free(buffer);
    return 0;
}
