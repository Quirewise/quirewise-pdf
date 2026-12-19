/*
 * T04 CMap parser: codespacerange, bfchar/bfrange, cidchar/cidrange and
 * usecmap chains.  Streams are parsed directly from the decoded CMap bytes;
 * everything that outlives the call is allocated from the caller's arena.
 * See pdf_cmap.h for the contract and deterministic decisions.
 */

#include "pdf_cmap.h"

#include <string.h>

#include "pdf_cmap_internal.h"
#include "quirewise/pdf/internal/pdf_internal.h"

/* ------------------------------------------------------------- helpers --- */

static int cmap_fail(QwError *error, QwStatus status, const char *code,
                     const char *message, const char *location) {
    if (error != NULL) {
        qw_error_set(error, status, code, message);
        if (location != NULL) {
            qw_error_set_location(error, location);
        }
    }
    return (int)status;
}

static int cmap_grow(QwArena *arena, void **items, size_t *capacity,
                     size_t count, size_t need, size_t item_size) {
    size_t grown;
    void *fresh;

    if (need <= *capacity) {
        return QW_STATUS_OK;
    }
    if (need > QW_PDF_T04_CMAP_MAX_MAPPINGS) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    grown = *capacity == 0u ? 16u : *capacity * 2u;
    while (grown < need) {
        if (grown > QW_PDF_T04_CMAP_MAX_MAPPINGS / 2u) {
            grown = QW_PDF_T04_CMAP_MAX_MAPPINGS;
            break;
        }
        grown *= 2u;
    }
    if (grown < need) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    fresh = qw_arena_alloc(arena, grown * item_size, sizeof(void *));
    if (fresh == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    if (*items != NULL && count > 0u) {
        memcpy(fresh, *items, count * item_size);
    }
    *items = fresh;
    *capacity = grown;
    return QW_STATUS_OK;
}

static int cmap_oom(QwError *error, QwStatus status, const char *location) {
    if (status == QW_STATUS_ERR_RESOURCE_LIMIT) {
        return cmap_fail(error, status, QW_PDF_MAPPING_ERROR_LIMIT,
                         "CMap mapping limit exceeded", location);
    }
    return cmap_fail(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                     QW_PDF_MAPPING_ERROR_OUT_OF_MEMORY,
                     "cannot allocate CMap storage", location);
}

/* --------------------------------------------------------- tokenizer ----- */

typedef enum QwPdfCMapTokenKind {
    QW_CMAP_TOK_EOF = 0,
    QW_CMAP_TOK_WORD = 1,
    QW_CMAP_TOK_NAME = 2,
    QW_CMAP_TOK_HEX = 3,
    QW_CMAP_TOK_STRING = 4,
    QW_CMAP_TOK_ARRAY_OPEN = 5,
    QW_CMAP_TOK_ARRAY_CLOSE = 6,
    QW_CMAP_TOK_DICT_OPEN = 7,
    QW_CMAP_TOK_DICT_CLOSE = 8,
    QW_CMAP_TOK_OTHER = 9
} QwPdfCMapTokenKind;

typedef struct QwPdfCMapToken {
    QwPdfCMapTokenKind kind;
    const uint8_t *text;
    size_t text_size;
    const uint8_t *hex;
    size_t hex_span;
    size_t hex_digits;
    int unterminated;
} QwPdfCMapToken;

typedef struct QwPdfCMapParser {
    const uint8_t *data;
    size_t size;
    size_t position;
} QwPdfCMapParser;

static int cmap_hex_digit(int character) {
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

static int cmap_is_space(int character) {
    return character == 0x00 || character == 0x09 || character == 0x0A ||
           character == 0x0C || character == 0x0D || character == 0x20;
}

static int cmap_is_delimiter(int character) {
    return character == '(' || character == ')' || character == '<' ||
           character == '>' || character == '[' || character == ']' ||
           character == '{' || character == '}' || character == '/' ||
           character == '%';
}

static void cmap_skip_space(QwPdfCMapParser *parser) {
    for (;;) {
        while (parser->position < parser->size &&
               cmap_is_space(parser->data[parser->position])) {
            parser->position++;
        }
        if (parser->position < parser->size &&
            parser->data[parser->position] == '%') {
            while (parser->position < parser->size &&
                   parser->data[parser->position] != '\n' &&
                   parser->data[parser->position] != '\r') {
                parser->position++;
            }
            continue;
        }
        return;
    }
}

static void cmap_skip_literal(QwPdfCMapParser *parser, int *unterminated) {
    int depth = 1;

    *unterminated = 0;
    parser->position++; /* opening parenthesis */
    while (parser->position < parser->size) {
        uint8_t character = parser->data[parser->position++];
        if (character == '\\') {
            if (parser->position < parser->size) {
                parser->position++;
            }
            continue;
        }
        if (character == '(') {
            depth++;
        } else if (character == ')') {
            depth--;
            if (depth == 0) {
                return;
            }
        }
    }
    *unterminated = 1;
}

static void cmap_next_token(QwPdfCMapParser *parser, QwPdfCMapToken *token) {
    memset(token, 0, sizeof(*token));
    cmap_skip_space(parser);
    if (parser->position >= parser->size) {
        token->kind = QW_CMAP_TOK_EOF;
        return;
    }
    {
        uint8_t character = parser->data[parser->position];
        if (character == '<') {
            if (parser->position + 1u < parser->size &&
                parser->data[parser->position + 1u] == '<') {
                parser->position += 2u;
                token->kind = QW_CMAP_TOK_DICT_OPEN;
                return;
            }
            {
                size_t start = parser->position + 1u;
                size_t cursor = start;
                size_t digits = 0u;
                while (cursor < parser->size && parser->data[cursor] != '>') {
                    if (cmap_hex_digit(parser->data[cursor]) >= 0) {
                        digits++;
                    }
                    cursor++;
                }
                token->kind = QW_CMAP_TOK_HEX;
                token->hex = parser->data + start;
                token->hex_span = cursor - start;
                token->hex_digits = digits;
                if (cursor < parser->size) {
                    parser->position = cursor + 1u;
                } else {
                    parser->position = cursor;
                    token->unterminated = 1;
                }
            }
            return;
        }
        if (character == '>') {
            parser->position++;
            if (parser->position < parser->size &&
                parser->data[parser->position] == '>') {
                parser->position++;
                token->kind = QW_CMAP_TOK_DICT_CLOSE;
            } else {
                token->kind = QW_CMAP_TOK_OTHER;
            }
            return;
        }
        if (character == '(') {
            int unterminated = 0;
            cmap_skip_literal(parser, &unterminated);
            token->kind = QW_CMAP_TOK_STRING;
            token->unterminated = unterminated;
            return;
        }
        if (character == '[') {
            parser->position++;
            token->kind = QW_CMAP_TOK_ARRAY_OPEN;
            return;
        }
        if (character == ']') {
            parser->position++;
            token->kind = QW_CMAP_TOK_ARRAY_CLOSE;
            return;
        }
        if (character == '{' || character == '}') {
            parser->position++;
            token->kind = QW_CMAP_TOK_OTHER;
            return;
        }
        if (character == '/') {
            size_t start;
            parser->position++;
            start = parser->position;
            while (parser->position < parser->size &&
                   !cmap_is_space(parser->data[parser->position]) &&
                   !cmap_is_delimiter(parser->data[parser->position])) {
                parser->position++;
            }
            token->kind = QW_CMAP_TOK_NAME;
            token->text = parser->data + start;
            token->text_size = parser->position - start;
            return;
        }
        if (character == ')') {
            parser->position++;
            token->kind = QW_CMAP_TOK_OTHER;
            return;
        }
        {
            size_t start = parser->position;
            while (parser->position < parser->size &&
                   !cmap_is_space(parser->data[parser->position]) &&
                   !cmap_is_delimiter(parser->data[parser->position])) {
                parser->position++;
            }
            token->kind = QW_CMAP_TOK_WORD;
            token->text = parser->data + start;
            token->text_size = parser->position - start;
        }
    }
}

static void cmap_peek_token(QwPdfCMapParser *parser, QwPdfCMapToken *token) {
    size_t saved = parser->position;
    cmap_next_token(parser, token);
    parser->position = saved;
}

static int cmap_word_is(const QwPdfCMapToken *token, const char *word) {
    size_t length = strlen(word);
    return token->kind == QW_CMAP_TOK_WORD && token->text_size == length &&
           memcmp(token->text, word, length) == 0;
}

static int cmap_name_is(const QwPdfCMapToken *token, const char *name) {
    size_t length = strlen(name);
    return token->kind == QW_CMAP_TOK_NAME && token->text_size == length &&
           memcmp(token->text, name, length) == 0;
}

static size_t cmap_hex_size(const QwPdfCMapToken *token) {
    return (token->hex_digits + 1u) / 2u;
}

static void cmap_hex_write(const QwPdfCMapToken *token, uint8_t *out) {
    size_t used = 0u;
    int high = -1;
    size_t index;

    for (index = 0u; index < token->hex_span; index++) {
        int digit = cmap_hex_digit(token->hex[index]);
        if (digit < 0) {
            continue;
        }
        if (high < 0) {
            high = digit;
        } else {
            out[used++] = (uint8_t)((high << 4) | digit);
            high = -1;
        }
    }
    if (high >= 0) {
        out[used++] = (uint8_t)(high << 4);
    }
}

static int cmap_hex_code(const QwPdfCMapToken *token, uint32_t *out_code,
                         uint8_t *out_length) {
    uint8_t bytes[QW_PDF_T04_CMAP_MAX_CODE_BYTES];
    size_t size = cmap_hex_size(token);
    uint32_t value = 0u;
    size_t index;

    if (size == 0u || size > QW_PDF_T04_CMAP_MAX_CODE_BYTES) {
        return 0;
    }
    cmap_hex_write(token, bytes);
    for (index = 0u; index < size; index++) {
        value = (value << 8) | (uint32_t)bytes[index];
    }
    *out_code = value;
    *out_length = (uint8_t)size;
    return 1;
}

static int cmap_parse_unsigned(const QwPdfCMapToken *token, uint32_t limit,
                               uint32_t *out) {
    uint32_t value = 0u;
    size_t index;

    if (token->kind != QW_CMAP_TOK_WORD || token->text_size == 0u) {
        return 0;
    }
    for (index = 0u; index < token->text_size; index++) {
        uint8_t character = token->text[index];
        if (character < '0' || character > '9') {
            return 0;
        }
        value = value * 10u + (uint32_t)(character - '0');
        if (value > limit) {
            return 0;
        }
    }
    *out = value;
    return 1;
}

/* Parses a destination token into UTF-16 units and validated scalars. */
static int cmap_destination(const QwPdfCMapToken *token, uint16_t *units,
                            size_t *out_unit_count, uint32_t *scalars,
                            uint32_t *out_scalar_count, const char *location,
                            QwError *error) {
    uint8_t bytes[QW_PDF_T04_CMAP_MAX_DST_BYTES];
    size_t size;
    size_t index;
    uint32_t scalar_count = 0u;

    if (token->unterminated) {
        return cmap_fail(error, QW_STATUS_ERR_FORMAT,
                         QW_PDF_MAPPING_ERROR_TRUNCATED,
                         "CMap destination is truncated", location);
    }
    if (token->kind != QW_CMAP_TOK_HEX) {
        return cmap_fail(error, QW_STATUS_ERR_FORMAT,
                         QW_PDF_MAPPING_ERROR_CMAP_FORMAT,
                         "CMap destination is not a hex string", location);
    }
    size = cmap_hex_size(token);
    if (size == 0u || size > QW_PDF_T04_CMAP_MAX_DST_BYTES || (size % 2u) != 0u) {
        return cmap_fail(error, QW_STATUS_ERR_FORMAT,
                         QW_PDF_MAPPING_ERROR_INVALID_UNICODE,
                         "CMap destination is not valid UTF-16BE", location);
    }
    cmap_hex_write(token, bytes);
    for (index = 0u; index < size / 2u; index++) {
        units[index] = (uint16_t)(((uint16_t)bytes[index * 2u] << 8) |
                                  (uint16_t)bytes[index * 2u + 1u]);
    }
    if (!qw_pdf_cmap_units_to_scalars(units, size / 2u, scalars,
                                      &scalar_count)) {
        return cmap_fail(error, QW_STATUS_ERR_FORMAT,
                         QW_PDF_MAPPING_ERROR_INVALID_UNICODE,
                         "CMap destination is not valid UTF-16BE", location);
    }
    *out_unit_count = size / 2u;
    *out_scalar_count = scalar_count;
    return QW_STATUS_OK;
}

/* ------------------------------------------------------ layer builders --- */

static int cmap_layer_add_codespace(QwPdfCMapLayer *layer,
                                    const QwPdfCMapToken *low,
                                    const QwPdfCMapToken *high,
                                    const char *location, QwError *error) {
    uint32_t low_code = 0u;
    uint32_t high_code = 0u;
    uint8_t low_length = 0u;
    uint8_t high_length = 0u;
    size_t index;

    if (!cmap_hex_code(low, &low_code, &low_length) ||
        !cmap_hex_code(high, &high_code, &high_length) ||
        low_length != high_length) {
        return cmap_fail(error, QW_STATUS_ERR_FORMAT,
                         QW_PDF_MAPPING_ERROR_CMAP_FORMAT,
                         "invalid codespace range", location);
    }
    if (layer->codespace_count >= QW_PDF_T04_CMAP_MAX_CODESPACES) {
        return cmap_fail(error, QW_STATUS_ERR_RESOURCE_LIMIT,
                         QW_PDF_MAPPING_ERROR_LIMIT,
                         "too many codespace ranges", location);
    }
    for (index = 0u; index < low_length; index++) {
        uint8_t lo = (uint8_t)(low_code >> (8u * (low_length - 1u - index)));
        uint8_t hi = (uint8_t)(high_code >> (8u * (low_length - 1u - index)));
        if (lo > hi) {
            return cmap_fail(error, QW_STATUS_ERR_FORMAT,
                             QW_PDF_MAPPING_ERROR_CMAP_FORMAT,
                             "codespace low bound exceeds high bound", location);
        }
        layer->codespaces[layer->codespace_count].low[index] = lo;
        layer->codespaces[layer->codespace_count].high[index] = hi;
    }
    layer->codespaces[layer->codespace_count].length = low_length;
    layer->codespace_count++;
    return QW_STATUS_OK;
}

static int cmap_layer_add_unicode_entry(QwArena *arena, QwPdfCMapLayer *layer,
                                        uint8_t code_length, uint32_t code,
                                        const uint32_t *scalars,
                                        uint32_t scalar_count,
                                        const char *location, QwError *error) {
    int status;
    QwPdfCMapEntry *entry;

    if (layer->mapping_count >= QW_PDF_T04_CMAP_MAX_MAPPINGS) {
        return cmap_fail(error, QW_STATUS_ERR_RESOURCE_LIMIT,
                         QW_PDF_MAPPING_ERROR_LIMIT,
                         "too many CMap mappings", location);
    }
    status = cmap_grow(arena, (void **)&layer->entries, &layer->entry_capacity,
                       layer->entry_count, layer->entry_count + 1u,
                       sizeof(QwPdfCMapEntry));
    if (status != QW_STATUS_OK) {
        return cmap_oom(error, (QwStatus)status, location);
    }
    entry = &layer->entries[layer->entry_count++];
    memset(entry, 0, sizeof(*entry));
    entry->code = code;
    entry->code_length = code_length;
    entry->unicode.count = (uint8_t)scalar_count;
    memcpy(entry->unicode.scalars, scalars, scalar_count * sizeof(uint32_t));
    layer->mapping_count++;
    return QW_STATUS_OK;
}

static int cmap_layer_add_unicode_range(QwArena *arena, QwPdfCMapLayer *layer,
                                        uint8_t code_length, uint32_t low,
                                        uint32_t high, const uint16_t *units,
                                        size_t unit_count,
                                        const char *location, QwError *error) {
    int status;
    QwPdfCMapRange *range;

    if (layer->mapping_count >= QW_PDF_T04_CMAP_MAX_MAPPINGS) {
        return cmap_fail(error, QW_STATUS_ERR_RESOURCE_LIMIT,
                         QW_PDF_MAPPING_ERROR_LIMIT,
                         "too many CMap mappings", location);
    }
    status = cmap_grow(arena, (void **)&layer->ranges, &layer->range_capacity,
                       layer->range_count, layer->range_count + 1u,
                       sizeof(QwPdfCMapRange));
    if (status != QW_STATUS_OK) {
        return cmap_oom(error, (QwStatus)status, location);
    }
    range = &layer->ranges[layer->range_count++];
    memset(range, 0, sizeof(*range));
    range->low = low;
    range->high = high;
    range->code_length = code_length;
    range->unit_count = (uint8_t)unit_count;
    memcpy(range->units, units, unit_count * sizeof(uint16_t));
    layer->mapping_count++;
    return QW_STATUS_OK;
}

static int cmap_layer_add_cid_entry(QwArena *arena, QwPdfCMapLayer *layer,
                                    uint8_t code_length, uint32_t code,
                                    uint32_t cid, const char *location,
                                    QwError *error) {
    int status;
    QwPdfCMapCidEntry *entry;

    if (layer->mapping_count >= QW_PDF_T04_CMAP_MAX_MAPPINGS) {
        return cmap_fail(error, QW_STATUS_ERR_RESOURCE_LIMIT,
                         QW_PDF_MAPPING_ERROR_LIMIT,
                         "too many CMap mappings", location);
    }
    status = cmap_grow(arena, (void **)&layer->cid_entries,
                       &layer->cid_entry_capacity, layer->cid_entry_count,
                       layer->cid_entry_count + 1u, sizeof(QwPdfCMapCidEntry));
    if (status != QW_STATUS_OK) {
        return cmap_oom(error, (QwStatus)status, location);
    }
    entry = &layer->cid_entries[layer->cid_entry_count++];
    entry->code = code;
    entry->cid = cid;
    entry->code_length = code_length;
    layer->mapping_count++;
    return QW_STATUS_OK;
}

static int cmap_layer_add_cid_range(QwArena *arena, QwPdfCMapLayer *layer,
                                    uint8_t code_length, uint32_t low,
                                    uint32_t high, uint32_t cid,
                                    const char *location, QwError *error) {
    int status;
    QwPdfCMapCidRange *range;

    if (layer->mapping_count >= QW_PDF_T04_CMAP_MAX_MAPPINGS) {
        return cmap_fail(error, QW_STATUS_ERR_RESOURCE_LIMIT,
                         QW_PDF_MAPPING_ERROR_LIMIT,
                         "too many CMap mappings", location);
    }
    status = cmap_grow(arena, (void **)&layer->cid_ranges,
                       &layer->cid_range_capacity, layer->cid_range_count,
                       layer->cid_range_count + 1u, sizeof(QwPdfCMapCidRange));
    if (status != QW_STATUS_OK) {
        return cmap_oom(error, (QwStatus)status, location);
    }
    range = &layer->cid_ranges[layer->cid_range_count++];
    range->low = low;
    range->high = high;
    range->cid = cid;
    range->code_length = code_length;
    layer->mapping_count++;
    return QW_STATUS_OK;
}

/* ------------------------------------------------------ section parsers --- */

/* Reads a hex token in a section, or detects the closing keyword. */
static int cmap_section_hex(QwPdfCMapParser *parser, QwPdfCMapToken *token,
                            const char *end_word, int *out_end,
                            const char *location, QwError *error) {
    cmap_next_token(parser, token);
    *out_end = 0;
    if (token->kind == QW_CMAP_TOK_EOF) {
        return cmap_fail(error, QW_STATUS_ERR_FORMAT,
                         QW_PDF_MAPPING_ERROR_TRUNCATED,
                         "CMap section is not terminated", location);
    }
    if (end_word != NULL && cmap_word_is(token, end_word)) {
        *out_end = 1;
        return QW_STATUS_OK;
    }
    if (token->kind != QW_CMAP_TOK_HEX || token->unterminated) {
        return cmap_fail(error, QW_STATUS_ERR_FORMAT,
                         token->unterminated ? QW_PDF_MAPPING_ERROR_TRUNCATED
                                             : QW_PDF_MAPPING_ERROR_CMAP_FORMAT,
                         "expected a hex token in CMap section", location);
    }
    return QW_STATUS_OK;
}

static int cmap_section_code(QwPdfCMapParser *parser, const char *end_word,
                             uint32_t *out_code, uint8_t *out_length,
                             int *out_end, const char *location,
                             QwError *error) {
    QwPdfCMapToken token;
    int status = cmap_section_hex(parser, &token, end_word, out_end, location,
                                  error);
    if (status != QW_STATUS_OK || *out_end) {
        return status;
    }
    if (!cmap_hex_code(&token, out_code, out_length)) {
        return cmap_fail(error, QW_STATUS_ERR_FORMAT,
                         QW_PDF_MAPPING_ERROR_CMAP_FORMAT,
                         "CMap code must be 1-4 bytes", location);
    }
    return QW_STATUS_OK;
}

static int cmap_parse_codespace(QwPdfCMapParser *parser, QwPdfCMapLayer *layer,
                                const char *location, QwError *error) {
    for (;;) {
        QwPdfCMapToken low;
        QwPdfCMapToken high;
        int end = 0;
        int status = cmap_section_hex(parser, &low, "endcodespacerange", &end,
                                      location, error);
        if (status != QW_STATUS_OK || end) {
            return status;
        }
        status = cmap_section_hex(parser, &high, NULL, &end, location, error);
        if (status != QW_STATUS_OK) {
            return status;
        }
        status = cmap_layer_add_codespace(layer, &low, &high, location, error);
        if (status != QW_STATUS_OK) {
            return status;
        }
    }
}

static int cmap_parse_bfchar(QwArena *arena, QwPdfCMapParser *parser,
                             QwPdfCMapLayer *layer, const char *location,
                             QwError *error) {
    for (;;) {
        uint16_t units[QW_PDF_T04_CMAP_MAX_UNICODE_PER_CODE];
        uint32_t scalars[QW_PDF_T04_CMAP_MAX_UNICODE_PER_CODE];
        QwPdfCMapToken destination;
        uint32_t code = 0u;
        uint8_t code_length = 0u;
        size_t unit_count = 0u;
        uint32_t scalar_count = 0u;
        int end = 0;
        int status = cmap_section_code(parser, "endbfchar", &code,
                                       &code_length, &end, location, error);
        if (status != QW_STATUS_OK || end) {
            return status;
        }
        cmap_next_token(parser, &destination);
        if (destination.kind == QW_CMAP_TOK_EOF ||
            cmap_word_is(&destination, "endbfchar")) {
            return cmap_fail(error, QW_STATUS_ERR_FORMAT,
                             QW_PDF_MAPPING_ERROR_TRUNCATED,
                             "bfchar destination is missing", location);
        }
        status = cmap_destination(&destination, units, &unit_count, scalars,
                                  &scalar_count, location, error);
        if (status != QW_STATUS_OK) {
            return status;
        }
        status = cmap_layer_add_unicode_entry(arena, layer, code_length, code,
                                              scalars, scalar_count, location,
                                              error);
        if (status != QW_STATUS_OK) {
            return status;
        }
    }
}

static int cmap_parse_bfrange_array(QwArena *arena, QwPdfCMapParser *parser,
                                    QwPdfCMapLayer *layer, uint32_t low,
                                    uint32_t high, uint8_t code_length,
                                    uint64_t span, const char *location,
                                    QwError *error) {
    uint64_t index = 0u;

    (void)high;
    for (;;) {
        uint16_t units[QW_PDF_T04_CMAP_MAX_UNICODE_PER_CODE];
        uint32_t scalars[QW_PDF_T04_CMAP_MAX_UNICODE_PER_CODE];
        QwPdfCMapToken destination;
        size_t unit_count = 0u;
        uint32_t scalar_count = 0u;
        int status;

        cmap_next_token(parser, &destination);
        if (destination.kind == QW_CMAP_TOK_EOF) {
            return cmap_fail(error, QW_STATUS_ERR_FORMAT,
                             QW_PDF_MAPPING_ERROR_TRUNCATED,
                             "unterminated bfrange array", location);
        }
        if (destination.kind == QW_CMAP_TOK_ARRAY_CLOSE) {
            if (index != span) {
                return cmap_fail(error, QW_STATUS_ERR_FORMAT,
                                 QW_PDF_MAPPING_ERROR_CMAP_FORMAT,
                                 "bfrange array length does not match the range",
                                 location);
            }
            return QW_STATUS_OK;
        }
        if (index >= span) {
            return cmap_fail(error, QW_STATUS_ERR_FORMAT,
                             QW_PDF_MAPPING_ERROR_CMAP_FORMAT,
                             "bfrange array has too many destinations",
                             location);
        }
        if (destination.kind != QW_CMAP_TOK_HEX || destination.unterminated) {
            return cmap_fail(error, QW_STATUS_ERR_FORMAT,
                             destination.unterminated
                                 ? QW_PDF_MAPPING_ERROR_TRUNCATED
                                 : QW_PDF_MAPPING_ERROR_CMAP_FORMAT,
                             "invalid bfrange array destination", location);
        }
        status = cmap_destination(&destination, units, &unit_count, scalars,
                                  &scalar_count, location, error);
        if (status != QW_STATUS_OK) {
            return status;
        }
        status = cmap_layer_add_unicode_entry(
            arena, layer, code_length, low + (uint32_t)index, scalars,
            scalar_count, location, error);
        if (status != QW_STATUS_OK) {
            return status;
        }
        index++;
    }
}

static int cmap_parse_bfrange(QwArena *arena, QwPdfCMapParser *parser,
                              QwPdfCMapLayer *layer, const char *location,
                              QwError *error) {
    for (;;) {
        QwPdfCMapToken destination;
        uint32_t low = 0u;
        uint32_t high = 0u;
        uint8_t low_length = 0u;
        uint8_t high_length = 0u;
        int end = 0;
        int status = cmap_section_code(parser, "endbfrange", &low, &low_length,
                                       &end, location, error);
        uint64_t span;

        if (status != QW_STATUS_OK || end) {
            return status;
        }
        status = cmap_section_code(parser, NULL, &high, &high_length, &end,
                                   location, error);
        if (status != QW_STATUS_OK) {
            return status;
        }
        if (low_length != high_length || low > high) {
            return cmap_fail(error, QW_STATUS_ERR_FORMAT,
                             QW_PDF_MAPPING_ERROR_CMAP_FORMAT,
                             "invalid bfrange bounds", location);
        }
        span = (uint64_t)high - (uint64_t)low + 1u;
        if (span > (uint64_t)QW_PDF_T04_CMAP_MAX_RANGE_SPAN) {
            return cmap_fail(error, QW_STATUS_ERR_FORMAT,
                             QW_PDF_MAPPING_ERROR_CMAP_FORMAT,
                             "bfrange span exceeds the limit", location);
        }
        cmap_next_token(parser, &destination);
        if (destination.kind == QW_CMAP_TOK_EOF) {
            return cmap_fail(error, QW_STATUS_ERR_FORMAT,
                             QW_PDF_MAPPING_ERROR_TRUNCATED,
                             "bfrange destination is missing", location);
        }
        if (destination.kind == QW_CMAP_TOK_HEX) {
            uint16_t units[QW_PDF_T04_CMAP_MAX_UNICODE_PER_CODE];
            uint32_t scalars[QW_PDF_T04_CMAP_MAX_UNICODE_PER_CODE];
            size_t unit_count = 0u;
            uint32_t scalar_count = 0u;
            status = cmap_destination(&destination, units, &unit_count,
                                      scalars, &scalar_count, location, error);
            if (status != QW_STATUS_OK) {
                return status;
            }
            status = cmap_layer_add_unicode_range(
                arena, layer, low_length, low, high, units, unit_count,
                location, error);
            if (status != QW_STATUS_OK) {
                return status;
            }
        } else if (destination.kind == QW_CMAP_TOK_ARRAY_OPEN) {
            status = cmap_parse_bfrange_array(arena, parser, layer, low, high,
                                              low_length, span, location,
                                              error);
            if (status != QW_STATUS_OK) {
                return status;
            }
        } else {
            return cmap_fail(error, QW_STATUS_ERR_FORMAT,
                             destination.unterminated
                                 ? QW_PDF_MAPPING_ERROR_TRUNCATED
                                 : QW_PDF_MAPPING_ERROR_CMAP_FORMAT,
                             "invalid bfrange destination", location);
        }
    }
}

static int cmap_parse_cidchar(QwArena *arena, QwPdfCMapParser *parser,
                              QwPdfCMapLayer *layer, const char *location,
                              QwError *error) {
    for (;;) {
        QwPdfCMapToken cid_token;
        uint32_t code = 0u;
        uint32_t cid = 0u;
        uint8_t code_length = 0u;
        int end = 0;
        int status = cmap_section_code(parser, "endcidchar", &code,
                                       &code_length, &end, location, error);
        if (status != QW_STATUS_OK || end) {
            return status;
        }
        cmap_next_token(parser, &cid_token);
        if (!cmap_parse_unsigned(&cid_token, 0xFFFFu, &cid)) {
            return cmap_fail(error, QW_STATUS_ERR_FORMAT,
                             QW_PDF_MAPPING_ERROR_CMAP_FORMAT,
                             "invalid cidchar entry", location);
        }
        status = cmap_layer_add_cid_entry(arena, layer, code_length, code, cid,
                                          location, error);
        if (status != QW_STATUS_OK) {
            return status;
        }
    }
}

static int cmap_parse_cidrange(QwArena *arena, QwPdfCMapParser *parser,
                               QwPdfCMapLayer *layer, const char *location,
                               QwError *error) {
    for (;;) {
        QwPdfCMapToken cid_token;
        uint32_t low = 0u;
        uint32_t high = 0u;
        uint32_t cid = 0u;
        uint8_t low_length = 0u;
        uint8_t high_length = 0u;
        uint64_t span;
        int end = 0;
        int status = cmap_section_code(parser, "endcidrange", &low,
                                       &low_length, &end, location, error);
        if (status != QW_STATUS_OK || end) {
            return status;
        }
        status = cmap_section_code(parser, NULL, &high, &high_length, &end,
                                   location, error);
        if (status != QW_STATUS_OK) {
            return status;
        }
        cmap_next_token(parser, &cid_token);
        if (low_length != high_length || low > high ||
            !cmap_parse_unsigned(&cid_token, 0xFFFFu, &cid)) {
            return cmap_fail(error, QW_STATUS_ERR_FORMAT,
                             QW_PDF_MAPPING_ERROR_CMAP_FORMAT,
                             "invalid cidrange entry", location);
        }
        span = (uint64_t)high - (uint64_t)low + 1u;
        if (span > (uint64_t)QW_PDF_T04_CMAP_MAX_RANGE_SPAN ||
            (uint64_t)cid + span - 1u > 0xFFFFu) {
            return cmap_fail(error, QW_STATUS_ERR_FORMAT,
                             QW_PDF_MAPPING_ERROR_CMAP_FORMAT,
                             "cidrange span or CID exceeds 16 bits", location);
        }
        status = cmap_layer_add_cid_range(arena, layer, low_length, low, high,
                                          cid, location, error);
        if (status != QW_STATUS_OK) {
            return status;
        }
    }
}

/* ------------------------------------------------------------ top level --- */

typedef struct QwPdfCMapFrame {
    const char *name;
    const void *identity;
} QwPdfCMapFrame;

static int cmap_layer_parse(QwArena *arena, const uint8_t *data, size_t size,
                            const char *location, QwPdfCMapLayer *layer,
                            char *out_base_name, size_t out_base_name_size,
                            QwError *error) {
    QwPdfCMapParser parser;

    memset(&parser, 0, sizeof(parser));
    parser.data = data;
    parser.size = size;
    if (out_base_name != NULL && out_base_name_size > 0u) {
        out_base_name[0] = '\0';
    }
    for (;;) {
        QwPdfCMapToken token;
        int status;

        cmap_next_token(&parser, &token);
        if (token.kind == QW_CMAP_TOK_EOF) {
            return QW_STATUS_OK;
        }
        if (cmap_word_is(&token, "begincodespacerange")) {
            status = cmap_parse_codespace(&parser, layer, location, error);
        } else if (cmap_word_is(&token, "beginbfchar")) {
            status = cmap_parse_bfchar(arena, &parser, layer, location, error);
        } else if (cmap_word_is(&token, "beginbfrange")) {
            status = cmap_parse_bfrange(arena, &parser, layer, location, error);
        } else if (cmap_word_is(&token, "begincidchar")) {
            status = cmap_parse_cidchar(arena, &parser, layer, location, error);
        } else if (cmap_word_is(&token, "begincidrange")) {
            status = cmap_parse_cidrange(arena, &parser, layer, location,
                                         error);
        } else if (cmap_name_is(&token, "WMode")) {
            QwPdfCMapToken next;
            cmap_peek_token(&parser, &next);
            status = QW_STATUS_OK;
            if (next.kind == QW_CMAP_TOK_WORD && next.text_size == 1u &&
                (next.text[0] == '0' || next.text[0] == '1')) {
                layer->wmode = next.text[0] == '1' ? 1 : 0;
                layer->has_wmode = 1;
                cmap_next_token(&parser, &next);
            }
        } else if (token.kind == QW_CMAP_TOK_NAME && token.text_size > 0u) {
            QwPdfCMapToken next;
            cmap_peek_token(&parser, &next);
            status = QW_STATUS_OK;
            if (cmap_word_is(&next, "usecmap")) {
                if (out_base_name == NULL || out_base_name_size == 0u) {
                    return cmap_fail(error, QW_STATUS_ERR_FORMAT,
                                     QW_PDF_MAPPING_ERROR_CMAP_FORMAT,
                                     "usecmap is not allowed here", location);
                }
                if (out_base_name[0] != '\0') {
                    return cmap_fail(error, QW_STATUS_ERR_FORMAT,
                                     QW_PDF_MAPPING_ERROR_CMAP_FORMAT,
                                     "more than one usecmap in a CMap layer",
                                     location);
                }
                if (token.text_size >= out_base_name_size) {
                    return cmap_fail(error, QW_STATUS_ERR_FORMAT,
                                     QW_PDF_MAPPING_ERROR_CMAP_FORMAT,
                                     "usecmap base name is too long", location);
                }
                memcpy(out_base_name, token.text, token.text_size);
                out_base_name[token.text_size] = '\0';
                cmap_next_token(&parser, &next);
            }
        } else {
            status = QW_STATUS_OK;
        }
        if (status != QW_STATUS_OK) {
            return status;
        }
    }
}

static int cmap_read_cmap_name(const uint8_t *data, size_t size, char *out,
                               size_t out_size) {
    QwPdfCMapParser parser;
    int has = 0;

    memset(&parser, 0, sizeof(parser));
    parser.data = data;
    parser.size = size;
    if (out_size > 0u) {
        out[0] = '\0';
    }
    for (;;) {
        QwPdfCMapToken token;
        cmap_next_token(&parser, &token);
        if (token.kind == QW_CMAP_TOK_EOF) {
            return has;
        }
        if (cmap_name_is(&token, "CMapName")) {
            QwPdfCMapToken next;
            cmap_next_token(&parser, &next);
            if (next.kind == QW_CMAP_TOK_NAME && next.text_size > 0u &&
                next.text_size < out_size) {
                memcpy(out, next.text, next.text_size);
                out[next.text_size] = '\0';
                has = 1;
            }
        }
    }
}

static int cmap_append_base_layers(QwArena *arena, QwPdfCMapLayer *root_layer,
                                   QwPdfCMapLayer *base_layers,
                                   size_t base_count,
                                   QwPdfCMapLayer **out_layers,
                                   size_t *out_count, QwError *error) {
    QwPdfCMapLayer *layers = (QwPdfCMapLayer *)qw_arena_alloc(
        arena, (base_count + 1u) * sizeof(QwPdfCMapLayer), sizeof(void *));
    if (layers == NULL) {
        return cmap_fail(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                         QW_PDF_MAPPING_ERROR_OUT_OF_MEMORY,
                         "cannot assemble CMap layers", NULL);
    }
    layers[0] = *root_layer;
    if (base_count > 0u) {
        memcpy(layers + 1, base_layers, base_count * sizeof(QwPdfCMapLayer));
    }
    *out_layers = layers;
    *out_count = base_count + 1u;
    return QW_STATUS_OK;
}

static int cmap_parse_chain(QwArena *arena, const uint8_t *data, size_t size,
                            const QwPdfCMapParseOptions *options,
                            const char *name, const void *identity,
                            unsigned depth, const QwPdfCMapFrame *stack,
                            size_t stack_count, const char *location,
                            QwPdfCMapLayer **out_layers, size_t *out_count,
                            QwError *error) {
    QwPdfCMapLayer layer;
    char base_name[160];
    char parsed_name[128];
    const QwPdfCMapUseResolver *resolver =
        options != NULL ? options->resolver : NULL;
    unsigned max_depth = options != NULL && options->max_use_depth != 0u
                             ? options->max_use_depth
                             : QW_PDF_T04_CMAP_MAX_USE_DEPTH;
    int status;

    memset(&layer, 0, sizeof(layer));
    layer.wmode = -1;
    base_name[0] = '\0';
    status = cmap_layer_parse(arena, data, size, location, &layer, base_name,
                              sizeof(base_name), error);
    if (status != QW_STATUS_OK) {
        return status;
    }
    if (base_name[0] == '\0') {
        return cmap_append_base_layers(arena, &layer, NULL, 0u, out_layers,
                                       out_count, error);
    }
    if (name == NULL && cmap_read_cmap_name(data, size, parsed_name,
                                            sizeof(parsed_name))) {
        name = parsed_name;
    }
    {
        QwPdfCMapFrame *frames;
        size_t index;

        if (depth + 1u > max_depth) {
            return cmap_fail(error, QW_STATUS_ERR_RESOURCE_LIMIT,
                             QW_PDF_MAPPING_ERROR_CMAP_DEPTH,
                             "usecmap chain exceeds the depth limit", location);
        }
        for (index = 0u; index < stack_count; index++) {
            if (stack[index].name != NULL &&
                strcmp(stack[index].name, base_name) == 0) {
                return cmap_fail(error, QW_STATUS_ERR_FORMAT,
                                 QW_PDF_MAPPING_ERROR_CMAP_CYCLE,
                                 "usecmap chain is cyclic", location);
            }
        }
        if (name != NULL && strcmp(name, base_name) == 0) {
            return cmap_fail(error, QW_STATUS_ERR_FORMAT,
                             QW_PDF_MAPPING_ERROR_CMAP_CYCLE,
                             "usecmap references itself", location);
        }
        frames = (QwPdfCMapFrame *)qw_arena_alloc(
            arena, (stack_count + 1u) * sizeof(QwPdfCMapFrame), sizeof(void *));
        if (frames == NULL) {
            return cmap_fail(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                             QW_PDF_MAPPING_ERROR_OUT_OF_MEMORY,
                             "cannot allocate usecmap stack", location);
        }
        if (stack_count > 0u) {
            memcpy(frames, stack, stack_count * sizeof(QwPdfCMapFrame));
        }
        frames[stack_count].name = name;
        frames[stack_count].identity = identity;

        if (strcmp(base_name, "Identity-H") == 0 ||
            strcmp(base_name, "Identity-V") == 0) {
            QwPdfCMapLayer *base_layers = (QwPdfCMapLayer *)qw_arena_zalloc(
                arena, sizeof(QwPdfCMapLayer), sizeof(void *));
            if (base_layers == NULL) {
                return cmap_fail(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                 QW_PDF_MAPPING_ERROR_OUT_OF_MEMORY,
                                 "cannot allocate identity base layer",
                                 location);
            }
            base_layers[0].identity = 1;
            base_layers[0].codespaces[0].length = 2u;
            base_layers[0].codespaces[0].low[0] = 0u;
            base_layers[0].codespaces[0].low[1] = 0u;
            base_layers[0].codespaces[0].high[0] = 0xFFu;
            base_layers[0].codespaces[0].high[1] = 0xFFu;
            base_layers[0].codespace_count = 1u;
            base_layers[0].has_wmode = 1;
            base_layers[0].wmode =
                strcmp(base_name, "Identity-V") == 0 ? 1 : 0;
            return cmap_append_base_layers(arena, &layer, base_layers, 1u,
                                           out_layers, out_count, error);
        }
        if (resolver == NULL || resolver->resolve == NULL) {
            return cmap_fail(error, QW_STATUS_ERR_UNSUPPORTED,
                             QW_PDF_MAPPING_ERROR_UNSUPPORTED_BASE_CMAP,
                             "usecmap base CMap is not available", location);
        }
        {
            const uint8_t *base_data = NULL;
            size_t base_size = 0u;
            const void *base_identity = NULL;
            QwPdfCMapLayer *base_layers = NULL;
            size_t base_count = 0u;
            char child_location[200];

            if (!resolver->resolve(resolver->context, base_name, &base_data,
                                   &base_size, &base_identity)) {
                return cmap_fail(
                    error, QW_STATUS_ERR_UNSUPPORTED,
                    QW_PDF_MAPPING_ERROR_UNSUPPORTED_BASE_CMAP,
                    "usecmap base CMap is not bundled or resolvable",
                    location);
            }
            for (index = 0u; index < stack_count; index++) {
                if (base_identity != NULL &&
                    stack[index].identity == base_identity) {
                    return cmap_fail(error, QW_STATUS_ERR_FORMAT,
                                     QW_PDF_MAPPING_ERROR_CMAP_CYCLE,
                                     "usecmap chain is cyclic", location);
                }
            }
            if (identity != NULL && base_identity == identity) {
                return cmap_fail(error, QW_STATUS_ERR_FORMAT,
                                 QW_PDF_MAPPING_ERROR_CMAP_CYCLE,
                                 "usecmap references itself", location);
            }
            if (strlen(base_name) + 8u >= sizeof(child_location)) {
                return cmap_fail(error, QW_STATUS_ERR_FORMAT,
                                 QW_PDF_MAPPING_ERROR_CMAP_FORMAT,
                                 "CMap name is too long", location);
            }
            memcpy(child_location, "cmap/", 5u);
            memcpy(child_location + 5u, base_name, strlen(base_name) + 1u);
            status = cmap_parse_chain(arena, base_data, base_size, options,
                                      base_name, base_identity, depth + 1u,
                                      frames, stack_count + 1u, child_location,
                                      &base_layers, &base_count, error);
            if (status != QW_STATUS_OK) {
                return status;
            }
            return cmap_append_base_layers(arena, &layer, base_layers,
                                           base_count, out_layers, out_count,
                                           error);
        }
    }
}

int qw_pdf_t04_cmap_parse(QwArena *arena, const uint8_t *data, size_t size,
                      const QwPdfCMapParseOptions *options, QwPdfCMap **out,
                      QwError *error) {
    QwPdfCMapLayer *layers = NULL;
    size_t layer_count = 0u;
    QwPdfCMap *cmap;
    int status;

    if (arena == NULL || out == NULL || (data == NULL && size > 0u)) {
        return cmap_fail(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                         QW_PDF_MAPPING_ERROR_RANGE,
                         "invalid CMap parse arguments", NULL);
    }
    *out = NULL;
    status = cmap_parse_chain(
        arena, data, size, options,
        options != NULL ? options->root_name : NULL,
        options != NULL ? options->root_identity : NULL, 0u, NULL, 0u, "cmap",
        &layers, &layer_count, error);
    if (status != QW_STATUS_OK) {
        return status;
    }
    cmap = (QwPdfCMap *)qw_arena_zalloc(arena, sizeof(*cmap), sizeof(void *));
    if (cmap == NULL) {
        return cmap_fail(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                         QW_PDF_MAPPING_ERROR_OUT_OF_MEMORY,
                         "cannot allocate CMap", NULL);
    }
    cmap->layers = layers;
    cmap->layer_count = layer_count;
    *out = cmap;
    return QW_STATUS_OK;
}
