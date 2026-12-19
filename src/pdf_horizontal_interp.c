/*
 * T07 horizontal content interpreter: tokenizer, text-state operators and
 * Form XObject scopes for qw_pdf_layout_build_page().  Split from
 * pdf_horizontal_layout.c to keep each translation unit small; see
 * pdf_horizontal_layout.h for the contract.
 */

#include "pdf_horizontal_internal.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "pdf_string_source.h"
#include "pdf_text_private.h"

static QwPdfLayoutMatrix interp_identity(void) {
    QwPdfLayoutMatrix m;
    m.a = 1.0;
    m.b = 0.0;
    m.c = 0.0;
    m.d = 1.0;
    m.e = 0.0;
    m.f = 0.0;
    return m;
}

static QwPdfLayoutMatrix interp_concat(const QwPdfLayoutMatrix *first,
                                       const QwPdfLayoutMatrix *second) {
    QwPdfLayoutMatrix r;
    r.a = first->a * second->a + first->b * second->c;
    r.b = first->a * second->b + first->b * second->d;
    r.c = first->c * second->a + first->d * second->c;
    r.d = first->c * second->b + first->d * second->d;
    r.e = first->e * second->a + first->f * second->c + second->e;
    r.f = first->e * second->b + first->f * second->d + second->f;
    return r;
}

/* Pen position in page space: (Tm x CTM) applied to (0, rise). */
static QwPdfLayoutPoint interp_pen(const QwPdfTextState *state) {
    QwPdfLayoutMatrix c = interp_concat(&state->text_matrix, &state->ctm);
    QwPdfLayoutPoint p;
    p.x = c.c * state->rise + c.e;
    p.y = c.d * state->rise + c.f;
    return p;
}

static void interp_trace_line(QwPdfHorizontalContext *ctx, uint32_t op,
                              const QwPdfLayoutMatrix *before) {
    QwPdfTextTraceEvent event;
    if (ctx->trace == NULL) {
        return;
    }
    memset(&event, 0, sizeof(event));
    event.kind = QW_PDF_TEXT_TRACE_LINE;
    event.scope = ctx->scope;
    event.font = ctx->state.font != NULL
                     ? ((QwPdfHorizontalFont *)ctx->state.font)->k1_font
                     : QW_PDF_LAYOUT_NO_FONT;
    event.source = QW_PDF_LAYOUT_NO_INDEX;
    event.op = op;
    event.before = *before;
    event.after = ctx->state.text_matrix;
    event.ctm = ctx->state.ctm;
    event.rise = ctx->state.rise;
    event.origin = interp_pen(&ctx->state);
    qw_pdf_horizontal_trace(ctx, &event);
}

/* -------------------------------------------------------------- tokenizer */

typedef struct QwPdfLayoutString {
    const uint8_t *raw;
    size_t raw_size;
    uint64_t offset;
} QwPdfLayoutString;

typedef struct QwPdfLayoutArrayItem {
    int is_string;
    double number;
    QwPdfLayoutString string;
} QwPdfLayoutArrayItem;

typedef struct QwPdfLayoutOperand {
    int kind; /* 0 number, 1 name, 2 string, 3 array */
    double number;
    const char *name;
    QwPdfLayoutString string;
    QwPdfLayoutArrayItem *items;
    size_t item_count;
} QwPdfLayoutOperand;

static void layout_skip_dict(QwPdfContentLexer *lexer) {
    int depth = 0;
    while (lexer->position < lexer->size) {
        uint8_t c = lexer->data[lexer->position];
        if (c == '<' && lexer->position + 1u < lexer->size &&
            lexer->data[lexer->position + 1u] == '<') {
            depth++;
            lexer->position += 2u;
            continue;
        }
        if (c == '>' && lexer->position + 1u < lexer->size &&
            lexer->data[lexer->position + 1u] == '>') {
            depth--;
            lexer->position += 2u;
            if (depth <= 0) {
                break;
            }
            continue;
        }
        lexer->position++;
    }
}

static int layout_array_push(QwPdfHorizontalContext *ctx,
                             QwPdfLayoutArrayItem **items, size_t *count,
                             size_t *capacity,
                             const QwPdfLayoutArrayItem *item) {
    if (*count == *capacity) {
        size_t next = *capacity ? *capacity * 2u : 8u;
        QwPdfLayoutArrayItem *grown = (QwPdfLayoutArrayItem *)qw_arena_alloc(
            ctx->arena, next * sizeof(QwPdfLayoutArrayItem), sizeof(void *));
        if (grown == NULL) {
            qw_pdf_horizontal_fail(ctx, QW_STATUS_ERR_OUT_OF_MEMORY,
                                   QW_PDF_TEXT_ERROR_OUT_OF_MEMORY,
                                   "cannot grow a TJ array");
            return 0;
        }
        if (*items != NULL) {
            memcpy(grown, *items, *count * sizeof(QwPdfLayoutArrayItem));
        }
        *items = grown;
        *capacity = next;
    }
    (*items)[(*count)++] = *item;
    return 1;
}

static void layout_parse_array(QwPdfHorizontalContext *ctx,
                               QwPdfContentLexer *lexer,
                               QwPdfLayoutOperand *out) {
    QwPdfLayoutArrayItem *items = NULL;
    size_t count = 0u;
    size_t capacity = 0u;

    memset(out, 0, sizeof(*out));
    out->kind = 3;
    lexer->position++; /* '[' */
    while (lexer->position < lexer->size) {
        uint8_t c;
        qw_pdf_skip_space(lexer);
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
            QwPdfLayoutArrayItem item;
            int ok = c == '('
                         ? qw_pdf_read_literal(lexer, &decoded, &decoded_size)
                         : qw_pdf_read_hex(lexer, &decoded, &decoded_size);
            if (!ok) {
                break;
            }
            memset(&item, 0, sizeof(item));
            item.is_string = 1;
            item.string.raw = lexer->data + start;
            item.string.raw_size = lexer->position - start;
            item.string.offset = (uint64_t)start;
            if (!layout_array_push(ctx, &items, &count, &capacity, &item)) {
                break;
            }
            continue;
        }
        if (c == '+' || c == '-' || c == '.' || (c >= '0' && c <= '9')) {
            double number = 0.0;
            QwPdfLayoutArrayItem item;
            if (!qw_pdf_read_number(lexer, &number)) {
                lexer->position++;
                continue;
            }
            memset(&item, 0, sizeof(item));
            item.is_string = 0;
            item.number = number;
            if (!layout_array_push(ctx, &items, &count, &capacity, &item)) {
                break;
            }
            continue;
        }
        if (c == '<' && lexer->position + 1u < lexer->size &&
            lexer->data[lexer->position + 1u] == '<') {
            layout_skip_dict(lexer);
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
    out->items = items;
    out->item_count = count;
}

static void layout_skip_inline_image(QwPdfContentLexer *lexer) {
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

static QwPdfLayoutMatrix layout_matrix_from_operands(
    const QwPdfLayoutOperand *operands, size_t count, size_t first) {
    QwPdfLayoutMatrix m;
    m.a = operands[count - first].number;
    m.b = operands[count - first + 1u].number;
    m.c = operands[count - first + 2u].number;
    m.d = operands[count - first + 3u].number;
    m.e = operands[count - first + 4u].number;
    m.f = operands[count - first + 5u].number;
    return m;
}

/* ------------------------------------------------------------------ forms */

static void layout_handle_form(QwPdfHorizontalContext *ctx, const char *name) {
    QwPdfObj *xobjects;
    QwPdfObj *form;
    const char *subtype;
    QwPdfLayoutMatrix form_matrix;
    QwPdfObj *resources;
    QwPdfObj *matrix_object;
    QwBuffer decoded;
    QwError error;
    size_t content_size;
    uint8_t *content;
    QwPdfLayoutScopeDesc scope_desc;
    uint32_t new_scope = QW_PDF_LAYOUT_NO_SCOPE;
    QwPdfTextState saved_state;
    QwPdfObj *saved_resources = ctx->resources;
    uint32_t saved_scope = ctx->scope;
    uint32_t saved_depth = ctx->depth;
    QwPdfTextTraceEvent event;

    if (ctx->failed || name == NULL) {
        return;
    }
    xobjects = ctx->resources != NULL
                   ? qw_pdf_resolve(ctx->document,
                                    qw_pdf_dict_get(ctx->document,
                                                    ctx->resources,
                                                    "XObject"))
                   : NULL;
    if (xobjects == NULL || xobjects->kind != QW_PDF_DICT) {
        return;
    }
    form = qw_pdf_resolve(ctx->document,
                          qw_pdf_dict_get(ctx->document, xobjects, name));
    if (form == NULL || (form->kind != QW_PDF_DICT &&
                         form->kind != QW_PDF_STREAM)) {
        return;
    }
    subtype = qw_pdf_obj_name(
        ctx->document, qw_pdf_dict_get(ctx->document, form, "Subtype"));
    if (subtype == NULL || strcmp(subtype, "Form") != 0) {
        return; /* image XObjects do not contribute layout records */
    }
    if (ctx->depth >= QW_PDF_LAYOUT_DEFAULT_MAX_FORM_DEPTH) {
        qw_pdf_horizontal_warn(ctx, 0u, QW_PDF_TEXT_WARN_FORM_DEPTH,
                               "Form XObject nesting exceeds the K1 form "
                               "depth limit; the nested form was skipped",
                               name);
        return;
    }
    qw_buffer_init(&decoded);
    qw_error_clear(&error);
    if (qw_pdf_stream_decode(ctx->document, form, &decoded, &error) !=
        QW_STATUS_OK) {
        qw_buffer_free(&decoded);
        qw_pdf_horizontal_warn(ctx, 0u, QW_PDF_TEXT_WARN_FORM_DECODE,
                               "Form XObject content could not be decoded; "
                               "the form was skipped",
                               name);
        return;
    }
    content_size = decoded.size;
    content = (uint8_t *)qw_arena_alloc(ctx->arena,
                                        content_size > 0u ? content_size : 1u,
                                        1);
    if (content == NULL) {
        qw_buffer_free(&decoded);
        qw_pdf_horizontal_fail(ctx, QW_STATUS_ERR_OUT_OF_MEMORY,
                               QW_PDF_TEXT_ERROR_OUT_OF_MEMORY,
                               "cannot allocate Form XObject content");
        return;
    }
    if (content_size > 0u) {
        memcpy(content, decoded.data, content_size);
    }
    qw_buffer_free(&decoded);
    if (content_size == 0u) {
        content = NULL;
    }

    form_matrix = interp_identity();
    matrix_object = qw_pdf_resolve(
        ctx->document, qw_pdf_dict_get(ctx->document, form, "Matrix"));
    if (matrix_object != NULL && matrix_object->kind == QW_PDF_ARRAY &&
        matrix_object->value.array.count == 6u) {
        int index;
        for (index = 0; index < 6; ++index) {
            double value = qw_pdf_obj_number(
                ctx->document,
                qw_pdf_array_get(ctx->document, matrix_object,
                                 (size_t)index),
                index == 0 || index == 3 ? 1.0 : 0.0);
            switch (index) {
            case 0: form_matrix.a = value; break;
            case 1: form_matrix.b = value; break;
            case 2: form_matrix.c = value; break;
            case 3: form_matrix.d = value; break;
            case 4: form_matrix.e = value; break;
            default: form_matrix.f = value; break;
            }
        }
    }
    memset(&scope_desc, 0, sizeof(scope_desc));
    scope_desc.kind = QW_PDF_LAYOUT_SCOPE_FORM_XOBJECT;
    scope_desc.parent = ctx->scope;
    scope_desc.object_number = form->object_number;
    scope_desc.generation = form->generation;
    scope_desc.name = name;
    scope_desc.content = content;
    scope_desc.content_size = (uint64_t)content_size;
    scope_desc.form_matrix = form_matrix;
    qw_error_clear(&error);
    if (qw_pdf_layout_builder_add_scope(ctx->builder, &scope_desc, &new_scope,
                                        &error) != QW_STATUS_OK) {
        qw_pdf_horizontal_fail_error(ctx, error.status, &error);
        return;
    }
    resources = qw_pdf_resolve(
        ctx->document, qw_pdf_dict_get(ctx->document, form, "Resources"));
    if (resources == NULL) {
        resources = saved_resources; /* inherit the painting scope's resources */
    }
    saved_state = ctx->state;
    ctx->resources = resources;
    ctx->scope = new_scope;
    ctx->depth = saved_depth + 1u;
    ctx->state.ctm = saved_state.ctm;
    qw_pdf_text_state_concat_ctm(&ctx->state, &form_matrix);
    if (ctx->trace != NULL) {
        memset(&event, 0, sizeof(event));
        event.kind = QW_PDF_TEXT_TRACE_FORM_ENTER;
        event.scope = new_scope;
        event.font = QW_PDF_LAYOUT_NO_FONT;
        event.source = QW_PDF_LAYOUT_NO_INDEX;
        event.before = saved_state.ctm;
        event.after = ctx->state.ctm;
        event.ctm = ctx->state.ctm;
        event.rise = ctx->state.rise;
        event.origin = interp_pen(&ctx->state);
        qw_pdf_horizontal_trace(ctx, &event);
    }
    qw_pdf_horizontal_interpret(ctx, content, content_size);
    if (ctx->trace != NULL && !ctx->failed) {
        memset(&event, 0, sizeof(event));
        event.kind = QW_PDF_TEXT_TRACE_FORM_EXIT;
        event.scope = saved_scope;
        event.font = QW_PDF_LAYOUT_NO_FONT;
        event.source = QW_PDF_LAYOUT_NO_INDEX;
        event.before = ctx->state.ctm;
        event.after = saved_state.ctm;
        event.ctm = ctx->state.ctm;
        event.rise = ctx->state.rise;
        event.origin = interp_pen(&ctx->state);
        qw_pdf_horizontal_trace(ctx, &event);
    }
    ctx->state = saved_state;
    ctx->resources = saved_resources;
    ctx->scope = saved_scope;
    ctx->depth = saved_depth;
}

/* -------------------------------------------------------------- operators */

static void layout_dispatch(QwPdfHorizontalContext *ctx, const char *token,
                            const QwPdfLayoutOperand *operands,
                            size_t count) {
    if (ctx->failed) {
        return;
    }
    if (strcmp(token, "q") == 0) {
        if (ctx->stack_depth < 32u) {
            ctx->stack[ctx->stack_depth++] = ctx->state;
        } else {
            qw_pdf_horizontal_warn(ctx, 0u, QW_PDF_TEXT_WARN_STACK_OVERFLOW,
                                   "graphics state stack is full; q ignored",
                                   NULL);
        }
        return;
    }
    if (strcmp(token, "Q") == 0) {
        if (ctx->stack_depth > 0u) {
            ctx->state = ctx->stack[--ctx->stack_depth];
        }
        return;
    }
    if (strcmp(token, "cm") == 0 && count >= 6u) {
        QwPdfLayoutMatrix m = layout_matrix_from_operands(operands, count, 6u);
        qw_pdf_text_state_concat_ctm(&ctx->state, &m);
        return;
    }
    if (strcmp(token, "BT") == 0) {
        qw_pdf_text_state_begin_text(&ctx->state);
        return;
    }
    if (strcmp(token, "ET") == 0) {
        return;
    }
    if (strcmp(token, "Tf") == 0 && count >= 2u &&
        operands[count - 2u].kind == 1) {
        const char *name = operands[count - 2u].name;
        ctx->state.font_size = operands[count - 1u].number;
        ctx->state.font = qw_pdf_horizontal_font_lookup(ctx, name);
        return;
    }
    if (strcmp(token, "Tm") == 0 && count >= 6u) {
        QwPdfLayoutMatrix before = ctx->state.text_matrix;
        QwPdfLayoutMatrix m = layout_matrix_from_operands(operands, count, 6u);
        qw_pdf_text_state_set_matrix(&ctx->state, &m);
        interp_trace_line(ctx, (uint32_t)'m', &before);
        return;
    }
    if (strcmp(token, "Td") == 0 && count >= 2u) {
        QwPdfLayoutMatrix before = ctx->state.text_matrix;
        qw_pdf_text_state_move_line(&ctx->state, operands[count - 2u].number,
                                    operands[count - 1u].number);
        interp_trace_line(ctx, (uint32_t)'d', &before);
        return;
    }
    if (strcmp(token, "TD") == 0 && count >= 2u) {
        QwPdfLayoutMatrix before = ctx->state.text_matrix;
        ctx->state.leading = -operands[count - 1u].number;
        qw_pdf_text_state_move_line(&ctx->state, operands[count - 2u].number,
                                    operands[count - 1u].number);
        interp_trace_line(ctx, (uint32_t)'D', &before);
        return;
    }
    if (strcmp(token, "T*") == 0) {
        QwPdfLayoutMatrix before = ctx->state.text_matrix;
        qw_pdf_text_state_next_line(&ctx->state);
        interp_trace_line(ctx, (uint32_t)'*', &before);
        return;
    }
    if (strcmp(token, "TL") == 0 && count >= 1u) {
        ctx->state.leading = operands[count - 1u].number;
        return;
    }
    if (strcmp(token, "Tc") == 0 && count >= 1u) {
        ctx->state.char_spacing = operands[count - 1u].number;
        return;
    }
    if (strcmp(token, "Tw") == 0 && count >= 1u) {
        ctx->state.word_spacing = operands[count - 1u].number;
        return;
    }
    if (strcmp(token, "Tz") == 0 && count >= 1u) {
        ctx->state.horizontal_scale = operands[count - 1u].number;
        return;
    }
    if (strcmp(token, "Ts") == 0 && count >= 1u) {
        ctx->state.rise = operands[count - 1u].number;
        return;
    }
    if (strcmp(token, "Tr") == 0 && count >= 1u) {
        double value = operands[count - 1u].number;
        if (value >= 0.0 && value <= 7.0) {
            ctx->state.render_mode = (uint32_t)value;
        }
        return;
    }
    if (strcmp(token, "Tj") == 0 && count >= 1u &&
        operands[count - 1u].kind == 2) {
        const QwPdfLayoutString *string = &operands[count - 1u].string;
        qw_pdf_horizontal_emit_string(ctx, string->raw, string->raw_size,
                                      string->offset);
        return;
    }
    if (strcmp(token, "'") == 0 && count >= 1u &&
        operands[count - 1u].kind == 2) {
        QwPdfLayoutMatrix before = ctx->state.text_matrix;
        const QwPdfLayoutString *string = &operands[count - 1u].string;
        qw_pdf_text_state_next_line(&ctx->state);
        interp_trace_line(ctx, (uint32_t)'\'', &before);
        qw_pdf_horizontal_emit_string(ctx, string->raw, string->raw_size,
                                      string->offset);
        return;
    }
    if (strcmp(token, "\"") == 0 && count >= 3u &&
        operands[count - 1u].kind == 2) {
        QwPdfLayoutMatrix before = ctx->state.text_matrix;
        const QwPdfLayoutString *string = &operands[count - 1u].string;
        ctx->state.word_spacing = operands[count - 3u].number;
        ctx->state.char_spacing = operands[count - 2u].number;
        qw_pdf_text_state_next_line(&ctx->state);
        interp_trace_line(ctx, (uint32_t)'"', &before);
        qw_pdf_horizontal_emit_string(ctx, string->raw, string->raw_size,
                                      string->offset);
        return;
    }
    if (strcmp(token, "TJ") == 0 && count >= 1u &&
        operands[count - 1u].kind == 3) {
        const QwPdfLayoutOperand *array = &operands[count - 1u];
        size_t index;
        for (index = 0u; index < array->item_count && !ctx->failed; ++index) {
            const QwPdfLayoutArrayItem *item = &array->items[index];
            if (item->is_string) {
                qw_pdf_horizontal_emit_string(ctx, item->string.raw,
                                              item->string.raw_size,
                                              item->string.offset);
            } else {
                qw_pdf_horizontal_emit_tj_adjust(ctx, item->number);
            }
        }
        return;
    }
    if (strcmp(token, "Do") == 0 && count >= 1u &&
        operands[count - 1u].kind == 1) {
        layout_handle_form(ctx, operands[count - 1u].name);
        return;
    }
}

void qw_pdf_horizontal_interpret(QwPdfHorizontalContext *ctx,
                                     const uint8_t *data, size_t size) {
    QwPdfContentLexer lexer;
    QwPdfLayoutOperand operands[64];
    size_t operand_count = 0u;
    size_t guard = 0u;

    lexer.data = data;
    lexer.size = size;
    lexer.position = 0u;
    lexer.arena = ctx->arena;
    while (lexer.position < lexer.size && guard < 2000000u && !ctx->failed) {
        uint8_t c;
        guard++;
        qw_pdf_skip_space(&lexer);
        if (lexer.position >= lexer.size) {
            break;
        }
        c = lexer.data[lexer.position];
        if (c == '(' ||
            (c == '<' && !(lexer.position + 1u < lexer.size &&
                           lexer.data[lexer.position + 1u] == '<'))) {
            size_t start = lexer.position;
            uint8_t *decoded = NULL;
            size_t decoded_size = 0u;
            QwPdfLayoutOperand operand;
            int ok = c == '('
                         ? qw_pdf_read_literal(&lexer, &decoded, &decoded_size)
                         : qw_pdf_read_hex(&lexer, &decoded, &decoded_size);
            if (!ok) {
                break;
            }
            memset(&operand, 0, sizeof(operand));
            operand.kind = 2;
            operand.string.raw = lexer.data + start;
            operand.string.raw_size = lexer.position - start;
            operand.string.offset = (uint64_t)start;
            if (operand_count < 64u) {
                operands[operand_count++] = operand;
            }
            continue;
        }
        if (c == '<') {
            layout_skip_dict(&lexer);
            continue;
        }
        if (c == '[') {
            QwPdfLayoutOperand operand;
            layout_parse_array(ctx, &lexer, &operand);
            if (operand_count < 64u) {
                operands[operand_count++] = operand;
            }
            continue;
        }
        if (c == '/') {
            QwPdfLayoutOperand operand;
            memset(&operand, 0, sizeof(operand));
            operand.kind = 1;
            operand.name = qw_pdf_read_name(&lexer);
            if (operand_count < 64u) {
                operands[operand_count++] = operand;
            }
            continue;
        }
        if (c == '+' || c == '-' || c == '.' || (c >= '0' && c <= '9')) {
            double number = 0.0;
            QwPdfLayoutOperand operand;
            if (!qw_pdf_read_number(&lexer, &number)) {
                lexer.position++;
                continue;
            }
            memset(&operand, 0, sizeof(operand));
            operand.kind = 0;
            operand.number = number;
            if (operand_count < 64u) {
                operands[operand_count++] = operand;
            }
            continue;
        }
        {
            char token[32];
            if (qw_pdf_read_token_text(&lexer, token, sizeof(token))) {
                if (strcmp(token, "BI") == 0) {
                    layout_skip_inline_image(&lexer);
                    operand_count = 0u;
                    continue;
                }
                layout_dispatch(ctx, token, operands, operand_count);
                operand_count = 0u;
            } else {
                lexer.position++;
            }
        }
    }
}

