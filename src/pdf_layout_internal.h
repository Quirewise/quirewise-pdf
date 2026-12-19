#ifndef QW_PDF_LAYOUT_INTERNAL_H
#define QW_PDF_LAYOUT_INTERNAL_H

/*
 * Package-private declarations shared by the layout modules
 * (pdf_layout.c, pdf_layout_util.c, pdf_layout_builder.c,
 * pdf_layout_validate.c, pdf_layout_snapshot.c). Not installed, not part of
 * the K1 public contract. Shared helpers are renamed with a qwpl_ prefix so
 * they never become public layout_* symbols in a shared build.
 */

#include <stddef.h>
#include <stdint.h>

#include "quirewise/pdf/pdf_layout.h"
#include "quirewise/pdf/pdf_model.h"

#if defined(__GNUC__) && !defined(_WIN32)
#define QW_PDF_LAYOUT_LOCAL __attribute__((visibility("hidden")))
#else
#define QW_PDF_LAYOUT_LOCAL
#endif

#define QW_PDF_LAYOUT_MAGIC UINT64_C(0x515750444C415931) /* "QWPDLAY1" */
#define QW_PDF_LAYOUT_BUILDER_MAGIC UINT64_C(0x51575044424C4431) /* "QWPDBLD1" */

#define QW_PDF_LAYOUT_BUILDER_ACTIVE 0
#define QW_PDF_LAYOUT_BUILDER_FINISHED 1
#define QW_PDF_LAYOUT_BUILDER_FAILED 2

typedef struct QwPdfLayoutData {
    QwPdfLayoutPageInfo page;
    QwPdfLayoutLimits limits;
    uint32_t scope_count;
    uint32_t scope_capacity;
    uint32_t font_count;
    uint32_t font_capacity;
    uint32_t source_count;
    uint32_t source_capacity;
    uint32_t glyph_count;
    uint32_t glyph_capacity;
    uint32_t cluster_count;
    uint32_t cluster_capacity;
    uint32_t unicode_count;
    uint32_t unicode_capacity;
    QwPdfLayoutScope *scopes;
    QwPdfLayoutFont *fonts;
    QwPdfLayoutSourceChar *sources;
    QwPdfLayoutGlyph *glyphs;
    QwPdfLayoutCluster *clusters;
    uint32_t *unicode;
    uint32_t *logical_order;
    uint32_t *paint_order;
    uint8_t *content;
    uint64_t content_size;
    uint64_t content_capacity;
    char *strings;
    uint32_t string_size;
    uint64_t string_capacity;
} QwPdfLayoutData;

struct QwPdfLayoutSnapshot {
    uint64_t magic;
    uint32_t refcount;
    uint32_t reserved;
    QwPdfLayoutData data;
};

struct QwPdfLayoutBuilder {
    uint64_t magic;
    int32_t state;
    uint32_t reserved;
    QwError latched;
    QwPdfLayoutData data;
};

/* Every shared internal helper is mapped to a qwpl_ symbol. */
#define layout_set_error qwpl_set_error
#define layout_is_finite qwpl_is_finite
#define layout_point_ok qwpl_point_ok
#define layout_vector_ok qwpl_vector_ok
#define layout_rect_ok qwpl_rect_ok
#define layout_rect_finite qwpl_rect_finite
#define layout_matrix_ok qwpl_matrix_ok
#define layout_quad_ok qwpl_quad_ok
#define layout_unit_vector_ok qwpl_unit_vector_ok
#define layout_near qwpl_near
#define layout_vector_near qwpl_vector_near
#define layout_point_near qwpl_point_near
#define layout_ink_flags_ok qwpl_ink_flags_ok
#define layout_ink_bounds_ok qwpl_ink_bounds_ok
#define layout_scope_kind_ok qwpl_scope_kind_ok
#define layout_font_kind_ok qwpl_font_kind_ok
#define layout_embedding_ok qwpl_embedding_ok
#define layout_source_ok qwpl_source_ok
#define layout_mapping_ok qwpl_mapping_ok
#define layout_confidence_ok qwpl_confidence_ok
#define layout_visibility_output_ok qwpl_visibility_output_ok
#define layout_writing_ok qwpl_writing_ok
#define layout_direction_ok qwpl_direction_ok
#define layout_rotation_ok qwpl_rotation_ok
#define layout_mapping_pair_ok qwpl_mapping_pair_ok
#define layout_code_from_bytes qwpl_code_from_bytes
#define layout_scalar_ok qwpl_scalar_ok
#define layout_bytes_match qwpl_bytes_match
#define layout_grow_array qwpl_grow_array
#define layout_grow_bytes qwpl_grow_bytes
#define layout_builder_guard qwpl_builder_guard
#define layout_builder_fail qwpl_builder_fail
#define layout_validate qwpl_validate
#define qw_pdf_layout_data_free qwpl_data_free

/* pdf_layout_util.c */
QW_PDF_LAYOUT_LOCAL void layout_set_error(QwError *error, QwStatus status,
                                          const char *code,
                                          const char *where, uint32_t index,
                                          const char *format, ...);
QW_PDF_LAYOUT_LOCAL int layout_is_finite(double value);
QW_PDF_LAYOUT_LOCAL int layout_point_ok(const QwPdfLayoutPoint *p);
QW_PDF_LAYOUT_LOCAL int layout_vector_ok(const QwPdfLayoutVector *v);
QW_PDF_LAYOUT_LOCAL int layout_rect_ok(const QwPdfLayoutRect *r);
QW_PDF_LAYOUT_LOCAL int layout_rect_finite(const QwPdfLayoutRect *r);
QW_PDF_LAYOUT_LOCAL int layout_matrix_ok(const QwPdfLayoutMatrix *m);
QW_PDF_LAYOUT_LOCAL int layout_quad_ok(const QwPdfLayoutQuad *q);
QW_PDF_LAYOUT_LOCAL int layout_unit_vector_ok(const QwPdfLayoutVector *v);
QW_PDF_LAYOUT_LOCAL int layout_near(double a, double b, double epsilon);
QW_PDF_LAYOUT_LOCAL int layout_vector_near(const QwPdfLayoutVector *a,
                                           const QwPdfLayoutVector *b,
                                           double epsilon);
QW_PDF_LAYOUT_LOCAL int layout_point_near(const QwPdfLayoutPoint *a,
                                          const QwPdfLayoutPoint *b,
                                          double epsilon);
QW_PDF_LAYOUT_LOCAL int layout_ink_flags_ok(uint32_t flags);
QW_PDF_LAYOUT_LOCAL int layout_ink_bounds_ok(uint32_t flags,
                                             const QwPdfLayoutRect *r);
QW_PDF_LAYOUT_LOCAL int layout_scope_kind_ok(uint32_t kind);
QW_PDF_LAYOUT_LOCAL int layout_font_kind_ok(uint32_t kind);
QW_PDF_LAYOUT_LOCAL int layout_embedding_ok(uint32_t value);
QW_PDF_LAYOUT_LOCAL int layout_source_ok(uint32_t value);
QW_PDF_LAYOUT_LOCAL int layout_mapping_ok(uint32_t value);
QW_PDF_LAYOUT_LOCAL int layout_confidence_ok(uint32_t value);
QW_PDF_LAYOUT_LOCAL int layout_visibility_output_ok(uint32_t value);
QW_PDF_LAYOUT_LOCAL int layout_writing_ok(uint32_t value);
QW_PDF_LAYOUT_LOCAL int layout_direction_ok(uint32_t value);
QW_PDF_LAYOUT_LOCAL int layout_rotation_ok(int32_t value);
QW_PDF_LAYOUT_LOCAL int layout_mapping_pair_ok(
    uint32_t unicode_count, QwPdfLayoutMappingSource mapping,
    QwPdfLayoutConfidence confidence);
QW_PDF_LAYOUT_LOCAL uint32_t layout_code_from_bytes(const uint8_t *bytes,
                                                    uint32_t byte_length);
QW_PDF_LAYOUT_LOCAL int layout_scalar_ok(uint32_t scalar);
QW_PDF_LAYOUT_LOCAL int layout_bytes_match(const uint8_t *a, const uint8_t *b,
                                           uint32_t length);
QW_PDF_LAYOUT_LOCAL void qw_pdf_layout_data_free(QwPdfLayoutData *data);
QW_PDF_LAYOUT_LOCAL int layout_grow_array(void **items, uint32_t *capacity,
                                          uint32_t need,
                                          size_t element_size);
QW_PDF_LAYOUT_LOCAL int layout_grow_bytes(uint8_t **items, uint64_t *capacity,
                                          uint64_t need,
                                          size_t element_size);

/* pdf_layout_builder.c */
QW_PDF_LAYOUT_LOCAL QwStatus layout_builder_guard(QwPdfLayoutBuilder *builder,
                                                  QwError *error);
QW_PDF_LAYOUT_LOCAL QwStatus layout_builder_fail(
    QwPdfLayoutBuilder *builder, QwError *error, QwStatus status,
    const char *code, const char *where, uint32_t index,
    const char *format, ...);

/* pdf_layout_validate.c */
QW_PDF_LAYOUT_LOCAL QwStatus layout_validate(QwPdfLayoutData *data, int fill,
                                             QwError *error);

#endif /* QW_PDF_LAYOUT_INTERNAL_H */
