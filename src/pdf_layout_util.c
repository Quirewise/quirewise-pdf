/* Internal validation/geometry helpers for the K1 layout model. */
#include "pdf_layout_internal.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void layout_set_error(QwError *error, QwStatus status, const char *code,
                             const char *where, uint32_t index,
                             const char *format, ...) {
    char message[QW_ERROR_MESSAGE_SIZE];
    char location[QW_ERROR_LOCATION_SIZE];
    va_list args;
    if (error == NULL) {
        return;
    }
    va_start(args, format);
    (void)vsnprintf(message, sizeof(message), format, args);
    va_end(args);
    message[sizeof(message) - 1u] = '\0';
    if (where != NULL) {
        if (index == QW_PDF_LAYOUT_NO_INDEX) {
            (void)snprintf(location, sizeof(location), "%s", where);
        } else {
            (void)snprintf(location, sizeof(location), "%s[%u]", where, index);
        }
        location[sizeof(location) - 1u] = '\0';
    } else {
        location[0] = '\0';
    }
    qw_error_set(error, status, code, message);
    if (location[0] != '\0') {
        qw_error_set_location(error, location);
    }
}

int layout_is_finite(double value) { return isfinite(value) != 0; }

int layout_point_ok(const QwPdfLayoutPoint *p) {
    return layout_is_finite(p->x) && layout_is_finite(p->y);
}

int layout_vector_ok(const QwPdfLayoutVector *v) {
    return layout_is_finite(v->dx) && layout_is_finite(v->dy);
}

int layout_rect_ok(const QwPdfLayoutRect *r) {
    return layout_is_finite(r->x0) && layout_is_finite(r->y0) &&
           layout_is_finite(r->x1) && layout_is_finite(r->y1) &&
           r->x0 <= r->x1 && r->y0 <= r->y1;
}

int layout_rect_finite(const QwPdfLayoutRect *r) {
    return layout_is_finite(r->x0) && layout_is_finite(r->y0) &&
           layout_is_finite(r->x1) && layout_is_finite(r->y1);
}

int layout_matrix_ok(const QwPdfLayoutMatrix *m) {
    return layout_is_finite(m->a) && layout_is_finite(m->b) &&
           layout_is_finite(m->c) && layout_is_finite(m->d) &&
           layout_is_finite(m->e) && layout_is_finite(m->f);
}

int layout_quad_ok(const QwPdfLayoutQuad *q) {
    int i;
    for (i = 0; i < 4; ++i) {
        if (!layout_point_ok(&q->corner[i])) {
            return 0;
        }
    }
    return 1;
}

int layout_unit_vector_ok(const QwPdfLayoutVector *v) {
    double length;
    if (!layout_vector_ok(v)) {
        return 0;
    }
    length = sqrt(v->dx * v->dx + v->dy * v->dy);
    return fabs(length - 1.0) <= QW_PDF_LAYOUT_UNIT_EPSILON;
}

int layout_near(double a, double b, double epsilon) {
    return fabs(a - b) <= epsilon;
}

int layout_vector_near(const QwPdfLayoutVector *a,
                              const QwPdfLayoutVector *b, double epsilon) {
    return layout_near(a->dx, b->dx, epsilon) &&
           layout_near(a->dy, b->dy, epsilon);
}

int layout_point_near(const QwPdfLayoutPoint *a,
                             const QwPdfLayoutPoint *b, double epsilon) {
    return layout_near(a->x, b->x, epsilon) &&
           layout_near(a->y, b->y, epsilon);
}

int layout_ink_flags_ok(uint32_t flags) {
    if ((flags & ~QW_PDF_LAYOUT_INK_KNOWN) != 0u) {
        return 0;
    }
    if ((flags & QW_PDF_LAYOUT_INK_EMPTY) != 0u &&
        (flags & QW_PDF_LAYOUT_INK_VALID) != 0u) {
        return 0;
    }
    return 1;
}

int layout_ink_bounds_ok(uint32_t flags, const QwPdfLayoutRect *r) {
    if (!layout_ink_flags_ok(flags)) {
        return 0;
    }
    if ((flags & QW_PDF_LAYOUT_INK_VALID) != 0u) {
        return layout_rect_ok(r);
    }
    return layout_rect_finite(r);
}

int layout_scope_kind_ok(uint32_t kind) {
    return kind >= (uint32_t)QW_PDF_LAYOUT_SCOPE_PAGE_CONTENT &&
           kind <= (uint32_t)QW_PDF_LAYOUT_SCOPE_TYPE3_CHARPROC;
}

int layout_font_kind_ok(uint32_t kind) {
    return kind <= (uint32_t)QW_PDF_LAYOUT_FONT_OTHER;
}

int layout_embedding_ok(uint32_t value) {
    return value <= (uint32_t)QW_PDF_LAYOUT_FONT_EMBEDDING_PARTIAL;
}

int layout_source_ok(uint32_t value) {
    return value <= (uint32_t)QW_PDF_LAYOUT_FONT_SOURCE_SUBSTITUTE;
}

int layout_mapping_ok(uint32_t value) {
    return value <= (uint32_t)QW_PDF_LAYOUT_MAP_HEURISTIC;
}

int layout_confidence_ok(uint32_t value) {
    return value <= (uint32_t)QW_PDF_LAYOUT_CONFIDENCE_EXACT;
}

int layout_visibility_output_ok(uint32_t value) {
    return value >= (uint32_t)QW_PDF_LAYOUT_VISIBILITY_UNKNOWN &&
           value <= (uint32_t)QW_PDF_LAYOUT_VISIBILITY_SEMANTIC_ONLY;
}

int layout_writing_ok(uint32_t value) {
    return value <= (uint32_t)QW_PDF_LAYOUT_WRITING_VERTICAL;
}

int layout_direction_ok(uint32_t value) {
    return value <= (uint32_t)QW_PDF_LAYOUT_DIRECTION_BTT;
}

int layout_rotation_ok(int32_t value) {
    return value == 0 || value == 90 || value == 180 || value == 270;
}

int layout_mapping_pair_ok(uint32_t unicode_count,
                                  QwPdfLayoutMappingSource mapping,
                                  QwPdfLayoutConfidence confidence) {
    if (unicode_count == 0u) {
        return mapping == QW_PDF_LAYOUT_MAP_NONE &&
               confidence == QW_PDF_LAYOUT_CONFIDENCE_UNKNOWN;
    }
    return mapping != QW_PDF_LAYOUT_MAP_NONE &&
           confidence != QW_PDF_LAYOUT_CONFIDENCE_UNKNOWN;
}

uint32_t layout_code_from_bytes(const uint8_t *bytes,
                                       uint32_t byte_length) {
    uint32_t code = 0u;
    uint32_t i;
    for (i = 0u; i < byte_length; ++i) {
        code = (code << 8) | (uint32_t)bytes[i];
    }
    return code;
}

int layout_scalar_ok(uint32_t scalar) {
    return scalar <= 0x10FFFFu && !(scalar >= 0xD800u && scalar <= 0xDFFFu);
}

int layout_bytes_match(const uint8_t *a, const uint8_t *b,
                              uint32_t length) {
    uint32_t i;
    for (i = 0u; i < length; ++i) {
        if (a[i] != b[i]) {
            return 0;
        }
    }
    return 1;
}

void qw_pdf_layout_data_free(QwPdfLayoutData *data) {
    if (data == NULL) {
        return;
    }
    free(data->scopes);
    free(data->fonts);
    free(data->sources);
    free(data->glyphs);
    free(data->clusters);
    free(data->unicode);
    free(data->logical_order);
    free(data->paint_order);
    free(data->content);
    free(data->strings);
    memset(data, 0, sizeof(*data));
}

int layout_grow_array(void **items, uint32_t *capacity, uint32_t need,
                             size_t element_size) {
    uint32_t next;
    void *grown;
    if (need <= *capacity) {
        return 1;
    }
    next = *capacity == 0u ? 8u : *capacity;
    while (next < need) {
        if (next > UINT32_MAX / 2u) {
            next = need;
            break;
        }
        next *= 2u;
    }
    if ((size_t)next > SIZE_MAX / element_size) {
        return 0;
    }
    grown = realloc(*items, (size_t)next * element_size);
    if (grown == NULL) {
        return 0;
    }
    *items = grown;
    *capacity = next;
    return 1;
}

int layout_grow_bytes(uint8_t **items, uint64_t *capacity,
                             uint64_t need, size_t element_size) {
    uint64_t next;
    void *grown;
    if (need <= *capacity) {
        return 1;
    }
    next = *capacity == 0u ? 256u : *capacity;
    while (next < need) {
        if (next > (uint64_t)SIZE_MAX / 2u) {
            next = need;
            break;
        }
        next *= 2u;
    }
    if (next > (uint64_t)SIZE_MAX / (uint64_t)element_size) {
        return 0;
    }
    grown = realloc(*items, (size_t)(next * (uint64_t)element_size));
    if (grown == NULL) {
        return 0;
    }
    *items = (uint8_t *)grown;
    *capacity = next;
    return 1;
}
