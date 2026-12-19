/*
 * T04 PDF string-token decoder with per-byte raw spans.  See
 * pdf_string_source.h for the exact escape/hex span rules.
 */

#include "pdf_string_source.h"

#include <string.h>

#include "pdf_cmap.h"
#include "quirewise/pdf/internal/pdf_internal.h"

static int string_fail(QwError *error, QwStatus status, const char *code,
                       const char *message) {
    if (error != NULL) {
        qw_error_set(error, status, code, message);
        qw_error_set_location(error, "content");
    }
    return (int)status;
}

static int string_hex_value(int character) {
    if (character >= '0' && character <= '9') {
        return character - '0';
    }
    if (character >= 'A' && character <= 'F') {
        return character - 'A' + 10;
    }
    if (character >= 'a' && character <= 'f') {
        return character - 'a' + 10;
    }
    return -1;
}

typedef struct QwPdfStringOut {
    uint8_t *bytes;
    uint32_t *offsets;
    uint16_t *spans;
    size_t count;
    size_t capacity;
} QwPdfStringOut;

static void string_emit(QwPdfStringOut *out, uint8_t byte, size_t raw_offset,
                        size_t raw_span) {
    if (out->count < out->capacity) {
        out->bytes[out->count] = byte;
        out->offsets[out->count] = (uint32_t)raw_offset;
        out->spans[out->count] = (uint16_t)raw_span;
    }
    out->count++;
}

static int string_decode_literal(const uint8_t *raw, size_t raw_size,
                                 QwPdfStringOut *out, QwError *error) {
    size_t position = 1u;
    int depth = 1;

    while (position < raw_size) {
        uint8_t character = raw[position];
        if (character == '(') {
            depth++;
            string_emit(out, character, position, 1u);
            position++;
            continue;
        }
        if (character == ')') {
            depth--;
            if (depth == 0) {
                return QW_STATUS_OK;
            }
            string_emit(out, character, position, 1u);
            position++;
            continue;
        }
        if (character == '\\') {
            uint8_t escaped;
            if (position + 1u >= raw_size) {
                return string_fail(error, QW_STATUS_ERR_FORMAT,
                                   QW_PDF_MAPPING_ERROR_TRUNCATED,
                                   "literal string ends after a backslash");
            }
            escaped = raw[position + 1u];
            if (escaped == '\r' || escaped == '\n') {
                position += 2u;
                if (escaped == '\r' && position < raw_size &&
                    raw[position] == '\n') {
                    position++;
                }
                continue;
            }
            if (escaped >= '0' && escaped <= '7') {
                size_t cursor = position + 1u;
                unsigned value = 0u;
                int digits = 0;
                while (cursor < raw_size && digits < 3 &&
                       raw[cursor] >= '0' && raw[cursor] <= '7') {
                    value = value * 8u + (unsigned)(raw[cursor] - '0');
                    cursor++;
                    digits++;
                }
                string_emit(out, (uint8_t)(value & 0xFFu), position,
                            cursor - position);
                position = cursor;
                continue;
            }
            switch (escaped) {
                case 'n': escaped = '\n'; break;
                case 'r': escaped = '\r'; break;
                case 't': escaped = '\t'; break;
                case 'b': escaped = '\b'; break;
                case 'f': escaped = '\f'; break;
                case '(': escaped = '('; break;
                case ')': escaped = ')'; break;
                case '\\': escaped = '\\'; break;
                default: break;
            }
            string_emit(out, escaped, position, 2u);
            position += 2u;
            continue;
        }
        if (character == '\r') {
            size_t span = 1u;
            if (position + 1u < raw_size && raw[position + 1u] == '\n') {
                span = 2u;
            }
            string_emit(out, '\n', position, span);
            position += span;
            continue;
        }
        string_emit(out, character, position, 1u);
        position++;
    }
    return string_fail(error, QW_STATUS_ERR_FORMAT,
                       QW_PDF_MAPPING_ERROR_TRUNCATED,
                       "literal string is not terminated");
}

static int string_decode_hex(const uint8_t *raw, size_t raw_size,
                             QwPdfStringOut *out, QwError *error) {
    size_t position = 1u;
    size_t high_position = 0u;
    int high = -1;
    int closed = 0;

    while (position < raw_size) {
        uint8_t character = raw[position];
        int digit;
        if (character == '>') {
            closed = 1;
            break;
        }
        digit = string_hex_value(character);
        if (digit >= 0) {
            if (high < 0) {
                high = digit;
                high_position = position;
            } else {
                string_emit(out, (uint8_t)((high << 4) | digit),
                            high_position, position - high_position + 1u);
                high = -1;
            }
        }
        position++;
    }
    if (!closed) {
        return string_fail(error, QW_STATUS_ERR_FORMAT,
                           QW_PDF_MAPPING_ERROR_TRUNCATED,
                           "hex string is not terminated");
    }
    if (high >= 0) {
        string_emit(out, (uint8_t)(high << 4), high_position, 1u);
    }
    return QW_STATUS_OK;
}

int qw_pdf_source_string_decode(QwArena *arena, const uint8_t *raw,
                                size_t raw_size, QwPdfStringSource *out,
                                QwError *error) {
    QwPdfStringOut sink;
    int status;

    if (out != NULL) {
        memset(out, 0, sizeof(*out));
    }
    if (arena == NULL || out == NULL || (raw == NULL && raw_size > 0u)) {
        return string_fail(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                           QW_PDF_MAPPING_ERROR_RANGE,
                           "invalid string decode arguments");
    }
    if (raw_size == 0u || (raw[0] != '(' && raw[0] != '<')) {
        return string_fail(error, QW_STATUS_ERR_FORMAT,
                           QW_PDF_MAPPING_ERROR_STRING,
                           "token does not start a PDF string");
    }
    memset(&sink, 0, sizeof(sink));
    sink.capacity = raw_size;
    sink.bytes = (uint8_t *)qw_arena_alloc(arena, raw_size, 1);
    sink.offsets = (uint32_t *)qw_arena_alloc(arena,
                                              raw_size * sizeof(uint32_t),
                                              sizeof(void *));
    sink.spans = (uint16_t *)qw_arena_alloc(arena,
                                            raw_size * sizeof(uint16_t),
                                            sizeof(void *));
    if (sink.bytes == NULL || sink.offsets == NULL || sink.spans == NULL) {
        return string_fail(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                           QW_PDF_MAPPING_ERROR_OUT_OF_MEMORY,
                           "cannot allocate string decode buffers");
    }
    if (raw[0] == '(') {
        status = string_decode_literal(raw, raw_size, &sink, error);
    } else {
        status = string_decode_hex(raw, raw_size, &sink, error);
    }
    if (status != QW_STATUS_OK) {
        return status;
    }
    if (sink.count > sink.capacity) {
        return string_fail(error, QW_STATUS_ERR_INTERNAL,
                           QW_PDF_MAPPING_ERROR_STRING,
                           "string decode overflow");
    }
    out->bytes = sink.bytes;
    out->raw_offsets = sink.offsets;
    out->raw_spans = sink.spans;
    out->count = sink.count;
    return QW_STATUS_OK;
}
