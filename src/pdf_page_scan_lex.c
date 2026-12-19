/*
 * T13 content-re-walk lexer: text-string decoding, content-token helpers,
 * inline image skipping and marked-content property parsing (including
 * /ActualText, /MCID and /OC). See pdf_page_scan_internal.h.
 */

#include "pdf_page_scan_internal.h"

#include <string.h>

#include "pdf_encoding.h"

/* --------------------------------------------------------- text strings --- */

static int scan_utf8_valid(const uint8_t *data, size_t size) {
    size_t i = 0u;
    while (i < size) {
        uint8_t c = data[i];
        uint32_t cp;
        size_t extra;
        if (c < 0x80u) {
            i++;
            continue;
        }
        if ((c & 0xE0u) == 0xC0u) {
            cp = c & 0x1Fu;
            extra = 1u;
            if (cp < 2u) return 0;
        } else if ((c & 0xF0u) == 0xE0u) {
            cp = c & 0x0Fu;
            extra = 2u;
        } else if ((c & 0xF8u) == 0xF0u) {
            cp = c & 0x07u;
            extra = 3u;
        } else {
            return 0;
        }
        if (i + extra >= size) {
            return 0;
        }
        {
            size_t k;
            for (k = 1u; k <= extra; ++k) {
                uint8_t t = data[i + k];
                if ((t & 0xC0u) != 0x80u) {
                    return 0;
                }
                cp = (cp << 6) | (uint32_t)(t & 0x3Fu);
            }
        }
        if ((extra == 2u && cp < 0x800u) || (extra == 3u && cp < 0x10000u) ||
            cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) {
            return 0;
        }
        i += extra + 1u;
    }
    return 1;
}

/* Decodes one PDF text string (already unescaped bytes): UTF-16BE with BOM,
 * UTF-8 with BOM, or PDFDocEncoding. Invalid UTF-16BE/UTF-8 is rejected rather
 * than replaced; *out_valid is 0 and NULL is returned. */
char *t13_decode_text(QwArena *arena, const uint8_t *data, size_t size,
                      int *out_valid) {
    QwBuffer buffer;
    char *copy;

    *out_valid = 0;
    if (size == 0u) {
        *out_valid = 1;
        return t13_arena_strdup(arena, "");
    }
    if (size >= 2u && data[0] == 0xFEu && data[1] == 0xFFu) {
        size_t position = 2u;
        if (((size - 2u) % 2u) != 0u) {
            return NULL;
        }
        while (position + 1u < size) {
            uint32_t unit = ((uint32_t)data[position] << 8) |
                            (uint32_t)data[position + 1u];
            position += 2u;
            if (unit >= 0xD800u && unit <= 0xDBFFu) {
                uint32_t low;
                if (position + 1u >= size) {
                    return NULL;
                }
                low = ((uint32_t)data[position] << 8) |
                      (uint32_t)data[position + 1u];
                if (low < 0xDC00u || low > 0xDFFFu) {
                    return NULL;
                }
                position += 2u;
            } else if (unit >= 0xDC00u && unit <= 0xDFFFu) {
                return NULL;
            }
        }
        qw_buffer_init(&buffer);
        if (qw_pdf_decode_pdfdoc(data, size, &buffer) != QW_STATUS_OK ||
            qw_buffer_terminate(&buffer) != QW_STATUS_OK) {
            qw_buffer_free(&buffer);
            return NULL;
        }
        copy = t13_arena_strdup(arena, (const char *)buffer.data);
        qw_buffer_free(&buffer);
        *out_valid = copy != NULL;
        return copy;
    }
    if (size >= 3u && data[0] == 0xEFu && data[1] == 0xBBu &&
        data[2] == 0xBFu) {
        if (!scan_utf8_valid(data + 3u, size - 3u)) {
            return NULL;
        }
        copy = (char *)qw_arena_alloc(arena, size - 3u + 1u, 1);
        if (copy == NULL) {
            return NULL;
        }
        memcpy(copy, data + 3u, size - 3u);
        copy[size - 3u] = '\0';
        *out_valid = 1;
        return copy;
    }
    qw_buffer_init(&buffer);
    if (qw_pdf_decode_pdfdoc(data, size, &buffer) != QW_STATUS_OK ||
        qw_buffer_terminate(&buffer) != QW_STATUS_OK) {
        qw_buffer_free(&buffer);
        return NULL;
    }
    copy = t13_arena_strdup(arena, (const char *)buffer.data);
    qw_buffer_free(&buffer);
    *out_valid = copy != NULL;
    return copy;
}

/* -------------------------------------------------------- content lexing --- */

void scan_skip_space(QwPdfContentLexer *lexer) {
    qw_pdf_skip_space(lexer);
}

int scan_skip_array(QwPdfContentLexer *lexer, int depth);

int scan_skip_dict(QwPdfContentLexer *lexer, int depth) {
    int nesting = 1;
    if (depth > 16) {
        return 0;
    }
    lexer->position += 2u; /* '<<' */
    while (lexer->position < lexer->size) {
        uint8_t c;
        scan_skip_space(lexer);
        if (lexer->position >= lexer->size) {
            return 0;
        }
        c = lexer->data[lexer->position];
        if (c == '<' && lexer->position + 1u < lexer->size &&
            lexer->data[lexer->position + 1u] == '<') {
            if (!scan_skip_dict(lexer, depth + 1)) {
                return 0;
            }
            nesting++;
            continue;
        }
        if (c == '>' && lexer->position + 1u < lexer->size &&
            lexer->data[lexer->position + 1u] == '>') {
            lexer->position += 2u;
            nesting--;
            if (nesting <= 0) {
                return 1;
            }
            continue;
        }
        if (c == '(') {
            uint8_t *raw = NULL;
            size_t size = 0u;
            if (!qw_pdf_read_literal(lexer, &raw, &size)) {
                return 0;
            }
            continue;
        }
        if (c == '<') {
            uint8_t *raw = NULL;
            size_t size = 0u;
            if (!qw_pdf_read_hex(lexer, &raw, &size)) {
                return 0;
            }
            continue;
        }
        if (c == '[') {
            if (!scan_skip_array(lexer, depth + 1)) {
                return 0;
            }
            continue;
        }
        lexer->position++;
    }
    return 0;
}

int scan_skip_array(QwPdfContentLexer *lexer, int depth) {
    int nesting = 1;
    if (depth > 16) {
        return 0;
    }
    lexer->position++; /* '[' */
    while (lexer->position < lexer->size) {
        uint8_t c;
        scan_skip_space(lexer);
        if (lexer->position >= lexer->size) {
            return 0;
        }
        c = lexer->data[lexer->position];
        if (c == ']') {
            lexer->position++;
            nesting--;
            if (nesting <= 0) {
                return 1;
            }
            continue;
        }
        if (c == '[') {
            if (!scan_skip_array(lexer, depth + 1)) {
                return 0;
            }
            nesting++;
            continue;
        }
        if (c == '<' && lexer->position + 1u < lexer->size &&
            lexer->data[lexer->position + 1u] == '<') {
            if (!scan_skip_dict(lexer, depth + 1)) {
                return 0;
            }
            continue;
        }
        if (c == '(') {
            uint8_t *raw = NULL;
            size_t size = 0u;
            if (!qw_pdf_read_literal(lexer, &raw, &size)) {
                return 0;
            }
            continue;
        }
        if (c == '<') {
            uint8_t *raw = NULL;
            size_t size = 0u;
            if (!qw_pdf_read_hex(lexer, &raw, &size)) {
                return 0;
            }
            continue;
        }
        lexer->position++;
    }
    return 0;
}

void scan_parse_array_items(T13ScanCtx *ctx, QwPdfContentLexer *lexer,
                                   T13Operand *out) {
    T13ArrayItem *items = NULL;
    size_t count = 0u;
    size_t capacity = 0u;
    int failed = 0;

    lexer->position++; /* '[' */
    while (lexer->position < lexer->size) {
        uint8_t c;
        scan_skip_space(lexer);
        if (lexer->position >= lexer->size) {
            break;
        }
        c = lexer->data[lexer->position];
        if (c == ']') {
            lexer->position++;
            break;
        }
        if (c == '(' ||
            (c == '<' && !(lexer->position + 1u < lexer->size &&
                           lexer->data[lexer->position + 1u] == '<'))) {
            size_t start = lexer->position;
            uint8_t *decoded = NULL;
            size_t decoded_size = 0u;
            T13ArrayItem item;
            int ok = c == '('
                         ? qw_pdf_read_literal(lexer, &decoded, &decoded_size)
                         : qw_pdf_read_hex(lexer, &decoded, &decoded_size);
            if (!ok) {
                break;
            }
            memset(&item, 0, sizeof(item));
            item.is_string = 1;
            item.raw_start = (uint64_t)start;
            item.raw_end = (uint64_t)lexer->position;
            items = (T13ArrayItem *)t13_arena_grow(
                ctx->arena, items, &capacity, sizeof(*items), count + 1u,
                &failed);
            if (failed) {
                break;
            }
            items[count++] = item;
            continue;
        }
        if (c == '+' || c == '-' || c == '.' || (c >= '0' && c <= '9')) {
            double number = 0.0;
            T13ArrayItem item;
            if (!qw_pdf_read_number(lexer, &number)) {
                lexer->position++;
                continue;
            }
            memset(&item, 0, sizeof(item));
            item.is_string = 0;
            item.number = number;
            items = (T13ArrayItem *)t13_arena_grow(
                ctx->arena, items, &capacity, sizeof(*items), count + 1u,
                &failed);
            if (failed) {
                break;
            }
            items[count++] = item;
            continue;
        }
        if (c == '[') {
            (void)scan_skip_array(lexer, 0);
            continue;
        }
        if (c == '<' && lexer->position + 1u < lexer->size &&
            lexer->data[lexer->position + 1u] == '<') {
            (void)scan_skip_dict(lexer, 0);
            continue;
        }
        if (c == '<') {
            uint8_t *raw = NULL;
            size_t size = 0u;
            (void)qw_pdf_read_hex(lexer, &raw, &size);
            continue;
        }
        if (c == '/') {
            (void)qw_pdf_read_name(lexer);
            continue;
        }
        {
            char token[32];
            if (!qw_pdf_read_token_text(lexer, token, sizeof(token))) {
                lexer->position++;
            }
        }
    }
    out->kind = T13_OP_ARRAY;
    out->items = items;
    out->item_count = count;
}

void scan_skip_inline_image(QwPdfContentLexer *lexer) {
    const uint8_t *data = lexer->data;
    size_t size = lexer->size;
    size_t pos = lexer->position;
    size_t end = size;
    while (pos + 1u < size) {
        if (data[pos] == 'I' && data[pos + 1u] == 'D' &&
            (pos == 0u || qw_pdf_is_space(data[pos - 1u])) &&
            (pos + 2u >= size || qw_pdf_is_space(data[pos + 2u]))) {
            pos += 2u;
            if (pos < size && data[pos] == '\r') {
                pos++;
                if (pos < size && data[pos] == '\n') {
                    pos++;
                }
            } else if (pos < size && qw_pdf_is_space(data[pos])) {
                pos++;
            }
            break;
        }
        pos++;
    }
    while (pos + 1u < size) {
        if (data[pos] == 'E' && data[pos + 1u] == 'I' && pos > 0u &&
            qw_pdf_is_space(data[pos - 1u]) &&
            (pos + 2u >= size || qw_pdf_is_space(data[pos + 2u]))) {
            end = pos + 2u;
            break;
        }
        pos++;
    }
    lexer->position = end < size ? end : size;
}

/* ------------------------------------------------------ property parsing --- */

QwPdfObj *scan_lookup_property(T13ScanCtx *ctx, const char *name) {
    QwPdfObj *properties;
    if (name == NULL || ctx->resources == NULL) {
        return NULL;
    }
    properties = qw_pdf_resolve(
        ctx->document, scan_dict_get(ctx->document, ctx->resources, "Properties"));
    if (properties == NULL || properties->kind != QW_PDF_DICT) {
        return NULL;
    }
    return qw_pdf_resolve(ctx->document,
                          qw_pdf_dict_get(ctx->document, properties, name));
}

static QwPdfObj *scan_make_ref(T13ScanCtx *ctx, long long number,
                               long long generation) {
    QwPdfObj *ref = qw_pdf_new_obj(ctx->arena, QW_PDF_REF);
    if (ref == NULL) {
        return NULL;
    }
    ref->value.ref.number = number;
    ref->value.ref.generation = generation;
    return qw_pdf_resolve(ctx->document, ref);
}

void scan_apply_oc_object(T13ScanCtx *ctx, QwPdfObj *oc,
                                 T13Props *props) {
    int visible;
    if (oc == NULL) {
        return;
    }
    visible = scan_oc_obj_visible(ctx, oc, 0);
    props->has_oc = 1;
    props->oc_off = visible ? 0 : 1;
}

void scan_parse_obj_props(T13ScanCtx *ctx, QwPdfObj *obj,
                                 T13Props *props) {
    QwPdfDocument *document = ctx->document;
    QwPdfObj *mc;
    QwPdfObj *actual;
    QwPdfObj *oc;
    int has_any_key = 0;

    obj = qw_pdf_resolve(document, obj);
    if (obj == NULL || (obj->kind != QW_PDF_DICT && obj->kind != QW_PDF_STREAM)) {
        return;
    }
    mc = qw_pdf_resolve(document, scan_dict_get(document, obj, "MCID"));
    if (mc != NULL && (mc->kind == QW_PDF_INT || mc->kind == QW_PDF_REAL)) {
        long long value = qw_pdf_obj_int(document, mc, -1);
        if (value >= 0 && value <= (long long)T13_MAX_MCID) {
            props->has_mcid = 1;
            props->mcid = (uint32_t)value;
        }
        has_any_key = 1;
    }
    actual = scan_dict_get(document, obj, "ActualText");
    if (actual != NULL) {
        QwPdfObj *resolved = qw_pdf_resolve(document, actual);
        has_any_key = 1;
        props->has_actual = 1;
        if (resolved != NULL && resolved->kind == QW_PDF_STRING) {
            props->actual_text = t13_decode_text(
                ctx->arena, resolved->value.string.data,
                resolved->value.string.size, &props->actual_valid);
        }
    }
    oc = scan_dict_get(document, obj, "OC");
    if (oc != NULL) {
        has_any_key = 1;
        scan_apply_oc_object(ctx, oc, props);
    }
    (void)has_any_key;
}

/* Parses an inline property dictionary slice that starts with '<<'. Only
 * /MCID, /ActualText and /OC are interpreted; every other entry is skipped. */
void scan_parse_inline_props(T13ScanCtx *ctx, const uint8_t *raw,
                                    size_t size, T13Props *props) {
    QwPdfContentLexer lexer;
    int depth = 0;

    if (raw == NULL || size < 4u) {
        return;
    }
    lexer.data = raw;
    lexer.size = size;
    lexer.position = 0u;
    lexer.arena = ctx->arena;
    scan_skip_space(&lexer);
    if (lexer.position + 1u >= size || raw[lexer.position] != '<' ||
        raw[lexer.position + 1u] != '<') {
        return;
    }
    lexer.position += 2u;
    depth = 1;
    while (lexer.position < lexer.size && depth > 0) {
        const char *key;
        uint8_t c;
        scan_skip_space(&lexer);
        if (lexer.position >= lexer.size) {
            break;
        }
        c = raw[lexer.position];
        if (c == '>' && lexer.position + 1u < size &&
            raw[lexer.position + 1u] == '>') {
            lexer.position += 2u;
            depth--;
            continue;
        }
        if (c == '<' && lexer.position + 1u < size &&
            raw[lexer.position + 1u] == '<') {
            (void)scan_skip_dict(&lexer, 0);
            continue;
        }
        if (c != '/') {
            lexer.position++;
            continue;
        }
        key = qw_pdf_read_name(&lexer);
        scan_skip_space(&lexer);
        if (lexer.position >= lexer.size) {
            break;
        }
        c = raw[lexer.position];
        if (key != NULL && strcmp(key, "MCID") == 0) {
            double number = 0.0;
            if (c == '+' || c == '-' || c == '.' || (c >= '0' && c <= '9')) {
                if (qw_pdf_read_number(&lexer, &number) && number >= 0.0 &&
                    number <= (double)T13_MAX_MCID) {
                    props->has_mcid = 1;
                    props->mcid = (uint32_t)number;
                }
            } else {
                /* Not a number: skip whatever follows. */
                if (c == '/') {
                    (void)qw_pdf_read_name(&lexer);
                } else if (c == '(' || c == '<') {
                    uint8_t *decoded = NULL;
                    size_t decoded_size = 0u;
                    if (c == '(') {
                        (void)qw_pdf_read_literal(&lexer, &decoded, &decoded_size);
                    } else if (lexer.position + 1u < lexer.size &&
                               raw[lexer.position + 1u] == '<') {
                        (void)scan_skip_dict(&lexer, 0);
                    } else {
                        (void)qw_pdf_read_hex(&lexer, &decoded, &decoded_size);
                    }
                }
            }
            continue;
        }
        if (key != NULL && strcmp(key, "ActualText") == 0) {
            props->has_actual = 1;
            if (c == '(' || (c == '<' && !(lexer.position + 1u < lexer.size &&
                                           raw[lexer.position + 1u] == '<'))) {
                uint8_t *decoded = NULL;
                size_t decoded_size = 0u;
                int ok = c == '(' ? qw_pdf_read_literal(&lexer, &decoded,
                                                        &decoded_size)
                                  : qw_pdf_read_hex(&lexer, &decoded,
                                                    &decoded_size);
                if (ok) {
                    props->actual_text = t13_decode_text(
                        ctx->arena, decoded, decoded_size,
                        &props->actual_valid);
                }
            } else if (c == '<') {
                (void)scan_skip_dict(&lexer, 0);
            } else if (c == '[') {
                (void)scan_skip_array(&lexer, 0);
            } else if (c == '/') {
                (void)qw_pdf_read_name(&lexer);
            } else if (c == '+' || c == '-' || c == '.' ||
                       (c >= '0' && c <= '9')) {
                double number = 0.0;
                (void)qw_pdf_read_number(&lexer, &number);
            } else {
                char token[32];
                (void)qw_pdf_read_token_text(&lexer, token, sizeof(token));
            }
            continue;
        }
        if (key != NULL && strcmp(key, "OC") == 0) {
            if (c == '/') {
                const char *name = qw_pdf_read_name(&lexer);
                QwPdfObj *oc = scan_lookup_property(ctx, name);
                if (oc != NULL) {
                    scan_apply_oc_object(ctx, oc, props);
                }
            } else if (c == '+' || c == '-' || c == '.' ||
                       (c >= '0' && c <= '9')) {
                double first = 0.0;
                if (qw_pdf_read_number(&lexer, &first)) {
                    size_t save = lexer.position;
                    double second = 0.0;
                    char token[32];
                    scan_skip_space(&lexer);
                    if (lexer.position < lexer.size &&
                        (raw[lexer.position] == '+' || raw[lexer.position] == '-' ||
                         raw[lexer.position] == '.' ||
                         (raw[lexer.position] >= '0' &&
                          raw[lexer.position] <= '9'))) {
                        if (qw_pdf_read_number(&lexer, &second)) {
                            scan_skip_space(&lexer);
                            if (qw_pdf_read_token_text(&lexer, token,
                                                       sizeof(token)) &&
                                strcmp(token, "R") == 0) {
                                QwPdfObj *oc = scan_make_ref(
                                    ctx, (long long)first, (long long)second);
                                if (oc != NULL) {
                                    scan_apply_oc_object(ctx, oc, props);
                                }
                                continue;
                            }
                        }
                    }
                    lexer.position = save;
                }
            } else if (c == '<' && lexer.position + 1u < lexer.size &&
                       raw[lexer.position + 1u] == '<') {
                (void)scan_skip_dict(&lexer, 0);
            } else if (c == '<') {
                uint8_t *decoded = NULL;
                size_t decoded_size = 0u;
                (void)qw_pdf_read_hex(&lexer, &decoded, &decoded_size);
            } else if (c == '(') {
                uint8_t *decoded = NULL;
                size_t decoded_size = 0u;
                (void)qw_pdf_read_literal(&lexer, &decoded, &decoded_size);
            }
            continue;
        }
        /* Skip a value we do not need. */
        if (c == '<' && lexer.position + 1u < lexer.size &&
            raw[lexer.position + 1u] == '<') {
            (void)scan_skip_dict(&lexer, 0);
        } else if (c == '<') {
            uint8_t *decoded = NULL;
            size_t decoded_size = 0u;
            (void)qw_pdf_read_hex(&lexer, &decoded, &decoded_size);
        } else if (c == '(') {
            uint8_t *decoded = NULL;
            size_t decoded_size = 0u;
            (void)qw_pdf_read_literal(&lexer, &decoded, &decoded_size);
        } else if (c == '[') {
            (void)scan_skip_array(&lexer, 0);
        } else if (c == '/') {
            (void)qw_pdf_read_name(&lexer);
        } else if (c == '+' || c == '-' || c == '.' || (c >= '0' && c <= '9')) {
            double number = 0.0;
            (void)qw_pdf_read_number(&lexer, &number);
        } else {
            char token[32];
            if (!qw_pdf_read_token_text(&lexer, token, sizeof(token))) {
                lexer.position++;
            }
        }
    }
}
