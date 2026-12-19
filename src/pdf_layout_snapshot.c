/* Snapshot lifecycle, finish and accessors for the K1 layout model. */
#include "pdf_layout_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static void qw_pdf_layout_snapshot_free(QwPdfLayoutSnapshot *snapshot) {
    if (snapshot == NULL) {
        return;
    }
    qw_pdf_layout_data_free(&snapshot->data);
    snapshot->magic = 0u;
    free(snapshot);
}

QwStatus qw_pdf_layout_builder_finish(QwPdfLayoutBuilder *builder,
                                      QwPdfLayoutSnapshot **out_snapshot,
                                      QwError *error) {
    QwPdfLayoutSnapshot *snapshot;
    QwStatus status;
    QwStatus guard = layout_builder_guard(builder, error);
    if (guard != QW_STATUS_OK) {
        return guard;
    }
    if (out_snapshot == NULL) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_INVALID_ARGUMENT,
                                   QW_PDF_LAYOUT_ERROR_INVALID_ARGUMENT,
                                   "out_snapshot", QW_PDF_LAYOUT_NO_INDEX,
                                   "out_snapshot must not be NULL");
    }
    if (*out_snapshot != NULL) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_INVALID_ARGUMENT,
                                   QW_PDF_LAYOUT_ERROR_INVALID_ARGUMENT,
                                   "out_snapshot", QW_PDF_LAYOUT_NO_INDEX,
                                   "*out_snapshot must be NULL on entry");
    }
    status = layout_validate(&builder->data, 1, &builder->latched);
    if (status != QW_STATUS_OK) {
        if (error != NULL) {
            *error = builder->latched;
        }
        builder->state = QW_PDF_LAYOUT_BUILDER_FAILED;
        return status;
    }
    snapshot = (QwPdfLayoutSnapshot *)calloc(1u, sizeof(*snapshot));
    if (snapshot == NULL) {
        return layout_builder_fail(builder, error,
                                   QW_STATUS_ERR_OUT_OF_MEMORY,
                                   QW_PDF_LAYOUT_ERROR_OUT_OF_MEMORY,
                                   "snapshot", QW_PDF_LAYOUT_NO_INDEX,
                                   "cannot allocate layout snapshot");
    }
    snapshot->magic = QW_PDF_LAYOUT_MAGIC;
    snapshot->refcount = 1u;
    snapshot->reserved = 0u;
    snapshot->data = builder->data;
    memset(&builder->data, 0, sizeof(builder->data));
    builder->state = QW_PDF_LAYOUT_BUILDER_FINISHED;
    *out_snapshot = snapshot;
    if (error != NULL) {
        qw_error_clear(error);
    }
    return QW_STATUS_OK;
}

QwPdfLayoutSnapshot *qw_pdf_layout_snapshot_retain(
    QwPdfLayoutSnapshot *snapshot) {
    if (snapshot == NULL || snapshot->magic != QW_PDF_LAYOUT_MAGIC) {
        return NULL;
    }
    if (snapshot->refcount == UINT32_MAX) {
        return NULL;
    }
    snapshot->refcount += 1u;
    return snapshot;
}

void qw_pdf_layout_snapshot_release(QwPdfLayoutSnapshot *snapshot) {
    if (snapshot == NULL || snapshot->magic != QW_PDF_LAYOUT_MAGIC) {
        return;
    }
    if (snapshot->refcount > 1u) {
        snapshot->refcount -= 1u;
        return;
    }
    qw_pdf_layout_snapshot_free(snapshot);
}

void qw_pdf_layout_snapshot_destroy(QwPdfLayoutSnapshot **slot) {
    if (slot == NULL || *slot == NULL) {
        return;
    }
    qw_pdf_layout_snapshot_release(*slot);
    *slot = NULL;
}

uint32_t qw_pdf_layout_snapshot_refcount(
    const QwPdfLayoutSnapshot *snapshot) {
    if (snapshot == NULL || snapshot->magic != QW_PDF_LAYOUT_MAGIC) {
        return 0u;
    }
    return snapshot->refcount;
}

QwStatus qw_pdf_layout_snapshot_info(const QwPdfLayoutSnapshot *snapshot,
                                     QwPdfLayoutInfo *out_info) {
    if (snapshot == NULL || snapshot->magic != QW_PDF_LAYOUT_MAGIC ||
        out_info == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    memset(out_info, 0, sizeof(*out_info));
    out_info->struct_size = sizeof(*out_info);
    out_info->model_version_major = QW_PDF_LAYOUT_MODEL_VERSION_MAJOR;
    out_info->model_version_minor = QW_PDF_LAYOUT_MODEL_VERSION_MINOR;
    out_info->model_version_patch = QW_PDF_LAYOUT_MODEL_VERSION_PATCH;
    out_info->abi_version = QW_PDF_LAYOUT_ABI_VERSION;
    out_info->page = snapshot->data.page;
    out_info->page.struct_size = sizeof(out_info->page);
    out_info->scope_count = snapshot->data.scope_count;
    out_info->font_count = snapshot->data.font_count;
    out_info->source_count = snapshot->data.source_count;
    out_info->glyph_count = snapshot->data.glyph_count;
    out_info->cluster_count = snapshot->data.cluster_count;
    out_info->unicode_count = snapshot->data.unicode_count;
    out_info->logical_order_count = snapshot->data.cluster_count;
    out_info->paint_order_count = snapshot->data.cluster_count;
    out_info->content_bytes = snapshot->data.content_size;
    out_info->string_bytes = snapshot->data.string_size;
    return QW_STATUS_OK;
}

QwStatus qw_pdf_layout_snapshot_validate(const QwPdfLayoutSnapshot *snapshot,
                                         QwError *error) {
    if (error != NULL) {
        qw_error_clear(error);
    }
    if (snapshot == NULL || snapshot->magic != QW_PDF_LAYOUT_MAGIC) {
        layout_set_error(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                         QW_PDF_LAYOUT_ERROR_INVALID_HANDLE, "snapshot",
                         QW_PDF_LAYOUT_NO_INDEX,
                         "snapshot handle is NULL or invalid");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    return layout_validate((QwPdfLayoutData *)&snapshot->data, 0, error);
}

/* ---- Snapshot accessors -------------------------------------------------- */

const QwPdfLayoutPageInfo *qw_pdf_layout_page_info(
    const QwPdfLayoutSnapshot *snapshot) {
    if (snapshot == NULL || snapshot->magic != QW_PDF_LAYOUT_MAGIC) {
        return NULL;
    }
    return &snapshot->data.page;
}

const QwPdfLayoutScope *qw_pdf_layout_scope(
    const QwPdfLayoutSnapshot *snapshot, uint32_t index) {
    if (snapshot == NULL || snapshot->magic != QW_PDF_LAYOUT_MAGIC ||
        index >= snapshot->data.scope_count) {
        return NULL;
    }
    return &snapshot->data.scopes[index];
}

const QwPdfLayoutFont *qw_pdf_layout_font(
    const QwPdfLayoutSnapshot *snapshot, uint32_t index) {
    if (snapshot == NULL || snapshot->magic != QW_PDF_LAYOUT_MAGIC ||
        index >= snapshot->data.font_count) {
        return NULL;
    }
    return &snapshot->data.fonts[index];
}

const QwPdfLayoutSourceChar *qw_pdf_layout_source(
    const QwPdfLayoutSnapshot *snapshot, uint32_t index) {
    if (snapshot == NULL || snapshot->magic != QW_PDF_LAYOUT_MAGIC ||
        index >= snapshot->data.source_count) {
        return NULL;
    }
    return &snapshot->data.sources[index];
}

const QwPdfLayoutGlyph *qw_pdf_layout_glyph(
    const QwPdfLayoutSnapshot *snapshot, uint32_t index) {
    if (snapshot == NULL || snapshot->magic != QW_PDF_LAYOUT_MAGIC ||
        index >= snapshot->data.glyph_count) {
        return NULL;
    }
    return &snapshot->data.glyphs[index];
}

const QwPdfLayoutCluster *qw_pdf_layout_cluster(
    const QwPdfLayoutSnapshot *snapshot, uint32_t index) {
    if (snapshot == NULL || snapshot->magic != QW_PDF_LAYOUT_MAGIC ||
        index >= snapshot->data.cluster_count) {
        return NULL;
    }
    return &snapshot->data.clusters[index];
}

const uint32_t *qw_pdf_layout_unicode_pool(
    const QwPdfLayoutSnapshot *snapshot, uint32_t *out_count) {
    if (out_count != NULL) {
        *out_count = 0u;
    }
    if (snapshot == NULL || snapshot->magic != QW_PDF_LAYOUT_MAGIC) {
        return NULL;
    }
    if (out_count != NULL) {
        *out_count = snapshot->data.unicode_count;
    }
    return snapshot->data.unicode;
}

const uint32_t *qw_pdf_layout_unicode(
    const QwPdfLayoutSnapshot *snapshot, uint32_t offset, uint32_t count) {
    if (snapshot == NULL || snapshot->magic != QW_PDF_LAYOUT_MAGIC) {
        return NULL;
    }
    if (count == 0u) {
        return NULL;
    }
    if (snapshot->data.unicode == NULL || offset >= snapshot->data.unicode_count ||
        count > snapshot->data.unicode_count - offset) {
        return NULL;
    }
    return snapshot->data.unicode + offset;
}

const uint8_t *qw_pdf_layout_scope_content(
    const QwPdfLayoutSnapshot *snapshot, uint32_t scope, size_t *out_size) {
    const QwPdfLayoutScope *s;
    if (out_size != NULL) {
        *out_size = 0u;
    }
    if (snapshot == NULL || snapshot->magic != QW_PDF_LAYOUT_MAGIC) {
        return NULL;
    }
    s = qw_pdf_layout_scope(snapshot, scope);
    if (s == NULL) {
        return NULL;
    }
    if (out_size != NULL) {
        *out_size = (size_t)s->content_size;
    }
    if (s->content_size == 0u) {
        return NULL;
    }
    return snapshot->data.content + s->content_offset;
}

const uint8_t *qw_pdf_layout_source_bytes(
    const QwPdfLayoutSnapshot *snapshot, uint32_t source, size_t *out_size) {
    const QwPdfLayoutSourceChar *s;
    const QwPdfLayoutScope *scope;
    if (out_size != NULL) {
        *out_size = 0u;
    }
    if (snapshot == NULL || snapshot->magic != QW_PDF_LAYOUT_MAGIC) {
        return NULL;
    }
    s = qw_pdf_layout_source(snapshot, source);
    if (s == NULL) {
        return NULL;
    }
    scope = qw_pdf_layout_scope(snapshot, s->scope);
    if (scope == NULL || s->span == 0u ||
        s->offset > scope->content_size ||
        s->span > scope->content_size - s->offset) {
        return NULL;
    }
    if (out_size != NULL) {
        *out_size = (size_t)s->span;
    }
    return snapshot->data.content + scope->content_offset + s->offset;
}

static const char *layout_pool_string(const QwPdfLayoutSnapshot *snapshot,
                                      uint32_t offset, uint32_t length,
                                      size_t *out_length) {
    if (out_length != NULL) {
        *out_length = 0u;
    }
    if (length == 0u || offset >= snapshot->data.string_size ||
        (uint64_t)offset + (uint64_t)length >=
            (uint64_t)snapshot->data.string_size) {
        return NULL;
    }
    if (out_length != NULL) {
        *out_length = (size_t)length;
    }
    return snapshot->data.strings + offset;
}

const char *qw_pdf_layout_scope_name(const QwPdfLayoutSnapshot *snapshot,
                                     uint32_t scope, size_t *out_length) {
    const QwPdfLayoutScope *s;
    if (out_length != NULL) {
        *out_length = 0u;
    }
    if (snapshot == NULL || snapshot->magic != QW_PDF_LAYOUT_MAGIC) {
        return NULL;
    }
    s = qw_pdf_layout_scope(snapshot, scope);
    if (s == NULL) {
        return NULL;
    }
    return layout_pool_string(snapshot, s->name_offset, s->name_length,
                              out_length);
}

const char *qw_pdf_layout_font_resource_name(
    const QwPdfLayoutSnapshot *snapshot, uint32_t font, size_t *out_length) {
    const QwPdfLayoutFont *f;
    if (out_length != NULL) {
        *out_length = 0u;
    }
    if (snapshot == NULL || snapshot->magic != QW_PDF_LAYOUT_MAGIC) {
        return NULL;
    }
    f = qw_pdf_layout_font(snapshot, font);
    if (f == NULL) {
        return NULL;
    }
    return layout_pool_string(snapshot, f->resource_name_offset,
                              f->resource_name_length, out_length);
}

const char *qw_pdf_layout_font_base_name(
    const QwPdfLayoutSnapshot *snapshot, uint32_t font, size_t *out_length) {
    const QwPdfLayoutFont *f;
    if (out_length != NULL) {
        *out_length = 0u;
    }
    if (snapshot == NULL || snapshot->magic != QW_PDF_LAYOUT_MAGIC) {
        return NULL;
    }
    f = qw_pdf_layout_font(snapshot, font);
    if (f == NULL) {
        return NULL;
    }
    return layout_pool_string(snapshot, f->base_name_offset,
                              f->base_name_length, out_length);
}

const char *qw_pdf_layout_font_family_name(
    const QwPdfLayoutSnapshot *snapshot, uint32_t font, size_t *out_length) {
    const QwPdfLayoutFont *f;
    if (out_length != NULL) {
        *out_length = 0u;
    }
    if (snapshot == NULL || snapshot->magic != QW_PDF_LAYOUT_MAGIC) {
        return NULL;
    }
    f = qw_pdf_layout_font(snapshot, font);
    if (f == NULL) {
        return NULL;
    }
    return layout_pool_string(snapshot, f->family_name_offset,
                              f->family_name_length, out_length);
}

uint32_t qw_pdf_layout_cluster_for_logical(
    const QwPdfLayoutSnapshot *snapshot, uint32_t logical_index) {
    if (snapshot == NULL || snapshot->magic != QW_PDF_LAYOUT_MAGIC ||
        snapshot->data.logical_order == NULL ||
        logical_index >= snapshot->data.cluster_count) {
        return QW_PDF_LAYOUT_NO_INDEX;
    }
    return snapshot->data.logical_order[logical_index];
}

uint32_t qw_pdf_layout_cluster_for_paint(
    const QwPdfLayoutSnapshot *snapshot, uint32_t paint_index) {
    if (snapshot == NULL || snapshot->magic != QW_PDF_LAYOUT_MAGIC ||
        snapshot->data.paint_order == NULL ||
        paint_index >= snapshot->data.cluster_count) {
        return QW_PDF_LAYOUT_NO_INDEX;
    }
    return snapshot->data.paint_order[paint_index];
}
