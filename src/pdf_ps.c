/* PostScript calculator function (PDF FunctionType 4) evaluator: parses the
 * decoded procedure into a node tree and executes the subset of operators used
 * by tint transforms (arithmetic, comparisons, stack shuffling, if/ifelse). */

#include "quirewise/pdf/internal/pdf_internal.h"

#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#define QW_PS_MAX_NODES 1024u
#define QW_PS_MAX_STACK 64u
#define QW_PS_MAX_DEPTH 16
#define QW_PS_MAX_NAME 24u

enum {
    QW_PS_NUMBER = 0,
    QW_PS_OPERATOR = 1,
    QW_PS_PROCEDURE = 2
};

typedef struct QwPsNode {
    int kind;
    double number;
    char name[QW_PS_MAX_NAME];
    struct QwPsNode *children;
    size_t child_count;
} QwPsNode;

typedef struct QwPsValue {
    int is_procedure;
    const QwPsNode *procedure;
    double number;
} QwPsValue;

typedef struct QwPsParser {
    const char *text;
    size_t size;
    size_t position;
    QwPsNode *nodes;
    size_t node_count;
} QwPsParser;

static void qw_ps_skip_space(QwPsParser *parser)
{
    while (parser->position < parser->size) {
        char c = parser->text[parser->position];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' ||
            c == '\f' || c == '\0') {
            parser->position++;
        } else if (c == '%') {
            while (parser->position < parser->size &&
                   parser->text[parser->position] != '\n') {
                parser->position++;
            }
        } else {
            break;
        }
    }
}

static QwPsNode *qw_ps_new_node(QwPsParser *parser)
{
    if (parser->node_count >= QW_PS_MAX_NODES) return NULL;
    return &parser->nodes[parser->node_count++];
}

/* Frees one parsed sequence, including the children of every procedure.
 * Ownership transfers to the caller only when parsing completes. */
static void qw_ps_free_nodes(QwPsNode *nodes, size_t count)
{
    size_t index;
    if (nodes == NULL) return;
    for (index = 0u; index < count; ++index) {
        if (nodes[index].kind == QW_PS_PROCEDURE) {
            qw_ps_free_nodes(nodes[index].children, nodes[index].child_count);
        }
    }
    free(nodes);
}

static int qw_ps_append(QwPsNode **nodes, size_t *count, size_t *capacity,
                        const QwPsNode *node)
{
    if (*count == *capacity) {
        size_t next_capacity = *capacity ? *capacity * 2u : 8u;
        QwPsNode *next = (QwPsNode *)malloc(next_capacity * sizeof(*next));
        if (next == NULL) return 0;
        if (*nodes != NULL) {
            memcpy(next, *nodes, *count * sizeof(*next));
            free(*nodes);
        }
        *nodes = next;
        *capacity = next_capacity;
    }
    (*nodes)[(*count)++] = *node;
    return 1;
}

/* Parses tokens until '}' (exclusive) or the end of the text. */
static int qw_ps_parse_sequence(QwPsParser *parser, QwPsNode **out_nodes,
                                size_t *out_count, int stop_at_brace)
{
    QwPsNode *nodes = NULL;
    size_t count = 0u;
    size_t capacity = 0u;
    for (;;) {
        char c;
        qw_ps_skip_space(parser);
        if (parser->position >= parser->size) break;
        c = parser->text[parser->position];
        if (c == '}') {
            if (!stop_at_brace) {
                qw_ps_free_nodes(nodes, count);
                return 0;
            }
            parser->position++;
            break;
        }
        if (c == '{') {
            QwPsNode *node;
            QwPsNode *children = NULL;
            size_t child_count = 0u;
            parser->position++;
            if (!qw_ps_parse_sequence(parser, &children, &child_count, 1)) {
                qw_ps_free_nodes(nodes, count);
                return 0;
            }
            node = qw_ps_new_node(parser);
            if (node == NULL) {
                qw_ps_free_nodes(children, child_count);
                qw_ps_free_nodes(nodes, count);
                return 0;
            }
            node->kind = QW_PS_PROCEDURE;
            node->children = children;
            node->child_count = child_count;
            if (!qw_ps_append(&nodes, &count, &capacity, node)) {
                qw_ps_free_nodes(children, child_count);
                qw_ps_free_nodes(nodes, count);
                return 0;
            }
            continue;
        }
        if ((c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.') {
            char *end = NULL;
            double value = strtod(parser->text + parser->position, &end);
            QwPsNode *node;
            if (end == parser->text + parser->position) {
                qw_ps_free_nodes(nodes, count);
                return 0;
            }
            parser->position = (size_t)(end - parser->text);
            node = qw_ps_new_node(parser);
            if (node == NULL) {
                qw_ps_free_nodes(nodes, count);
                return 0;
            }
            node->kind = QW_PS_NUMBER;
            node->number = value;
            if (!qw_ps_append(&nodes, &count, &capacity, node)) {
                qw_ps_free_nodes(nodes, count);
                return 0;
            }
            continue;
        }
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) {
            size_t start = parser->position;
            size_t length;
            QwPsNode *node;
            while (parser->position < parser->size) {
                char d = parser->text[parser->position];
                if ((d >= 'a' && d <= 'z') || (d >= 'A' && d <= 'Z')) {
                    parser->position++;
                } else {
                    break;
                }
            }
            length = parser->position - start;
            if (length == 0u || length >= QW_PS_MAX_NAME) {
                qw_ps_free_nodes(nodes, count);
                return 0;
            }
            node = qw_ps_new_node(parser);
            if (node == NULL) {
                qw_ps_free_nodes(nodes, count);
                return 0;
            }
            node->kind = QW_PS_OPERATOR;
            memcpy(node->name, parser->text + start, length);
            node->name[length] = '\0';
            if (!qw_ps_append(&nodes, &count, &capacity, node)) {
                qw_ps_free_nodes(nodes, count);
                return 0;
            }
            continue;
        }
        qw_ps_free_nodes(nodes, count);
        return 0;
    }
    *out_nodes = nodes;
    *out_count = count;
    return 1;
}

static int qw_ps_push(QwPsValue *stack, size_t *depth, QwPsValue value)
{
    if (*depth >= QW_PS_MAX_STACK) return 0;
    stack[(*depth)++] = value;
    return 1;
}

static int qw_ps_number(QwPsValue *stack, size_t *depth, size_t index,
                        double *out)
{
    if (index >= *depth || stack[index].is_procedure) return 0;
    *out = stack[index].number;
    return 1;
}

static int qw_ps_execute(const QwPsNode *nodes, size_t count,
                         QwPsValue *stack, size_t *depth, int level);

static int qw_ps_operator(const QwPsNode *nodes, size_t count,
                          const char *name, size_t *position,
                          QwPsValue *stack, size_t *depth, int level)
{
    double a;
    double b;
    if (strcmp(name, "add") == 0 || strcmp(name, "sub") == 0 ||
        strcmp(name, "mul") == 0 || strcmp(name, "div") == 0 ||
        strcmp(name, "idiv") == 0 || strcmp(name, "mod") == 0 ||
        strcmp(name, "atan") == 0) {
        if (*depth < 2u || !qw_ps_number(stack, depth, *depth - 2u, &a) ||
            !qw_ps_number(stack, depth, *depth - 1u, &b)) {
            return 0;
        }
        *depth -= 2u;
        if (strcmp(name, "add") == 0) b = a + b;
        else if (strcmp(name, "sub") == 0) b = a - b;
        else if (strcmp(name, "mul") == 0) b = a * b;
        else if (strcmp(name, "div") == 0) {
            if (b == 0.0) return 0;
            b = a / b;
        } else if (strcmp(name, "idiv") == 0) {
            if (b == 0.0) return 0;
            b = (double)(long long)(a / b);
        } else if (strcmp(name, "mod") == 0) {
            if (b == 0.0) return 0;
            b = a - b * (double)(long long)(a / b);
        } else {
            b = atan2(a, b) * 180.0 / 3.14159265358979323846;
        }
        return qw_ps_push(stack, depth, (QwPsValue){0, NULL, b});
    }
    if (strcmp(name, "neg") == 0 || strcmp(name, "abs") == 0 ||
        strcmp(name, "ceiling") == 0 || strcmp(name, "floor") == 0 ||
        strcmp(name, "round") == 0 || strcmp(name, "truncate") == 0 ||
        strcmp(name, "sqrt") == 0 || strcmp(name, "exp") == 0 ||
        strcmp(name, "ln") == 0 || strcmp(name, "log") == 0 ||
        strcmp(name, "sin") == 0 || strcmp(name, "cos") == 0 ||
        strcmp(name, "cvi") == 0 || strcmp(name, "cvr") == 0 ||
        strcmp(name, "not") == 0) {
        if (*depth < 1u || !qw_ps_number(stack, depth, *depth - 1u, &a)) {
            return 0;
        }
        if (strcmp(name, "neg") == 0) a = -a;
        else if (strcmp(name, "abs") == 0) a = fabs(a);
        else if (strcmp(name, "ceiling") == 0) a = ceil(a);
        else if (strcmp(name, "floor") == 0) a = floor(a);
        else if (strcmp(name, "round") == 0) a = floor(a + 0.5);
        else if (strcmp(name, "truncate") == 0) a = (double)(long long)a;
        else if (strcmp(name, "sqrt") == 0) {
            if (a < 0.0) return 0;
            a = sqrt(a);
        } else if (strcmp(name, "exp") == 0) a = exp(a);
        else if (strcmp(name, "ln") == 0) {
            if (a <= 0.0) return 0;
            a = log(a);
        } else if (strcmp(name, "log") == 0) {
            if (a <= 0.0) return 0;
            a = log10(a);
        } else if (strcmp(name, "sin") == 0) {
            a = sin(a * 3.14159265358979323846 / 180.0);
        } else if (strcmp(name, "cos") == 0) {
            a = cos(a * 3.14159265358979323846 / 180.0);
        } else if (strcmp(name, "cvi") == 0) a = (double)(long long)a;
        else if (strcmp(name, "cvr") == 0) a = a;
        else if (strcmp(name, "not") == 0) a = a == 0.0 ? 1.0 : 0.0;
        stack[*depth - 1u].number = a;
        stack[*depth - 1u].is_procedure = 0;
        return 1;
    }
    if (strcmp(name, "pop") == 0) {
        if (*depth < 1u) return 0;
        (*depth)--;
        return 1;
    }
    if (strcmp(name, "dup") == 0) {
        if (*depth < 1u) return 0;
        return qw_ps_push(stack, depth, stack[*depth - 1u]);
    }
    if (strcmp(name, "exch") == 0) {
        if (*depth < 2u) return 0;
        {
            QwPsValue tmp = stack[*depth - 1u];
            stack[*depth - 1u] = stack[*depth - 2u];
            stack[*depth - 2u] = tmp;
        }
        return 1;
    }
    if (strcmp(name, "copy") == 0) {
        size_t copy_count;
        if (*depth < 1u || !qw_ps_number(stack, depth, *depth - 1u, &a)) {
            return 0;
        }
        copy_count = (size_t)a;
        (*depth)--;
        if (copy_count > *depth ||
            *depth + copy_count > QW_PS_MAX_STACK) {
            return 0;
        }
        {
            size_t index;
            for (index = 0u; index < copy_count; ++index) {
                stack[*depth + index] = stack[*depth - copy_count + index];
            }
            *depth += copy_count;
        }
        return 1;
    }
    if (strcmp(name, "index") == 0) {
        size_t index;
        if (*depth < 1u || !qw_ps_number(stack, depth, *depth - 1u, &a)) {
            return 0;
        }
        if (a < 0.0) return 0;
        index = (size_t)a;
        if (index + 1u >= *depth) return 0;
        (*depth)--;
        return qw_ps_push(stack, depth, stack[*depth - 1u - index]);
    }
    if (strcmp(name, "roll") == 0) {
        size_t roll_count;
        long long shift;
        if (*depth < 2u || !qw_ps_number(stack, depth, *depth - 2u, &a) ||
            !qw_ps_number(stack, depth, *depth - 1u, &b)) {
            return 0;
        }
        roll_count = (size_t)a;
        shift = (long long)b;
        (*depth) -= 2u;
        if (roll_count == 0u || roll_count > *depth) return 0;
        shift %= (long long)roll_count;
        if (shift < 0) shift += (long long)roll_count;
        if (shift) {
            QwPsValue temp[QW_PS_MAX_STACK];
            size_t index;
            size_t base = *depth - roll_count;
            for (index = 0u; index < roll_count; ++index) {
                temp[index] = stack[base + (index + roll_count -
                                            (size_t)shift) % roll_count];
            }
            for (index = 0u; index < roll_count; ++index) {
                stack[base + index] = temp[index];
            }
        }
        return 1;
    }
    if (strcmp(name, "eq") == 0 || strcmp(name, "ne") == 0 ||
        strcmp(name, "gt") == 0 || strcmp(name, "ge") == 0 ||
        strcmp(name, "lt") == 0 || strcmp(name, "le") == 0) {
        int result;
        if (*depth < 2u || !qw_ps_number(stack, depth, *depth - 2u, &a) ||
            !qw_ps_number(stack, depth, *depth - 1u, &b)) {
            return 0;
        }
        *depth -= 2u;
        if (strcmp(name, "eq") == 0) result = a == b;
        else if (strcmp(name, "ne") == 0) result = a != b;
        else if (strcmp(name, "gt") == 0) result = a > b;
        else if (strcmp(name, "ge") == 0) result = a >= b;
        else if (strcmp(name, "lt") == 0) result = a < b;
        else result = a <= b;
        return qw_ps_push(stack, depth, (QwPsValue){0, NULL,
                                                   result ? 1.0 : 0.0});
    }
    if (strcmp(name, "and") == 0 || strcmp(name, "or") == 0 ||
        strcmp(name, "xor") == 0) {
        if (*depth < 2u || !qw_ps_number(stack, depth, *depth - 2u, &a) ||
            !qw_ps_number(stack, depth, *depth - 1u, &b)) {
            return 0;
        }
        *depth -= 2u;
        if (strcmp(name, "and") == 0) {
            b = (a != 0.0 && b != 0.0) ? 1.0 : 0.0;
        } else if (strcmp(name, "or") == 0) {
            b = (a != 0.0 || b != 0.0) ? 1.0 : 0.0;
        } else {
            b = ((a != 0.0) != (b != 0.0)) ? 1.0 : 0.0;
        }
        return qw_ps_push(stack, depth, (QwPsValue){0, NULL, b});
    }
    if (strcmp(name, "bitshift") == 0) {
        long long base;
        long long shift;
        if (*depth < 2u || !qw_ps_number(stack, depth, *depth - 2u, &a) ||
            !qw_ps_number(stack, depth, *depth - 1u, &b)) {
            return 0;
        }
        *depth -= 2u;
        base = (long long)a;
        shift = (long long)b;
        return qw_ps_push(stack, depth,
                          (QwPsValue){0, NULL,
                                      (double)(shift >= 0 ? base << shift
                                                          : base >> -shift)});
    }
    if (strcmp(name, "true") == 0) {
        return qw_ps_push(stack, depth, (QwPsValue){0, NULL, 1.0});
    }
    if (strcmp(name, "false") == 0) {
        return qw_ps_push(stack, depth, (QwPsValue){0, NULL, 0.0});
    }
    if (strcmp(name, "if") == 0 || strcmp(name, "ifelse") == 0) {
        int is_else = strcmp(name, "ifelse") == 0;
        QwPsValue condition;
        QwPsValue first;
        QwPsValue second;
        if (is_else) {
            if (*depth < 3u) return 0;
            second = stack[--(*depth)];
            first = stack[--(*depth)];
            condition = stack[--(*depth)];
            if (!second.is_procedure || !first.is_procedure ||
                condition.is_procedure) {
                return 0;
            }
            if (condition.number != 0.0) {
                return qw_ps_execute(first.procedure->children,
                                     first.procedure->child_count, stack,
                                     depth, level + 1);
            }
            return qw_ps_execute(second.procedure->children,
                                 second.procedure->child_count, stack, depth,
                                 level + 1);
        }
        if (*depth < 2u) return 0;
        first = stack[--(*depth)];
        condition = stack[--(*depth)];
        if (!first.is_procedure || condition.is_procedure) return 0;
        if (condition.number == 0.0) return 1;
        return qw_ps_execute(first.procedure->children,
                             first.procedure->child_count, stack, depth,
                             level + 1);
    }
    (void)nodes;
    (void)count;
    (void)position;
    return 0;
}

static int qw_ps_execute(const QwPsNode *nodes, size_t count,
                         QwPsValue *stack, size_t *depth, int level)
{
    size_t position;
    if (level > QW_PS_MAX_DEPTH) return 0;
    for (position = 0u; position < count; ++position) {
        const QwPsNode *node = &nodes[position];
        if (node->kind == QW_PS_NUMBER) {
            if (!qw_ps_push(stack, depth,
                            (QwPsValue){0, NULL, node->number})) {
                return 0;
            }
        } else if (node->kind == QW_PS_PROCEDURE) {
            if (!qw_ps_push(stack, depth,
                            (QwPsValue){1, node, 0.0})) {
                return 0;
            }
        } else {
            size_t saved = position;
            if (!qw_ps_operator(nodes, count, node->name, &saved, stack, depth,
                                level)) {
                return 0;
            }
        }
    }
    return 1;
}

/* Evaluates a FunctionType 4 stream for the given inputs. */
int qw_pdf_ps_evaluate(QwPdfDocument *document, QwPdfObj *function,
                       const double *inputs, size_t input_count,
                       double *outputs, size_t output_count)
{
    QwBuffer decoded;
    QwError error;
    QwPsParser parser;
    QwPsNode *nodes = NULL;
    size_t node_count = 0u;
    QwPsValue stack[QW_PS_MAX_STACK];
    size_t depth = 0u;
    size_t index;
    int ok = 0;

    if (document == NULL || function == NULL || inputs == NULL ||
        outputs == NULL || input_count == 0u || output_count == 0u ||
        output_count > 8u || input_count > 8u) {
        return 0;
    }
    qw_buffer_init(&decoded);
    qw_error_clear(&error);
    if (qw_pdf_stream_decode_buffer(document, function, NULL, 0, &decoded,
                                    &error) != QW_STATUS_OK) {
        qw_buffer_free(&decoded);
        return 0;
    }
    memset(&parser, 0, sizeof(parser));
    parser.text = (const char *)decoded.data;
    parser.size = decoded.size;
    parser.nodes = (QwPsNode *)malloc(QW_PS_MAX_NODES * sizeof(QwPsNode));
    if (parser.nodes == NULL) {
        qw_buffer_free(&decoded);
        return 0;
    }
    if (!qw_ps_parse_sequence(&parser, &nodes, &node_count, 0)) {
        free(parser.nodes);
        qw_ps_free_nodes(nodes, node_count);
        qw_buffer_free(&decoded);
        return 0;
    }
    for (index = 0u; index < input_count; ++index) {
        if (!qw_ps_push(stack, &depth, (QwPsValue){0, NULL, inputs[index]})) {
            free(parser.nodes);
            qw_ps_free_nodes(nodes, node_count);
            qw_buffer_free(&decoded);
            return 0;
        }
    }
    /* The stream usually contains one braced procedure; execute its body. */
    if (node_count == 1u && nodes[0].kind == QW_PS_PROCEDURE) {
        ok = qw_ps_execute(nodes[0].children, nodes[0].child_count, stack,
                           &depth, 0);
    } else {
        ok = qw_ps_execute(nodes, node_count, stack, &depth, 0);
    }
    if (ok) {
        if (depth != output_count) {
            ok = 0;
        } else {
            for (index = 0u; index < output_count; ++index) {
                if (stack[index].is_procedure) {
                    ok = 0;
                    break;
                }
                outputs[index] = stack[index].number;
            }
        }
    }
    free(parser.nodes);
    qw_ps_free_nodes(nodes, node_count);
    qw_buffer_free(&decoded);
    return ok;
}
