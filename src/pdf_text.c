#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/base/ccitt.h"
#include "quirewise/base/jbig2.h"
#include "quirewise/base/png.h"
#include "quirewise/core/flate.h"
#include "pdf_encoding.h"
#include "pdf_internal.h"

/* -------------------------------------------------------------- matrix --- */

typedef struct QwPdfMatrix {
    double a, b, c, d, e, f;
} QwPdfMatrix;

typedef struct QwPdfPoint {
    double x, y;
} QwPdfPoint;

static QwPdfMatrix qw_pdf_matrix_identity(void) {
    QwPdfMatrix matrix = {1, 0, 0, 1, 0, 0};
    return matrix;
}

static QwPdfPoint qw_pdf_apply(const QwPdfMatrix *matrix, double x, double y) {
    QwPdfPoint point;
    point.x = matrix->a * x + matrix->c * y + matrix->e;
    point.y = matrix->b * x + matrix->d * y + matrix->f;
    return point;
}

/* Returns the matrix that applies `first`, then `second`. */
static QwPdfMatrix qw_pdf_concat(const QwPdfMatrix *first,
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

typedef struct QwPdfFont {
    char *resource_name;
    QwPdfObj *dict;
    int type0;
    QwPdfEncoding *encoding;
    QwPdfCMap *cmap;
    const char *base_name;
    long long first_char;
    double *widths;
    size_t width_count;
} QwPdfFont;

typedef struct QwPdfGState {
    QwPdfMatrix ctm;
    QwPdfMatrix text_matrix;
    QwPdfMatrix line_matrix;
    QwPdfFont *font;
    double font_size;
    double char_spacing;
    double word_spacing;
    double horizontal_scale;
    double leading;
    double rise;
    double fill[4];
    int fill_components;
} QwPdfGState;

typedef struct QwPdfExtractor {
    QwPdfDocument *document;
    QwArena *arena;
    QwReport *report;
    const QwPdfPage *page;
    QwPdfObj *resources;

    QwPdfGState state;
    QwPdfGState stack[32];
    size_t stack_depth;

    QwPdfFont **fonts;
    size_t font_count;
    size_t font_capacity;

    QwPdfTextRun *runs;
    size_t run_count;
    size_t run_capacity;

    int warned_no_tounicode;
} QwPdfExtractor;

/* ------------------------------------------------------------- operands -- */

typedef struct QwPdfOperand {
    int kind; /* 0 number, 1 name, 2 string, 3 array */
    double number;
    const char *name;
    uint8_t *string;
    size_t string_size;
    struct QwPdfOperand *array;
    size_t array_count;
} QwPdfOperand;

typedef struct QwPdfContentLexer {
    const uint8_t *data;
    size_t size;
    size_t position;
    QwArena *arena;
} QwPdfContentLexer;

static int qw_pdf_is_space(uint8_t c) {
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

static void qw_pdf_skip_space(QwPdfContentLexer *lexer) {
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

static int qw_pdf_read_number(QwPdfContentLexer *lexer, double *out) {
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

static const char *qw_pdf_read_name(QwPdfContentLexer *lexer) {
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

static int qw_pdf_read_literal(QwPdfContentLexer *lexer, uint8_t **out,
                               size_t *out_size) {
    uint8_t *data;
    size_t used = 0;
    int nesting = 1;

    data = (uint8_t *)qw_arena_alloc(lexer->arena, lexer->size + 1u, 1);
    if (data == NULL) {
        return 0;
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

static int qw_pdf_read_hex(QwPdfContentLexer *lexer, uint8_t **out,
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

static int qw_pdf_read_token_text(QwPdfContentLexer *lexer, char *out,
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

/* --------------------------------------------------------------- fonts --- */

static QwPdfFont *qw_pdf_find_font(QwPdfExtractor *extractor,
                                   const char *resource_name) {
    size_t i;
    for (i = 0; i < extractor->font_count; i++) {
        if (strcmp(extractor->fonts[i]->resource_name, resource_name) == 0) {
            return extractor->fonts[i];
        }
    }
    return NULL;
}

typedef struct QwPdfFontCache {
    QwPdfObj *font_dict;
    QwPdfFont *font;
    struct QwPdfFontCache *next;
} QwPdfFontCache;

static QwPdfFont *qw_pdf_load_font(QwPdfExtractor *extractor,
                                   const char *resource_name) {
    QwPdfObj *fonts = qw_pdf_dict_get(extractor->document, extractor->resources,
                                      "Font");
    QwPdfObj *font_dict;
    QwPdfFont *font;
    QwPdfObj *subtype;
    QwPdfObj *base;
    const char *base_name;
    QwPdfObj *encoding_object;
    QwPdfObj *to_unicode;
    QwArena *arena = extractor->arena;
    const char *subtype_name;

    if (fonts == NULL || fonts->kind != QW_PDF_DICT) {
        return NULL;
    }
    font_dict = qw_pdf_dict_get(extractor->document, fonts, resource_name);
    if (font_dict == NULL || font_dict->kind != QW_PDF_DICT) {
        return NULL;
    }
    {
        QwPdfFontCache *cached =
            (QwPdfFontCache *)extractor->document->font_cache;
        while (cached != NULL) {
            if (cached->font_dict == font_dict) {
                return cached->font;
            }
            cached = cached->next;
        }
    }
    if (extractor->font_count == extractor->font_capacity) {
        size_t capacity = extractor->font_capacity ? extractor->font_capacity * 2u : 8u;
        QwPdfFont **grown = (QwPdfFont **)qw_arena_alloc(
            arena, capacity * sizeof(QwPdfFont *), sizeof(void *));
        if (grown == NULL) {
            return NULL;
        }
        if (extractor->fonts != NULL) {
            memcpy(grown, extractor->fonts,
                   extractor->font_count * sizeof(QwPdfFont *));
        }
        extractor->fonts = grown;
        extractor->font_capacity = capacity;
    }
    font = (QwPdfFont *)qw_arena_zalloc(arena, sizeof(QwPdfFont), sizeof(void *));
    if (font == NULL) {
        return NULL;
    }
    font->resource_name = qw_arena_strdup(arena, resource_name);
    font->dict = font_dict;
    subtype = qw_pdf_dict_get(extractor->document, font_dict, "Subtype");
    subtype_name = qw_pdf_obj_name(extractor->document, subtype);
    font->type0 = subtype_name != NULL && strcmp(subtype_name, "Type0") == 0;
    base = qw_pdf_dict_get(extractor->document, font_dict, "BaseFont");
    base_name = qw_pdf_obj_name(extractor->document, base);
    font->base_name = base_name != NULL ? qw_arena_strdup(arena, base_name)
                                        : qw_arena_strdup(arena, resource_name);

    if (!font->type0) {
        const char *base_encoding = NULL;
        char **differences = NULL;
        size_t difference_count = 0;
        int first_code = 0;
        encoding_object = qw_pdf_dict_get(extractor->document, font_dict,
                                          "Encoding");
        if (encoding_object != NULL && encoding_object->kind == QW_PDF_NAME) {
            base_encoding = encoding_object->value.name;
        } else if (encoding_object != NULL &&
                   encoding_object->kind == QW_PDF_DICT) {
            QwPdfObj *base_encoding_object = qw_pdf_dict_get(
                extractor->document, encoding_object, "BaseEncoding");
            if (base_encoding_object != NULL) {
                base_encoding = qw_pdf_obj_name(extractor->document,
                                                base_encoding_object);
            }
            {
                QwPdfObj *diff = qw_pdf_dict_get(extractor->document,
                                                 encoding_object, "Differences");
                if (diff != NULL && diff->kind == QW_PDF_ARRAY) {
                    size_t i;
                    int current_code = 0;
                    int minimum = 0x7FFF;
                    int maximum = -1;
                    for (i = 0; i < diff->value.array.count; i++) {
                        QwPdfObj *item = qw_pdf_array_get(extractor->document,
                                                          diff, i);
                        if (item == NULL) {
                            continue;
                        }
                        if (item->kind == QW_PDF_INT) {
                            current_code = (int)item->value.integer;
                            if (current_code < minimum) {
                                minimum = current_code;
                            }
                        } else if (item->kind == QW_PDF_NAME) {
                            if (current_code < minimum) {
                                minimum = current_code;
                            }
                            if (current_code > maximum) {
                                maximum = current_code;
                            }
                            current_code++;
                        }
                    }
                    if (maximum >= minimum && minimum >= 0 && maximum < 256) {
                        size_t width = (size_t)(maximum - minimum + 1);
                        differences = (char **)qw_arena_zalloc(
                            arena, width * sizeof(char *), sizeof(void *));
                        first_code = minimum;
                        difference_count = width;
                        current_code = 0;
                        for (i = 0; i < diff->value.array.count && differences != NULL;
                             i++) {
                            QwPdfObj *item = qw_pdf_array_get(extractor->document,
                                                              diff, i);
                            if (item == NULL) {
                                continue;
                            }
                            if (item->kind == QW_PDF_INT) {
                                current_code = (int)item->value.integer;
                            } else if (item->kind == QW_PDF_NAME) {
                                if (current_code >= minimum &&
                                    current_code <= maximum) {
                                    differences[current_code - minimum] =
                                        (char *)qw_arena_strdup(arena,
                                                                item->value.name);
                                }
                                current_code++;
                            }
                        }
                    }
                }
            }
        }
        if (qw_pdf_encoding_create(arena, base_encoding, first_code,
                                   (const char *const *)differences,
                                   difference_count, &font->encoding) !=
            QW_STATUS_OK) {
            font->encoding = NULL;
        }
        /* A simple font may still carry /ToUnicode; prefer it over the
         * single-byte encoding when present. */
        to_unicode = qw_pdf_dict_get(extractor->document, font_dict,
                                     "ToUnicode");
        if (to_unicode != NULL && to_unicode->kind == QW_PDF_STREAM) {
            QwBuffer decoded;
            QwError error;
            qw_buffer_init(&decoded);
            qw_error_clear(&error);
            if (qw_pdf_stream_decode(extractor->document, to_unicode, &decoded,
                                     &error) == QW_STATUS_OK) {
                if (qw_pdf_cmap_parse(arena, decoded.data, decoded.size,
                                      &font->cmap) != QW_STATUS_OK) {
                    font->cmap = NULL;
                }
            }
            qw_buffer_free(&decoded);
        }
        /* Simple-font widths for a better box approximation. */
        {
            QwPdfObj *widths = qw_pdf_dict_get(extractor->document, font_dict,
                                               "Widths");
            if (widths != NULL && widths->kind == QW_PDF_ARRAY) {
                size_t i;
                font->first_char = qw_pdf_obj_int(
                    extractor->document,
                    qw_pdf_dict_get(extractor->document, font_dict, "FirstChar"),
                    0);
                font->width_count = widths->value.array.count;
                font->widths = (double *)qw_arena_zalloc(
                    arena, font->width_count * sizeof(double), sizeof(double));
                if (font->widths != NULL) {
                    for (i = 0; i < font->width_count; i++) {
                        font->widths[i] = qw_pdf_obj_number(
                            extractor->document,
                            qw_pdf_array_get(extractor->document, widths, i),
                            500.0);
                    }
                }
            }
        }
    } else {
        QwBuffer decoded;
        QwError error;
        to_unicode = qw_pdf_dict_get(extractor->document, font_dict, "ToUnicode");
        if (to_unicode != NULL && to_unicode->kind == QW_PDF_STREAM) {
            qw_buffer_init(&decoded);
            qw_error_clear(&error);
            if (qw_pdf_stream_decode(extractor->document, to_unicode, &decoded,
                                     &error) == QW_STATUS_OK) {
                if (qw_pdf_cmap_parse(arena, decoded.data, decoded.size,
                                      &font->cmap) != QW_STATUS_OK) {
                    font->cmap = NULL;
                }
            }
            qw_buffer_free(&decoded);
        }
        if (font->cmap == NULL && extractor->report != NULL &&
            !extractor->warned_no_tounicode) {
            extractor->warned_no_tounicode = 1;
            qw_report_add_warning(
                extractor->report, "pdf/no_tounicode",
                "a composite font has no usable ToUnicode map; glyphs become U+FFFD",
                resource_name);
        }
    }
    extractor->fonts[extractor->font_count++] = font;
    {
        QwPdfFontCache *cached = (QwPdfFontCache *)qw_arena_alloc(
            extractor->arena, sizeof(QwPdfFontCache), sizeof(void *));
        if (cached != NULL) {
            cached->font_dict = font_dict;
            cached->font = font;
            cached->next =
                (QwPdfFontCache *)extractor->document->font_cache;
            extractor->document->font_cache = cached;
        }
    }
    return font;
}

/* ------------------------------------------------------------- extract ---- */

static int qw_pdf_push_run(QwPdfExtractor *extractor, const QwPdfTextRun *run) {
    if (extractor->run_count == extractor->run_capacity) {
        size_t capacity = extractor->run_capacity ? extractor->run_capacity * 2u : 64u;
        QwPdfTextRun *grown = (QwPdfTextRun *)qw_arena_alloc(
            extractor->arena, capacity * sizeof(QwPdfTextRun), sizeof(void *));
        if (grown == NULL) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        if (extractor->runs != NULL) {
            memcpy(grown, extractor->runs,
                   extractor->run_count * sizeof(QwPdfTextRun));
        }
        extractor->runs = grown;
        extractor->run_capacity = capacity;
    }
    extractor->runs[extractor->run_count++] = *run;
    return QW_STATUS_OK;
}

static uint32_t qw_pdf_rgb_color(const QwPdfGState *state) {
    double r = 0;
    double g = 0;
    double b = 0;
    if (state->fill_components == 1) {
        r = g = b = state->fill[0];
    } else if (state->fill_components == 3) {
        r = state->fill[0];
        g = state->fill[1];
        b = state->fill[2];
    } else if (state->fill_components == 4) {
        double k = state->fill[3];
        r = (1.0 - state->fill[0]) * (1.0 - k);
        g = (1.0 - state->fill[1]) * (1.0 - k);
        b = (1.0 - state->fill[2]) * (1.0 - k);
    }
    if (r <= 0.0 && g <= 0.0 && b <= 0.0) {
        return 0xFF000000u;
    }
    {
        uint32_t ri = (uint32_t)(r < 0 ? 0 : (r > 1 ? 255 : r * 255.0 + 0.5));
        uint32_t gi = (uint32_t)(g < 0 ? 0 : (g > 1 ? 255 : g * 255.0 + 0.5));
        uint32_t bi = (uint32_t)(b < 0 ? 0 : (b > 1 ? 255 : b * 255.0 + 0.5));
        return 0xFF000000u | (ri << 16) | (gi << 8) | bi;
    }
}

static double qw_pdf_char_width(const QwPdfFont *font, uint32_t code) {
    if (font == NULL) {
        return 500.0;
    }
    if (!font->type0 && font->widths != NULL) {
        long long index = (long long)code - font->first_char;
        if (index >= 0 && (size_t)index < font->width_count) {
            return font->widths[index];
        }
    }
    return 500.0;
}

static void qw_pdf_show_string(QwPdfExtractor *extractor, const uint8_t *data,
                               size_t size) {
    QwPdfGState *state = &extractor->state;
    QwBuffer utf8;
    QwPdfMatrix combined;
    QwPdfPoint origin;
    double advance = 0;
    double font_size = state->font_size > 0 ? state->font_size : 10.0;
    size_t code_length = state->font != NULL && state->font->type0
                             ? qw_pdf_cmap_code_length(state->font->cmap)
                             : 1u;
    size_t index = 0;

    if (size == 0) {
        return;
    }
    qw_buffer_init(&utf8);
    if (state->font != NULL && state->font->cmap != NULL) {
        qw_pdf_cmap_decode(state->font->cmap, data, size, &utf8);
    } else if (state->font != NULL && state->font->encoding != NULL &&
               !state->font->type0) {
        qw_pdf_encoding_decode(state->font->encoding, data, size, &utf8);
    } else {
        size_t i;
        for (i = 0; i < size; i++) {
            qw_buffer_append_byte(&utf8, data[i] < 0x80u ? data[i] : 0x3Fu);
        }
    }
    if (code_length == 0) {
        code_length = 1;
    }
    while (index < size) {
        uint32_t code = 0;
        size_t i;
        for (i = 0; i < code_length && index < size; i++, index++) {
            code = (code << 8) | data[index];
        }
        advance += qw_pdf_char_width(state->font, code) / 1000.0 * font_size;
        if (code_length == 1 && code == 32u) {
            advance += state->word_spacing;
        }
        advance += state->char_spacing;
    }
    advance *= state->horizontal_scale / 100.0;
    combined = qw_pdf_concat(&state->text_matrix, &state->ctm);
    origin = qw_pdf_apply(&combined, 0, state->rise);
    if (utf8.size > 0) {
        QwPdfTextRun run;
        QwPdfPoint top_left = qw_pdf_apply(&combined, 0, state->rise + font_size * 0.8);
        QwPdfPoint bottom_right =
            qw_pdf_apply(&combined, advance, state->rise - font_size * 0.2);
        memset(&run, 0, sizeof(run));
        run.bbox.x0 = origin.x < top_left.x ? origin.x : top_left.x;
        run.bbox.y0 = origin.y < top_left.y ? origin.y : top_left.y;
        run.bbox.x1 = origin.x > top_left.x ? origin.x : top_left.x;
        run.bbox.y1 = origin.y > top_left.y ? origin.y : top_left.y;
        if (bottom_right.x < run.bbox.x0) {
            run.bbox.x0 = bottom_right.x;
        }
        if (bottom_right.y < run.bbox.y0) {
            run.bbox.y0 = bottom_right.y;
        }
        if (bottom_right.x > run.bbox.x1) {
            run.bbox.x1 = bottom_right.x;
        }
        if (bottom_right.y > run.bbox.y1) {
            run.bbox.y1 = bottom_right.y;
        }
        if (run.bbox.x1 <= run.bbox.x0) {
            run.bbox.x1 = run.bbox.x0 + 1.0;
        }
        if (run.bbox.y1 <= run.bbox.y0) {
            run.bbox.y1 = run.bbox.y0 + 1.0;
        }
        run.font_size = font_size;
        run.color = qw_pdf_rgb_color(state);
        run.text = qw_arena_strndup(extractor->arena, (const char *)utf8.data,
                                    utf8.size);
        run.font_name = state->font != NULL ? state->font->base_name : NULL;
        qw_pdf_push_run(extractor, &run);
    }
    state->text_matrix.e += advance;
    qw_buffer_free(&utf8);
}

/*
 * Decodes a JBIG2Decode image XObject into a grayscale PNG payload. 1 bits are
 * drawn black: this matches Ghostscript, MuPDF and PDF.js, which all treat the
 * decoded JBIG2 page bitmap as already having the final polarity and do not
 * invert it for /BlackIs1 false (the parameter is ignored in practice).
 */
static void qw_pdf_decode_jbig2(QwPdfExtractor *extractor, QwPdfObj *image,
                                QwPdfTextRun *run) {
    QwPdfDocument *document = extractor->document;
    QwPdfObj *params = qw_pdf_stream_dict_get(document, image, "DecodeParms");
    const uint8_t *globals_data = NULL;
    size_t globals_size = 0u;
    size_t width = run->image_width;
    size_t height = run->image_height;
    size_t stride;
    size_t bits_size;
    const uint8_t *raw = NULL;
    size_t raw_size = 0u;
    uint8_t *bits;
    uint8_t *pixels;
    size_t png_bound;
    size_t png_size = 0u;
    uint8_t *png;

    if (width == 0u || height == 0u || width > 262144u || height > 262144u) {
        return;
    }
    if (height > SIZE_MAX / qwbase_ccitt_row_bytes((uint32_t)width)) {
        return;
    }
    stride = qwbase_ccitt_row_bytes((uint32_t)width);
    bits_size = stride * height;
    if (extractor->arena == NULL || bits_size > document->limits.max_memory ||
        width > SIZE_MAX / height) {
        return;
    }
    raw = qw_pdf_stream_raw(document, image, &raw_size);
    if (raw == NULL || raw_size == 0u) {
        return;
    }
    if (params != NULL && params->kind == QW_PDF_DICT) {
        QwPdfObj *globals = qw_pdf_dict_get(document, params, "JBIG2Globals");
        if (globals != NULL) {
            QwBuffer decoded;
            uint8_t *copy;
            qw_buffer_init(&decoded);
            if (qw_pdf_stream_decode(document, globals, &decoded, NULL) !=
                    QW_STATUS_OK ||
                decoded.size > document->limits.max_memory) {
                qw_buffer_free(&decoded);
                if (extractor->report != NULL) {
                    qw_report_add_warning(
                        extractor->report, "pdf/image_jbig2_globals",
                        "the JBIG2 global segment stream could not be decoded",
                        run->image_name);
                }
                return;
            }
            copy = (uint8_t *)qw_arena_alloc(extractor->arena, decoded.size, 1);
            if (copy == NULL) {
                qw_buffer_free(&decoded);
                return;
            }
            {
                size_t copy_size = decoded.size;
                memcpy(copy, decoded.data, copy_size);
                qw_buffer_free(&decoded);
                globals_data = copy;
                globals_size = copy_size;
            }
        }
    }
    bits = (uint8_t *)qw_arena_zalloc(extractor->arena, bits_size, 1);
    pixels = (uint8_t *)qw_arena_alloc(extractor->arena, width * height, 1);
    if (bits == NULL || pixels == NULL) {
        return;
    }
    {
        const uint8_t *input = raw;
        size_t input_size = raw_size;
        uint8_t *combined = NULL;
        if (globals_data != NULL && globals_size != 0u) {
            if (raw_size > document->limits.max_memory ||
                globals_size > document->limits.max_memory - raw_size) {
                return;
            }
            combined = (uint8_t *)qw_arena_alloc(
                extractor->arena, globals_size + raw_size, 1);
            if (combined == NULL) {
                return;
            }
            memcpy(combined, globals_data, globals_size);
            memcpy(combined + globals_size, raw, raw_size);
            input = combined;
            input_size = globals_size + raw_size;
        }
        if (!qwbase_jbig2_decode(input, input_size, (uint32_t)width,
                                 (uint32_t)height, bits, bits_size, NULL,
                                 NULL)) {
            if (extractor->report != NULL) {
                qw_report_add_warning(
                    extractor->report, "pdf/image_jbig2_unsupported",
                    "the JBIG2 image uses unsupported segments or is damaged",
                    run->image_name);
            }
            return;
        }
    }
    {
        size_t row;
        for (row = 0; row < height; row++) {
            const uint8_t *row_bits = bits + row * stride;
            size_t column;
            for (column = 0; column < width; column++) {
                int black =
                    (int)((row_bits[column >> 3] >> (7u - (column & 7u))) & 1u);
                pixels[row * width + column] = black != 0 ? 0u : 255u;
            }
        }
    }
    png_bound = qwbase_png_gray8_bound((uint32_t)width, (uint32_t)height);
    if (png_bound == 0u || png_bound > document->limits.max_memory) {
        return;
    }
    png = (uint8_t *)qw_arena_alloc(extractor->arena, png_bound, 1);
    if (png == NULL) {
        return;
    }
    if (!qwbase_png_encode_gray8(pixels, (uint32_t)width, (uint32_t)height,
                                 png, png_bound, &png_size)) {
        return;
    }
    run->image_data = png;
    run->image_size = png_size;
    run->image_media_type = "image/png";
}

/*
 * Decodes a CCITTFaxDecode image XObject into a grayscale PNG payload for the
 * IR. Group 4 (K < 0) and one-dimensional Group 3 (K == 0) are supported; the
 * two-dimensional Group 3 variant (K > 0) is reported as unsupported.
 */
static void qw_pdf_decode_ccitt(QwPdfExtractor *extractor, QwPdfObj *image,
                                QwPdfTextRun *run) {
    QwPdfDocument *document = extractor->document;
    QwPdfObj *params = qw_pdf_stream_dict_get(document, image, "DecodeParms");
    long long k = 0;
    long long columns;
    long long rows;
    int black_is_1 = 0;
    size_t width;
    size_t height;
    size_t stride;
    size_t bits_size;
    const uint8_t *raw = NULL;
    size_t raw_size = 0u;
    uint8_t *bits;
    uint8_t *pixels;
    size_t png_bound;
    size_t png_size = 0u;
    uint8_t *png;

    if (params != NULL && params->kind == QW_PDF_DICT) {
        QwPdfObj *black_flag =
            qw_pdf_dict_get(document, params, "BlackIs1");
        k = qw_pdf_obj_int(document, qw_pdf_dict_get(document, params, "K"), 0);
        black_is_1 = black_flag != NULL && black_flag->kind == QW_PDF_BOOL &&
                     black_flag->value.boolean;
        columns = qw_pdf_obj_int(
            document, qw_pdf_dict_get(document, params, "Columns"),
            (long long)run->image_width);
        rows = qw_pdf_obj_int(
            document, qw_pdf_dict_get(document, params, "Rows"),
            (long long)run->image_height);
    } else {
        columns = (long long)run->image_width;
        rows = (long long)run->image_height;
    }
    if (k > 0) {
        if (extractor->report != NULL) {
            qw_report_add_warning(
                extractor->report, "pdf/image_ccitt_unsupported",
                "two-dimensional Group 3 image data is not decoded",
                run->image_name);
        }
        return;
    }
    if (columns <= 0 || rows <= 0 || columns > 262144 || rows > 262144) {
        return;
    }
    width = (size_t)columns;
    height = (size_t)rows;
    if (height > SIZE_MAX / qwbase_ccitt_row_bytes((uint32_t)width)) {
        return;
    }
    stride = qwbase_ccitt_row_bytes((uint32_t)width);
    bits_size = stride * height;
    if (extractor->arena == NULL ||
        bits_size > document->limits.max_memory ||
        width > SIZE_MAX / height) {
        return;
    }
    raw = qw_pdf_stream_raw(document, image, &raw_size);
    if (raw == NULL || raw_size == 0u) {
        return;
    }
    bits = (uint8_t *)qw_arena_zalloc(extractor->arena, bits_size, 1);
    pixels = (uint8_t *)qw_arena_alloc(extractor->arena, width * height, 1);
    if (bits == NULL || pixels == NULL) {
        return;
    }
    if (k < 0) {
        if (!qwbase_ccitt_g4_decode(raw, raw_size, (uint32_t)width,
                                    (uint32_t)height, bits, bits_size)) {
            if (extractor->report != NULL) {
                qw_report_add_warning(
                    extractor->report, "pdf/image_ccitt_damaged",
                    "the Group 4 image data could not be decoded",
                    run->image_name);
            }
            return;
        }
    } else if (!qwbase_ccitt_g3_1d_decode(raw, raw_size, (uint32_t)width,
                                          (uint32_t)height, bits,
                                          bits_size)) {
        if (extractor->report != NULL) {
            qw_report_add_warning(
                extractor->report, "pdf/image_ccitt_damaged",
                "the Group 3 image data could not be decoded", run->image_name);
        }
        return;
    }
    {
        size_t row;
        for (row = 0; row < height; row++) {
            const uint8_t *row_bits = bits + row * stride;
            size_t column;
            for (column = 0; column < width; column++) {
                int black =
                    (int)((row_bits[column >> 3] >> (7u - (column & 7u))) & 1u);
                if (!black_is_1) {
                    black = black == 0 ? 1 : 0;
                }
                pixels[row * width + column] = black != 0 ? 0u : 255u;
            }
        }
    }
    png_bound = qwbase_png_gray8_bound((uint32_t)width, (uint32_t)height);
    if (png_bound == 0u || png_bound > document->limits.max_memory) {
        return;
    }
    png = (uint8_t *)qw_arena_alloc(extractor->arena, png_bound, 1);
    if (png == NULL) {
        return;
    }
    if (!qwbase_png_encode_gray8(pixels, (uint32_t)width, (uint32_t)height,
                                 png, png_bound, &png_size)) {
        return;
    }
    run->image_data = png;
    run->image_size = png_size;
    run->image_media_type = "image/png";
}

static void qw_pdf_show_image(QwPdfExtractor *extractor, const char *name) {    QwPdfObj *xobjects = qw_pdf_dict_get(extractor->document,
                                         extractor->resources, "XObject");
    QwPdfObj *image;
    QwPdfObj *subtype;
    QwPdfTextRun run;
    QwPdfMatrix combined;
    QwPdfPoint corners[4];
    size_t i;

    if (xobjects == NULL) {
        return;
    }
    image = qw_pdf_dict_get(extractor->document, xobjects, name);
    if (image == NULL) {
        return;
    }
    subtype = qw_pdf_dict_get(extractor->document, image, "Subtype");
    if (qw_pdf_obj_name(extractor->document, subtype) == NULL ||
        strcmp(qw_pdf_obj_name(extractor->document, subtype), "Image") != 0) {
        return;
    }
    combined = extractor->state.ctm;
    corners[0] = qw_pdf_apply(&combined, 0, 0);
    corners[1] = qw_pdf_apply(&combined, 1, 0);
    corners[2] = qw_pdf_apply(&combined, 0, 1);
    corners[3] = qw_pdf_apply(&combined, 1, 1);
    memset(&run, 0, sizeof(run));
    run.is_image = 1;
    run.image_name = qw_arena_strdup(extractor->arena, name);
    run.image_width = (uint32_t)qw_pdf_obj_int(
        extractor->document, qw_pdf_dict_get(extractor->document, image, "Width"),
        0);
    run.image_height = (uint32_t)qw_pdf_obj_int(
        extractor->document, qw_pdf_dict_get(extractor->document, image, "Height"),
        0);
    {
        QwPdfObj *filter = qw_pdf_stream_dict_get(extractor->document, image,
                                                  "Filter");
        const char *filter_name = qw_pdf_obj_name(extractor->document, filter);
        if (filter_name != NULL &&
            (strcmp(filter_name, "DCTDecode") == 0 ||
             strcmp(filter_name, "DCT") == 0)) {
            run.image_media_type = "image/jpeg";
        } else if (filter_name != NULL &&
                   (strcmp(filter_name, "JPXDecode") == 0)) {
            run.image_media_type = "image/jp2";
        } else if (filter_name != NULL &&
                   (strcmp(filter_name, "CCITTFaxDecode") == 0)) {
            qw_pdf_decode_ccitt(extractor, image, &run);
        } else if (filter_name != NULL &&
                   (strcmp(filter_name, "JBIG2Decode") == 0)) {
            qw_pdf_decode_jbig2(extractor, image, &run);
        }
        if (run.image_media_type != NULL && run.image_data == NULL) {
            size_t image_size = 0u;
            const uint8_t *image_data =
                qw_pdf_stream_raw(extractor->document, image, &image_size);
            if (image_data != NULL && image_size > 0u) {
                run.image_data = image_data;
                run.image_size = image_size;
            }
        }
    }
    run.bbox.x0 = corners[0].x;
    run.bbox.y0 = corners[0].y;
    run.bbox.x1 = corners[0].x;
    run.bbox.y1 = corners[0].y;
    for (i = 1; i < 4; i++) {
        if (corners[i].x < run.bbox.x0) {
            run.bbox.x0 = corners[i].x;
        }
        if (corners[i].y < run.bbox.y0) {
            run.bbox.y0 = corners[i].y;
        }
        if (corners[i].x > run.bbox.x1) {
            run.bbox.x1 = corners[i].x;
        }
        if (corners[i].y > run.bbox.y1) {
            run.bbox.y1 = corners[i].y;
        }
    }
    if (run.bbox.x1 > run.bbox.x0 && run.bbox.y1 > run.bbox.y0) {
        qw_pdf_push_run(extractor, &run);
    }
}

/* --------------------------------------------------------------- tokens --- */

static int qw_pdf_parse_array_operand(QwPdfContentLexer *lexer,
                                      QwPdfOperand *out) {
    size_t capacity = 0;
    size_t count = 0;
    QwPdfOperand *items = NULL;

    lexer->position++; /* '[' */
    for (;;) {
        QwPdfOperand item;
        qw_pdf_skip_space(lexer);
        if (lexer->position >= lexer->size) {
            break;
        }
        if (lexer->data[lexer->position] == ']') {
            lexer->position++;
            break;
        }
        memset(&item, 0, sizeof(item));
        {
            uint8_t c = lexer->data[lexer->position];
            if (c == '(') {
                item.kind = 2;
                if (!qw_pdf_read_literal(lexer, &item.string,
                                         &item.string_size)) {
                    break;
                }
            } else if (c == '<') {
                item.kind = 2;
                if (!qw_pdf_read_hex(lexer, &item.string, &item.string_size)) {
                    break;
                }
            } else if (c == '/') {
                item.kind = 1;
                item.name = qw_pdf_read_name(lexer);
            } else {
                double number = 0;
                if (!qw_pdf_read_number(lexer, &number)) {
                    /* Skip an unknown token. */
                    char token[32];
                    if (!qw_pdf_read_token_text(lexer, token, sizeof(token))) {
                        lexer->position++;
                    }
                    continue;
                }
                item.kind = 0;
                item.number = number;
            }
        }
        if (count == capacity) {
            size_t grown = capacity ? capacity * 2u : 8u;
            QwPdfOperand *next = (QwPdfOperand *)qw_arena_alloc(
                lexer->arena, grown * sizeof(QwPdfOperand), sizeof(void *));
            if (next == NULL) {
                break;
            }
            if (items != NULL) {
                memcpy(next, items, count * sizeof(QwPdfOperand));
            }
            items = next;
            capacity = grown;
        }
        items[count++] = item;
    }
    out->kind = 3;
    out->array = items;
    out->array_count = count;
    return 1;
}

static void qw_pdf_execute(QwPdfExtractor *extractor, const char *operator_name,
                           QwPdfOperand *operands, size_t count) {
    QwPdfGState *state = &extractor->state;

    if (strcmp(operator_name, "q") == 0) {
        if (extractor->stack_depth < 32) {
            extractor->stack[extractor->stack_depth++] = *state;
        }
        return;
    }
    if (strcmp(operator_name, "Q") == 0) {
        if (extractor->stack_depth > 0) {
            *state = extractor->stack[--extractor->stack_depth];
        }
        return;
    }
    if (strcmp(operator_name, "cm") == 0 && count >= 6) {
        QwPdfMatrix matrix;
        matrix.a = operands[count - 6].number;
        matrix.b = operands[count - 5].number;
        matrix.c = operands[count - 4].number;
        matrix.d = operands[count - 3].number;
        matrix.e = operands[count - 2].number;
        matrix.f = operands[count - 1].number;
        state->ctm = qw_pdf_concat(&matrix, &state->ctm);
        return;
    }
    if (strcmp(operator_name, "BT") == 0) {
        state->text_matrix = qw_pdf_matrix_identity();
        state->line_matrix = qw_pdf_matrix_identity();
        return;
    }
    if (strcmp(operator_name, "ET") == 0) {
        return;
    }
    if (strcmp(operator_name, "Tf") == 0 && count >= 2) {
        const char *name = operands[count - 2].name;
        state->font_size = operands[count - 1].number;
        if (name != NULL) {
            QwPdfFont *font = qw_pdf_find_font(extractor, name);
            if (font == NULL) {
                font = qw_pdf_load_font(extractor, name);
            }
            state->font = font;
        }
        return;
    }
    if (strcmp(operator_name, "Td") == 0 && count >= 2) {
        state->line_matrix.e += operands[count - 2].number;
        state->line_matrix.f += operands[count - 1].number;
        state->text_matrix = state->line_matrix;
        return;
    }
    if (strcmp(operator_name, "TD") == 0 && count >= 2) {
        state->leading = -operands[count - 1].number;
        state->line_matrix.e += operands[count - 2].number;
        state->line_matrix.f += operands[count - 1].number;
        state->text_matrix = state->line_matrix;
        return;
    }
    if (strcmp(operator_name, "Tm") == 0 && count >= 6) {
        QwPdfMatrix matrix;
        matrix.a = operands[count - 6].number;
        matrix.b = operands[count - 5].number;
        matrix.c = operands[count - 4].number;
        matrix.d = operands[count - 3].number;
        matrix.e = operands[count - 2].number;
        matrix.f = operands[count - 1].number;
        state->text_matrix = matrix;
        state->line_matrix = matrix;
        return;
    }
    if (strcmp(operator_name, "T*") == 0) {
        state->line_matrix.f -= state->leading;
        state->text_matrix = state->line_matrix;
        return;
    }
    if (strcmp(operator_name, "TL") == 0 && count >= 1) {
        state->leading = operands[count - 1].number;
        return;
    }
    if (strcmp(operator_name, "Tc") == 0 && count >= 1) {
        state->char_spacing = operands[count - 1].number;
        return;
    }
    if (strcmp(operator_name, "Tw") == 0 && count >= 1) {
        state->word_spacing = operands[count - 1].number;
        return;
    }
    if (strcmp(operator_name, "Tz") == 0 && count >= 1) {
        state->horizontal_scale = operands[count - 1].number;
        return;
    }
    if (strcmp(operator_name, "Ts") == 0 && count >= 1) {
        state->rise = operands[count - 1].number;
        return;
    }
    if ((strcmp(operator_name, "Tj") == 0 ||
         strcmp(operator_name, "'") == 0 ||
         strcmp(operator_name, "\"") == 0) &&
        count >= 1) {
        const QwPdfOperand *operand = &operands[count - 1];
        if (strcmp(operator_name, "'") == 0) {
            state->line_matrix.f -= state->leading;
            state->text_matrix = state->line_matrix;
        } else if (strcmp(operator_name, "\"") == 0 && count >= 3) {
            state->word_spacing = operands[count - 3].number;
            state->char_spacing = operands[count - 2].number;
            state->line_matrix.f -= state->leading;
            state->text_matrix = state->line_matrix;
            operand = &operands[count - 1];
        }
        if (operand->kind == 2) {
            qw_pdf_show_string(extractor, operand->string, operand->string_size);
        }
        return;
    }
    if (strcmp(operator_name, "TJ") == 0 && count >= 1 &&
        operands[count - 1].kind == 3) {
        const QwPdfOperand *array = &operands[count - 1];
        size_t i;
        for (i = 0; i < array->array_count; i++) {
            const QwPdfOperand *item = &array->array[i];
            if (item->kind == 2) {
                qw_pdf_show_string(extractor, item->string, item->string_size);
            } else if (item->kind == 0) {
                double adjustment = -item->number / 1000.0 *
                                    (state->font_size > 0 ? state->font_size : 10.0) *
                                    (state->horizontal_scale / 100.0);
                state->text_matrix.e += adjustment;
            }
        }
        return;
    }
    if (strcmp(operator_name, "Do") == 0 && count >= 1 &&
        operands[count - 1].kind == 1) {
        qw_pdf_show_image(extractor, operands[count - 1].name);
        return;
    }
    if (strcmp(operator_name, "g") == 0 && count >= 1) {
        state->fill[0] = operands[count - 1].number;
        state->fill_components = 1;
        return;
    }
    if (strcmp(operator_name, "rg") == 0 && count >= 3) {
        state->fill[0] = operands[count - 3].number;
        state->fill[1] = operands[count - 2].number;
        state->fill[2] = operands[count - 1].number;
        state->fill_components = 3;
        return;
    }
    if (strcmp(operator_name, "k") == 0 && count >= 4) {
        state->fill[0] = operands[count - 4].number;
        state->fill[1] = operands[count - 3].number;
        state->fill[2] = operands[count - 2].number;
        state->fill[3] = operands[count - 1].number;
        state->fill_components = 4;
        return;
    }
    if (strcmp(operator_name, "BI") == 0) {
        /* Skip inline image data up to EI. */
        return;
    }
}

int qw_pdf_extract_text(QwPdfDocument *document, const QwPdfPage *page,
                        QwArena *arena, QwPdfPageText *text, QwReport *report) {
    QwPdfExtractor extractor;
    QwPdfContentLexer lexer;
    QwPdfOperand operands[64];
    size_t operand_count = 0;
    size_t guard = 0;

    if (document == NULL || page == NULL || arena == NULL || text == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    memset(&extractor, 0, sizeof(extractor));
    extractor.document = document;
    extractor.arena = arena;
    extractor.report = report;
    extractor.page = page;
    extractor.resources = page->resources;
    extractor.state.ctm = qw_pdf_matrix_identity();
    extractor.state.text_matrix = qw_pdf_matrix_identity();
    extractor.state.line_matrix = qw_pdf_matrix_identity();
    extractor.state.font_size = 10.0;
    extractor.state.horizontal_scale = 100.0;
    extractor.state.fill_components = 1;
    extractor.state.fill[0] = 0.0;

    lexer.data = page->content.data;
    lexer.size = page->content.size;
    lexer.position = 0;
    lexer.arena = arena;

    while (lexer.position < lexer.size && guard < 2000000u) {
        QwPdfOperand operand;
        char token[32];
        uint8_t c;

        guard++;
        qw_pdf_skip_space(&lexer);
        if (lexer.position >= lexer.size) {
            break;
        }
        c = lexer.data[lexer.position];
        if (c == '(') {
            memset(&operand, 0, sizeof(operand));
            operand.kind = 2;
            if (!qw_pdf_read_literal(&lexer, &operand.string,
                                     &operand.string_size)) {
                break;
            }
            if (operand_count < 64) {
                operands[operand_count++] = operand;
            }
            continue;
        }
        if (c == '<' && lexer.position + 1u < lexer.size &&
            lexer.data[lexer.position + 1u] == '<') {
            /* Dictionary operand: skip it (BDC/DP and marked content). */
            int depth = 0;
            while (lexer.position < lexer.size) {
                if (lexer.data[lexer.position] == '<' &&
                    lexer.position + 1u < lexer.size &&
                    lexer.data[lexer.position + 1u] == '<') {
                    depth++;
                    lexer.position += 2u;
                    continue;
                }
                if (lexer.data[lexer.position] == '>' &&
                    lexer.position + 1u < lexer.size &&
                    lexer.data[lexer.position + 1u] == '>') {
                    depth--;
                    lexer.position += 2u;
                    if (depth <= 0) {
                        break;
                    }
                    continue;
                }
                lexer.position++;
            }
            continue;
        }
        if (c == '<') {
            memset(&operand, 0, sizeof(operand));
            operand.kind = 2;
            if (!qw_pdf_read_hex(&lexer, &operand.string,
                                 &operand.string_size)) {
                break;
            }
            if (operand_count < 64) {
                operands[operand_count++] = operand;
            }
            continue;
        }
        if (c == '[') {
            memset(&operand, 0, sizeof(operand));
            qw_pdf_parse_array_operand(&lexer, &operand);
            if (operand_count < 64) {
                operands[operand_count++] = operand;
            }
            continue;
        }
        if (c == '/') {
            memset(&operand, 0, sizeof(operand));
            operand.kind = 1;
            operand.name = qw_pdf_read_name(&lexer);
            if (operand_count < 64) {
                operands[operand_count++] = operand;
            }
            continue;
        }
        if (c == '+' || c == '-' || c == '.' || (c >= '0' && c <= '9')) {
            double number = 0;
            memset(&operand, 0, sizeof(operand));
            if (!qw_pdf_read_number(&lexer, &number)) {
                lexer.position++;
                continue;
            }
            operand.kind = 0;
            operand.number = number;
            if (operand_count < 64) {
                operands[operand_count++] = operand;
            }
            continue;
        }
        if (qw_pdf_read_token_text(&lexer, token, sizeof(token))) {
            if (strcmp(token, "BI") == 0) {
                /* Inline image: skip to the EI operator. */
                size_t search = lexer.position;
                while (search + 2u < lexer.size) {
                    if ((lexer.data[search] == 'E' || lexer.data[search] == 'e') &&
                        (lexer.data[search + 1u] == 'I' ||
                         lexer.data[search + 1u] == 'i') &&
                        (search == 0 || qw_pdf_is_space(lexer.data[search - 1u])) &&
                        (search + 2u >= lexer.size ||
                         qw_pdf_is_space(lexer.data[search + 2u]))) {
                        search += 2u;
                        break;
                    }
                    search++;
                }
                lexer.position = search;
                operand_count = 0;
                continue;
            }
            qw_pdf_execute(&extractor, token, operands, operand_count);
            operand_count = 0;
            continue;
        }
        lexer.position++;
    }

    text->runs = extractor.runs;
    text->run_count = extractor.run_count;
    return QW_STATUS_OK;
}
