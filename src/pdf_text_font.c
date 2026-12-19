/* PDF fonts, text runs and glyph extraction: font loading, encoding, embedded
 * TrueType/CFF/Type3 glyph rendering and positioned text runs. */

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/ccitt/ccitt.h"
#include "quirewise/jbig2/jbig2.h"
#include "quirewise/jpeg/jpeg.h"
#include "quirewise/jp2/jp2.h"
#include "quirewise/png/png.h"
#include "quirewise/core/flate.h"
#include "pdf_glyph.h"
#include "pdf_cff_glyph.h"
#include "pdf_encoding.h"
#include "pdf_horizontal_metrics.h"
#include "pdf_text_state.h"
#include "quirewise/pdf/internal/pdf_internal.h"
#include "pdf_text_private.h"

/* --------------------------------------------------------------- fonts --- */

QW_PDF_TEXT_LOCAL QwPdfFont *qw_pdf_find_font(QwPdfExtractor *extractor,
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

QW_PDF_TEXT_LOCAL QwPdfFont *qw_pdf_load_font(QwPdfExtractor *extractor,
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
        /* Effective horizontal metrics (Widths/W/DW/MissingWidth/standard-14
         * fallback) shared with the K1 layout producer.  The legacy path only
         * reads the width; failures leave the historical 500/1000 fallback. */
        QwError metrics_error;
        QwPdfHorizontalMetrics *metrics = (QwPdfHorizontalMetrics *)
            qw_arena_zalloc(arena, sizeof(QwPdfHorizontalMetrics),
                            sizeof(void *));
        qw_error_clear(&metrics_error);
        if (metrics != NULL &&
            qw_pdf_horizontal_metrics_load(extractor->document, font_dict,
                                           arena, metrics,
                                           &metrics_error) == QW_STATUS_OK) {
            font->metrics = metrics;
        }
    }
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

QW_PDF_TEXT_LOCAL int qw_pdf_push_run(QwPdfExtractor *extractor, const QwPdfTextRun *run) {
    if (run->is_image && !extractor->in_text_show) {
        extractor->has_text_tail = 0;
    }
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

QW_PDF_TEXT_LOCAL uint32_t qw_pdf_rgb_stroke_color(const QwPdfGState *state) {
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

QW_PDF_TEXT_LOCAL uint32_t qw_pdf_rgb_color(const QwPdfGState *state) {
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
    if (font->metrics != NULL) {
        /* Same effective-width resolution as the K1 producer (pdf_horizontal_
         * metrics.h) for every width the PDF itself declares: /Widths, /W+/DW
         * or /MissingWidth.  The legacy extractor does not track CIDs, so a
         * Type 0 code is used as its own /W key (exact for Identity-H/V).
         * For standard-14 fonts that omit /Widths the frozen legacy extractor
         * keeps its historical 500/1000 fallback; the K1 layout producer uses
         * the standard-14 metrics (the font-selection layer owns the complete
         * tables) and the planned layout switch retires this path. */
        QwPdfMetricSource source = QW_PDF_METRIC_NONE;
        double width = qw_pdf_horizontal_width(font->metrics, code, code,
                                               &source, NULL);
        if (source == QW_PDF_METRIC_WIDTHS_SIMPLE ||
            source == QW_PDF_METRIC_W_ARRAY || source == QW_PDF_METRIC_DW ||
            source == QW_PDF_METRIC_MISSING_WIDTH) {
            return width;
        }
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
QW_PDF_TEXT_LOCAL void qw_pdf_paint_shape2(QwPdfExtractor *extractor,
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

QW_PDF_TEXT_LOCAL void qw_pdf_show_string(QwPdfExtractor *extractor, const uint8_t *data,
                               size_t size) {
    QwPdfGState *state = &extractor->state;
    QwBuffer utf8;
    QwPdfMatrix start_combined;
    QwPdfMatrix end_combined;
    QwPdfPoint origin;
    QwPdfPoint start_origin;
    QwPdfPoint end_point;
    double start_scale;
    double start_size;
    double font_size = state->font_size > 0 ? state->font_size : 10.0;
    double advance_size = state->font_size;
    size_t code_length = state->font != NULL && state->font->type0
                             ? qw_pdf_cmap_code_length(state->font->cmap)
                             : 1u;
    size_t index = 0;

    if (extractor->images_only) {
        return; /* Fidelity Form projection collects source images only. */
    }
    if (size == 0) {
        return;
    }
    extractor->in_text_show = 1;
    /* Start of this show in page space.  The text matrix is advanced exactly
     * once per character code below through the shared K3 advance; glyph
     * rendering (Type 3/CFF/TrueType) and every other branch only draw and
     * never move the pen.  The end matrix is therefore the start matrix plus
     * the sum of the per-code advances. */
    start_combined = qw_pdf_concat(&state->text_matrix, &state->ctm);
    start_origin = qw_pdf_apply(&start_combined, 0, state->rise);
    start_scale = hypot(start_combined.a, start_combined.b);
    start_size = font_size * state->horizontal_scale / 100.0 * start_scale;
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
        double text_advance;
        size_t i;
        for (i = 0; i < code_length && index < size; i++, index++) {
            code = (code << 8) | data[index];
        }
        text_advance = qw_pdf_text_advance_text(
            qw_pdf_char_width(state->font, code),
            code_length == 1u && code == 32u, advance_size,
            state->char_spacing, state->word_spacing,
            state->horizontal_scale);
        if (state->font_is_type3) {
            if ((extractor->text_flags & QW_PDF_TEXT_SKIP_GLYPH_IMAGES) == 0u) {
                qw_pdf_render_type3_glyph(extractor, code);
            }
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
        } else if (state->font != NULL && state->font->embed_data != NULL &&
                   state->font->embed_size > 0u) {
            uint32_t gid = qw_pdf_glyph_gid_for_code(
                state->font->embed_data, state->font->embed_size, code);
            if ((extractor->text_flags & QW_PDF_TEXT_SKIP_GLYPH_IMAGES) == 0u) {
                qw_pdf_render_ttf_glyph(extractor, gid);
            }
        }
        /* The one and only advance for this character code. */
        qw_pdf_matrix_translate(&state->text_matrix, text_advance, 0);
    }
    end_combined = qw_pdf_concat(&state->text_matrix, &state->ctm);
    origin = start_origin;
    end_point = qw_pdf_apply(&end_combined, 0, state->rise);
    if (utf8.size > 0) {
        QwPdfTextRun run;
        int add_space = 0;
        QwPdfPoint corners[4];
        size_t corner;
        corners[0] =
            qw_pdf_apply(&start_combined, 0, state->rise + font_size * 0.8);
        corners[1] =
            qw_pdf_apply(&start_combined, 0, state->rise - font_size * 0.2);
        corners[2] =
            qw_pdf_apply(&end_combined, 0, state->rise + font_size * 0.8);
        corners[3] =
            qw_pdf_apply(&end_combined, 0, state->rise - font_size * 0.2);
        if (start_scale > 0.0) {
            add_space = qw_pdf_text_word_gap(
                extractor, state->font, start_origin.x, start_origin.y,
                start_combined.a / start_scale,
                start_combined.b / start_scale, start_size, utf8.data,
                utf8.size);
        }
        memset(&run, 0, sizeof(run));
        run.bbox.x0 = run.bbox.x1 = corners[0].x;
        run.bbox.y0 = run.bbox.y1 = corners[0].y;
        for (corner = 1u; corner < 4u; ++corner) {
            if (corners[corner].x < run.bbox.x0) {
                run.bbox.x0 = corners[corner].x;
            }
            if (corners[corner].x > run.bbox.x1) {
                run.bbox.x1 = corners[corner].x;
            }
            if (corners[corner].y < run.bbox.y0) {
                run.bbox.y0 = corners[corner].y;
            }
            if (corners[corner].y > run.bbox.y1) {
                run.bbox.y1 = corners[corner].y;
            }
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
        run.tm_a = start_combined.a;
        run.tm_b = start_combined.b;
        run.tm_c = start_combined.c;
        run.tm_d = start_combined.d;
        run.color = qw_pdf_rgb_color(state);
        if (add_space) {
            char *spaced = (char *)qw_arena_alloc(extractor->arena,
                                                 utf8.size + 2u, 1);
            if (spaced != NULL) {
                spaced[0] = ' ';
                memcpy(spaced + 1u, utf8.data, utf8.size);
                spaced[utf8.size + 1u] = '\0';
                run.text = spaced;
            } else {
                run.text = qw_arena_strndup(
                    extractor->arena, (const char *)utf8.data, utf8.size);
            }
        } else {
            run.text = qw_arena_strndup(extractor->arena,
                                        (const char *)utf8.data, utf8.size);
        }
        run.font_name = state->font != NULL ? state->font->base_name : NULL;
        qw_pdf_push_run(extractor, &run);
        if (extractor->run_count > 0u) {
            const char *tail_text =
                extractor->runs[extractor->run_count - 1u].text;
            double dir_x =
                start_scale > 0.0 ? start_combined.a / start_scale : 0.0;
            double dir_y =
                start_scale > 0.0 ? start_combined.b / start_scale : 0.0;
            qw_pdf_text_note_tail(extractor, end_point.x, end_point.y, dir_x,
                                  dir_y, start_size, tail_text);
        }
    } else if (extractor->has_text_tail) {
        /* No visible text, but the pen moved: do not turn the following gap
         * into a space after an unseen glyph. */
        extractor->text_tail_x = end_point.x;
        extractor->text_tail_y = end_point.y;
        extractor->text_tail_space = 1;
    }
    extractor->in_text_show = 0;
    qw_buffer_free(&utf8);
}

/*
 * Decodes a JBIG2Decode image XObject into a grayscale PNG payload. 1 bits are
 * drawn black: this matches Ghostscript, MuPDF and PDF.js, which all treat the
 * decoded JBIG2 page bitmap as already having the final polarity and do not
 * invert it for /BlackIs1 false (the parameter is ignored in practice).
 */
QW_PDF_TEXT_LOCAL void qw_pdf_decode_jbig2(QwPdfExtractor *extractor, QwPdfObj *image,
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
QW_PDF_TEXT_LOCAL void qw_pdf_decode_ccitt(QwPdfExtractor *extractor, QwPdfObj *image,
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

QW_PDF_TEXT_LOCAL void qw_pdf_show_image_stream(QwPdfExtractor *extractor,
                                     QwPdfObj *image, const uint8_t *raw,
                                     size_t raw_size, const char *name);
