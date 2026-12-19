/*
 * T10 marked-content / /ActualText scanner.
 *
 * T07 skips BDC/BMC/EMC.  T10 re-reads each K1 scope's decoded content bytes
 * with the package's own content-stream tokenizer (pdf_text.c) to find the
 * byte span of every marked-content sequence and its /ActualText property
 * (inline property dictionary or /Properties named list).  The spans are
 * matched against K1 source offsets by the layout refinement, so no T07
 * interpreter change is needed and the original source byte intervals stay
 * authoritative.
 *
 * /ActualText text strings: ASCII or UTF-16BE with a BOM (including surrogate
 * pairs).  Non-ASCII PDFDocEncoding is not decoded and is reported as
 * invalid rather than guessed; an invalid /ActualText never becomes text.
 */

#include "pdf_complex_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pdf_text_private.h"

#define QW_COMPLEX_MAX_ACTUAL_SCALARS 4096u
#define QW_COMPLEX_MAX_SPANS 4096u
#define QW_COMPLEX_MAX_MC_DEPTH 64u
#define QW_COMPLEX_MAX_OBJECT_DEPTH 16

typedef struct ComplexScalarBuf {
    uint32_t *items;
    uint32_t count;
    uint32_t capacity;
} ComplexScalarBuf;

static int complex_scalar_push(QwArena *arena, ComplexScalarBuf *buf,
                               uint32_t scalar) {
    if (buf->count >= QW_COMPLEX_MAX_ACTUAL_SCALARS) {
        return 0;
    }
    if (buf->count == buf->capacity) {
        uint32_t next = buf->capacity != 0u ? buf->capacity * 2u : 8u;
        uint32_t *grown = (uint32_t *)qw_arena_alloc(
            arena, (size_t)next * sizeof(uint32_t), sizeof(uint32_t));
        if (grown == NULL) {
            return 0;
        }
        if (buf->items != NULL && buf->count > 0u) {
            memcpy(grown, buf->items, (size_t)buf->count * sizeof(uint32_t));
        }
        buf->items = grown;
        buf->capacity = next;
    }
    buf->items[buf->count++] = scalar;
    return 1;
}

int qw_pdf_complex_decode_text(const uint8_t *bytes, size_t size,
                               QwArena *arena, uint32_t **out_scalars,
                               uint32_t *out_count) {
    ComplexScalarBuf buf;
    size_t index;
    *out_scalars = NULL;
    *out_count = 0u;
    if (bytes == NULL || size == 0u || arena == NULL) {
        return 0;
    }
    memset(&buf, 0, sizeof(buf));
    if (size >= 2u && bytes[0] == 0xFEu && bytes[1] == 0xFFu) {
        /* UTF-16BE with a BOM; surrogate pairs are combined, unpaired or
         * truncated surrogates and U+0000 invalidate the whole string. */
        index = 2u;
        while (index < size) {
            uint32_t unit;
            uint32_t scalar;
            if (index + 1u >= size) {
                return 0;
            }
            unit = ((uint32_t)bytes[index] << 8) | (uint32_t)bytes[index + 1u];
            index += 2u;
            if (unit >= 0xD800u && unit <= 0xDBFFu) {
                uint32_t low;
                if (index + 1u >= size) {
                    return 0;
                }
                low = ((uint32_t)bytes[index] << 8) |
                      (uint32_t)bytes[index + 1u];
                index += 2u;
                if (low < 0xDC00u || low > 0xDFFFu) {
                    return 0;
                }
                scalar = 0x10000u + ((unit - 0xD800u) << 10) +
                         (low - 0xDC00u);
            } else if (unit >= 0xDC00u && unit <= 0xDFFFu) {
                return 0;
            } else {
                scalar = unit;
            }
            if (scalar == 0u || !complex_scalar_push(arena, &buf, scalar)) {
                return 0;
            }
        }
    } else {
        /* ASCII subset of PDFDocEncoding; any byte >= 0x80 (including the
         * special PDFDocEncoding range) is rejected instead of guessed. */
        for (index = 0u; index < size; ++index) {
            if (bytes[index] == 0u || bytes[index] >= 0x80u) {
                return 0;
            }
            if (!complex_scalar_push(arena, &buf, (uint32_t)bytes[index])) {
                return 0;
            }
        }
    }
    if (buf.count == 0u) {
        return 0;
    }
    *out_scalars = buf.items;
    *out_count = buf.count;
    return 1;
}

/* --------------------------------------------------------------- scanner --- */

typedef struct ComplexOperand {
    int kind; /* 0 other, 1 name, 2 dict with /ActualText state */
    const char *name;
    uint32_t actual_state;
    uint32_t *scalars;
    uint32_t scalar_count;
} ComplexOperand;

typedef struct ComplexMcEntry {
    uint64_t start;
    uint32_t depth;
    uint32_t state;
    uint32_t *scalars;
    uint32_t scalar_count;
    const char *tag;
} ComplexMcEntry;

typedef struct ComplexSpanBuf {
    QwComplexSpan *items;
    size_t count;
    size_t capacity;
} ComplexSpanBuf;

static void complex_push_operand(ComplexOperand *operands, size_t *count,
                                 const ComplexOperand *operand) {
    if (*count >= 4u) {
        memmove(&operands[0], &operands[1], 3u * sizeof(ComplexOperand));
        *count = 3u;
    }
    operands[(*count)++] = *operand;
}

static int complex_span_push(QwArena *arena, ComplexSpanBuf *buf,
                             const QwComplexSpan *span) {
    if (buf->count >= QW_COMPLEX_MAX_SPANS) {
        return 0;
    }
    if (buf->count == buf->capacity) {
        size_t next = buf->capacity != 0u ? buf->capacity * 2u : 16u;
        QwComplexSpan *grown = (QwComplexSpan *)qw_arena_alloc(
            arena, next * sizeof(QwComplexSpan), sizeof(void *));
        if (grown == NULL) {
            return 0;
        }
        if (buf->items != NULL && buf->count > 0u) {
            memcpy(grown, buf->items, buf->count * sizeof(QwComplexSpan));
        }
        buf->items = grown;
        buf->capacity = next;
    }
    buf->items[buf->count++] = *span;
    return 1;
}

static int complex_skip_object(QwPdfContentLexer *lexer, int depth) {
    uint8_t c;
    if (depth > QW_COMPLEX_MAX_OBJECT_DEPTH) {
        return 0;
    }
    qw_pdf_skip_space(lexer);
    if (lexer->position >= lexer->size) {
        return 0;
    }
    c = lexer->data[lexer->position];
    if (c == '(') {
        uint8_t *decoded = NULL;
        size_t decoded_size = 0u;
        return qw_pdf_read_literal(lexer, &decoded, &decoded_size);
    }
    if (c == '<') {
        if (lexer->position + 1u < lexer->size &&
            lexer->data[lexer->position + 1u] == '<') {
            lexer->position += 2u;
            for (;;) {
                qw_pdf_skip_space(lexer);
                if (lexer->position >= lexer->size) {
                    return 0;
                }
                if (lexer->data[lexer->position] == '>' &&
                    lexer->position + 1u < lexer->size &&
                    lexer->data[lexer->position + 1u] == '>') {
                    lexer->position += 2u;
                    return 1;
                }
                if (!complex_skip_object(lexer, depth + 1)) {
                    return 0;
                }
                if (!complex_skip_object(lexer, depth + 1)) {
                    return 0;
                }
            }
        }
        {
            uint8_t *decoded = NULL;
            size_t decoded_size = 0u;
            return qw_pdf_read_hex(lexer, &decoded, &decoded_size);
        }
    }
    if (c == '[') {
        lexer->position++;
        for (;;) {
            qw_pdf_skip_space(lexer);
            if (lexer->position >= lexer->size) {
                return 0;
            }
            if (lexer->data[lexer->position] == ']') {
                lexer->position++;
                return 1;
            }
            if (!complex_skip_object(lexer, depth + 1)) {
                return 0;
            }
        }
    }
    if (c == '/') {
        (void)qw_pdf_read_name(lexer);
        return 1;
    }
    if (c == '+' || c == '-' || c == '.' || (c >= '0' && c <= '9')) {
        double number = 0.0;
        if (qw_pdf_read_number(lexer, &number)) {
            return 1;
        }
    }
    {
        char token[32];
        if (qw_pdf_read_token_text(lexer, token, sizeof(token))) {
            return 1;
        }
    }
    lexer->position++; /* stray delimiter: tolerate and move on */
    return 1;
}

/* Parses a property dictionary and captures /ActualText.  out_state is
 * 0 = absent, 1 = valid string, 2 = present but invalid. */
static int complex_parse_props_dict(QwPdfContentLexer *lexer, QwArena *arena,
                                    uint32_t *out_state, uint32_t **out_scalars,
                                    uint32_t *out_count) {
    *out_state = 0u;
    *out_scalars = NULL;
    *out_count = 0u;
    if (lexer->position + 1u >= lexer->size ||
        lexer->data[lexer->position] != '<' ||
        lexer->data[lexer->position + 1u] != '<') {
        return 0;
    }
    lexer->position += 2u;
    for (;;) {
        const char *key;
        qw_pdf_skip_space(lexer);
        if (lexer->position >= lexer->size) {
            return 0;
        }
        if (lexer->data[lexer->position] == '>' &&
            lexer->position + 1u < lexer->size &&
            lexer->data[lexer->position + 1u] == '>') {
            lexer->position += 2u;
            return 1;
        }
        if (lexer->data[lexer->position] != '/') {
            if (!complex_skip_object(lexer, 0)) {
                return 0;
            }
            continue;
        }
        key = qw_pdf_read_name(lexer);
        if (key == NULL) {
            return 0;
        }
        qw_pdf_skip_space(lexer);
        if (lexer->position >= lexer->size) {
            return 0;
        }
        if (strcmp(key, "ActualText") == 0) {
            uint8_t c = lexer->data[lexer->position];
            if (c == '(' ||
                (c == '<' &&
                 !(lexer->position + 1u < lexer->size &&
                   lexer->data[lexer->position + 1u] == '<'))) {
                uint8_t *raw = NULL;
                size_t raw_size = 0u;
                int ok = c == '('
                             ? qw_pdf_read_literal(lexer, &raw, &raw_size)
                             : qw_pdf_read_hex(lexer, &raw, &raw_size);
                if (!ok) {
                    return 0;
                }
                if (qw_pdf_complex_decode_text(raw, raw_size, arena,
                                               out_scalars, out_count)) {
                    *out_state = 1u;
                } else {
                    *out_state = 2u;
                    *out_scalars = NULL;
                    *out_count = 0u;
                }
                continue;
            }
            /* /ActualText present but not a text string: invalid, never
             * guessed from another value. */
            if (!complex_skip_object(lexer, 0)) {
                return 0;
            }
            *out_state = 2u;
            *out_scalars = NULL;
            *out_count = 0u;
            continue;
        }
        if (!complex_skip_object(lexer, 0)) {
            return 0;
        }
    }
}

static void complex_skip_inline_image(QwPdfContentLexer *lexer) {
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
        if (data[pos] == 'E' && data[pos + 1u] == 'I' &&
            (pos == 0u || qw_pdf_is_space(data[pos - 1u])) &&
            (pos + 2u >= size || qw_pdf_is_space(data[pos + 2u]))) {
            end = pos + 2u;
            break;
        }
        pos++;
    }
    lexer->position = end < size ? end : size;
}

/* Returns the /Resources object for the named-MC lookup of a scope: the Form
 * XObject's own /Resources when available, otherwise the parent scope's, with
 * the page resources at the root.  document/page may be NULL. */
static QwPdfObj *complex_scope_resources(QwArena *arena,
                                         QwPdfDocument *document,
                                         const QwPdfPage *page,
                                         const QwPdfLayoutSnapshot *base,
                                         uint32_t scope_index) {
    const QwPdfLayoutScope *scope;
    uint32_t guard = 0u;
    (void)arena;
    while (scope_index != QW_PDF_LAYOUT_NO_SCOPE && guard++ < 256u) {
        scope = qw_pdf_layout_scope(base, scope_index);
        if (scope == NULL) {
            return NULL;
        }
        if (scope->kind == QW_PDF_LAYOUT_SCOPE_FORM_XOBJECT && document != NULL &&
            scope->object_number > 0) {
            QwPdfRefValue ref;
            QwPdfObj *form;
            QwPdfObj *resources;
            memset(&ref, 0, sizeof(ref));
            ref.number = scope->object_number;
            ref.generation = scope->generation;
            {
                QwPdfObj stack_ref;
                memset(&stack_ref, 0, sizeof(stack_ref));
                stack_ref.kind = QW_PDF_REF;
                stack_ref.value.ref = ref;
                form = qw_pdf_resolve(document, &stack_ref);
            }
            if (form != NULL) {
                resources = qw_pdf_dict_get(document, form, "Resources");
                if (resources != NULL && resources->kind == QW_PDF_DICT) {
                    return resources;
                }
            }
        }
        if (scope->kind == QW_PDF_LAYOUT_SCOPE_PAGE_CONTENT) {
            return page != NULL && page->resources != NULL &&
                           page->resources->kind == QW_PDF_DICT
                       ? page->resources
                       : NULL;
        }
        scope_index = scope->parent;
    }
    return NULL;
}

static void complex_resolve_named_props(QwArena *arena, QwPdfDocument *document,
                                        const QwPdfPage *page,
                                        const QwPdfLayoutSnapshot *base,
                                        uint32_t scope_index,
                                        const char *name, uint32_t *out_state,
                                        uint32_t **out_scalars,
                                        uint32_t *out_count) {
    QwPdfObj *resources;
    QwPdfObj *properties;
    QwPdfObj *entry;
    QwPdfObj *value;
    *out_state = 0u;
    *out_scalars = NULL;
    *out_count = 0u;
    if (document == NULL || name == NULL) {
        return;
    }
    resources = complex_scope_resources(arena, document, page, base,
                                        scope_index);
    if (resources == NULL) {
        return;
    }
    properties = qw_pdf_dict_get(document, resources, "Properties");
    if (properties == NULL) {
        return;
    }
    entry = qw_pdf_dict_get(document, properties, name);
    if (entry == NULL) {
        return;
    }
    value = qw_pdf_dict_get(document, entry, "ActualText");
    if (value == NULL) {
        return;
    }
    value = qw_pdf_resolve(document, value);
    if (value != NULL && value->kind == QW_PDF_STRING) {
        if (qw_pdf_complex_decode_text(value->value.string.data,
                                       value->value.string.size, arena,
                                       out_scalars, out_count)) {
            *out_state = 1u;
        } else {
            *out_state = 2u;
            *out_scalars = NULL;
            *out_count = 0u;
        }
    } else {
        *out_state = 2u;
        *out_scalars = NULL;
        *out_count = 0u;
    }
}

static int complex_scan_scope(QwArena *arena, QwPdfDocument *document,
                              const QwPdfPage *page,
                              const QwPdfLayoutSnapshot *base,
                              uint32_t scope_index, QwReport *report,
                              ComplexSpanBuf *spans, int *failed,
                              QwError *error) {
    const uint8_t *data;
    size_t size = 0u;
    QwPdfContentLexer lexer;
    ComplexOperand operands[4];
    size_t operand_count = 0u;
    ComplexMcEntry stack[QW_COMPLEX_MAX_MC_DEPTH];
    size_t stack_depth = 0u;
    size_t guard = 0u;

    data = qw_pdf_layout_scope_content(base, scope_index, &size);
    if (data == NULL || size == 0u) {
        return 1;
    }
    memset(&lexer, 0, sizeof(lexer));
    lexer.data = data;
    lexer.size = size;
    lexer.position = 0u;
    lexer.arena = arena;
    while (lexer.position < lexer.size && guard++ < 4000000u) {
        uint8_t c;
        qw_pdf_skip_space(&lexer);
        if (lexer.position >= lexer.size) {
            break;
        }
        c = lexer.data[lexer.position];
        if (c == '(' ||
            (c == '<' && !(lexer.position + 1u < lexer.size &&
                           lexer.data[lexer.position + 1u] == '<'))) {
            uint8_t *decoded = NULL;
            size_t decoded_size = 0u;
            int ok = c == '('
                         ? qw_pdf_read_literal(&lexer, &decoded, &decoded_size)
                         : qw_pdf_read_hex(&lexer, &decoded, &decoded_size);
            if (!ok) {
                return 0;
            }
            {
                ComplexOperand operand;
                memset(&operand, 0, sizeof(operand));
                operand.kind = 0;
                complex_push_operand(operands, &operand_count, &operand);
            }
            continue;
        }
        if (c == '<' && lexer.position + 1u < lexer.size &&
            lexer.data[lexer.position + 1u] == '<') {
            ComplexOperand operand;
            memset(&operand, 0, sizeof(operand));
            operand.kind = 2;
            if (!complex_parse_props_dict(&lexer, arena, &operand.actual_state,
                                          &operand.scalars,
                                          &operand.scalar_count)) {
                return 0;
            }
            complex_push_operand(operands, &operand_count, &operand);
            continue;
        }
        if (c == '[') {
            if (!complex_skip_object(&lexer, 0)) {
                return 0;
            }
            {
                ComplexOperand operand;
                memset(&operand, 0, sizeof(operand));
                operand.kind = 0;
                complex_push_operand(operands, &operand_count, &operand);
            }
            continue;
        }
        if (c == '/') {
            ComplexOperand operand;
            const char *name = qw_pdf_read_name(&lexer);
            if (name == NULL) {
                return 0;
            }
            memset(&operand, 0, sizeof(operand));
            operand.kind = 1;
            operand.name = name;
            complex_push_operand(operands, &operand_count, &operand);
            continue;
        }
        if (c == '+' || c == '-' || c == '.' || (c >= '0' && c <= '9')) {
            double number = 0.0;
            if (!qw_pdf_read_number(&lexer, &number)) {
                lexer.position++;
                continue;
            }
            {
                ComplexOperand operand;
                memset(&operand, 0, sizeof(operand));
                operand.kind = 0;
                complex_push_operand(operands, &operand_count, &operand);
            }
            continue;
        }
        {
            char token[32];
            uint64_t op_start = (uint64_t)lexer.position;
            if (!qw_pdf_read_token_text(&lexer, token, sizeof(token))) {
                lexer.position++;
                continue;
            }
            if (strcmp(token, "BI") == 0) {
                complex_skip_inline_image(&lexer);
                operand_count = 0u;
                continue;
            }
            if (strcmp(token, "BDC") == 0 || strcmp(token, "BMC") == 0) {
                ComplexMcEntry entry;
                const char *tag = NULL;
                uint32_t state = 0u;
                uint32_t *scalars = NULL;
                uint32_t scalar_count = 0u;
                memset(&entry, 0, sizeof(entry));
                if (operand_count >= 2u &&
                    operands[operand_count - 2u].kind == 1) {
                    tag = operands[operand_count - 2u].name;
                } else if (operand_count >= 1u &&
                           operands[operand_count - 1u].kind == 1) {
                    tag = operands[operand_count - 1u].name;
                }
                if (strcmp(token, "BDC") == 0 && operand_count >= 1u) {
                    const ComplexOperand *props =
                        &operands[operand_count - 1u];
                    if (props->kind == 2) {
                        state = props->actual_state;
                        scalars = props->scalars;
                        scalar_count = props->scalar_count;
                    } else if (props->kind == 1) {
                        complex_resolve_named_props(
                            arena, document, page, base, scope_index,
                            props->name, &state, &scalars, &scalar_count);
                    }
                }
                if (state == 2u && report != NULL) {
                    char detail[160];
                    snprintf(detail, sizeof(detail),
                             "scope %u offset %llu tag %s", scope_index,
                             (unsigned long long)op_start,
                             tag != NULL ? tag : "(none)");
                    qw_report_add_warning(
                        report, QW_PDF_COMPLEX_WARN_ACTUAL_TEXT_INVALID,
                        "/ActualText is not a decodable text string; the "
                        "source mapping is kept and no text is guessed",
                        detail);
                }
                if (stack_depth >= QW_COMPLEX_MAX_MC_DEPTH) {
                    operand_count = 0u;
                    continue;
                }
                entry.start = op_start;
                entry.depth = (uint32_t)stack_depth;
                entry.state = state;
                entry.scalars = scalars;
                entry.scalar_count = scalar_count;
                entry.tag = tag;
                stack[stack_depth++] = entry;
                operand_count = 0u;
                continue;
            }
            if (strcmp(token, "EMC") == 0) {
                if (stack_depth > 0u) {
                    ComplexMcEntry entry = stack[--stack_depth];
                    if (entry.state == 1u) {
                        QwComplexSpan span;
                        memset(&span, 0, sizeof(span));
                        span.scope = scope_index;
                        span.start = entry.start;
                        span.end = op_start;
                        span.depth = entry.depth;
                        span.state = 1u;
                        span.scalars = entry.scalars;
                        span.scalar_count = entry.scalar_count;
                        span.tag = entry.tag;
                        if (!complex_span_push(arena, spans, &span)) {
                            *failed = 1;
                            return 0;
                        }
                    }
                }
                operand_count = 0u;
                continue;
            }
            operand_count = 0u;
        }
    }
    /* Unclosed marked-content sequences are tolerated: a valid /ActualText
     * applies up to the end of the scope content. */
    while (stack_depth > 0u) {
        ComplexMcEntry entry = stack[--stack_depth];
        if (entry.state == 1u) {
            QwComplexSpan span;
            memset(&span, 0, sizeof(span));
            span.scope = scope_index;
            span.start = entry.start;
            span.end = (uint64_t)size;
            span.depth = entry.depth;
            span.state = 1u;
            span.scalars = entry.scalars;
            span.scalar_count = entry.scalar_count;
            span.tag = entry.tag;
            if (!complex_span_push(arena, spans, &span)) {
                *failed = 1;
                return 0;
            }
        }
    }
    (void)error;
    return 1;
}

static int complex_span_cmp(const void *a, const void *b) {
    const QwComplexSpan *left = (const QwComplexSpan *)a;
    const QwComplexSpan *right = (const QwComplexSpan *)b;
    if (left->scope != right->scope) {
        return left->scope < right->scope ? -1 : 1;
    }
    if (left->start != right->start) {
        return left->start < right->start ? -1 : 1;
    }
    if (left->depth != right->depth) {
        return left->depth < right->depth ? -1 : 1;
    }
    return 0;
}

int qw_pdf_complex_scan_spans(QwArena *arena, QwPdfDocument *document,
                              const QwPdfPage *page,
                              const QwPdfLayoutSnapshot *base,
                              QwReport *report, QwComplexSpanList *out,
                              QwError *error) {
    QwPdfLayoutInfo info;
    ComplexSpanBuf spans;
    uint32_t scope;
    int failed = 0;

    memset(out, 0, sizeof(*out));
    memset(&spans, 0, sizeof(spans));
    if (arena == NULL || base == NULL || out == NULL) {
        return 0;
    }
    if (qw_pdf_layout_snapshot_info(base, &info) != QW_STATUS_OK) {
        return 0;
    }
    for (scope = 0u; scope < info.scope_count; ++scope) {
        if (!complex_scan_scope(arena, document, page, base, scope, report,
                                &spans, &failed, error)) {
            return 0;
        }
    }
    if (spans.count > 1u) {
        qsort(spans.items, spans.count, sizeof(QwComplexSpan),
              complex_span_cmp);
    }
    out->items = spans.items;
    out->count = spans.count;
    out->capacity = spans.capacity;

    /* Report /ActualText spans that cover no K1 source: K1 has no record to
     * attach them to (T14/structure tree can represent textless ActualText;
     * T10 does not synthesize sources or glyphs). */
    if (report != NULL && out->count > 0u && info.source_count > 0u) {
        size_t index;
        for (index = 0u; index < out->count; ++index) {
            const QwComplexSpan *span = &out->items[index];
            uint32_t source;
            int found = 0;
            for (source = 0u; source < info.source_count; ++source) {
                const QwPdfLayoutSourceChar *src =
                    qw_pdf_layout_source(base, source);
                if (src == NULL || src->scope != span->scope) {
                    continue;
                }
                if (src->offset >= span->start &&
                    src->offset + src->span <= span->end) {
                    found = 1;
                    break;
                }
            }
            if (!found) {
                char detail[160];
                snprintf(detail, sizeof(detail),
                         "scope %u offset %llu..%llu tag %s", span->scope,
                         (unsigned long long)span->start,
                         (unsigned long long)span->end,
                         span->tag != NULL ? span->tag : "(none)");
                qw_report_add_warning(
                    report, QW_PDF_COMPLEX_WARN_ACTUAL_TEXT_NO_SOURCE,
                    "/ActualText covers no painted text source; no cluster is "
                    "synthesized (textless marked content is left to T14)",
                    detail);
            }
        }
    }
    return 1;
}
