#include <math.h>
#include <stdio.h>
#include <stdint.h>
#if defined(_WIN32)
#include <windows.h>
#endif
#include <stdlib.h>
#include <string.h>

#include "quirewise/core/flate.h"
#include "pdf_encoding.h"
#include "quirewise/pdf/internal/pdf_internal.h"

/* ---------------------------------------------------------------- model -- */

typedef struct QwPdfLexer {
    QwPdfDocument *document;
    size_t position;
    int depth;
} QwPdfLexer;

static int qw_pdf_ensure_object(QwPdfDocument *document, size_t number);
static int qw_pdf_load_one_object_stream(QwPdfDocument *document,
                                         size_t stream_number);

static int qw_pdf_append_utf8(QwBuffer *out, uint32_t codepoint) {
    unsigned char bytes[4];
    size_t length;
    if (codepoint > 0x10FFFFu ||
        (codepoint >= 0xD800u && codepoint <= 0xDFFFu)) {
        codepoint = 0xFFFDu;
    }
    if (codepoint < 0x80u) {
        bytes[0] = (unsigned char)codepoint;
        length = 1;
    } else if (codepoint < 0x800u) {
        bytes[0] = (unsigned char)(0xC0u | (codepoint >> 6));
        bytes[1] = (unsigned char)(0x80u | (codepoint & 0x3Fu));
        length = 2;
    } else if (codepoint < 0x10000u) {
        bytes[0] = (unsigned char)(0xE0u | (codepoint >> 12));
        bytes[1] = (unsigned char)(0x80u | ((codepoint >> 6) & 0x3Fu));
        bytes[2] = (unsigned char)(0x80u | (codepoint & 0x3Fu));
        length = 3;
    } else {
        bytes[0] = (unsigned char)(0xF0u | (codepoint >> 18));
        bytes[1] = (unsigned char)(0x80u | ((codepoint >> 12) & 0x3Fu));
        bytes[2] = (unsigned char)(0x80u | ((codepoint >> 6) & 0x3Fu));
        bytes[3] = (unsigned char)(0x80u | (codepoint & 0x3Fu));
        length = 4;
    }
    return qw_buffer_append(out, bytes, length);
}

/* -------------------------------------------------------------- helpers -- */

char *qw_pdf_arena_strndup(QwArena *arena, const char *text, size_t length) {
    return qw_arena_strndup(arena, text, length);
}

QwPdfObj *qw_pdf_new_obj(QwArena *arena, QwPdfKind kind) {
    QwPdfObj *object =
        (QwPdfObj *)qw_arena_zalloc(arena, sizeof(QwPdfObj), sizeof(void *));
    if (object != NULL) {
        object->kind = kind;
    }
    return object;
}

QwPdfObj *qw_pdf_new_null(QwArena *arena) {
    return qw_pdf_new_obj(arena, QW_PDF_NULL);
}

static int qw_pdf_is_whitespace(uint8_t c) {
    return c == 0x00u || c == 0x09u || c == 0x0Au || c == 0x0Cu || c == 0x0Du ||
           c == 0x20u;
}

static int qw_pdf_is_delimiter(uint8_t c) {
    switch (c) {
    case '(':
    case ')':
    case '<':
    case '>':
    case '[':
    case ']':
    case '{':
    case '}':
    case '/':
    case '%':
        return 1;
    default:
        return 0;
    }
}

static int qw_pdf_is_regular(uint8_t c) {
    return !qw_pdf_is_whitespace(c) && !qw_pdf_is_delimiter(c);
}

static int qw_pdf_hex_value(uint8_t c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

static void qw_pdf_skip_whitespace(QwPdfLexer *lexer) {
    QwPdfDocument *document = lexer->document;
    while (lexer->position < document->size) {
        uint8_t c = document->data[lexer->position];
        if (qw_pdf_is_whitespace(c)) {
            lexer->position++;
            continue;
        }
        if (c == '%') {
            while (lexer->position < document->size &&
                   document->data[lexer->position] != '\n' &&
                   document->data[lexer->position] != '\r') {
                lexer->position++;
            }
            continue;
        }
        break;
    }
}

static int qw_pdf_match_keyword(QwPdfLexer *lexer, const char *keyword) {
    QwPdfDocument *document = lexer->document;
    size_t length = strlen(keyword);
    if (lexer->position + length > document->size) {
        return 0;
    }
    if (memcmp(document->data + lexer->position, keyword, length) != 0) {
        return 0;
    }
    if (lexer->position + length < document->size) {
        uint8_t next = document->data[lexer->position + length];
        if (qw_pdf_is_regular(next)) {
            return 0;
        }
    }
    lexer->position += length;
    return 1;
}

static int qw_pdf_read_token(QwPdfLexer *lexer, char *out, size_t capacity) {
    QwPdfDocument *document = lexer->document;
    size_t used = 0;
    while (lexer->position < document->size &&
           qw_pdf_is_regular(document->data[lexer->position])) {
        if (used + 1u < capacity) {
            out[used++] = (char)document->data[lexer->position];
        }
        lexer->position++;
    }
    out[used] = '\0';
    return used > 0;
}

static int qw_pdf_parse_integer(QwPdfLexer *lexer, long long *out) {
    QwPdfDocument *document = lexer->document;
    size_t start = lexer->position;
    int negative = 0;
    long long value = 0;
    if (lexer->position < document->size &&
        (document->data[lexer->position] == '+' ||
         document->data[lexer->position] == '-')) {
        negative = document->data[lexer->position] == '-';
        lexer->position++;
    }
    while (lexer->position < document->size) {
        uint8_t c = document->data[lexer->position];
        if (c < '0' || c > '9') {
            break;
        }
        if (value > (922337203685477580LL - 9) / 10) {
            lexer->position = start;
            return 0;
        }
        value = value * 10 + (long long)(c - '0');
        lexer->position++;
    }
    if (lexer->position == start ||
        (lexer->position == start + 1 &&
         (document->data[start] == '+' || document->data[start] == '-'))) {
        lexer->position = start;
        return 0;
    }
    *out = negative ? -value : value;
    return 1;
}

static int qw_pdf_parse_real(QwPdfLexer *lexer, double *out) {
    QwPdfDocument *document = lexer->document;
    size_t start = lexer->position;
    char buffer[64];
    size_t used = 0;
    int saw_digit = 0;
    while (lexer->position < document->size) {
        uint8_t c = document->data[lexer->position];
        if ((c >= '0' && c <= '9') || c == '.' || c == '+' || c == '-' ||
            c == 'e' || c == 'E') {
            if (used + 1u < sizeof(buffer)) {
                buffer[used++] = (char)c;
            }
            if (c >= '0' && c <= '9') {
                saw_digit = 1;
            }
            lexer->position++;
            continue;
        }
        break;
    }
    buffer[used] = '\0';
    if (!saw_digit) {
        lexer->position = start;
        return 0;
    }
    *out = strtod(buffer, NULL);
    return 1;
}

static QwPdfObj *qw_pdf_parse_value(QwPdfLexer *lexer, int depth);

static QwPdfObj *qw_pdf_parse_name(QwPdfLexer *lexer) {
    QwPdfDocument *document = lexer->document;
    QwPdfObj *object;
    size_t start;
    size_t length = 0;
    char *name;

    lexer->position++; /* '/' */
    start = lexer->position;
    while (lexer->position < document->size &&
           qw_pdf_is_regular(document->data[lexer->position])) {
        lexer->position++;
    }
    {
        size_t raw = lexer->position - start;
        size_t i;
        name = (char *)qw_arena_alloc(document->arena, raw + 1u, 1);
        if (name == NULL) {
            return NULL;
        }
        for (i = 0; i < raw; i++) {
            uint8_t c = document->data[start + i];
            if (c == '#' && i + 2u < raw) {
                int high = qw_pdf_hex_value(document->data[start + i + 1u]);
                int low = qw_pdf_hex_value(document->data[start + i + 2u]);
                if (high >= 0 && low >= 0) {
                    name[length++] = (char)((high << 4) | low);
                    i += 2u;
                    continue;
                }
            }
            name[length++] = (char)c;
        }
        name[length] = '\0';
    }
    object = qw_pdf_new_obj(document->arena, QW_PDF_NAME);
    if (object == NULL) {
        return NULL;
    }
    object->value.name = name;
    return object;
}

static QwPdfObj *qw_pdf_parse_literal_string(QwPdfLexer *lexer) {
    QwPdfDocument *document = lexer->document;
    QwPdfObj *object;
    uint8_t *data;
    size_t capacity = document->size - lexer->position + 1u;
    size_t used = 0;
    int nesting = 1;

    data = (uint8_t *)qw_arena_alloc(document->arena, capacity, 1);
    if (data == NULL) {
        return NULL;
    }
    lexer->position++; /* '(' */
    while (lexer->position < document->size) {
        uint8_t c = document->data[lexer->position++];
        if (c == '\\') {
            uint8_t escape;
            if (lexer->position >= document->size) {
                break;
            }
            escape = document->data[lexer->position++];
            switch (escape) {
            case 'n':
                data[used++] = '\n';
                break;
            case 'r':
                data[used++] = '\r';
                break;
            case 't':
                data[used++] = '\t';
                break;
            case 'b':
                data[used++] = '\b';
                break;
            case 'f':
                data[used++] = '\f';
                break;
            case '(':
            case ')':
            case '\\':
                data[used++] = escape;
                break;
            case '\r':
                if (lexer->position < document->size &&
                    document->data[lexer->position] == '\n') {
                    lexer->position++;
                }
                break;
            case '\n':
                break;
            default:
                if (escape >= '0' && escape <= '7') {
                    int value = escape - '0';
                    int count = 1;
                    while (count < 3 && lexer->position < document->size) {
                        uint8_t digit = document->data[lexer->position];
                        if (digit < '0' || digit > '7') {
                            break;
                        }
                        value = value * 8 + (digit - '0');
                        lexer->position++;
                        count++;
                    }
                    data[used++] = (uint8_t)(value & 0xFF);
                } else {
                    data[used++] = escape;
                }
                break;
            }
            continue;
        }
        if (c == '(') {
            nesting++;
            data[used++] = c;
            continue;
        }
        if (c == ')') {
            nesting--;
            if (nesting == 0) {
                break;
            }
            data[used++] = c;
            continue;
        }
        data[used++] = c;
    }
    object = qw_pdf_new_obj(document->arena, QW_PDF_STRING);
    if (object == NULL) {
        return NULL;
    }
    object->value.string.data = data;
    object->value.string.size = used;
    return object;
}

static QwPdfObj *qw_pdf_parse_hex_string(QwPdfLexer *lexer) {
    QwPdfDocument *document = lexer->document;
    QwPdfObj *object;
    uint8_t *data;
    size_t capacity = (document->size - lexer->position) / 2u + 2u;
    size_t used = 0;
    int high = -1;

    data = (uint8_t *)qw_arena_alloc(document->arena, capacity, 1);
    if (data == NULL) {
        return NULL;
    }
    lexer->position++; /* '<' */
    while (lexer->position < document->size) {
        uint8_t c = document->data[lexer->position++];
        int value;
        if (c == '>') {
            break;
        }
        if (qw_pdf_is_whitespace(c)) {
            continue;
        }
        value = qw_pdf_hex_value(c);
        if (value < 0) {
            continue;
        }
        if (high < 0) {
            high = value;
        } else {
            data[used++] = (uint8_t)((high << 4) | value);
            high = -1;
        }
    }
    if (high >= 0) {
        data[used++] = (uint8_t)(high << 4);
    }
    object = qw_pdf_new_obj(document->arena, QW_PDF_STRING);
    if (object == NULL) {
        return NULL;
    }
    object->value.string.data = data;
    object->value.string.size = used;
    return object;
}

static QwPdfObj *qw_pdf_parse_array(QwPdfLexer *lexer, int depth) {
    QwPdfDocument *document = lexer->document;
    QwPdfObj *object;
    QwPdfObj **items = NULL;
    size_t count = 0;
    size_t capacity = 0;

    lexer->position++; /* '[' */
    for (;;) {
        QwPdfObj *item;
        qw_pdf_skip_whitespace(lexer);
        if (lexer->position >= document->size) {
            break;
        }
        if (document->data[lexer->position] == ']') {
            lexer->position++;
            break;
        }
        item = qw_pdf_parse_value(lexer, depth + 1);
        if (item == NULL) {
            break;
        }
        if (count == capacity) {
            size_t grown = capacity ? capacity * 2u : 8u;
            QwPdfObj **next = (QwPdfObj **)qw_arena_alloc(
                document->arena, grown * sizeof(QwPdfObj *), sizeof(void *));
            if (next == NULL) {
                return NULL;
            }
            if (items != NULL) {
                memcpy(next, items, count * sizeof(QwPdfObj *));
            }
            items = next;
            capacity = grown;
        }
        items[count++] = item;
    }
    object = qw_pdf_new_obj(document->arena, QW_PDF_ARRAY);
    if (object == NULL) {
        return NULL;
    }
    object->value.array.items = items;
    object->value.array.count = count;
    return object;
}

static QwPdfObj *qw_pdf_parse_dict(QwPdfLexer *lexer, int depth) {
    QwPdfDocument *document = lexer->document;
    QwPdfObj *object;
    QwPdfDictEntry *entries = NULL;
    size_t count = 0;
    size_t capacity = 0;

    lexer->position += 2u; /* '<<' */
    for (;;) {
        QwPdfObj *key;
        QwPdfObj *value;
        qw_pdf_skip_whitespace(lexer);
        if (lexer->position >= document->size) {
            break;
        }
        if (lexer->position + 1u < document->size &&
            document->data[lexer->position] == '>' &&
            document->data[lexer->position + 1u] == '>') {
            lexer->position += 2u;
            break;
        }
        if (document->data[lexer->position] != '/') {
            /* Tolerate stray tokens inside dictionaries. */
            QwPdfObj *junk = qw_pdf_parse_value(lexer, depth + 1);
            if (junk == NULL) {
                break;
            }
            continue;
        }
        key = qw_pdf_parse_name(lexer);
        if (key == NULL) {
            break;
        }
        value = qw_pdf_parse_value(lexer, depth + 1);
        if (value == NULL) {
            break;
        }
        if (count == capacity) {
            size_t grown = capacity ? capacity * 2u : 8u;
            QwPdfDictEntry *next = (QwPdfDictEntry *)qw_arena_alloc(
                document->arena, grown * sizeof(QwPdfDictEntry),
                sizeof(void *));
            if (next == NULL) {
                return NULL;
            }
            if (entries != NULL) {
                memcpy(next, entries, count * sizeof(QwPdfDictEntry));
            }
            entries = next;
            capacity = grown;
        }
        entries[count].key = key->value.name;
        entries[count].value = value;
        count++;
    }
    object = qw_pdf_new_obj(document->arena, QW_PDF_DICT);
    if (object == NULL) {
        return NULL;
    }
    object->value.dict.entries = entries;
    object->value.dict.count = count;
    return object;
}

static QwPdfObj *qw_pdf_parse_number_or_ref(QwPdfLexer *lexer) {
    QwPdfDocument *document = lexer->document;
    size_t start = lexer->position;
    long long integer = 0;
    double real = 0;
    int is_real = 0;
    QwPdfObj *object;

    if (qw_pdf_parse_integer(lexer, &integer)) {
        /* ``0.9505`` must be one real, not int 0 followed by .9505. */
        if (lexer->position < document->size &&
            document->data[lexer->position] == '.') {
            lexer->position = start;
        } else {
            /* Reference lookahead: <int> <int> R */
            size_t after_first = lexer->position;
            long long generation = 0;
            qw_pdf_skip_whitespace(lexer);
            if (qw_pdf_parse_integer(lexer, &generation)) {
                qw_pdf_skip_whitespace(lexer);
                if (lexer->position < document->size &&
                    document->data[lexer->position] == 'R' &&
                    (lexer->position + 1u >= document->size ||
                     !qw_pdf_is_regular(document->data[lexer->position + 1u]))) {
                    lexer->position++;
                    object = qw_pdf_new_obj(document->arena, QW_PDF_REF);
                    if (object != NULL) {
                        object->value.ref.number = integer;
                        object->value.ref.generation = generation;
                    }
                    return object;
                }
            }
            lexer->position = after_first;
            object = qw_pdf_new_obj(document->arena, QW_PDF_INT);
            if (object != NULL) {
                object->value.integer = integer;
            }
            return object;
        }
    }
    lexer->position = start;
    if (!qw_pdf_parse_real(lexer, &real)) {
        lexer->position = start;
        return NULL;
    }
    is_real = 1;
    object = qw_pdf_new_obj(document->arena, QW_PDF_REAL);
    if (object != NULL) {
        object->value.real = real;
    }
    (void)is_real;
    return object;
}

static QwPdfObj *qw_pdf_parse_value(QwPdfLexer *lexer, int depth) {
    QwPdfDocument *document = lexer->document;
    uint8_t c;
    char token[32];

    if (depth > 64) {
        document->parse_failed = 1;
        return NULL;
    }
    qw_pdf_skip_whitespace(lexer);
    if (lexer->position >= document->size) {
        return NULL;
    }
    c = document->data[lexer->position];
    if (c == '/') {
        return qw_pdf_parse_name(lexer);
    }
    if (c == '(') {
        return qw_pdf_parse_literal_string(lexer);
    }
    if (c == '<') {
        if (lexer->position + 1u < document->size &&
            document->data[lexer->position + 1u] == '<') {
            return qw_pdf_parse_dict(lexer, depth);
        }
        return qw_pdf_parse_hex_string(lexer);
    }
    if (c == '[') {
        return qw_pdf_parse_array(lexer, depth);
    }
    if (c == '+' || c == '-' || c == '.' || (c >= '0' && c <= '9')) {
        return qw_pdf_parse_number_or_ref(lexer);
    }
    if (qw_pdf_read_token(lexer, token, sizeof(token))) {
        if (strcmp(token, "true") == 0) {
            QwPdfObj *object = qw_pdf_new_obj(document->arena, QW_PDF_BOOL);
            if (object != NULL) {
                object->value.boolean = 1;
            }
            return object;
        }
        if (strcmp(token, "false") == 0) {
            return qw_pdf_new_obj(document->arena, QW_PDF_BOOL);
        }
        if (strcmp(token, "null") == 0) {
            return qw_pdf_new_null(document->arena);
        }
        /* Unknown keyword: skip it and report a soft failure. */
        document->parse_failed = 1;
    }
    return NULL;
}

/* ------------------------------------------------------------- xref I/O -- */

static int qw_pdf_ensure_objects(QwPdfDocument *document, size_t number) {
    size_t capacity;
    QwPdfObj **grown;
    if (number < document->object_capacity) {
        return QW_STATUS_OK;
    }
    capacity = document->object_capacity ? document->object_capacity : 64u;
    while (capacity <= number) {
        capacity *= 2u;
        if (capacity > 4000000u) {
            return QW_STATUS_ERR_RESOURCE_LIMIT;
        }
    }
    grown = (QwPdfObj **)qw_arena_zalloc(
        document->arena, capacity * sizeof(QwPdfObj *), sizeof(void *));
    if (grown == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    if (document->objects != NULL) {
        memcpy(grown, document->objects,
               document->object_capacity * sizeof(QwPdfObj *));
    }
    document->objects = grown;
    document->object_capacity = capacity;
    return QW_STATUS_OK;
}

static int qw_pdf_ensure_xref(QwPdfDocument *document, size_t number) {
    size_t capacity;
    QwPdfXrefEntry *grown;
    if (number < document->xref_capacity) {
        return QW_STATUS_OK;
    }
    capacity = document->xref_capacity ? document->xref_capacity : 64u;
    while (capacity <= number) {
        capacity *= 2u;
        if (capacity > 4000000u) {
            return QW_STATUS_ERR_RESOURCE_LIMIT;
        }
    }
    grown = (QwPdfXrefEntry *)qw_arena_zalloc(
        document->arena, capacity * sizeof(QwPdfXrefEntry), sizeof(void *));
    if (grown == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    if (document->xref != NULL) {
        memcpy(grown, document->xref,
               document->xref_capacity * sizeof(QwPdfXrefEntry));
    }
    document->xref = grown;
    document->xref_capacity = capacity;
    return QW_STATUS_OK;
}

static int qw_pdf_parse_indirect(QwPdfDocument *document, size_t offset) {
    QwPdfLexer lexer;
    long long number = 0;
    long long generation = 0;
    QwPdfObj *value;
    QwPdfObj *object;
    int status;

    if (offset >= document->size) {
        return QW_STATUS_ERR_FORMAT;
    }
    lexer.document = document;
    lexer.position = offset;
    lexer.depth = 0;
    qw_pdf_skip_whitespace(&lexer);
    if (!qw_pdf_parse_integer(&lexer, &number) || number < 0) {
        return QW_STATUS_ERR_FORMAT;
    }
    qw_pdf_skip_whitespace(&lexer);
    if (!qw_pdf_parse_integer(&lexer, &generation)) {
        return QW_STATUS_ERR_FORMAT;
    }
    qw_pdf_skip_whitespace(&lexer);
    if (!qw_pdf_match_keyword(&lexer, "obj")) {
        return QW_STATUS_ERR_FORMAT;
    }
    status = qw_pdf_ensure_objects(document, (size_t)number);
    if (status != QW_STATUS_OK) {
        return status;
    }
    if ((size_t)number > document->max_object_seen) {
        document->max_object_seen = (size_t)number;
    }
    value = qw_pdf_parse_value(&lexer, 0);
    if (value == NULL) {
        return QW_STATUS_ERR_FORMAT;
    }
    if (value->kind == QW_PDF_DICT) {
        qw_pdf_skip_whitespace(&lexer);
        if (lexer.position < document->size &&
            qw_pdf_match_keyword(&lexer, "stream")) {
            object = qw_pdf_new_obj(document->arena, QW_PDF_STREAM);
            if (object == NULL) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            object->stream_dict = value->value.dict;
            /* Skip the EOL that terminates the stream keyword. */
            if (lexer.position < document->size &&
                document->data[lexer.position] == '\r') {
                lexer.position++;
            }
            if (lexer.position < document->size &&
                document->data[lexer.position] == '\n') {
                lexer.position++;
            }
            object->stream_offset = lexer.position;
            {
                QwPdfDictEntry *entry;
                size_t i;
                for (i = 0; i < value->value.dict.count; i++) {
                    entry = &value->value.dict.entries[i];
                    if (strcmp(entry->key, "Length") == 0 &&
                        entry->value->kind == QW_PDF_INT &&
                        entry->value->value.integer >= 0) {
                        size_t length = (size_t)entry->value->value.integer;
                        if (object->stream_offset + length <= document->size) {
                            object->stream_raw_size = length;
                            object->stream_length_valid = 1;
                        }
                    }
                }
            }
            object->object_number = number;
            object->generation = generation;
            if (!qw_pdf_crypt_decrypt_tree(document, object, number,
                                           generation)) {
                return QW_STATUS_ERR_SECURITY;
            }
            document->objects[number] = object;
            document->last_parsed = object;
            return QW_STATUS_OK;
        }
    }
    value->object_number = number;
    value->generation = generation;
    if (!qw_pdf_crypt_decrypt_tree(document, value, number, generation)) {
        return QW_STATUS_ERR_SECURITY;
    }
    document->objects[number] = value;
    document->last_parsed = value;
    return QW_STATUS_OK;
}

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

/* Parses a classic xref section at `offset`; returns the trailer dict. */
static QwPdfObj *qw_pdf_parse_xref_section(QwPdfDocument *document,
                                           size_t offset, int depth) {
    QwPdfLexer lexer;
    QwPdfObj *trailer = NULL;

    if (depth > 64 || offset >= document->size) {
        return NULL;
    }
    lexer.document = document;
    lexer.position = offset;
    lexer.depth = 0;
    qw_pdf_skip_whitespace(&lexer);
    if (!qw_pdf_match_keyword(&lexer, "xref")) {
        return NULL;
    }
    for (;;) {
        long long start = 0;
        long long count = 0;
        long long i;
        qw_pdf_skip_whitespace(&lexer);
        if (lexer.position >= document->size) {
            return NULL;
        }
        if (qw_pdf_match_keyword(&lexer, "trailer")) {
            trailer = qw_pdf_parse_value(&lexer, 0);
            break;
        }
        if (!qw_pdf_parse_integer(&lexer, &start)) {
            return NULL;
        }
        qw_pdf_skip_whitespace(&lexer);
        if (!qw_pdf_parse_integer(&lexer, &count)) {
            return NULL;
        }
        if (start < 0 || count < 0 || count > 1000000) {
            return NULL;
        }
        for (i = 0; i < count; i++) {
            long long entry_offset = 0;
            long long generation = 0;
            char type[4];
            int type_index = 0;
            size_t number = (size_t)(start + i);
            qw_pdf_skip_whitespace(&lexer);
            if (!qw_pdf_parse_integer(&lexer, &entry_offset)) {
                return NULL;
            }
            qw_pdf_skip_whitespace(&lexer);
            if (!qw_pdf_parse_integer(&lexer, &generation)) {
                return NULL;
            }
            qw_pdf_skip_whitespace(&lexer);
            while (lexer.position < document->size &&
                   type_index < 3 &&
                   qw_pdf_is_regular(document->data[lexer.position])) {
                type[type_index++] = (char)document->data[lexer.position++];
            }
            type[type_index] = '\0';
            if (strcmp(type, "n") == 0 && entry_offset > 0) {
                if (qw_pdf_ensure_xref(document, number) != QW_STATUS_OK) {
                    return NULL;
                }
                if (document->xref[number].type == 0) {
                    document->xref[number].type = 1;
                    document->xref[number].offset = (size_t)entry_offset;
                }
            }
            (void)generation;
        }
    }
    return trailer;
}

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

QwPdfObj *qw_pdf_stream_dict_get(QwPdfDocument *document, QwPdfObj *stream,
                                 const char *key) {
    size_t i;
    if (stream == NULL || stream->kind != QW_PDF_STREAM) {
        return NULL;
    }
    for (i = 0; i < stream->stream_dict.count; i++) {
        if (strcmp(stream->stream_dict.entries[i].key, key) == 0) {
            return qw_pdf_resolve(document, stream->stream_dict.entries[i].value);
        }
    }
    return NULL;
}

QwPdfObj *qw_pdf_dict_get(QwPdfDocument *document, QwPdfObj *dict,
                          const char *key) {
    size_t i;
    dict = qw_pdf_resolve(document, dict);
    if (dict == NULL || key == NULL) {
        return NULL;
    }
    if (dict->kind == QW_PDF_STREAM) {
        for (i = 0; i < dict->stream_dict.count; i++) {
            if (strcmp(dict->stream_dict.entries[i].key, key) == 0) {
                return qw_pdf_resolve(document, dict->stream_dict.entries[i].value);
            }
        }
        return NULL;
    }
    if (dict->kind != QW_PDF_DICT) {
        return NULL;
    }
    for (i = 0; i < dict->value.dict.count; i++) {
        if (strcmp(dict->value.dict.entries[i].key, key) == 0) {
            return qw_pdf_resolve(document, dict->value.dict.entries[i].value);
        }
    }
    return NULL;
}

QwPdfObj *qw_pdf_array_get(QwPdfDocument *document, QwPdfObj *array,
                           size_t index) {
    array = qw_pdf_resolve(document, array);
    if (array == NULL || array->kind != QW_PDF_ARRAY ||
        index >= array->value.array.count) {
        return NULL;
    }
    return qw_pdf_resolve(document, array->value.array.items[index]);
}

static int qw_pdf_ensure_object(QwPdfDocument *document, size_t number) {
    if (document == NULL) {
        return 0;
    }
    if (number >= document->object_capacity) {
        if (qw_pdf_ensure_objects(document, number) != QW_STATUS_OK) {
            return 0;
        }
    }
    if (document->objects[number] != NULL) {
        return 1;
    }
    if (number >= document->xref_capacity) {
        return 0;
    }
    if (document->xref[number].type == 1 &&
        document->xref[number].offset > 0) {
        (void)qw_pdf_parse_indirect(document, document->xref[number].offset);
    } else if (document->xref[number].type == 2) {
        size_t stream = document->xref[number].stream;
        if (stream < document->object_capacity) {
            (void)qw_pdf_load_one_object_stream(document, stream);
        }
    }
    return document->objects[number] != NULL;
}

QwPdfObj *qw_pdf_resolve(QwPdfDocument *document, QwPdfObj *object) {
    int depth = 0;
    while (object != NULL && object->kind == QW_PDF_REF && depth < 32) {
        long long number = object->value.ref.number;
        if (number < 0 || number > 2000000) {
            return NULL;
        }
        (void)qw_pdf_ensure_object(document, (size_t)number);
        if ((size_t)number >= document->object_capacity) {
            return NULL;
        }
        object = document->objects[number];
        depth++;
    }
    if (object != NULL && object->kind == QW_PDF_REF) {
        return NULL;
    }
    return object;
}

long long qw_pdf_obj_int(QwPdfDocument *document, QwPdfObj *object,
                         long long fallback) {
    object = qw_pdf_resolve(document, object);
    if (object == NULL) {
        return fallback;
    }
    if (object->kind == QW_PDF_INT) {
        return object->value.integer;
    }
    if (object->kind == QW_PDF_REAL) {
        return (long long)object->value.real;
    }
    return fallback;
}

double qw_pdf_obj_number(QwPdfDocument *document, QwPdfObj *object,
                         double fallback) {
    object = qw_pdf_resolve(document, object);
    if (object == NULL) {
        return fallback;
    }
    if (object->kind == QW_PDF_INT) {
        return (double)object->value.integer;
    }
    if (object->kind == QW_PDF_REAL) {
        return object->value.real;
    }
    return fallback;
}

const char *qw_pdf_obj_name(QwPdfDocument *document, QwPdfObj *object) {
    object = qw_pdf_resolve(document, object);
    if (object == NULL || object->kind != QW_PDF_NAME) {
        return NULL;
    }
    return object->value.name;
}

static int qw_pdf_decode_utf16be(const uint8_t *data, size_t size,
                                 QwBuffer *out) {
    size_t i = 0;
    while (i + 1u < size) {
        uint32_t code = ((uint32_t)data[i] << 8) | data[i + 1u];
        i += 2;
        if (code >= 0xD800u && code <= 0xDBFFu && i + 1u < size) {
            uint32_t low = ((uint32_t)data[i] << 8) | data[i + 1u];
            if (low >= 0xDC00u && low <= 0xDFFFu) {
                code = 0x10000u + ((code - 0xD800u) << 10) + (low - 0xDC00u);
                i += 2;
            } else {
                code = 0xFFFDu;
            }
        }
        if (qw_pdf_append_utf8(out, code) != QW_STATUS_OK) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
    }
    return QW_STATUS_OK;
}

const char *qw_pdf_string_text(QwPdfDocument *document, QwPdfObj *object) {
    QwBuffer buffer;
    const char *result;
    object = qw_pdf_resolve(document, object);
    if (object == NULL) {
        return NULL;
    }
    if (object->kind == QW_PDF_NAME) {
        return object->value.name;
    }
    if (object->kind != QW_PDF_STRING) {
        return NULL;
    }
    qw_buffer_init(&buffer);
    if (object->value.string.size >= 2 &&
        object->value.string.data[0] == 0xFEu &&
        object->value.string.data[1] == 0xFFu) {
        qw_pdf_decode_utf16be(object->value.string.data + 2,
                              object->value.string.size - 2, &buffer);
    } else if (object->value.string.size >= 3 &&
               object->value.string.data[0] == 0xEFu &&
               object->value.string.data[1] == 0xBBu &&
               object->value.string.data[2] == 0xBFu) {
        qw_buffer_append(&buffer, object->value.string.data + 3,
                         object->value.string.size - 3);
    } else {
        qw_pdf_decode_pdfdoc(object->value.string.data,
                             object->value.string.size, &buffer);
    }
    if (qw_buffer_terminate(&buffer) != QW_STATUS_OK) {
        qw_buffer_free(&buffer);
        return NULL;
    }
    result = qw_arena_strndup(document->arena, (const char *)buffer.data,
                              buffer.size);
    qw_buffer_free(&buffer);
    return result;
}

static int qw_pdf_stream_decode_impl(QwPdfDocument *document,
                                     QwPdfObj *stream, size_t filter_limit,
                                     int cache, const uint8_t *provided,
                                     size_t provided_size, QwBuffer *out,
                                     QwError *error) {
    if (getenv("QW_ARENA_TRACE") != NULL) {
        uintptr_t caller = (uintptr_t)__builtin_return_address(0);
#if defined(_WIN32)
        uintptr_t base = (uintptr_t)GetModuleHandleA(NULL);
        fprintf(stderr, "DEC caller=0x%llx stream=%p\n",
                (unsigned long long)(caller - base), (void *)stream);
#else
        fprintf(stderr, "DEC caller=%p stream=%p\n", (void *)caller,
                (void *)stream);
#endif
    }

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
    if (getenv("QW_ARENA_TRACE") != NULL) {
        uintptr_t caller = (uintptr_t)__builtin_return_address(0);
#if defined(_WIN32)
        uintptr_t base = (uintptr_t)GetModuleHandleA(NULL);
        fprintf(stderr, "DECWRAP caller=0x%llx stream=%p\n",
                (unsigned long long)(caller - base), (void *)stream);
#endif
    }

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
    uint8_t *copy;
    stream = qw_pdf_resolve(document, stream);
    if (stream == NULL || stream->kind != QW_PDF_STREAM || out_size == NULL) {
        return NULL;
    }
    length_object = qw_pdf_stream_dict_get(document, stream, "Length");
    if (length_object != NULL && length_object->kind == QW_PDF_INT &&
        length_object->value.integer >= 0) {
        length = (size_t)length_object->value.integer;
    }
    if (length == 0u || stream->stream_offset + length > document->size) {
        size_t end = 0u;
        if (qw_pdf_find_endstream(document, stream->stream_offset, &end) !=
            QW_STATUS_OK) {
            return NULL;
        }
        length = end - stream->stream_offset;
    }
    if (length == 0u || stream->stream_offset + length > document->size) {
        return NULL;
    }
    copy = (uint8_t *)qw_arena_alloc(document->arena, length, 1);
    if (copy == NULL) {
        return NULL;
    }
    memcpy(copy, document->data + stream->stream_offset, length);
    if (document->crypt.active && length > 0u) {
        if (!qw_pdf_crypt_decrypt_buffer(document, stream->object_number,
                                         stream->generation, copy, &length)) {
            return NULL;
        }
    }
    *out_size = length;
    return copy;
}

/* ------------------------------------------------------------- pages ----- */

static int qw_pdf_push_page(QwPdfDocument *document, QwPdfPage *page) {
    if (document->page_count == document->page_capacity) {
        size_t capacity = document->page_capacity ? document->page_capacity * 2u : 16u;
        QwPdfPage *grown = (QwPdfPage *)qw_arena_zalloc(
            document->arena, capacity * sizeof(QwPdfPage), sizeof(void *));
        if (grown == NULL) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        if (document->pages != NULL) {
            memcpy(grown, document->pages,
                   document->page_count * sizeof(QwPdfPage));
        }
        document->pages = grown;
        document->page_capacity = capacity;
    }
    document->pages[document->page_count++] = *page;
    return QW_STATUS_OK;
}

static int qw_pdf_append_content(QwPdfDocument *document, QwPdfObj *contents,
                                 QwBuffer *out) {
    QwBuffer decoded;
    QwError error;
    int status;

    contents = qw_pdf_resolve(document, contents);
    if (contents == NULL) {
        return QW_STATUS_OK;
    }
    qw_error_clear(&error);
    if (contents->kind == QW_PDF_STREAM) {
        qw_buffer_init(&decoded);
        status = qw_pdf_stream_decode(document, contents, &decoded, &error);
        if (status != QW_STATUS_OK) {
            qw_buffer_free(&decoded);
            if (status == QW_STATUS_ERR_UNSUPPORTED && document->report != NULL) {
                qw_report_add_warning(document->report, "pdf/content_filter",
                                      "a page content stream uses an unsupported filter",
                                      NULL);
            }
            return status == QW_STATUS_ERR_UNSUPPORTED ? QW_STATUS_OK : status;
        }
        if (qw_buffer_append(out, decoded.data, decoded.size) != QW_STATUS_OK) {
            qw_buffer_free(&decoded);
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        qw_buffer_free(&decoded);
        qw_buffer_append_byte(out, '\n');
        return QW_STATUS_OK;
    }
    if (contents->kind == QW_PDF_ARRAY) {
        size_t i;
        for (i = 0; i < contents->value.array.count; i++) {
            status = qw_pdf_append_content(document,
                                           contents->value.array.items[i], out);
            if (status != QW_STATUS_OK) {
                return status;
            }
        }
    }
    return QW_STATUS_OK;
}

static int qw_pdf_collect_pages(QwPdfDocument *document, QwPdfObj *node,
                                QwPdfObj *inherited_media,
                                QwPdfObj *inherited_crop,
                                QwPdfObj *inherited_resources,
                                long long inherited_rotate, int depth) {
    QwPdfObj *type;
    QwPdfObj *kids;
    QwPdfObj *media = inherited_media;
    QwPdfObj *crop = inherited_crop;
    QwPdfObj *resources = inherited_resources;
    long long rotate = inherited_rotate;

    node = qw_pdf_resolve(document, node);
    if (node == NULL || node->kind != QW_PDF_DICT || depth > 64) {
        return QW_STATUS_OK;
    }
    if (document->limits.max_pages > 0 &&
        document->page_count >= document->limits.max_pages) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    type = qw_pdf_dict_get(document, node, "Type");
    {
        const char *type_name = qw_pdf_obj_name(document, type);
        QwPdfObj *local;
        local = qw_pdf_dict_get(document, node, "MediaBox");
        if (local != NULL) {
            media = local;
        }
        local = qw_pdf_dict_get(document, node, "CropBox");
        if (local != NULL) {
            crop = local;
        }
        local = qw_pdf_dict_get(document, node, "Resources");
        if (local != NULL) {
            resources = local;
        }
        local = qw_pdf_dict_get(document, node, "Rotate");
        if (local != NULL) {
            rotate = qw_pdf_obj_int(document, local, rotate);
        }
        if (type_name != NULL && strcmp(type_name, "Page") == 0) {
            QwPdfPage page;
            QwPdfObj *box[4];
            size_t i;
            memset(&page, 0, sizeof(page));
            page.dict = node;
            page.resources = resources;
            page.rotate = (int)rotate;
            page.media_x0 = 0;
            page.media_y0 = 0;
            page.media_x1 = 612;
            page.media_y1 = 792;
            if (media != NULL && media->kind == QW_PDF_ARRAY &&
                media->value.array.count == 4) {
                for (i = 0; i < 4; i++) {
                    box[i] = qw_pdf_array_get(document, media, i);
                }
                page.media_x0 = qw_pdf_obj_number(document, box[0], 0);
                page.media_y0 = qw_pdf_obj_number(document, box[1], 0);
                page.media_x1 = qw_pdf_obj_number(document, box[2], 612);
                page.media_y1 = qw_pdf_obj_number(document, box[3], 792);
            }
            /* The CropBox is the visible page rectangle when it is present
             * (matching MuPDF's page geometry). */
            if (crop != NULL && crop->kind == QW_PDF_ARRAY &&
                crop->value.array.count == 4) {
                double crop_x0;
                double crop_y0;
                double crop_x1;
                double crop_y1;
                for (i = 0; i < 4; i++) {
                    box[i] = qw_pdf_array_get(document, crop, i);
                }
                crop_x0 = qw_pdf_obj_number(document, box[0], page.media_x0);
                crop_y0 = qw_pdf_obj_number(document, box[1], page.media_y0);
                crop_x1 = qw_pdf_obj_number(document, box[2], page.media_x1);
                crop_y1 = qw_pdf_obj_number(document, box[3], page.media_y1);
                if (crop_x1 > crop_x0 && crop_y1 > crop_y0) {
                    page.has_crop = 1;
                    page.crop_x0 = crop_x0;
                    page.crop_y0 = crop_y0;
                    page.crop_x1 = crop_x1;
                    page.crop_y1 = crop_y1;
                }
            }
            qw_buffer_init(&page.content);
            /* While a document is locked its streams are still encrypted:
             * geometry stays readable, content does not. */
            if (!document->encrypted || qw_pdf_crypt_ready(document)) {
                if (qw_pdf_append_content(
                        document, qw_pdf_dict_get(document, node, "Contents"),
                        &page.content) != QW_STATUS_OK) {
                    qw_buffer_free(&page.content);
                    return QW_STATUS_ERR_FORMAT;
                }
            }
            {
                int push_status = qw_pdf_push_page(document, &page);
                if (push_status != QW_STATUS_OK) {
                    qw_buffer_free(&page.content);
                }
                return push_status;
            }
        }
        kids = qw_pdf_dict_get(document, node, "Kids");
        if (kids != NULL && kids->kind == QW_PDF_ARRAY) {
            size_t i;
            for (i = 0; i < kids->value.array.count; i++) {
                int status = qw_pdf_collect_pages(
                    document, kids->value.array.items[i], media, crop,
                    resources, rotate, depth + 1);
                if (status != QW_STATUS_OK) {
                    return status;
                }
            }
        }
    }
    return QW_STATUS_OK;
}

/* -------------------------------------------------------------- repair --- */

/* R3: rebuild the page list from orphan /Type /Page objects. */
static int qw_pdf_rebuild_page_tree(QwPdfDocument *document) {
    size_t i;
    size_t added = 0;
    for (i = 0; i < document->object_capacity; i++) {
        QwPdfObj *object = document->objects[i];
        QwPdfObj *type;
        QwPdfPage page;
        QwPdfObj *box[4];
        size_t b;
        const char *type_name;
        if (object == NULL || object->kind != QW_PDF_DICT) {
            continue;
        }
        type = qw_pdf_dict_get(document, object, "Type");
        type_name = qw_pdf_obj_name(document, type);
        if (type_name == NULL || strcmp(type_name, "Page") != 0) {
            continue;
        }
        memset(&page, 0, sizeof(page));
        page.dict = object;
        page.resources = qw_pdf_dict_get(document, object, "Resources");
        if (page.resources == NULL && document->root != NULL) {
            page.resources = qw_pdf_dict_get(document, document->root, "Resources");
        }
        page.media_x0 = 0;
        page.media_y0 = 0;
        page.media_x1 = 612;
        page.media_y1 = 792;
        {
            QwPdfObj *media = qw_pdf_dict_get(document, object, "MediaBox");
            if (media != NULL && media->kind == QW_PDF_ARRAY &&
                media->value.array.count == 4) {
                for (b = 0; b < 4; b++) {
                    box[b] = qw_pdf_array_get(document, media, b);
                }
                page.media_x0 = qw_pdf_obj_number(document, box[0], 0);
                page.media_y0 = qw_pdf_obj_number(document, box[1], 0);
                page.media_x1 = qw_pdf_obj_number(document, box[2], 612);
                page.media_y1 = qw_pdf_obj_number(document, box[3], 792);
            }
        }
        {
            QwPdfObj *rotate = qw_pdf_dict_get(document, object, "Rotate");
            page.rotate = (int)qw_pdf_obj_int(document, rotate, 0);
        }
        qw_buffer_init(&page.content);
        if (qw_pdf_append_content(document,
                                  qw_pdf_dict_get(document, object, "Contents"),
                                  &page.content) != QW_STATUS_OK) {
            qw_buffer_free(&page.content);
            continue;
        }
        if (qw_pdf_push_page(document, &page) != QW_STATUS_OK) {
            qw_buffer_free(&page.content);
            break;
        }
        added++;
    }
    if (added == 0) {
        return 0;
    }
    if (document->report != NULL) {
        char detail[128];
        snprintf(detail, sizeof(detail),
                 "rebuilt the page tree from %llu orphan page object(s)",
                 (unsigned long long)added);
        qw_report_add_warning(document->report, "pdf/pages_rebuilt", detail,
                              NULL);
        qw_report_add_repair_action(document->report, QW_REPAIR_R3,
                                    QW_DAMAGE_STRUCTURE,
                                    "pdf/rebuild_page_tree", detail, 0.8, 1);
    }
    return 1;
}


static int qw_pdf_scan_objects(QwPdfDocument *document) {
    size_t i;
    size_t found = 0;
    for (i = 0; i + 8u < document->size; i++) {
        size_t cursor = i;
        long long number = 0;
        long long generation = 0;
        int digits = 0;
        if (document->data[cursor] < '0' || document->data[cursor] > '9') {
            continue;
        }
        if (cursor > 0 && qw_pdf_is_regular(document->data[cursor - 1u])) {
            continue;
        }
        while (cursor < document->size && document->data[cursor] >= '0' &&
               document->data[cursor] <= '9' && digits < 10) {
            number = number * 10 + (document->data[cursor] - '0');
            cursor++;
            digits++;
        }
        if (digits == 0 || cursor >= document->size ||
            !qw_pdf_is_whitespace(document->data[cursor])) {
            continue;
        }
        {
            QwPdfLexer lexer;
            lexer.document = document;
            lexer.position = cursor;
            lexer.depth = 0;
            qw_pdf_skip_whitespace(&lexer);
            if (!qw_pdf_parse_integer(&lexer, &generation)) {
                continue;
            }
            qw_pdf_skip_whitespace(&lexer);
            if (!qw_pdf_match_keyword(&lexer, "obj")) {
                continue;
            }
            if (number < 0 || (size_t)number > 2000000) {
                continue;
            }
            if (qw_pdf_ensure_objects(document, (size_t)number) != QW_STATUS_OK ||
                qw_pdf_ensure_xref(document, (size_t)number) != QW_STATUS_OK) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            if (document->objects[number] == NULL) {
                if (qw_pdf_parse_indirect(document, i) == QW_STATUS_OK) {
                    found++;
                    document->xref[number].type = 1;
                    document->xref[number].offset = i;
                }
            }
            i = cursor;
        }
    }
    document->repaired_objects = found;
    return found > 0 ? QW_STATUS_OK : QW_STATUS_ERR_FORMAT;
}

/* --------------------------------------------------------------- open ---- */

static size_t qw_pdf_find_startxref(QwPdfDocument *document) {
    size_t start = document->size > 4096u ? document->size - 4096u : 0;
    size_t position = document->size;
    while (position > start) {
        position--;
        if (position + 9u <= document->size &&
            memcmp(document->data + position, "startxref", 9u) == 0) {
            QwPdfLexer lexer;
            long long offset = 0;
            lexer.document = document;
            lexer.position = position + 9u;
            lexer.depth = 0;
            qw_pdf_skip_whitespace(&lexer);
            if (qw_pdf_parse_integer(&lexer, &offset) && offset >= 0) {
                return (size_t)offset;
            }
            return (size_t)-1;
        }
    }
    return (size_t)-1;
}


static int qw_pdf_parse_xref_stream(QwPdfDocument *document, QwPdfObj *stream) {
    QwPdfObj *lengths;
    QwPdfObj *index_object;
    QwBuffer decoded;
    QwError error;
    size_t widths[3] = {0, 0, 0};
    size_t row_width = 0;
    size_t count = 0;
    size_t start = 0;
    size_t position = 0;
    size_t i;
    int status;

    lengths = qw_pdf_stream_dict_get(document, stream, "W");
    if (lengths == NULL || lengths->kind != QW_PDF_ARRAY ||
        lengths->value.array.count < 3) {
        return QW_STATUS_ERR_FORMAT;
    }
    for (i = 0; i < 3; i++) {
        widths[i] = (size_t)qw_pdf_obj_int(document,
                                           qw_pdf_array_get(document, lengths, i), 0);
        if (widths[i] > 8) {
            return QW_STATUS_ERR_FORMAT;
        }
        row_width += widths[i];
    }
    if (row_width == 0) {
        return QW_STATUS_ERR_FORMAT;
    }
    qw_error_clear(&error);
    qw_buffer_init(&decoded);
    status = qw_pdf_stream_decode(document, stream, &decoded, &error);
    if (status != QW_STATUS_OK) {
        qw_buffer_free(&decoded);
        return status;
    }
    count = decoded.size / row_width;
    index_object = qw_pdf_stream_dict_get(document, stream, "Index");
    if (index_object != NULL && index_object->kind == QW_PDF_ARRAY) {
        size_t pairs = index_object->value.array.count / 2u;
        size_t entity = 0;
        for (i = 0; i < pairs; i++) {
            size_t entity_start = (size_t)qw_pdf_obj_int(
                document, qw_pdf_array_get(document, index_object, i * 2u), 0);
            size_t entity_count = (size_t)qw_pdf_obj_int(
                document, qw_pdf_array_get(document, index_object, i * 2u + 1u), 0);
            size_t j;
            for (j = 0; j < entity_count && entity < count; j++, entity++) {
                size_t number = entity_start + j;
                size_t type = entity;
                size_t offset;
                size_t field = position + row_width * entity;
                if (widths[0] > 0) {
                    type = 0;
                    {
                        size_t k;
                        for (k = 0; k < widths[0]; k++) {
                            type = type * 256u + decoded.data[field + k];
                        }
                    }
                } else {
                    type = 1;
                }
                offset = 0;
                {
                    size_t k;
                    for (k = 0; k < widths[1]; k++) {
                        offset = offset * 256u + decoded.data[field + widths[0] + k];
                    }
                }
                if (qw_pdf_ensure_xref(document, number) != QW_STATUS_OK) {
                    continue;
                }
                if (document->xref[number].type != 0) {
                    continue;
                }
                if (type == 1 && offset > 0) {
                    document->xref[number].type = 1;
                    document->xref[number].offset = offset;
                } else if (type == 2) {
                    size_t stream_number = 0;
                    size_t object_index = 0;
                    size_t k;
                    for (k = 0; k < widths[1]; k++) {
                        stream_number =
                            stream_number * 256u +
                            decoded.data[field + widths[0] + k];
                    }
                    for (k = 0; k < widths[2]; k++) {
                        object_index =
                            object_index * 256u +
                            decoded.data[field + widths[0] + widths[1] + k];
                    }
                    document->xref[number].type = 2;
                    document->xref[number].stream = stream_number;
                    document->xref[number].index = object_index;
                }
            }
        }
        (void)start;
        qw_buffer_free(&decoded);
        return QW_STATUS_OK;
    }
    start = 0;
    for (i = 0; i < count; i++) {
        size_t type = 1;
        size_t offset = 0;
        size_t field = i * row_width;
        size_t k;
        for (k = 0; k < widths[0]; k++) {
            type = (type == 1 ? 0 : type) * 256u + decoded.data[field + k];
        }
        for (k = 0; k < widths[1]; k++) {
            offset = offset * 256u + decoded.data[field + widths[0] + k];
        }
        if (type == 1 && offset > 0) {
            if (qw_pdf_ensure_xref(document, start + i) == QW_STATUS_OK &&
                document->xref[start + i].type == 0) {
                document->xref[start + i].type = 1;
                document->xref[start + i].offset = offset;
            }
        }
    }
    qw_buffer_free(&decoded);
    return QW_STATUS_OK;
}

static int qw_pdf_load_xref_chain(QwPdfDocument *document, size_t offset) {
    QwPdfObj *trailer = NULL;
    int depth = 0;
    while (offset != (size_t)-1 && depth < 64) {
        QwPdfLexer lexer;
        QwPdfObj *section;
        lexer.document = document;
        lexer.position = offset;
        lexer.depth = 0;
        qw_pdf_skip_whitespace(&lexer);
        if (lexer.position < document->size &&
            qw_pdf_match_keyword(&lexer, "xref")) {
            section = qw_pdf_parse_xref_section(document, offset, depth);
        } else {
            section = NULL;
        }
        if (section == NULL) {
            int status = qw_pdf_parse_indirect(document, offset);
            if (status != QW_STATUS_OK) {
                return QW_STATUS_ERR_FORMAT;
            }
            section = document->last_parsed;
            if (section != NULL && section->kind == QW_PDF_STREAM) {
                QwPdfObj *type = qw_pdf_stream_dict_get(document, section, "Type");
                if (qw_pdf_obj_name(document, type) != NULL &&
                    strcmp(qw_pdf_obj_name(document, type), "XRef") == 0) {
                    qw_pdf_parse_xref_stream(document, section);
                }
            }
        }
        if (section == NULL || (section->kind != QW_PDF_DICT &&
                                section->kind != QW_PDF_STREAM)) {
            return QW_STATUS_ERR_FORMAT;
        }
        if (trailer == NULL) {
            trailer = section;
        }
        {
            QwPdfObj *prev = qw_pdf_dict_get(document, section, "Prev");
            if (prev != NULL && prev->kind == QW_PDF_INT &&
                prev->value.integer >= 0) {
                offset = (size_t)prev->value.integer;
            } else {
                break;
            }
        }
        depth++;
    }
    document->trailer = trailer;
    return trailer != NULL ? QW_STATUS_OK : QW_STATUS_ERR_FORMAT;
}

static int qw_pdf_load_object_streams(QwPdfDocument *document) {
    size_t i;
    for (i = 0; i < document->object_capacity; i++) {
        QwPdfObj *object = document->objects[i];
        QwPdfObj *type;
        QwBuffer decoded;
        QwError error;
        size_t count;
        size_t first;
        size_t index;
        QwPdfLexer lexer;
        uint8_t *saved_data;
        size_t saved_size;

        if (object == NULL || object->kind != QW_PDF_STREAM) {
            continue;
        }
        type = qw_pdf_stream_dict_get(document, object, "Type");
        if (qw_pdf_obj_name(document, type) == NULL ||
            strcmp(qw_pdf_obj_name(document, type), "ObjStm") != 0) {
            continue;
        }
        count = (size_t)qw_pdf_obj_int(
            document, qw_pdf_stream_dict_get(document, object, "N"), 0);
        first = (size_t)qw_pdf_obj_int(
            document, qw_pdf_stream_dict_get(document, object, "First"), 0);
        if (count == 0 || first >= 0x7FFFFFFFu) {
            continue;
        }
        qw_error_clear(&error);
        qw_buffer_init(&decoded);
        if (qw_pdf_stream_decode(document, object, &decoded, &error) !=
            QW_STATUS_OK) {
            qw_buffer_free(&decoded);
            continue;
        }
        /* Object stream bodies are addressed inside the decoded buffer, so the
         * lexer has to see that buffer while they are parsed. */
        saved_data = document->data;
        saved_size = document->size;
        document->data = decoded.data;
        document->size = decoded.size;
        lexer.document = document;
        lexer.position = 0;
        lexer.depth = 0;
        {
            QwPdfLexer header;
            header.document = document;
            header.position = 0;
            header.depth = 0;
            for (index = 0; index < count; index++) {
                long long number = 0;
                long long offset = 0;
                qw_pdf_skip_whitespace(&header);
                if (!qw_pdf_parse_integer(&header, &number)) {
                    break;
                }
                qw_pdf_skip_whitespace(&header);
                if (!qw_pdf_parse_integer(&header, &offset)) {
                    break;
                }
                if (number < 0 || offset < 0) {
                    break;
                }
                {
                    size_t object_number = (size_t)number;
                    size_t object_offset = first + (size_t)offset;
                    QwPdfObj *value;
                    if (object_offset >= decoded.size) {
                        continue;
                    }
                    lexer.position = object_offset;
                    value = qw_pdf_parse_value(&lexer, 0);
                    if (value != NULL &&
                        qw_pdf_ensure_objects(document, object_number) ==
                            QW_STATUS_OK) {
                        if (object_number >= document->xref_capacity) {
                            qw_pdf_ensure_xref(document, object_number);
                        }
                        value->object_number = number;
                        value->generation = 0;
                        if (!qw_pdf_crypt_decrypt_tree(document, value, number,
                                                       0)) {
                            break;
                        }
                        if (document->objects[object_number] == NULL) {
                            document->objects[object_number] = value;
                            if (object_number < document->xref_capacity) {
                                document->xref[object_number].type = 2;
                            }
                        }
                    }
                }
            }
        }
        document->data = saved_data;
        document->size = saved_size;
        qw_buffer_free(&decoded);
    }
    return QW_STATUS_OK;
}

static int qw_pdf_load_all_object_streams(QwPdfDocument *document) {
    size_t i;
    for (i = 0; i < document->xref_capacity; i++) {
        QwPdfObj *object;
        QwPdfObj *type;
        if (document->xref[i].type != 1 || document->xref[i].offset == 0) {
            continue;
        }
        (void)qw_pdf_ensure_object(document, i);
        object = document->objects[i];
        if (object == NULL || object->kind != QW_PDF_STREAM) {
            continue;
        }
        type = qw_pdf_stream_dict_get(document, object, "Type");
        if (qw_pdf_obj_name(document, type) != NULL &&
            strcmp(qw_pdf_obj_name(document, type), "ObjStm") == 0) {
            (void)qw_pdf_load_one_object_stream(document, i);
        }
    }
    return QW_STATUS_OK;
}

static int qw_pdf_load_one_object_stream(QwPdfDocument *document,
                                         size_t stream_number) {
    QwPdfObj *object;
    QwPdfObj *type;
    QwBuffer decoded;
    QwError error;
    size_t count;
    size_t first;
    size_t index;
    QwPdfLexer lexer;
    uint8_t *saved_data;
    size_t saved_size;

    if (stream_number >= document->xref_capacity) {
        return QW_STATUS_ERR_FORMAT;
    }
    if (document->objects[stream_number] == NULL &&
        document->xref[stream_number].type == 1) {
        (void)qw_pdf_parse_indirect(document,
                                    document->xref[stream_number].offset);
    }
    if (document->xref[stream_number].loaded) {
        return QW_STATUS_OK;
    }
    object = document->objects[stream_number];
    if (object == NULL || object->kind != QW_PDF_STREAM) {
        return QW_STATUS_ERR_FORMAT;
    }
    type = qw_pdf_stream_dict_get(document, object, "Type");
    if (qw_pdf_obj_name(document, type) == NULL ||
        strcmp(qw_pdf_obj_name(document, type), "ObjStm") != 0) {
        return QW_STATUS_ERR_FORMAT;
    }
    count = (size_t)qw_pdf_obj_int(
        document, qw_pdf_stream_dict_get(document, object, "N"), 0);
    first = (size_t)qw_pdf_obj_int(
        document, qw_pdf_stream_dict_get(document, object, "First"), 0);
    if (count == 0 || first >= 0x7FFFFFFFu) {
        document->xref[stream_number].loaded = 1;
        return QW_STATUS_OK;
    }
    qw_error_clear(&error);
    qw_buffer_init(&decoded);
    if (qw_pdf_stream_decode(document, object, &decoded, &error) !=
        QW_STATUS_OK) {
        qw_buffer_free(&decoded);
        return QW_STATUS_ERR_FORMAT;
    }
    saved_data = document->data;
    saved_size = document->size;
    document->data = decoded.data;
    document->size = decoded.size;
    lexer.document = document;
    lexer.position = 0;
    lexer.depth = 0;
    {
        QwPdfLexer header;
        header.document = document;
        header.position = 0;
        header.depth = 0;
        for (index = 0; index < count; index++) {
            long long number = 0;
            long long offset = 0;
            qw_pdf_skip_whitespace(&header);
            if (!qw_pdf_parse_integer(&header, &number)) {
                break;
            }
            qw_pdf_skip_whitespace(&header);
            if (!qw_pdf_parse_integer(&header, &offset)) {
                break;
            }
            if (number < 0 || offset < 0) {
                break;
            }
            {
                size_t object_number = (size_t)number;
                size_t object_offset = first + (size_t)offset;
                QwPdfObj *value;
                if (object_offset >= decoded.size) {
                    continue;
                }
                lexer.position = object_offset;
                value = qw_pdf_parse_value(&lexer, 0);
                if (value != NULL &&
                    qw_pdf_ensure_objects(document, object_number) ==
                        QW_STATUS_OK) {
                    if (object_number >= document->xref_capacity) {
                        (void)qw_pdf_ensure_xref(document, object_number);
                    }
                    value->object_number = number;
                    value->generation = 0;
                    if (!qw_pdf_crypt_decrypt_tree(document, value, number,
                                                   0)) {
                        break;
                    }
                    if (document->objects[object_number] == NULL) {
                        document->objects[object_number] = value;
                        if (object_number < document->xref_capacity) {
                            document->xref[object_number].type = 2;
                            document->xref[object_number].stream =
                                stream_number;
                            document->xref[object_number].index = index;
                        }
                    }
                }
            }
        }
    }
    document->data = saved_data;
    document->size = saved_size;
    qw_buffer_free(&decoded);
    document->xref[stream_number].loaded = 1;
    return QW_STATUS_OK;
}

int qw_pdf_open_ex(QwSource *source, const QwLimits *limits, int repair_level,
                   const char *password, int allow_locked, QwArena *arena,
                   QwPdfDocument **out_document, QwReport *report) {
    QwPdfDocument *document;
    QwBuffer buffer;
    QwError error;
    size_t startxref;
    int status;

    if (source == NULL || arena == NULL || out_document == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    *out_document = NULL;
    qw_error_clear(&error);
    document = (QwPdfDocument *)qw_arena_zalloc(arena, sizeof(QwPdfDocument),
                                                sizeof(void *));
    if (document == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    document->arena = arena;
    document->repair_level = repair_level;
    document->report = report;
    if (limits != NULL) {
        document->limits = *limits;
    } else {
        qw_limits_init(&document->limits);
    }
    qw_limits_apply_defaults(&document->limits);

    qw_buffer_init(&buffer);
    status = qw_source_read_all(source, &buffer, &document->limits, &error);
    if (status != QW_STATUS_OK) {
        qw_buffer_free(&buffer);
        if (report != NULL) {
            qw_report_set_error(report, &error);
        }
        return status;
    }
    document->data = (uint8_t *)qw_arena_alloc(arena, buffer.size ? buffer.size : 1u, 1);
    if (document->data == NULL) {
        qw_buffer_free(&buffer);
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    if (buffer.size > 0) {
        memcpy(document->data, buffer.data, buffer.size);
    }
    document->size = buffer.size;
    qw_buffer_free(&buffer);
    if (document->size < 8u ||
        memcmp(document->data, "%PDF-", 5u) != 0) {
        qw_error_set(&error, QW_STATUS_ERR_FORMAT, "pdf/header",
                     "the input does not start with a PDF header");
        if (report != NULL) {
            qw_report_set_error(report, &error);
        }
        return QW_STATUS_ERR_FORMAT;
    }

    startxref = qw_pdf_find_startxref(document);
    status = QW_STATUS_ERR_FORMAT;
    if (startxref == 0 || startxref >= document->size) {
        startxref = (size_t)-1;
    }
    if (startxref != (size_t)-1) {
        status = qw_pdf_load_xref_chain(document, startxref);
    }
    if (status != QW_STATUS_OK) {
        if (repair_level < QW_REPAIR_R1) {
            qw_error_set(&error, QW_STATUS_ERR_FORMAT, "pdf/xref",
                         "the cross-reference table is missing or damaged");
            qw_error_set_remediation(
                &error, "read with repair level R1 to rebuild the xref table");
            if (report != NULL) {
                qw_report_set_error(report, &error);
            }
            return QW_STATUS_ERR_FORMAT;
        }
        if (qw_pdf_scan_objects(document) != QW_STATUS_OK) {
            qw_error_set(&error, QW_STATUS_ERR_FORMAT, "pdf/objects",
                         "no PDF objects could be recovered");
            if (report != NULL) {
                qw_report_set_error(report, &error);
            }
            return QW_STATUS_ERR_FORMAT;
        }
        if (report != NULL) {
            char detail[96];
            snprintf(detail, sizeof(detail),
                     "rebuilt the xref table by scanning %llu object(s)",
                     (unsigned long long)document->repaired_objects);
            qw_report_add_warning(report, "pdf/xref_rebuilt", detail, NULL);
            qw_report_add_repair_action(report, QW_REPAIR_R1,
                                        QW_DAMAGE_STRUCTURE,
                                        "pdf/rebuild_xref", detail, 0.9, 1);
        }
        if (document->trailer == NULL) {
            QwPdfObj *root = NULL;
            size_t i;
            for (i = 0; i < document->object_capacity; i++) {
                QwPdfObj *object = document->objects[i];
                QwPdfObj *type;
                if (object == NULL || object->kind != QW_PDF_DICT) {
                    continue;
                }
                type = qw_pdf_dict_get(document, object, "Type");
                if (qw_pdf_obj_name(document, type) != NULL &&
                    strcmp(qw_pdf_obj_name(document, type), "Catalog") == 0) {
                    root = object;
                    break;
                }
            }
            document->root = root;
        }
    }

    if (document->trailer != NULL) {
        QwPdfObj *encrypt =
            qw_pdf_dict_get(document, document->trailer, "Encrypt");
        if (encrypt != NULL) {
            size_t i;
            status = qw_pdf_crypt_setup(document, encrypt, document->trailer,
                                        password, &error, report);
            if (status != QW_STATUS_OK) {
                if (!(allow_locked && status == QW_STATUS_ERR_SECURITY)) {
                    if (report != NULL) {
                        qw_report_set_error(report, &error);
                    }
                    return status;
                }
                document->encrypted = 1;
            } else {
                document->encrypted = 1;
                for (i = 0; i < document->object_capacity; i++) {
                    if (document->objects[i] != NULL &&
                        !qw_pdf_crypt_decrypt_tree(
                            document, document->objects[i], (long long)i,
                            document->objects[i]->generation)) {
                        qw_error_set(&error, QW_STATUS_ERR_SECURITY,
                                     "pdf/decrypt",
                                     "an object could not be decrypted");
                        if (report != NULL) {
                            qw_report_set_error(report, &error);
                        }
                        return QW_STATUS_ERR_SECURITY;
                    }
                }
            }
        }
    }
    if (document->trailer != NULL) {
        QwPdfObj *root =
            qw_pdf_dict_get(document, document->trailer, "Root");
        if (document->root == NULL && root != NULL) {
            document->root = root;
        }
        document->info = qw_pdf_dict_get(document, document->trailer, "Info");
        if (qw_pdf_dict_get(document, document->trailer, "Encrypt") != NULL) {
            document->encrypted = 1;
        }
        if (document->root == NULL) {
            /* Some producers omit compressed objects from the xref stream.
             * Discover them by loading the object streams, then retry. */
            (void)qw_pdf_load_all_object_streams(document);
            document->root =
                qw_pdf_dict_get(document, document->trailer, "Root");
        }
    }
    if (document->root == NULL && repair_level >= QW_REPAIR_R3 &&
        qw_pdf_rebuild_page_tree(document)) {
        *out_document = document;
        return QW_STATUS_OK;
    }
    if (document->root == NULL) {
        qw_error_set(&error, QW_STATUS_ERR_FORMAT, "pdf/root",
                     "the document catalog could not be found");
        if (report != NULL) {
            qw_report_set_error(report, &error);
        }
        return QW_STATUS_ERR_FORMAT;
    }
    status = qw_pdf_collect_pages(
        document, qw_pdf_dict_get(document, document->root, "Pages"), NULL,
        NULL, NULL, 0, 0);
    if (status != QW_STATUS_OK) {
        size_t page_index;
        for (page_index = 0; page_index < document->page_count; page_index++) {
            qw_buffer_free(&document->pages[page_index].content);
        }
        document->page_count = 0;
        if (report != NULL) {
            qw_error_set(&error, (QwStatus)status, "pdf/pages",
                         "the page tree could not be read");
            qw_report_set_error(report, &error);
        }
        return status;
    }
    if (document->page_count == 0 && repair_level >= QW_REPAIR_R2) {
        if (report != NULL) {
            qw_report_add_warning(report, "pdf/no_pages",
                                  "no pages were recovered from the page tree",
                                  NULL);
        }
        if (repair_level >= QW_REPAIR_R3) {
            size_t object_index;
            for (object_index = 0; object_index < document->xref_capacity;
                 object_index++) {
                if (document->xref[object_index].type == 1 &&
                    document->xref[object_index].offset > 0) {
                    (void)qw_pdf_ensure_object(document, object_index);
                }
            }
            (void)qw_pdf_load_object_streams(document);
            qw_pdf_rebuild_page_tree(document);
        }
    }
    *out_document = document;
    return QW_STATUS_OK;
}

void qw_pdf_close(QwPdfDocument *document) {
    size_t i;
    if (document == NULL) {
        return;
    }
    for (i = 0; i < document->page_count; i++) {
        qw_buffer_free(&document->pages[i].content);
    }
    document->page_count = 0;
}

size_t qw_pdf_page_count(const QwPdfDocument *document) {
    return document == NULL ? 0 : document->page_count;
}

const QwPdfPage *qw_pdf_page(const QwPdfDocument *document, size_t index) {
    if (document == NULL || index >= document->page_count) {
        return NULL;
    }
    return &document->pages[index];
}

int qw_pdf_is_encrypted(const QwPdfDocument *document) {
    return document != NULL && document->encrypted;
}

QwPdfObj *qw_pdf_info(QwPdfDocument *document) {
    return document == NULL ? NULL : document->info;
}

int qw_pdf_open(QwSource *source, const QwLimits *limits, int repair_level,
                const char *password, QwArena *arena,
                QwPdfDocument **out_document, QwReport *report) {
    return qw_pdf_open_ex(source, limits, repair_level, password, 0, arena,
                          out_document, report);
}
