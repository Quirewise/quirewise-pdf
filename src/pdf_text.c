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

/* Pre-multiplies a translation in text space, so scaled text matrices
 * (Tm 10 0 0 10 ...) advance by the same distance they draw. */
static void qw_pdf_matrix_translate(QwPdfMatrix *matrix, double tx, double ty) {
    matrix->e += tx * matrix->a + ty * matrix->c;
    matrix->f += tx * matrix->b + ty * matrix->d;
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
    const uint8_t *embed_data;
    size_t embed_size;
    uint16_t units_per_em;
    int is_cff;
    const uint8_t *cff_data;
    size_t cff_size;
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
    int font_is_type3;
    QwPdfObj *font_dict;
    QwPdfObj *font_char_procs;
    QwPdfObj *font_encoding;
    double font_matrix[6];
    double char_spacing;
    double word_spacing;
    double horizontal_scale;
    double leading;
    double rise;
    double fill[4];
    int fill_components;
    double stroke[4];
    int stroke_components;
    double line_width;
    int dash_count;
    double dash[16];
    double dash_phase;
    int has_clip;
    double clip_x0;
    double clip_y0;
    double clip_x1;
    double clip_y1;
    const uint8_t *pattern_tiles; /* RGB tiles, one per pattern colour */
    uint32_t pattern_width;
    uint32_t pattern_height;
    int pattern_count;
} QwPdfGState;

typedef struct QwPdfPathState {
    QwPdfPoint points[8192];
    size_t count;
    size_t subpath_start[256];
    size_t subpath_count;
    int has_current;
    double current_x;
    double current_y;
} QwPdfPathState;

typedef struct QwPdfExtractor {
    QwPdfDocument *document;
    QwArena *arena;
    QwReport *report;
    const QwPdfPage *page;
    QwPdfObj *resources;
    unsigned text_flags;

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
    QwPdfPathState path;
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

void qw_pdf_clear_font_cache(QwPdfDocument *document) {
    if (document != NULL) {
        document->font_cache = NULL;
    }
}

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
    font->embed_data = NULL;
    font->embed_size = 0u;
    font->units_per_em = 1000u;
    font->is_cff = 0;
    font->cff_data = NULL;
    font->cff_size = 0u;
    {
        QwPdfObj *descriptor = qw_pdf_resolve(
            extractor->document,
            qw_pdf_dict_get(extractor->document, font_dict, "FontDescriptor"));
        QwPdfObj *file = NULL;
        if (descriptor != NULL) {
            file = qw_pdf_resolve(extractor->document,
                                  qw_pdf_dict_get(extractor->document,
                                                  descriptor, "FontFile2"));
            if (file == NULL) {
                file = qw_pdf_resolve(extractor->document,
                                      qw_pdf_dict_get(extractor->document,
                                                      descriptor,
                                                      "FontFile3"));
            }
        }
        if (file != NULL) {
            QwBuffer decoded;
            QwError error;
            qw_buffer_init(&decoded);
            qw_error_clear(&error);
            if (qw_pdf_stream_decode(extractor->document, file, &decoded,
                                     &error) == QW_STATUS_OK &&
                decoded.size > 0u) {
                uint8_t *copy = (uint8_t *)qw_arena_alloc(
                    extractor->arena, decoded.size, 1);
                if (copy != NULL) {
                    memcpy(copy, decoded.data, decoded.size);
                    font->embed_data = copy;
                    font->embed_size = decoded.size;
                    font->units_per_em =
                        qw_pdf_glyph_units_per_em(copy, decoded.size);
                    /* Detect a CFF program: bare Type1C starts with version 1,
                     * OpenType containers carry a "CFF " table. */
                    if (decoded.size > 4u && copy[0] == 1u) {
                        font->is_cff = 1;
                        font->cff_data = copy;
                        font->cff_size = decoded.size;
                    } else if (decoded.size > 12u &&
                               memcmp(copy, "OTTO", 4u) == 0) {
                        uint16_t table_count =
                            (uint16_t)((copy[4] << 8) | copy[5]);
                        uint16_t table_index;
                        for (table_index = 0u; table_index < table_count;
                             ++table_index) {
                            size_t record = 12u + (size_t)table_index * 16u;
                            if (record + 16u > decoded.size) {
                                break;
                            }
                            if (memcmp(copy + record, "CFF ", 4u) != 0) {
                                continue;
                            }
                            {
                                uint32_t offset =
                                    ((uint32_t)copy[record + 8u] << 24) |
                                    ((uint32_t)copy[record + 9u] << 16) |
                                    ((uint32_t)copy[record + 10u] << 8) |
                                    (uint32_t)copy[record + 11u];
                                uint32_t length =
                                    ((uint32_t)copy[record + 12u] << 24) |
                                    ((uint32_t)copy[record + 13u] << 16) |
                                    ((uint32_t)copy[record + 14u] << 8) |
                                    (uint32_t)copy[record + 15u];
                                if ((size_t)offset <= decoded.size &&
                                    (size_t)length <=
                                        decoded.size - offset) {
                                    font->is_cff = 1;
                                    font->cff_data = copy + offset;
                                    font->cff_size = length;
                                }
                            }
                            break;
                        }
                    }
                }
            }
            qw_buffer_free(&decoded);
        }
    }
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

/* A run that is nothing but spaces must not become its own text run: the flow
 * projection already separates runs with a space, so a separate space run
 * would double it. Fold it into the preceding run instead. */
static int qw_pdf_run_is_spaces(const QwPdfTextRun *run) {
    const char *text = run->text;
    if (text == NULL || text[0] == '\0') {
        return 0;
    }
    while (*text != '\0') {
        if (*text != ' ') {
            return 0;
        }
        text++;
    }
    return 1;
}

static int qw_pdf_push_run(QwPdfExtractor *extractor, const QwPdfTextRun *run) {
    if (qw_pdf_run_is_spaces(run) && extractor->run_count > 0u) {
        QwPdfTextRun *previous = &extractor->runs[extractor->run_count - 1u];
        if (previous->text != NULL && previous->text[0] != '\0') {
            size_t length = strlen(previous->text);
            if (previous->text[length - 1u] != ' ') {
                char *merged = (char *)qw_arena_alloc(extractor->arena,
                                                     length + 2u, 1);
                if (merged != NULL) {
                    memcpy(merged, previous->text, length);
                    merged[length] = ' ';
                    merged[length + 1u] = '\0';
                    previous->text = merged;
                    if (run->bbox.x1 > previous->bbox.x1) {
                        previous->bbox.x1 = run->bbox.x1;
                    }
                    if (run->bbox.y1 > previous->bbox.y1) {
                        previous->bbox.y1 = run->bbox.y1;
                    }
                }
            }
            return QW_STATUS_OK;
        }
    }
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

static uint32_t qw_pdf_rgb_stroke_color(const QwPdfGState *state) {
    double r = 0;
    double g = 0;
    double b = 0;
    if (state->stroke_components == 1) {
        r = g = b = state->stroke[0];
    } else if (state->stroke_components == 3) {
        r = state->stroke[0];
        g = state->stroke[1];
        b = state->stroke[2];
    } else if (state->stroke_components == 4) {
        double k = state->stroke[3];
        r = (1.0 - state->stroke[0]) * (1.0 - k);
        g = (1.0 - state->stroke[1]) * (1.0 - k);
        b = (1.0 - state->stroke[2]) * (1.0 - k);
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

/* Forward declaration: the path painter lives further down the file. */
static void qw_pdf_paint_shape2(QwPdfExtractor *extractor,
                                const QwPdfPoint *fill_points,
                                const size_t *fill_start,
                                size_t fill_subpaths, size_t fill_total,
                                int even_odd, int have_fill,
                                const QwPdfPoint *stroke_points,
                                const size_t *stroke_start,
                                size_t stroke_subpaths, size_t stroke_total,
                                uint32_t fill_colour, uint32_t stroke_colour,
                                double min_x, double min_y, double max_x,
                                double max_y);

/* Renders one embedded TrueType glyph by flattening its contours into a path
 * and filling it with 4x supersampling. */
static void qw_pdf_render_ttf_glyph(QwPdfExtractor *extractor, uint32_t gid) {
    QwPdfGState *state = &extractor->state;
    QwPdfGlyphOutline outline;
    QwPdfPoint points[4096];
    size_t subpath_start[64];
    size_t subpath_count = 0u;
    size_t total = 0u;
    double scale;
    double m[6];
    QwPdfMatrix combined;
    size_t contour;
    size_t start = 0u;
    double min_x = 0.0;
    double min_y = 0.0;
    double max_x = 0.0;
    double max_y = 0.0;

    if (state->font == NULL || state->font->embed_data == NULL ||
        state->font->embed_size == 0u) {
        return;
    }
    if (!qw_pdf_glyph_outline(state->font->embed_data,
                              state->font->embed_size, gid, &outline)) {
        return;
    }
    if (outline.count == 0u || outline.contour_count == 0u) {
        qw_pdf_glyph_outline_free(&outline);
        return;
    }
    scale = (state->font_size > 0.0 ? state->font_size : 1.0) /
            (double)(state->font->units_per_em ? state->font->units_per_em
                                               : 1000u);
    combined = qw_pdf_concat(&state->text_matrix, &state->ctm);
    {
        size_t index;
        double base[6];
        base[0] = combined.a * scale;
        base[1] = combined.b * scale;
        base[2] = combined.c * scale;
        base[3] = combined.d * scale;
        base[4] = combined.e;
        base[5] = combined.f;
        for (index = 0u; index < 6u; ++index) {
            m[index] = base[index];
        }
    }
    for (contour = 0u; contour < outline.contour_count; ++contour) {
        size_t end = outline.contour_end[contour];
        size_t index;
        int has_points = 0;
        size_t contour_start = total;
        if (end <= start) {
            start = end + 1u;
            continue;
        }
        for (index = start; index <= end && index < outline.count; ++index) {
            double x = (double)outline.x[index];
            double y = (double)outline.y[index];
            double dx = m[0] * x + m[2] * y + m[4];
            double dy = m[1] * x + m[3] * y + m[5];
            if (!outline.on_curve[index]) {
                /* Off-curve points are control points: approximate the
                 * quadratic by sampling it together with its neighbours in
                 * the second pass below. */
                continue;
            }
            (void)has_points;
            if (total < 4096u) {
                points[total].x = dx;
                points[total].y = dy;
                total++;
            }
        }
        (void)contour_start;
        start = end + 1u;
    }
    /* Second pass: replace on-curve-only polygons with flattened quadratic
     * outlines. This keeps the first pass simple but correct. */
    total = 0u;
    subpath_count = 0u;
    start = 0u;
    for (contour = 0u; contour < outline.contour_count; ++contour) {
        size_t end = outline.contour_end[contour];
        size_t index;
        size_t first;
        double prev_x = 0.0;
        double prev_y = 0.0;
        int have_prev = 0;
        if (end <= start || end >= outline.count) {
            start = end + 1u;
            continue;
        }
        if (subpath_count >= 64u) {
            break;
        }
        subpath_start[subpath_count++] = total;
        /* Find a starting on-curve point; if none, start at the midpoint. */
        first = start;
        for (index = start; index <= end; ++index) {
            if (outline.on_curve[index]) {
                first = index;
                break;
            }
        }
        {
            size_t offset;
            for (offset = 0u; offset <= end - start; ++offset) {
                index = start + (first - start + offset) %
                                     (end - start + 1u);
                {
                    double gx = (double)outline.x[index];
                    double gy = (double)outline.y[index];
                    double dx = m[0] * gx + m[2] * gy + m[4];
                    double dy = m[1] * gx + m[3] * gy + m[5];
                    if (outline.on_curve[index]) {
                        if (total < 4096u) {
                            points[total].x = dx;
                            points[total].y = dy;
                            total++;
                        }
                        prev_x = dx;
                        prev_y = dy;
                        have_prev = 1;
                    } else if (have_prev) {
                        /* Sample the quadratic from prev via this control
                         * point to the next point (on or off curve). */
                        size_t next = start + (index - start + 1u) %
                                                 (end - start + 1u);
                        double ngx = (double)outline.x[next];
                        double ngy = (double)outline.y[next];
                        double ndx = m[0] * ngx + m[2] * ngy + m[4];
                        double ndy = m[1] * ngx + m[3] * ngy + m[5];
                        int step;
                        for (step = 1; step <= 8; ++step) {
                            double t = (double)step / 8.0;
                            double u = 1.0 - t;
                            double qx = u * u * prev_x + 2.0 * u * t * dx +
                                        t * t * ndx;
                            double qy = u * u * prev_y + 2.0 * u * t * dy +
                                        t * t * ndy;
                            if (total < 4096u) {
                                points[total].x = qx;
                                points[total].y = qy;
                                total++;
                            }
                        }
                    }
                }
            }
        }
        start = end + 1u;
    }
    if (total < 3u || subpath_count == 0u) {
        qw_pdf_glyph_outline_free(&outline);
        return;
    }
    min_x = max_x = points[0].x;
    min_y = max_y = points[0].y;
    {
        size_t index;
        for (index = 0u; index < total; ++index) {
            if (points[index].x < min_x) min_x = points[index].x;
            if (points[index].x > max_x) max_x = points[index].x;
            if (points[index].y < min_y) min_y = points[index].y;
            if (points[index].y > max_y) max_y = points[index].y;
        }
    }
    qw_pdf_paint_shape2(extractor, points, subpath_start, subpath_count, total,
                        0, 1, NULL, NULL, 0u, 0u,
                        qw_pdf_rgb_color(state), 0u, min_x, min_y, max_x,
                        max_y);
    qw_pdf_glyph_outline_free(&outline);
}


/* Glyph names for the printable ASCII range (WinAnsi codes 32..126). */
static const char *const qw_pdf_ascii_glyph_names[95] = {
    "space", "exclam", "quotedbl", "numbersign", "dollar", "percent",
    "ampersand", "quotesingle", "parenleft", "parenright", "asterisk", "plus",
    "comma", "hyphen", "period", "slash", "zero", "one", "two", "three",
    "four", "five", "six", "seven", "eight", "nine", "colon", "semicolon",
    "less", "equal", "greater", "question", "at", "A", "B", "C", "D", "E",
    "F", "G", "H", "I", "J", "K", "L", "M", "N", "O", "P", "Q", "R", "S",
    "T", "U", "V", "W", "X", "Y", "Z", "bracketleft", "backslash",
    "bracketright", "asciicircum", "underscore", "grave", "a", "b", "c", "d",
    "e", "f", "g", "h", "i", "j", "k", "l", "m", "n", "o", "p", "q", "r",
    "s", "t", "u", "v", "w", "x", "y", "z", "braceleft", "bar", "braceright",
    "asciitilde"};

static const char *qw_pdf_type3_glyph_name(QwPdfDocument *document,
                                           QwPdfObj *encoding, uint32_t code);

static const char *qw_pdf_cff_code_name(QwPdfExtractor *extractor,
                                        uint32_t code) {
    QwPdfGState *state = &extractor->state;
    QwPdfObj *encoding;
    const char *name;
    if (state->font == NULL) {
        return NULL;
    }
    encoding = qw_pdf_dict_get(extractor->document, state->font->dict,
                               "Encoding");
    name = qw_pdf_type3_glyph_name(extractor->document, encoding, code);
    if (name != NULL) {
        return name;
    }
    if (code >= 32u && code <= 126u) {
        return qw_pdf_ascii_glyph_names[code - 32u];
    }
    return NULL;
}

/* Renders one CFF glyph through the shared path painter (already flattened). */
static void qw_pdf_render_cff_glyph(QwPdfExtractor *extractor, uint32_t gid) {
    QwPdfGState *state = &extractor->state;
    QwPdfCffGlyph glyph;
    QwPdfPoint points[4096];
    size_t subpath_start[64];
    size_t subpath_count = 0u;
    size_t total = 0u;
    double scale;
    double matrix_a = 0.001;
    double matrix_d = 0.001;
    QwPdfMatrix combined;
    double m[6];
    size_t contour;
    size_t start = 0u;
    double min_x = 0.0;
    double min_y = 0.0;
    double max_x = 0.0;
    double max_y = 0.0;

    if (state->font == NULL || state->font->cff_data == NULL ||
        state->font->cff_size == 0u) {
        return;
    }
    if (!qw_pdf_cff_glyph_outline(state->font->cff_data,
                                  state->font->cff_size, gid, &glyph)) {
        return;
    }
    if (glyph.count == 0u || glyph.contour_count == 0u) {
        qw_pdf_cff_glyph_free(&glyph);
        return;
    }
    qw_pdf_cff_font_matrix(state->font->cff_data, state->font->cff_size,
                           &matrix_a, &matrix_d);
    scale = (state->font_size > 0.0 ? state->font_size : 1.0);
    combined = qw_pdf_concat(&state->text_matrix, &state->ctm);
    m[0] = combined.a * matrix_a * scale;
    m[1] = combined.b * matrix_a * scale;
    m[2] = combined.c * matrix_d * scale;
    m[3] = combined.d * matrix_d * scale;
    m[4] = combined.e;
    m[5] = combined.f;
    for (contour = 0u; contour < glyph.contour_count; ++contour) {
        size_t end = glyph.contour_end[contour];
        size_t index;
        if (end < start || end >= glyph.count || subpath_count >= 64u) {
            start = end + 1u;
            continue;
        }
        subpath_start[subpath_count++] = total;
        for (index = start; index <= end && total < 4096u; ++index) {
            double x = (double)glyph.x[index];
            double y = (double)glyph.y[index];
            points[total].x = m[0] * x + m[2] * y + m[4];
            points[total].y = m[1] * x + m[3] * y + m[5];
            total++;
        }
        start = end + 1u;
    }
    qw_pdf_cff_glyph_free(&glyph);
    if (total < 3u || subpath_count == 0u) {
        return;
    }
    min_x = max_x = points[0].x;
    min_y = max_y = points[0].y;
    {
        size_t index;
        for (index = 0u; index < total; ++index) {
            if (points[index].x < min_x) min_x = points[index].x;
            if (points[index].x > max_x) max_x = points[index].x;
            if (points[index].y < min_y) min_y = points[index].y;
            if (points[index].y > max_y) max_y = points[index].y;
        }
    }
    qw_pdf_paint_shape2(extractor, points, subpath_start, subpath_count, total,
                        0, 1, NULL, NULL, 0u, 0u,
                        qw_pdf_rgb_color(state), 0u, min_x, min_y, max_x,
                        max_y);
}

/* Resolves a glyph name for a Type3 character code from /Encoding. */
static const char *qw_pdf_type3_glyph_name(QwPdfDocument *document,
                                           QwPdfObj *encoding,
                                           uint32_t target_code) {
    QwPdfObj *differences;
    size_t index;
    uint32_t current = 0u;
    if (encoding == NULL) {
        return NULL;
    }
    encoding = qw_pdf_resolve(document, encoding);
    if (encoding == NULL || encoding->kind != QW_PDF_DICT) {
        return NULL;
    }
    differences = qw_pdf_dict_get(document, encoding, "Differences");
    if (differences == NULL || differences->kind != QW_PDF_ARRAY) {
        return NULL;
    }
    for (index = 0u; index < differences->value.array.count; ++index) {
        QwPdfObj *item =
            qw_pdf_resolve(document, differences->value.array.items[index]);
        if (item == NULL) {
            continue;
        }
        if (item->kind == QW_PDF_INT || item->kind == QW_PDF_REAL) {
            current = (uint32_t)qw_pdf_obj_int(document, item, 0);
            continue;
        }
        if (item->kind == QW_PDF_NAME) {
            const char *name = qw_pdf_obj_name(document, item);
            if (name != NULL) {
                if (current == target_code) {
                    return name;
                }
                current++;
            }
        }
    }
    return NULL;
}

/* Renders one Type3 glyph by extracting its CharProc stream on a synthetic
 * page and compositing the resulting blocks at the text position. */
static void qw_pdf_render_type3_glyph(QwPdfExtractor *extractor,
                                      uint32_t code) {
    QwPdfGState *state = &extractor->state;
    QwPdfObj *char_procs;
    QwPdfObj *bbox;
    QwPdfObj *glyph;
    QwPdfPage glyph_page;
    QwPdfPageText text;
    const char *glyph_name;
    double font_size;
    double font_matrix[6];
    QwPdfMatrix text_to_device;
    QwBuffer decoded;
    QwError error;
    size_t run_index;

    if (state->font_char_procs == NULL) {
        return;
    }
    glyph_name = qw_pdf_type3_glyph_name(extractor->document,
                                        state->font_encoding, code);
    if (glyph_name == NULL) {
        return;
    }
    char_procs = qw_pdf_resolve(extractor->document, state->font_char_procs);
    if (char_procs == NULL) {
        return;
    }
    glyph = qw_pdf_resolve(extractor->document,
                           qw_pdf_dict_get(extractor->document, char_procs,
                                           glyph_name));
    if (glyph == NULL) {
        return;
    }
    bbox = qw_pdf_resolve(extractor->document,
                          qw_pdf_dict_get(extractor->document, state->font_dict,
                                          "FontBBox"));
    memset(&glyph_page, 0, sizeof(glyph_page));
    glyph_page.resources = extractor->resources;
    glyph_page.media_x0 = 0.0;
    glyph_page.media_y0 = 0.0;
    glyph_page.media_x1 = 1000.0;
    glyph_page.media_y1 = 1000.0;
    if (bbox != NULL && bbox->kind == QW_PDF_ARRAY &&
        bbox->value.array.count == 4u) {
        double bx0 = qw_pdf_obj_number(extractor->document,
                                       qw_pdf_array_get(extractor->document,
                                                        bbox, 0), 0.0);
        double by0 = qw_pdf_obj_number(extractor->document,
                                       qw_pdf_array_get(extractor->document,
                                                        bbox, 1), 0.0);
        double bx1 = qw_pdf_obj_number(extractor->document,
                                       qw_pdf_array_get(extractor->document,
                                                        bbox, 2), 1000.0);
        double by1 = qw_pdf_obj_number(extractor->document,
                                       qw_pdf_array_get(extractor->document,
                                                        bbox, 3), 1000.0);
        if (bx1 > bx0 && by1 > by0) {
            glyph_page.media_x0 = bx0;
            glyph_page.media_y0 = by0;
            glyph_page.media_x1 = bx1;
            glyph_page.media_y1 = by1;
        }
    }
    qw_buffer_init(&glyph_page.content);
    qw_buffer_init(&decoded);
    qw_error_clear(&error);
    {
        int decode_status =
            qw_pdf_stream_decode(extractor->document, glyph, &decoded, &error);
        if (decode_status != QW_STATUS_OK) {
            qw_buffer_free(&decoded);
            qw_buffer_free(&glyph_page.content);
            return;
        }
    }
    if (qw_buffer_append(&glyph_page.content, decoded.data, decoded.size) !=
        QW_STATUS_OK) {
        qw_buffer_free(&decoded);
        qw_buffer_free(&glyph_page.content);
        return;
    }
    qw_buffer_free(&decoded);
    memset(&text, 0, sizeof(text));
    {
        int extract_status =
            qw_pdf_extract_text(extractor->document, &glyph_page,
                                extractor->arena, &text, NULL);
        if (extract_status != QW_STATUS_OK) {
            qw_buffer_free(&glyph_page.content);
            return;
        }
    }
    qw_buffer_free(&glyph_page.content);
    font_size = state->font_size > 0.0 ? state->font_size : 1.0;
    {
        size_t index;
        for (index = 0u; index < 6u; ++index) {
            font_matrix[index] = state->font_matrix[index] * font_size;
        }
    }
    text_to_device = qw_pdf_concat(&state->text_matrix, &state->ctm);
    for (run_index = 0u; run_index < text.run_count; ++run_index) {
        const QwPdfTextRun *run = &text.runs[run_index];
        QwPdfTextRun mapped;
        QwPdfPoint corners[4];
        double m[6];
        size_t corner;
        if (!run->is_image || run->image_data == NULL ||
            run->image_media_type == NULL) {
            continue;
        }
        /* glyph space -> text space -> device space */
        m[0] = font_matrix[0] * text_to_device.a +
               font_matrix[1] * text_to_device.c;
        m[1] = font_matrix[0] * text_to_device.b +
               font_matrix[1] * text_to_device.d;
        m[2] = font_matrix[2] * text_to_device.a +
               font_matrix[3] * text_to_device.c;
        m[3] = font_matrix[2] * text_to_device.b +
               font_matrix[3] * text_to_device.d;
        m[4] = font_matrix[4] * text_to_device.a +
               font_matrix[5] * text_to_device.c + text_to_device.e;
        m[5] = font_matrix[4] * text_to_device.b +
               font_matrix[5] * text_to_device.d + text_to_device.f;
        corners[0].x = m[0] * run->bbox.x0 + m[2] * run->bbox.y0 + m[4];
        corners[0].y = m[1] * run->bbox.x0 + m[3] * run->bbox.y0 + m[5];
        corners[1].x = m[0] * run->bbox.x1 + m[2] * run->bbox.y0 + m[4];
        corners[1].y = m[1] * run->bbox.x1 + m[3] * run->bbox.y0 + m[5];
        corners[2].x = m[0] * run->bbox.x1 + m[2] * run->bbox.y1 + m[4];
        corners[2].y = m[1] * run->bbox.x1 + m[3] * run->bbox.y1 + m[5];
        corners[3].x = m[0] * run->bbox.x0 + m[2] * run->bbox.y1 + m[4];
        corners[3].y = m[1] * run->bbox.x0 + m[3] * run->bbox.y1 + m[5];
        memset(&mapped, 0, sizeof(mapped));
        mapped.is_image = 1;
        mapped.bbox = run->bbox;
        mapped.bbox.x0 = mapped.bbox.x1 = corners[0].x;
        mapped.bbox.y0 = mapped.bbox.y1 = corners[0].y;
        for (corner = 1u; corner < 4u; ++corner) {
            if (corners[corner].x < mapped.bbox.x0) {
                mapped.bbox.x0 = corners[corner].x;
            }
            if (corners[corner].x > mapped.bbox.x1) {
                mapped.bbox.x1 = corners[corner].x;
            }
            if (corners[corner].y < mapped.bbox.y0) {
                mapped.bbox.y0 = corners[corner].y;
            }
            if (corners[corner].y > mapped.bbox.y1) {
                mapped.bbox.y1 = corners[corner].y;
            }
        }
        if (mapped.bbox.x1 <= mapped.bbox.x0 ||
            mapped.bbox.y1 <= mapped.bbox.y0) {
            continue;
        }
        mapped.image_media_type = run->image_media_type;
        mapped.image_data = run->image_data;
        mapped.image_size = run->image_size;
        mapped.image_width = run->image_width;
        mapped.image_height = run->image_height;
        qw_pdf_push_run(extractor, &mapped);
    }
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
        double char_advance;
        size_t i;
        for (i = 0; i < code_length && index < size; i++, index++) {
            code = (code << 8) | data[index];
        }
        char_advance = qw_pdf_char_width(state->font, code) / 1000.0 *
                       font_size;
        if (code_length == 1 && code == 32u) {
            char_advance += state->word_spacing;
        }
        char_advance += state->char_spacing;
        advance += char_advance;
        if (state->font_is_type3) {
            if ((extractor->text_flags & QW_PDF_TEXT_SKIP_GLYPH_IMAGES) == 0u) {
                qw_pdf_render_type3_glyph(extractor, code);
            }
            qw_pdf_matrix_translate(&state->text_matrix,
                                    char_advance * state->horizontal_scale /
                                        100.0,
                                    0);
        } else if (state->font != NULL && state->font->is_cff &&
                   state->font->cff_size > 0u) {
            const char *glyph_name = qw_pdf_cff_code_name(extractor, code);
            uint32_t gid = 0u;
            if (glyph_name != NULL &&
                qw_pdf_cff_gid_for_name(state->font->cff_data,
                                        state->font->cff_size, glyph_name,
                                        &gid)) {
                if ((extractor->text_flags & QW_PDF_TEXT_SKIP_GLYPH_IMAGES) == 0u) {
                qw_pdf_render_cff_glyph(extractor, gid);
            }
            }
            qw_pdf_matrix_translate(&state->text_matrix,
                                    char_advance * state->horizontal_scale /
                                        100.0,
                                    0);
        } else if (state->font != NULL && state->font->embed_data != NULL &&
                   state->font->embed_size > 0u) {
            uint32_t gid = qw_pdf_glyph_gid_for_code(
                state->font->embed_data, state->font->embed_size, code);
            if ((extractor->text_flags & QW_PDF_TEXT_SKIP_GLYPH_IMAGES) == 0u) {
                qw_pdf_render_ttf_glyph(extractor, gid);
            }
            qw_pdf_matrix_translate(&state->text_matrix,
                                    char_advance * state->horizontal_scale /
                                        100.0,
                                    0);
        }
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
        run.origin_x = origin.x;
        run.origin_y = origin.y;
        run.tm_a = combined.a;
        run.tm_b = combined.b;
        run.tm_c = combined.c;
        run.tm_d = combined.d;
        run.color = qw_pdf_rgb_color(state);
        run.text = qw_arena_strndup(extractor->arena, (const char *)utf8.data,
                                    utf8.size);
        run.font_name = state->font != NULL ? state->font->base_name : NULL;
        qw_pdf_push_run(extractor, &run);
    }
    if (!state->font_is_type3 &&
        !(state->font != NULL && state->font->embed_data != NULL &&
          state->font->embed_size > 0u)) {
        qw_pdf_matrix_translate(&state->text_matrix, advance, 0);
    }
    qw_buffer_free(&utf8);
}

/*
 * Decodes a JBIG2Decode image XObject into a grayscale PNG payload. 1 bits are
 * drawn black: this matches Ghostscript, MuPDF and PDF.js, which all treat the
 * decoded JBIG2 page bitmap as already having the final polarity and do not
 * invert it for /BlackIs1 false (the parameter is ignored in practice).
 */
static void qw_pdf_decode_jbig2(QwPdfExtractor *extractor, QwPdfObj *image,
                                QwPdfTextRun *run, const uint8_t *raw,
                                size_t raw_size) {
    QwPdfDocument *document = extractor->document;
    QwPdfObj *params = qw_pdf_stream_dict_get(document, image, "DecodeParms");
    const uint8_t *globals_data = NULL;
    size_t globals_size = 0u;
    size_t width = run->image_width;
    size_t height = run->image_height;
    size_t stride;
    size_t bits_size;
    uint8_t *bits;
    uint8_t *pixels;
    size_t png_bound;
    size_t png_size = 0u;
    uint8_t *png;

    if (width == 0u || height == 0u || width > 262144u || height > 262144u) {
        return;
    }
    if (height > SIZE_MAX / qwccitt_row_bytes((uint32_t)width)) {
        return;
    }
    stride = qwccitt_row_bytes((uint32_t)width);
    bits_size = stride * height;
    if (extractor->arena == NULL || bits_size > document->limits.max_memory ||
        width > SIZE_MAX / height) {
        return;
    }
    if (raw == NULL || raw_size == 0u) {
        return;
    }
    if (params != NULL && params->kind == QW_PDF_ARRAY) {
        /* DecodeParms for an array of filters is an array of parameter
         * dictionaries; the CCITT parameters are the last entry. */
        size_t count = params->value.array.count;
        params = count > 0u
            ? qw_pdf_resolve(document, qw_pdf_array_get(document, params,
                                                        count - 1u))
            : NULL;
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
        if (qwjbig2_decode(input, input_size, (uint32_t)width,
                                 (uint32_t)height, bits, bits_size, NULL,
                                 NULL) != QW_STATUS_OK) {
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
    png_bound = qwpng_gray8_bound((uint32_t)width, (uint32_t)height);
    if (png_bound == 0u || png_bound > document->limits.max_memory) {
        return;
    }
    png = (uint8_t *)qw_arena_alloc(extractor->arena, png_bound, 1);
    if (png == NULL) {
        return;
    }
    if (qwpng_encode_gray8(pixels, (uint32_t)width, (uint32_t)height,
                                 png, png_bound, &png_size) != QW_STATUS_OK) {
        return;
    }
    run->image_data = png;
    run->image_size = png_size;
    run->image_media_type = "image/png";
}

/*
 * Decodes a CCITTFaxDecode image XObject into a grayscale PNG payload for the
 * IR. Group 4 (K < 0), one-dimensional Group 3 (K == 0) and two-dimensional
 * Group 3 (K > 0) are supported.
 */
static void qw_pdf_decode_ccitt(QwPdfExtractor *extractor, QwPdfObj *image,
                                QwPdfTextRun *run, const uint8_t *raw,
                                size_t raw_size) {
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
    uint8_t *bits;
    uint8_t *pixels;
    size_t png_bound;
    size_t png_size = 0u;
    uint8_t *png;

    if (params != NULL && params->kind == QW_PDF_ARRAY) {
        size_t count = params->value.array.count;
        params = count > 0u
            ? qw_pdf_resolve(document, qw_pdf_array_get(document, params,
                                                        count - 1u))
            : NULL;
    }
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
    if (columns <= 0 || rows <= 0 || columns > 262144 || rows > 262144) {
        return;
    }
    width = (size_t)columns;
    height = (size_t)rows;
    if (height > SIZE_MAX / qwccitt_row_bytes((uint32_t)width)) {
        return;
    }
    stride = qwccitt_row_bytes((uint32_t)width);
    bits_size = stride * height;
    if (extractor->arena == NULL ||
        bits_size > document->limits.max_memory ||
        width > SIZE_MAX / height) {
        return;
    }
    if (raw == NULL || raw_size == 0u) {
        return;
    }
    bits = (uint8_t *)qw_arena_zalloc(extractor->arena, bits_size, 1);
    pixels = (uint8_t *)qw_arena_alloc(extractor->arena, width * height, 1);
    if (bits == NULL || pixels == NULL) {
        return;
    }
    if (k < 0) {
        if (qwccitt_g4_decode(raw, raw_size, (uint32_t)width,
                                    (uint32_t)height, bits, bits_size) != QW_STATUS_OK) {
            if (extractor->report != NULL) {
                qw_report_add_warning(
                    extractor->report, "pdf/image_ccitt_damaged",
                    "the Group 4 image data could not be decoded",
                    run->image_name);
            }
            return;
        }
    } else if (k > 0 &&
               qwccitt_g3_2d_decode(raw, raw_size, (uint32_t)width,
                                          (uint32_t)height, bits,
                                          bits_size) != QW_STATUS_OK) {
        if (extractor->report != NULL) {
            qw_report_add_warning(
                extractor->report, "pdf/image_ccitt_damaged",
                "the two-dimensional Group 3 image data could not be decoded",
                run->image_name);
        }
        return;
    } else if (k == 0 &&
               qwccitt_g3_1d_decode(raw, raw_size, (uint32_t)width,
                                          (uint32_t)height, bits,
                                          bits_size) != QW_STATUS_OK) {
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
                /* Like ImageMagick and MuPDF, the decoded Group 3/4 bits are
                 * treated as ink regardless of the /BlackIs1 flag: writers
                 * commonly declare false while encoding 1 bits as black. */
                int black =
                    (int)((row_bits[column >> 3] >> (7u - (column & 7u))) & 1u);
                (void)black_is_1;
                pixels[row * width + column] = black != 0 ? 0u : 255u;
            }
        }
    }
    png_bound = qwpng_gray8_bound((uint32_t)width, (uint32_t)height);
    if (png_bound == 0u || png_bound > document->limits.max_memory) {
        return;
    }
    png = (uint8_t *)qw_arena_alloc(extractor->arena, png_bound, 1);
    if (png == NULL) {
        return;
    }
    if (qwpng_encode_gray8(pixels, (uint32_t)width, (uint32_t)height,
                                 png, png_bound, &png_size) != QW_STATUS_OK) {
        return;
    }
    run->image_data = png;
    run->image_size = png_size;
    run->image_media_type = "image/png";
}


/* Extracts one sample from a packed PDF image row (MSB first). */
static unsigned qw_pdf_image_sample(const uint8_t *row, size_t sample_index,
                                    int bits) {
    if (bits == 8) {
        return row[sample_index];
    }
    if (bits == 16) {
        return ((unsigned)row[sample_index * 2u] << 8u) |
               row[sample_index * 2u + 1u];
    }
    {
        size_t position = sample_index * (size_t)bits;
        unsigned value = 0u;
        int i;
        for (i = 0; i < bits; ++i) {
            size_t bit = position + (size_t)i;
            value = (value << 1u) |
                    ((row[bit / 8u] >> (7u - (bit % 8u))) & 1u);
        }
        return value;
    }
}

/* Maps one decoded sample through the /Decode range into 0..255. */
static uint8_t qw_pdf_image_component(unsigned sample, int bits, double low,
                                      double high) {
    double maximum = (double)((1u << (unsigned)(bits - 1)) * 2u - 1u);
    double value = low + (double)sample * (high - low) / maximum;
    if (value <= 0.0) return 0u;
    if (value >= 1.0) return 255u;
    return (uint8_t)(value * 255.0 + 0.5);
}

/* Resolves DeviceGray/RGB/CMYK and ICCBased colour spaces. Returns the
 * component count and stores a kind (1 gray, 2 RGB, 3 CMYK). */
static int qw_pdf_color_space_info(QwPdfDocument *document, QwPdfObj *space,
                                   int *out_kind) {
    const char *name = qw_pdf_obj_name(document, space);
    if (name != NULL) {
        if (strcmp(name, "DeviceGray") == 0) {
            *out_kind = 1;
            return 1;
        }
        if (strcmp(name, "DeviceRGB") == 0) {
            *out_kind = 2;
            return 3;
        }
        if (strcmp(name, "DeviceCMYK") == 0) {
            *out_kind = 3;
            return 4;
        }
        return 0;
    }
    if (space != NULL && space->kind == QW_PDF_ARRAY) {
        QwPdfObj *family = qw_pdf_array_get(document, space, 0);
        const char *family_name = qw_pdf_obj_name(document, family);
        if (family_name != NULL && strcmp(family_name, "ICCBased") == 0) {
            QwPdfObj *profile = qw_pdf_array_get(document, space, 1);
            long long count = qw_pdf_obj_int(
                document, qw_pdf_dict_get(document, profile, "N"), 0);
            if (count == 1) {
                *out_kind = 1;
                return 1;
            }
            if (count == 3) {
                *out_kind = 2;
                return 3;
            }
            if (count == 4) {
                *out_kind = 3;
                return 4;
            }
        }
    }
    return 0;
}


/* ------------------------------------------------------- colour spaces --- */

static void qw_pdf_cs_read_array(QwPdfDocument *document, QwPdfObj *dict,
                                 const char *key, double *out, size_t count,
                                 const double *fallback) {
    QwPdfObj *array;
    size_t index;
    for (index = 0u; index < count; ++index) {
        out[index] = fallback[index];
    }
    array = qw_pdf_dict_get(document, dict, key);
    if (array == NULL || array->kind != QW_PDF_ARRAY ||
        array->value.array.count < count) {
        return;
    }
    for (index = 0u; index < count; ++index) {
        out[index] = qw_pdf_obj_number(
            document, qw_pdf_array_get(document, array, index), out[index]);
    }
}

static uint8_t qw_pdf_cs_gamma_encode(double value) {
    if (value <= 0.0) return 0u;
    if (value >= 1.0) return 255u;
    if (value <= 0.0031308) {
        return (uint8_t)(value * 12.92 * 255.0 + 0.5);
    }
    return (uint8_t)((1.055 * pow(value, 1.0 / 2.4) - 0.055) * 255.0 + 0.5);
}

/* Evaluates a PDF Function (type 2 exponential or type 0 sampled with 8-bit
 * samples) for one or two inputs. Returns the output count or 0. */
static int qw_pdf_function_eval(QwPdfDocument *document, QwPdfObj *function,
                                const double *inputs, size_t input_count,
                                double *outputs, size_t max_outputs) {
    QwPdfObj *fn = qw_pdf_resolve(document, function);
    long long function_type;
    if (fn == NULL || inputs == NULL || input_count == 0u ||
        input_count > 2u) {
        return 0;
    }
    function_type = qw_pdf_obj_int(
        document, qw_pdf_dict_get(document, fn, "FunctionType"), -1);
    if (function_type == 2) {
        QwPdfObj *c0_obj = qw_pdf_dict_get(document, fn, "C0");
        QwPdfObj *c1_obj = qw_pdf_dict_get(document, fn, "C1");
        size_t count = 1u;
        double n = qw_pdf_obj_number(
            document, qw_pdf_dict_get(document, fn, "N"), 1.0);
        double x = inputs[0];
        size_t index;
        if (c0_obj != NULL && c0_obj->kind == QW_PDF_ARRAY) {
            count = c0_obj->value.array.count;
        }
        if (count == 0u || count > max_outputs || count > 8u) return 0;
        if (n <= 0.0) return 0;
        if (x < 0.0) x = 0.0;
        if (x > 1.0) x = 1.0;
        for (index = 0u; index < count; ++index) {
            double c0 = qw_pdf_obj_number(
                document, qw_pdf_array_get(document, c0_obj, index), 0.0);
            double c1 = c1_obj != NULL
                ? qw_pdf_obj_number(
                      document, qw_pdf_array_get(document, c1_obj, index), 1.0)
                : 1.0;
            outputs[index] = c0 + pow(x, n) * (c1 - c0);
        }
        return (int)count;
    }
    if (function_type == 4) {
        QwPdfObj *range_obj = qw_pdf_dict_get(document, fn, "Range");
        size_t out_count = max_outputs;
        if (range_obj != NULL && range_obj->kind == QW_PDF_ARRAY &&
            range_obj->value.array.count % 2u == 0u &&
            range_obj->value.array.count / 2u <= max_outputs) {
            out_count = range_obj->value.array.count / 2u;
        }
        if (out_count == 0u) return 0;
        {
            double result[8];
            size_t index;
            if (!qw_pdf_ps_evaluate(document, fn, inputs, input_count, result,
                                    out_count)) {
                return 0;
            }
            for (index = 0u; index < out_count; ++index) {
                outputs[index] = result[index];
            }
        }
        return (int)out_count;
    }
    if (function_type == 0) {
        double domain[4] = {0.0, 1.0, 0.0, 1.0};
        double decode[8];
        QwPdfObj *size_obj = qw_pdf_dict_get(document, fn, "Size");
        QwPdfObj *range_obj = qw_pdf_dict_get(document, fn, "Range");
        long long sample_bits = qw_pdf_obj_int(
            document, qw_pdf_dict_get(document, fn, "BitsPerSample"), 8);
        size_t size1;
        size_t size2 = 1u;
        size_t out_count;
        size_t index;
        QwBuffer decoded;
        QwError error;
        if (sample_bits != 8) return 0;
        if (size_obj == NULL || size_obj->kind != QW_PDF_ARRAY ||
            size_obj->value.array.count < input_count ||
            size_obj->value.array.count > 2u || range_obj == NULL ||
            range_obj->kind != QW_PDF_ARRAY ||
            range_obj->value.array.count % 2u != 0u) {
            return 0;
        }
        size1 = (size_t)qw_pdf_obj_int(
            document, qw_pdf_array_get(document, size_obj, 0), 0);
        if (input_count == 2u) {
            size2 = (size_t)qw_pdf_obj_int(
                document, qw_pdf_array_get(document, size_obj, 1), 0);
        }
        out_count = range_obj->value.array.count / 2u;
        if (size1 == 0u || size1 > 4096u || size2 == 0u || size2 > 4096u ||
            size1 * size2 > 1u << 20 || out_count == 0u ||
            out_count > max_outputs || out_count > 4u) {
            return 0;
        }
        qw_pdf_cs_read_array(document, fn, "Domain", domain, input_count * 2u,
                             domain);
        for (index = 0u; index < 8u; index += 2u) {
            decode[index] = 0.0;
            decode[index + 1u] = 1.0;
        }
        qw_pdf_cs_read_array(document, fn, "Decode", decode, out_count * 2u,
                             decode);
        qw_buffer_init(&decoded);
        qw_error_clear(&error);
        if (qw_pdf_stream_decode_buffer(document, fn, NULL, 0, &decoded,
                                        &error) != QW_STATUS_OK ||
            decoded.size < size1 * size2 * out_count) {
            qw_buffer_free(&decoded);
            return 0;
        }
        {
            double position1;
            double fraction1;
            size_t base1;
            double width1 = domain[1] - domain[0];
            if (width1 <= 0.0) {
                qw_buffer_free(&decoded);
                return 0;
            }
            position1 =
                (inputs[0] - domain[0]) / width1 * (double)(size1 - 1u);
            if (position1 < 0.0) position1 = 0.0;
            if (position1 > (double)(size1 - 1u)) {
                position1 = (double)(size1 - 1u);
            }
            base1 = (size_t)position1;
            fraction1 = position1 - (double)base1;
            if (input_count == 2u) {
                double position2;
                double fraction2;
                size_t base2;
                double width2 = domain[3] - domain[2];
                if (width2 <= 0.0) {
                    qw_buffer_free(&decoded);
                    return 0;
                }
                position2 =
                    (inputs[1] - domain[2]) / width2 * (double)(size2 - 1u);
                if (position2 < 0.0) position2 = 0.0;
                if (position2 > (double)(size2 - 1u)) {
                    position2 = (double)(size2 - 1u);
                }
                base2 = (size_t)position2;
                fraction2 = position2 - (double)base2;
                for (index = 0u; index < out_count; ++index) {
                    size_t c00 = (base1 * size2 + base2) * out_count + index;
                    size_t c10 = ((base1 + 1u < size1 ? base1 + 1u : base1) *
                                      size2 + base2) * out_count + index;
                    size_t c01 = (base1 * size2 +
                                  (base2 + 1u < size2 ? base2 + 1u : base2)) *
                                     out_count + index;
                    size_t c11 = ((base1 + 1u < size1 ? base1 + 1u : base1) *
                                      size2 +
                                  (base2 + 1u < size2 ? base2 + 1u : base2)) *
                                     out_count + index;
                    double s00 = (double)decoded.data[c00] / 255.0;
                    double s10 = (double)decoded.data[c10] / 255.0;
                    double s01 = (double)decoded.data[c01] / 255.0;
                    double s11 = (double)decoded.data[c11] / 255.0;
                    double low = s00 + (s10 - s00) * fraction1;
                    double high = s01 + (s11 - s01) * fraction1;
                    double value = low + (high - low) * fraction2;
                    double lo = decode[index * 2u];
                    double hi = decode[index * 2u + 1u];
                    outputs[index] = lo + value * (hi - lo);
                }
            } else {
                for (index = 0u; index < out_count; ++index) {
                    size_t c0 = base1 * out_count + index;
                    size_t c1 = c0;
                    double low = (double)decoded.data[c0] / 255.0;
                    double high = low;
                    if (base1 + 1u < size1) {
                        c1 = (base1 + 1u) * out_count + index;
                        high = (double)decoded.data[c1] / 255.0;
                    }
                    low = decode[index * 2u] +
                          low * (decode[index * 2u + 1u] - decode[index * 2u]);
                    high = decode[index * 2u] +
                           high * (decode[index * 2u + 1u] -
                                   decode[index * 2u]);
                    outputs[index] = low + (high - low) * fraction1;
                }
            }
        }
        qw_buffer_free(&decoded);
        return (int)out_count;
    }
    return 0;
}

/* Bradford-adapts XYZ from the declared white point to D65, then sRGB. */
static void qw_pdf_cs_xyz_to_rgb(const double xyz[3],
                                 const double white[3], uint8_t out[3]) {
    static const double bradford[9] = {
        0.8951, 0.2664, -0.1614,
        -0.7502, 1.7135, 0.0367,
        0.0389, -0.0685, 1.0296
    };
    static const double inverse[9] = {
        0.9869929, -0.1470543, 0.1599627,
        0.4323053, 0.5183603, 0.0492912,
        -0.0085287, 0.0400428, 0.9684867
    };
    static const double d65[3] = {0.95047, 1.0, 1.08883};
    double src[3];
    double dst[3];
    double cone[3];
    double scale[3];
    double x;
    double y;
    double z;
    int row;
    for (row = 0; row < 3; ++row) {
        src[row] = bradford[row * 3] * white[0] +
                   bradford[row * 3 + 1] * white[1] +
                   bradford[row * 3 + 2] * white[2];
        dst[row] = bradford[row * 3] * d65[0] +
                   bradford[row * 3 + 1] * d65[1] +
                   bradford[row * 3 + 2] * d65[2];
        cone[row] = bradford[row * 3] * xyz[0] +
                    bradford[row * 3 + 1] * xyz[1] +
                    bradford[row * 3 + 2] * xyz[2];
    }
    for (row = 0; row < 3; ++row) {
        scale[row] = src[row] != 0.0 ? dst[row] / src[row] : 1.0;
        cone[row] *= scale[row];
    }
    x = inverse[0] * cone[0] + inverse[1] * cone[1] + inverse[2] * cone[2];
    y = inverse[3] * cone[0] + inverse[4] * cone[1] + inverse[5] * cone[2];
    z = inverse[6] * cone[0] + inverse[7] * cone[1] + inverse[8] * cone[2];
    {
        double r = 3.2406 * x - 1.5372 * y - 0.4986 * z;
        double g = -0.9689 * x + 1.8758 * y + 0.0415 * z;
        double b = 0.0557 * x - 0.2040 * y + 1.0570 * z;
        out[0] = qw_pdf_cs_gamma_encode(r);
        out[1] = qw_pdf_cs_gamma_encode(g);
        out[2] = qw_pdf_cs_gamma_encode(b);
    }
}

static double qw_pdf_cs_lab_inverse(double t) {
    double cube = t * t * t;
    return cube > 0.008856 ? cube : (t - 16.0 / 116.0) / 7.787;
}

static void qw_pdf_cs_lab_to_rgb(double l, double a, double b,
                                 const double white[3], uint8_t out[3]) {
    double fy = (l + 16.0) / 116.0;
    double fx = fy + a / 500.0;
    double fz = fy - b / 200.0;
    double xyz[3];
    xyz[0] = white[0] * qw_pdf_cs_lab_inverse(fx);
    xyz[1] = white[1] * qw_pdf_cs_lab_inverse(fy);
    xyz[2] = white[2] * qw_pdf_cs_lab_inverse(fz);
    qw_pdf_cs_xyz_to_rgb(xyz, white, out);
}

static void qw_pdf_cs_calrgb_to_rgb(double r, double g, double b,
                                    const double white[3],
                                    const double matrix[9], int has_matrix,
                                    const double gamma[3], uint8_t out[3]) {
    double lr = pow(r, gamma[0]);
    double lg = pow(g, gamma[1]);
    double lb = pow(b, gamma[2]);
    double xyz[3];
    if (has_matrix) {
        xyz[0] = matrix[0] * lr + matrix[1] * lg + matrix[2] * lb;
        xyz[1] = matrix[3] * lr + matrix[4] * lg + matrix[5] * lb;
        xyz[2] = matrix[6] * lr + matrix[7] * lg + matrix[8] * lb;
    } else {
        xyz[0] = lr * white[0];
        xyz[1] = lg * white[1];
        xyz[2] = lb * white[2];
    }
    qw_pdf_cs_xyz_to_rgb(xyz, white, out);
}

static void qw_pdf_cs_calgray_to_rgb(double value, const double white[3],
                                     double gamma, uint8_t out[3]) {
    double y = pow(value, gamma);
    double xyz[3];
    xyz[0] = y * white[0];
    xyz[1] = y * white[1];
    xyz[2] = y * white[2];
    qw_pdf_cs_xyz_to_rgb(xyz, white, out);
}

/* Mirrors an RGB24 buffer horizontally and/or vertically in place. */
static void qw_pdf_mirror_rgb(uint8_t *rgb, size_t width, size_t height,
                              int flip_x, int flip_y)
{
    size_t row;
    size_t column;
    for (row = 0u; row < height; ++row) {
        if (!flip_x) continue;
        for (column = 0u; column < width / 2u; ++column) {
            uint8_t *a = rgb + (row * width + column) * 3u;
            uint8_t *b = rgb + (row * width + (width - 1u - column)) * 3u;
            uint8_t tmp0 = a[0];
            uint8_t tmp1 = a[1];
            uint8_t tmp2 = a[2];
            a[0] = b[0];
            a[1] = b[1];
            a[2] = b[2];
            b[0] = tmp0;
            b[1] = tmp1;
            b[2] = tmp2;
        }
    }
    if (!flip_y) {
        return;
    }
    for (row = 0u; row < height / 2u; ++row) {
        size_t mirrored = height - 1u - row;
        for (column = 0u; column < width; ++column) {
            uint8_t *a = rgb + (row * width + column) * 3u;
            uint8_t *b = rgb + (mirrored * width + column) * 3u;
            uint8_t tmp0 = a[0];
            uint8_t tmp1 = a[1];
            uint8_t tmp2 = a[2];
            a[0] = b[0];
            a[1] = b[1];
            a[2] = b[2];
            b[0] = tmp0;
            b[1] = tmp1;
            b[2] = tmp2;
        }
    }
}

/* Composites an /SMask (1/2/4/8-bit grayscale, same size) over white. */
static void qw_pdf_composite_smask(QwPdfDocument *document,
                                  QwPdfObj *image, uint8_t *rgb,
                                  size_t width, size_t height)
{
        QwPdfObj *smask =
            qw_pdf_stream_dict_get(document, image, "SMask");
        if (smask != NULL) {
            /* A DCTDecode soft mask is a JPEG image: decode it with the
             * built-in baseline decoder and use its luminance. */
            {
                QwPdfObj *mask_filter = qw_pdf_stream_dict_get(
                    document, smask, "Filter");
                const char *mask_filter_name = NULL;
                if (mask_filter != NULL) {
                    if (mask_filter->kind == QW_PDF_NAME) {
                        mask_filter_name = mask_filter->value.name;
                    } else if (mask_filter->kind == QW_PDF_ARRAY &&
                               mask_filter->value.array.count > 0u) {
                        QwPdfObj *last = qw_pdf_array_get(
                            document, mask_filter,
                            mask_filter->value.array.count - 1u);
                        mask_filter_name =
                            last != NULL ? qw_pdf_obj_name(document, last)
                                         : NULL;
                    }
                }
                if (mask_filter_name != NULL &&
                    strcmp(mask_filter_name, "DCTDecode") == 0) {
                    const uint8_t *mask_raw =
                        qw_pdf_stream_raw(document, smask, NULL);
                    size_t mask_raw_size = 0u;
                    uint8_t *mask_rgb = NULL;
                    uint32_t mask_width = 0u;
                    uint32_t mask_height = 0u;
                    mask_raw = qw_pdf_stream_raw(document, smask,
                                                 &mask_raw_size);
                    if (mask_raw != NULL && mask_raw_size > 0u &&
                        qwjpeg_decode_rgb8(mask_raw, mask_raw_size,
                                                &mask_rgb, &mask_width,
                                                &mask_height) &&
                        mask_width == (uint32_t)width &&
                        mask_height == (uint32_t)height) {
                        size_t pixel;
                        for (pixel = 0u;
                             pixel < (size_t)width * (size_t)height;
                             ++pixel) {
                            uint8_t *out = rgb + pixel * 3u;
                            unsigned alpha = mask_rgb[pixel * 3u];
                            unsigned inverse = 255u - alpha;
                            out[0] = (uint8_t)((out[0] * alpha +
                                                255u * inverse) / 255u);
                            out[1] = (uint8_t)((out[1] * alpha +
                                                255u * inverse) / 255u);
                            out[2] = (uint8_t)((out[2] * alpha +
                                                255u * inverse) / 255u);
                        }
                        free(mask_rgb);
                        return;
                    }
                    free(mask_rgb);
                }
            }
            long long mask_width = qw_pdf_obj_int(
                document,
                qw_pdf_stream_dict_get(document, smask, "Width"), 0);
            long long mask_height = qw_pdf_obj_int(
                document,
                qw_pdf_stream_dict_get(document, smask, "Height"), 0);
            long long mask_bits = qw_pdf_obj_int(
                document,
                qw_pdf_stream_dict_get(document, smask,
                                       "BitsPerComponent"),
                8);
            if (mask_width == (long long)width &&
                mask_height == (long long)height &&
                (mask_bits == 1 || mask_bits == 2 || mask_bits == 4 ||
                 mask_bits == 8)) {
                QwBuffer alpha;
                QwError alpha_error;
                size_t mask_row_bytes =
                    (size_t)(((uint64_t)width * (uint64_t)mask_bits +
                              7u) / 8u);
                qw_buffer_init(&alpha);
                qw_error_clear(&alpha_error);
                if (qw_pdf_stream_decode(document, smask, &alpha,
                                         &alpha_error) == QW_STATUS_OK &&
                    alpha.size >= mask_row_bytes * height) {
                    QwPdfObj *mask_decode =
                        qw_pdf_stream_dict_get(document, smask, "Decode");
                    double mask_low = 0.0;
                    double mask_high = 1.0;
                    int have_mask_decode = 0;
                    size_t pixel;
                    if (mask_decode != NULL &&
                        mask_decode->kind == QW_PDF_ARRAY &&
                        mask_decode->value.array.count >= 2u) {
                        mask_low = qw_pdf_obj_number(
                            document,
                            qw_pdf_array_get(document, mask_decode, 0),
                            0.0);
                        mask_high = qw_pdf_obj_number(
                            document,
                            qw_pdf_array_get(document, mask_decode, 1),
                            1.0);
                        have_mask_decode = 1;
                    }
                    for (pixel = 0u; pixel < width * height; ++pixel) {
                        uint32_t a;
                        if (mask_bits == 8u) {
                            a = alpha.data[pixel];
                        } else {
                            size_t source_x = pixel % width;
                            size_t source_y = pixel / width;
                            size_t bit = source_x * (size_t)mask_bits;
                            uint8_t packed =
                                alpha.data[source_y * mask_row_bytes +
                                           (bit >> 3u)];
                            unsigned shift =
                                (unsigned)(8u - (size_t)mask_bits -
                                           (bit & 7u));
                            uint32_t sample =
                                (uint32_t)((packed >> shift) &
                                           ((1u << mask_bits) - 1u));
                            a = (uint32_t)((double)sample * 255.0 /
                                           (double)((1u << mask_bits) -
                                                    1u) + 0.5);
                        }
                        if (have_mask_decode) {
                            double value = mask_low +
                                           ((double)a / 255.0) *
                                               (mask_high - mask_low);
                            if (value < 0.0) value = 0.0;
                            if (value > 1.0) value = 1.0;
                            a = (uint32_t)(value * 255.0 + 0.5);
                        }
                        size_t channel;
                        for (channel = 0u; channel < 3u; ++channel) {
                            size_t offset = pixel * 3u + channel;
                            rgb[offset] = (uint8_t)(
                                (rgb[offset] * a +
                                 255u * (255u - a) + 127u) / 255u);
                        }
                    }
                }
                qw_buffer_free(&alpha);
            }
        }
    
}

/* Wraps raw image samples (any supported colour space) in a PNG payload. */
static void qw_pdf_emit_raw_image(QwPdfExtractor *extractor, QwPdfObj *image,
                                  QwPdfTextRun *run, const uint8_t *raw,
                                  size_t raw_size) {
    QwPdfDocument *document = extractor->document;
    int bits = (int)qw_pdf_obj_int(
        document,
        qw_pdf_stream_dict_get(document, image, "BitsPerComponent"), 8);
    int kind = 0;
    int components = 0;
    int palette_components = 0;
    const uint8_t *palette = NULL;
    size_t palette_entries = 0u;
    double decode_values[8];
    int have_decode = 0;
    double white[3] = {0.9505, 1.0, 1.089};
    double matrix[9] = {1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0};
    double gamma[3] = {1.0, 1.0, 1.0};
    double lab_range[4] = {-100.0, 100.0, -100.0, 100.0};
    double palette_lab_white[3] = {0.9642, 1.0, 0.8249};
    double palette_lab_range[4] = {-100.0, 100.0, -100.0, 100.0};
    int palette_lab = 0;
    int has_matrix = 0;
    QwPdfObj *tint_transform = NULL;
    int alt_kind = 0;
    int alt_components = 0;
    double mask_values[8];
    int mask_component_count = 0;
    int have_mask = 0;
    int image_mask = 0;
    QwPdfObj *decode;
    QwPdfObj *color_space =
        qw_pdf_stream_dict_get(document, image, "ColorSpace");

    {
        QwPdfObj *image_mask_obj =
            qw_pdf_stream_dict_get(document, image, "ImageMask");
        if (image_mask_obj != NULL && image_mask_obj->kind == QW_PDF_BOOL) {
            image_mask = image_mask_obj->value.boolean;
        }
    }
    if (image_mask &&
        qw_pdf_stream_dict_get(document, image, "BitsPerComponent") == NULL) {
        bits = 1;
    }
    if (run->image_width == 0u || run->image_height == 0u ||
        !(bits == 1 || bits == 2 || bits == 4 || bits == 8 || bits == 16)) {
        return;
    }
    components = qw_pdf_color_space_info(document, color_space, &kind);
    if (components == 0 && color_space != NULL &&
        color_space->kind == QW_PDF_ARRAY) {
        QwPdfObj *family = qw_pdf_array_get(document, color_space, 0);
        const char *family_name = qw_pdf_obj_name(document, family);
        if (family_name != NULL && strcmp(family_name, "Indexed") == 0) {
            QwPdfObj *base = qw_pdf_array_get(document, color_space, 1);
            QwPdfObj *lookup = qw_pdf_array_get(document, color_space, 3);
            long long hival = qw_pdf_obj_int(
                document, qw_pdf_array_get(document, color_space, 2), 0);
            int base_kind = 0;
            int base_components =
                qw_pdf_color_space_info(document, base, &base_kind);
            if (base_components == 0 && base != NULL &&
                base->kind == QW_PDF_ARRAY) {
                QwPdfObj *base_family = qw_pdf_array_get(document, base, 0);
                const char *base_name =
                    qw_pdf_obj_name(document, base_family);
                if (base_name != NULL && strcmp(base_name, "Lab") == 0) {
                    QwPdfObj *params = qw_pdf_array_get(document, base, 1);
                    static const double default_white[3] = {0.9642, 1.0,
                                                            0.8249};
                    qw_pdf_cs_read_array(document, params, "WhitePoint",
                                         palette_lab_white, 3, default_white);
                    qw_pdf_cs_read_array(document, params, "Range",
                                         palette_lab_range, 4,
                                         palette_lab_range);
                    base_components = 3;
                    palette_lab = 1;
                }
            }
            if (base_components == 1 || base_components == 3) {
                const uint8_t *lookup_data = NULL;
                size_t lookup_size = 0u;
                QwBuffer lookup_buffer;
                int lookup_in_buffer = 0;
                if (lookup != NULL && lookup->kind == QW_PDF_STRING) {
                    lookup_data = lookup->value.string.data;
                    lookup_size = lookup->value.string.size;
                } else if (lookup != NULL && lookup->kind == QW_PDF_STREAM) {
                    QwError lookup_error;
                    qw_buffer_init(&lookup_buffer);
                    qw_error_clear(&lookup_error);
                    if (qw_pdf_stream_decode_buffer(document, lookup, NULL, 0,
                                                    &lookup_buffer,
                                                    &lookup_error) ==
                        QW_STATUS_OK) {
                        lookup_data = lookup_buffer.data;
                        lookup_size = lookup_buffer.size;
                        lookup_in_buffer = 1;
                    }
                }
                if (lookup_data != NULL && hival >= 0 && hival < 65536) {
                    size_t needed;
                    palette_components = base_components;
                    palette_entries = (size_t)hival + 1u;
                    needed = palette_entries * (size_t)palette_components;
                    if (lookup_size < needed) {
                        palette = NULL;
                    } else if (lookup_in_buffer) {
                        uint8_t *copy = (uint8_t *)qw_arena_alloc(
                            extractor->arena, needed, 1);
                        if (copy != NULL) {
                            memcpy(copy, lookup_data, needed);
                        }
                        palette = copy;
                    } else {
                        palette = lookup_data;
                    }
                    if (lookup_in_buffer) {
                        qw_buffer_free(&lookup_buffer);
                    }
                    kind = (base_components == 1) ? 4 : 5;
                    components = 1; /* one palette index per sample */
                }
            }
        }
    }
    if (components == 0 && color_space != NULL &&
        color_space->kind == QW_PDF_ARRAY) {
        QwPdfObj *family = qw_pdf_array_get(document, color_space, 0);
        const char *family_name = qw_pdf_obj_name(document, family);
        if (family_name != NULL && strcmp(family_name, "Lab") == 0) {
            QwPdfObj *params = qw_pdf_array_get(document, color_space, 1);
            static const double lab_white[3] = {0.9505, 1.0, 1.089};
            qw_pdf_cs_read_array(document, params, "WhitePoint", white, 3,
                                 lab_white);
            qw_pdf_cs_read_array(document, params, "Range", lab_range, 4,
                                 lab_range);
            kind = 6;
            components = 3;
        } else if (family_name != NULL &&
                   strcmp(family_name, "CalRGB") == 0) {
            QwPdfObj *params = qw_pdf_array_get(document, color_space, 1);
            static const double cal_white[3] = {0.9505, 1.0, 1.089};
            static const double cal_gamma[3] = {1.0, 1.0, 1.0};
            qw_pdf_cs_read_array(document, params, "WhitePoint", white, 3,
                                 cal_white);
            qw_pdf_cs_read_array(document, params, "Gamma", gamma, 3,
                                 cal_gamma);
            has_matrix = qw_pdf_dict_get(document, params, "Matrix") != NULL;
            if (has_matrix) {
                static const double identity[9] = {1.0, 0.0, 0.0, 0.0, 1.0,
                                                   0.0, 0.0, 0.0, 1.0};
                qw_pdf_cs_read_array(document, params, "Matrix", matrix, 9,
                                     identity);
            }
            kind = 7;
            components = 3;
        } else if (family_name != NULL &&
                   strcmp(family_name, "CalGray") == 0) {
            QwPdfObj *params = qw_pdf_array_get(document, color_space, 1);
            static const double gray_white[3] = {0.9505, 1.0, 1.089};
            double gray_gamma = 1.0;
            qw_pdf_cs_read_array(document, params, "WhitePoint", white, 3,
                                 gray_white);
            gray_gamma = qw_pdf_obj_number(
                document, qw_pdf_dict_get(document, params, "Gamma"), 1.0);
            gamma[0] = gray_gamma;
            kind = 8;
            components = 1;
        } else if (family_name != NULL &&
                   strcmp(family_name, "Separation") == 0) {
            QwPdfObj *alternate = qw_pdf_array_get(document, color_space, 2);
            QwPdfObj *transform = qw_pdf_array_get(document, color_space, 3);
            int alternate_kind = 0;
            int alternate_components =
                qw_pdf_color_space_info(document, alternate, &alternate_kind);
            if (alternate_components > 0 && transform != NULL) {
                tint_transform = transform;
                alt_kind = alternate_kind;
                alt_components = alternate_components;
                kind = 10;
                components = 1;
            }
        } else if (family_name != NULL &&
                   strcmp(family_name, "DeviceN") == 0) {
            QwPdfObj *colorants = qw_pdf_array_get(document, color_space, 1);
            QwPdfObj *alternate = qw_pdf_array_get(document, color_space, 2);
            QwPdfObj *transform = qw_pdf_array_get(document, color_space, 3);
            int alternate_kind = 0;
            int alternate_components =
                qw_pdf_color_space_info(document, alternate, &alternate_kind);
            size_t colorant_count =
                (colorants != NULL && colorants->kind == QW_PDF_ARRAY)
                    ? colorants->value.array.count : 0u;
            if (colorant_count >= 1u && colorant_count <= 4u &&
                alternate_components > 0 && transform != NULL) {
                tint_transform = transform;
                alt_kind = alternate_kind;
                alt_components = alternate_components;
                kind = 11;
                components = (int)colorant_count;
            }
        }
    }
    if (image_mask) {
        kind = 9;
        components = 1;
    }
    {
        QwPdfObj *mask = qw_pdf_stream_dict_get(document, image, "Mask");
        int mask_components =
            (kind == 4 || kind == 5) && palette_components > 0
                ? palette_components
                : components;
        if (mask != NULL && mask->kind == QW_PDF_ARRAY && mask_components > 0 &&
            mask_components <= 4 &&
            mask->value.array.count >= (size_t)mask_components * 2u) {
            size_t index;
            for (index = 0u; index < (size_t)mask_components * 2u; ++index) {
                mask_values[index] = qw_pdf_obj_number(
                    document, qw_pdf_array_get(document, mask, index), 0.0);
            }
            mask_component_count = mask_components;
            have_mask = 1;
        }
    }
    decode = qw_pdf_stream_dict_get(document, image, "Decode");
    if (decode != NULL && decode->kind == QW_PDF_ARRAY) {
        size_t needed = (size_t)components * 2u;
        size_t available = decode->value.array.count;
        size_t index;
        if (available >= needed && needed <= 8u) {
            for (index = 0; index < needed; ++index) {
                decode_values[index] = qw_pdf_obj_number(
                    document, qw_pdf_array_get(document, decode, index), 0.0);
            }
            have_decode = 1;
        }
    }
    if (kind == 0 || (kind != 4 && kind != 5 && kind != 9 && kind != 10 &&
                      kind != 11 && components != 1 && components != 3 &&
                      components != 4)) {
        return;
    }
    {
        size_t width = run->image_width;
        size_t height = run->image_height;
        size_t row_stride = (width * (size_t)components * (size_t)bits + 7u) / 8u;
        size_t total = row_stride * height;
        QwBuffer decoded;
        QwError decode_error;
        uint8_t *rgb = (uint8_t *)malloc(width * height * 3u);

        if (rgb == NULL || total == 0u) {
            free(rgb);
            return;
        }
        qw_buffer_init(&decoded);
        qw_error_clear(&decode_error);
        if (qw_pdf_stream_decode_buffer(document, image, raw, raw_size,
                                        &decoded, &decode_error) !=
                QW_STATUS_OK ||
            decoded.size < total) {
            qw_buffer_free(&decoded);
            free(rgb);
            return;
        }
        {
            size_t y;
            for (y = 0; y < height; ++y) {
                const uint8_t *row = decoded.data + y * row_stride;
                size_t x;
                for (x = 0; x < width; ++x) {
                    uint8_t *out = rgb + (y * width + x) * 3u;
                    if (kind == 4 || kind == 5) {
                        unsigned index =
                            qw_pdf_image_sample(row, x, bits);
                        if (index >= palette_entries) {
                            out[0] = out[1] = out[2] = 0u;
                        } else if (kind == 4) {
                            uint8_t gray =
                                palette[index * (size_t)palette_components];
                            out[0] = out[1] = out[2] = gray;
                        } else if (palette_lab) {
                            const uint8_t *entry =
                                palette + index * (size_t)palette_components;
                            double l_value = (double)entry[0] * 100.0 / 255.0;
                            double a_value = palette_lab_range[0] +
                                             (double)entry[1] *
                                                 (palette_lab_range[1] -
                                                  palette_lab_range[0]) /
                                                 255.0;
                            double b_value = palette_lab_range[2] +
                                             (double)entry[2] *
                                                 (palette_lab_range[3] -
                                                  palette_lab_range[2]) /
                                                 255.0;
                            qw_pdf_cs_lab_to_rgb(l_value, a_value, b_value,
                                                 palette_lab_white, out);
                        } else {
                            const uint8_t *entry =
                                palette + index * (size_t)palette_components;
                            out[0] = entry[0];
                            out[1] = entry[1];
                            out[2] = entry[2];
                        }
                        if (have_mask) {
                            int channel;
                            int masked = 1;
                            for (channel = 0; channel < 3; ++channel) {
                                int mask_channel =
                                    mask_component_count == 1 ? 0 : channel;
                                double low =
                                    mask_values[mask_channel * 2u] * 255.0;
                                double high =
                                    mask_values[mask_channel * 2u + 1u] * 255.0;
                                if ((double)out[channel] < low - 0.5 ||
                                    (double)out[channel] > high + 0.5) {
                                    masked = 0;
                                    break;
                                }
                            }
                            if (masked) {
                                out[0] = out[1] = out[2] = 255u;
                            }
                        }
                        continue;
                    }
                    if (kind == 6 || kind == 7 || kind == 8) {
                        double maximum = (double)((1u << (unsigned)(bits - 1)) *
                                                     2u - 1u);
                        double s0 = (double)qw_pdf_image_sample(
                                        row, kind == 8 ? x : x * 3u, bits) /
                                    maximum;
                        if (kind == 6) {
                            double s1 = (double)qw_pdf_image_sample(
                                            row, x * 3u + 1u, bits) / maximum;
                            double s2 = (double)qw_pdf_image_sample(
                                            row, x * 3u + 2u, bits) / maximum;
                            double a_value = lab_range[0] +
                                             s1 * (lab_range[1] - lab_range[0]);
                            double b_value = lab_range[2] +
                                             s2 * (lab_range[3] - lab_range[2]);
                            qw_pdf_cs_lab_to_rgb(s0 * 100.0, a_value, b_value,
                                                 white, out);
                        } else if (kind == 7) {
                            double s1 = (double)qw_pdf_image_sample(
                                            row, x * 3u + 1u, bits) / maximum;
                            double s2 = (double)qw_pdf_image_sample(
                                            row, x * 3u + 2u, bits) / maximum;
                            qw_pdf_cs_calrgb_to_rgb(s0, s1, s2, white, matrix,
                                                    has_matrix, gamma, out);
                        } else {
                            qw_pdf_cs_calgray_to_rgb(s0, white, gamma[0], out);
                        }
                        continue;
                    }
                    if (kind == 10 || kind == 11) {
                        double maximum = (double)((1u << (unsigned)(bits - 1)) *
                                                      2u - 1u);
                        double inputs[4];
                        double outputs[4] = {0.0, 0.0, 0.0, 0.0};
                        int index;
                        int converted = 0;
                        for (index = 0; index < components; ++index) {
                            inputs[index] = (double)qw_pdf_image_sample(
                                                row, x * (size_t)components +
                                                         (size_t)index,
                                                bits) / maximum;
                        }
                        if (qw_pdf_function_eval(document, tint_transform,
                                                 inputs, (size_t)components,
                                                 outputs,
                                                 (size_t)alt_components) ==
                            alt_components) {
                            if (alt_kind == 1) {
                                double gray = outputs[0];
                                uint8_t value;
                                if (gray < 0.0) gray = 0.0;
                                if (gray > 1.0) gray = 1.0;
                                value = (uint8_t)(gray * 255.0 + 0.5);
                                out[0] = value;
                                out[1] = value;
                                out[2] = value;
                                converted = 1;
                            } else if (alt_kind == 2) {
                                int c;
                                for (c = 0; c < 3; ++c) {
                                    double value = outputs[c];
                                    if (value < 0.0) value = 0.0;
                                    if (value > 1.0) value = 1.0;
                                    out[c] = (uint8_t)(value * 255.0 + 0.5);
                                }
                                converted = 1;
                            } else if (alt_kind == 3) {
                                double c = outputs[0];
                                double m = outputs[1];
                                double y_value = outputs[2];
                                double k = outputs[3];
                                if (c < 0.0) c = 0.0;
                                if (c > 1.0) c = 1.0;
                                if (m < 0.0) m = 0.0;
                                if (m > 1.0) m = 1.0;
                                if (y_value < 0.0) y_value = 0.0;
                                if (y_value > 1.0) y_value = 1.0;
                                if (k < 0.0) k = 0.0;
                                if (k > 1.0) k = 1.0;
                                out[0] = (uint8_t)((1.0 - c) * (1.0 - k) *
                                                       255.0 + 0.5);
                                out[1] = (uint8_t)((1.0 - m) * (1.0 - k) *
                                                       255.0 + 0.5);
                                out[2] = (uint8_t)((1.0 - y_value) *
                                                       (1.0 - k) * 255.0 + 0.5);
                                converted = 1;
                            }
                        }
                        if (!converted) {
                            out[0] = out[1] = out[2] = 0u;
                        }
                        continue;
                    }
                    if (kind == 9) {
                        /* Stencil mask: the decoded sample selects the colour
                         * (0 = paint, 1 = background); /Decode can invert it. */
                        int bit = qw_pdf_image_sample(row, x, bits) ? 1 : 0;
                        uint8_t gray;
                        if (have_decode) {
                            double value = decode_values[0] +
                                           (double)bit *
                                               (decode_values[1] -
                                                decode_values[0]);
                            bit = value >= 0.5 ? 1 : 0;
                        }
                        if (bit) {
                            gray = 255u;
                            out[0] = out[1] = out[2] = gray;
                        } else {
                            uint32_t paint = run->color;
                            out[0] = (uint8_t)((paint >> 16) & 0xFFu);
                            out[1] = (uint8_t)((paint >> 8) & 0xFFu);
                            out[2] = (uint8_t)(paint & 0xFFu);
                        }
                    } else if (kind == 1) {
                        uint8_t value = qw_pdf_image_component(
                            qw_pdf_image_sample(row, x, bits), bits,
                            have_decode ? decode_values[0] : 0.0,
                            have_decode ? decode_values[1] : 1.0);
                        if (have_mask) {
                            double low = mask_values[0] * 255.0;
                            double high = mask_values[1] * 255.0;
                            if ((double)value >= low - 0.5 &&
                                (double)value <= high + 0.5) {
                                value = 255u;
                            }
                        }
                        out[0] = out[1] = out[2] = value;
                    } else {
                        size_t base_index = x * (size_t)components;
                        uint8_t c = qw_pdf_image_component(
                            qw_pdf_image_sample(row, base_index, bits), bits,
                            have_decode ? decode_values[0] : 0.0,
                            have_decode ? decode_values[1] : 1.0);
                        uint8_t m = qw_pdf_image_component(
                            qw_pdf_image_sample(row, base_index + 1u, bits),
                            bits, have_decode ? decode_values[2] : 0.0,
                            have_decode ? decode_values[3] : 1.0);
                        uint8_t yv = qw_pdf_image_component(
                            qw_pdf_image_sample(row, base_index + 2u, bits),
                            bits, have_decode ? decode_values[4] : 0.0,
                            have_decode ? decode_values[5] : 1.0);
                        uint8_t k = 0u;
                        int masked = 0;
                        if (kind == 3) {
                            k = qw_pdf_image_component(
                                qw_pdf_image_sample(row, base_index + 3u,
                                                    bits),
                                bits, have_decode ? decode_values[6] : 0.0,
                                have_decode ? decode_values[7] : 1.0);
                        }
                        if (have_mask && kind != 7 && kind != 6 &&
                            kind != 8) {
                            double maximum = (double)((1u << (unsigned)
                                                           (bits - 1)) * 2u - 1u);
                            double scale = 255.0 / maximum;
                            uint8_t values[4] = {c, m, yv, k};
                            int count = kind == 3 ? 4 : 3;
                            int index;
                            masked = 1;
                            for (index = 0; index < count; ++index) {
                                double lo = mask_values[index * 2] * scale;
                                double hi = mask_values[index * 2 + 1] * scale;
                                if ((double)values[index] < lo - 0.5 ||
                                    (double)values[index] > hi + 0.5) {
                                    masked = 0;
                                    break;
                                }
                            }
                        }
                        if (masked) {
                            out[0] = out[1] = out[2] = 255u;
                        } else if (kind == 2) {
                            out[0] = c;
                            out[1] = m;
                            out[2] = yv;
                        } else {
                            out[0] = (uint8_t)(((255u - c) * (255u - k)) /
                                               255u);
                            out[1] = (uint8_t)(((255u - m) * (255u - k)) /
                                               255u);
                            out[2] = (uint8_t)(((255u - yv) * (255u - k)) /
                                               255u);
                        }
                    }
                }
            }
        }
        qw_pdf_composite_smask(document, image, rgb, width, height);

        qw_buffer_free(&decoded);
        qw_pdf_mirror_rgb(rgb, width, height, run->flip_x,
                           run->flip_y);
        {
            size_t png_bound = qwpng_rgb8_bound(run->image_width,
                                                     run->image_height);
            uint8_t *png =
                (uint8_t *)qw_arena_alloc(extractor->arena, png_bound, 1);
            size_t png_size = 0u;
            if (png != NULL &&
                qwpng_encode_rgb8(rgb, run->image_width,
                                       run->image_height, png, png_bound,
                                       &png_size) == QW_STATUS_OK) {
                run->image_media_type = "image/png";
                run->image_data = png;
                run->image_size = png_size;
            }
        }
        free(rgb);
    }
}

static void qw_pdf_show_image_stream(QwPdfExtractor *extractor,
                                     QwPdfObj *image, const uint8_t *raw,
                                     size_t raw_size, const char *name);



static void qw_pdf_path_reset(QwPdfPathState *path) {
    path->count = 0u;
    path->subpath_count = 0u;
    path->has_current = 0;
}

static void qw_pdf_path_begin(QwPdfPathState *path, double x, double y) {
    if (path->subpath_count >= 256u) {
        return;
    }
    path->subpath_start[path->subpath_count++] = path->count;
    if (path->count < 8192u) {
        path->points[path->count].x = x;
        path->points[path->count].y = y;
        path->count++;
    }
    path->has_current = 1;
    path->current_x = x;
    path->current_y = y;
}

static void qw_pdf_path_line(QwPdfPathState *path, double x, double y) {
    if (!path->has_current) {
        qw_pdf_path_begin(path, x, y);
        return;
    }
    if (path->count < 8192u) {
        path->points[path->count].x = x;
        path->points[path->count].y = y;
        path->count++;
    }
    path->current_x = x;
    path->current_y = y;
}



#define QW_PDF_SUPERSAMPLE 4

static void qw_pdf_segment_quad(double x0, double y0, double x1,
                               double y1, double half_width,
                               QwPdfPoint quad[4]) {
    double dx = x1 - x0;
    double dy = y1 - y0;
    double length = sqrt(dx * dx + dy * dy);
    double ux;
    double uy;
    double nx;
    double ny;
    if (length <= 0.0) {
        quad[0].x = quad[1].x = quad[2].x = quad[3].x = x0;
        quad[0].y = quad[1].y = quad[2].y = quad[3].y = y0;
        return;
    }
    ux = dx / length;
    uy = dy / length;
    nx = -uy * half_width;
    ny = ux * half_width;
    (void)ux;
    (void)uy;
    quad[0].x = x0 + nx;
    quad[0].y = y0 + ny;
    quad[1].x = x1 + nx;
    quad[1].y = y1 + ny;
    quad[2].x = x1 - nx;
    quad[2].y = y1 - ny;
    quad[3].x = x0 - nx;
    quad[3].y = y0 - ny;
}

/* Fills a supersampled coverage mask for one polygon set. */
static void qw_pdf_fill_subpath_mask(const QwPdfPoint *points, size_t start,
                                    size_t end, double y, double min_x,
                                    double max_x, size_t scaled_width,
                                    size_t scaled_height, uint8_t *mask,
                                    size_t row) {
    double crossings[512];
    int winding[512];
    size_t crossing_count = 0u;
    size_t vertex;
    size_t count;
    size_t edge;
    if (end < start + 3u) {
        return;
    }
    count = end - start;
    for (vertex = start; vertex < end; ++vertex) {
        size_t next = start + ((vertex - start + 1u) % count);
        double x0 = points[vertex].x;
        double y0 = points[vertex].y;
        double x1 = points[next].x;
        double y1 = points[next].y;
        if ((y0 <= y && y1 > y) || (y1 <= y && y0 > y)) {
            double t_line = (y - y0) / (y1 - y0);
            double x_cross = x0 + t_line * (x1 - x0);
            int direction = y1 > y0 ? 1 : -1;
            if (crossing_count < 512u) {
                crossings[crossing_count] = x_cross;
                winding[crossing_count] = direction;
                crossing_count++;
            }
        }
    }
    if (crossing_count < 2u) {
        return;
    }
    for (edge = 1u; edge < crossing_count; ++edge) {
        double key_x = crossings[edge];
        int key_w = winding[edge];
        size_t slot = edge;
        while (slot > 0u && crossings[slot - 1u] > key_x) {
            crossings[slot] = crossings[slot - 1u];
            winding[slot] = winding[slot - 1u];
            slot--;
        }
        crossings[slot] = key_x;
        winding[slot] = key_w;
    }
    for (edge = 0u; edge + 1u < crossing_count; edge += 2u) {
        double left = crossings[edge];
        double right = crossings[edge + 1u];
        size_t first;
        size_t last;
        size_t column;
        int wind = 0;
        size_t k;
        for (k = 0u; k <= edge; ++k) {
            wind += winding[k];
        }
        if (wind == 0) {
            continue;
        }
        if (left < min_x) left = min_x;
        if (right > max_x) right = max_x;
        if (right <= left) continue;
        first = (size_t)((left - min_x) * QW_PDF_SUPERSAMPLE);
        last = (size_t)((right - min_x) * QW_PDF_SUPERSAMPLE + 0.999);
        if (last > scaled_width) last = scaled_width;
        for (column = first; column < last; ++column) {
            mask[row * scaled_width + column] = 255u;
        }
    }
    (void)scaled_height;
}

static void qw_pdf_build_mask(const QwPdfPoint *points,
                              const size_t *subpath_start,
                              size_t subpath_count, size_t total,
                              int even_odd, double min_x, double min_y,
                              double max_x, double max_y,
                              size_t scaled_width, size_t scaled_height,
                              uint8_t *mask, int union_mode) {
    size_t row;
    (void)min_y;
    for (row = 0u; row < scaled_height; ++row) {
        double y = max_y - ((double)row + 0.5) / (double)QW_PDF_SUPERSAMPLE;
        double crossings[512];
        int winding[512];
        size_t crossing_count = 0u;
        size_t subpath;
        size_t edge;
        if (union_mode) {
            for (subpath = 0u; subpath < subpath_count; ++subpath) {
                size_t ustart = subpath_start[subpath];
                size_t uend = (subpath + 1u < subpath_count)
                                  ? subpath_start[subpath + 1u]
                                  : total;
                qw_pdf_fill_subpath_mask(points, ustart, uend, y, min_x,
                                         max_x, scaled_width, scaled_height,
                                         mask, row);
            }
            continue;
        }
        for (subpath = 0u; subpath < subpath_count; ++subpath) {
            size_t start = subpath_start[subpath];
            size_t end = (subpath + 1u < subpath_count)
                             ? subpath_start[subpath + 1u]
                             : total;
            size_t vertex;
            size_t count;
            if (end < start + 3u) {
                continue;
            }
            count = end - start;
            for (vertex = start; vertex < end; ++vertex) {
                size_t next = start + ((vertex - start + 1u) % count);
                double x0 = points[vertex].x;
                double y0 = points[vertex].y;
                double x1 = points[next].x;
                double y1 = points[next].y;
                if ((y0 <= y && y1 > y) || (y1 <= y && y0 > y)) {
                    double t_line = (y - y0) / (y1 - y0);
                    double x_cross = x0 + t_line * (x1 - x0);
                    int direction = y1 > y0 ? 1 : -1;
                    if (crossing_count < 512u) {
                        crossings[crossing_count] = x_cross;
                        winding[crossing_count] = direction;
                        crossing_count++;
                    }
                }
            }
        }
        if (crossing_count < 2u) {
            continue;
        }
        for (edge = 1u; edge < crossing_count; ++edge) {
            double key_x = crossings[edge];
            int key_w = winding[edge];
            size_t slot = edge;
            while (slot > 0u && crossings[slot - 1u] > key_x) {
                crossings[slot] = crossings[slot - 1u];
                winding[slot] = winding[slot - 1u];
                slot--;
            }
            crossings[slot] = key_x;
            winding[slot] = key_w;
        }
        for (edge = 0u; edge + 1u < crossing_count; edge += 2u) {
            double left = crossings[edge];
            double right = crossings[edge + 1u];
            int inside = 1;
            size_t first;
            size_t last;
            size_t column;
            if (!even_odd) {
                int wind = 0;
                size_t k;
                for (k = 0u; k <= edge; ++k) {
                    wind += winding[k];
                }
                inside = wind != 0;
            }
            if (!inside) {
                continue;
            }
            if (left < min_x) left = min_x;
            if (right > max_x) right = max_x;
            if (right <= left) continue;
            first = (size_t)((left - min_x) * QW_PDF_SUPERSAMPLE);
            last = (size_t)((right - min_x) * QW_PDF_SUPERSAMPLE + 0.999);
            if (last > scaled_width) last = scaled_width;
            for (column = first; column < last; ++column) {
                mask[row * scaled_width + column] = 255u;
            }
        }
    }
}

/* Averages a supersampled mask down to per-pixel coverage. */
static void qw_pdf_downsample(const uint8_t *mask, size_t scaled_width,
                              size_t width, size_t height,
                              uint8_t *coverage) {
    size_t row;
    for (row = 0u; row < height; ++row) {
        size_t column;
        for (column = 0u; column < width; ++column) {
            size_t scaled_y = row * QW_PDF_SUPERSAMPLE;
            size_t scaled_x = column * QW_PDF_SUPERSAMPLE;
            unsigned sum = 0u;
            size_t sy;
            size_t sx;
            for (sy = 0u; sy < QW_PDF_SUPERSAMPLE; ++sy) {
                for (sx = 0u; sx < QW_PDF_SUPERSAMPLE; ++sx) {
                    sum += mask[(scaled_y + sy) * scaled_width + scaled_x + sx];
                }
            }
            coverage[row * width + column] =
                (uint8_t)(sum / (QW_PDF_SUPERSAMPLE * QW_PDF_SUPERSAMPLE));
        }
    }
}

/* Rasterises polygon sets into one image block. The optional fill mask is
 * composited first, then the stroke mask, both with 4x supersampling. */
static void qw_pdf_paint_shape2(QwPdfExtractor *extractor,
                                const QwPdfPoint *fill_points,
                                const size_t *fill_start,
                                size_t fill_subpaths, size_t fill_total,
                                int even_odd, int have_fill,
                                const QwPdfPoint *stroke_points,
                                const size_t *stroke_start,
                                size_t stroke_subpaths, size_t stroke_total,
                                uint32_t fill_colour,
                                uint32_t stroke_colour, double min_x,
                                double min_y, double max_x, double max_y) {
    size_t width;
    size_t height;
    size_t scaled_width;
    size_t scaled_height;
    uint8_t *fill_mask = NULL;
    uint8_t *stroke_mask = NULL;
    uint8_t *fill_cov = NULL;
    uint8_t *stroke_cov = NULL;
    uint8_t *rgb;
    QwPdfTextRun run;
    size_t pixel;

    {
        double page_width =
            extractor->page->media_x1 - extractor->page->media_x0;
        double page_height =
            extractor->page->media_y1 - extractor->page->media_y0;
        if (min_x < 0.0) min_x = 0.0;
        if (min_y < 0.0) min_y = 0.0;
        if (max_x > page_width) max_x = page_width;
        if (max_y > page_height) max_y = page_height;
        if (extractor->state.has_clip) {
            if (min_x < extractor->state.clip_x0) {
                min_x = extractor->state.clip_x0;
            }
            if (min_y < extractor->state.clip_y0) {
                min_y = extractor->state.clip_y0;
            }
            if (max_x > extractor->state.clip_x1) {
                max_x = extractor->state.clip_x1;
            }
            if (max_y > extractor->state.clip_y1) {
                max_y = extractor->state.clip_y1;
            }
        }
        if (max_x <= min_x || max_y <= min_y) {
            return;
        }
    }
    min_x = floor(min_x);
    min_y = floor(min_y);
    max_x = ceil(max_x);
    max_y = ceil(max_y);
    width = (size_t)(max_x - min_x);
    height = (size_t)(max_y - min_y);
    if (width == 0u || height == 0u || width > 2048u || height > 2048u) {
        return;
    }
    scaled_width = width * QW_PDF_SUPERSAMPLE;
    scaled_height = height * QW_PDF_SUPERSAMPLE;
    rgb = (uint8_t *)malloc(width * height * 3u);
    fill_cov = (uint8_t *)calloc(width * height, 1u);
    stroke_cov = (uint8_t *)calloc(width * height, 1u);
    if (rgb == NULL || fill_cov == NULL || stroke_cov == NULL) {
        free(rgb);
        free(fill_cov);
        free(stroke_cov);
        return;
    }
    if (have_fill) {
        fill_mask = (uint8_t *)calloc(scaled_width * scaled_height, 1u);
        if (fill_mask == NULL) {
            free(rgb);
            free(fill_cov);
            free(stroke_cov);
            return;
        }
        qw_pdf_build_mask(fill_points, fill_start, fill_subpaths, fill_total,
                          even_odd, min_x, min_y, max_x, max_y, scaled_width,
                          scaled_height, fill_mask, 0);
        qw_pdf_downsample(fill_mask, scaled_width, width, height, fill_cov);
        free(fill_mask);
    }
    if (stroke_total >= 3u) {
        stroke_mask = (uint8_t *)calloc(scaled_width * scaled_height, 1u);
        if (stroke_mask == NULL) {
            free(rgb);
            free(fill_cov);
            free(stroke_cov);
            return;
        }
        qw_pdf_build_mask(stroke_points, stroke_start, stroke_subpaths,
                          stroke_total, 0, min_x, min_y, max_x, max_y,
                          scaled_width, scaled_height, stroke_mask, 1);
        qw_pdf_downsample(stroke_mask, scaled_width, width, height,
                          stroke_cov);
        free(stroke_mask);
    }
    for (pixel = 0u; pixel < width * height; ++pixel) {
        unsigned fill_alpha = fill_cov[pixel];
        uint8_t *target = rgb + pixel * 3u;
        unsigned channel;
        for (channel = 0u; channel < 3u; ++channel) {
            double base = 255.0;
            double fill_value =
                (double)((fill_colour >> (16u - channel * 8u)) & 0xFFu);
            if (extractor->state.pattern_tiles != NULL &&
                extractor->state.pattern_width > 0u &&
                extractor->state.pattern_height > 0u) {
                long tw = (long)extractor->state.pattern_width;
                long th = (long)extractor->state.pattern_height;
                long px = (long)(min_x + (double)(pixel % width));
                long py = (long)(max_y - 1.0 - (double)(pixel / width));
                long tx = px % tw;
                long ty = py % th;
                if (tx < 0) {
                    tx += tw;
                }
                if (ty < 0) {
                    ty += th;
                }
                /* The tile is stored top-down while device y grows upwards. */
                ty = th - 1 - ty;
                fill_value = (double)extractor->state.pattern_tiles[
                    ((size_t)ty * (size_t)tw + (size_t)tx) * 3u + channel];
            }
            double stroke_value =
                (double)((stroke_colour >> (16u - channel * 8u)) & 0xFFu);
            double fill_alpha_f = (double)fill_alpha / 255.0;
            double stroke_alpha_f = (double)stroke_cov[pixel] / 255.0;
            double value = base * (1.0 - fill_alpha_f) +
                           fill_value * fill_alpha_f;
            value = value * (1.0 - stroke_alpha_f) +
                    stroke_value * stroke_alpha_f;
            target[channel] = (uint8_t)(value + 0.5);
        }
    }
    free(fill_cov);
    free(stroke_cov);
    memset(&run, 0, sizeof(run));
    run.is_image = 1;
    run.bbox.x0 = min_x;
    run.bbox.y0 = min_y;
    run.bbox.x1 = min_x + (double)width;
    run.bbox.y1 = min_y + (double)height;
    run.image_width = (uint32_t)width;
    run.image_height = (uint32_t)height;
    {
        size_t bound = qwpng_rgb8_bound((uint32_t)width,
                                             (uint32_t)height);
        uint8_t *png = bound != 0u
            ? (uint8_t *)qw_arena_alloc(extractor->arena, bound, 1)
            : NULL;
        size_t png_size = 0u;
        if (png != NULL &&
            qwpng_encode_rgb8(rgb, (uint32_t)width, (uint32_t)height, png,
                                   bound, &png_size) == QW_STATUS_OK) {
            run.image_media_type = "image/png";
            run.image_data = png;
            run.image_size = png_size;
        }
    }
    free(rgb);
    if (run.image_data != NULL) {
        qw_pdf_push_run(extractor, &run);
    }
}

/* Rasterises the current path with the current fill colour. */
static void qw_pdf_load_pattern_tile(QwPdfExtractor *extractor,
                                     const char *name);
/* Renders a tiling pattern's content into one RGB tile by extracting the
 * pattern page and compositing its image runs (the painter emits one run per
 * fill, so the tile must merge them). */
static void qw_pdf_load_pattern_tile(QwPdfExtractor *extractor,
                                     const char *name) {
    QwPdfDocument *document = extractor->document;
    QwPdfObj *patterns;
    QwPdfObj *pattern;
    QwPdfObj *bbox;
    QwBuffer stream_data;
    QwError error;
    double width;
    double height;
    QwPdfPage pattern_page;
    QwPdfPageText text;
    uint8_t *tile;
    uint32_t tile_width;
    uint32_t tile_height;
    size_t run_index;
    int painted = 0;

    extractor->state.pattern_tiles = NULL;
    extractor->state.pattern_count = 0;
    if (name == NULL || extractor->resources == NULL) {
        return;
    }
    patterns = qw_pdf_resolve(
        document, qw_pdf_dict_get(document, extractor->resources, "Pattern"));
    if (patterns == NULL) {
        return;
    }
    pattern = qw_pdf_resolve(document,
                             qw_pdf_dict_get(document, patterns, name));
    if (pattern == NULL || pattern->kind != QW_PDF_STREAM) {
        return;
    }
    if (qw_pdf_obj_number(document,
                          qw_pdf_dict_get(document, pattern, "PatternType"),
                          0.0) != 1.0) {
        return;
    }
    bbox = qw_pdf_dict_get(document, pattern, "BBox");
    if (bbox == NULL || bbox->kind != QW_PDF_ARRAY ||
        bbox->value.array.count < 4u) {
        return;
    }
    width = qw_pdf_obj_number(document, qw_pdf_array_get(document, bbox, 2),
                              0.0) -
            qw_pdf_obj_number(document, qw_pdf_array_get(document, bbox, 0),
                              0.0);
    height = qw_pdf_obj_number(document, qw_pdf_array_get(document, bbox, 3),
                               0.0) -
             qw_pdf_obj_number(document, qw_pdf_array_get(document, bbox, 1),
                               0.0);
    if (width < 1.0) {
        width = 1.0;
    }
    if (height < 1.0) {
        height = 1.0;
    }
    if (width > 512.0) {
        width = 512.0;
    }
    if (height > 512.0) {
        height = 512.0;
    }
    tile_width = (uint32_t)width;
    tile_height = (uint32_t)height;
    tile = (uint8_t *)qw_arena_alloc(extractor->arena,
                                     (size_t)tile_width * tile_height * 3u, 1);
    if (tile == NULL) {
        return;
    }
    memset(tile, 255, (size_t)tile_width * tile_height * 3u);
    qw_buffer_init(&stream_data);
    qw_error_clear(&error);
    if (qw_pdf_stream_decode(document, pattern, &stream_data, &error) !=
            QW_STATUS_OK ||
        stream_data.size == 0u) {
        qw_buffer_free(&stream_data);
        return;
    }
    memset(&pattern_page, 0, sizeof(pattern_page));
    pattern_page.media_x1 = width;
    pattern_page.media_y1 = height;
    pattern_page.content = stream_data;
    memset(&text, 0, sizeof(text));
    if (qw_pdf_extract_text(document, &pattern_page, extractor->arena, &text,
                            NULL) == QW_STATUS_OK) {
        for (run_index = 0u; run_index < text.run_count; ++run_index) {
            const QwPdfTextRun *run = &text.runs[run_index];
            uint8_t *pixels = NULL;
            uint32_t pixel_width = 0u;
            uint32_t pixel_height = 0u;
            uint32_t x;
            uint32_t y;
            if (!run->is_image || run->image_data == NULL ||
                run->image_media_type == NULL ||
                strcmp(run->image_media_type, "image/png") != 0) {
                continue;
            }
            if (qwpng_decode_rgb8(run->image_data, run->image_size,
                                        &pixels, &pixel_width, &pixel_height) != QW_STATUS_OK) {
                continue;
            }
            for (y = 0u; y < pixel_height && y < tile_height; ++y) {
                for (x = 0u; x < pixel_width && x < tile_width; ++x) {
                    size_t target =
                        ((size_t)y * tile_width + x) * 3u;
                    size_t source = ((size_t)y * pixel_width + x) * 3u;
                    tile[target] = pixels[source];
                    tile[target + 1u] = pixels[source + 1u];
                    tile[target + 2u] = pixels[source + 2u];
                }
            }
            painted = 1;
        }
    }
    qw_buffer_free(&stream_data);
    if (painted) {
        extractor->state.pattern_tiles = tile;
        extractor->state.pattern_width = tile_width;
        extractor->state.pattern_height = tile_height;
        extractor->state.pattern_count = 1;
    }
}


static void qw_pdf_fill_path(QwPdfExtractor *extractor, int even_odd) {
    QwPdfPathState *path = &extractor->path;
    QwPdfPoint points[8192];
    size_t total = path->count;
    size_t index;
    double min_x = 0.0;
    double min_y = 0.0;
    double max_x = 0.0;
    double max_y = 0.0;

    if (total < 3u || path->subpath_count == 0u) {
        qw_pdf_path_reset(path);
        return;
    }
    for (index = 0u; index < total; ++index) {
        QwPdfPoint mapped =
            qw_pdf_apply(&extractor->state.ctm, path->points[index].x,
                         path->points[index].y);
        points[index] = mapped;
        if (index == 0u) {
            min_x = max_x = mapped.x;
            min_y = max_y = mapped.y;
        } else {
            if (mapped.x < min_x) min_x = mapped.x;
            if (mapped.x > max_x) max_x = mapped.x;
            if (mapped.y < min_y) min_y = mapped.y;
            if (mapped.y > max_y) max_y = mapped.y;
        }
    }
    qw_pdf_paint_shape2(extractor, points, path->subpath_start,
                        path->subpath_count, total, even_odd, 1, NULL, NULL,
                        0u, 0u, qw_pdf_rgb_color(&extractor->state), 0u, min_x,
                        min_y, max_x, max_y);
    qw_pdf_path_reset(path);
}

/* Appends a flattened cubic Bezier (16 segments) to the current path. */
static void qw_pdf_path_cubic(QwPdfPathState *path, double x1, double y1,
                              double x2, double y2, double x3, double y3) {
    enum { SEGMENTS = 16 };
    double start_x = path->current_x;
    double start_y = path->current_y;
    int step;
    if (!path->has_current) {
        return;
    }
    for (step = 1; step <= SEGMENTS; ++step) {
        double t = (double)step / (double)SEGMENTS;
        double u = 1.0 - t;
        double x = u * u * u * start_x + 3.0 * u * u * t * x1 +
                   3.0 * u * t * t * x2 + t * t * t * x3;
        double y = u * u * u * start_y + 3.0 * u * u * t * y1 +
                   3.0 * u * t * t * y2 + t * t * t * y3;
        qw_pdf_path_line(path, x, y);
    }
}

/* Emits the quads for one subpath, honouring the dash pattern when set.
 * Dash state (index/remaining) is carried across segments by the caller. */
static void qw_pdf_emit_stroke_quads(const QwPdfPoint *points, size_t start,
                                     size_t end, double half_width,
                                     int dash_count, const double *dash,
                                     int *dash_index, double *dash_remain,
                                     int *dash_on, QwPdfPoint *segments,
                                     size_t *segment_start,
                                     size_t *segment_count,
                                     size_t *point_count) {
    size_t vertex;
    for (vertex = start; vertex + 1u < end; ++vertex) {
        double x0 = points[vertex].x;
        double y0 = points[vertex].y;
        double x1 = points[vertex + 1u].x;
        double y1 = points[vertex + 1u].y;
        double dx = x1 - x0;
        double dy = y1 - y0;
        double length = sqrt(dx * dx + dy * dy);
        double position = 0.0;
        if (length <= 0.0) {
            continue;
        }
        if (dash_count <= 0) {
            QwPdfPoint quad[4];
            if (*point_count + 4u > 8192u || *segment_count >= 256u) {
                return;
            }
            qw_pdf_segment_quad(x0, y0, x1, y1, half_width, quad);
            segment_start[(*segment_count)++] = *point_count;
            segments[(*point_count)++] = quad[0];
            segments[(*point_count)++] = quad[1];
            segments[(*point_count)++] = quad[2];
            segments[(*point_count)++] = quad[3];
            continue;
        }
        while (position < length - 1e-9) {
            double step = length - position;
            if (step > *dash_remain) {
                step = *dash_remain;
            }
            if (*dash_on) {
                double xa = x0 + dx * (position / length);
                double ya = y0 + dy * (position / length);
                double xb = x0 + dx * ((position + step) / length);
                double yb = y0 + dy * ((position + step) / length);
                QwPdfPoint quad[4];
                if (*point_count + 4u > 8192u || *segment_count >= 256u) {
                    return;
                }
                qw_pdf_segment_quad(xa, ya, xb, yb, half_width, quad);
                segment_start[(*segment_count)++] = *point_count;
                segments[(*point_count)++] = quad[0];
                segments[(*point_count)++] = quad[1];
                segments[(*point_count)++] = quad[2];
                segments[(*point_count)++] = quad[3];
            }
            position += step;
            *dash_remain -= step;
            if (*dash_remain <= 1e-9) {
                *dash_index = (*dash_index + 1) % dash_count;
                *dash_on = !*dash_on;
                *dash_remain = dash[*dash_index];
                if (*dash_remain <= 0.0) {
                    *dash_remain = 1e-9;
                }
            }
        }
    }
}

/* Rasterises the current path as stroked segments (thick quads). Joins are
 * approximated by overlapping segment quads; curves are not interpolated. */
static void qw_pdf_stroke_path(QwPdfExtractor *extractor) {
    QwPdfPathState *path = &extractor->path;
    QwPdfPoint points[8192];
    QwPdfPoint segments[8192];
    size_t segment_start[256];
    size_t segment_count = 0u;
    size_t total = path->count;
    double half_width;
    double min_x = 0.0;
    double min_y = 0.0;
    double max_x = 0.0;
    double max_y = 0.0;
    size_t index;
    size_t subpath;
    size_t point_count = 0u;

    if (total < 2u || path->subpath_count == 0u) {
        qw_pdf_path_reset(path);
        return;
    }
    half_width = extractor->state.line_width > 0.0
                     ? extractor->state.line_width * 0.5
                     : 0.5;
    for (index = 0u; index < total; ++index) {
        points[index] = qw_pdf_apply(&extractor->state.ctm,
                                     path->points[index].x,
                                     path->points[index].y);
    }
    min_x = max_x = points[0].x;
    min_y = max_y = points[0].y;
    for (index = 0u; index < total; ++index) {
        if (points[index].x < min_x) min_x = points[index].x;
        if (points[index].x > max_x) max_x = points[index].x;
        if (points[index].y < min_y) min_y = points[index].y;
        if (points[index].y > max_y) max_y = points[index].y;
    }
    min_x -= half_width + 1.0;
    min_y -= half_width + 1.0;
    max_x += half_width + 1.0;
    max_y += half_width + 1.0;
    {
        int dash_index = 0;
        int dash_on = 1;
        double dash_remain = 0.0;
        double phase = extractor->state.dash_phase;
        int dash_count = extractor->state.dash_count;
        if (dash_count > 0) {
            dash_remain = extractor->state.dash[0];
            while (phase > 0.0 && dash_remain > 0.0) {
                double step = phase < dash_remain ? phase : dash_remain;
                phase -= step;
                dash_remain -= step;
                if (dash_remain <= 1e-9) {
                    dash_index = (dash_index + 1) % dash_count;
                    dash_on = !dash_on;
                    dash_remain = extractor->state.dash[dash_index];
                }
            }
        }
        for (subpath = 0u; subpath < path->subpath_count; ++subpath) {
            size_t start_edge = path->subpath_start[subpath];
            size_t end_edge = (subpath + 1u < path->subpath_count)
                                  ? path->subpath_start[subpath + 1u]
                                  : total;
            qw_pdf_emit_stroke_quads(points, start_edge, end_edge, half_width,
                                     dash_count, extractor->state.dash,
                                     &dash_index, &dash_remain, &dash_on,
                                     segments, segment_start, &segment_count,
                                     &point_count);
        }
    }
    if (segment_count == 0u) {
        qw_pdf_path_reset(path);
        return;
    }
    qw_pdf_paint_shape2(extractor, NULL, NULL, 0u, 0u, 0, 0, segments,
                        segment_start, segment_count, point_count, 0u,
                        qw_pdf_rgb_stroke_color(&extractor->state), min_x,
                        min_y, max_x, max_y);
    qw_pdf_path_reset(path);
}

/* Paints the current path with both the fill and the stroke colour in a single
 * image block (the `B`/`b` operators). */
static void qw_pdf_fill_and_stroke(QwPdfExtractor *extractor, int even_odd) {
    QwPdfPathState *path = &extractor->path;
    QwPdfPoint points[8192];
    QwPdfPoint segments[8192];
    size_t segment_start[256];
    size_t segment_count = 0u;
    size_t total = path->count;
    double half_width;
    double min_x = 0.0;
    double min_y = 0.0;
    double max_x = 0.0;
    double max_y = 0.0;
    size_t index;
    size_t subpath;
    size_t point_count = 0u;

    if (total < 3u || path->subpath_count == 0u) {
        qw_pdf_path_reset(path);
        return;
    }
    half_width = extractor->state.line_width > 0.0
                     ? extractor->state.line_width * 0.5
                     : 0.5;
    for (index = 0u; index < total; ++index) {
        points[index] = qw_pdf_apply(&extractor->state.ctm,
                                     path->points[index].x,
                                     path->points[index].y);
    }
    min_x = max_x = points[0].x;
    min_y = max_y = points[0].y;
    for (index = 0u; index < total; ++index) {
        if (points[index].x < min_x) min_x = points[index].x;
        if (points[index].x > max_x) max_x = points[index].x;
        if (points[index].y < min_y) min_y = points[index].y;
        if (points[index].y > max_y) max_y = points[index].y;
    }
    if (min_x > extractor->page->media_x1 || max_x < extractor->page->media_x0 ||
        min_y > extractor->page->media_y1 || max_y < extractor->page->media_y0) {
        qw_pdf_path_reset(path);
        return;
    }
    min_x -= half_width + 1.0;
    min_y -= half_width + 1.0;
    max_x += half_width + 1.0;
    max_y += half_width + 1.0;
    for (subpath = 0u; subpath < path->subpath_count; ++subpath) {
        size_t start_edge = path->subpath_start[subpath];
        size_t end_edge = (subpath + 1u < path->subpath_count)
                              ? path->subpath_start[subpath + 1u]
                              : total;
        size_t vertex;
        for (vertex = start_edge; vertex + 1u < end_edge; ++vertex) {
            double x0 = points[vertex].x;
            double y0 = points[vertex].y;
            double x1 = points[vertex + 1u].x;
            double y1 = points[vertex + 1u].y;
            double dx = x1 - x0;
            double dy = y1 - y0;
            double length = sqrt(dx * dx + dy * dy);
            if (length <= 0.0) {
                continue;
            }
            QwPdfPoint quad[4];
            if (point_count + 4u > 8192u || segment_count >= 256u) {
                break;
            }
            qw_pdf_segment_quad(x0, y0, x1, y1, half_width, quad);
            segment_start[segment_count++] = point_count;
            segments[point_count++] = quad[0];
            segments[point_count++] = quad[1];
            segments[point_count++] = quad[2];
            segments[point_count++] = quad[3];
            if ((vertex > start_edge ||
                 (vertex == start_edge && end_edge - start_edge > 2u &&
                  fabs(points[start_edge].x - points[end_edge - 1u].x) <
                      1e-6 &&
                  fabs(points[start_edge].y - points[end_edge - 1u].y) <
                      1e-6)) &&
                point_count + 4u <= 8192u && segment_count < 256u) {
                /* Joint square around the vertex shared with the previous
                 * segment (approximates the miter join). */
                segment_start[segment_count++] = point_count;
                /* Clockwise, matching the segment quads so the nonzero rule
                 * does not cancel the overlap. */
                segments[point_count].x = x0 - half_width;
                segments[point_count++].y = y0 - half_width;
                segments[point_count].x = x0 - half_width;
                segments[point_count++].y = y0 + half_width;
                segments[point_count].x = x0 + half_width;
                segments[point_count++].y = y0 + half_width;
                segments[point_count].x = x0 + half_width;
                segments[point_count++].y = y0 - half_width;
            }
        }
    }
    qw_pdf_paint_shape2(extractor, points, path->subpath_start,
                        path->subpath_count, total, even_odd, 1, segments,
                        segment_start, segment_count, point_count,
                        qw_pdf_rgb_color(&extractor->state),
                        qw_pdf_rgb_stroke_color(&extractor->state), min_x,
                        min_y, max_x, max_y);
    qw_pdf_path_reset(path);
}

/* Renders an axial (type 2) or radial (type 3) shading into a full-page RGB
 * image block. Clipping to the current path is not applied. */
static void qw_pdf_show_shading(QwPdfExtractor *extractor, const char *name) {
    QwPdfObj *resources = extractor->resources;
    QwPdfObj *shadings;
    QwPdfObj *shading;
    long long shading_type;
    QwPdfObj *coords;
    QwPdfObj *function;
    QwPdfObj *color_space;
    double x0 = 0.0;
    double y0 = 0.0;
    double x1 = 1.0;
    double y1 = 0.0;
    double r0 = 0.0;
    double r1 = 1.0;
    double page_width;
    double page_height;
    int color_kind = 0;
    int color_components = 0;
    size_t width;
    size_t height;
    uint8_t *rgb;
    QwPdfTextRun run;
    size_t pixel;

    if (resources == NULL || name == NULL) {
        return;
    }
    shadings = qw_pdf_dict_get(extractor->document, resources, "Shading");
    if (shadings == NULL) {
        return;
    }
    shading = qw_pdf_dict_get(extractor->document, shadings, name);
    if (shading != NULL) {
        shading = qw_pdf_resolve(extractor->document, shading);
    }
    if (shading == NULL) {
        return;
    }
    shading_type = qw_pdf_obj_int(
        extractor->document,
        qw_pdf_dict_get(extractor->document, shading, "ShadingType"), 0);
    coords = qw_pdf_resolve(extractor->document,
                            qw_pdf_dict_get(extractor->document, shading,
                                            "Coords"));
    function = qw_pdf_resolve(extractor->document,
                              qw_pdf_dict_get(extractor->document, shading,
                                              "Function"));
    color_space = qw_pdf_resolve(
        extractor->document,
        qw_pdf_dict_get(extractor->document, shading, "ColorSpace"));
    if ((shading_type != 2 && shading_type != 3) || coords == NULL ||
        function == NULL || color_space == NULL) {
        return;
    }
    color_components = qw_pdf_color_space_info(extractor->document,
                                               color_space, &color_kind);
    if (color_components < 1 || color_components > 4) {
        return;
    }
    if (coords->kind == QW_PDF_ARRAY && coords->value.array.count >= 4u) {
        if (shading_type == 3 && coords->value.array.count >= 6u) {
            /* Radial: [x0 y0 r0 x1 y1 r1]. */
            x0 = qw_pdf_obj_number(
                extractor->document,
                qw_pdf_array_get(extractor->document, coords, 0), 0.0);
            y0 = qw_pdf_obj_number(
                extractor->document,
                qw_pdf_array_get(extractor->document, coords, 1), 0.0);
            r0 = qw_pdf_obj_number(
                extractor->document,
                qw_pdf_array_get(extractor->document, coords, 2), 0.0);
            r1 = qw_pdf_obj_number(
                extractor->document,
                qw_pdf_array_get(extractor->document, coords, 5), 1.0);
        } else {
            x0 = qw_pdf_obj_number(
                extractor->document,
                qw_pdf_array_get(extractor->document, coords, 0), 0.0);
            y0 = qw_pdf_obj_number(
                extractor->document,
                qw_pdf_array_get(extractor->document, coords, 1), 0.0);
            x1 = qw_pdf_obj_number(
                extractor->document,
                qw_pdf_array_get(extractor->document, coords, 2), 1.0);
            y1 = qw_pdf_obj_number(
                extractor->document,
                qw_pdf_array_get(extractor->document, coords, 3), 0.0);
        }
    }
    page_width = extractor->page->media_x1 - extractor->page->media_x0;
    page_height = extractor->page->media_y1 - extractor->page->media_y0;
    width = (size_t)page_width;
    height = (size_t)page_height;
    if (width == 0u || height == 0u || width > 8192u || height > 8192u) {
        return;
    }
    rgb = (uint8_t *)malloc(width * height * 3u);
    if (rgb == NULL) {
        return;
    }
    for (pixel = 0u; pixel < width * height; ++pixel) {
        size_t px = pixel % width;
        size_t py = pixel / width;
        double x = (double)px + (shading_type == 3 ? 0.5 : 0.0);
        double y = page_height -
                   ((double)py + (shading_type == 3 ? 0.5 : 0.0));
        double t = 0.0;
        double inputs[1];
        double outputs[4] = {0.0, 0.0, 0.0, 0.0};
        int produced;
        if (shading_type == 2) {
            double dx = x1 - x0;
            double dy = y1 - y0;
            double length_squared = dx * dx + dy * dy;
            if (length_squared > 0.0) {
                t = ((x - x0) * dx + (y - y0) * dy) / length_squared;
            }
        } else {
            double center_distance =
                sqrt((x - x0) * (x - x0) + (y - y0) * (y - y0));
            if (r1 > r0) {
                t = (center_distance - r0) / (r1 - r0);
            }
        }
        if (t < 0.0) t = 0.0;
        if (t > 1.0) t = 1.0;
        inputs[0] = t;
        produced = qw_pdf_function_eval(extractor->document, function, inputs,
                                        1u, outputs,
                                        (size_t)color_components);
        if (produced != color_components) {
            rgb[pixel * 3u] = rgb[pixel * 3u + 1u] = rgb[pixel * 3u + 2u] =
                (uint8_t)(t * 255.0 + 0.5);
            continue;
        }
        {
            int channel;
            for (channel = 0; channel < 3; ++channel) {
                double value = outputs[color_components == 1 ? 0 : channel];
                if (value < 0.0) value = 0.0;
                if (value > 1.0) value = 1.0;
                rgb[pixel * 3u + (size_t)channel] =
                    (uint8_t)(value * 255.0 + 0.5);
            }
        }
    }
    memset(&run, 0, sizeof(run));
    run.is_image = 1;
    run.bbox.x0 = 0.0;
    run.bbox.y0 = 0.0;
    run.bbox.x1 = page_width;
    run.bbox.y1 = page_height;
    run.image_width = (uint32_t)width;
    run.image_height = (uint32_t)height;
    {
        size_t bound = qwpng_rgb8_bound((uint32_t)width,
                                             (uint32_t)height);
        uint8_t *png = bound != 0u
            ? (uint8_t *)qw_arena_alloc(extractor->arena, bound, 1)
            : NULL;
        size_t png_size = 0u;
        if (png != NULL &&
            qwpng_encode_rgb8(rgb, (uint32_t)width, (uint32_t)height, png,
                                   bound, &png_size) == QW_STATUS_OK) {
            run.image_media_type = "image/png";
            run.image_data = png;
            run.image_size = png_size;
        }
    }
    free(rgb);
    if (run.image_data != NULL) {
        run.bbox.x1 = page_width;
        run.bbox.y1 = page_height;
        qw_pdf_push_run(extractor, &run);
    }
}


/* Crops a PNG image run to the active clip rectangle (bounding-box clip). */
static void qw_pdf_crop_image_run(QwPdfExtractor *extractor,
                                  QwPdfTextRun *run) {
    uint8_t *pixels = NULL;
    uint32_t width = 0u;
    uint32_t height = 0u;
    double clip_x0;
    double clip_y0;
    double clip_x1;
    double clip_y1;
    double bbox_width;
    double bbox_height;
    size_t x0;
    size_t y0;
    size_t x1;
    size_t y1;

    if (run == NULL || run->image_media_type == NULL || run->image_data == NULL ||
        strcmp(run->image_media_type, "image/png") != 0 ||
        !extractor->state.has_clip || run->bbox.x1 <= run->bbox.x0 ||
        run->bbox.y1 <= run->bbox.y0) {
        return;
    }
    clip_x0 = run->bbox.x0 > extractor->state.clip_x0
                  ? run->bbox.x0
                  : extractor->state.clip_x0;
    clip_y0 = run->bbox.y0 > extractor->state.clip_y0
                  ? run->bbox.y0
                  : extractor->state.clip_y0;
    clip_x1 = run->bbox.x1 < extractor->state.clip_x1
                  ? run->bbox.x1
                  : extractor->state.clip_x1;
    clip_y1 = run->bbox.y1 < extractor->state.clip_y1
                  ? run->bbox.y1
                  : extractor->state.clip_y1;
    if (clip_x1 <= clip_x0 || clip_y1 <= clip_y0) {
        return;
    }
    if (clip_x0 <= run->bbox.x0 && clip_y0 <= run->bbox.y0 &&
        clip_x1 >= run->bbox.x1 && clip_y1 >= run->bbox.y1) {
        return;
    }
    if (qwpng_decode_rgb8(run->image_data, run->image_size, &pixels,
                                &width, &height) != QW_STATUS_OK) {
        return;
    }
    bbox_width = run->bbox.x1 - run->bbox.x0;
    bbox_height = run->bbox.y1 - run->bbox.y0;
    x0 = (size_t)((clip_x0 - run->bbox.x0) / bbox_width * (double)width);
    x1 = (size_t)((clip_x1 - run->bbox.x0) / bbox_width * (double)width + 0.5);
    y0 = (size_t)((run->bbox.y1 - clip_y1) / bbox_height * (double)height);
    y1 = (size_t)((run->bbox.y1 - clip_y0) / bbox_height * (double)height +
                  0.5);
    if (x1 > width) x1 = width;
    if (y1 > height) y1 = height;
    if (x1 <= x0 || y1 <= y0) {
        free(pixels);
        return;
    }
    {
        uint32_t crop_width = (uint32_t)(x1 - x0);
        uint32_t crop_height = (uint32_t)(y1 - y0);
        uint8_t *cropped =
            (uint8_t *)malloc((size_t)crop_width * crop_height * 3u);
        size_t row;
        if (cropped == NULL) {
            free(pixels);
            return;
        }
        for (row = 0u; row < crop_height; ++row) {
            memcpy(cropped + row * crop_width * 3u,
                   pixels + ((y0 + row) * width + x0) * 3u,
                   (size_t)crop_width * 3u);
        }
        {
            size_t bound = qwpng_rgb8_bound(crop_width, crop_height);
            uint8_t *png = bound != 0u
                ? (uint8_t *)qw_arena_alloc(extractor->arena, bound, 1)
                : NULL;
            size_t png_size = 0u;
            if (png != NULL &&
                qwpng_encode_rgb8(cropped, crop_width, crop_height, png,
                                       bound, &png_size) == QW_STATUS_OK) {
                run->image_media_type = "image/png";
                run->image_data = png;
                run->image_size = png_size;
                run->image_width = crop_width;
                run->image_height = crop_height;
                run->bbox.x0 = clip_x0;
                run->bbox.y0 = clip_y0;
                run->bbox.x1 = clip_x1;
                run->bbox.y1 = clip_y1;
            }
        }
        free(cropped);
    }
    free(pixels);
}

static void qw_pdf_show_image(QwPdfExtractor *extractor, const char *name) {
    QwPdfObj *xobjects = qw_pdf_dict_get(extractor->document,
                                         extractor->resources, "XObject");
    QwPdfObj *image;
    QwPdfObj *subtype;
    const uint8_t *raw;
    size_t raw_size = 0u;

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
    raw = qw_pdf_stream_raw(extractor->document, image, &raw_size);
    qw_pdf_show_image_stream(extractor, image, raw, raw_size, name);
}

static void qw_pdf_show_image_stream(QwPdfExtractor *extractor,
                                     QwPdfObj *image, const uint8_t *raw,
                                     size_t raw_size, const char *name) {
    QwPdfTextRun run;
    QwPdfMatrix combined;
    QwPdfPoint corners[4];
    size_t i;

    (void)raw;
    (void)raw_size;
    memset(&run, 0, sizeof(run));
    run.color = qw_pdf_rgb_color(&extractor->state);
    combined = extractor->state.ctm;
    corners[0] = qw_pdf_apply(&combined, 0, 0);
    corners[1] = qw_pdf_apply(&combined, 1, 0);
    corners[2] = qw_pdf_apply(&combined, 0, 1);
    corners[3] = qw_pdf_apply(&combined, 1, 1);
    memset(&run, 0, sizeof(run));
    run.is_image = 1;
    run.color = qw_pdf_rgb_color(&extractor->state);
    run.flip_x = combined.a < 0.0;
    run.flip_y = combined.d < 0.0;
    run.image_name = name != NULL
                          ? qw_arena_strdup(extractor->arena, name)
                          : NULL;
    run.image_width = (uint32_t)qw_pdf_obj_int(
        extractor->document, qw_pdf_dict_get(extractor->document, image, "Width"),
        0);
    run.image_height = (uint32_t)qw_pdf_obj_int(
        extractor->document, qw_pdf_dict_get(extractor->document, image, "Height"),
        0);
    {
        QwPdfObj *filter = qw_pdf_stream_dict_get(extractor->document, image,
                                                  "Filter");
        size_t filter_count = 0u;
        const char *filter_name = NULL;

        if (filter != NULL) {
            if (filter->kind == QW_PDF_NAME) {
                filter_count = 1u;
                filter_name = filter->value.name;
            } else if (filter->kind == QW_PDF_ARRAY) {
                filter_count = filter->value.array.count;
                if (filter_count > 0u) {
                    QwPdfObj *last = qw_pdf_array_get(
                        extractor->document, filter, filter_count - 1u);
                    filter_name = qw_pdf_obj_name(extractor->document, last);
                }
            }
        }
        if (filter_name != NULL &&
            (strcmp(filter_name, "DCTDecode") == 0 ||
             strcmp(filter_name, "DCT") == 0)) {
            run.image_media_type = "image/jpeg";
        } else if (filter_name != NULL &&
                   strcmp(filter_name, "JPXDecode") == 0) {
            run.image_media_type = "image/jp2";
        } else if (filter_name != NULL &&
                   strcmp(filter_name, "CCITTFaxDecode") == 0) {
            qw_pdf_decode_ccitt(extractor, image, &run, raw, raw_size);
        } else if (filter_name != NULL &&
                   strcmp(filter_name, "JBIG2Decode") == 0) {
            qw_pdf_decode_jbig2(extractor, image, &run, raw, raw_size);
        }
        if (run.image_media_type != NULL && run.image_data == NULL) {
            if (filter_count <= 1u) {
                if (raw != NULL && raw_size > 0u) {
                    /* `raw` points into the decoded content buffer, which is
                     * released once the page has been parsed: copy the payload
                     * so the image block keeps valid bytes. */
                    uint8_t *copy = (uint8_t *)qw_arena_alloc(
                        extractor->arena, raw_size, 1);
                    if (copy != NULL) {
                        memcpy(copy, raw, raw_size);
                        run.image_data = copy;
                        run.image_size = raw_size;
                    }
                }
            } else {
                /* Strip wrappers in front of the image codec, e.g.
                 * [/ASCII85Decode /DCTDecode]. */
                QwBuffer payload;
                QwError payload_error;
                qw_buffer_init(&payload);
                qw_error_clear(&payload_error);
                if (qw_pdf_stream_decode_partial_buffer(
                        extractor->document, image, raw, raw_size,
                        filter_count - 1u, &payload,
                        &payload_error) == QW_STATUS_OK &&
                    payload.size > 0u) {
                    uint8_t *copy = (uint8_t *)qw_arena_alloc(
                        extractor->arena, payload.size, 1);
                    if (copy != NULL) {
                        memcpy(copy, payload.data, payload.size);
                        run.image_data = copy;
                        run.image_size = payload.size;
                    }
                }
                qw_buffer_free(&payload);
            }
        }
        if (run.image_media_type != NULL &&
            strcmp(run.image_media_type, "image/jpeg") == 0 &&
            run.image_data != NULL && run.image_size > 0u) {
            QwPdfObj *dct_smask = qw_pdf_stream_dict_get(
                extractor->document, image, "SMask");
            QwPdfObj *dct_decode = qw_pdf_stream_dict_get(
                extractor->document, image, "Decode");
            if (dct_decode != NULL &&
                (dct_decode->kind != QW_PDF_ARRAY ||
                 dct_decode->value.array.count < 6u)) {
                dct_decode = NULL;
            }
            if (dct_smask != NULL || dct_decode != NULL || run.flip_x ||
                run.flip_y) {
                uint8_t *jpeg_rgb = NULL;
                uint32_t jpeg_width = 0u;
                uint32_t jpeg_height = 0u;
                if (qwjpeg_decode_rgb8(run.image_data, run.image_size,
                                            &jpeg_rgb, &jpeg_width,
                                            &jpeg_height) == QW_STATUS_OK) {
                    if (dct_smask != NULL) {
                        qw_pdf_composite_smask(extractor->document, image,
                                               jpeg_rgb, jpeg_width,
                                               jpeg_height);
                    }
                    if (dct_decode != NULL) {
                        double mapping[6];
                        size_t channel;
                        size_t pixel;
                        for (channel = 0u; channel < 6u; ++channel) {
                            mapping[channel] = qw_pdf_obj_number(
                                extractor->document,
                                qw_pdf_array_get(extractor->document,
                                                 dct_decode, channel),
                                channel % 2u == 0u ? 0.0 : 1.0);
                        }
                        for (pixel = 0u;
                             pixel < (size_t)jpeg_width * jpeg_height;
                             ++pixel) {
                            uint8_t *out = jpeg_rgb + pixel * 3u;
                            for (channel = 0u; channel < 3u; ++channel) {
                                double low = mapping[channel * 2u] * 255.0;
                                double high = mapping[channel * 2u + 1u] * 255.0;
                                double value = low +
                                    (high - low) *
                                        ((double)out[channel] / 255.0);
                                if (value <= 0.0) {
                                    out[channel] = 0u;
                                } else if (value >= 255.0) {
                                    out[channel] = 255u;
                                } else {
                                    out[channel] = (uint8_t)(value + 0.5);
                                }
                            }
                        }
                    }
                    if (run.flip_x || run.flip_y) {
                        qw_pdf_mirror_rgb(jpeg_rgb, jpeg_width, jpeg_height,
                                          run.flip_x, run.flip_y);
                    }
                    {
                        size_t bound = qwpng_rgb8_bound(jpeg_width,
                                                             jpeg_height);
                        uint8_t *png = bound != 0u
                            ? (uint8_t *)qw_arena_alloc(extractor->arena,
                                                        bound, 1)
                            : NULL;
                        size_t png_size = 0u;
                        if (png != NULL &&
                            qwpng_encode_rgb8(jpeg_rgb, jpeg_width,
                                                   jpeg_height, png, bound,
                                                   &png_size) == QW_STATUS_OK) {
                            run.image_media_type = "image/png";
                            run.image_data = png;
                            run.image_size = png_size;
                            run.image_width = jpeg_width;
                            run.image_height = jpeg_height;
                        }
                    }
                    free(jpeg_rgb);
                }
            }
        }
        if (run.image_media_type != NULL &&
            strcmp(run.image_media_type, "image/jp2") == 0 &&
            run.image_data != NULL && run.image_size > 0u) {
            QwPdfObj *jpx_smask = qw_pdf_stream_dict_get(
                extractor->document, image, "SMask");
            QwPdfObj *jpx_decode = qw_pdf_stream_dict_get(
                extractor->document, image, "Decode");
            if (jpx_decode != NULL &&
                (jpx_decode->kind != QW_PDF_ARRAY ||
                 jpx_decode->value.array.count < 6u)) {
                jpx_decode = NULL;
            }
            if (jpx_smask != NULL || jpx_decode != NULL || run.flip_x ||
                run.flip_y) {
                QwPageImage page;
                memset(&page, 0, sizeof(page));
                if (qwjp2_decode(run.image_data, run.image_size,
                                 &page) == QW_STATUS_OK &&
                    page.kind == QW_PAGE_IMAGE_RGB24 &&
                    page.data != NULL &&
                    page.width > 0u && page.height > 0u) {
                    uint8_t *rgb = (uint8_t *)malloc(page.size);
                    if (rgb != NULL) {
                        size_t pixel;
                        size_t channel;
                        memcpy(rgb, page.data, page.size);
                        if (jpx_decode != NULL) {
                            double mapping[6];
                            for (channel = 0u; channel < 6u; ++channel) {
                                mapping[channel] = qw_pdf_obj_number(
                                    extractor->document,
                                    qw_pdf_array_get(extractor->document,
                                                     jpx_decode, channel),
                                    channel % 2u == 0u ? 0.0 : 1.0);
                            }
                            for (pixel = 0u;
                                 pixel < (size_t)page.width * page.height;
                                 ++pixel) {
                                uint8_t *out = rgb + pixel * 3u;
                                for (channel = 0u; channel < 3u; ++channel) {
                                    double low = mapping[channel * 2u] * 255.0;
                                    double high =
                                        mapping[channel * 2u + 1u] * 255.0;
                                    double value = low +
                                        (high - low) *
                                            ((double)out[channel] / 255.0);
                                    if (value <= 0.0) {
                                        out[channel] = 0u;
                                    } else if (value >= 255.0) {
                                        out[channel] = 255u;
                                    } else {
                                        out[channel] = (uint8_t)(value + 0.5);
                                    }
                                }
                            }
                        }
                        if (jpx_smask != NULL) {
                            qw_pdf_composite_smask(extractor->document, image,
                                                   rgb, page.width,
                                                   page.height);
                        }
                        if (run.flip_x || run.flip_y) {
                            qw_pdf_mirror_rgb(rgb, page.width, page.height,
                                              run.flip_x, run.flip_y);
                        }
                        {
                            size_t bound = qwpng_rgb8_bound(page.width,
                                                                 page.height);
                            uint8_t *png = bound != 0u
                                ? (uint8_t *)qw_arena_alloc(extractor->arena,
                                                            bound, 1)
                                : NULL;
                            size_t png_size = 0u;
                            if (png != NULL &&
                                qwpng_encode_rgb8(rgb, page.width,
                                                       page.height, png, bound,
                                                       &png_size) == QW_STATUS_OK) {
                                run.image_media_type = "image/png";
                                run.image_data = png;
                                run.image_size = png_size;
                                run.image_width = page.width;
                                run.image_height = page.height;
                            }
                        }
                        free(rgb);
                    }
                }
                qwjp2_free(&page);
            }
        }
        if (run.image_media_type == NULL && run.image_data == NULL) {
            qw_pdf_emit_raw_image(extractor, image, &run, raw, raw_size);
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
        qw_pdf_crop_image_run(extractor, &run);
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
            state->font_is_type3 = 0;
            state->font_dict = NULL;
            state->font_char_procs = NULL;
            state->font_encoding = NULL;
            {
                QwPdfObj *font_dict = font != NULL ? font->dict : NULL;
                QwPdfObj *subtype;
                font_dict = qw_pdf_resolve(extractor->document, font_dict);
                subtype = qw_pdf_dict_get(extractor->document, font_dict,
                                          "Subtype");
                if (qw_pdf_obj_name(extractor->document, subtype) != NULL &&
                    strcmp(qw_pdf_obj_name(extractor->document, subtype),
                           "Type3") == 0) {
                    QwPdfObj *matrix = qw_pdf_dict_get(
                        extractor->document, font_dict, "FontMatrix");
                    size_t index;
                    state->font_is_type3 = 1;
                    state->font_dict = font_dict;
                    state->font_char_procs = qw_pdf_dict_get(
                        extractor->document, font_dict, "CharProcs");
                    state->font_encoding = qw_pdf_dict_get(
                        extractor->document, font_dict, "Encoding");
                    for (index = 0u; index < 6u; ++index) {
                        state->font_matrix[index] =
                            index == 0u || index == 3u ? 0.001 : 0.0;
                    }
                    if (matrix != NULL && matrix->kind == QW_PDF_ARRAY &&
                        matrix->value.array.count == 6u) {
                        for (index = 0u; index < 6u; ++index) {
                            state->font_matrix[index] = qw_pdf_obj_number(
                                extractor->document,
                                qw_pdf_array_get(extractor->document, matrix,
                                                 index),
                                state->font_matrix[index]);
                        }
                    }
                }
            }
        }
        return;
    }
    if (strcmp(operator_name, "Td") == 0 && count >= 2) {
        qw_pdf_matrix_translate(&state->line_matrix,
                                    operands[count - 2].number,
                                    operands[count - 1].number);
        state->text_matrix = state->line_matrix;
        return;
    }
    if (strcmp(operator_name, "TD") == 0 && count >= 2) {
        state->leading = -operands[count - 1].number;
        qw_pdf_matrix_translate(&state->line_matrix,
                                    operands[count - 2].number,
                                    operands[count - 1].number);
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
        qw_pdf_matrix_translate(&state->line_matrix, 0, -state->leading);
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
            qw_pdf_matrix_translate(&state->line_matrix, 0, -state->leading);
            state->text_matrix = state->line_matrix;
        } else if (strcmp(operator_name, "\"") == 0 && count >= 3) {
            state->word_spacing = operands[count - 3].number;
            state->char_spacing = operands[count - 2].number;
            qw_pdf_matrix_translate(&state->line_matrix, 0, -state->leading);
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
                qw_pdf_matrix_translate(&state->text_matrix, adjustment, 0);
            }
        }
        return;
    }
    if (strcmp(operator_name, "m") == 0 && count >= 2) {
        qw_pdf_path_begin(&extractor->path, operands[count - 2].number,
                          operands[count - 1].number);
        return;
    }
    if (strcmp(operator_name, "l") == 0 && count >= 2) {
        qw_pdf_path_line(&extractor->path, operands[count - 2].number,
                         operands[count - 1].number);
        return;
    }
    if (strcmp(operator_name, "c") == 0 && count >= 6) {
        qw_pdf_path_cubic(&extractor->path, operands[count - 6].number,
                          operands[count - 5].number,
                          operands[count - 4].number,
                          operands[count - 3].number,
                          operands[count - 2].number,
                          operands[count - 1].number);
        return;
    }
    if (strcmp(operator_name, "v") == 0 && count >= 4) {
        qw_pdf_path_cubic(&extractor->path, extractor->path.current_x,
                          extractor->path.current_y,
                          operands[count - 4].number,
                          operands[count - 3].number,
                          operands[count - 2].number,
                          operands[count - 1].number);
        return;
    }
    if (strcmp(operator_name, "y") == 0 && count >= 4) {
        qw_pdf_path_cubic(&extractor->path, operands[count - 4].number,
                          operands[count - 3].number,
                          operands[count - 2].number,
                          operands[count - 1].number,
                          operands[count - 2].number,
                          operands[count - 1].number);
        return;
    }
    if (strcmp(operator_name, "re") == 0 && count >= 4) {
        double x = operands[count - 4].number;
        double y = operands[count - 3].number;
        double w = operands[count - 2].number;
        double h = operands[count - 1].number;
        qw_pdf_path_begin(&extractor->path, x, y);
        qw_pdf_path_line(&extractor->path, x + w, y);
        qw_pdf_path_line(&extractor->path, x + w, y + h);
        qw_pdf_path_line(&extractor->path, x, y + h);
        qw_pdf_path_line(&extractor->path, x, y);
        return;
    }
    if (strcmp(operator_name, "h") == 0) {
        return;
    }
    if (strcmp(operator_name, "W") == 0 ||
        strcmp(operator_name, "W*") == 0) {
        /* Clip to the bounding box of the current path (approximation). */
        QwPdfPathState *clip_path = &extractor->path;
        size_t clip_index;
        if (clip_path->count > 0u) {
            double cx0 = 0.0;
            double cy0 = 0.0;
            double cx1 = 0.0;
            double cy1 = 0.0;
            for (clip_index = 0u; clip_index < clip_path->count;
                 ++clip_index) {
                QwPdfPoint mapped = qw_pdf_apply(
                    &state->ctm, clip_path->points[clip_index].x,
                    clip_path->points[clip_index].y);
                if (clip_index == 0u) {
                    cx0 = cx1 = mapped.x;
                    cy0 = cy1 = mapped.y;
                } else {
                    if (mapped.x < cx0) cx0 = mapped.x;
                    if (mapped.x > cx1) cx1 = mapped.x;
                    if (mapped.y < cy0) cy0 = mapped.y;
                    if (mapped.y > cy1) cy1 = mapped.y;
                }
            }
            if (state->has_clip) {
                if (cx0 < state->clip_x0) cx0 = state->clip_x0;
                if (cy0 < state->clip_y0) cy0 = state->clip_y0;
                if (cx1 > state->clip_x1) cx1 = state->clip_x1;
                if (cy1 > state->clip_y1) cy1 = state->clip_y1;
            }
            if (cx1 > cx0 && cy1 > cy0) {
                state->has_clip = 1;
                state->clip_x0 = cx0;
                state->clip_y0 = cy0;
                state->clip_x1 = cx1;
                state->clip_y1 = cy1;
            }
        }
        return;
    }
    if (strcmp(operator_name, "n") == 0) {
        qw_pdf_path_reset(&extractor->path);
        return;
    }
    if (strcmp(operator_name, "f") == 0 ||
        strcmp(operator_name, "F") == 0 ||
        strcmp(operator_name, "f*") == 0) {
        qw_pdf_fill_path(extractor, operator_name[1] == '*');
        return;
    }
    if (strcmp(operator_name, "S") == 0) {
        qw_pdf_stroke_path(extractor);
        return;
    }
    if (strcmp(operator_name, "s") == 0) {
        qw_pdf_stroke_path(extractor);
        return;
    }
    if (strcmp(operator_name, "B") == 0 ||
        strcmp(operator_name, "B*") == 0) {
        qw_pdf_fill_and_stroke(extractor, operator_name[1] == '*');
        return;
    }
    if (strcmp(operator_name, "b") == 0 ||
        strcmp(operator_name, "b*") == 0) {
        qw_pdf_fill_and_stroke(extractor, operator_name[1] == '*');
        return;
    }
    if (strcmp(operator_name, "sh") == 0 && count >= 1 &&
        operands[count - 1].kind == 1) {
        qw_pdf_show_shading(extractor, operands[count - 1].name);
        return;
    }
    if (strcmp(operator_name, "Do") == 0 && count >= 1 &&
        operands[count - 1].kind == 1) {
        qw_pdf_show_image(extractor, operands[count - 1].name);
        return;
    }
    if ((strcmp(operator_name, "scn") == 0 ||
         strcmp(operator_name, "SCN") == 0) &&
        count >= 1) {
        if (operands[count - 1].kind == 1) {
            qw_pdf_load_pattern_tile(extractor, operands[count - 1].name);
        } else {
            extractor->state.pattern_tiles = NULL;
        }
        return;
    }
    if (strcmp(operator_name, "g") == 0 && count >= 1) {
        extractor->state.pattern_tiles = NULL;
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
    if (strcmp(operator_name, "G") == 0 && count >= 1) {
        state->stroke[0] = operands[count - 1].number;
        state->stroke_components = 1;
        return;
    }
    if (strcmp(operator_name, "RG") == 0 && count >= 3) {
        state->stroke[0] = operands[count - 3].number;
        state->stroke[1] = operands[count - 2].number;
        state->stroke[2] = operands[count - 1].number;
        state->stroke_components = 3;
        return;
    }
    if (strcmp(operator_name, "K") == 0 && count >= 4) {
        state->stroke[0] = operands[count - 4].number;
        state->stroke[1] = operands[count - 3].number;
        state->stroke[2] = operands[count - 2].number;
        state->stroke[3] = operands[count - 1].number;
        state->stroke_components = 4;
        return;
    }
    if (strcmp(operator_name, "w") == 0 && count >= 1) {
        state->line_width = operands[count - 1].number;
        return;
    }
    if (strcmp(operator_name, "d") == 0 && count >= 2) {
        QwPdfOperand dashes = operands[count - 2];
        size_t index;
        state->dash_count = 0;
        state->dash_phase = operands[count - 1].number;
        if (dashes.kind == 3 && dashes.array != NULL) {
            for (index = 0u; index < dashes.array_count &&
                            state->dash_count < 16;
                 ++index) {
                state->dash[state->dash_count++] =
                    dashes.array[index].number;
            }
        }
        if (state->dash_count == 0) {
            state->dash_phase = 0.0;
        }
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

/* Maps the abbreviated inline-image dictionary keys to their full names. */
static const char *qw_pdf_inline_key(const char *key)
{
    if (strcmp(key, "W") == 0) return "Width";
    if (strcmp(key, "H") == 0) return "Height";
    if (strcmp(key, "BPC") == 0) return "BitsPerComponent";
    if (strcmp(key, "CS") == 0) return "ColorSpace";
    if (strcmp(key, "F") == 0) return "Filter";
    if (strcmp(key, "DP") == 0) return "DecodeParms";
    if (strcmp(key, "IM") == 0) return "ImageMask";
    if (strcmp(key, "D") == 0) return "Decode";
    return NULL;
}

/* Expands the abbreviated colour-space and filter names used inline. */
static const char *qw_pdf_inline_value(const char *key, const char *name)
{
    if (strcmp(key, "CS") == 0) {
        if (strcmp(name, "G") == 0) return "DeviceGray";
        if (strcmp(name, "RGB") == 0) return "DeviceRGB";
        if (strcmp(name, "CMYK") == 0) return "DeviceCMYK";
        if (strcmp(name, "I") == 0) return "Indexed";
        return name;
    }
    if (strcmp(key, "F") == 0) {
        if (strcmp(name, "Fl") == 0) return "FlateDecode";
        if (strcmp(name, "AHx") == 0) return "ASCIIHexDecode";
        if (strcmp(name, "A85") == 0) return "ASCII85Decode";
        if (strcmp(name, "LZW") == 0) return "LZWDecode";
        if (strcmp(name, "RL") == 0) return "RunLengthDecode";
        if (strcmp(name, "DCT") == 0) return "DCTDecode";
        if (strcmp(name, "JPX") == 0) return "JPXDecode";
        if (strcmp(name, "CCF") == 0) return "CCITTFaxDecode";
        return name;
    }
    return name;
}

/* Extracts one inline image (BI ... ID <data> EI). */
static void qw_pdf_inline_image(QwPdfExtractor *extractor,
                                QwPdfContentLexer *lexer) {
    QwPdfDict dict;
    size_t capacity = 12u;
    size_t entry = 0u;
    int bad = 0;
    size_t start;
    size_t end;
    size_t search;
    QwPdfObj *image;

    dict.entries = (QwPdfDictEntry *)qw_arena_alloc(
        extractor->arena, capacity * sizeof(QwPdfDictEntry),
        sizeof(void *));
    dict.count = 0u;
    if (dict.entries == NULL) return;
    while (!bad) {
        const char *key;
        const char *full_key;
        const char *full_name;
        QwPdfObj *value;
        char token[16];
        qw_pdf_skip_space(lexer);
        if (lexer->position >= lexer->size) return;
        if (lexer->data[lexer->position] != '/') {
            if (qw_pdf_read_token_text(lexer, token, sizeof(token)) &&
                strcmp(token, "ID") == 0) {
                break;
            }
            continue;
        }
        key = qw_pdf_read_name(lexer);
        if (key == NULL) return;
        full_key = qw_pdf_inline_key(key);
        if (full_key == NULL) {
            /* Keys that are already written in full (for example /Mask). */
            full_key = key;
        }
        qw_pdf_skip_space(lexer);
        if (lexer->position >= lexer->size) return;
if (lexer->data[lexer->position] == '[') {
            QwPdfObj *items[32];
            size_t item_count = 0u;
            int complete = 0;
            lexer->position++;
            while (item_count < 32u) {
                double number;
                qw_pdf_skip_space(lexer);
                if (lexer->position >= lexer->size) break;
                if (lexer->data[lexer->position] == ']') {
                    lexer->position++;
                    complete = 1;
                    break;
                }
                if (lexer->data[lexer->position] == '/') {
                    const char *element = qw_pdf_read_name(lexer);
                    if (element == NULL) break;
                    items[item_count] = qw_pdf_new_obj(extractor->arena,
                                                       QW_PDF_NAME);
                    if (items[item_count] == NULL) break;
                    items[item_count]->value.name =
                        qw_arena_strdup(extractor->arena, element);
                } else if (lexer->data[lexer->position] == '<' &&
                           !(lexer->position + 1u < lexer->size &&
                             lexer->data[lexer->position + 1u] == '<')) {
                    size_t scan = lexer->position + 1u;
                    size_t nibbles = 0u;
                    size_t length;
                    uint8_t *decoded;
                    int nibble = -1;
                    int hex_ok = 1;
                    while (scan < lexer->size && lexer->data[scan] != '>') {
                        uint8_t ch = lexer->data[scan++];
                        if (ch == ' ' || ch == '\n' || ch == '\r' ||
                            ch == '\t' || ch == '\f' || ch == '\v') {
                            continue;
                        }
                        if (!((ch >= '0' && ch <= '9') ||
                              (ch >= 'a' && ch <= 'f') ||
                              (ch >= 'A' && ch <= 'F'))) {
                            hex_ok = 0;
                            break;
                        }
                        nibbles++;
                    }
                    if (!hex_ok || scan >= lexer->size) {
                        break;
                    }
                    length = (nibbles + 1u) / 2u;
                    decoded = (uint8_t *)qw_arena_alloc(
                        extractor->arena, length ? length : 1u, 1);
                    if (decoded == NULL) break;
                    lexer->position++;
                    length = 0u;
                    while (lexer->position < lexer->size &&
                           lexer->data[lexer->position] != '>') {
                        uint8_t ch = lexer->data[lexer->position++];
                        int nybble_value;
                        if (ch == ' ' || ch == '\n' || ch == '\r' ||
                            ch == '\t' || ch == '\f' || ch == '\v') {
                            continue;
                        }
                        if (ch >= '0' && ch <= '9') nybble_value = ch - '0';
                        else if (ch >= 'a' && ch <= 'f')
                            nybble_value = ch - 'a' + 10;
                        else nybble_value = ch - 'A' + 10;
                        if (nibble < 0) {
                            nibble = nybble_value;
                        } else {
                            decoded[length++] =
                                (uint8_t)((nibble << 4) | nybble_value);
                            nibble = -1;
                        }
                    }
                    if (lexer->position >= lexer->size) break;
                    lexer->position++;
                    if (nibble >= 0) {
                        decoded[length++] = (uint8_t)(nibble << 4);
                    }
                    items[item_count] = qw_pdf_new_obj(extractor->arena,
                                                       QW_PDF_STRING);
                    if (items[item_count] == NULL) break;
                    items[item_count]->value.string.data = decoded;
                    items[item_count]->value.string.size = length;
                } else if (qw_pdf_read_number(lexer, &number)) {
                    items[item_count] = qw_pdf_new_obj(extractor->arena,
                                                       QW_PDF_INT);
                    if (items[item_count] == NULL) break;
                    items[item_count]->value.integer = (long long)number;
                } else {
                    break;
                }
                item_count++;
            }
            if (!complete || full_key == NULL) {
                bad = 1;
                break;
            }
            if (strcmp(full_key, "ColorSpace") == 0) {
                size_t item;
                for (item = 0u; item < item_count; ++item) {
                    const char *mapped;
                    if (items[item]->kind != QW_PDF_NAME) continue;
                    mapped = qw_pdf_inline_value("CS",
                                                 items[item]->value.name);
                    if (mapped == NULL) {
                        bad = 1;
                        break;
                    }
                    items[item]->value.name =
                        qw_arena_strdup(extractor->arena, mapped);
                }
                if (bad) break;
            }
            if (strcmp(full_key, "Filter") == 0) {
                size_t item;
                for (item = 0u; item < item_count; ++item) {
                    const char *mapped;
                    if (items[item]->kind != QW_PDF_NAME) continue;
                    mapped = qw_pdf_inline_value("F",
                                                 items[item]->value.name);
                    if (mapped == NULL) {
                        bad = 1;
                        break;
                    }
                    items[item]->value.name =
                        qw_arena_strdup(extractor->arena, mapped);
                }
                if (bad) break;
            }
            value = qw_pdf_new_obj(extractor->arena, QW_PDF_ARRAY);
            if (value == NULL) return;
            value->value.array.items = (QwPdfObj **)qw_arena_alloc(
                extractor->arena, item_count * sizeof(QwPdfObj *),
                sizeof(void *));
            if (value->value.array.items == NULL) return;
            memcpy(value->value.array.items, items,
                   item_count * sizeof(QwPdfObj *));
            value->value.array.count = item_count;
        } else if (lexer->data[lexer->position] == '<') {
            QwPdfDictEntry entries[16];
            size_t entry_count = 0u;
            int complete = 0;
            lexer->position += 2u;
            while (entry_count < 16u) {
                const char *inline_key;
                QwPdfObj *item;
                qw_pdf_skip_space(lexer);
                if (lexer->position + 1u < lexer->size &&
                    lexer->data[lexer->position] == '>' &&
                    lexer->data[lexer->position + 1u] == '>') {
                    lexer->position += 2u;
                    complete = 1;
                    break;
                }
                if (lexer->position >= lexer->size ||
                    lexer->data[lexer->position] != '/') break;
                inline_key = qw_pdf_read_name(lexer);
                if (inline_key == NULL) break;
                qw_pdf_skip_space(lexer);
                if (lexer->position >= lexer->size) break;
                if (lexer->data[lexer->position] == '/') {
                    const char *value_name = qw_pdf_read_name(lexer);
                    if (value_name == NULL) break;
                    item = qw_pdf_new_obj(extractor->arena, QW_PDF_NAME);
                    if (item == NULL) break;
                    item->value.name = qw_arena_strdup(extractor->arena,
                                                       value_name);
                } else {
                    double number;
                    char inline_token[16];
                    if (qw_pdf_read_number(lexer, &number)) {
                        item = qw_pdf_new_obj(extractor->arena, QW_PDF_INT);
                        if (item == NULL) break;
                        item->value.integer = (long long)number;
                    } else if (qw_pdf_read_token_text(
                                   lexer, inline_token,
                                   sizeof(inline_token)) &&
                               (strcmp(inline_token, "true") == 0 ||
                                strcmp(inline_token, "false") == 0)) {
                        item = qw_pdf_new_obj(extractor->arena, QW_PDF_BOOL);
                        if (item == NULL) break;
                        item->value.boolean =
                            strcmp(inline_token, "true") == 0;
                    } else {
                        break;
                    }
                }
                entries[entry_count].key = qw_arena_strdup(
                    extractor->arena, inline_key);
                entries[entry_count].value = item;
                entry_count++;
            }
            if (!complete || full_key == NULL) {
                bad = 1;
                break;
            }
            value = qw_pdf_new_obj(extractor->arena, QW_PDF_DICT);
            if (value == NULL) return;
            value->value.dict.entries = (QwPdfDictEntry *)qw_arena_alloc(
                extractor->arena, entry_count * sizeof(QwPdfDictEntry),
                sizeof(void *));
            if (value->value.dict.entries == NULL) return;
            memcpy(value->value.dict.entries, entries,
                   entry_count * sizeof(QwPdfDictEntry));
            value->value.dict.count = entry_count;
        } else if (lexer->data[lexer->position] == '/') {
            const char *name = qw_pdf_read_name(lexer);

            if (name == NULL) return;
            full_name = qw_pdf_inline_value(key, name);
            if (full_key == NULL || full_name == NULL) {
                bad = 1;
                break;
            }
            value = qw_pdf_new_obj(extractor->arena, QW_PDF_NAME);
            if (value == NULL) return;
            value->value.name = qw_arena_strdup(extractor->arena, full_name);
        } else if (lexer->data[lexer->position] == '+' ||
                   lexer->data[lexer->position] == '-' ||
                   lexer->data[lexer->position] == '.' ||
                   (lexer->data[lexer->position] >= '0' &&
                    lexer->data[lexer->position] <= '9')) {
            double number = 0.0;
            if (!qw_pdf_read_number(lexer, &number)) return;
            value = qw_pdf_new_obj(extractor->arena, QW_PDF_INT);
            if (value == NULL) return;
            value->value.integer = (long long)number;
        } else if (qw_pdf_read_token_text(lexer, token, sizeof(token)) &&
                   (strcmp(token, "true") == 0 ||
                    strcmp(token, "false") == 0)) {
            if (full_key == NULL) {
                bad = 1;
                break;
            }
            value = qw_pdf_new_obj(extractor->arena, QW_PDF_BOOL);
            if (value == NULL) return;
            value->value.boolean = strcmp(token, "true") == 0;
        } else {
            bad = 1;
            break;
        }
        if (entry >= capacity) {
            bad = 1;
            break;
        }
        dict.entries[entry].key = qw_arena_strdup(extractor->arena, full_key);
        dict.entries[entry].value = value;
        entry++;
    }
    dict.count = entry;
    if (lexer->position + 1u >= lexer->size) return;
    start = lexer->position + 1u; /* single whitespace after ID */
    end = lexer->size;
    search = start;
    while (search + 1u < lexer->size) {
        if ((lexer->data[search] == 'E' || lexer->data[search] == 'e') &&
            (lexer->data[search + 1u] == 'I' ||
             lexer->data[search + 1u] == 'i') &&
            search > 0 && qw_pdf_is_space(lexer->data[search - 1u]) &&
            (search + 2u >= lexer->size ||
             qw_pdf_is_space(lexer->data[search + 2u]))) {
            end = search;
            break;
        }
        search++;
    }
    lexer->position = end + 2u < lexer->size ? end + 2u : lexer->size;
    if (bad || entry == 0u || end <= start) return;
    image = qw_pdf_new_obj(extractor->arena, QW_PDF_STREAM);
    if (image == NULL) return;
    image->stream_dict = dict;
    qw_pdf_show_image_stream(extractor, image, lexer->data + start,
                             end - start, "inline");
}

static int qw_pdf_extract_text_impl(QwPdfDocument *document,
                                   const QwPdfPage *page, QwArena *arena,
                                   QwPdfPageText *text, unsigned flags,
                                   QwReport *report) {
    unsigned extract_flags = flags;
    (void)extract_flags;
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
    extractor.text_flags = flags;
    extractor.state.ctm = qw_pdf_matrix_identity();
    extractor.state.text_matrix = qw_pdf_matrix_identity();
    extractor.state.line_matrix = qw_pdf_matrix_identity();
    extractor.state.font_size = 10.0;
    extractor.state.horizontal_scale = 100.0;
    extractor.state.fill_components = 1;
    extractor.state.fill[0] = 0.0;
    extractor.state.line_width = 1.0;
    if (page->has_crop) {
        extractor.state.has_clip = 1;
        extractor.state.clip_x0 = page->crop_x0;
        extractor.state.clip_y0 = page->crop_y0;
        extractor.state.clip_x1 = page->crop_x1;
        extractor.state.clip_y1 = page->crop_y1;
    }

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
                qw_pdf_inline_image(&extractor, &lexer);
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

int qw_pdf_extract_text_ex(QwPdfDocument *document, const QwPdfPage *page,
                           QwArena *arena, QwPdfPageText *text,
                           unsigned flags, QwReport *report) {
    return qw_pdf_extract_text_impl(document, page, arena, text, flags,
                                    report);
}

int qw_pdf_extract_text(QwPdfDocument *document, const QwPdfPage *page,
                        QwArena *arena, QwPdfPageText *text, QwReport *report) {
    return qw_pdf_extract_text_impl(document, page, arena, text, 0u, report);
}
