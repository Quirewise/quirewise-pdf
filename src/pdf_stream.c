/* PDF stream decoding: filters, predictors, raw stream access and the
 * object stream buffer helpers. Separated from the object model. */

#include <stdlib.h>
#include <string.h>

#include "quirewise/pdf/internal/pdf_internal.h"
#include "pdf_filter.h"

static int qw_pdf_find_endstream(QwPdfDocument *document, size_t start,
                                 size_t *out_end) {
    size_t i;
    static const char keyword[] = "endstream";
    for (i = start; i + sizeof(keyword) - 1u <= document->size; i++) {
        if (memcmp(document->data + i, keyword, sizeof(keyword) - 1u) == 0) {
            size_t end = i;
            if (end > start && document->data[end - 1u] == '\n') {
                end--;
            }
            if (end > start && document->data[end - 1u] == '\r') {
                end--;
            }
            *out_end = end;
            return QW_STATUS_OK;
        }
    }
    return QW_STATUS_ERR_FORMAT;
}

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
