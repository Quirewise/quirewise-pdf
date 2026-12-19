/* K1 layout model: version queries, limits and builder lifecycle. */
#include "pdf_layout_internal.h"

#include <stdlib.h>
#include <string.h>

uint32_t qw_pdf_layout_abi_version(void) { return QW_PDF_LAYOUT_ABI_VERSION; }

const char *qw_pdf_layout_model_version_string(void) {
    return "1.0.0";
}

uint32_t qw_pdf_model_abi_version(void) { return QW_PDF_MODEL_ABI_VERSION; }

const char *qw_pdf_model_version_string(void) { return "2.0.0"; }

/* ---- Limits / builder create --------------------------------------------- */

QwStatus qw_pdf_layout_limits_init(QwPdfLayoutLimits *limits) {
    if (limits == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    memset(limits, 0, sizeof(*limits));
    limits->struct_size = sizeof(*limits);
    limits->max_scopes = QW_PDF_LAYOUT_DEFAULT_MAX_SCOPES;
    limits->max_fonts = QW_PDF_LAYOUT_DEFAULT_MAX_FONTS;
    limits->max_sources = QW_PDF_LAYOUT_DEFAULT_MAX_SOURCES;
    limits->max_glyphs = QW_PDF_LAYOUT_DEFAULT_MAX_GLYPHS;
    limits->max_clusters = QW_PDF_LAYOUT_DEFAULT_MAX_CLUSTERS;
    limits->max_unicode = QW_PDF_LAYOUT_DEFAULT_MAX_UNICODE;
    limits->max_form_depth = QW_PDF_LAYOUT_DEFAULT_MAX_FORM_DEPTH;
    limits->max_content_bytes = QW_PDF_LAYOUT_DEFAULT_MAX_CONTENT_BYTES;
    limits->max_string_bytes = QW_PDF_LAYOUT_DEFAULT_MAX_STRING_BYTES;
    return QW_STATUS_OK;
}

static QwStatus layout_validate_page(const QwPdfLayoutPageInfo *page,
                                     QwError *error) {
    if (page == NULL || page->struct_size != sizeof(*page)) {
        layout_set_error(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                         QW_PDF_LAYOUT_ERROR_VERSION, "page",
                         QW_PDF_LAYOUT_NO_INDEX,
                         "page info is NULL or struct_size mismatches this ABI");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (page->flags != 0u) {
        layout_set_error(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                         QW_PDF_LAYOUT_ERROR_INVALID_FLAGS, "page",
                         QW_PDF_LAYOUT_NO_INDEX, "page flags must be 0");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (page->page_count == 0u || page->page_index >= page->page_count) {
        layout_set_error(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                         QW_PDF_LAYOUT_ERROR_RANGE, "page",
                         QW_PDF_LAYOUT_NO_INDEX,
                         "page_index must be inside page_count (>= 1)");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (!layout_rect_ok(&page->media_box) || !layout_rect_ok(&page->crop_box)) {
        layout_set_error(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                         QW_PDF_LAYOUT_ERROR_INVALID_GEOMETRY, "page",
                         QW_PDF_LAYOUT_NO_INDEX,
                         "media_box and crop_box must be finite and ordered");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (!layout_rotation_ok(page->rotation)) {
        layout_set_error(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                         QW_PDF_LAYOUT_ERROR_INVALID_ENUM, "page",
                         QW_PDF_LAYOUT_NO_INDEX,
                         "page rotation must be 0, 90, 180 or 270");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (!layout_is_finite(page->user_unit) || page->user_unit <= 0.0) {
        layout_set_error(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                         QW_PDF_LAYOUT_ERROR_INVALID_GEOMETRY, "page",
                         QW_PDF_LAYOUT_NO_INDEX,
                         "user_unit must be finite and positive");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    return QW_STATUS_OK;
}

static QwStatus layout_resolve_limits(const QwPdfLayoutLimits *input,
                                      QwPdfLayoutLimits *out,
                                      QwError *error) {
    QwPdfLayoutLimits defaults;
    if (input == NULL || input->struct_size == 0u) {
        (void)qw_pdf_layout_limits_init(&defaults);
        *out = defaults;
        return QW_STATUS_OK;
    }
    if (input->struct_size != sizeof(*input)) {
        layout_set_error(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                         QW_PDF_LAYOUT_ERROR_VERSION, "limits",
                         QW_PDF_LAYOUT_NO_INDEX,
                         "limits struct_size mismatches this ABI");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (input->reserved != 0u) {
        layout_set_error(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                         QW_PDF_LAYOUT_ERROR_INVALID_FLAGS, "limits",
                         QW_PDF_LAYOUT_NO_INDEX, "limits.reserved must be 0");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (input->max_scopes == 0u || input->max_fonts == 0u ||
        input->max_sources == 0u || input->max_glyphs == 0u ||
        input->max_clusters == 0u || input->max_unicode == 0u ||
        input->max_content_bytes == 0u || input->max_string_bytes == 0u) {
        layout_set_error(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                         QW_PDF_LAYOUT_ERROR_RANGE, "limits",
                         QW_PDF_LAYOUT_NO_INDEX,
                         "all limits except max_form_depth must be positive");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    *out = *input;
    out->struct_size = sizeof(*out);
    return QW_STATUS_OK;
}

QwStatus qw_pdf_layout_builder_create(const QwPdfLayoutPageInfo *page,
                                      const QwPdfLayoutLimits *limits,
                                      QwPdfLayoutBuilder **out_builder,
                                      QwError *error) {
    QwPdfLayoutBuilder *builder;
    QwStatus status;
    if (error != NULL) {
        qw_error_clear(error);
    }
    if (out_builder == NULL) {
        layout_set_error(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                         QW_PDF_LAYOUT_ERROR_INVALID_ARGUMENT, "out_builder",
                         QW_PDF_LAYOUT_NO_INDEX,
                         "out_builder must not be NULL");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    *out_builder = NULL;
    status = layout_validate_page(page, error);
    if (status != QW_STATUS_OK) {
        return status;
    }
    builder = (QwPdfLayoutBuilder *)calloc(1u, sizeof(*builder));
    if (builder == NULL) {
        layout_set_error(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                         QW_PDF_LAYOUT_ERROR_OUT_OF_MEMORY, "builder",
                         QW_PDF_LAYOUT_NO_INDEX,
                         "cannot allocate layout builder");
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    status = layout_resolve_limits(limits, &builder->data.limits, error);
    if (status != QW_STATUS_OK) {
        free(builder);
        return status;
    }
    builder->magic = QW_PDF_LAYOUT_BUILDER_MAGIC;
    builder->state = QW_PDF_LAYOUT_BUILDER_ACTIVE;
    builder->data.page = *page;
    builder->data.page.struct_size = sizeof(builder->data.page);
    qw_error_clear(&builder->latched);
    *out_builder = builder;
    return QW_STATUS_OK;
}

void qw_pdf_layout_builder_destroy(QwPdfLayoutBuilder *builder) {
    if (builder == NULL || builder->magic != QW_PDF_LAYOUT_BUILDER_MAGIC) {
        return;
    }
    qw_pdf_layout_data_free(&builder->data);
    builder->magic = 0u;
    free(builder);
}
