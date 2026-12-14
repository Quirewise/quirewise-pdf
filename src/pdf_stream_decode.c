#include <math.h>
#include <stdio.h>
#include <stdint.h>
#if defined(_WIN32)
#include <windows.h>
#endif
#include <stdlib.h>
#include <string.h>

#include "pdf_object_private.h"
#include "quirewise/core/flate.h"

/* ------------------------------------------------------------- filters -- */

static int qw_pdf_decode_asciihex(const uint8_t *data, size_t size,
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

static int qw_pdf_decode_ascii85(const uint8_t *data, size_t size,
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
    if (count > 1) {
        uint8_t bytes[4];
        int i2;
        for (i2 = count; i2 < 5; i2++) {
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
static int qw_pdf_decode_lzw(const uint8_t *data, size_t size,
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
static int qw_pdf_decode_runlength(const uint8_t *data, size_t size,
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

static int qw_pdf_apply_png_predictor(QwPdfDocument *document, QwPdfObj *params,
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
    if (predictor != 10 && predictor != 11 && predictor != 12 &&
        predictor != 13 && predictor != 14 && predictor != 15) {
        return QW_STATUS_ERR_UNSUPPORTED;
    }
    if (colors < 1 || colors > 4 || bits != 8 || columns < 1) {
        return QW_STATUS_ERR_UNSUPPORTED;
    }
    row_bytes = (size_t)(columns * colors);
    rows = data->size / (row_bytes + 1u);
    previous = (uint8_t *)calloc(row_bytes, 1);
    current = (uint8_t *)malloc(row_bytes);
    if (previous == NULL || current == NULL) {
        free(previous);
        free(current);
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    for (row = 0; row < rows; row++) {
        const uint8_t *source = data->data + row * (row_bytes + 1u);
        uint8_t filter = source[0];
        size_t i;
        memcpy(current, source + 1, row_bytes);
        switch (filter) {
        case 0:
            break;
        case 1:
            for (i = 1; i < row_bytes; i++) {
                current[i] = (uint8_t)(current[i] + current[i - 1u]);
            }
            break;
        case 2:
            for (i = 0; i < row_bytes; i++) {
                current[i] = (uint8_t)(current[i] + previous[i]);
            }
            break;
        case 3:
            for (i = 0; i < row_bytes; i++) {
                int left = i > 0 ? current[i - 1u] : 0;
                current[i] = (uint8_t)(current[i] +
                                       ((left + previous[i]) >> 1));
            }
            break;
        case 4:
            for (i = 0; i < row_bytes; i++) {
                int left = i > 0 ? current[i - 1u] : 0;
                int up = previous[i];
                int up_left = i > 0 ? previous[i - 1u] : 0;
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
    free(previous);
    free(current);
    return QW_STATUS_OK;
}

/* ------------------------------------------------------------ decoding --- */

static int qw_pdf_stream_decode_impl(QwPdfDocument *document,
                                     QwPdfObj *stream, size_t filter_limit,
                                     int cache, const uint8_t *provided,
                                     size_t provided_size, QwBuffer *out,
                                     QwError *error) {
    QwPdfObj *length_object;
    size_t length = 0;
    QwBuffer raw;
    QwBuffer current;
    QwPdfObj *filter;
    int status = QW_STATUS_OK;

    stream = qw_pdf_resolve(document, stream);
    if (stream == NULL || stream->kind != QW_PDF_STREAM) {
        qw_error_set(error, QW_STATUS_ERR_INVALID_ARGUMENT, "pdf/not_stream",
                     "object is not a stream");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (cache && stream->stream_decoded) {
        return qw_buffer_append(out, stream->stream_data, stream->stream_size) ==
                       QW_STATUS_OK
                   ? QW_STATUS_OK
                   : QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    if (provided != NULL) {
        qw_buffer_init(&raw);
        if (provided_size > 0u &&
            qw_buffer_append(&raw, provided, provided_size) != QW_STATUS_OK) {
            qw_buffer_free(&raw);
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
    } else {
        length_object = qw_pdf_stream_dict_get(document, stream, "Length");
        if (length_object != NULL && length_object->kind == QW_PDF_INT &&
            length_object->value.integer >= 0) {
            length = (size_t)length_object->value.integer;
        }
        if (length == 0 || stream->stream_offset + length > document->size) {
            size_t end = 0;
            if (qw_pdf_find_endstream(document, stream->stream_offset, &end) !=
                QW_STATUS_OK) {
                qw_error_set(error, QW_STATUS_ERR_FORMAT,
                             "pdf/stream_truncated",
                             "stream is not terminated");
                return QW_STATUS_ERR_FORMAT;
            }
            length = end - stream->stream_offset;
        }
        qw_buffer_init(&raw);
        if (length > 0 &&
            qw_buffer_append(&raw, document->data + stream->stream_offset,
                             length) != QW_STATUS_OK) {
            qw_buffer_free(&raw);
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        if (document->crypt.active && raw.size > 0u) {
            size_t decrypted_size = raw.size;
            if (!qw_pdf_crypt_decrypt_buffer(document, stream->object_number,
                                             stream->generation, raw.data,
                                             &decrypted_size)) {
                qw_buffer_free(&raw);
                qw_error_set(error, QW_STATUS_ERR_SECURITY, "pdf/decrypt",
                             "a stream could not be decrypted");
                return QW_STATUS_ERR_SECURITY;
            }
            raw.size = decrypted_size;
        }
    }
    qw_buffer_init(&current);

    filter = qw_pdf_stream_dict_get(document, stream, "Filter");
    if (filter == NULL) {
        status = qw_buffer_append(&current, raw.data, raw.size);
    } else {
        QwPdfObj *decode_params = qw_pdf_stream_dict_get(document, stream,
                                                         "DecodeParms");
        size_t filter_count = 1;
        size_t filter_index;

        if (decode_params == NULL) {
            decode_params = qw_pdf_stream_dict_get(document, stream, "DP");
        }
        if (filter->kind == QW_PDF_ARRAY) {
            filter_count = filter->value.array.count;
        } else if (filter->kind != QW_PDF_NAME) {
            status = QW_STATUS_ERR_FORMAT;
        }
        if (status == QW_STATUS_OK) {
            status = qw_buffer_append(&current, raw.data, raw.size);
        }
        for (filter_index = 0;
             status == QW_STATUS_OK && filter_index < filter_count &&
             (filter_limit == 0u || filter_index < filter_limit);
             filter_index++) {
            QwPdfObj *entry =
                filter->kind == QW_PDF_ARRAY
                    ? qw_pdf_array_get(document, filter, filter_index)
                    : filter;
            QwPdfObj *stage_params = NULL;
            QwBuffer next;
            int predictor_stage = 0;

            if (entry == NULL || entry->kind != QW_PDF_NAME) {
                status = QW_STATUS_ERR_FORMAT;
                break;
            }
            if (decode_params != NULL && decode_params->kind == QW_PDF_ARRAY) {
                stage_params = qw_pdf_array_get(document, decode_params,
                                                filter_index);
            } else if (filter_index == 0) {
                stage_params = decode_params;
            }
            qw_buffer_init(&next);
            if (strcmp(entry->value.name, "FlateDecode") == 0 ||
                strcmp(entry->value.name, "Fl") == 0) {
                status = qw_inflate(current.data, current.size, 0, &next, error);
                predictor_stage = 1;
            } else if (strcmp(entry->value.name, "ASCIIHexDecode") == 0 ||
                       strcmp(entry->value.name, "AHx") == 0) {
                status = qw_pdf_decode_asciihex(current.data, current.size,
                                                &next);
            } else if (strcmp(entry->value.name, "ASCII85Decode") == 0 ||
                       strcmp(entry->value.name, "A85") == 0) {
                status = qw_pdf_decode_ascii85(current.data, current.size,
                                               &next);
            } else if (strcmp(entry->value.name, "LZWDecode") == 0 ||
                       strcmp(entry->value.name, "LZW") == 0) {
                long long early_change = 1;
                if (stage_params != NULL) {
                    early_change = qw_pdf_obj_int(
                        document,
                        qw_pdf_dict_get(document, stage_params, "EarlyChange"),
                        1);
                }
                status = qw_pdf_decode_lzw(current.data, current.size,
                                           early_change == 0 ? 0 : 1, &next);
                predictor_stage = 1;
            } else if (strcmp(entry->value.name, "RunLengthDecode") == 0 ||
                       strcmp(entry->value.name, "RL") == 0) {
                status = qw_pdf_decode_runlength(current.data, current.size,
                                                 &next);
            } else {
                qw_error_set(error, QW_STATUS_ERR_UNSUPPORTED, "pdf/filter",
                             "unsupported stream filter");
                qw_error_set_location(error, entry->value.name);
                status = QW_STATUS_ERR_UNSUPPORTED;
            }
            if (status == QW_STATUS_OK && predictor_stage) {
                QwBuffer predicted;
                int predictor_status;
                qw_buffer_init(&predicted);
                predictor_status = qw_pdf_apply_png_predictor(
                    document, stage_params, &next, &predicted);
                if (predictor_status == QW_STATUS_OK) {
                    qw_buffer_free(&next);
                    next = predicted;
                } else if (predictor_status == QW_STATUS_ERR_UNSUPPORTED) {
                    /* No predictor: keep the decoded bytes. */
                    qw_buffer_free(&predicted);
                } else {
                    qw_buffer_free(&predicted);
                    status = predictor_status;
                }
            }
            qw_buffer_free(&current);
            current = next;
        }
    }
    qw_buffer_free(&raw);
    if (status == QW_STATUS_OK) {
        if (!cache) {
            status = qw_buffer_append(out, current.data, current.size);
        } else {
            uint8_t *copy = (uint8_t *)qw_arena_alloc(
                document->arena, current.size ? current.size : 1u, 1);
            if (copy == NULL) {
                status = QW_STATUS_ERR_OUT_OF_MEMORY;
            } else {
                if (current.size > 0) {
                    memcpy(copy, current.data, current.size);
                }
                stream->stream_data = copy;
                stream->stream_size = current.size;
                stream->stream_decoded = 1;
                status = qw_buffer_append(out, current.data, current.size);
            }
        }
    }
    qw_buffer_free(&current);
    return status;
}

int qw_pdf_stream_decode(QwPdfDocument *document, QwPdfObj *stream,
                         QwBuffer *out, QwError *error) {
    return qw_pdf_stream_decode_impl(document, stream, 0u, 1, NULL, 0u, out,
                                     error);
}

/* Decodes only the first filter_limit filters, so a caller can strip filter
 * wrappers (ASCII85, Flate, ...) in front of an image codec. */
int qw_pdf_stream_decode_partial(QwPdfDocument *document, QwPdfObj *stream,
                                 size_t filter_limit, QwBuffer *out,
                                 QwError *error) {
    if (filter_limit == 0u) {
        qw_error_set(error, QW_STATUS_ERR_INVALID_ARGUMENT, "pdf/filter_limit",
                     "at least one filter must be decoded");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    return qw_pdf_stream_decode_impl(document, stream, filter_limit, 0, NULL,
                                     0u, out, error);
}

int qw_pdf_stream_decode_buffer(QwPdfDocument *document, QwPdfObj *stream,
                                const uint8_t *raw, size_t raw_size,
                                QwBuffer *out, QwError *error) {
    return qw_pdf_stream_decode_impl(document, stream, 0u, 0, raw, raw_size,
                                     out, error);
}

int qw_pdf_stream_decode_partial_buffer(QwPdfDocument *document,
                                        QwPdfObj *stream, const uint8_t *raw,
                                        size_t raw_size, size_t filter_limit,
                                        QwBuffer *out, QwError *error) {
    if (filter_limit == 0u) {
        qw_error_set(error, QW_STATUS_ERR_INVALID_ARGUMENT, "pdf/filter_limit",
                     "at least one filter must be decoded");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    return qw_pdf_stream_decode_impl(document, stream, filter_limit, 0, raw,
                                     raw_size, out, error);
}

const uint8_t *qw_pdf_stream_raw(QwPdfDocument *document, QwPdfObj *stream,
                                 size_t *out_size) {
    QwPdfObj *length_object;
    size_t length = 0u;
    const uint8_t *raw;
    uint8_t *scratch;
    uint8_t *copy;
    stream = qw_pdf_resolve(document, stream);
    if (stream == NULL || stream->kind != QW_PDF_STREAM || out_size == NULL) {
        return NULL;
    }
    if (stream->value.decrypted_raw.data != NULL) {
        *out_size = stream->value.decrypted_raw.size;
        return stream->value.decrypted_raw.data;
    }
    if (stream->stream_offset >= document->size) {
        return NULL;
    }
    length_object = qw_pdf_stream_dict_get(document, stream, "Length");
    if (length_object != NULL && length_object->kind == QW_PDF_INT &&
        length_object->value.integer > 0 &&
        (uint64_t)length_object->value.integer <= document->size - stream->stream_offset) {
        length = (size_t)length_object->value.integer;
    }
    if (length == 0u) {
        size_t end = 0u;
        if (qw_pdf_find_endstream(document, stream->stream_offset, &end) !=
                QW_STATUS_OK || end <= stream->stream_offset) {
            return NULL;
        }
        length = end - stream->stream_offset;
    }
    /* The input snapshot already has document lifetime. */
    raw = document->data + stream->stream_offset;
    if (!document->crypt.active) {
        *out_size = length;
        return raw;
    }

    /* Decryption mutates its input and may shorten it. Keep failures out of
     * the arena and cache successful reads separately from stream_data. */
    scratch = (uint8_t *)malloc(length);
    if (scratch == NULL) {
        return NULL;
    }
    memcpy(scratch, raw, length);
    if (!qw_pdf_crypt_decrypt_buffer(document, stream->object_number,
                                     stream->generation, scratch, &length)) {
        free(scratch);
        return NULL;
    }
    copy = (uint8_t *)qw_arena_alloc(document->arena, length, 1);
    if (copy != NULL) {
        memcpy(copy, scratch, length);
    }
    free(scratch);
    if (copy == NULL) {
        return NULL;
    }
    stream->value.decrypted_raw.data = copy;
    stream->value.decrypted_raw.size = length;
    *out_size = length;
    return copy;
}
