/*
 * PDF positioned-content on-demand page project (QWP-backed, schema
 * QPDFPG02 2.0 plus legacy QPDFPG01 1.0 reads).
 * Compiled into quirewise_pdf only when QUIREWISE_PDF_BUILD_PAGED=ON.
 */
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#define _FILE_OFFSET_BITS 64
#endif

#include "quirewise/pdf/pdf_paged.h"

#include <float.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/ir/paged.h"
#include "quirewise/pdf/pdf_model.h"

#define QW_PAGED_MAX_PAGES UINT32_C(1000000)
#define QW_PAGED_ARENA_BLOCK UINT32_C(65536)
#define QW_PAGED_BUILD_ERROR_BUFFER 320u

typedef enum QwPagedSourceKind {
    QW_PAGED_SOURCE_MEMORY = 0,
    QW_PAGED_SOURCE_FILE = 1
} QwPagedSourceKind;

struct QwPdfPagedPage {
    QwPdfPagedPageInfo info;
    QwPdfPagedTextRun *text_runs;
    QwPdfPagedImageRun *image_runs;
    QwPdfPagedRunRef *order;
    char *fallback_reason;
    uint8_t *render_pixels;
    size_t render_pixel_bytes;
    uint32_t render_width;
    uint32_t render_height;
    uint32_t render_pixel_format;
    uint32_t render_purpose;
    double render_scale;
};

struct QwPdfPagedPackage {
    QwirContext *context;
    QwirPagedDocument *document;
    QwPagedSourceKind source_kind;
    const uint8_t *memory;
    size_t memory_size;
    FILE *file;
    uint64_t file_size;
    uint64_t max_page_bytes;
    QwPdfPagedPageDecodedFn on_page_decoded;
    void *decode_user_data;
    uint32_t page_count;
    uint32_t resource_count;
    uint64_t package_bytes;
    uint64_t index_bytes_read;
    uint64_t pages_decoded;
    uint64_t pages_failed;
    uint64_t range_rejections;
    uint64_t budget_rejections;
    uint64_t corrupt_rejections;
};

static QwStatus paged_error(QwReport *report, QwStatus status,
                            const char *code, const char *message) {
    if (report != NULL) {
        (void)qw_report_add_error(report, status, code,
                                  message != NULL ? message : code);
    }
    return status;
}

static void paged_put_u16(uint8_t *p, uint16_t value) {
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
}

static void paged_put_u32(uint8_t *p, uint32_t value) {
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
    p[2] = (uint8_t)(value >> 16);
    p[3] = (uint8_t)(value >> 24);
}

static void paged_put_u64(uint8_t *p, uint64_t value) {
    paged_put_u32(p, (uint32_t)(value & UINT64_C(0xffffffff)));
    paged_put_u32(p + 4u, (uint32_t)(value >> 32));
}

static void paged_put_double(uint8_t *p, double value) {
    uint64_t bits;
    memcpy(&bits, &value, sizeof(bits));
    paged_put_u64(p, bits);
}

static uint16_t paged_get_u16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t paged_get_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t paged_get_u64(const uint8_t *p) {
    return (uint64_t)paged_get_u32(p) |
           ((uint64_t)paged_get_u32(p + 4u) << 32);
}

static double paged_get_double(const uint8_t *p) {
    uint64_t bits = paged_get_u64(p);
    double value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

static int paged_finite(double value) {
    return value == value && value <= DBL_MAX && value >= -DBL_MAX;
}

static QwStatus paged_qwir_status(QwirStatus status, int building,
                                  const char **out_code) {
    switch (status) {
    case QWIR_E_INVALID_ARGUMENT:
        *out_code = "pdf/paged_invalid_argument";
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    case QWIR_E_NOMEM:
        *out_code = "internal/out_of_memory";
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    case QWIR_E_BUDGET:
    case QWIR_E_LIMIT:
    case QWIR_E_OVERFLOW:
        *out_code = building ? "pdf/paged_build_limit" : "pdf/paged_package_limit";
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    case QWIR_E_VERSION:
    case QWIR_E_UNSUPPORTED:
        *out_code = building ? "pdf/paged_build_failed"
                             : "pdf/paged_package_unsupported";
        return QW_STATUS_ERR_UNSUPPORTED;
    case QWIR_E_TRUNCATED:
        *out_code = building ? "pdf/paged_build_failed"
                             : "pdf/paged_package_truncated";
        return QW_STATUS_ERR_FORMAT;
    case QWIR_E_CORRUPT:
    case QWIR_E_SYNTAX:
        *out_code = building ? "pdf/paged_build_failed"
                             : "pdf/paged_package_corrupt";
        return QW_STATUS_ERR_FORMAT;
    default:
        *out_code = building ? "pdf/paged_build_failed" : "pdf/paged_open_failed";
        return QW_STATUS_ERR_FORMAT;
    }
}

static void paged_report_qwir(QwReport *report, QwStatus status,
                              const char *code, const QwirContext *context,
                              const char *prefix) {
    const QwirDiagnostic *diagnostic = NULL;
    char message[QW_PAGED_BUILD_ERROR_BUFFER];
    const char *detail = NULL;
    if (context != NULL) {
        diagnostic = qwir_context_diagnostic(context);
        if (diagnostic != NULL) detail = diagnostic->message;
    }
    (void)snprintf(message, sizeof(message), "%s%s%s", prefix,
                   detail != NULL ? ": " : "",
                   detail != NULL ? detail : "");
    (void)paged_error(report, status, code, message);
}

static QwStatus paged_build_failure(QwReport *report, QwirStatus status,
                                    QwirContext *context) {
    const char *code = NULL;
    QwStatus mapped = paged_qwir_status(status, 1, &code);
    paged_report_qwir(report, mapped, code, context,
                      "QWP builder rejected the page package");
    return mapped;
}

static int paged_cmp_u32(const void *a, const void *b) {
    uint32_t x = *(const uint32_t *)a;
    uint32_t y = *(const uint32_t *)b;
    return (x > y) - (x < y);
}

static void paged_write_page_header(uint8_t *blob, const QwPdfPage *page,
                                    uint32_t page_index, uint32_t run_count,
                                    uint32_t flags, uint32_t text_count,
                                    uint32_t image_count,
                                    uint32_t fallback_len) {
    memcpy(blob, QW_PDF_PAGED_PAGE_MAGIC, 8u);
    paged_put_u16(blob + 8u, QW_PDF_PAGED_PAGE_MAJOR);
    paged_put_u16(blob + 10u, QW_PDF_PAGED_PAGE_MINOR);
    paged_put_u32(blob + 12u, QW_PDF_PAGED_PAGE_HEADER_BYTES);
    paged_put_u32(blob + 16u, page_index);
    paged_put_u32(blob + 20u, run_count);
    paged_put_u32(blob + 24u, flags);
    paged_put_u32(blob + 28u, (uint32_t)page->rotate);
    paged_put_double(blob + 32u, page->media_x0);
    paged_put_double(blob + 40u, page->media_y0);
    paged_put_double(blob + 48u, page->media_x1);
    paged_put_double(blob + 56u, page->media_y1);
    paged_put_double(blob + 64u, page->crop_x0);
    paged_put_double(blob + 72u, page->crop_y0);
    paged_put_double(blob + 80u, page->crop_x1);
    paged_put_double(blob + 88u, page->crop_y1);
    paged_put_u32(blob + 96u, text_count);
    paged_put_u32(blob + 100u, image_count);
    paged_put_u32(blob + 104u, fallback_len);
    paged_put_u32(blob + 108u, 0u);
}

static int paged_geometry_finite(const QwPdfPage *page) {
    return paged_finite(page->media_x0) && paged_finite(page->media_y0) &&
           paged_finite(page->media_x1) && paged_finite(page->media_y1) &&
           paged_finite(page->crop_x0) && paged_finite(page->crop_y0) &&
           paged_finite(page->crop_x1) && paged_finite(page->crop_y1);
}

static int paged_run_geometry_finite(const QwPdfTextRun *run) {
    if (!paged_finite(run->bbox.x0) || !paged_finite(run->bbox.y0) ||
        !paged_finite(run->bbox.x1) || !paged_finite(run->bbox.y1))
        return 0;
    return run->is_image || paged_finite(run->font_size);
}

/*
 * Adds one page to the QWP builder. Unsupported content becomes one whole-page
 * fallback marker (never a partial content page); supported pages add/dedup
 * image resources and preserve exact extraction order.
 */
static QwStatus paged_builder_add_encoded_page(
    QwirPagedBuilder *builder, QwirContext *context,
    const QwPdfPage *source_page, const QwPdfPageText *text,
    uint32_t page_index, uint64_t max_page_bytes,
    QwPdfPagedBuildStats *stats, QwReport *report) {
    uint64_t payload_size = QW_PDF_PAGED_PAGE_HEADER_BYTES;
    uint32_t text_count = 0u, image_count = 0u;
    uint64_t text_bytes = 0u;
    size_t run_index;
    const char *fallback_reason = NULL;
    char location[40];
    uint8_t *blob = NULL;
    uint32_t *deps = NULL;
    size_t dep_count = 0u;
    QwirStatus qwir_status;
    QwStatus status = QW_STATUS_OK;

    if (text->run_count > UINT32_MAX) {
        return paged_error(report, QW_STATUS_ERR_RESOURCE_LIMIT,
                           "pdf/paged_build_limit", "too many runs on a page");
    }
    if (!paged_geometry_finite(source_page)) {
        fallback_reason = "source page geometry is non-finite";
    }
    if (fallback_reason == NULL) {
        for (run_index = 0u; run_index < text->run_count; run_index++) {
            const QwPdfTextRun *run = &text->runs[run_index];
            if (!paged_run_geometry_finite(run)) {
                fallback_reason = "legacy run geometry is non-finite";
                break;
            }
            if (run->is_image) {
                size_t name_len =
                    run->image_name != NULL ? strlen(run->image_name) : 0u;
                size_t media_len = run->image_media_type != NULL
                                       ? strlen(run->image_media_type) : 0u;
                uint64_t run_size;
                if (run->image_media_type == NULL || media_len == 0u ||
                    run->image_data == NULL || run->image_size == 0u) {
                    fallback_reason =
                        "legacy image run has no supported encoded payload";
                    break;
                }
                if (name_len > UINT32_MAX || media_len > UINT32_MAX) {
                    fallback_reason = "legacy image metadata exceeds 4 GiB";
                    break;
                }
                run_size = (uint64_t)QW_PDF_PAGED_IMAGE_RUN_HEADER_BYTES +
                           (uint64_t)name_len + (uint64_t)media_len;
                if (payload_size > UINT64_MAX - run_size) {
                    return paged_error(report, QW_STATUS_ERR_RESOURCE_LIMIT,
                                       "pdf/paged_page_budget",
                                       "encoded page size overflows uint64");
                }
                payload_size += run_size;
                if (payload_size > max_page_bytes) {
                    return paged_error(report, QW_STATUS_ERR_RESOURCE_LIMIT,
                                       "pdf/paged_page_budget",
                                       "encoded page exceeds max_page_bytes");
                }
                image_count++;
            } else {
                size_t text_len = run->text != NULL ? strlen(run->text) : 0u;
                size_t name_len =
                    run->font_name != NULL ? strlen(run->font_name) : 0u;
                uint64_t run_size;
                if (text_len > UINT32_MAX || name_len > UINT32_MAX) {
                    return paged_error(report, QW_STATUS_ERR_RESOURCE_LIMIT,
                                       "pdf/paged_page_budget",
                                       "a text or font-name field exceeds 4 GiB");
                }
                run_size = (uint64_t)QW_PDF_PAGED_RUN_HEADER_BYTES +
                           (uint64_t)text_len + (uint64_t)name_len;
                if (payload_size > UINT64_MAX - run_size) {
                    return paged_error(report, QW_STATUS_ERR_RESOURCE_LIMIT,
                                       "pdf/paged_page_budget",
                                       "encoded page size overflows uint64");
                }
                payload_size += run_size;
                if (payload_size > max_page_bytes) {
                    return paged_error(report, QW_STATUS_ERR_RESOURCE_LIMIT,
                                       "pdf/paged_page_budget",
                                       "encoded page exceeds max_page_bytes");
                }
                text_count++;
                text_bytes += (uint64_t)text_len;
            }
        }
    }
    if (fallback_reason != NULL) {
        size_t reason_len = strlen(fallback_reason);
        const char *code = "pdf/paged_page_fallback";
        payload_size = QW_PDF_PAGED_PAGE_HEADER_BYTES + (uint64_t)reason_len;
        if (payload_size > max_page_bytes) {
            return paged_error(report, QW_STATUS_ERR_RESOURCE_LIMIT,
                               "pdf/paged_page_budget",
                               "fallback page marker exceeds max_page_bytes");
        }
        blob = (uint8_t *)calloc(1u, (size_t)payload_size);
        if (blob == NULL) {
            return paged_error(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                               "internal/out_of_memory",
                               "fallback page allocation failed");
        }
        paged_write_page_header(blob, source_page, page_index, 0u,
                                (source_page->has_crop
                                     ? QW_PDF_PAGED_PAGE_FLAG_CROP_BOX : 0u) |
                                    QW_PDF_PAGED_PAGE_FLAG_FALLBACK,
                                0u, 0u, (uint32_t)reason_len);
        memcpy(blob + QW_PDF_PAGED_PAGE_HEADER_BYTES, fallback_reason,
               reason_len);
        qwir_status = qwir_paged_builder_add_page(builder, blob,
                                                  (size_t)payload_size, NULL,
                                                  0u, NULL, NULL);
        free(blob);
        if (qwir_status != QWIR_OK) {
            return paged_build_failure(report, qwir_status, context);
        }
        (void)snprintf(location, sizeof(location), "page %zu",
                       (size_t)page_index + 1u);
        if (report != NULL) {
            (void)qw_report_add_warning(report, code, fallback_reason,
                                        location);
        }
        stats->pages++;
        stats->fallback_pages++;
        stats->payload_bytes += payload_size;
        return QW_STATUS_OK;
    }
    if (payload_size > (uint64_t)SIZE_MAX) {
        return paged_error(report, QW_STATUS_ERR_RESOURCE_LIMIT,
                           "pdf/paged_page_budget",
                           "encoded page does not fit size_t");
    }
    blob = (uint8_t *)malloc((size_t)payload_size);
    if (blob == NULL) {
        return paged_error(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                           "internal/out_of_memory",
                           "page payload allocation failed");
    }
    memset(blob, 0, (size_t)payload_size);
    if (text->run_count != 0u) {
        deps = (uint32_t *)malloc(text->run_count * sizeof(*deps));
        if (deps == NULL) {
            free(deps);
            free(blob);
            return paged_error(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                               "internal/out_of_memory",
                               "per-page resource arrays allocation failed");
        }
    }
    paged_write_page_header(blob, source_page, page_index,
                            (uint32_t)text->run_count,
                            source_page->has_crop
                                ? QW_PDF_PAGED_PAGE_FLAG_CROP_BOX : 0u,
                            text_count, image_count, 0u);
    {
        uint8_t *cursor = blob + QW_PDF_PAGED_PAGE_HEADER_BYTES;
        for (run_index = 0u; run_index < text->run_count; run_index++) {
            const QwPdfTextRun *run = &text->runs[run_index];
            if (run->is_image) {
                size_t name_len = run->image_name != NULL
                                      ? strlen(run->image_name) : 0u;
                size_t media_len = strlen(run->image_media_type);
                uint32_t resource_index = 0u, resource_id = 0u;
                qwir_status = qwir_paged_builder_add_resource(
                    builder, QW_PDF_PAGED_RESOURCE_TYPE_IMAGE,
                    run->image_data, run->image_size, &resource_index,
                    &resource_id);
                if (qwir_status != QWIR_OK) {
                    status = paged_build_failure(report, qwir_status, context);
                    goto page_done;
                }
                (void)resource_index;
                {
                    size_t dep_index;
                    for (dep_index = 0u; dep_index < dep_count; dep_index++) {
                        if (deps[dep_index] == resource_id) break;
                    }
                    if (dep_index == dep_count)
                        deps[dep_count++] = resource_id;
                }
                paged_put_double(cursor + 0u, run->bbox.x0);
                paged_put_double(cursor + 8u, run->bbox.y0);
                paged_put_double(cursor + 16u, run->bbox.x1);
                paged_put_double(cursor + 24u, run->bbox.y1);
                paged_put_double(cursor + 32u, 0.0);
                paged_put_u32(cursor + 40u, run->color);
                paged_put_u32(cursor + 44u, (uint32_t)name_len);
                paged_put_u32(cursor + 48u, (uint32_t)media_len);
                paged_put_u32(cursor + 52u, QW_PDF_PAGED_RUN_FLAG_IMAGE);
                paged_put_u32(cursor + 56u, run->image_width);
                paged_put_u32(cursor + 60u, run->image_height);
                paged_put_u32(cursor + 64u, resource_id);
                paged_put_u32(cursor + 68u, 0u);
                cursor += QW_PDF_PAGED_IMAGE_RUN_HEADER_BYTES;
                if (name_len != 0u) {
                    memcpy(cursor, run->image_name, name_len);
                    cursor += name_len;
                }
                memcpy(cursor, run->image_media_type, media_len);
                cursor += media_len;
            } else {
                size_t text_len = run->text != NULL ? strlen(run->text) : 0u;
                size_t name_len = run->font_name != NULL
                                      ? strlen(run->font_name) : 0u;
                paged_put_double(cursor + 0u, run->bbox.x0);
                paged_put_double(cursor + 8u, run->bbox.y0);
                paged_put_double(cursor + 16u, run->bbox.x1);
                paged_put_double(cursor + 24u, run->bbox.y1);
                paged_put_double(cursor + 32u, run->font_size);
                paged_put_u32(cursor + 40u, run->color);
                paged_put_u32(cursor + 44u, (uint32_t)name_len);
                paged_put_u32(cursor + 48u, (uint32_t)text_len);
                paged_put_u32(cursor + 52u, 0u);
                cursor += QW_PDF_PAGED_RUN_HEADER_BYTES;
                if (name_len != 0u) {
                    memcpy(cursor, run->font_name, name_len);
                    cursor += name_len;
                }
                if (text_len != 0u) {
                    memcpy(cursor, run->text, text_len);
                    cursor += text_len;
                }
            }
        }
    }
    if (dep_count > 1u) qsort(deps, dep_count, sizeof(*deps), paged_cmp_u32);
    qwir_status = qwir_paged_builder_add_page(builder, blob,
                                              (size_t)payload_size, deps,
                                              dep_count, NULL, NULL);
    if (qwir_status != QWIR_OK) {
        status = paged_build_failure(report, qwir_status, context);
        goto page_done;
    }
    stats->pages++;
    stats->text_runs += (uint64_t)text_count;
    stats->image_runs += (uint64_t)image_count;
    stats->text_bytes += text_bytes;
    stats->payload_bytes += payload_size;

page_done:
    free(deps);
    free(blob);
    return status;
}

QW_API uint32_t qw_pdf_paged_abi_version(void) {
    return QW_PDF_PAGED_ABI_VERSION;
}

QW_API QwStatus qw_pdf_paged_build(const uint8_t *pdf_data, size_t pdf_size,
                                   const QwPdfPagedBuildOptions *options,
                                   QwBuffer *out_project,
                                   QwPdfPagedBuildStats *out_stats,
                                   QwReport *report) {
    uint64_t max_page_bytes = QW_PDF_PAGED_DEFAULT_MAX_PAGE_BYTES;
    uint64_t memory_limit = 0u;
    const QwLimits *pdf_limits = NULL;
    QwirContextOptions context_options = QWIR_CONTEXT_OPTIONS_INIT;
    QwirContext *context = NULL;
    QwirPagedBuilder *builder = NULL;
    QwPdfDocument *document = NULL;
    QwArena *arena = NULL;
    QwSource source;
    QwSource memset_source;
    QwPdfPagedBuildStats stats;
    size_t page_count, page_index;
    QwirStatus qwir_status;
    QwStatus status = QW_STATUS_ERR_INTERNAL;
    uint8_t *encoded = NULL;
    size_t encoded_size = 0u;

    memset(&memset_source, 0, sizeof(memset_source));
    source = memset_source;
    memset(&stats, 0, sizeof(stats));
    if (out_project != NULL) qw_buffer_init(out_project);
    if (out_stats != NULL) memset(out_stats, 0, sizeof(*out_stats));
    if (out_project == NULL || pdf_data == NULL || pdf_size == 0u) {
        return paged_error(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                           "pdf/paged_invalid_argument",
                           "source PDF bytes and out_project are required");
    }
    memset(out_project, 0, sizeof(*out_project));
    if (options != NULL) {
        if (options->struct_size < sizeof(QwPdfPagedBuildOptions) ||
            options->abi_version != QW_PDF_PAGED_ABI_VERSION ||
            options->flags != 0u || options->reserved != 0u) {
            return paged_error(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                               "pdf/paged_invalid_argument",
                               "unsupported build options, ABI version or flags");
        }
        if (options->max_page_bytes != 0u) max_page_bytes = options->max_page_bytes;
        memory_limit = options->memory_limit;
        pdf_limits = options->pdf_limits;
    }
    if (max_page_bytes < QW_PDF_PAGED_PAGE_HEADER_BYTES) {
        return paged_error(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                           "pdf/paged_invalid_argument",
                           "max_page_bytes is smaller than the page header");
    }
    if (qw_source_memory(pdf_data, pdf_size, &source) != QW_STATUS_OK) {
        return paged_error(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                           "pdf/paged_invalid_argument",
                           "could not construct the source PDF memory reader");
    }
    arena = qw_arena_create(QW_PAGED_ARENA_BLOCK);
    if (arena == NULL) {
        return paged_error(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                           "internal/out_of_memory", "source PDF arena allocation failed");
    }
    status = (QwStatus)qw_pdf_open_ex(&source, pdf_limits, QW_REPAIR_NONE, NULL,
                                      0, arena, &document, report);
    qw_source_close(&source);
    if (status != QW_STATUS_OK) goto done;
    page_count = qw_pdf_page_count(document);
    if (page_count == 0u) {
        status = paged_error(report, QW_STATUS_ERR_EMPTY,
                             "pdf/paged_empty_package",
                             "source PDF has no pages");
        goto done;
    }
    if (page_count > QW_PAGED_MAX_PAGES) {
        status = paged_error(report, QW_STATUS_ERR_RESOURCE_LIMIT,
                             "pdf/paged_build_limit",
                             "QWP supports at most 1,000,000 pages");
        goto done;
    }
    context_options.memory_limit = memory_limit;
    qwir_status = qwir_context_create(&context_options, &context);
    if (qwir_status != QWIR_OK) {
        status = paged_error(report,
                             qwir_status == QWIR_E_NOMEM
                                 ? QW_STATUS_ERR_OUT_OF_MEMORY
                                 : QW_STATUS_ERR_RESOURCE_LIMIT,
                             qwir_status == QWIR_E_NOMEM
                                 ? "internal/out_of_memory"
                                 : "pdf/paged_build_limit",
                             "could not create the QWP builder context");
        goto done;
    }
    qwir_status = qwir_paged_builder_create(context, &builder);
    if (qwir_status != QWIR_OK) {
        status = paged_build_failure(report, qwir_status, context);
        goto done;
    }
    for (page_index = 0u; page_index < page_count; page_index++) {
        QwArena *scratch = qw_arena_create(QW_PAGED_ARENA_BLOCK);
        QwPdfPageText text;
        const QwPdfPage *page = qw_pdf_page(document, page_index);
        memset(&text, 0, sizeof(text));
        if (scratch == NULL) {
            status = paged_error(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                                 "internal/out_of_memory",
                                 "page extraction arena allocation failed");
            goto done;
        }
        if (page == NULL) {
            qw_pdf_clear_font_cache(document);
            qw_arena_destroy(scratch);
            status = paged_error(report, QW_STATUS_ERR_FORMAT,
                                 "pdf/paged_build_failed",
                                 "source page disappeared while packaging");
            goto done;
        }
        status = (QwStatus)qw_pdf_extract_text_ex(document, page, scratch,
                                                  &text, 0u, report);
        if (status == QW_STATUS_OK) {
            status = paged_builder_add_encoded_page(
                builder, context, page, &text, (uint32_t)page_index,
                max_page_bytes, &stats, report);
        }
        qw_pdf_clear_font_cache(document);
        qw_arena_destroy(scratch);
        if (status != QW_STATUS_OK) goto done;
    }
    qwir_status = qwir_paged_builder_encode(builder, &encoded, &encoded_size);
    if (qwir_status != QWIR_OK) {
        status = paged_build_failure(report, qwir_status, context);
        goto done;
    }
    {
        QwirPagedBuilderStats builder_stats;
        qwir_status = qwir_paged_builder_stats(builder, &builder_stats);
        if (qwir_status != QWIR_OK) {
            status = paged_build_failure(report, qwir_status, context);
            goto done;
        }
        stats.resources = builder_stats.resources;
        stats.duplicate_resources = builder_stats.duplicate_resources;
        stats.package_bytes = (uint64_t)encoded_size;
    }
    status = qw_buffer_append(out_project, encoded, encoded_size);
    if (status != QW_STATUS_OK) {
        qw_buffer_free(out_project);
        status = paged_error(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                             "internal/out_of_memory",
                             "could not copy encoded package to out_project");
        goto done;
    }
    if (out_stats != NULL) *out_stats = stats;
    status = QW_STATUS_OK;

done:
    if (encoded != NULL && context != NULL) {
        qwir_paged_buffer_free(context, encoded);
    }
    if (builder != NULL) qwir_paged_builder_destroy(builder);
    if (context != NULL) qwir_context_release(context);
    if (document != NULL) qw_pdf_close(document);
    if (arena != NULL) qw_arena_destroy(arena);
    if (status != QW_STATUS_OK && out_project != NULL) {
        qw_buffer_free(out_project);
    }
    return status;
}

static int paged_reader_read(void *user_data, uint64_t offset, void *destination,
                             size_t size, size_t *out_read) {
    QwPdfPagedPackage *package = (QwPdfPagedPackage *)user_data;
    if (out_read != NULL) *out_read = 0u;
    if (package == NULL || out_read == NULL || (destination == NULL && size != 0u))
        return -1;
    if (package->source_kind == QW_PAGED_SOURCE_MEMORY) {
        if (offset > (uint64_t)package->memory_size ||
            (uint64_t)size > (uint64_t)package->memory_size - offset)
            return -1;
        if (size != 0u) memcpy(destination, package->memory + (size_t)offset, size);
        *out_read = size;
        return 0;
    }
    if (offset > package->file_size || (uint64_t)size > package->file_size - offset)
        return -1;
#if defined(_WIN32)
    if (_fseeki64(package->file, (__int64)offset, SEEK_SET) != 0) return -1;
#else
    if (fseeko(package->file, (off_t)offset, SEEK_SET) != 0) return -1;
#endif
    if (size != 0u) {
        size_t got = fread(destination, 1u, size, package->file);
        *out_read = got;
        if (got != size) return -1;
    }
    return 0;
}

static int paged_reader_size(void *user_data, uint64_t *out_size) {
    QwPdfPagedPackage *package = (QwPdfPagedPackage *)user_data;
    if (package == NULL || out_size == NULL) return -1;
    *out_size = package->source_kind == QW_PAGED_SOURCE_MEMORY
                    ? (uint64_t)package->memory_size
                    : package->file_size;
    return 0;
}

static void paged_close_source(QwPdfPagedPackage *package) {
    if (package == NULL) return;
    if (package->source_kind == QW_PAGED_SOURCE_FILE && package->file != NULL) {
        fclose(package->file);
        package->file = NULL;
    }
}

static QwStatus paged_open_common(QwPdfPagedPackage *package,
                                  uint64_t max_page_bytes,
                                  uint64_t memory_limit,
                                  QwPdfPagedPageDecodedFn callback,
                                  void *user_data,
                                  QwReport *report) {
    QwirContextOptions context_options = QWIR_CONTEXT_OPTIONS_INIT;
    QwirPagedReader reader;
    QwirPagedStats qstats;
    QwirStatus qwir_status;
    uint32_t pages = 0u, resources = 0u;
    uint64_t revision = 0u, total = 0u;
    const char *code = NULL;
    QwStatus status = QW_STATUS_ERR_INTERNAL;

    package->max_page_bytes = max_page_bytes;
    package->on_page_decoded = callback;
    package->decode_user_data = user_data;
    context_options.memory_limit = memory_limit;
    qwir_status = qwir_context_create(&context_options, &package->context);
    if (qwir_status != QWIR_OK) {
        status = paged_qwir_status(qwir_status, 0, &code);
        (void)paged_error(report, status, code,
                          "could not create the QWP context; memory_limit may be too small");
        goto fail;
    }
    memset(&reader, 0, sizeof(reader));
    reader.user_data = package;
    reader.read_at = paged_reader_read;
    reader.size = paged_reader_size;
    qwir_status = qwir_paged_open(package->context, &reader, &package->document);
    if (qwir_status != QWIR_OK) {
        status = paged_qwir_status(qwir_status, 0, &code);
        paged_report_qwir(report, status, code, package->context,
                          "QWP rejected the package");
        goto fail;
    }
    qwir_status = qwir_paged_document_info(package->document, &pages, &resources,
                                           &revision, &total);
    if (qwir_status != QWIR_OK ||
        qwir_paged_stats(package->document, &qstats) != QWIR_OK) {
        status = paged_error(report, QW_STATUS_ERR_INTERNAL,
                             "pdf/paged_open_failed",
                             "could not read QWP metadata after a successful open");
        goto fail;
    }
    package->page_count = pages;
    package->resource_count = resources;
    package->package_bytes = total;
    package->index_bytes_read = qstats.bytes_read;
    return QW_STATUS_OK;

fail:
    if (package->document != NULL) qwir_paged_close(package->document);
    if (package->context != NULL) qwir_context_release(package->context);
    paged_close_source(package);
    free(package);
    return status;
}

static QwStatus paged_open_memory_impl(const uint8_t *data, size_t size,
                                       const QwPdfPagedOpenOptions *options,
                                       QwPdfPagedPackage **out_package,
                                       QwReport *report) {
    uint64_t max_page_bytes = QW_PDF_PAGED_DEFAULT_MAX_PAGE_BYTES;
    uint64_t memory_limit = 0u;
    QwPdfPagedPageDecodedFn callback = NULL;
    void *user_data = NULL;
    QwPdfPagedPackage *package;
    if (out_package == NULL) {
        return paged_error(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                           "pdf/paged_invalid_argument",
                           "out_package must not be NULL");
    }
    *out_package = NULL;
    if (data == NULL || size == 0u) {
        return paged_error(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                           "pdf/paged_invalid_argument",
                           "package bytes must not be NULL or empty");
    }
    if (options != NULL) {
        if (options->struct_size < sizeof(QwPdfPagedOpenOptions) ||
            options->abi_version != QW_PDF_PAGED_ABI_VERSION ||
            options->flags != 0u || options->reserved != 0u) {
            return paged_error(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                               "pdf/paged_invalid_argument",
                               "unsupported open options, ABI version or flags");
        }
        if (options->max_page_bytes != 0u) max_page_bytes = options->max_page_bytes;
        memory_limit = options->memory_limit;
        callback = options->on_page_decoded;
        user_data = options->decode_user_data;
    }
    if (max_page_bytes < QW_PDF_PAGED_PAGE_HEADER_BYTES) {
        return paged_error(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                           "pdf/paged_invalid_argument",
                           "max_page_bytes is smaller than the page header");
    }
    package = (QwPdfPagedPackage *)calloc(1u, sizeof(*package));
    if (package == NULL) {
        return paged_error(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                           "internal/out_of_memory", "package allocation failed");
    }
    package->source_kind = QW_PAGED_SOURCE_MEMORY;
    package->memory = data;
    package->memory_size = size;
    {
        QwStatus status = paged_open_common(package, max_page_bytes, memory_limit,
                                            callback, user_data, report);
        if (status != QW_STATUS_OK) return status;
    }
    *out_package = package;
    return QW_STATUS_OK;
}

QW_API QwStatus qw_pdf_paged_open_memory(const uint8_t *data, size_t size,
                                         const QwPdfPagedOpenOptions *options,
                                         QwPdfPagedPackage **out_package,
                                         QwReport *report) {
    return paged_open_memory_impl(data, size, options, out_package, report);
}

QW_API QwStatus qw_pdf_paged_open_file(const char *utf8_path,
                                       const QwPdfPagedOpenOptions *options,
                                       QwPdfPagedPackage **out_package,
                                       QwReport *report) {
    uint64_t max_page_bytes = QW_PDF_PAGED_DEFAULT_MAX_PAGE_BYTES;
    uint64_t memory_limit = 0u;
    QwPdfPagedPageDecodedFn callback = NULL;
    void *user_data = NULL;
    FILE *file;
    uint64_t file_size;
    QwPdfPagedPackage *package;
    QwStatus status;
    if (out_package == NULL) {
        return paged_error(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                           "pdf/paged_invalid_argument",
                           "out_package must not be NULL");
    }
    *out_package = NULL;
    if (utf8_path == NULL || utf8_path[0] == '\0') {
        return paged_error(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                           "pdf/paged_invalid_argument",
                           "a package path is required");
    }
    if (options != NULL) {
        if (options->struct_size < sizeof(QwPdfPagedOpenOptions) ||
            options->abi_version != QW_PDF_PAGED_ABI_VERSION ||
            options->flags != 0u || options->reserved != 0u) {
            return paged_error(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                               "pdf/paged_invalid_argument",
                               "unsupported open options, ABI version or flags");
        }
        if (options->max_page_bytes != 0u) max_page_bytes = options->max_page_bytes;
        memory_limit = options->memory_limit;
        callback = options->on_page_decoded;
        user_data = options->decode_user_data;
    }
    if (max_page_bytes < QW_PDF_PAGED_PAGE_HEADER_BYTES) {
        return paged_error(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                           "pdf/paged_invalid_argument",
                           "max_page_bytes is smaller than the page header");
    }
    file = fopen(utf8_path, "rb");
    if (file == NULL) {
        return paged_error(report, QW_STATUS_ERR_IO, "pdf/paged_io",
                           "could not open the package file");
    }
#if defined(_WIN32)
    if (_fseeki64(file, 0, SEEK_END) != 0) {
        fclose(file);
        return paged_error(report, QW_STATUS_ERR_IO, "pdf/paged_io",
                           "could not seek the package file");
    }
    {
        __int64 measured = _ftelli64(file);
        if (measured < 0 || _fseeki64(file, 0, SEEK_SET) != 0) {
            fclose(file);
            return paged_error(report, QW_STATUS_ERR_IO, "pdf/paged_io",
                               "could not measure the package file");
        }
        file_size = (uint64_t)measured;
    }
#else
    if (fseeko(file, 0, SEEK_END) != 0) {
        fclose(file);
        return paged_error(report, QW_STATUS_ERR_IO, "pdf/paged_io",
                           "could not seek the package file");
    }
    {
        off_t measured = ftello(file);
        if (measured < 0 || fseeko(file, 0, SEEK_SET) != 0) {
            fclose(file);
            return paged_error(report, QW_STATUS_ERR_IO, "pdf/paged_io",
                               "could not measure the package file");
        }
        file_size = (uint64_t)measured;
    }
#endif
    package = (QwPdfPagedPackage *)calloc(1u, sizeof(*package));
    if (package == NULL) {
        fclose(file);
        return paged_error(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                           "internal/out_of_memory", "package allocation failed");
    }
    package->source_kind = QW_PAGED_SOURCE_FILE;
    package->file = file;
    package->file_size = file_size;
    status = paged_open_common(package, max_page_bytes, memory_limit,
                               callback, user_data, report);
    if (status != QW_STATUS_OK) return status;
    *out_package = package;
    return QW_STATUS_OK;
}

QW_API void qw_pdf_paged_close(QwPdfPagedPackage *package) {
    if (package == NULL) return;
    if (package->document != NULL) qwir_paged_close(package->document);
    if (package->context != NULL) qwir_context_release(package->context);
    paged_close_source(package);
    free(package);
}

QW_API uint32_t qw_pdf_paged_page_count(const QwPdfPagedPackage *package) {
    return package != NULL ? package->page_count : 0u;
}

QW_API void qw_pdf_paged_page_destroy(QwPdfPagedPage *page) {
    uint32_t index;
    if (page == NULL) return;
    if (page->text_runs != NULL) {
        for (index = 0u; index < page->info.text_run_count; index++) {
            free((void *)page->text_runs[index].text);
            free((void *)page->text_runs[index].font_name);
        }
        free(page->text_runs);
    }
    if (page->image_runs != NULL) {
        for (index = 0u; index < page->info.image_run_count; index++) {
            free((void *)page->image_runs[index].image_name);
            free((void *)page->image_runs[index].media_type);
            free((void *)page->image_runs[index].image_data);
        }
        free(page->image_runs);
    }
    free(page->order);
    free(page->fallback_reason);
    free(page->render_pixels);
    free(page);
}

QW_API QwStatus qw_pdf_paged_page_info(const QwPdfPagedPage *page,
                                       QwPdfPagedPageInfo *out_info) {
    if (page == NULL || out_info == NULL) return QW_STATUS_ERR_INVALID_ARGUMENT;
    *out_info = page->info;
    return QW_STATUS_OK;
}

QW_API const QwPdfPagedTextRun *qw_pdf_paged_page_run(
    const QwPdfPagedPage *page, size_t index) {
    if (page == NULL || index >= (size_t)page->info.text_run_count) return NULL;
    return &page->text_runs[index];
}

QW_API const QwPdfPagedImageRun *qw_pdf_paged_page_image(
    const QwPdfPagedPage *page, size_t index) {
    if (page == NULL || index >= (size_t)page->info.image_run_count) return NULL;
    return &page->image_runs[index];
}

QW_API const QwPdfPagedRunRef *qw_pdf_paged_page_order(
    const QwPdfPagedPage *page, size_t *out_count) {
    if (out_count != NULL) *out_count = page != NULL ? page->info.run_count : 0u;
    if (page == NULL) return NULL;
    return page->order;
}

QW_API const char *qw_pdf_paged_page_fallback_reason(
    const QwPdfPagedPage *page) {
    return page != NULL ? page->fallback_reason : NULL;
}

QW_API QwStatus qw_pdf_paged_page_render(const QwPdfPagedPage *page,
                                         QwPdfPagedRender *out_render) {
    if (page == NULL || out_render == NULL)
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    memset(out_render, 0, sizeof(*out_render));
    if (page->render_pixels == NULL) return QW_STATUS_OK;
    out_render->width = page->render_width;
    out_render->height = page->render_height;
    out_render->pixel_format = page->render_pixel_format;
    out_render->resource_id = page->info.render_resource_id;
    out_render->purpose = page->render_purpose;
    out_render->scale = page->render_scale;
    out_render->pixels = page->render_pixels;
    out_render->pixel_bytes = page->render_pixel_bytes;
    return QW_STATUS_OK;
}

static char *paged_copy_string(const uint8_t *data, size_t length) {
    char *copy;
    if (length == SIZE_MAX) return NULL;
    copy = (char *)malloc(length + 1u);
    if (copy == NULL) return NULL;
    if (length != 0u) memcpy(copy, data, length);
    copy[length] = '\0';
    return copy;
}

static int paged_resource_index_for_id(const QwirPagedDocument *document,
                                       uint32_t resource_id,
                                       uint32_t *out_index) {
    uint32_t count = qwir_paged_resource_count(document);
    uint32_t index;
    for (index = 0u; index < count; index++) {
        QwirPagedResourceInfo info;
        if (qwir_paged_resource_info(document, index, &info) != QWIR_OK)
            return 0;
        if (info.resource_id == resource_id) {
            *out_index = index;
            return 1;
        }
        if (info.resource_id > resource_id) return 0;
    }
    return 0;
}

static QwStatus paged_decode_snapshot(QwPdfPagedPackage *package,
                                      const uint8_t *data, size_t size,
                                      uint32_t page_index,
                                      uint32_t page_revision,
                                      QwPdfPagedPage **out_page,
                                      QwReport *report) {
    QwPdfPagedPage *page;
    uint32_t run_count, flags, text_count, image_count, fallback_len;
    uint32_t next_text = 0u, next_image = 0u;
    int legacy_v1;
    uint32_t header_bytes;
    uint64_t cursor;
    uint32_t index;
    if (size < 8u) {
        return paged_error(report, QW_STATUS_ERR_FORMAT,
                           "pdf/paged_page_truncated",
                           "page payload is shorter than its schema magic");
    }
    if (memcmp(data, QW_PDF_PAGED_PAGE_MAGIC, 8u) == 0) {
        legacy_v1 = 0;
        header_bytes = QW_PDF_PAGED_PAGE_HEADER_BYTES;
    } else if (memcmp(data, QW_PDF_PAGED_PAGE_V1_MAGIC, 8u) == 0) {
        legacy_v1 = 1;
        header_bytes = QW_PDF_PAGED_PAGE_V1_HEADER_BYTES;
    } else {
        return paged_error(report, QW_STATUS_ERR_FORMAT,
                           "pdf/paged_page_corrupt",
                           "page payload magic is neither QPDFPG02 nor QPDFPG01");
    }
    if (size < header_bytes) {
        return paged_error(report, QW_STATUS_ERR_FORMAT,
                           "pdf/paged_page_truncated",
                           "page payload is shorter than its schema header");
    }
    if (paged_get_u16(data + 8u) != QW_PDF_PAGED_PAGE_MAJOR ||
        paged_get_u16(data + 10u) != QW_PDF_PAGED_PAGE_MINOR) {
        if (!(legacy_v1 && paged_get_u16(data + 8u) == 1u &&
              paged_get_u16(data + 10u) == 0u)) {
            return paged_error(report, QW_STATUS_ERR_UNSUPPORTED,
                               "pdf/paged_page_unsupported",
                               "page payload schema version is not 2.0 (or legacy 1.0)");
        }
    }
    if (paged_get_u32(data + 12u) != header_bytes) {
        return paged_error(report, QW_STATUS_ERR_FORMAT,
                           "pdf/paged_page_corrupt",
                           "page payload header_bytes disagrees with its schema");
    }
    if (paged_get_u32(data + 16u) != page_index) {
        return paged_error(report, QW_STATUS_ERR_FORMAT,
                           "pdf/paged_page_corrupt",
                           "page payload index disagrees with its QWP page slot");
    }
    run_count = paged_get_u32(data + 20u);
    flags = paged_get_u32(data + 24u);
    if ((flags & ~(QW_PDF_PAGED_PAGE_FLAG_CROP_BOX |
                   QW_PDF_PAGED_PAGE_FLAG_FALLBACK)) != 0u ||
        (legacy_v1 && (flags & QW_PDF_PAGED_PAGE_FLAG_FALLBACK) != 0u)) {
        return paged_error(report, QW_STATUS_ERR_UNSUPPORTED,
                           "pdf/paged_page_unsupported",
                           "page payload uses unknown header flags");
    }
    if (legacy_v1) {
        text_count = run_count;
        image_count = 0u;
        fallback_len = 0u;
    } else {
        if (paged_get_u32(data + 108u) != 0u) {
            return paged_error(report, QW_STATUS_ERR_UNSUPPORTED,
                               "pdf/paged_page_unsupported",
                               "page payload reserved header field is nonzero");
        }
        text_count = paged_get_u32(data + 96u);
        image_count = paged_get_u32(data + 100u);
        fallback_len = paged_get_u32(data + 104u);
    }
    page = (QwPdfPagedPage *)calloc(1u, sizeof(*page));
    if (page == NULL) {
        return paged_error(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                           "internal/out_of_memory", "page snapshot allocation failed");
    }
    page->info.page_index = page_index;
    page->info.page_revision = page_revision;
    page->info.run_count = run_count;
    page->info.text_run_count = text_count;
    page->info.image_run_count = image_count;
    page->info.has_crop_box = (flags & QW_PDF_PAGED_PAGE_FLAG_CROP_BOX) != 0u;
    page->info.is_fallback = (flags & QW_PDF_PAGED_PAGE_FLAG_FALLBACK) != 0u;
    page->info.rotate = (int32_t)paged_get_u32(data + 28u);
    page->info.payload_bytes = (uint64_t)size;
    for (index = 0u; index < 4u; index++) {
        page->info.media_box[index] =
            paged_get_double(data + 32u + (size_t)index * 8u);
        page->info.crop_box[index] =
            paged_get_double(data + 64u + (size_t)index * 8u);
        if (!paged_finite(page->info.media_box[index]) ||
            !paged_finite(page->info.crop_box[index])) {
            qw_pdf_paged_page_destroy(page);
            return paged_error(report, QW_STATUS_ERR_FORMAT,
                               "pdf/paged_page_corrupt",
                               "page geometry contains a non-finite value");
        }
    }
    if (page->info.is_fallback) {
        if (legacy_v1 || run_count != 0u || text_count != 0u ||
            image_count != 0u || fallback_len == 0u ||
            size != (size_t)header_bytes + (size_t)fallback_len) {
            qw_pdf_paged_page_destroy(page);
            return paged_error(report, QW_STATUS_ERR_FORMAT,
                               "pdf/paged_page_corrupt",
                               "fallback page marker has inconsistent counts or length");
        }
        page->fallback_reason =
            paged_copy_string(data + header_bytes, fallback_len);
        if (page->fallback_reason == NULL) {
            qw_pdf_paged_page_destroy(page);
            return paged_error(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                               "internal/out_of_memory",
                               "fallback reason allocation failed");
        }
        *out_page = page;
        return QW_STATUS_OK;
    }
    if (fallback_len != 0u ||
        (uint64_t)text_count + (uint64_t)image_count != (uint64_t)run_count) {
        qw_pdf_paged_page_destroy(page);
        return paged_error(report, QW_STATUS_ERR_FORMAT,
                           "pdf/paged_page_corrupt",
                           "page payload run counts are inconsistent");
    }
    if (run_count != 0u) {
        page->order = (QwPdfPagedRunRef *)calloc(run_count, sizeof(*page->order));
        if (text_count != 0u)
            page->text_runs = (QwPdfPagedTextRun *)calloc(
                text_count, sizeof(*page->text_runs));
        if (image_count != 0u)
            page->image_runs = (QwPdfPagedImageRun *)calloc(
                image_count, sizeof(*page->image_runs));
        if (page->order == NULL ||
            (text_count != 0u && page->text_runs == NULL) ||
            (image_count != 0u && page->image_runs == NULL)) {
            qw_pdf_paged_page_destroy(page);
            return paged_error(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                               "internal/out_of_memory",
                               "page run arrays allocation failed");
        }
    }
    cursor = header_bytes;
    for (index = 0u; index < run_count; index++) {
        const uint8_t *record;
        uint32_t name_len, length48, run_flags;
        if (size - (size_t)cursor < QW_PDF_PAGED_RUN_HEADER_BYTES) {
            qw_pdf_paged_page_destroy(page);
            return paged_error(report, QW_STATUS_ERR_FORMAT,
                               "pdf/paged_page_truncated",
                               "page payload ends inside a run header");
        }
        record = data + (size_t)cursor;
        name_len = paged_get_u32(record + 44u);
        length48 = paged_get_u32(record + 48u);
        run_flags = paged_get_u32(record + 52u);
        if (run_flags == 0u) {
            QwPdfPagedTextRun *run;
            double font_size;
            if (next_text >= text_count) {
                qw_pdf_paged_page_destroy(page);
                return paged_error(report, QW_STATUS_ERR_FORMAT,
                                   "pdf/paged_page_corrupt",
                                   "text run count exceeds header");
            }
            run = &page->text_runs[next_text];
            for (size_t i = 0u; i < 4u; i++)
                run->bbox[i] = paged_get_double(record + i * 8u);
            font_size = paged_get_double(record + 32u);
            run->font_size = font_size;
            run->color = paged_get_u32(record + 40u);
            if (!paged_finite(run->bbox[0]) || !paged_finite(run->bbox[1]) ||
                !paged_finite(run->bbox[2]) || !paged_finite(run->bbox[3]) ||
                !paged_finite(font_size)) {
                qw_pdf_paged_page_destroy(page);
                return paged_error(report, QW_STATUS_ERR_FORMAT,
                                   "pdf/paged_page_corrupt",
                                   "text-run geometry contains a non-finite value");
            }
            cursor += QW_PDF_PAGED_RUN_HEADER_BYTES;
            if ((uint64_t)name_len + (uint64_t)length48 >
                (uint64_t)size - cursor) {
                qw_pdf_paged_page_destroy(page);
                return paged_error(report, QW_STATUS_ERR_FORMAT,
                                   "pdf/paged_page_truncated",
                                   "page payload ends inside text-run strings");
            }
            if (name_len != 0u) {
                run->font_name =
                    paged_copy_string(data + (size_t)cursor, name_len);
                if (run->font_name == NULL) {
                    qw_pdf_paged_page_destroy(page);
                    return paged_error(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                                       "internal/out_of_memory",
                                       "font-name copy failed");
                }
            }
            cursor += name_len;
            run->text = paged_copy_string(data + (size_t)cursor, length48);
            if (run->text == NULL) {
                qw_pdf_paged_page_destroy(page);
                return paged_error(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                                   "internal/out_of_memory",
                                   "text copy failed");
            }
            run->text_length = (size_t)length48;
            cursor += length48;
            page->order[index].kind = QW_PDF_PAGED_RUN_TEXT;
            page->order[index].index = next_text++;
        } else if (run_flags == QW_PDF_PAGED_RUN_FLAG_IMAGE && !legacy_v1) {
            QwPdfPagedImageRun *run;
            if (next_image >= image_count) {
                qw_pdf_paged_page_destroy(page);
                return paged_error(report, QW_STATUS_ERR_FORMAT,
                                   "pdf/paged_page_corrupt",
                                   "image run count exceeds header");
            }
            if (size - (size_t)cursor <
                QW_PDF_PAGED_IMAGE_RUN_HEADER_BYTES) {
                qw_pdf_paged_page_destroy(page);
                return paged_error(report, QW_STATUS_ERR_FORMAT,
                                   "pdf/paged_page_truncated",
                                   "page payload ends inside an image-run header");
            }
            run = &page->image_runs[next_image];
            for (size_t i = 0u; i < 4u; i++)
                run->bbox[i] = paged_get_double(record + i * 8u);
            run->color = paged_get_u32(record + 40u);
            run->image_width = paged_get_u32(record + 56u);
            run->image_height = paged_get_u32(record + 60u);
            run->resource_id = paged_get_u32(record + 64u);
            if (paged_get_u32(record + 52u) != QW_PDF_PAGED_RUN_FLAG_IMAGE ||
                paged_get_u32(record + 68u) != 0u ||
                run->resource_id == 0u || length48 == 0u ||
                !paged_finite(run->bbox[0]) ||
                !paged_finite(run->bbox[1]) ||
                !paged_finite(run->bbox[2]) ||
                !paged_finite(run->bbox[3])) {
                qw_pdf_paged_page_destroy(page);
                return paged_error(report, QW_STATUS_ERR_FORMAT,
                                   "pdf/paged_page_corrupt",
                                   "image-run header is invalid");
            }
            cursor += QW_PDF_PAGED_IMAGE_RUN_HEADER_BYTES;
            if ((uint64_t)name_len + (uint64_t)length48 >
                (uint64_t)size - cursor) {
                qw_pdf_paged_page_destroy(page);
                return paged_error(report, QW_STATUS_ERR_FORMAT,
                                   "pdf/paged_page_truncated",
                                   "page payload ends inside image-run strings");
            }
            if (name_len != 0u) {
                run->image_name =
                    paged_copy_string(data + (size_t)cursor, name_len);
                if (run->image_name == NULL) {
                    qw_pdf_paged_page_destroy(page);
                    return paged_error(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                                       "internal/out_of_memory",
                                       "image-name copy failed");
                }
            }
            cursor += name_len;
            run->media_type =
                paged_copy_string(data + (size_t)cursor, length48);
            if (run->media_type == NULL) {
                qw_pdf_paged_page_destroy(page);
                return paged_error(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                                   "internal/out_of_memory",
                                   "media-type copy failed");
            }
            cursor += length48;
            page->order[index].kind = QW_PDF_PAGED_RUN_IMAGE;
            page->order[index].index = next_image++;
        } else {
            qw_pdf_paged_page_destroy(page);
            return paged_error(report, QW_STATUS_ERR_UNSUPPORTED,
                               "pdf/paged_page_unsupported",
                               "run uses unknown flags or a legacy image");
        }
    }
    if (cursor != (uint64_t)size || next_text != text_count ||
        next_image != image_count) {
        qw_pdf_paged_page_destroy(page);
        return paged_error(report, QW_STATUS_ERR_FORMAT,
                           "pdf/paged_page_corrupt",
                           "page payload run sequence or trailing bytes mismatch");
    }
    for (index = 0u; index < image_count; index++) {
        QwPdfPagedImageRun *run = &page->image_runs[index];
        QwirPagedResourceInfo resource_info;
        const uint8_t *resource_data = NULL;
        size_t resource_size = 0u;
        uint32_t resource_type = 0u, resource_index = 0u;
        QwirStatus qwir_status;
        uint8_t *copy;
        if (!paged_resource_index_for_id(package->document, run->resource_id,
                                         &resource_index) ||
            qwir_paged_resource_info(package->document, resource_index,
                                     &resource_info) != QWIR_OK ||
            resource_info.resource_type != QW_PDF_PAGED_RESOURCE_TYPE_IMAGE ||
            resource_info.data_size == 0u) {
            qw_pdf_paged_page_destroy(page);
            return paged_error(report, QW_STATUS_ERR_FORMAT,
                               "pdf/paged_page_corrupt",
                               "image run references a missing or non-image QWP resource");
        }
        qwir_status = qwir_paged_load_resource(package->document,
                                               resource_index, &resource_data,
                                               &resource_size, &resource_type);
        if (qwir_status != QWIR_OK) {
            const char *code = NULL;
            QwStatus status;
            qw_pdf_paged_page_destroy(page);
            status = paged_qwir_status(qwir_status, 0, &code);
            if (qwir_status == QWIR_E_CORRUPT) {
                status = QW_STATUS_ERR_FORMAT;
                code = "pdf/paged_page_corrupt";
            } else if (qwir_status == QWIR_E_TRUNCATED) {
                status = QW_STATUS_ERR_FORMAT;
                code = "pdf/paged_page_truncated";
            }
            paged_report_qwir(report, status, code, package->context,
                              "QWP could not load a page image resource");
            return status;
        }
        if (resource_type != QW_PDF_PAGED_RESOURCE_TYPE_IMAGE ||
            resource_size == 0u) {
            qw_pdf_paged_page_destroy(page);
            return paged_error(report, QW_STATUS_ERR_FORMAT,
                               "pdf/paged_page_corrupt",
                               "loaded image resource type/size is invalid");
        }
        copy = (uint8_t *)malloc(resource_size);
        if (copy == NULL) {
            qw_pdf_paged_page_destroy(page);
            return paged_error(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                               "internal/out_of_memory",
                               "image resource copy allocation failed");
        }
        memcpy(copy, resource_data, resource_size);
        run->image_data = copy;
        run->image_size = resource_size;
    }
    *out_page = page;
    return QW_STATUS_OK;
}

static QwStatus paged_decode_render(QwPdfPagedPackage *package,
                                    uint32_t page_index, QwPdfPagedPage *page,
                                    QwReport *report) {
    QwirPagedPageInfo page_info;
    QwirStatus qwir_status;
    uint32_t dep_index;
    int found = 0;
    qwir_status = qwir_paged_page_info(package->document, page_index,
                                       &page_info);
    if (qwir_status != QWIR_OK)
        return paged_error(report, QW_STATUS_ERR_INTERNAL,
                           "pdf/paged_load_failed",
                           "could not query page dependencies for render raster");
    for (dep_index = 0u; dep_index < page_info.resource_count; dep_index++) {
        uint32_t resource_id = 0u, resource_index = 0u, resource_type = 0u;
        uint32_t width, height, pixel_format, purpose;
        QwirPagedResourceInfo resource_info;
        const uint8_t *resource_data = NULL;
        size_t resource_size = 0u;
        double scale;
        uint64_t pixel_bytes;
        uint8_t *copy;
        qwir_status = qwir_paged_page_resource_id(package->document,
                                                  page_index, dep_index,
                                                  &resource_id);
        if (qwir_status != QWIR_OK ||
            !paged_resource_index_for_id(package->document, resource_id,
                                         &resource_index) ||
            qwir_paged_resource_info(package->document, resource_index,
                                     &resource_info) != QWIR_OK)
            return paged_error(report, QW_STATUS_ERR_INTERNAL,
                               "pdf/paged_load_failed",
                               "could not query a page resource dependency");
        if (resource_info.resource_type != QW_PDF_PAGED_RESOURCE_TYPE_RENDER)
            continue;
        if (found)
            return paged_error(report, QW_STATUS_ERR_UNSUPPORTED,
                               "pdf/paged_page_unsupported",
                               "page has more than one captured raster resource");
        found = 1;
        if (resource_info.data_size < QW_PDF_PAGED_RENDER_HEADER_BYTES)
            return paged_error(report, QW_STATUS_ERR_FORMAT,
                               "pdf/paged_page_corrupt",
                               "captured raster resource is shorter than its header");
        qwir_status = qwir_paged_load_resource(package->document,
                                               resource_index, &resource_data,
                                               &resource_size, &resource_type);
        if (qwir_status != QWIR_OK)
            return paged_error(report, QW_STATUS_ERR_FORMAT,
                               "pdf/paged_page_corrupt",
                               "could not load captured raster resource");
        if (resource_type != QW_PDF_PAGED_RESOURCE_TYPE_RENDER ||
            resource_size < QW_PDF_PAGED_RENDER_HEADER_BYTES)
            return paged_error(report, QW_STATUS_ERR_FORMAT,
                               "pdf/paged_page_corrupt",
                               "captured raster resource type/size is invalid");
        if (memcmp(resource_data, QW_PDF_PAGED_RENDER_MAGIC, 8u) != 0 ||
            paged_get_u16(resource_data + 8u) != QW_PDF_PAGED_RENDER_MAJOR ||
            paged_get_u16(resource_data + 10u) != QW_PDF_PAGED_RENDER_MINOR ||
            paged_get_u32(resource_data + 12u) !=
                QW_PDF_PAGED_RENDER_HEADER_BYTES)
            return paged_error(report, QW_STATUS_ERR_UNSUPPORTED,
                               "pdf/paged_page_unsupported",
                               "captured raster resource schema is unsupported");
        width = paged_get_u32(resource_data + 16u);
        height = paged_get_u32(resource_data + 20u);
        pixel_format = paged_get_u32(resource_data + 24u);
        purpose = paged_get_u32(resource_data + 28u);
        scale = paged_get_double(resource_data + 32u);
        pixel_bytes = (uint64_t)width * (uint64_t)height * 4u;
        if (width == 0u || height == 0u ||
            pixel_format != QW_PDF_PAGED_RENDER_FORMAT_RGBA8 || purpose > 2u ||
            !paged_finite(scale) || scale <= 0.0 ||
            pixel_bytes > (uint64_t)SIZE_MAX ||
            resource_size !=
                (size_t)QW_PDF_PAGED_RENDER_HEADER_BYTES + (size_t)pixel_bytes)
            return paged_error(report, QW_STATUS_ERR_FORMAT,
                               "pdf/paged_page_corrupt",
                               "captured raster header/pixel byte count is invalid");
        copy = (uint8_t *)malloc((size_t)pixel_bytes);
        if (copy == NULL)
            return paged_error(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                               "internal/out_of_memory",
                               "captured raster pixel copy allocation failed");
        memcpy(copy, resource_data + QW_PDF_PAGED_RENDER_HEADER_BYTES,
               (size_t)pixel_bytes);
        page->render_pixels = copy;
        page->render_pixel_bytes = (size_t)pixel_bytes;
        page->render_width = width;
        page->render_height = height;
        page->render_pixel_format = pixel_format;
        page->render_purpose = purpose;
        page->render_scale = scale;
        page->info.render_resource_id = resource_id;
    }
    return QW_STATUS_OK;
}

QW_API QwStatus qw_pdf_paged_read_page(QwPdfPagedPackage *package,
                                       uint32_t page_index,
                                       QwPdfPagedPage **out_page,
                                       QwReport *report) {
    QwirPagedPageInfo page_info;
    const uint8_t *payload = NULL;
    size_t payload_size = 0u;
    QwirStatus qwir_status;
    QwPdfPagedPage *page = NULL;
    QwStatus status;
    const char *code = NULL;
    if (out_page == NULL) {
        return paged_error(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                           "pdf/paged_invalid_argument",
                           "out_page must not be NULL");
    }
    *out_page = NULL;
    if (package == NULL || package->document == NULL) {
        return paged_error(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                           "pdf/paged_invalid_argument",
                           "package must be an open QwPdfPagedPackage");
    }
    if (page_index >= package->page_count) {
        package->pages_failed++;
        package->range_rejections++;
        return paged_error(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                           "pdf/paged_page_out_of_range",
                           "page_index is not less than page_count");
    }
    qwir_status = qwir_paged_page_info(package->document, page_index, &page_info);
    if (qwir_status != QWIR_OK) {
        package->pages_failed++;
        status = paged_qwir_status(qwir_status, 0, &code);
        return paged_error(report, QW_STATUS_ERR_INTERNAL,
                           "pdf/paged_load_failed",
                           "QWP page metadata query failed");
    }
    if (page_info.data_size > package->max_page_bytes) {
        package->pages_failed++;
        package->budget_rejections++;
        return paged_error(report, QW_STATUS_ERR_RESOURCE_LIMIT,
                           "pdf/paged_page_budget",
                           "indexed page payload exceeds max_page_bytes; no payload was read");
    }
    qwir_status = qwir_paged_load_page(package->document, page_index, &payload,
                                       &payload_size);
    if (qwir_status != QWIR_OK) {
        package->pages_failed++;
        if (qwir_status == QWIR_E_LIMIT || qwir_status == QWIR_E_BUDGET ||
            qwir_status == QWIR_E_OVERFLOW) {
            package->budget_rejections++;
            status = QW_STATUS_ERR_RESOURCE_LIMIT;
            paged_report_qwir(report, status, "pdf/paged_page_budget",
                              package->context, "QWP page load budget failed");
        } else if (qwir_status == QWIR_E_TRUNCATED) {
            package->corrupt_rejections++;
            status = QW_STATUS_ERR_FORMAT;
            paged_report_qwir(report, status, "pdf/paged_page_truncated",
                              package->context, "QWP page payload is truncated");
        } else {
            if (qwir_status == QWIR_E_CORRUPT) package->corrupt_rejections++;
            status = paged_qwir_status(qwir_status, 0, &code);
            if (qwir_status == QWIR_E_CORRUPT) {
                status = QW_STATUS_ERR_FORMAT;
                code = "pdf/paged_page_corrupt";
            }
            paged_report_qwir(report, status, code, package->context,
                              "QWP could not load the requested page");
        }
        return status;
    }
    status = paged_decode_snapshot(package, payload, payload_size, page_index,
                                   page_info.page_revision, &page, report);
    if (status != QW_STATUS_OK) {
        package->pages_failed++;
        if (status == QW_STATUS_ERR_FORMAT)
            package->corrupt_rejections++;
        return status;
    }
    status = paged_decode_render(package, page_index, page, report);
    if (status != QW_STATUS_OK) {
        package->pages_failed++;
        if (status == QW_STATUS_ERR_FORMAT)
            package->corrupt_rejections++;
        qw_pdf_paged_page_destroy(page);
        return status;
    }
    package->pages_decoded++;
    if (package->on_page_decoded != NULL) {
        package->on_page_decoded(package->decode_user_data, page_index,
                                 (uint64_t)payload_size);
    }
    *out_page = page;
    return QW_STATUS_OK;
}

static QwStatus paged_operation_failure(QwReport *report, QwirStatus status,
                                        QwirContext *context,
                                        const char *operation_code,
                                        const char *limit_code) {
    const char *code = operation_code;
    QwStatus mapped;
    if (status == QWIR_E_NOMEM) {
        mapped = QW_STATUS_ERR_OUT_OF_MEMORY;
        code = "internal/out_of_memory";
    } else if (status == QWIR_E_BUDGET || status == QWIR_E_LIMIT ||
               status == QWIR_E_OVERFLOW) {
        mapped = QW_STATUS_ERR_RESOURCE_LIMIT;
        code = limit_code;
    } else {
        mapped = QW_STATUS_ERR_INTERNAL;
    }
    paged_report_qwir(report, mapped, code, context, "QWP page operation failed");
    return mapped;
}

static QwStatus paged_encode_snapshot_page(
    const QwPdfPagedPage *page, uint32_t page_index, uint64_t max_page_bytes,
    size_t override_image_index, const char *override_media_type,
    uint32_t override_resource_id, uint32_t override_render_resource_id,
    uint8_t **out_blob, size_t *out_size,
    uint32_t **out_deps, size_t *out_dep_count,
    size_t *out_target_resource_offset, QwReport *report) {
    const QwPdfPagedPageInfo *info = &page->info;
    uint64_t payload_size = QW_PDF_PAGED_PAGE_HEADER_BYTES;
    uint8_t *blob;
    uint8_t *cursor;
    uint32_t *deps = NULL;
    size_t dep_count = 0u;
    size_t position;
    uint32_t render_rid = override_render_resource_id != 0u
                              ? override_render_resource_id
                              : info->render_resource_id;
    if (info->is_fallback) {
        size_t reason_len;
        if (override_image_index != SIZE_MAX) {
            return paged_error(report, QW_STATUS_ERR_UNSUPPORTED,
                               "pdf/paged_page_unsupported",
                               "fallback pages cannot be image-edited");
        }
        if (page->fallback_reason == NULL || page->fallback_reason[0] == '\0')
            goto corrupt;
        reason_len = strlen(page->fallback_reason);
        if (reason_len > UINT32_MAX) goto budget;
        if (payload_size > UINT64_MAX - (uint64_t)reason_len) goto budget;
        payload_size += (uint64_t)reason_len;
        if (payload_size > max_page_bytes) goto budget;
    }
    if (!info->is_fallback)
    for (position = 0u; position < (size_t)info->run_count; position++) {
        const QwPdfPagedRunRef *ref = &page->order[position];
        if (ref->kind == QW_PDF_PAGED_RUN_TEXT) {
            const QwPdfPagedTextRun *run;
            size_t text_len, name_len;
            uint64_t run_size;
            if (ref->index >= info->text_run_count) goto corrupt;
            run = &page->text_runs[ref->index];
            text_len = run->text_length;
            name_len = run->font_name != NULL ? strlen(run->font_name) : 0u;
            if (text_len > UINT32_MAX || name_len > UINT32_MAX) goto budget;
            run_size = (uint64_t)QW_PDF_PAGED_RUN_HEADER_BYTES +
                       (uint64_t)text_len + (uint64_t)name_len;
            if (payload_size > UINT64_MAX - run_size) goto budget;
            payload_size += run_size;
        } else if (ref->kind == QW_PDF_PAGED_RUN_IMAGE) {
            const QwPdfPagedImageRun *run;
            const char *media;
            size_t name_len, media_len;
            uint64_t run_size;
            uint32_t rid;
            if (ref->index >= info->image_run_count) goto corrupt;
            run = &page->image_runs[ref->index];
            media = ref->index == override_image_index
                        ? override_media_type : run->media_type;
            rid = ref->index == override_image_index
                      ? override_resource_id : run->resource_id;
            if (media == NULL || rid == 0u) goto corrupt;
            name_len = run->image_name != NULL ? strlen(run->image_name) : 0u;
            media_len = strlen(media);
            if (name_len > UINT32_MAX || media_len > UINT32_MAX) goto budget;
            run_size = (uint64_t)QW_PDF_PAGED_IMAGE_RUN_HEADER_BYTES +
                       (uint64_t)name_len + (uint64_t)media_len;
            if (payload_size > UINT64_MAX - run_size) goto budget;
            payload_size += run_size;
        } else {
            goto corrupt;
        }
        if (payload_size > max_page_bytes) goto budget;
    }
    if (payload_size > (uint64_t)SIZE_MAX) goto budget;
    blob = (uint8_t *)calloc(1u, (size_t)payload_size);
    if (blob == NULL) {
        return paged_error(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                           "internal/out_of_memory", "edited page allocation failed");
    }
    if ((size_t)info->image_run_count +
            ((render_rid != 0u || override_image_index == SIZE_MAX) ? 1u : 0u) !=
        0u) {
        size_t dep_capacity =
            (size_t)info->image_run_count +
            ((render_rid != 0u || override_image_index == SIZE_MAX) ? 1u : 0u);
        deps = (uint32_t *)malloc(dep_capacity * sizeof(*deps));
        if (deps == NULL) {
            free(blob);
            return paged_error(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                               "internal/out_of_memory",
                               "edited page dependencies allocation failed");
        }
    }
    memcpy(blob, QW_PDF_PAGED_PAGE_MAGIC, 8u);
    paged_put_u16(blob + 8u, QW_PDF_PAGED_PAGE_MAJOR);
    paged_put_u16(blob + 10u, QW_PDF_PAGED_PAGE_MINOR);
    paged_put_u32(blob + 12u, QW_PDF_PAGED_PAGE_HEADER_BYTES);
    paged_put_u32(blob + 16u, page_index);
    paged_put_u32(blob + 20u, info->run_count);
    paged_put_u32(blob + 24u,
                  (info->has_crop_box ? QW_PDF_PAGED_PAGE_FLAG_CROP_BOX : 0u) |
                      (info->is_fallback ? QW_PDF_PAGED_PAGE_FLAG_FALLBACK
                                         : 0u));
    paged_put_u32(blob + 28u, (uint32_t)info->rotate);
    paged_put_double(blob + 32u, info->media_box[0]);
    paged_put_double(blob + 40u, info->media_box[1]);
    paged_put_double(blob + 48u, info->media_box[2]);
    paged_put_double(blob + 56u, info->media_box[3]);
    paged_put_double(blob + 64u, info->crop_box[0]);
    paged_put_double(blob + 72u, info->crop_box[1]);
    paged_put_double(blob + 80u, info->crop_box[2]);
    paged_put_double(blob + 88u, info->crop_box[3]);
    paged_put_u32(blob + 96u, info->text_run_count);
    paged_put_u32(blob + 100u, info->image_run_count);
    if (info->is_fallback) {
        size_t reason_len = strlen(page->fallback_reason);
        paged_put_u32(blob + 104u, (uint32_t)reason_len);
    } else {
        paged_put_u32(blob + 104u, 0u);
    }
    paged_put_u32(blob + 108u, 0u);
    cursor = blob + QW_PDF_PAGED_PAGE_HEADER_BYTES;
    if (info->is_fallback) {
        size_t reason_len = strlen(page->fallback_reason);
        memcpy(cursor, page->fallback_reason, reason_len);
        cursor += reason_len;
    } else
    for (position = 0u; position < (size_t)info->run_count; position++) {
        const QwPdfPagedRunRef *ref = &page->order[position];
        if (ref->kind == QW_PDF_PAGED_RUN_TEXT) {
            const QwPdfPagedTextRun *run = &page->text_runs[ref->index];
            size_t text_len = run->text_length;
            size_t name_len = run->font_name != NULL
                                  ? strlen(run->font_name) : 0u;
            paged_put_double(cursor + 0u, run->bbox[0]);
            paged_put_double(cursor + 8u, run->bbox[1]);
            paged_put_double(cursor + 16u, run->bbox[2]);
            paged_put_double(cursor + 24u, run->bbox[3]);
            paged_put_double(cursor + 32u, run->font_size);
            paged_put_u32(cursor + 40u, run->color);
            paged_put_u32(cursor + 44u, (uint32_t)name_len);
            paged_put_u32(cursor + 48u, (uint32_t)text_len);
            paged_put_u32(cursor + 52u, 0u);
            cursor += QW_PDF_PAGED_RUN_HEADER_BYTES;
            if (name_len != 0u) {
                memcpy(cursor, run->font_name, name_len);
                cursor += name_len;
            }
            if (text_len != 0u) {
                memcpy(cursor, run->text, text_len);
                cursor += text_len;
            }
        } else {
            const QwPdfPagedImageRun *run = &page->image_runs[ref->index];
            const char *media = ref->index == override_image_index
                                    ? override_media_type : run->media_type;
            uint32_t rid = ref->index == override_image_index
                               ? override_resource_id : run->resource_id;
            size_t name_len = run->image_name != NULL
                                  ? strlen(run->image_name) : 0u;
            size_t media_len = strlen(media);
            size_t dep_index;
            if (ref->index == override_image_index)
                *out_target_resource_offset =
                    (size_t)(cursor - blob) + 64u;
            for (dep_index = 0u; dep_index < dep_count; dep_index++) {
                if (deps[dep_index] == rid) break;
            }
            if (dep_index == dep_count) deps[dep_count++] = rid;
            paged_put_double(cursor + 0u, run->bbox[0]);
            paged_put_double(cursor + 8u, run->bbox[1]);
            paged_put_double(cursor + 16u, run->bbox[2]);
            paged_put_double(cursor + 24u, run->bbox[3]);
            paged_put_double(cursor + 32u, 0.0);
            paged_put_u32(cursor + 40u, run->color);
            paged_put_u32(cursor + 44u, (uint32_t)name_len);
            paged_put_u32(cursor + 48u, (uint32_t)media_len);
            paged_put_u32(cursor + 52u, QW_PDF_PAGED_RUN_FLAG_IMAGE);
            paged_put_u32(cursor + 56u, run->image_width);
            paged_put_u32(cursor + 60u, run->image_height);
            paged_put_u32(cursor + 64u, rid);
            paged_put_u32(cursor + 68u, 0u);
            cursor += QW_PDF_PAGED_IMAGE_RUN_HEADER_BYTES;
            if (name_len != 0u) {
                memcpy(cursor, run->image_name, name_len);
                cursor += name_len;
            }
            memcpy(cursor, media, media_len);
            cursor += media_len;
        }
    }
    if (render_rid != 0u) {
        size_t dep_index;
        for (dep_index = 0u; dep_index < dep_count; dep_index++) {
            if (deps[dep_index] == render_rid) break;
        }
        if (dep_index == dep_count) deps[dep_count++] = render_rid;
    }
    if (cursor != blob + payload_size) {
        free(deps);
        free(blob);
        return paged_error(report, QW_STATUS_ERR_INTERNAL,
                           "pdf/paged_edit_failed",
                           "edited page encoder produced an inconsistent size");
    }
    if (dep_count > 1u) qsort(deps, dep_count, sizeof(*deps), paged_cmp_u32);
    *out_blob = blob;
    *out_size = (size_t)payload_size;
    *out_deps = deps;
    *out_dep_count = dep_count;
    return QW_STATUS_OK;

corrupt:
    return paged_error(report, QW_STATUS_ERR_INTERNAL,
                       "pdf/paged_edit_failed",
                       "page snapshot has invalid run references");
budget:
    return paged_error(report, QW_STATUS_ERR_RESOURCE_LIMIT,
                       "pdf/paged_page_budget",
                       "edited page exceeds max_page_bytes or size limits");
}

QW_API QwStatus qw_pdf_paged_replace_image(QwPdfPagedPackage *package,
                                           uint32_t page_index,
                                           size_t image_index,
                                           const char *media_type,
                                           const uint8_t *data, size_t size,
                                           QwReport *report) {
    QwPdfPagedPage *page = NULL;
    QwStatus status;
    QwirStatus qwir_status;
    uint32_t resource_index = 0u, resource_id = 0u;
    uint8_t *blob = NULL;
    uint32_t *deps = NULL;
    size_t blob_size = 0u, dep_count = 0u;
    size_t target_offset = 0u;
    uint32_t old_resource_id;
    if (package == NULL || package->document == NULL) {
        return paged_error(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                           "pdf/paged_invalid_argument",
                           "package must be an open QwPdfPagedPackage");
    }
    if (media_type == NULL || media_type[0] == '\0' ||
        data == NULL || size == 0u) {
        return paged_error(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                           "pdf/paged_invalid_argument",
                           "replacement media_type and encoded bytes are required");
    }
    if (page_index >= package->page_count) {
        package->pages_failed++;
        package->range_rejections++;
        return paged_error(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                           "pdf/paged_page_out_of_range",
                           "page_index is not less than page_count");
    }
    status = qw_pdf_paged_read_page(package, page_index, &page, report);
    if (status != QW_STATUS_OK) return status;
    if (page->info.is_fallback) {
        qw_pdf_paged_page_destroy(page);
        return paged_error(report, QW_STATUS_ERR_UNSUPPORTED,
                           "pdf/paged_page_unsupported",
                           "fallback pages cannot be image-edited");
    }
    if (image_index >= (size_t)page->info.image_run_count) {
        qw_pdf_paged_page_destroy(page);
        return paged_error(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                           "pdf/paged_image_out_of_range",
                           "image_index is not less than image_run_count");
    }
    old_resource_id = page->image_runs[image_index].resource_id;
    status = paged_encode_snapshot_page(page, page_index,
                                        package->max_page_bytes, image_index,
                                        media_type, old_resource_id, 0u,
                                        &blob, &blob_size, &deps, &dep_count,
                                        &target_offset, report);
    if (status != QW_STATUS_OK) {
        free(blob);
        free(deps);
        qw_pdf_paged_page_destroy(page);
        return status;
    }
    if (target_offset < QW_PDF_PAGED_PAGE_HEADER_BYTES + 64u ||
        target_offset + 4u > blob_size) {
        free(blob);
        free(deps);
        qw_pdf_paged_page_destroy(page);
        return paged_error(report, QW_STATUS_ERR_INTERNAL,
                           "pdf/paged_edit_failed",
                           "edited page resource-id offset is invalid");
    }
    qwir_status = qwir_paged_add_resource(package->document,
                                          QW_PDF_PAGED_RESOURCE_TYPE_IMAGE,
                                          data, size, &resource_index,
                                          &resource_id);
    if (qwir_status != QWIR_OK) {
        free(blob);
        free(deps);
        qw_pdf_paged_page_destroy(page);
        return paged_operation_failure(report, qwir_status, package->context,
                                       "pdf/paged_edit_failed",
                                       "pdf/paged_edit_limit");
    }
    (void)resource_index;
    paged_put_u32(blob + target_offset, resource_id);
    if (resource_id != old_resource_id) {
        int old_still_used = 0;
        size_t dep_index;
        for (size_t i = 0u; i < (size_t)page->info.image_run_count; i++) {
            if (i != image_index &&
                page->image_runs[i].resource_id == old_resource_id)
                old_still_used = 1;
        }
        if (!old_still_used) {
            for (dep_index = 0u; dep_index < dep_count; dep_index++) {
                if (deps[dep_index] == old_resource_id) {
                    deps[dep_index] = deps[dep_count - 1u];
                    dep_count--;
                    break;
                }
            }
        }
        for (dep_index = 0u; dep_index < dep_count; dep_index++) {
            if (deps[dep_index] == resource_id) break;
        }
        if (dep_index == dep_count) deps[dep_count++] = resource_id;
        if (dep_count > 1u)
            qsort(deps, dep_count, sizeof(*deps), paged_cmp_u32);
    }
    qwir_status = qwir_paged_replace_page(package->document, page_index, blob,
                                          blob_size, deps, dep_count);
    free(blob);
    free(deps);
    qw_pdf_paged_page_destroy(page);
    if (qwir_status != QWIR_OK) {
        return paged_operation_failure(report, qwir_status, package->context,
                                       "pdf/paged_edit_failed",
                                       "pdf/paged_edit_limit");
    }
    return QW_STATUS_OK;
}

QW_API QwStatus qw_pdf_paged_attach_render(
    QwPdfPagedPackage *package, uint32_t page_index, uint32_t width,
    uint32_t height, const uint8_t *rgba8, size_t rgba8_size, double scale,
    QwPdfPagedRenderPurpose purpose, QwReport *report) {
    QwPdfPagedPage *page = NULL;
    QwStatus status;
    QwirStatus qwir_status;
    uint64_t pixel_bytes, payload_bytes;
    uint32_t resource_index = 0u, resource_id = 0u, old_resource_id;
    uint8_t *render_blob = NULL;
    uint8_t *blob = NULL;
    uint32_t *deps = NULL;
    size_t blob_size = 0u, dep_count = 0u, ignored_offset = 0u;
    if (package == NULL || package->document == NULL) {
        return paged_error(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                           "pdf/paged_invalid_argument",
                           "package must be an open QwPdfPagedPackage");
    }
    if (width == 0u || height == 0u || rgba8 == NULL ||
        !paged_finite(scale) || scale <= 0.0 ||
        (uint32_t)purpose > QW_PDF_PAGED_RENDER_PURPOSE_PRINT) {
        return paged_error(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                           "pdf/paged_invalid_argument",
                           "RGBA dimensions, finite positive scale and purpose 0/1/2 are required");
    }
    pixel_bytes = (uint64_t)width * (uint64_t)height * 4u;
    if (pixel_bytes != (uint64_t)rgba8_size)
        return paged_error(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                           "pdf/paged_invalid_argument",
                           "rgba8_size must equal width * height * 4");
    payload_bytes = (uint64_t)QW_PDF_PAGED_RENDER_HEADER_BYTES + pixel_bytes;
    if (payload_bytes > QW_PDF_PAGED_DEFAULT_MAX_RENDER_BYTES)
        return paged_error(report, QW_STATUS_ERR_RESOURCE_LIMIT,
                           "pdf/paged_render_budget",
                           "captured raster exceeds the 256 MiB render budget");
    if (page_index >= package->page_count) {
        package->pages_failed++;
        package->range_rejections++;
        return paged_error(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                           "pdf/paged_page_out_of_range",
                           "page_index is not less than page_count");
    }
    status = qw_pdf_paged_read_page(package, page_index, &page, report);
    if (status != QW_STATUS_OK) return status;
    render_blob = (uint8_t *)malloc((size_t)payload_bytes);
    if (render_blob == NULL) {
        qw_pdf_paged_page_destroy(page);
        return paged_error(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                           "internal/out_of_memory",
                           "captured raster payload allocation failed");
    }
    memcpy(render_blob, QW_PDF_PAGED_RENDER_MAGIC, 8u);
    paged_put_u16(render_blob + 8u, QW_PDF_PAGED_RENDER_MAJOR);
    paged_put_u16(render_blob + 10u, QW_PDF_PAGED_RENDER_MINOR);
    paged_put_u32(render_blob + 12u, QW_PDF_PAGED_RENDER_HEADER_BYTES);
    paged_put_u32(render_blob + 16u, width);
    paged_put_u32(render_blob + 20u, height);
    paged_put_u32(render_blob + 24u, QW_PDF_PAGED_RENDER_FORMAT_RGBA8);
    paged_put_u32(render_blob + 28u, (uint32_t)purpose);
    paged_put_double(render_blob + 32u, scale);
    memcpy(render_blob + QW_PDF_PAGED_RENDER_HEADER_BYTES, rgba8,
           rgba8_size);
    status = paged_encode_snapshot_page(
        page, page_index, package->max_page_bytes, SIZE_MAX, NULL, 0u,
        page->info.render_resource_id, &blob, &blob_size, &deps, &dep_count,
        &ignored_offset, report);
    if (status != QW_STATUS_OK) {
        free(render_blob);
        free(blob);
        free(deps);
        qw_pdf_paged_page_destroy(page);
        return status;
    }
    qwir_status = qwir_paged_add_resource(
        package->document, QW_PDF_PAGED_RESOURCE_TYPE_RENDER, render_blob,
        (size_t)payload_bytes, &resource_index, &resource_id);
    free(render_blob);
    render_blob = NULL;
    if (qwir_status != QWIR_OK) {
        free(blob);
        free(deps);
        qw_pdf_paged_page_destroy(page);
        return paged_operation_failure(report, qwir_status, package->context,
                                       "pdf/paged_edit_failed",
                                       "pdf/paged_edit_limit");
    }
    (void)resource_index;
    old_resource_id = page->info.render_resource_id;
    if (old_resource_id != resource_id) {
        size_t dep_index;
        if (old_resource_id != 0u) {
            for (dep_index = 0u; dep_index < dep_count; dep_index++) {
                if (deps[dep_index] == old_resource_id) {
                    deps[dep_index] = deps[dep_count - 1u];
                    dep_count--;
                    break;
                }
            }
        }
        for (dep_index = 0u; dep_index < dep_count; dep_index++) {
            if (deps[dep_index] == resource_id) break;
        }
        if (dep_index == dep_count) deps[dep_count++] = resource_id;
        if (dep_count > 1u)
            qsort(deps, dep_count, sizeof(*deps), paged_cmp_u32);
    }
    qwir_status = qwir_paged_replace_page(package->document, page_index, blob,
                                          blob_size, deps, dep_count);
    free(blob);
    free(deps);
    qw_pdf_paged_page_destroy(page);
    if (qwir_status != QWIR_OK) {
        return paged_operation_failure(report, qwir_status, package->context,
                                       "pdf/paged_edit_failed",
                                       "pdf/paged_edit_limit");
    }
    return QW_STATUS_OK;
}

QW_API QwStatus qw_pdf_paged_save(QwPdfPagedPackage *package,
                                  QwBuffer *out_project, QwReport *report) {
    uint8_t *saved = NULL;
    size_t saved_size = 0u;
    QwirStatus qwir_status;
    QwStatus status;
    if (out_project != NULL) qw_buffer_init(out_project);
    if (package == NULL || package->document == NULL || out_project == NULL) {
        return paged_error(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                           "pdf/paged_invalid_argument",
                           "package and out_project are required");
    }
    memset(out_project, 0, sizeof(*out_project));
    qwir_status = qwir_paged_save(package->document, &saved, &saved_size);
    if (qwir_status != QWIR_OK) {
        return paged_operation_failure(report, qwir_status, package->context,
                                       "pdf/paged_save_failed",
                                       "pdf/paged_save_limit");
    }
    status = qw_buffer_append(out_project, saved, saved_size);
    qwir_paged_buffer_free(package->context, saved);
    if (status != QW_STATUS_OK) {
        qw_buffer_free(out_project);
        return paged_error(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                           "internal/out_of_memory",
                           "could not copy saved package bytes");
    }
    return QW_STATUS_OK;
}

QW_API QwStatus qw_pdf_paged_stats(const QwPdfPagedPackage *package,
                                   QwPdfPagedStats *out_stats) {
    QwirPagedStats qstats;
    if (package == NULL || out_stats == NULL || package->document == NULL)
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    if (qwir_paged_stats(package->document, &qstats) != QWIR_OK)
        return QW_STATUS_ERR_INTERNAL;
    memset(out_stats, 0, sizeof(*out_stats));
    out_stats->page_count = package->page_count;
    out_stats->resource_count = package->resource_count;
    out_stats->package_bytes = package->package_bytes;
    out_stats->index_bytes_read = package->index_bytes_read;
    out_stats->bytes_read = qstats.bytes_read;
    out_stats->page_bytes_loaded = qstats.page_bytes_loaded;
    out_stats->resource_bytes_loaded = qstats.resource_bytes_loaded;
    out_stats->pages_loaded = qstats.pages_loaded;
    out_stats->resources_loaded = qstats.resources_loaded;
    out_stats->pages_decoded = package->pages_decoded;
    out_stats->pages_failed = package->pages_failed;
    out_stats->range_rejections = package->range_rejections;
    out_stats->budget_rejections = package->budget_rejections;
    out_stats->corrupt_rejections = package->corrupt_rejections;
    out_stats->cache_hits = qstats.cache_hits;
    out_stats->cache_misses = qstats.cache_misses;
    out_stats->cache_evictions = qstats.cache_evictions;
    out_stats->cache_page_bytes = qstats.cache_page_bytes;
    out_stats->cache_page_entries = qstats.cache_page_entries;
    out_stats->cache_resource_bytes = qstats.cache_resource_bytes;
    out_stats->cache_resource_entries = qstats.cache_resource_entries;
    out_stats->pages_reencoded = qstats.pages_reencoded;
    out_stats->pages_copied_on_save = qstats.pages_copied_on_save;
    out_stats->resources_added = qstats.resources_added;
    out_stats->resources_written_on_save = qstats.resources_written_on_save;
    out_stats->pages_replaced = qstats.pages_replaced;
    out_stats->bytes_written = qstats.bytes_written;
    return QW_STATUS_OK;
}
