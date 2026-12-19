/* Builder append operations for the K1 layout model. */
#include "pdf_layout_internal.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int layout_builder_copy_string(QwPdfLayoutBuilder *builder,
                                      const char *text, uint32_t *out_offset,
                                      uint32_t *out_length) {
    uint64_t length;
    uint64_t needed;
    if (text == NULL) {
        *out_offset = 0u;
        *out_length = 0u;
        return 1;
    }
    length = (uint64_t)strlen(text);
    if (length == 0u) {
        *out_offset = 0u;
        *out_length = 0u;
        return 1;
    }
    if (length > (uint64_t)UINT32_MAX - 2u) {
        return 0;
    }
    needed = (uint64_t)builder->data.string_size + length + 1u;
    if (needed > builder->data.limits.max_string_bytes ||
        needed > (uint64_t)UINT32_MAX) {
        return 0;
    }
    if (!layout_grow_bytes((uint8_t **)&builder->data.strings,
                           (uint64_t *)&builder->data.string_capacity, needed,
                           1u)) {
        return 0;
    }
    if (length > 0u) {
        memcpy(builder->data.strings + builder->data.string_size, text,
               (size_t)length);
    }
    builder->data.strings[builder->data.string_size + (uint32_t)length] = '\0';
    *out_offset = builder->data.string_size;
    *out_length = (uint32_t)length;
    builder->data.string_size = (uint32_t)needed;
    return 1;
}

static int layout_builder_append_content(QwPdfLayoutBuilder *builder,
                                         const uint8_t *content,
                                         uint64_t size, uint64_t *out_offset) {
    uint64_t needed;
    *out_offset = builder->data.content_size;
    if (size == 0u) {
        return 1;
    }
    if (content == NULL) {
        return -1;
    }
    if (size > builder->data.limits.max_content_bytes ||
        builder->data.content_size >
            builder->data.limits.max_content_bytes - size) {
        return 0;
    }
    needed = builder->data.content_size + size;
    if (needed > (uint64_t)SIZE_MAX) {
        return 0;
    }
    if (!layout_grow_bytes(&builder->data.content,
                           &builder->data.content_capacity, needed, 1u)) {
        return 0;
    }
    memcpy(builder->data.content + builder->data.content_size, content,
           (size_t)size);
    builder->data.content_size = needed;
    return 1;
}

/* Returns 1 ok, 0 limit/oom (caller distinguishes by limit check first),
 * -1 invalid scalar. */
static int layout_builder_copy_unicode(QwPdfLayoutBuilder *builder,
                                       const uint32_t *values,
                                       uint32_t count, uint32_t *out_offset,
                                       uint32_t *out_count) {
    uint32_t old_count;
    uint32_t i;
    if (count == 0u) {
        *out_offset = 0u;
        *out_count = 0u;
        return 1;
    }
    if (values == NULL) {
        return -1;
    }
    for (i = 0u; i < count; ++i) {
        if (!layout_scalar_ok(values[i])) {
            return -1;
        }
    }
    if (count > builder->data.limits.max_unicode ||
        builder->data.unicode_count >
            builder->data.limits.max_unicode - count) {
        return 0;
    }
    old_count = builder->data.unicode_count;
    if (!layout_grow_array((void **)&builder->data.unicode,
                           &builder->data.unicode_capacity,
                           old_count + count, sizeof(uint32_t))) {
        return 0;
    }
    memcpy(builder->data.unicode + old_count, values,
           (size_t)count * sizeof(uint32_t));
    builder->data.unicode_count = old_count + count;
    *out_offset = old_count;
    *out_count = count;
    return 1;
}

/* ---- Builder guard / failure helpers ------------------------------------- */

QwStatus layout_builder_guard(QwPdfLayoutBuilder *builder,
                                     QwError *error) {
    if (builder == NULL || builder->magic != QW_PDF_LAYOUT_BUILDER_MAGIC) {
        layout_set_error(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                         QW_PDF_LAYOUT_ERROR_INVALID_HANDLE, "builder",
                         QW_PDF_LAYOUT_NO_INDEX,
                         "builder handle is NULL or invalid");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (builder->state == QW_PDF_LAYOUT_BUILDER_FAILED) {
        if (error != NULL) {
            *error = builder->latched;
        }
        return builder->latched.status;
    }
    if (builder->state != QW_PDF_LAYOUT_BUILDER_ACTIVE) {
        layout_set_error(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                         QW_PDF_LAYOUT_ERROR_BUILDER_STATE, "builder",
                         QW_PDF_LAYOUT_NO_INDEX,
                         "builder has already been finished");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (error != NULL) {
        qw_error_clear(error);
    }
    return QW_STATUS_OK;
}

QwStatus layout_builder_fail(QwPdfLayoutBuilder *builder,
                                    QwError *error, QwStatus status,
                                    const char *code, const char *where,
                                    uint32_t index, const char *format, ...) {
    char message[QW_ERROR_MESSAGE_SIZE];
    va_list args;
    va_start(args, format);
    (void)vsnprintf(message, sizeof(message), format, args);
    va_end(args);
    message[sizeof(message) - 1u] = '\0';
    layout_set_error(&builder->latched, status, code, where, index, "%s",
                     message);
    if (error != NULL) {
        *error = builder->latched;
    }
    builder->state = QW_PDF_LAYOUT_BUILDER_FAILED;
    return status;
}

QwStatus qw_pdf_layout_builder_add_scope(QwPdfLayoutBuilder *builder,
                                         const QwPdfLayoutScopeDesc *desc,
                                         uint32_t *out_id, QwError *error) {
    QwPdfLayoutScope scope;
    uint32_t id;
    uint32_t depth;
    uint32_t parent;
    uint32_t name_offset = 0u;
    uint32_t name_length = 0u;
    uint64_t content_offset = 0u;
    int copied;
    QwStatus guard = layout_builder_guard(builder, error);
    if (guard != QW_STATUS_OK) {
        return guard;
    }
    if (desc == NULL) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_INVALID_ARGUMENT,
                                   QW_PDF_LAYOUT_ERROR_INVALID_ARGUMENT,
                                   "scopes", QW_PDF_LAYOUT_NO_INDEX,
                                   "scope descriptor is NULL");
    }
    if (desc->flags != 0u || desc->reserved != 0u) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_INVALID_ARGUMENT,
                                   QW_PDF_LAYOUT_ERROR_INVALID_FLAGS, "scopes",
                                   QW_PDF_LAYOUT_NO_INDEX,
                                   "scope flags/reserved must be 0");
    }
    if (!layout_scope_kind_ok((uint32_t)desc->kind)) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_INVALID_ARGUMENT,
                                   QW_PDF_LAYOUT_ERROR_INVALID_ENUM, "scopes",
                                   QW_PDF_LAYOUT_NO_INDEX,
                                   "invalid scope kind %d", (int)desc->kind);
    }
    if (desc->object_number < 0 || desc->generation < 0) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_INVALID_ARGUMENT,
                                   QW_PDF_LAYOUT_ERROR_RANGE, "scopes",
                                   QW_PDF_LAYOUT_NO_INDEX,
                                   "object_number/generation must be >= 0");
    }
    if (!layout_matrix_ok(&desc->form_matrix)) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_INVALID_ARGUMENT,
                                   QW_PDF_LAYOUT_ERROR_INVALID_GEOMETRY,
                                   "scopes", QW_PDF_LAYOUT_NO_INDEX,
                                   "form_matrix must be finite");
    }
    if (builder->data.scope_count >= builder->data.limits.max_scopes) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_RESOURCE_LIMIT,
                                   QW_PDF_LAYOUT_ERROR_LIMIT, "scopes",
                                   builder->data.scope_count,
                                   "scope limit %u exceeded",
                                   builder->data.limits.max_scopes);
    }
    id = builder->data.scope_count;
    parent = desc->parent;
    if (id == 0u) {
        if (parent != QW_PDF_LAYOUT_NO_SCOPE) {
            return layout_builder_fail(builder, error,
                                       QW_STATUS_ERR_INVALID_ARGUMENT,
                                       QW_PDF_LAYOUT_ERROR_RANGE, "scopes", id,
                                       "root scope parent must be NO_SCOPE");
        }
        if (desc->kind != QW_PDF_LAYOUT_SCOPE_PAGE_CONTENT) {
            return layout_builder_fail(builder, error,
                                       QW_STATUS_ERR_INVALID_ARGUMENT,
                                       QW_PDF_LAYOUT_ERROR_INVALID_ENUM,
                                       "scopes", id,
                                       "root scope must be PAGE_CONTENT");
        }
        depth = 0u;
    } else {
        if (parent == QW_PDF_LAYOUT_NO_SCOPE ||
            parent >= builder->data.scope_count) {
            return layout_builder_fail(builder, error,
                                       QW_STATUS_ERR_INVALID_ARGUMENT,
                                       QW_PDF_LAYOUT_ERROR_RANGE, "scopes", id,
                                       "parent must be an earlier scope id");
        }
        if (desc->kind == QW_PDF_LAYOUT_SCOPE_PAGE_CONTENT) {
            return layout_builder_fail(builder, error,
                                       QW_STATUS_ERR_INVALID_ARGUMENT,
                                       QW_PDF_LAYOUT_ERROR_INVALID_ENUM,
                                       "scopes", id,
                                       "only the root scope may be PAGE_CONTENT");
        }
        depth = builder->data.scopes[parent].depth + 1u;
        if (depth > builder->data.limits.max_form_depth) {
            return layout_builder_fail(builder, error,
                                       QW_STATUS_ERR_RESOURCE_LIMIT,
                                       QW_PDF_LAYOUT_ERROR_LIMIT, "scopes", id,
                                       "form depth %u exceeds limit %u", depth,
                                       builder->data.limits.max_form_depth);
        }
    }
    if ((desc->content_size > 0u && desc->content == NULL) ||
        desc->content_size > builder->data.limits.max_content_bytes ||
        builder->data.content_size >
            builder->data.limits.max_content_bytes - desc->content_size) {
        QwStatus st = desc->content_size > 0u && desc->content == NULL
                          ? QW_STATUS_ERR_INVALID_ARGUMENT
                          : QW_STATUS_ERR_RESOURCE_LIMIT;
        return layout_builder_fail(builder, error, st,
                                   st == QW_STATUS_ERR_INVALID_ARGUMENT
                                       ? QW_PDF_LAYOUT_ERROR_INVALID_ARGUMENT
                                       : QW_PDF_LAYOUT_ERROR_LIMIT,
                                   "scopes", id,
                                   st == QW_STATUS_ERR_INVALID_ARGUMENT
                                       ? "scope content is NULL with size > 0"
                                       : "content byte limit exceeded");
    }
    /* Copy name first; a failure leaves the builder failed and unchanged. */
    if (!layout_builder_copy_string(builder, desc->name, &name_offset,
                                    &name_length)) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_RESOURCE_LIMIT,
                                   QW_PDF_LAYOUT_ERROR_LIMIT, "scopes", id,
                                   "string byte limit exceeded or out of memory");
    }
    copied = layout_builder_append_content(builder, desc->content,
                                           desc->content_size, &content_offset);
    if (copied != 1) {
        return layout_builder_fail(builder, error,
                                   copied < 0 ? QW_STATUS_ERR_INVALID_ARGUMENT
                                              : QW_STATUS_ERR_RESOURCE_LIMIT,
                                   copied < 0
                                       ? QW_PDF_LAYOUT_ERROR_INVALID_ARGUMENT
                                       : QW_PDF_LAYOUT_ERROR_LIMIT,
                                   "scopes", id,
                                   copied < 0
                                       ? "scope content is NULL with size > 0"
                                       : "content byte limit exceeded or out of memory");
    }
    if (!layout_grow_array((void **)&builder->data.scopes,
                           &builder->data.scope_capacity,
                           builder->data.scope_count + 1u,
                           sizeof(QwPdfLayoutScope))) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_OUT_OF_MEMORY,
                                   QW_PDF_LAYOUT_ERROR_OUT_OF_MEMORY, "scopes",
                                   id, "cannot grow scope table");
    }
    memset(&scope, 0, sizeof(scope));
    scope.id = id;
    scope.parent = parent;
    scope.kind = desc->kind;
    scope.depth = depth;
    scope.object_number = desc->object_number;
    scope.generation = desc->generation;
    scope.name_offset = name_offset;
    scope.name_length = name_length;
    scope.flags = 0u;
    scope.reserved = 0u;
    scope.form_matrix = desc->form_matrix;
    scope.content_offset = content_offset;
    scope.content_size = desc->content_size;
    builder->data.scopes[builder->data.scope_count++] = scope;
    if (out_id != NULL) {
        *out_id = id;
    }
    return QW_STATUS_OK;
}

QwStatus qw_pdf_layout_builder_add_font(QwPdfLayoutBuilder *builder,
                                        const QwPdfLayoutFontDesc *desc,
                                        uint32_t *out_id, QwError *error) {
    QwPdfLayoutFont font;
    uint32_t id;
    QwStatus guard = layout_builder_guard(builder, error);
    if (guard != QW_STATUS_OK) {
        return guard;
    }
    if (desc == NULL) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_INVALID_ARGUMENT,
                                   QW_PDF_LAYOUT_ERROR_INVALID_ARGUMENT,
                                   "fonts", QW_PDF_LAYOUT_NO_INDEX,
                                   "font descriptor is NULL");
    }
    if (desc->reserved != 0u) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_INVALID_ARGUMENT,
                                   QW_PDF_LAYOUT_ERROR_INVALID_FLAGS, "fonts",
                                   QW_PDF_LAYOUT_NO_INDEX,
                                   "font reserved must be 0");
    }
    if (!layout_font_kind_ok((uint32_t)desc->kind) ||
        !layout_embedding_ok((uint32_t)desc->embedding) ||
        !layout_source_ok((uint32_t)desc->source)) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_INVALID_ARGUMENT,
                                   QW_PDF_LAYOUT_ERROR_INVALID_ENUM, "fonts",
                                   QW_PDF_LAYOUT_NO_INDEX,
                                   "invalid font kind/embedding/source");
    }
    if ((desc->flags & ~QW_PDF_LAYOUT_FONT_FLAG_KNOWN) != 0u) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_INVALID_ARGUMENT,
                                   QW_PDF_LAYOUT_ERROR_INVALID_FLAGS, "fonts",
                                   QW_PDF_LAYOUT_NO_INDEX,
                                   "unknown font flag bits");
    }
    if (builder->data.font_count >= builder->data.limits.max_fonts) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_RESOURCE_LIMIT,
                                   QW_PDF_LAYOUT_ERROR_LIMIT, "fonts",
                                   builder->data.font_count,
                                   "font limit %u exceeded",
                                   builder->data.limits.max_fonts);
    }
    id = builder->data.font_count;
    memset(&font, 0, sizeof(font));
    font.id = id;
    font.kind = desc->kind;
    font.embedding = desc->embedding;
    font.source = desc->source;
    font.units_per_em = desc->units_per_em;
    font.flags = desc->flags;
    if (!layout_builder_copy_string(builder, desc->resource_name,
                                    &font.resource_name_offset,
                                    &font.resource_name_length) ||
        !layout_builder_copy_string(builder, desc->base_name,
                                    &font.base_name_offset,
                                    &font.base_name_length) ||
        !layout_builder_copy_string(builder, desc->family_name,
                                    &font.family_name_offset,
                                    &font.family_name_length)) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_RESOURCE_LIMIT,
                                   QW_PDF_LAYOUT_ERROR_LIMIT, "fonts", id,
                                   "string byte limit exceeded or out of memory");
    }
    if (!layout_grow_array((void **)&builder->data.fonts,
                           &builder->data.font_capacity,
                           builder->data.font_count + 1u,
                           sizeof(QwPdfLayoutFont))) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_OUT_OF_MEMORY,
                                   QW_PDF_LAYOUT_ERROR_OUT_OF_MEMORY, "fonts",
                                   id, "cannot grow font table");
    }
    builder->data.fonts[builder->data.font_count++] = font;
    if (out_id != NULL) {
        *out_id = id;
    }
    return QW_STATUS_OK;
}

QwStatus qw_pdf_layout_builder_add_source(QwPdfLayoutBuilder *builder,
                                          const QwPdfLayoutSourceDesc *desc,
                                          uint32_t *out_id, QwError *error) {
    const QwPdfLayoutScope *scope;
    QwPdfLayoutSourceChar record;
    uint32_t id;
    uint32_t unicode_offset = 0u;
    uint32_t unicode_count = 0u;
    int unicode_result;
    const uint8_t *raw;
    QwStatus guard = layout_builder_guard(builder, error);
    if (guard != QW_STATUS_OK) {
        return guard;
    }
    if (desc == NULL) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_INVALID_ARGUMENT,
                                   QW_PDF_LAYOUT_ERROR_INVALID_ARGUMENT,
                                   "sources", QW_PDF_LAYOUT_NO_INDEX,
                                   "source descriptor is NULL");
    }
    if ((desc->flags & ~QW_PDF_LAYOUT_SOURCE_FLAG_KNOWN) != 0u) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_INVALID_ARGUMENT,
                                   QW_PDF_LAYOUT_ERROR_INVALID_FLAGS, "sources",
                                   QW_PDF_LAYOUT_NO_INDEX,
                                   "unknown source flag bits");
    }
    if (!layout_mapping_ok((uint32_t)desc->mapping_source) ||
        !layout_confidence_ok((uint32_t)desc->confidence)) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_INVALID_ARGUMENT,
                                   QW_PDF_LAYOUT_ERROR_INVALID_ENUM, "sources",
                                   QW_PDF_LAYOUT_NO_INDEX,
                                   "invalid mapping_source/confidence");
    }
    if (desc->scope >= builder->data.scope_count) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_INVALID_ARGUMENT,
                                   QW_PDF_LAYOUT_ERROR_RANGE, "sources",
                                   QW_PDF_LAYOUT_NO_INDEX,
                                   "source scope %u is out of range",
                                   desc->scope);
    }
    if (desc->font != QW_PDF_LAYOUT_NO_FONT &&
        desc->font >= builder->data.font_count) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_INVALID_ARGUMENT,
                                   QW_PDF_LAYOUT_ERROR_RANGE, "sources",
                                   QW_PDF_LAYOUT_NO_INDEX,
                                   "source font %u is out of range",
                                   desc->font);
    }
    scope = &builder->data.scopes[desc->scope];
    if (desc->byte_length < 1u || desc->byte_length > 4u) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_INVALID_ARGUMENT,
                                   QW_PDF_LAYOUT_ERROR_RANGE, "sources",
                                   QW_PDF_LAYOUT_NO_INDEX,
                                   "byte_length must be 1..4");
    }
    if (desc->span < desc->byte_length || desc->span == 0u) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_INVALID_ARGUMENT,
                                   QW_PDF_LAYOUT_ERROR_RANGE, "sources",
                                   QW_PDF_LAYOUT_NO_INDEX,
                                   "span must be >= byte_length and >= 1");
    }
    if (desc->offset > scope->content_size ||
        desc->span > scope->content_size - desc->offset) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_FORMAT,
                                   QW_PDF_LAYOUT_ERROR_TRUNCATED_SOURCE,
                                   "sources", builder->data.source_count,
                                   "source range exceeds decoded content of scope %u",
                                   desc->scope);
    }
    if (!layout_mapping_pair_ok(desc->unicode_count, desc->mapping_source,
                                desc->confidence)) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_INVALID_ARGUMENT,
                                   QW_PDF_LAYOUT_ERROR_MAPPING, "sources",
                                   builder->data.source_count,
                                   "unicode/mapping_source/confidence disagree");
    }
    if (builder->data.source_count >= builder->data.limits.max_sources) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_RESOURCE_LIMIT,
                                   QW_PDF_LAYOUT_ERROR_LIMIT, "sources",
                                   builder->data.source_count,
                                   "source limit %u exceeded",
                                   builder->data.limits.max_sources);
    }
    id = builder->data.source_count;
    raw = builder->data.content + scope->content_offset + desc->offset;
    if (desc->span == desc->byte_length &&
        !layout_bytes_match(raw, desc->code_bytes, desc->byte_length)) {
        return layout_builder_fail(builder, error, QW_STATUS_ERR_FORMAT,
                                   QW_PDF_LAYOUT_ERROR_SOURCE_BYTES, "sources",
                                   id,
                                   "code_bytes differ from content bytes for literal span");
    }
    /* Copy Unicode before recording the row; a failure leaves counts intact. */
    unicode_result = layout_builder_copy_unicode(
        builder, desc->unicode, desc->unicode_count, &unicode_offset,
        &unicode_count);
    if (unicode_result != 1) {
        QwStatus st = unicode_result < 0 ? QW_STATUS_ERR_FORMAT
                                         : QW_STATUS_ERR_RESOURCE_LIMIT;
        return layout_builder_fail(
            builder, error, st,
            unicode_result < 0 ? QW_PDF_LAYOUT_ERROR_INVALID_UNICODE
                               : QW_PDF_LAYOUT_ERROR_LIMIT,
            "sources", id,
            unicode_result < 0 ? "invalid Unicode scalar in source"
                               : "unicode limit exceeded or out of memory");
    }
    if (!layout_grow_array((void **)&builder->data.sources,
                           &builder->data.source_capacity,
                           builder->data.source_count + 1u,
                           sizeof(QwPdfLayoutSourceChar))) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_OUT_OF_MEMORY,
                                   QW_PDF_LAYOUT_ERROR_OUT_OF_MEMORY, "sources",
                                   id, "cannot grow source table");
    }
    memset(&record, 0, sizeof(record));
    record.offset = desc->offset;
    record.id = id;
    record.scope = desc->scope;
    record.font = desc->font;
    record.code = layout_code_from_bytes(desc->code_bytes, desc->byte_length);
    record.cid = desc->cid;
    record.cluster = desc->cluster;
    record.glyph_first = desc->glyph_count == 0u ? 0u : desc->glyph_first;
    record.glyph_count = desc->glyph_count;
    record.unicode_offset = unicode_offset;
    record.unicode_count = unicode_count;
    record.flags = desc->flags;
    record.span = desc->span;
    record.mapping_source = desc->mapping_source;
    record.confidence = desc->confidence;
    memcpy(record.code_bytes, desc->code_bytes, 4u);
    record.byte_length = (uint8_t)desc->byte_length;
    builder->data.sources[builder->data.source_count++] = record;
    if (out_id != NULL) {
        *out_id = id;
    }
    return QW_STATUS_OK;
}

QwStatus qw_pdf_layout_builder_add_glyph(QwPdfLayoutBuilder *builder,
                                         const QwPdfLayoutGlyphDesc *desc,
                                         uint32_t *out_id, QwError *error) {
    QwPdfLayoutGlyph record;
    uint32_t id;
    uint32_t unicode_offset = 0u;
    uint32_t unicode_count = 0u;
    uint32_t source_first;
    uint32_t source_count;
    uint32_t byte_length;
    const uint8_t *code_bytes;
    int unicode_result;
    QwStatus guard = layout_builder_guard(builder, error);
    if (guard != QW_STATUS_OK) {
        return guard;
    }
    if (desc == NULL) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_INVALID_ARGUMENT,
                                   QW_PDF_LAYOUT_ERROR_INVALID_ARGUMENT,
                                   "glyphs", QW_PDF_LAYOUT_NO_INDEX,
                                   "glyph descriptor is NULL");
    }
    if (desc->reserved != 0u) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_INVALID_ARGUMENT,
                                   QW_PDF_LAYOUT_ERROR_INVALID_FLAGS, "glyphs",
                                   QW_PDF_LAYOUT_NO_INDEX,
                                   "glyph reserved must be 0");
    }
    if ((desc->flags & ~QW_PDF_LAYOUT_GLYPH_FLAG_KNOWN) != 0u) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_INVALID_ARGUMENT,
                                   QW_PDF_LAYOUT_ERROR_INVALID_FLAGS, "glyphs",
                                   QW_PDF_LAYOUT_NO_INDEX,
                                   "unknown glyph flag bits");
    }
    if (!layout_ink_flags_ok(desc->ink_flags)) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_INVALID_ARGUMENT,
                                   QW_PDF_LAYOUT_ERROR_INVALID_FLAGS, "glyphs",
                                   QW_PDF_LAYOUT_NO_INDEX,
                                   "invalid ink flags");
    }
    if (!layout_mapping_ok((uint32_t)desc->mapping_source) ||
        !layout_confidence_ok((uint32_t)desc->confidence) ||
        !layout_visibility_output_ok((uint32_t)desc->visibility) ||
        !layout_writing_ok((uint32_t)desc->writing_mode) ||
        !layout_direction_ok((uint32_t)desc->direction)) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_INVALID_ARGUMENT,
                                   QW_PDF_LAYOUT_ERROR_INVALID_ENUM, "glyphs",
                                   QW_PDF_LAYOUT_NO_INDEX,
                                   "invalid glyph enum value");
    }
    if (desc->font >= builder->data.font_count) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_INVALID_ARGUMENT,
                                   QW_PDF_LAYOUT_ERROR_RANGE, "glyphs",
                                   builder->data.glyph_count,
                                   "glyph font %u is out of range",
                                   desc->font);
    }
    if (!layout_matrix_ok(&desc->matrix) || !layout_point_ok(&desc->origin) ||
        !layout_unit_vector_ok(&desc->baseline) ||
        !layout_vector_ok(&desc->advance) ||
        !layout_quad_ok(&desc->selection_quad) ||
        !layout_ink_bounds_ok(desc->ink_flags, &desc->ink_bounds)) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_INVALID_ARGUMENT,
                                   QW_PDF_LAYOUT_ERROR_INVALID_GEOMETRY,
                                   "glyphs", builder->data.glyph_count,
                                   "glyph geometry is not finite/valid");
    }
    if (!layout_mapping_pair_ok(desc->unicode_count, desc->mapping_source,
                                desc->confidence)) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_INVALID_ARGUMENT,
                                   QW_PDF_LAYOUT_ERROR_MAPPING, "glyphs",
                                   builder->data.glyph_count,
                                   "unicode/mapping_source/confidence disagree");
    }
    if (builder->data.glyph_count >= builder->data.limits.max_glyphs) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_RESOURCE_LIMIT,
                                   QW_PDF_LAYOUT_ERROR_LIMIT, "glyphs",
                                   builder->data.glyph_count,
                                   "glyph limit %u exceeded",
                                   builder->data.limits.max_glyphs);
    }
    id = builder->data.glyph_count;
    if (desc->paint_index != QW_PDF_LAYOUT_NO_INDEX &&
        desc->paint_index != id) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_INVALID_ARGUMENT,
                                   QW_PDF_LAYOUT_ERROR_RANGE, "glyphs", id,
                                   "glyph paint_index must equal array index");
    }
    source_first = desc->source_count == 0u ? 0u : desc->source_first;
    source_count = desc->source_count;
    if (source_count > 0u) {
        const QwPdfLayoutSourceChar *first;
        if (source_first == QW_PDF_LAYOUT_NO_INDEX ||
            source_first > builder->data.source_count ||
            source_count > builder->data.source_count - source_first) {
            return layout_builder_fail(builder, error,
                                       QW_STATUS_ERR_INVALID_ARGUMENT,
                                       QW_PDF_LAYOUT_ERROR_RANGE, "glyphs", id,
                                       "glyph source range is out of bounds");
        }
        first = &builder->data.sources[source_first];
        if (first->font != QW_PDF_LAYOUT_NO_FONT &&
            first->font != desc->font) {
            return layout_builder_fail(builder, error,
                                       QW_STATUS_ERR_INVALID_ARGUMENT,
                                       QW_PDF_LAYOUT_ERROR_MAPPING, "glyphs",
                                       id, "glyph font disagrees with its source");
        }
        if (first->cluster != QW_PDF_LAYOUT_NO_CLUSTER &&
            desc->cluster != QW_PDF_LAYOUT_NO_CLUSTER &&
            first->cluster != desc->cluster) {
            return layout_builder_fail(builder, error,
                                       QW_STATUS_ERR_INVALID_ARGUMENT,
                                       QW_PDF_LAYOUT_ERROR_CLUSTER, "glyphs",
                                       id,
                                       "glyph cluster disagrees with its source");
        }
        if (desc->scope != 0u || desc->offset != 0u || desc->span != 0u ||
            desc->byte_length != 0u) {
            return layout_builder_fail(
                builder, error, QW_STATUS_ERR_INVALID_ARGUMENT,
                QW_PDF_LAYOUT_ERROR_INVALID_ARGUMENT, "glyphs", id,
                "glyph source bytes are derived from its first source when source_count > 0");
        }
        byte_length = first->byte_length;
        code_bytes = first->code_bytes;
    } else {
        byte_length = desc->byte_length;
        code_bytes = desc->code_bytes;
        if (byte_length > 4u) {
            return layout_builder_fail(builder, error,
                                       QW_STATUS_ERR_INVALID_ARGUMENT,
                                       QW_PDF_LAYOUT_ERROR_RANGE, "glyphs", id,
                                       "synthetic glyph byte_length must be 0..4");
        }
        if (byte_length == 0u) {
            if (desc->span != 0u || desc->offset != 0u) {
                return layout_builder_fail(
                    builder, error, QW_STATUS_ERR_INVALID_ARGUMENT,
                    QW_PDF_LAYOUT_ERROR_RANGE, "glyphs", id,
                    "byte-length-free synthetic glyph requires span/offset 0");
            }
            if (desc->scope != QW_PDF_LAYOUT_NO_SCOPE &&
                desc->scope >= builder->data.scope_count) {
                return layout_builder_fail(builder, error,
                                           QW_STATUS_ERR_INVALID_ARGUMENT,
                                           QW_PDF_LAYOUT_ERROR_RANGE, "glyphs",
                                           id, "synthetic glyph scope is out of range");
            }
        } else {
            const QwPdfLayoutScope *scope;
            const uint8_t *raw;
            if (desc->scope >= builder->data.scope_count) {
                return layout_builder_fail(builder, error,
                                           QW_STATUS_ERR_INVALID_ARGUMENT,
                                           QW_PDF_LAYOUT_ERROR_RANGE, "glyphs",
                                           id, "glyph scope is out of range");
            }
            scope = &builder->data.scopes[desc->scope];
            if (desc->span < byte_length || desc->span == 0u ||
                desc->offset > scope->content_size ||
                desc->span > scope->content_size - desc->offset) {
                return layout_builder_fail(
                    builder, error, QW_STATUS_ERR_FORMAT,
                    QW_PDF_LAYOUT_ERROR_TRUNCATED_SOURCE, "glyphs", id,
                    "synthetic glyph source range exceeds scope content");
            }
            raw = builder->data.content + scope->content_offset + desc->offset;
            if (desc->span == byte_length &&
                !layout_bytes_match(raw, code_bytes, byte_length)) {
                return layout_builder_fail(
                    builder, error, QW_STATUS_ERR_FORMAT,
                    QW_PDF_LAYOUT_ERROR_SOURCE_BYTES, "glyphs", id,
                    "synthetic glyph code_bytes differ from content bytes");
            }
        }
    }
    unicode_result = layout_builder_copy_unicode(
        builder, desc->unicode, desc->unicode_count, &unicode_offset,
        &unicode_count);
    if (unicode_result != 1) {
        QwStatus st = unicode_result < 0 ? QW_STATUS_ERR_FORMAT
                                         : QW_STATUS_ERR_RESOURCE_LIMIT;
        return layout_builder_fail(
            builder, error, st,
            unicode_result < 0 ? QW_PDF_LAYOUT_ERROR_INVALID_UNICODE
                               : QW_PDF_LAYOUT_ERROR_LIMIT,
            "glyphs", id,
            unicode_result < 0 ? "invalid Unicode scalar in glyph"
                               : "unicode limit exceeded or out of memory");
    }
    if (!layout_grow_array((void **)&builder->data.glyphs,
                           &builder->data.glyph_capacity,
                           builder->data.glyph_count + 1u,
                           sizeof(QwPdfLayoutGlyph))) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_OUT_OF_MEMORY,
                                   QW_PDF_LAYOUT_ERROR_OUT_OF_MEMORY, "glyphs",
                                   id, "cannot grow glyph table");
    }
    memset(&record, 0, sizeof(record));
    record.matrix = desc->matrix;
    record.origin = desc->origin;
    record.baseline = desc->baseline;
    record.advance = desc->advance;
    record.selection_quad = desc->selection_quad;
    record.ink_bounds = desc->ink_bounds;
    record.id = id;
    record.font = desc->font;
    record.gid = desc->gid;
    record.cluster = desc->cluster;
    record.logical_index = desc->logical_index;
    record.paint_index = id;
    record.source_first = source_first;
    record.source_count = source_count;
    record.unicode_offset = unicode_offset;
    record.unicode_count = unicode_count;
    record.flags = desc->flags;
    record.ink_flags = desc->ink_flags;
    record.mapping_source = desc->mapping_source;
    record.confidence = desc->confidence;
    record.visibility = desc->visibility;
    record.writing_mode = desc->writing_mode;
    record.direction = desc->direction;
    record.byte_length = (uint8_t)byte_length;
    memcpy(record.code_bytes, code_bytes, 4u);
    if (source_count > 0u) {
        const QwPdfLayoutSourceChar *first =
            &builder->data.sources[source_first];
        record.offset = first->offset;
        record.scope = first->scope;
        record.code = first->code;
        record.cid = first->cid;
        record.span = first->span;
    } else {
        record.offset = desc->offset;
        record.scope = desc->scope;
        record.span = desc->span;
        record.cid = desc->cid;
        record.code = byte_length > 0u
                          ? layout_code_from_bytes(code_bytes, byte_length)
                          : 0u;
    }
    builder->data.glyphs[builder->data.glyph_count++] = record;
    if (out_id != NULL) {
        *out_id = id;
    }
    return QW_STATUS_OK;
}

QwStatus qw_pdf_layout_builder_add_cluster(QwPdfLayoutBuilder *builder,
                                           const QwPdfLayoutClusterDesc *desc,
                                           uint32_t *out_id, QwError *error) {
    QwPdfLayoutCluster record;
    uint32_t id;
    uint32_t unicode_offset = 0u;
    uint32_t unicode_count = 0u;
    uint32_t source_first;
    uint32_t glyph_first;
    uint32_t logical_index;
    uint32_t paint_index;
    int unicode_result;
    QwStatus guard = layout_builder_guard(builder, error);
    if (guard != QW_STATUS_OK) {
        return guard;
    }
    if (desc == NULL) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_INVALID_ARGUMENT,
                                   QW_PDF_LAYOUT_ERROR_INVALID_ARGUMENT,
                                   "clusters", QW_PDF_LAYOUT_NO_INDEX,
                                   "cluster descriptor is NULL");
    }
    if (desc->reserved != 0u) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_INVALID_ARGUMENT,
                                   QW_PDF_LAYOUT_ERROR_INVALID_FLAGS,
                                   "clusters", QW_PDF_LAYOUT_NO_INDEX,
                                   "cluster reserved must be 0");
    }
    if ((desc->flags & ~QW_PDF_LAYOUT_CLUSTER_FLAG_KNOWN) != 0u) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_INVALID_ARGUMENT,
                                   QW_PDF_LAYOUT_ERROR_INVALID_FLAGS,
                                   "clusters", QW_PDF_LAYOUT_NO_INDEX,
                                   "unknown cluster flag bits");
    }
    if (!layout_ink_flags_ok(desc->ink_flags)) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_INVALID_ARGUMENT,
                                   QW_PDF_LAYOUT_ERROR_INVALID_FLAGS,
                                   "clusters", QW_PDF_LAYOUT_NO_INDEX,
                                   "invalid cluster ink flags");
    }
    if ((desc->visibility != QW_PDF_LAYOUT_VISIBILITY_UNSPECIFIED &&
         !layout_visibility_output_ok((uint32_t)desc->visibility)) ||
        !layout_writing_ok((uint32_t)desc->writing_mode) ||
        !layout_direction_ok((uint32_t)desc->direction) ||
        !layout_mapping_ok((uint32_t)desc->mapping_source) ||
        !layout_confidence_ok((uint32_t)desc->confidence)) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_INVALID_ARGUMENT,
                                   QW_PDF_LAYOUT_ERROR_INVALID_ENUM,
                                   "clusters", QW_PDF_LAYOUT_NO_INDEX,
                                   "invalid cluster enum value");
    }
    if (!layout_point_ok(&desc->origin) ||
        !layout_unit_vector_ok(&desc->baseline) ||
        !layout_vector_ok(&desc->advance) ||
        !layout_quad_ok(&desc->selection_quad) ||
        !layout_ink_bounds_ok(desc->ink_flags, &desc->ink_bounds)) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_INVALID_ARGUMENT,
                                   QW_PDF_LAYOUT_ERROR_INVALID_GEOMETRY,
                                   "clusters", builder->data.cluster_count,
                                   "cluster geometry is not finite/valid");
    }
    if (!layout_mapping_pair_ok(desc->unicode_count, desc->mapping_source,
                                desc->confidence)) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_INVALID_ARGUMENT,
                                   QW_PDF_LAYOUT_ERROR_MAPPING, "clusters",
                                   builder->data.cluster_count,
                                   "unicode/mapping_source/confidence disagree");
    }
    if (desc->source_count == 0u && desc->glyph_count == 0u) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_INVALID_ARGUMENT,
                                   QW_PDF_LAYOUT_ERROR_CLUSTER, "clusters",
                                   builder->data.cluster_count,
                                   "cluster must own at least one source or glyph");
    }
    if (desc->glyph_count == 0u &&
        (desc->visibility == QW_PDF_LAYOUT_VISIBILITY_UNSPECIFIED ||
         desc->visibility == QW_PDF_LAYOUT_VISIBILITY_VISIBLE)) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_INVALID_ARGUMENT,
                                   QW_PDF_LAYOUT_ERROR_CLUSTER, "clusters",
                                   builder->data.cluster_count,
                                   "glyphless cluster needs an explicit non-VISIBLE visibility");
    }
    if (desc->source_count > 0u &&
        (desc->source_first == QW_PDF_LAYOUT_NO_INDEX ||
         desc->source_first > builder->data.source_count ||
         desc->source_count >
             builder->data.source_count - desc->source_first)) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_INVALID_ARGUMENT,
                                   QW_PDF_LAYOUT_ERROR_RANGE, "clusters",
                                   builder->data.cluster_count,
                                   "cluster source range is out of bounds");
    }
    if (desc->glyph_count > 0u &&
        (desc->glyph_first == QW_PDF_LAYOUT_NO_INDEX ||
         desc->glyph_first > builder->data.glyph_count ||
         desc->glyph_count > builder->data.glyph_count - desc->glyph_first)) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_INVALID_ARGUMENT,
                                   QW_PDF_LAYOUT_ERROR_RANGE, "clusters",
                                   builder->data.cluster_count,
                                   "cluster glyph range is out of bounds");
    }
    if (builder->data.cluster_count >= builder->data.limits.max_clusters) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_RESOURCE_LIMIT,
                                   QW_PDF_LAYOUT_ERROR_LIMIT, "clusters",
                                   builder->data.cluster_count,
                                   "cluster limit %u exceeded",
                                   builder->data.limits.max_clusters);
    }
    id = builder->data.cluster_count;
    source_first = desc->source_count == 0u ? 0u : desc->source_first;
    glyph_first = desc->glyph_count == 0u ? 0u : desc->glyph_first;
    logical_index =
        desc->logical_index == QW_PDF_LAYOUT_NO_INDEX ? id : desc->logical_index;
    paint_index =
        desc->paint_index == QW_PDF_LAYOUT_NO_INDEX ? id : desc->paint_index;
    if (logical_index >= builder->data.limits.max_clusters ||
        paint_index >= builder->data.limits.max_clusters) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_INVALID_ARGUMENT,
                                   QW_PDF_LAYOUT_ERROR_RANGE, "clusters", id,
                                   "logical/paint index exceeds cluster limit");
    }
    unicode_result = layout_builder_copy_unicode(
        builder, desc->unicode, desc->unicode_count, &unicode_offset,
        &unicode_count);
    if (unicode_result != 1) {
        QwStatus st = unicode_result < 0 ? QW_STATUS_ERR_FORMAT
                                         : QW_STATUS_ERR_RESOURCE_LIMIT;
        return layout_builder_fail(
            builder, error, st,
            unicode_result < 0 ? QW_PDF_LAYOUT_ERROR_INVALID_UNICODE
                               : QW_PDF_LAYOUT_ERROR_LIMIT,
            "clusters", id,
            unicode_result < 0 ? "invalid Unicode scalar in cluster"
                               : "unicode limit exceeded or out of memory");
    }
    if (!layout_grow_array((void **)&builder->data.clusters,
                           &builder->data.cluster_capacity,
                           builder->data.cluster_count + 1u,
                           sizeof(QwPdfLayoutCluster))) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_OUT_OF_MEMORY,
                                   QW_PDF_LAYOUT_ERROR_OUT_OF_MEMORY,
                                   "clusters", id, "cannot grow cluster table");
    }
    memset(&record, 0, sizeof(record));
    record.selection_quad = desc->selection_quad;
    record.ink_bounds = desc->ink_bounds;
    record.origin = desc->origin;
    record.baseline = desc->baseline;
    record.advance = desc->advance;
    record.id = id;
    record.logical_index = logical_index;
    record.paint_index = paint_index;
    record.unicode_offset = unicode_offset;
    record.unicode_count = unicode_count;
    record.source_first = source_first;
    record.source_count = desc->source_count;
    record.glyph_first = glyph_first;
    record.glyph_count = desc->glyph_count;
    record.flags = desc->flags;
    record.ink_flags = desc->ink_flags;
    record.visibility = desc->visibility;
    record.writing_mode = desc->writing_mode;
    record.direction = desc->direction;
    record.mapping_source = desc->mapping_source;
    record.confidence = desc->confidence;
    builder->data.clusters[builder->data.cluster_count++] = record;
    if (out_id != NULL) {
        *out_id = id;
    }
    return QW_STATUS_OK;
}
