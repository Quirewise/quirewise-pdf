/* PDF content-stream interpretation: operands, operators, inline images and
 * the public text-extraction entry points. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/pdf/internal/pdf_internal.h"
#include "pdf_text_private.h"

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

static int qw_pdf_extract_text_impl_ex(QwPdfDocument *document,
                                       const QwPdfPage *page, QwArena *arena,
                                       QwPdfPageText *text, unsigned flags,
                                       QwReport *report, int images_only,
                                       int form_depth) {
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
    extractor.images_only = images_only;
    extractor.form_depth = form_depth;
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

static int qw_pdf_extract_text_impl(QwPdfDocument *document,
                                    const QwPdfPage *page, QwArena *arena,
                                    QwPdfPageText *text, unsigned flags,
                                    QwReport *report) {
    return qw_pdf_extract_text_impl_ex(document, page, arena, text, flags,
                                       report, 0, 0);
}

QW_PDF_TEXT_LOCAL int qw_pdf_extract_images_only(QwPdfDocument *document,
                                                 const QwPdfPage *page,
                                                 QwArena *arena,
                                                 QwPdfPageText *text,
                                                 int form_depth) {
    return qw_pdf_extract_text_impl_ex(document, page, arena, text, 0u, NULL,
                                       1, form_depth);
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
