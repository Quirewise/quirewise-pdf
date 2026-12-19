/*
 * T07 effective horizontal glyph metrics.  See pdf_horizontal_metrics.h for the
 * resolution order and provenance.  All data is copied into the caller's
 * arena; the returned struct borrows the document only during the load call.
 */

#include "pdf_horizontal_metrics.h"

#include <math.h>
#include <string.h>

/* ------------------------------------------------------------------ tables */

/* Adobe Core 14 AFM advance widths for ASCII 32..126 (1/1000 em).  Courier is
 * monospaced at 600 for every code.  These three tables are the T07 fallback
 * for standard-14 fonts that omit /Widths; the remaining standard-14 styles,
 * Symbol and ZapfDingbats are owned by T06 (see the header). */
static const uint16_t qw_base14_helvetica_ascii[95] = {
    278, 278, 355, 556, 556, 889, 667, 191, 333, 333, 389, 584, 278,
    333, 278, 278, 556, 556, 556, 556, 556, 556, 556, 556, 556, 556,
    278, 278, 584, 584, 584, 556, 1015, 667, 667, 722, 722, 667, 611,
    778, 722, 278, 500, 667, 556, 833, 722, 778, 667, 778, 722, 667,
    611, 722, 667, 944, 667, 667, 611, 278, 278, 278, 469, 556, 333,
    556, 556, 500, 556, 556, 278, 556, 556, 222, 222, 500, 222, 833,
    556, 556, 556, 556, 333, 500, 278, 556, 500, 722, 500, 500, 500,
    334, 260, 334, 584};

static const uint16_t qw_base14_times_ascii[95] = {
    250, 333, 408, 500, 500, 833, 778, 180, 333, 333, 500, 564, 250,
    333, 250, 278, 500, 500, 500, 500, 500, 500, 500, 500, 500, 500,
    278, 278, 564, 564, 564, 444, 921, 722, 667, 667, 722, 611, 556,
    722, 722, 333, 389, 722, 611, 889, 722, 722, 556, 722, 667, 556,
    611, 722, 722, 944, 722, 722, 611, 333, 278, 333, 469, 500, 333,
    444, 500, 444, 500, 444, 333, 500, 500, 278, 278, 500, 278, 778,
    500, 500, 500, 500, 333, 389, 278, 500, 500, 722, 500, 500, 444,
    480, 200, 480, 541};

/* FontDescriptor fallbacks for the same three standard-14 faces. */
static const double qw_base14_bounds[3][4] = {
    {-166.0, -225.0, 1000.0, 931.0}, /* Helvetica */
    {-168.0, -218.0, 1000.0, 898.0}, /* Times-Roman */
    {-23.0, -250.0, 715.0, 805.0}};  /* Courier */

static const double qw_base14_ascent[3] = {718.0, 683.0, 629.0};
static const double qw_base14_descent[3] = {-207.0, -217.0, -157.0};

/* ------------------------------------------------------------------ helpers */

static int qw_metrics_ieq(const char *a, const char *b) {
    if (a == NULL || b == NULL) {
        return 0;
    }
    while (*a != '\0' && *b != '\0') {
        unsigned char ca = (unsigned char)*a++;
        unsigned char cb = (unsigned char)*b++;
        if (ca >= 'A' && ca <= 'Z') {
            ca = (unsigned char)(ca - 'A' + 'a');
        }
        if (cb >= 'A' && cb <= 'Z') {
            cb = (unsigned char)(cb - 'A' + 'a');
        }
        if (ca != cb) {
            return 0;
        }
    }
    return *a == '\0' && *b == '\0';
}

/* Strips a six-letter subset prefix ("ABCDEF+") and returns the base name. */
static const char *qw_metrics_base14_name(const char *name) {
    if (name == NULL) {
        return NULL;
    }
    if (name[0] == '/') {
        name++;
    }
    if (strlen(name) > 7u && name[6] == '+') {
        int i;
        int prefix = 1;
        for (i = 0; i < 6; ++i) {
            if (!((name[i] >= 'A' && name[i] <= 'Z') ||
                  (name[i] >= 'a' && name[i] <= 'z'))) {
                prefix = 0;
                break;
            }
        }
        if (prefix) {
            name += 7;
        }
    }
    return name;
}

static QwPdfBase14Kind qw_metrics_classify_base14(const char *name) {
    const char *base = qw_metrics_base14_name(name);
    if (base == NULL || base[0] == '\0') {
        return QW_PDF_BASE14_NONE;
    }
    if (qw_metrics_ieq(base, "Helvetica")) {
        return QW_PDF_BASE14_HELVETICA;
    }
    if (qw_metrics_ieq(base, "Helvetica-Bold") ||
        qw_metrics_ieq(base, "Helvetica-Oblique") ||
        qw_metrics_ieq(base, "Helvetica-BoldOblique")) {
        return QW_PDF_BASE14_HELVETICA_OTHER;
    }
    if (qw_metrics_ieq(base, "Times-Roman") || qw_metrics_ieq(base, "Times")) {
        return QW_PDF_BASE14_TIMES_ROMAN;
    }
    if (qw_metrics_ieq(base, "Times-Bold") ||
        qw_metrics_ieq(base, "Times-Italic") ||
        qw_metrics_ieq(base, "Times-BoldItalic")) {
        return QW_PDF_BASE14_TIMES_OTHER;
    }
    if (qw_metrics_ieq(base, "Courier") ||
        qw_metrics_ieq(base, "Courier-Bold") ||
        qw_metrics_ieq(base, "Courier-Oblique") ||
        qw_metrics_ieq(base, "Courier-BoldOblique")) {
        return QW_PDF_BASE14_COURIER;
    }
    if (qw_metrics_ieq(base, "Symbol")) {
        return QW_PDF_BASE14_SYMBOL;
    }
    if (qw_metrics_ieq(base, "ZapfDingbats")) {
        return QW_PDF_BASE14_ZAPF;
    }
    return QW_PDF_BASE14_NONE;
}

static int qw_metrics_base14_ascii(QwPdfBase14Kind kind, uint32_t code,
                                   double *out_width) {
    if (code < 32u || code > 126u) {
        return 0;
    }
    if (kind == QW_PDF_BASE14_HELVETICA) {
        *out_width = (double)qw_base14_helvetica_ascii[code - 32u];
        return 1;
    }
    if (kind == QW_PDF_BASE14_TIMES_ROMAN) {
        *out_width = (double)qw_base14_times_ascii[code - 32u];
        return 1;
    }
    if (kind == QW_PDF_BASE14_COURIER) {
        *out_width = 600.0;
        return 1;
    }
    return 0;
}

static int qw_metrics_base14_exact(QwPdfBase14Kind kind) {
    return kind == QW_PDF_BASE14_HELVETICA ||
           kind == QW_PDF_BASE14_TIMES_ROMAN ||
           kind == QW_PDF_BASE14_COURIER;
}

static int qw_metrics_oom(QwError *error) {
    if (error != NULL) {
        qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                     "pdf/horizontal/out_of_memory",
                     "cannot allocate horizontal layout metrics");
    }
    return (int)QW_STATUS_ERR_OUT_OF_MEMORY;
}

static int qw_metrics_bad_argument(QwError *error) {
    if (error != NULL) {
        qw_error_set(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                     "pdf/horizontal/invalid_argument",
                     "invalid horizontal layout metrics arguments");
    }
    return (int)QW_STATUS_ERR_INVALID_ARGUMENT;
}

/* ----------------------------------------------------------- font program */

static void qw_metrics_detect_program(QwPdfHorizontalMetrics *m,
                                      uint8_t *bytes, size_t size) {
    if (bytes == NULL || size < 4u) {
        return;
    }
    m->program = bytes;
    m->program_size = size;
    if (size >= 12u && memcmp(bytes, "OTTO", 4u) == 0) {
        uint16_t count = (uint16_t)((bytes[4] << 8) | bytes[5]);
        uint16_t index;
        for (index = 0u; index < count; ++index) {
            size_t record = 12u + (size_t)index * 16u;
            uint32_t offset;
            uint32_t length;
            if (record + 16u > size) {
                break;
            }
            if (memcmp(bytes + record, "CFF ", 4u) != 0) {
                continue;
            }
            offset = ((uint32_t)bytes[record + 8u] << 24) |
                     ((uint32_t)bytes[record + 9u] << 16) |
                     ((uint32_t)bytes[record + 10u] << 8) |
                     (uint32_t)bytes[record + 11u];
            length = ((uint32_t)bytes[record + 12u] << 24) |
                     ((uint32_t)bytes[record + 13u] << 16) |
                     ((uint32_t)bytes[record + 14u] << 8) |
                     (uint32_t)bytes[record + 15u];
            if ((size_t)offset <= size && (size_t)length <= size - offset) {
                m->program_kind = QW_PDF_PROGRAM_CFF;
                m->cff = bytes + offset;
                m->cff_size = length;
                m->units_per_em = 1000u;
                return;
            }
            break;
        }
        m->program_kind = QW_PDF_PROGRAM_TRUETYPE;
        m->units_per_em = qw_pdf_glyph_units_per_em(bytes, size);
        if (m->units_per_em == 0u) {
            m->units_per_em = 1000u;
        }
        return;
    }
    if (memcmp(bytes, "\x00\x01\x00\x00", 4u) == 0 ||
        memcmp(bytes, "true", 4u) == 0 || memcmp(bytes, "typ1", 4u) == 0) {
        m->program_kind = QW_PDF_PROGRAM_TRUETYPE;
        m->units_per_em = qw_pdf_glyph_units_per_em(bytes, size);
        if (m->units_per_em == 0u) {
            m->units_per_em = 1000u;
        }
        return;
    }
    if (bytes[0] == 1u) {
        m->program_kind = QW_PDF_PROGRAM_CFF;
        m->cff = bytes;
        m->cff_size = size;
        m->units_per_em = 1000u;
        return;
    }
    if (qw_pdf_type1_probe(bytes, size)) {
        m->program_kind = QW_PDF_PROGRAM_TYPE1;
        m->units_per_em = 1000u;
        return;
    }
    m->program = NULL;
    m->program_size = 0u;
    m->program_kind = QW_PDF_PROGRAM_NONE;
}

static void qw_metrics_load_program(QwPdfDocument *document,
                                    QwPdfObj *descriptor, QwArena *arena,
                                    QwPdfHorizontalMetrics *m) {
    static const char *const keys[3] = {"FontFile2", "FontFile3", "FontFile"};
    size_t key_index;
    if (document == NULL || descriptor == NULL) {
        return;
    }
    for (key_index = 0u; key_index < 3u; ++key_index) {
        QwPdfObj *file =
            qw_pdf_resolve(document, qw_pdf_dict_get(document, descriptor,
                                                     keys[key_index]));
        QwBuffer decoded;
        QwError error;
        uint8_t *copy;
        size_t decoded_size;
        if (file == NULL || file->kind != QW_PDF_STREAM) {
            continue;
        }
        qw_buffer_init(&decoded);
        qw_error_clear(&error);
        if (qw_pdf_stream_decode(document, file, &decoded, &error) !=
            QW_STATUS_OK) {
            qw_buffer_free(&decoded);
            continue;
        }
        if (decoded.size == 0u) {
            qw_buffer_free(&decoded);
            continue;
        }
        decoded_size = decoded.size;
        copy = (uint8_t *)qw_arena_alloc(arena, decoded_size, 1);
        if (copy == NULL) {
            qw_buffer_free(&decoded);
            return;
        }
        memcpy(copy, decoded.data, decoded_size);
        qw_buffer_free(&decoded);
        qw_metrics_detect_program(m, copy, decoded_size);
        if (m->program_kind != QW_PDF_PROGRAM_NONE) {
            m->has_program = 1;
            return;
        }
    }
}

/* ----------------------------------------------------- descriptor metrics */

static void qw_metrics_load_descriptor(QwPdfDocument *document,
                                       QwPdfObj *descriptor,
                                       QwPdfHorizontalMetrics *m) {
    QwPdfObj *bbox;
    QwPdfObj *ascent;
    QwPdfObj *descent;
    if (document == NULL || descriptor == NULL) {
        return;
    }
    bbox = qw_pdf_resolve(document, qw_pdf_dict_get(document, descriptor,
                                                    "FontBBox"));
    if (bbox != NULL && bbox->kind == QW_PDF_ARRAY &&
        bbox->value.array.count == 4u) {
        int index;
        int ok = 1;
        for (index = 0; index < 4; ++index) {
            QwPdfObj *item = qw_pdf_array_get(document, bbox, (size_t)index);
            double value = qw_pdf_obj_number(document, item, 0.0);
            if (item == NULL || !(value == value) ||
                value > 1e9 || value < -1e9) {
                ok = 0;
                break;
            }
            m->bbox[index] = value;
        }
        if (ok && m->bbox[2] > m->bbox[0] && m->bbox[3] > m->bbox[1]) {
            m->has_bbox = 1;
        }
    }
    ascent = qw_pdf_resolve(document, qw_pdf_dict_get(document, descriptor,
                                                      "Ascent"));
    if (ascent != NULL && (ascent->kind == QW_PDF_INT ||
                           ascent->kind == QW_PDF_REAL)) {
        double value = fabs(qw_pdf_obj_number(document, ascent, 0.0));
        if (value > 0.0 && value < 1e6) {
            m->ascent = value;
            m->has_ascent = 1;
        }
    }
    descent = qw_pdf_resolve(document, qw_pdf_dict_get(document, descriptor,
                                                       "Descent"));
    if (descent != NULL && (descent->kind == QW_PDF_INT ||
                            descent->kind == QW_PDF_REAL)) {
        double value = -fabs(qw_pdf_obj_number(document, descent, 0.0));
        if (value < 0.0 && value > -1e6) {
            m->descent = value;
            m->has_descent = 1;
        }
    }
}

/* --------------------------------------------------------------- Type 0 W */

static int qw_metrics_parse_w(QwPdfDocument *document, QwPdfObj *font,
                              QwArena *arena, QwPdfHorizontalMetrics *m,
                              QwError *error) {
    QwPdfObj *w = qw_pdf_resolve(document, qw_pdf_dict_get(document, font, "W"));
    QwPdfWEntry *entries = NULL;
    size_t count = 0u;
    size_t capacity = 0u;
    size_t index = 0u;

    if (w == NULL || w->kind != QW_PDF_ARRAY) {
        return 0;
    }
    while (index < w->value.array.count) {
        QwPdfObj *first_obj = qw_pdf_array_get(document, w, index);
        long long first;
        QwPdfObj *next;
        if (first_obj == NULL) {
            break;
        }
        first = qw_pdf_obj_int(document, first_obj, 0);
        index++;
        if (index >= w->value.array.count) {
            break;
        }
        next = qw_pdf_array_get(document, w, index);
        if (next == NULL) {
            break;
        }
        if (next->kind == QW_PDF_ARRAY) {
            size_t item;
            if (first < 0 || first > 0xFFFFFFFFLL) {
                index++;
                continue;
            }
            for (item = 0u; item < next->value.array.count; ++item) {
                double width;
                QwPdfWEntry *grown;
                if (count == capacity) {
                    size_t next_capacity = capacity ? capacity * 2u : 16u;
                    grown = (QwPdfWEntry *)qw_arena_alloc(
                        arena, next_capacity * sizeof(QwPdfWEntry),
                        sizeof(void *));
                    if (grown == NULL) {
                        return qw_metrics_oom(error);
                    }
                    if (entries != NULL) {
                        memcpy(grown, entries, count * sizeof(QwPdfWEntry));
                    }
                    entries = grown;
                    capacity = next_capacity;
                }
                width = qw_pdf_obj_number(
                    document, qw_pdf_array_get(document, next, item), 0.0);
                entries[count].first = (uint32_t)first;
                entries[count].last = (uint32_t)first;
                entries[count].width = width;
                count++;
                first++;
            }
            index++;
            continue;
        }
        if (index + 1u >= w->value.array.count) {
            break;
        }
        {
            QwPdfObj *last_obj = next;
            QwPdfObj *width_obj = qw_pdf_array_get(document, w, index + 1u);
            QwPdfWEntry *grown;
            double width;
            long long last = qw_pdf_obj_int(document, last_obj, -1);
            if (last < first || first < 0 || last > 0xFFFFFFFFLL) {
                index += 2u;
                continue;
            }
            if (count == capacity) {
                size_t next_capacity = capacity ? capacity * 2u : 16u;
                grown = (QwPdfWEntry *)qw_arena_alloc(
                    arena, next_capacity * sizeof(QwPdfWEntry),
                    sizeof(void *));
                if (grown == NULL) {
                    return qw_metrics_oom(error);
                }
                if (entries != NULL) {
                    memcpy(grown, entries, count * sizeof(QwPdfWEntry));
                }
                entries = grown;
                capacity = next_capacity;
            }
            width = qw_pdf_obj_number(document, width_obj, 0.0);
            entries[count].first = (uint32_t)first;
            entries[count].last = (uint32_t)last;
            entries[count].width = width;
            count++;
            index += 2u;
        }
    }
    m->w_entries = entries;
    m->w_count = count;
    return 0;
}

/* ---------------------------------------------------------------- loading */

static void qw_metrics_apply_base14_fallback(QwPdfHorizontalMetrics *m) {
    if (m->has_bbox || !qw_metrics_base14_exact(m->base14)) {
        return;
    }
    {
        size_t index = m->base14 == QW_PDF_BASE14_HELVETICA
                           ? 0u
                           : (m->base14 == QW_PDF_BASE14_TIMES_ROMAN ? 1u : 2u);
        m->bbox[0] = qw_base14_bounds[index][0];
        m->bbox[1] = qw_base14_bounds[index][1];
        m->bbox[2] = qw_base14_bounds[index][2];
        m->bbox[3] = qw_base14_bounds[index][3];
        m->has_bbox = 1;
        m->bbox_from_base14 = 1;
        if (!m->has_ascent) {
            m->ascent = qw_base14_ascent[index];
            m->has_ascent = 1;
        }
        if (!m->has_descent) {
            m->descent = qw_base14_descent[index];
            m->has_descent = 1;
        }
    }
}

int qw_pdf_horizontal_metrics_load(QwPdfDocument *document, QwPdfObj *font_dict,
                                   QwArena *arena,
                                   QwPdfHorizontalMetrics *out,
                                   QwError *error) {
    QwPdfObj *font;
    QwPdfObj *subtype;
    const char *subtype_name;
    QwPdfObj *base_font;
    const char *base_name;
    QwPdfObj *descriptor = NULL;
    QwPdfObj *width_font;
    int status;

    if (out == NULL) {
        return qw_metrics_bad_argument(error);
    }
    memset(out, 0, sizeof(*out));
    out->dw = 1000.0;
    out->type3_scale = 0.001;
    out->type3_matrix[0] = 0.001;
    out->type3_matrix[3] = 0.001;
    if (document == NULL || font_dict == NULL || arena == NULL) {
        return qw_metrics_bad_argument(error);
    }
    font = qw_pdf_resolve(document, font_dict);
    if (font == NULL || (font->kind != QW_PDF_DICT &&
                         font->kind != QW_PDF_STREAM)) {
        return qw_metrics_bad_argument(error);
    }
    subtype = qw_pdf_dict_get(document, font, "Subtype");
    subtype_name = qw_pdf_obj_name(document, subtype);
    out->is_type0 = subtype_name != NULL && strcmp(subtype_name, "Type0") == 0;
    out->is_type3 = subtype_name != NULL && strcmp(subtype_name, "Type3") == 0;
    base_font = qw_pdf_dict_get(document, font, "BaseFont");
    base_name = qw_pdf_obj_name(document, base_font);
    out->base14 = qw_metrics_classify_base14(base_name);

    width_font = font;
    if (out->is_type0) {
        QwPdfObj *descendants =
            qw_pdf_resolve(document, qw_pdf_dict_get(document, font,
                                                     "DescendantFonts"));
        QwPdfObj *descendant = NULL;
        if (descendants != NULL && descendants->kind == QW_PDF_ARRAY) {
            descendant = qw_pdf_array_get(document, descendants, 0u);
        }
        if (descendant != NULL &&
            (descendant->kind == QW_PDF_DICT ||
             descendant->kind == QW_PDF_STREAM)) {
            width_font = descendant;
        }
    } else if (out->is_type3) {
        QwPdfObj *matrix = qw_pdf_resolve(
            document, qw_pdf_dict_get(document, font, "FontMatrix"));
        double scale = 0.001;
        if (matrix != NULL && matrix->kind == QW_PDF_ARRAY &&
            matrix->value.array.count == 6u) {
            int index;
            for (index = 0; index < 6; ++index) {
                out->type3_matrix[index] = qw_pdf_obj_number(
                    document, qw_pdf_array_get(document, matrix, (size_t)index),
                    index == 0 || index == 3 ? 0.001 : 0.0);
            }
            if (out->type3_matrix[0] != 0.0 &&
                fabs(out->type3_matrix[0]) > 1e-9 &&
                fabs(out->type3_matrix[0]) < 1e6) {
                scale = out->type3_matrix[0];
            }
        }
        out->type3_scale = scale;
    }

    descriptor = qw_pdf_resolve(
        document, qw_pdf_dict_get(document, width_font, "FontDescriptor"));
    if (out->is_type0 && descriptor == NULL && width_font != font) {
        descriptor = qw_pdf_resolve(
            document, qw_pdf_dict_get(document, font, "FontDescriptor"));
    }
    if (out->is_type3 && descriptor == NULL) {
        /* Type 3 fonts carry /FontBBox directly in the font dictionary (there
         * is no FontDescriptor); it is the only metric envelope available. */
        qw_metrics_load_descriptor(document, font, out);
    }
    if (descriptor != NULL && (descriptor->kind == QW_PDF_DICT ||
                               descriptor->kind == QW_PDF_STREAM)) {
        QwPdfObj *missing = qw_pdf_resolve(
            document, qw_pdf_dict_get(document, descriptor, "MissingWidth"));
        QwPdfObj *ascent = qw_pdf_resolve(
            document, qw_pdf_dict_get(document, descriptor, "Ascent"));
        QwPdfObj *descent = qw_pdf_resolve(
            document, qw_pdf_dict_get(document, descriptor, "Descent"));
        out->has_missing_width = 1;
        out->missing_width = qw_pdf_obj_number(document, missing, 0.0);
        if (missing == NULL && ascent != NULL && descent != NULL) {
            /* Some producers omit MissingWidth on embedded fonts; 0 is the
             * PDF default, so it stays 0. */
            out->missing_width = 0.0;
        }
        qw_metrics_load_descriptor(document, descriptor, out);
    }

    if (out->is_type0) {
        QwPdfObj *dw = qw_pdf_resolve(document, qw_pdf_dict_get(document,
                                                                 width_font,
                                                                 "DW"));
        out->dw = qw_pdf_obj_number(document, dw, 1000.0);
        status = qw_metrics_parse_w(document, width_font, arena, out, error);
        if (status != 0) {
            return status;
        }
        if (out->is_type3 == 0 && descriptor != NULL) {
            qw_metrics_load_program(document, descriptor, arena, out);
        }
        qw_metrics_apply_base14_fallback(out);
        return QW_STATUS_OK;
    }

    /* Simple font (including Type3): /Widths + /FirstChar. */
    {
        QwPdfObj *widths = qw_pdf_resolve(
            document, qw_pdf_dict_get(document, width_font, "Widths"));
        if (widths != NULL && widths->kind == QW_PDF_ARRAY) {
            size_t index;
            long long first = qw_pdf_obj_int(
                document,
                qw_pdf_dict_get(document, width_font, "FirstChar"), 0);
            double factor = out->is_type3 ? out->type3_scale * 1000.0 : 1.0;
            out->has_widths = 1;
            out->first_char = first;
            out->width_count = widths->value.array.count;
            out->widths = (double *)qw_arena_zalloc(
                arena, out->width_count * sizeof(double), sizeof(double));
            if (out->widths == NULL) {
                return qw_metrics_oom(error);
            }
            for (index = 0u; index < out->width_count; ++index) {
                double value = qw_pdf_obj_number(
                    document, qw_pdf_array_get(document, widths, index), 0.0);
                out->widths[index] = value * factor;
            }
            if (out->is_type3) {
                out->missing_width *= factor;
            }
        }
    }
    qw_metrics_load_program(document, descriptor, arena, out);
    qw_metrics_apply_base14_fallback(out);
    return QW_STATUS_OK;
}

/* ---------------------------------------------------------------- queries */

double qw_pdf_horizontal_width(const QwPdfHorizontalMetrics *metrics,
                               uint32_t code, uint32_t cid,
                               QwPdfMetricSource *out_source,
                               int *out_estimate) {
    QwPdfMetricSource source = QW_PDF_METRIC_NONE;
    int estimate = 0;
    double width = 500.0;

    if (out_source != NULL) {
        *out_source = QW_PDF_METRIC_NONE;
    }
    if (out_estimate != NULL) {
        *out_estimate = 0;
    }
    if (metrics == NULL) {
        return 500.0;
    }
    if (metrics->is_type0) {
        uint32_t key = cid != QW_PDF_LAYOUT_NO_CID ? cid : code;
        size_t index;
        for (index = 0u; index < metrics->w_count; ++index) {
            if (key >= metrics->w_entries[index].first &&
                key <= metrics->w_entries[index].last) {
                width = metrics->w_entries[index].width;
                source = QW_PDF_METRIC_W_ARRAY;
                goto done;
            }
        }
        width = metrics->dw;
        source = QW_PDF_METRIC_DW;
        goto done;
    }
    if (metrics->has_widths && metrics->widths != NULL) {
        long long index = (long long)code - metrics->first_char;
        if (index >= 0 && (size_t)index < metrics->width_count) {
            width = metrics->widths[(size_t)index];
            source = QW_PDF_METRIC_WIDTHS_SIMPLE;
            goto done;
        }
        if (metrics->has_missing_width) {
            width = metrics->missing_width;
            source = QW_PDF_METRIC_MISSING_WIDTH;
            goto done;
        }
    } else {
        /* No /Widths at all: the standard-14 built-in metrics take precedence
         * over MissingWidth (PDF 32000-1 9.6.2.1). */
        if (qw_metrics_base14_ascii(metrics->base14, code, &width)) {
            source = QW_PDF_METRIC_BASE14;
            goto done;
        }
        if (metrics->base14 == QW_PDF_BASE14_COURIER) {
            width = 600.0;
            source = QW_PDF_METRIC_BASE14;
            goto done;
        }
        if (metrics->has_missing_width) {
            width = metrics->missing_width;
            source = QW_PDF_METRIC_MISSING_WIDTH;
            goto done;
        }
        width = 500.0;
        source = QW_PDF_METRIC_ESTIMATE;
        estimate = 1;
        goto done;
    }
    if (qw_metrics_base14_ascii(metrics->base14, code, &width)) {
        source = QW_PDF_METRIC_BASE14;
        goto done;
    }
    if (metrics->base14 == QW_PDF_BASE14_COURIER) {
        width = 600.0;
        source = QW_PDF_METRIC_BASE14;
        goto done;
    }
    width = 500.0;
    source = QW_PDF_METRIC_ESTIMATE;
    estimate = 1;

done:
    if (out_source != NULL) {
        *out_source = source;
    }
    if (out_estimate != NULL) {
        *out_estimate = estimate;
    }
    return width;
}

const char *qw_pdf_metric_source_name(QwPdfMetricSource source) {
    switch (source) {
    case QW_PDF_METRIC_WIDTHS_SIMPLE:
        return "widths";
    case QW_PDF_METRIC_W_ARRAY:
        return "w_array";
    case QW_PDF_METRIC_DW:
        return "dw";
    case QW_PDF_METRIC_MISSING_WIDTH:
        return "missing_width";
    case QW_PDF_METRIC_BASE14:
        return "base14";
    case QW_PDF_METRIC_ESTIMATE:
        return "estimate";
    case QW_PDF_METRIC_NONE:
    default:
        return "none";
    }
}
