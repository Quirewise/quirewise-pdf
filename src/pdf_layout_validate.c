/* Structural validation for the K1 layout model. */
#include "pdf_layout_internal.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int layout_pool_string_ok(const QwPdfLayoutData *data, uint32_t offset,
                                 uint32_t length) {
    if (length == 0u) {
        return offset == 0u;
    }
    if (offset >= data->string_size ||
        length > data->string_size - offset) {
        return 0;
    }
    if ((uint64_t)offset + (uint64_t)length >= (uint64_t)data->string_size) {
        return 0;
    }
    return data->strings[offset + length] == '\0';
}

static int layout_unicode_range_ok(const QwPdfLayoutData *data,
                                   uint32_t offset, uint32_t count) {
    if (count == 0u) {
        return offset == 0u;
    }
    if (offset >= data->unicode_count ||
        count > data->unicode_count - offset) {
        return 0;
    }
    return 1;
}

static int layout_content_range_ok(const QwPdfLayoutData *data, uint32_t scope,
                                   uint64_t offset, uint32_t span,
                                   uint32_t byte_length,
                                   const uint8_t code_bytes[4],
                                   int *bytes_match) {
    const QwPdfLayoutScope *s;
    const uint8_t *raw;
    *bytes_match = 0;
    if (scope >= data->scope_count) {
        return 0;
    }
    s = &data->scopes[scope];
    if (offset > s->content_size || span > s->content_size - offset) {
        return 0;
    }
    if (span == 0u || byte_length > 4u || span < byte_length) {
        return 0;
    }
    raw = data->content + s->content_offset + offset;
    *bytes_match = span == byte_length
                       ? layout_bytes_match(raw, code_bytes, byte_length)
                       : 1;
    return 1;
}

static uint32_t layout_aggregate_visibility(
    const QwPdfLayoutData *data, uint32_t first, uint32_t count) {
    uint32_t i;
    int seen_invisible = 0;
    int seen_semantic = 0;
    int seen_blank = 0;
    for (i = 0u; i < count; ++i) {
        QwPdfLayoutVisibility v = data->glyphs[first + i].visibility;
        if (v == QW_PDF_LAYOUT_VISIBILITY_VISIBLE) {
            return QW_PDF_LAYOUT_VISIBILITY_VISIBLE;
        }
        if (v == QW_PDF_LAYOUT_VISIBILITY_INVISIBLE) {
            seen_invisible = 1;
        } else if (v == QW_PDF_LAYOUT_VISIBILITY_SEMANTIC_ONLY) {
            seen_semantic = 1;
        } else if (v == QW_PDF_LAYOUT_VISIBILITY_BLANK) {
            seen_blank = 1;
        }
    }
    if (seen_invisible) {
        return QW_PDF_LAYOUT_VISIBILITY_INVISIBLE;
    }
    if (seen_semantic) {
        return QW_PDF_LAYOUT_VISIBILITY_SEMANTIC_ONLY;
    }
    if (seen_blank) {
        return QW_PDF_LAYOUT_VISIBILITY_BLANK;
    }
    return QW_PDF_LAYOUT_VISIBILITY_UNKNOWN;
}

/* Validates a full data set. fill != 0 assigns derived membership/order fields
 * and allocates data->logical_order/paint_order; fill == 0 verifies a frozen
 * snapshot without modifying it. */
QwStatus layout_validate(QwPdfLayoutData *data, int fill,
                                QwError *error) {
    QwStatus rc = QW_STATUS_OK;
    int32_t *source_owner = NULL;
    int32_t *glyph_owner = NULL;
    uint32_t *logical = NULL;
    uint32_t *paint = NULL;
    uint32_t i;
    uint32_t j;
    const QwPdfLayoutLimits *limits = &data->limits;

#define LFAIL(st, code, where, idx, ...)                                   \
    do {                                                                   \
        layout_set_error(error, (st), (code), (where), (idx), __VA_ARGS__); \
        rc = (st);                                                         \
        goto done;                                                         \
    } while (0)

    if (data->scope_count == 0u) {
        LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_RANGE,
              "scopes", QW_PDF_LAYOUT_NO_INDEX,
              "page layout must contain a root page scope");
    }
    if (data->scope_count > limits->max_scopes ||
        data->font_count > limits->max_fonts ||
        data->source_count > limits->max_sources ||
        data->glyph_count > limits->max_glyphs ||
        data->cluster_count > limits->max_clusters ||
        data->unicode_count > limits->max_unicode ||
        data->content_size > limits->max_content_bytes ||
        data->string_size > limits->max_string_bytes) {
        LFAIL(QW_STATUS_ERR_RESOURCE_LIMIT, QW_PDF_LAYOUT_ERROR_LIMIT,
              "layout", QW_PDF_LAYOUT_NO_INDEX, "record count exceeds limits");
    }
    if (data->cluster_count == 0u) {
        if (data->source_count == 0u && data->glyph_count == 0u) {
            LFAIL(QW_STATUS_ERR_EMPTY, QW_PDF_LAYOUT_ERROR_EMPTY, "layout",
                  QW_PDF_LAYOUT_NO_INDEX,
                  "page has no layout records; an empty page has no snapshot");
        }
        LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_CLUSTER,
              "layout", QW_PDF_LAYOUT_NO_INDEX,
              "sources or glyphs exist without clusters");
    }
    if (data->source_count > 0u && data->sources == NULL) {
        LFAIL(QW_STATUS_ERR_INTERNAL, QW_PDF_LAYOUT_ERROR_INTERNAL, "sources",
              QW_PDF_LAYOUT_NO_INDEX, "missing source storage");
    }
    if (data->scopes == NULL || data->fonts == NULL || data->clusters == NULL) {
        LFAIL(QW_STATUS_ERR_INTERNAL, QW_PDF_LAYOUT_ERROR_INTERNAL, "layout",
              QW_PDF_LAYOUT_NO_INDEX, "missing scope/font/cluster storage");
    }
    if (data->glyph_count > 0u && data->glyphs == NULL) {
        LFAIL(QW_STATUS_ERR_INTERNAL, QW_PDF_LAYOUT_ERROR_INTERNAL, "glyphs",
              QW_PDF_LAYOUT_NO_INDEX, "missing glyph storage");
    }
    if (data->unicode_count > 0u && data->unicode == NULL) {
        LFAIL(QW_STATUS_ERR_INTERNAL, QW_PDF_LAYOUT_ERROR_INTERNAL, "unicode",
              QW_PDF_LAYOUT_NO_INDEX, "missing unicode storage");
    }
    if (data->content_size > 0u && data->content == NULL) {
        LFAIL(QW_STATUS_ERR_INTERNAL, QW_PDF_LAYOUT_ERROR_INTERNAL, "content",
              QW_PDF_LAYOUT_NO_INDEX, "missing content storage");
    }
    for (i = 0u; i < data->unicode_count; ++i) {
        if (!layout_scalar_ok(data->unicode[i])) {
            LFAIL(QW_STATUS_ERR_FORMAT, QW_PDF_LAYOUT_ERROR_INVALID_UNICODE,
                  "unicode", i, "invalid Unicode scalar in pool");
        }
    }
    if (data->cluster_count > UINT32_MAX / sizeof(uint32_t) ||
        data->source_count > UINT32_MAX / sizeof(int32_t) ||
        data->glyph_count > UINT32_MAX / sizeof(int32_t)) {
        LFAIL(QW_STATUS_ERR_RESOURCE_LIMIT, QW_PDF_LAYOUT_ERROR_LIMIT,
              "layout", QW_PDF_LAYOUT_NO_INDEX, "record count overflow");
    }
    source_owner = data->source_count > 0u
                       ? (int32_t *)malloc((size_t)data->source_count *
                                           sizeof(int32_t))
                       : NULL;
    glyph_owner = data->glyph_count > 0u
                      ? (int32_t *)malloc((size_t)data->glyph_count *
                                          sizeof(int32_t))
                      : NULL;
    logical = (uint32_t *)malloc((size_t)data->cluster_count *
                                 sizeof(uint32_t));
    paint = (uint32_t *)malloc((size_t)data->cluster_count *
                               sizeof(uint32_t));
    if ((data->source_count > 0u && source_owner == NULL) ||
        (data->glyph_count > 0u && glyph_owner == NULL) || logical == NULL ||
        paint == NULL) {
        LFAIL(QW_STATUS_ERR_OUT_OF_MEMORY, QW_PDF_LAYOUT_ERROR_OUT_OF_MEMORY,
              "layout", QW_PDF_LAYOUT_NO_INDEX,
              "cannot allocate validation workspace");
    }
    for (i = 0u; i < data->source_count; ++i) {
        source_owner[i] = -1;
    }
    for (i = 0u; i < data->glyph_count; ++i) {
        glyph_owner[i] = -1;
    }
    for (i = 0u; i < data->cluster_count; ++i) {
        logical[i] = QW_PDF_LAYOUT_NO_INDEX;
        paint[i] = QW_PDF_LAYOUT_NO_INDEX;
    }

    /* 1. Scopes: rooted tree, depth limit, content bounds, names. */
    for (i = 0u; i < data->scope_count; ++i) {
        const QwPdfLayoutScope *s = &data->scopes[i];
        if (s->id != i) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_RANGE,
                  "scopes", i, "scope id must equal array index");
        }
        if (s->flags != 0u || s->reserved != 0u) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                  QW_PDF_LAYOUT_ERROR_INVALID_FLAGS, "scopes", i,
                  "scope flags/reserved must be 0");
        }
        if (!layout_scope_kind_ok((uint32_t)s->kind)) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                  QW_PDF_LAYOUT_ERROR_INVALID_ENUM, "scopes", i,
                  "invalid scope kind");
        }
        if (i == 0u) {
            if (s->parent != QW_PDF_LAYOUT_NO_SCOPE || s->depth != 0u ||
                s->kind != QW_PDF_LAYOUT_SCOPE_PAGE_CONTENT) {
                LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                      QW_PDF_LAYOUT_ERROR_SCOPE, "scopes", i,
                      "root scope must be PAGE_CONTENT with NO_SCOPE and depth 0");
            }
        } else {
            if (s->parent == QW_PDF_LAYOUT_NO_SCOPE || s->parent >= i) {
                LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_SCOPE,
                      "scopes", i, "parent must be an earlier scope id");
            }
            if (s->kind == QW_PDF_LAYOUT_SCOPE_PAGE_CONTENT) {
                LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                      QW_PDF_LAYOUT_ERROR_INVALID_ENUM, "scopes", i,
                      "only the root scope may be PAGE_CONTENT");
            }
            if (s->depth != data->scopes[s->parent].depth + 1u) {
                LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                      QW_PDF_LAYOUT_ERROR_SCOPE, "scopes", i,
                      "scope depth must be parent depth + 1");
            }
        }
        if (s->depth > limits->max_form_depth) {
            LFAIL(QW_STATUS_ERR_RESOURCE_LIMIT, QW_PDF_LAYOUT_ERROR_LIMIT,
                  "scopes", i, "form depth %u exceeds limit %u", s->depth,
                  limits->max_form_depth);
        }
        if (s->object_number < 0 || s->generation < 0) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_RANGE,
                  "scopes", i, "object_number/generation must be >= 0");
        }
        if (!layout_matrix_ok(&s->form_matrix)) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                  QW_PDF_LAYOUT_ERROR_INVALID_GEOMETRY, "scopes", i,
                  "form_matrix must be finite");
        }
        if (s->content_offset > data->content_size ||
            s->content_size > data->content_size - s->content_offset) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_RANGE,
                  "scopes", i, "content range is out of bounds");
        }
        if (!layout_pool_string_ok(data, s->name_offset, s->name_length)) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_RANGE,
                  "scopes", i, "scope name is not in the string pool");
        }
    }

    /* 2. Fonts. */
    for (i = 0u; i < data->font_count; ++i) {
        const QwPdfLayoutFont *f = &data->fonts[i];
        if (f->id != i) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_RANGE,
                  "fonts", i, "font id must equal array index");
        }
        if (!layout_font_kind_ok((uint32_t)f->kind) ||
            !layout_embedding_ok((uint32_t)f->embedding) ||
            !layout_source_ok((uint32_t)f->source)) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                  QW_PDF_LAYOUT_ERROR_INVALID_ENUM, "fonts", i,
                  "invalid font kind/embedding/source");
        }
        if ((f->flags & ~QW_PDF_LAYOUT_FONT_FLAG_KNOWN) != 0u) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                  QW_PDF_LAYOUT_ERROR_INVALID_FLAGS, "fonts", i,
                  "unknown font flag bits");
        }
        if (!layout_pool_string_ok(data, f->resource_name_offset,
                                   f->resource_name_length) ||
            !layout_pool_string_ok(data, f->base_name_offset,
                                   f->base_name_length) ||
            !layout_pool_string_ok(data, f->family_name_offset,
                                   f->family_name_length)) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_RANGE,
                  "fonts", i, "font name is not in the string pool");
        }
    }

    /* 3. Clusters: basic fields, ranges, cover, order permutations. */
    for (i = 0u; i < data->cluster_count; ++i) {
        const QwPdfLayoutCluster *c = &data->clusters[i];
        uint32_t k;
        if (c->id != i) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_RANGE,
                  "clusters", i, "cluster id must equal array index");
        }
        if ((c->flags & ~QW_PDF_LAYOUT_CLUSTER_FLAG_KNOWN) != 0u) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                  QW_PDF_LAYOUT_ERROR_INVALID_FLAGS, "clusters", i,
                  "unknown cluster flag bits");
        }
        if (!layout_ink_flags_ok(c->ink_flags)) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                  QW_PDF_LAYOUT_ERROR_INVALID_FLAGS, "clusters", i,
                  "invalid cluster ink flags");
        }
        if (c->visibility != QW_PDF_LAYOUT_VISIBILITY_UNSPECIFIED &&
            !layout_visibility_output_ok((uint32_t)c->visibility)) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                  QW_PDF_LAYOUT_ERROR_INVALID_ENUM, "clusters", i,
                  "invalid cluster visibility");
        }
        if (!layout_writing_ok((uint32_t)c->writing_mode) ||
            !layout_direction_ok((uint32_t)c->direction)) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                  QW_PDF_LAYOUT_ERROR_INVALID_ENUM, "clusters", i,
                  "invalid cluster writing_mode/direction");
        }
        if (!layout_mapping_ok((uint32_t)c->mapping_source) ||
            !layout_confidence_ok((uint32_t)c->confidence)) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                  QW_PDF_LAYOUT_ERROR_INVALID_ENUM, "clusters", i,
                  "invalid cluster mapping_source/confidence");
        }
        if (!layout_mapping_pair_ok(c->unicode_count, c->mapping_source,
                                    c->confidence)) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_MAPPING,
                  "clusters", i,
                  "unicode/mapping_source/confidence disagree");
        }
        if (!layout_unicode_range_ok(data, c->unicode_offset,
                                     c->unicode_count)) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_RANGE,
                  "clusters", i, "cluster unicode range is out of bounds");
        }
        if (c->source_count == 0u && c->glyph_count == 0u) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_CLUSTER,
                  "clusters", i,
                  "cluster must own at least one source or glyph");
        }
        if (c->source_count == 0u && c->source_first != 0u) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_RANGE,
                  "clusters", i, "empty source range first must be 0");
        }
        if (c->glyph_count == 0u && c->glyph_first != 0u) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_RANGE,
                  "clusters", i, "empty glyph range first must be 0");
        }
        if (c->source_count > 0u &&
            (c->source_first == QW_PDF_LAYOUT_NO_INDEX ||
             c->source_count > data->source_count - c->source_first)) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_RANGE,
                  "clusters", i, "cluster source range is out of bounds");
        }
        if (c->glyph_count > 0u &&
            (c->glyph_first == QW_PDF_LAYOUT_NO_INDEX ||
             c->glyph_count > data->glyph_count - c->glyph_first)) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_RANGE,
                  "clusters", i, "cluster glyph range is out of bounds");
        }
        if (!layout_point_ok(&c->origin) ||
            !layout_unit_vector_ok(&c->baseline) ||
            !layout_vector_ok(&c->advance) ||
            !layout_quad_ok(&c->selection_quad) ||
            !layout_ink_bounds_ok(c->ink_flags, &c->ink_bounds)) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                  QW_PDF_LAYOUT_ERROR_INVALID_GEOMETRY, "clusters", i,
                  "cluster geometry is not finite/valid");
        }
        if (c->logical_index >= data->cluster_count ||
            c->paint_index >= data->cluster_count) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_RANGE,
                  "clusters", i,
                  "logical/paint index must be inside cluster_count");
        }
        if (logical[c->logical_index] != QW_PDF_LAYOUT_NO_INDEX ||
            paint[c->paint_index] != QW_PDF_LAYOUT_NO_INDEX) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_CLUSTER,
                  "clusters", i,
                  "logical_index and paint_index must be permutations");
        }
        logical[c->logical_index] = i;
        paint[c->paint_index] = i;
        for (k = 0u; k < c->source_count; ++k) {
            uint32_t s = c->source_first + k;
            if (source_owner[s] != -1) {
                LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                      QW_PDF_LAYOUT_ERROR_CLUSTER, "clusters", i,
                      "source %u is claimed by clusters %d and %u", s,
                      (int)source_owner[s], i);
            }
            source_owner[s] = (int32_t)i;
        }
        for (k = 0u; k < c->glyph_count; ++k) {
            uint32_t g = c->glyph_first + k;
            if (glyph_owner[g] != -1) {
                LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                      QW_PDF_LAYOUT_ERROR_CLUSTER, "clusters", i,
                      "glyph %u is claimed by clusters %d and %u", g,
                      (int)glyph_owner[g], i);
            }
            glyph_owner[g] = (int32_t)i;
        }
    }
    for (i = 0u; i < data->cluster_count; ++i) {
        if (logical[i] == QW_PDF_LAYOUT_NO_INDEX ||
            paint[i] == QW_PDF_LAYOUT_NO_INDEX) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_CLUSTER,
                  "clusters", QW_PDF_LAYOUT_NO_INDEX,
                  "logical/paint order is not a permutation");
        }
    }
    if (fill) {
        data->logical_order = logical;
        data->paint_order = paint;
        logical = NULL;
        paint = NULL;
    } else {
        if (data->logical_order == NULL || data->paint_order == NULL) {
            LFAIL(QW_STATUS_ERR_INTERNAL, QW_PDF_LAYOUT_ERROR_INTERNAL,
                  "layout", QW_PDF_LAYOUT_NO_INDEX,
                  "snapshot order tables are missing");
        }
        for (i = 0u; i < data->cluster_count; ++i) {
            if (data->logical_order[i] != logical[i] ||
                data->paint_order[i] != paint[i]) {
                LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                      QW_PDF_LAYOUT_ERROR_CLUSTER, "layout", i,
                      "snapshot order tables disagree with cluster indices");
            }
        }
    }

    /* 4. Sources: membership, ranges, content bytes, Unicode/mapping. */
    for (j = 0u; j < data->source_count; ++j) {
        QwPdfLayoutSourceChar *s = &data->sources[j];
        uint32_t owner = (uint32_t)source_owner[j];
        const QwPdfLayoutCluster *cluster;
        int bytes_match = 0;
        if (source_owner[j] < 0) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_CLUSTER,
                  "sources", j, "source is not claimed by any cluster");
        }
        if (s->id != j) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_RANGE,
                  "sources", j, "source id must equal array index");
        }
        if (s->cluster != QW_PDF_LAYOUT_NO_CLUSTER && s->cluster != owner) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_CLUSTER,
                  "sources", j, "source cluster disagrees with cluster ranges");
        }
        if (fill) {
            s->cluster = owner;
        } else if (s->cluster != owner) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_CLUSTER,
                  "sources", j, "source cluster is not assigned");
        }
        cluster = &data->clusters[owner];
        if (s->scope >= data->scope_count) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_RANGE,
                  "sources", j, "source scope is out of range");
        }
        if (s->font != QW_PDF_LAYOUT_NO_FONT && s->font >= data->font_count) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_RANGE,
                  "sources", j, "source font is out of range");
        }
        if (s->byte_length < 1u || s->byte_length > 4u || s->span == 0u ||
            s->span < s->byte_length) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_RANGE,
                  "sources", j, "byte_length/span invalid");
        }
        if (!layout_content_range_ok(data, s->scope, s->offset, s->span,
                                     s->byte_length, s->code_bytes,
                                     &bytes_match)) {
            LFAIL(QW_STATUS_ERR_FORMAT, QW_PDF_LAYOUT_ERROR_TRUNCATED_SOURCE,
                  "sources", j, "source byte range exceeds scope content");
        }
        if (!bytes_match) {
            LFAIL(QW_STATUS_ERR_FORMAT, QW_PDF_LAYOUT_ERROR_SOURCE_BYTES,
                  "sources", j,
                  "code_bytes disagree with literal content bytes");
        }
        if (s->code != layout_code_from_bytes(s->code_bytes, s->byte_length)) {
            LFAIL(QW_STATUS_ERR_FORMAT, QW_PDF_LAYOUT_ERROR_SOURCE_BYTES,
                  "sources", j, "code does not match code_bytes");
        }
        if ((s->flags & ~QW_PDF_LAYOUT_SOURCE_FLAG_KNOWN) != 0u) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                  QW_PDF_LAYOUT_ERROR_INVALID_FLAGS, "sources", j,
                  "unknown source flag bits");
        }
        if (!layout_mapping_ok((uint32_t)s->mapping_source) ||
            !layout_confidence_ok((uint32_t)s->confidence)) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                  QW_PDF_LAYOUT_ERROR_INVALID_ENUM, "sources", j,
                  "invalid source mapping_source/confidence");
        }
        if (!layout_mapping_pair_ok(s->unicode_count, s->mapping_source,
                                    s->confidence)) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_MAPPING,
                  "sources", j,
                  "unicode/mapping_source/confidence disagree");
        }
        if (!layout_unicode_range_ok(data, s->unicode_offset,
                                     s->unicode_count)) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_RANGE,
                  "sources", j, "source unicode range is out of bounds");
        }
        if (s->glyph_count == 0u) {
            if (s->glyph_first != 0u) {
                LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                      QW_PDF_LAYOUT_ERROR_RANGE, "sources", j,
                      "empty glyph range first must be 0");
            }
        } else {
            uint32_t k;
            if (s->glyph_first == QW_PDF_LAYOUT_NO_INDEX ||
                s->glyph_first < cluster->glyph_first ||
                s->glyph_count > cluster->glyph_count ||
                s->glyph_first - cluster->glyph_first >
                    cluster->glyph_count - s->glyph_count) {
                LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                      QW_PDF_LAYOUT_ERROR_CLUSTER, "sources", j,
                      "source glyph range is outside its cluster");
            }
            for (k = 0u; k < s->glyph_count; ++k) {
                uint32_t g = s->glyph_first + k;
                const QwPdfLayoutGlyph *glyph;
                if ((uint32_t)glyph_owner[g] != owner) {
                    LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                          QW_PDF_LAYOUT_ERROR_CLUSTER, "sources", j,
                          "source glyph range crosses clusters");
                }
                glyph = &data->glyphs[g];
                if (glyph->source_count == 0u ||
                    j < glyph->source_first ||
                    j - glyph->source_first >= glyph->source_count) {
                    LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                          QW_PDF_LAYOUT_ERROR_MAPPING, "sources", j,
                          "source->glyph mapping is not symmetric");
                }
                if (s->font != QW_PDF_LAYOUT_NO_FONT &&
                    glyph->font != s->font) {
                    LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                          QW_PDF_LAYOUT_ERROR_MAPPING, "sources", j,
                          "source font disagrees with glyph font");
                }
            }
        }
    }

    /* 5. Glyphs: membership, geometry, ranges, symmetric mapping. */
    for (j = 0u; j < data->glyph_count; ++j) {
        QwPdfLayoutGlyph *g = &data->glyphs[j];
        uint32_t owner = (uint32_t)glyph_owner[j];
        const QwPdfLayoutCluster *cluster;
        if (glyph_owner[j] < 0) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_CLUSTER,
                  "glyphs", j, "glyph is not claimed by any cluster");
        }
        if (g->id != j || g->paint_index != j) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_RANGE,
                  "glyphs", j,
                  "glyph id/paint_index must equal array index");
        }
        if (g->cluster != QW_PDF_LAYOUT_NO_CLUSTER && g->cluster != owner) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_CLUSTER,
                  "glyphs", j, "glyph cluster disagrees with cluster ranges");
        }
        if (fill) {
            g->cluster = owner;
        } else if (g->cluster != owner) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_CLUSTER,
                  "glyphs", j, "glyph cluster is not assigned");
        }
        cluster = &data->clusters[owner];
        if (g->font >= data->font_count) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_RANGE,
                  "glyphs", j, "glyph font is out of range");
        }
        if ((g->flags & ~QW_PDF_LAYOUT_GLYPH_FLAG_KNOWN) != 0u) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                  QW_PDF_LAYOUT_ERROR_INVALID_FLAGS, "glyphs", j,
                  "unknown glyph flag bits");
        }
        if (!layout_ink_flags_ok(g->ink_flags)) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                  QW_PDF_LAYOUT_ERROR_INVALID_FLAGS, "glyphs", j,
                  "invalid glyph ink flags");
        }
        if (!layout_mapping_ok((uint32_t)g->mapping_source) ||
            !layout_confidence_ok((uint32_t)g->confidence) ||
            !layout_visibility_output_ok((uint32_t)g->visibility) ||
            !layout_writing_ok((uint32_t)g->writing_mode) ||
            !layout_direction_ok((uint32_t)g->direction)) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                  QW_PDF_LAYOUT_ERROR_INVALID_ENUM, "glyphs", j,
                  "invalid glyph enum value");
        }
        if (!layout_matrix_ok(&g->matrix) || !layout_point_ok(&g->origin) ||
            !layout_unit_vector_ok(&g->baseline) ||
            !layout_vector_ok(&g->advance) ||
            !layout_quad_ok(&g->selection_quad) ||
            !layout_ink_bounds_ok(g->ink_flags, &g->ink_bounds)) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                  QW_PDF_LAYOUT_ERROR_INVALID_GEOMETRY, "glyphs", j,
                  "glyph geometry is not finite/valid");
        }
        if (!layout_mapping_pair_ok(g->unicode_count, g->mapping_source,
                                    g->confidence)) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_MAPPING,
                  "glyphs", j,
                  "unicode/mapping_source/confidence disagree");
        }
        if (!layout_unicode_range_ok(data, g->unicode_offset,
                                     g->unicode_count)) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_RANGE,
                  "glyphs", j, "glyph unicode range is out of bounds");
        }
        if (g->logical_index == QW_PDF_LAYOUT_NO_INDEX) {
            if (!fill) {
                LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                      QW_PDF_LAYOUT_ERROR_CLUSTER, "glyphs", j,
                      "glyph logical_index is not assigned");
            }
            g->logical_index = cluster->logical_index;
        } else if (g->logical_index != cluster->logical_index) {
            LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT, QW_PDF_LAYOUT_ERROR_CLUSTER,
                  "glyphs", j,
                  "glyph logical_index must equal its cluster's");
        }
        if (g->source_count == 0u) {
            if (g->source_first != 0u) {
                LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                      QW_PDF_LAYOUT_ERROR_RANGE, "glyphs", j,
                      "empty source range first must be 0");
            }
            if (g->byte_length > 4u) {
                LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                      QW_PDF_LAYOUT_ERROR_RANGE, "glyphs", j,
                      "synthetic glyph byte_length must be 0..4");
            }
            if (g->byte_length == 0u) {
                if (g->span != 0u || g->offset != 0u || g->code != 0u) {
                    LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                          QW_PDF_LAYOUT_ERROR_RANGE, "glyphs", j,
                          "byte-length-free synthetic glyph requires span/offset/code 0");
                }
                if (g->scope != QW_PDF_LAYOUT_NO_SCOPE &&
                    g->scope >= data->scope_count) {
                    LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                          QW_PDF_LAYOUT_ERROR_RANGE, "glyphs", j,
                          "synthetic glyph scope is out of range");
                }
            } else {
                int bytes_match = 0;
                if (!layout_content_range_ok(data, g->scope, g->offset,
                                             g->span, g->byte_length,
                                             g->code_bytes, &bytes_match)) {
                    LFAIL(QW_STATUS_ERR_FORMAT,
                          QW_PDF_LAYOUT_ERROR_TRUNCATED_SOURCE, "glyphs", j,
                          "synthetic glyph source range exceeds scope content");
                }
                if (!bytes_match) {
                    LFAIL(QW_STATUS_ERR_FORMAT,
                          QW_PDF_LAYOUT_ERROR_SOURCE_BYTES, "glyphs", j,
                          "synthetic glyph code_bytes disagree with content");
                }
                if (g->code != layout_code_from_bytes(g->code_bytes,
                                                      g->byte_length)) {
                    LFAIL(QW_STATUS_ERR_FORMAT,
                          QW_PDF_LAYOUT_ERROR_SOURCE_BYTES, "glyphs", j,
                          "synthetic glyph code does not match code_bytes");
                }
            }
        } else {
            const QwPdfLayoutSourceChar *first;
            uint32_t k;
            if (g->source_first == QW_PDF_LAYOUT_NO_INDEX ||
                g->source_first < cluster->source_first ||
                g->source_count > cluster->source_count ||
                g->source_first - cluster->source_first >
                    cluster->source_count - g->source_count) {
                LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                      QW_PDF_LAYOUT_ERROR_CLUSTER, "glyphs", j,
                      "glyph source range is outside its cluster");
            }
            first = &data->sources[g->source_first];
            if (g->scope != first->scope || g->offset != first->offset ||
                g->span != first->span ||
                g->byte_length != first->byte_length ||
                g->code != first->code || g->cid != first->cid ||
                !layout_bytes_match(g->code_bytes, first->code_bytes, 4u)) {
                LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                      QW_PDF_LAYOUT_ERROR_MAPPING, "glyphs", j,
                      "glyph source bytes/code/cid must match its first source");
            }
            for (k = 0u; k < g->source_count; ++k) {
                uint32_t s = g->source_first + k;
                const QwPdfLayoutSourceChar *source;
                if ((uint32_t)source_owner[s] != owner) {
                    LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                          QW_PDF_LAYOUT_ERROR_CLUSTER, "glyphs", j,
                          "glyph source range crosses clusters");
                }
                source = &data->sources[s];
                if (source->glyph_count == 0u ||
                    j < source->glyph_first ||
                    j - source->glyph_first >= source->glyph_count) {
                    LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                          QW_PDF_LAYOUT_ERROR_MAPPING, "glyphs", j,
                          "glyph->source mapping is not symmetric");
                }
                if (source->font != QW_PDF_LAYOUT_NO_FONT &&
                    source->font != g->font) {
                    LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                          QW_PDF_LAYOUT_ERROR_MAPPING, "glyphs", j,
                          "glyph font disagrees with source font");
                }
            }
        }
    }

    /* 6. Cluster aggregates and paint-order consistency. */
    {
        uint32_t last_glyph_first = 0u;
        int have_painted = 0;
        for (i = 0u; i < data->cluster_count; ++i) {
            QwPdfLayoutCluster *c = &data->clusters[data->paint_order[i]];
            if (c->glyph_count == 0u) {
                if (c->visibility == QW_PDF_LAYOUT_VISIBILITY_UNSPECIFIED) {
                    LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                          QW_PDF_LAYOUT_ERROR_CLUSTER, "clusters", c->id,
                          "glyphless cluster needs an explicit visibility");
                }
                if (c->visibility == QW_PDF_LAYOUT_VISIBILITY_VISIBLE) {
                    LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                          QW_PDF_LAYOUT_ERROR_CLUSTER, "clusters", c->id,
                          "glyphless cluster cannot be VISIBLE");
                }
            } else {
                uint32_t computed =
                    layout_aggregate_visibility(data, c->glyph_first,
                                                c->glyph_count);
                const QwPdfLayoutGlyph *first_glyph =
                    &data->glyphs[c->glyph_first];
                double sum_x = 0.0;
                double sum_y = 0.0;
                uint32_t k;
                if (c->visibility == QW_PDF_LAYOUT_VISIBILITY_UNSPECIFIED) {
                    if (!fill) {
                        LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                              QW_PDF_LAYOUT_ERROR_CLUSTER, "clusters", c->id,
                              "snapshot cluster has no resolved visibility");
                    }
                    c->visibility = computed;
                } else if (c->visibility != computed) {
                    LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                          QW_PDF_LAYOUT_ERROR_CLUSTER, "clusters", c->id,
                          "cluster visibility must aggregate its glyphs");
                }
                if (!layout_point_near(&c->origin, &first_glyph->origin,
                                       QW_PDF_LAYOUT_AGGREGATE_EPSILON) ||
                    !layout_vector_near(&c->baseline, &first_glyph->baseline,
                                        QW_PDF_LAYOUT_AGGREGATE_EPSILON)) {
                    LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                          QW_PDF_LAYOUT_ERROR_CLUSTER, "clusters", c->id,
                          "cluster origin/baseline must match its first glyph");
                }
                if (c->writing_mode != first_glyph->writing_mode ||
                    c->direction != first_glyph->direction) {
                    LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                          QW_PDF_LAYOUT_ERROR_CLUSTER, "clusters", c->id,
                          "cluster writing_mode/direction must match its glyphs");
                }
                for (k = 0u; k < c->glyph_count; ++k) {
                    const QwPdfLayoutGlyph *g =
                        &data->glyphs[c->glyph_first + k];
                    sum_x += g->advance.dx;
                    sum_y += g->advance.dy;
                }
                if (!layout_near(c->advance.dx, sum_x,
                                 QW_PDF_LAYOUT_AGGREGATE_EPSILON) ||
                    !layout_near(c->advance.dy, sum_y,
                                 QW_PDF_LAYOUT_AGGREGATE_EPSILON)) {
                    LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                          QW_PDF_LAYOUT_ERROR_CLUSTER, "clusters", c->id,
                          "cluster advance must equal the sum of glyph advances");
                }
                if (have_painted && c->glyph_first <= last_glyph_first) {
                    LFAIL(QW_STATUS_ERR_INVALID_ARGUMENT,
                          QW_PDF_LAYOUT_ERROR_CLUSTER, "clusters", c->id,
                          "paint order must follow glyph paint order");
                }
                last_glyph_first = c->glyph_first;
                have_painted = 1;
            }
        }
    }

    rc = QW_STATUS_OK;
    if (error != NULL) {
        qw_error_clear(error);
    }

done:
    free(source_owner);
    free(glyph_owner);
    free(logical);
    free(paint);
    return rc;
#undef LFAIL
}
