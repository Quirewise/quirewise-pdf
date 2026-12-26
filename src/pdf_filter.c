/* PDF stream filter codecs, separated from the object model. */

#include <stdlib.h>
#include <string.h>

#include "pdf_filter.h"

/* ------------------------------------------------------------- filters -- */

QW_PDF_FILTER_LOCAL int qw_pdf_decode_asciihex(const uint8_t *data, size_t size,
                                  QwBuffer *out) {
    size_t i;
    int high = -1;
    for (i = 0; i < size; i++) {
        uint8_t c = data[i];
        int value;
        if (c == '>') {
            break;
        }
        if (qw_pdf_is_whitespace(c)) {
            continue;
        }
        value = qw_pdf_hex_value(c);
        if (value < 0) {
            return QW_STATUS_ERR_FORMAT;
        }
        if (high < 0) {
            high = value;
        } else {
            if (qw_buffer_append_byte(out, (uint8_t)((high << 4) | value)) !=
                QW_STATUS_OK) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            high = -1;
        }
    }
    if (high >= 0) {
        if (qw_buffer_append_byte(out, (uint8_t)(high << 4)) != QW_STATUS_OK) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
    }
    return QW_STATUS_OK;
}

QW_PDF_FILTER_LOCAL int qw_pdf_decode_ascii85(const uint8_t *data, size_t size,
                                 QwBuffer *out) {
    size_t i = 0;
    uint32_t tuple = 0;
    int count = 0;
    if (size >= 2 && data[0] == '<' && data[1] == '~') {
        i = 2;
    }
    for (; i < size; i++) {
        uint8_t c = data[i];
        if (qw_pdf_is_whitespace(c)) {
            continue;
        }
        if (c == '~') {
            break;
        }
        if (c == 'z' && count == 0) {
            uint8_t zeros[4] = {0, 0, 0, 0};
            if (qw_buffer_append(out, zeros, 4) != QW_STATUS_OK) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            continue;
        }
        if (c < '!' || c > 'u') {
            return QW_STATUS_ERR_FORMAT;
        }
        /* Reject a 5-character group whose base-85 value does not fit in
         * 32 bits (for example "uuuuu" is 85^5-1 > UINT32_MAX) instead of
         * letting the uint32_t multiply wrap and emitting wrong bytes. */
        if (tuple > (0xFFFFFFFFu - (uint32_t)(c - '!')) / 85u) {
            return QW_STATUS_ERR_FORMAT;
        }
        tuple = tuple * 85u + (uint32_t)(c - '!');
        count++;
        if (count == 5) {
            uint8_t bytes[4];
            bytes[0] = (uint8_t)((tuple >> 24) & 0xFFu);
            bytes[1] = (uint8_t)((tuple >> 16) & 0xFFu);
            bytes[2] = (uint8_t)((tuple >> 8) & 0xFFu);
            bytes[3] = (uint8_t)(tuple & 0xFFu);
            if (qw_buffer_append(out, bytes, 4) != QW_STATUS_OK) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            tuple = 0;
            count = 0;
        }
    }
    if (count == 1) {
        /* A final group must hold 2..4 characters; one lone character used
         * to be dropped silently. */
        return QW_STATUS_ERR_FORMAT;
    }
    if (count > 1) {
        uint8_t bytes[4];
        int i2;
        for (i2 = count; i2 < 5; i2++) {
            if (tuple > (0xFFFFFFFFu - 84u) / 85u) {
                return QW_STATUS_ERR_FORMAT;
            }
            tuple = tuple * 85u + 84u;
        }
        bytes[0] = (uint8_t)((tuple >> 24) & 0xFFu);
        bytes[1] = (uint8_t)((tuple >> 16) & 0xFFu);
        bytes[2] = (uint8_t)((tuple >> 8) & 0xFFu);
        bytes[3] = (uint8_t)(tuple & 0xFFu);
        if (qw_buffer_append(out, bytes, (size_t)count - 1u) != QW_STATUS_OK) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
    }
    return QW_STATUS_OK;
}

/* Reads one LZW code; PDF packs codes most-significant bit first. */
static int qw_pdf_lzw_read_code(const uint8_t *data, size_t size,
                                size_t *bit_position, int width, int *code) {
    size_t offset;
    int value = 0;
    for (offset = 0; offset < (size_t)width; offset++) {
        size_t position = *bit_position + offset;
        if (position / 8u >= size) {
            return 0;
        }
        value = (value << 1) |
                ((data[position / 8u] >> (7u - (position % 8u))) & 1u);
    }
    *bit_position += (size_t)width;
    *code = value;
    return 1;
}

/* LZWDecode (PDF 7.4.4.2): 9-12 bit codes, Clear 256, EOD 257. */
QW_PDF_FILTER_LOCAL int qw_pdf_decode_lzw(const uint8_t *data, size_t size,
                             int early_change, QwBuffer *out) {
    uint16_t prefix[4096];
    uint8_t suffix[4096];
    uint8_t stack[4096];
    size_t bit_position = 0;
    int width = 9;
    int next_code = 258;
    int previous = -1;
    int index;

    for (index = 0; index < 256; index++) {
        prefix[index] = 0xFFFFu;
        suffix[index] = (uint8_t)index;
    }
    for (;;) {
        int code;
        int current;
        size_t depth = 0;
        uint8_t first;

        if (!qw_pdf_lzw_read_code(data, size, &bit_position, width, &code)) {
            break;
        }
        if (code == 256) {
            width = 9;
            next_code = 258;
            previous = -1;
            continue;
        }
        if (code == 257) {
            break;
        }
        if (previous < 0) {
            if (code > 255) {
                return QW_STATUS_ERR_FORMAT;
            }
            if (qw_buffer_append_byte(out, (uint8_t)code) != QW_STATUS_OK) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            previous = code;
            continue;
        }
        if (code > next_code) {
            /* Invalid code: keep the bytes decoded so far. */
            break;
        }
        current = code == next_code ? previous : code;
        while (current >= 256) {
            if (depth + 1u >= sizeof(stack) / sizeof(stack[0])) {
                break;
            }
            stack[depth++] = suffix[current];
            current = prefix[current];
        }
        if (depth + 1u >= sizeof(stack) / sizeof(stack[0])) {
            break;
        }
        stack[depth++] = suffix[current];
        first = suffix[current];
        while (depth > 0) {
            if (qw_buffer_append_byte(out, stack[--depth]) != QW_STATUS_OK) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
        }
        if (code == next_code &&
            qw_buffer_append_byte(out, first) != QW_STATUS_OK) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        if (next_code < 4096) {
            prefix[next_code] = (uint16_t)previous;
            suffix[next_code] = first;
            next_code++;
            if (width < 12 && next_code + early_change == (1 << width)) {
                width++;
            }
        }
        previous = code;
    }
    return QW_STATUS_OK;
}

/* RunLengthDecode (PDF 7.4.5): 0..127 literal run, 129..255 repeat, 128 EOD. */
QW_PDF_FILTER_LOCAL int qw_pdf_decode_runlength(const uint8_t *data, size_t size,
                                   QwBuffer *out) {
    size_t i = 0;
    while (i < size) {
        uint8_t length = data[i++];
        size_t count;
        if (length == 128u) {
            break;
        }
        if (length < 128u) {
            count = (size_t)length + 1u;
            if (count > size - i) {
                count = size - i;
            }
            if (qw_buffer_append(out, data + i, count) != QW_STATUS_OK) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            i += count;
        } else {
            uint8_t value;
            if (i >= size) {
                break;
            }
            value = data[i++];
            count = 257u - (size_t)length;
            while (count-- > 0) {
                if (qw_buffer_append_byte(out, value) != QW_STATUS_OK) {
                    return QW_STATUS_ERR_OUT_OF_MEMORY;
                }
            }
        }
    }
    return QW_STATUS_OK;
}

static unsigned qw_pdf_tiff_get_sample(const uint8_t *row, size_t index,
                                       int bits) {
    size_t bit = index * (size_t)bits;
    unsigned value = 0u;
    int i;
    for (i = 0; i < bits; ++i) {
        value = (value << 1u) |
                ((row[(bit + (size_t)i) / 8u] >>
                  (7u - ((bit + (size_t)i) % 8u))) & 1u);
    }
    return value;
}

static void qw_pdf_tiff_set_sample(uint8_t *row, size_t index, int bits,
                                   unsigned value) {
    size_t bit = index * (size_t)bits;
    int i;
    for (i = 0; i < bits; ++i) {
        size_t at = bit + (size_t)i;
        uint8_t mask = (uint8_t)(1u << (7u - (at % 8u)));
        if (((value >> (unsigned)(bits - 1 - i)) & 1u) != 0u) {
            row[at / 8u] |= mask;
        } else {
            row[at / 8u] &= (uint8_t)~mask;
        }
    }
}

QW_PDF_FILTER_LOCAL int qw_pdf_apply_png_predictor(QwPdfDocument *document, QwPdfObj *params,
                                      QwBuffer *data, QwBuffer *out) {
    long long predictor = 1;
    long long colors = 1;
    long long bits = 8;
    long long columns = 1;
    size_t row_bytes;
    size_t rows;
    size_t row;
    uint8_t *previous = NULL;
    uint8_t *current = NULL;

    if (params != NULL) {
        predictor = qw_pdf_obj_int(document, qw_pdf_dict_get(document, params, "Predictor"), 1);
        colors = qw_pdf_obj_int(document, qw_pdf_dict_get(document, params, "Colors"), 1);
        bits = qw_pdf_obj_int(document, qw_pdf_dict_get(document, params, "BitsPerComponent"), 8);
        columns = qw_pdf_obj_int(document, qw_pdf_dict_get(document, params, "Columns"), 1);
    }
    if (predictor <= 1) {
        return qw_buffer_append(out, data->data, data->size) == QW_STATUS_OK
                   ? QW_STATUS_OK
                   : QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    if (predictor != 2 &&
        (predictor < 10 || predictor > 15)) {
        return QW_STATUS_ERR_UNSUPPORTED;
    }
    if (colors < 1 || colors > 4 || columns < 1 ||
        !(bits == 1 || bits == 2 || bits == 4 || bits == 8 || bits == 16)) {
        return QW_STATUS_ERR_UNSUPPORTED;
    }
    /* A hostile /DecodeParms /Columns must neither overflow (columns*colors)
     * nor let row_bytes+1 wrap. Cap one predictor row at half of SIZE_MAX
     * bytes (valid streams are far below that) and treat anything larger as
     * an unsupported predictor, like the other out-of-range parameters. */
    if ((unsigned long long)columns >
        (unsigned long long)(SIZE_MAX / 2u) / (unsigned long long)colors /
            (unsigned long long)bits) {
        return QW_STATUS_ERR_UNSUPPORTED;
    }
    row_bytes = (size_t)(((unsigned long long)columns *
                          (unsigned long long)colors *
                          (unsigned long long)bits + 7u) / 8u);
    if (row_bytes > SIZE_MAX / 2u) {
        return QW_STATUS_ERR_UNSUPPORTED;
    }
    previous = (uint8_t *)calloc(row_bytes, 1);
    current = (uint8_t *)malloc(row_bytes);
    if (previous == NULL || current == NULL) {
        free(previous);
        free(current);
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    if (predictor == 2) {
        if (data->size % row_bytes != 0u) {
            free(previous);
            free(current);
            return QW_STATUS_ERR_FORMAT;
        }
        rows = data->size / row_bytes;
        for (row = 0; row < rows; row++) {
            size_t i;
            memcpy(current, data->data + row * row_bytes, row_bytes);
            if (bits == 8) {
                for (i = (size_t)colors; i < row_bytes; i++) {
                    current[i] =
                        (uint8_t)(current[i] + current[i - (size_t)colors]);
                }
            } else if (bits == 16) {
                size_t samples = (size_t)columns * (size_t)colors;
                for (i = (size_t)colors; i < samples; i++) {
                    size_t offset = i * 2u;
                    size_t previous_offset = (i - (size_t)colors) * 2u;
                    uint16_t value =
                        (uint16_t)((current[offset] << 8) |
                                   current[offset + 1u]) +
                        (uint16_t)((current[previous_offset] << 8) |
                                   current[previous_offset + 1u]);
                    current[offset] = (uint8_t)(value >> 8);
                    current[offset + 1u] = (uint8_t)value;
                }
            } else {
                size_t samples = (size_t)columns * (size_t)colors;
                unsigned mask = (1u << (unsigned)bits) - 1u;
                for (i = (size_t)colors; i < samples; i++) {
                    unsigned value =
                        (qw_pdf_tiff_get_sample(current, i, (int)bits) +
                         qw_pdf_tiff_get_sample(current, i - (size_t)colors,
                                                (int)bits)) &
                        mask;
                    qw_pdf_tiff_set_sample(current, i, (int)bits, value);
                }
            }
            if (qw_buffer_append(out, current, row_bytes) != QW_STATUS_OK) {
                free(previous);
                free(current);
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
        }
        free(previous);
        free(current);
        return QW_STATUS_OK;
    }
    rows = data->size / (row_bytes + 1u);
    {
        size_t bpp = ((size_t)colors * (size_t)bits + 7u) / 8u;
    for (row = 0; row < rows; row++) {
        const uint8_t *source = data->data + row * (row_bytes + 1u);
        uint8_t filter = source[0];
        size_t i;
        memcpy(current, source + 1, row_bytes);
        switch (filter) {
        case 0:
            break;
        case 1:
            for (i = bpp; i < row_bytes; i++) {
                current[i] = (uint8_t)(current[i] + current[i - bpp]);
            }
            break;
        case 2:
            for (i = 0; i < row_bytes; i++) {
                current[i] = (uint8_t)(current[i] + previous[i]);
            }
            break;
        case 3:
            for (i = 0; i < row_bytes; i++) {
                int left = i >= bpp ? current[i - bpp] : 0;
                current[i] = (uint8_t)(current[i] +
                                       ((left + previous[i]) >> 1));
            }
            break;
        case 4:
            for (i = 0; i < row_bytes; i++) {
                int left = i >= bpp ? current[i - bpp] : 0;
                int up = previous[i];
                int up_left = i >= bpp ? previous[i - bpp] : 0;
                int p = left + up - up_left;
                int pa = abs(p - left);
                int pb = abs(p - up);
                int pc = abs(p - up_left);
                int predictor_value = (pa <= pb && pa <= pc)
                                          ? left
                                          : (pb <= pc ? up : up_left);
                current[i] = (uint8_t)(current[i] + predictor_value);
            }
            break;
        default:
            free(previous);
            free(current);
            return QW_STATUS_ERR_FORMAT;
        }
        if (qw_buffer_append(out, current, row_bytes) != QW_STATUS_OK) {
            free(previous);
            free(current);
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        memcpy(previous, current, row_bytes);
    }
    }
    free(previous);
    free(current);
    return QW_STATUS_OK;
}
