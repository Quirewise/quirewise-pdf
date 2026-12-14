#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/ccitt/ccitt.h"
#include "quirewise/jbig2/jbig2.h"
#include "quirewise/jpeg/jpeg.h"
#include "quirewise/jp2/jp2.h"

#include "pdf_glyph.h"
#include "pdf_cff_glyph.h"
#include "quirewise/png/png.h"
#include "quirewise/core/flate.h"
#include "pdf_encoding.h"
#include "quirewise/pdf/internal/pdf_internal.h"
#include "pdf_text_private.h"

/* -------------------------------------------------------------- matrix --- */

QW_PDF_TEXT_LOCAL QwPdfMatrix qw_pdf_matrix_identity(void) {
    QwPdfMatrix matrix = {1, 0, 0, 1, 0, 0};
    return matrix;
}

QW_PDF_TEXT_LOCAL QwPdfPoint qw_pdf_apply(const QwPdfMatrix *matrix, double x, double y) {
    QwPdfPoint point;
    point.x = matrix->a * x + matrix->c * y + matrix->e;
    point.y = matrix->b * x + matrix->d * y + matrix->f;
    return point;
}

/* Pre-multiplies a translation in text space, so scaled text matrices
 * (Tm 10 0 0 10 ...) advance by the same distance they draw. */
QW_PDF_TEXT_LOCAL void qw_pdf_matrix_translate(QwPdfMatrix *matrix, double tx, double ty) {
    matrix->e += tx * matrix->a + ty * matrix->c;
    matrix->f += tx * matrix->b + ty * matrix->d;
}

/* Returns the matrix that applies `first`, then `second`. */
QW_PDF_TEXT_LOCAL QwPdfMatrix qw_pdf_concat(const QwPdfMatrix *first,
                                 const QwPdfMatrix *second) {
    QwPdfMatrix result;
    result.a = first->a * second->a + first->b * second->c;
    result.b = first->a * second->b + first->b * second->d;
    result.c = first->c * second->a + first->d * second->c;
    result.d = first->c * second->b + first->d * second->d;
    result.e = first->e * second->a + first->f * second->c + second->e;
    result.f = first->e * second->b + first->f * second->d + second->f;
    return result;
}

/* --------------------------------------------------------------- state --- */

/* ------------------------------------------------------------- operands -- */

QW_PDF_TEXT_LOCAL int qw_pdf_is_space(uint8_t c) {
    return c == 0x00u || c == 0x09u || c == 0x0Au || c == 0x0Cu || c == 0x0Du ||
           c == 0x20u;
}

static int qw_pdf_is_delim(uint8_t c) {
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

QW_PDF_TEXT_LOCAL void qw_pdf_skip_space(QwPdfContentLexer *lexer) {
    while (lexer->position < lexer->size) {
        uint8_t c = lexer->data[lexer->position];
        if (qw_pdf_is_space(c)) {
            lexer->position++;
            continue;
        }
        if (c == '%') {
            while (lexer->position < lexer->size &&
                   lexer->data[lexer->position] != '\n' &&
                   lexer->data[lexer->position] != '\r') {
                lexer->position++;
            }
            continue;
        }
        break;
    }
}

QW_PDF_TEXT_LOCAL int qw_pdf_read_number(QwPdfContentLexer *lexer, double *out) {
    char buffer[64];
    size_t used = 0;
    int saw_digit = 0;
    while (lexer->position < lexer->size) {
        uint8_t c = lexer->data[lexer->position];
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
        return 0;
    }
    *out = strtod(buffer, NULL);
    return 1;
}

QW_PDF_TEXT_LOCAL const char *qw_pdf_read_name(QwPdfContentLexer *lexer) {
    size_t start;
    size_t length = 0;
    char *name;
    size_t raw;
    size_t i;

    lexer->position++; /* '/' */
    start = lexer->position;
    while (lexer->position < lexer->size &&
           !qw_pdf_is_space(lexer->data[lexer->position]) &&
           !qw_pdf_is_delim(lexer->data[lexer->position])) {
        lexer->position++;
    }
    raw = lexer->position - start;
    name = (char *)qw_arena_alloc(lexer->arena, raw + 1u, 1);
    if (name == NULL) {
        return NULL;
    }
    for (i = 0; i < raw; i++) {
        uint8_t c = lexer->data[start + i];
        if (c == '#' && i + 2u < raw) {
            int high;
            int low;
            uint8_t h = lexer->data[start + i + 1u];
            uint8_t l = lexer->data[start + i + 2u];
            high = (h >= '0' && h <= '9') ? h - '0'
                   : (h >= 'a' && h <= 'f') ? h - 'a' + 10
                   : (h >= 'A' && h <= 'F') ? h - 'A' + 10
                                            : -1;
            low = (l >= '0' && l <= '9') ? l - '0'
                  : (l >= 'a' && l <= 'f') ? l - 'a' + 10
                  : (l >= 'A' && l <= 'F') ? l - 'A' + 10
                                           : -1;
            if (high >= 0 && low >= 0) {
                name[length++] = (char)((high << 4) | low);
                i += 2u;
                continue;
            }
        }
        name[length++] = (char)c;
    }
    name[length] = '\0';
    return name;
}

QW_PDF_TEXT_LOCAL int qw_pdf_read_literal(QwPdfContentLexer *lexer, uint8_t **out,
                               size_t *out_size) {
    uint8_t *data;
    size_t used = 0;
    int nesting = 1;

    {
        /* Bound the string by scanning to its closing parenthesis first: the
         * decoded form is never longer than the source slice, so a whole-
         * content allocation per literal is unnecessary (and made text
         * extraction quadratic for large pages). */
        size_t scan = lexer->position + 1u;
        int depth = 1;
        while (scan < lexer->size && depth > 0) {
            uint8_t c = lexer->data[scan++];
            if (c == '\\') {
                if (scan < lexer->size) {
                    uint8_t escape = lexer->data[scan++];
                    if (escape >= '0' && escape <= '7') {
                        int digits = 1;
                        while (digits < 3 && scan < lexer->size &&
                               lexer->data[scan] >= '0' &&
                               lexer->data[scan] <= '7') {
                            scan++;
                            digits++;
                        }
                    }
                }
                continue;
            }
            if (c == '(') {
                depth++;
            } else if (c == ')') {
                depth--;
            }
        }
        data = (uint8_t *)qw_arena_alloc(
            lexer->arena, (scan > lexer->position ? scan - lexer->position : 1u) + 1u,
            1);
        if (data == NULL) {
            return 0;
        }
    }
    lexer->position++; /* '(' */
    while (lexer->position < lexer->size) {
        uint8_t c = lexer->data[lexer->position++];
        if (c == '\\') {
            uint8_t escape;
            if (lexer->position >= lexer->size) {
                break;
            }
            escape = lexer->data[lexer->position++];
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
            case '\r':
                if (lexer->position < lexer->size &&
                    lexer->data[lexer->position] == '\n') {
                    lexer->position++;
                }
                break;
            case '\n':
                break;
            default:
                if (escape >= '0' && escape <= '7') {
                    int value = escape - '0';
                    int count = 1;
                    while (count < 3 && lexer->position < lexer->size) {
                        uint8_t digit = lexer->data[lexer->position];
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
    *out = data;
    *out_size = used;
    return 1;
}

QW_PDF_TEXT_LOCAL int qw_pdf_read_hex(QwPdfContentLexer *lexer, uint8_t **out,
                           size_t *out_size) {
    uint8_t *data;
    size_t used = 0;
    int high = -1;

    data = (uint8_t *)qw_arena_alloc(lexer->arena, lexer->size / 2u + 2u, 1);
    if (data == NULL) {
        return 0;
    }
    lexer->position++; /* '<' */
    while (lexer->position < lexer->size) {
        uint8_t c = lexer->data[lexer->position++];
        int value;
        if (c == '>') {
            break;
        }
        value = (c >= '0' && c <= '9') ? c - '0'
                : (c >= 'a' && c <= 'f') ? c - 'a' + 10
                : (c >= 'A' && c <= 'F') ? c - 'A' + 10
                                         : -1;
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
    *out = data;
    *out_size = used;
    return 1;
}

QW_PDF_TEXT_LOCAL int qw_pdf_read_token_text(QwPdfContentLexer *lexer, char *out,
                                  size_t capacity) {
    size_t used = 0;
    while (lexer->position < lexer->size) {
        uint8_t c = lexer->data[lexer->position];
        if (qw_pdf_is_space(c) || qw_pdf_is_delim(c)) {
            break;
        }
        if (used + 1u < capacity) {
            out[used++] = (char)c;
        }
        lexer->position++;
    }
    out[used] = '\0';
    return used > 0;
}
