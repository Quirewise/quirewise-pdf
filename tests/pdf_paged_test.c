/*
 * M4 A1/A2 on-demand PDF paged project tests. Built only with
 * QUIREWISE_PDF_BUILD_PAGED=ON. Legacy whole-document extraction is the
 * positional oracle; RFC 2616 covers text + deduplicated image resources,
 * and a shared two-page fixture covers COW image replacement and save.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "quirewise/core/core.h"
#include "quirewise/png/png.h"
#include "quirewise/pdf/pdf.h"
#include "quirewise/pdf/pdf_paged.h"

static int g_checks;
static int g_failures;

#define CHECK(condition)                                                       \
    do {                                                                       \
        g_checks++;                                                             \
        if (!(condition)) {                                                     \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
            g_failures++;                                                       \
        }                                                                       \
    } while (0)

typedef struct DecodeLog {
    uint32_t pages[32];
    uint64_t sizes[32];
    size_t count;
} DecodeLog;

typedef struct LegacyPdf {
    uint8_t *bytes;
    size_t size;
    QwSource source;
    QwArena *arena;
    QwReport *report;
    QwPdfDocument *document;
} LegacyPdf;

static void record_decode(void *user_data, uint32_t page_index,
                          uint64_t payload_bytes) {
    DecodeLog *log = (DecodeLog *)user_data;
    if (log->count < 32u) {
        log->pages[log->count] = page_index;
        log->sizes[log->count] = payload_bytes;
    }
    log->count++;
}

static uint8_t *read_file(const char *path, size_t *out_size) {
    FILE *file = fopen(path, "rb");
    long length;
    uint8_t *bytes;
    if (file == NULL || fseek(file, 0, SEEK_END) != 0 ||
        (length = ftell(file)) < 0 || fseek(file, 0, SEEK_SET) != 0) {
        if (file != NULL) fclose(file);
        return NULL;
    }
    bytes = (uint8_t *)malloc(length > 0 ? (size_t)length : 1u);
    if (bytes == NULL ||
        fread(bytes, 1u, (size_t)length, file) != (size_t)length) {
        free(bytes);
        fclose(file);
        return NULL;
    }
    fclose(file);
    *out_size = (size_t)length;
    return bytes;
}

static int report_code_is(const QwReport *report, const char *expected) {
    const QwError *error = report != NULL ? qw_report_error(report) : NULL;
    return error != NULL && strcmp(error->code, expected) == 0;
}

static int legacy_open(LegacyPdf *legacy, const uint8_t *bytes, size_t size) {
    memset(legacy, 0, sizeof(*legacy));
    legacy->bytes = (uint8_t *)malloc(size != 0u ? size : 1u);
    if (legacy->bytes == NULL) return 0;
    memcpy(legacy->bytes, bytes, size);
    legacy->size = size;
    legacy->arena = qw_arena_create(65536u);
    legacy->report = qw_report_create();
    if (legacy->arena == NULL || legacy->report == NULL) return 0;
    if (qw_source_memory(legacy->bytes, legacy->size, &legacy->source) !=
        QW_STATUS_OK)
        return 0;
    if (qw_pdf_open_ex(&legacy->source, NULL, QW_REPAIR_NONE, NULL, 0,
                       legacy->arena, &legacy->document,
                       legacy->report) != QW_STATUS_OK)
        return 0;
    qw_source_close(&legacy->source);
    return 1;
}

static void legacy_close(LegacyPdf *legacy) {
    if (legacy == NULL) return;
    if (legacy->document != NULL) {
        qw_pdf_clear_font_cache(legacy->document);
        qw_pdf_close(legacy->document);
    }
    if (legacy->report != NULL) qw_report_destroy(legacy->report);
    if (legacy->arena != NULL) qw_arena_destroy(legacy->arena);
    free(legacy->bytes);
    memset(legacy, 0, sizeof(*legacy));
}

static void compare_page_with_legacy(LegacyPdf *legacy, uint32_t page_index,
                                     const QwPdfPagedPage *paged,
                                     uint32_t *out_runs,
                                     uint64_t *out_text_bytes,
                                     uint64_t *out_image_bytes) {
    QwArena *scratch = qw_arena_create(65536u);
    QwPdfPageText text;
    const QwPdfPage *page;
    QwPdfPagedPageInfo info;
    const QwPdfPagedRunRef *order;
    size_t order_count = 0u, position;
    uint32_t expected_text = 0u, expected_images = 0u;
    uint32_t text_index = 0u, image_index = 0u;
    uint64_t text_bytes = 0u, image_bytes = 0u;
    int extraction_ok;
    memset(&text, 0, sizeof(text));
    CHECK(scratch != NULL);
    if (scratch == NULL) return;
    page = qw_pdf_page(legacy->document, (size_t)page_index);
    qw_report_reset(legacy->report);
    extraction_ok =
        page != NULL &&
        qw_pdf_extract_text_ex(legacy->document, page, scratch, &text, 0u,
                               legacy->report) == QW_STATUS_OK;
    CHECK(extraction_ok);
    if (!extraction_ok) {
        qw_pdf_clear_font_cache(legacy->document);
        qw_arena_destroy(scratch);
        return;
    }
    CHECK(qw_pdf_paged_page_info(paged, &info) == QW_STATUS_OK);
    CHECK(info.page_index == page_index);
    CHECK(info.page_revision >= 1u);
    CHECK(info.has_crop_box == (uint32_t)(page->has_crop != 0));
    CHECK(info.rotate == page->rotate);
    CHECK(info.media_box[0] == page->media_x0);
    CHECK(info.media_box[1] == page->media_y0);
    CHECK(info.media_box[2] == page->media_x1);
    CHECK(info.media_box[3] == page->media_y1);
    if (page->has_crop) {
        CHECK(info.crop_box[0] == page->crop_x0);
        CHECK(info.crop_box[1] == page->crop_y0);
        CHECK(info.crop_box[2] == page->crop_x1);
        CHECK(info.crop_box[3] == page->crop_y1);
    }
    for (position = 0u; position < text.run_count; position++) {
        if (text.runs[position].is_image) expected_images++;
        else expected_text++;
    }
    CHECK(info.is_fallback == 0u);
    CHECK(info.text_run_count == expected_text);
    CHECK(info.image_run_count == expected_images);
    CHECK(info.run_count == expected_text + expected_images);
    CHECK((size_t)info.run_count == text.run_count);
    CHECK(qw_pdf_paged_page_fallback_reason(paged) == NULL);
    order = qw_pdf_paged_page_order(paged, &order_count);
    CHECK(order_count == text.run_count);
    CHECK(order != NULL || order_count == 0u);
    for (position = 0u; position < text.run_count && position < order_count;
         position++) {
        const QwPdfTextRun *expected = &text.runs[position];
        if (!expected->is_image) {
            const QwPdfPagedTextRun *actual;
            size_t expected_len =
                expected->text != NULL ? strlen(expected->text) : 0u;
            CHECK(order[position].kind == QW_PDF_PAGED_RUN_TEXT);
            CHECK(order[position].index == text_index);
            actual = qw_pdf_paged_page_run(paged, text_index);
            CHECK(actual != NULL);
            if (actual != NULL) {
                CHECK(actual->bbox[0] == expected->bbox.x0);
                CHECK(actual->bbox[1] == expected->bbox.y0);
                CHECK(actual->bbox[2] == expected->bbox.x1);
                CHECK(actual->bbox[3] == expected->bbox.y1);
                CHECK(actual->font_size == expected->font_size);
                CHECK(actual->color == expected->color);
                CHECK(actual->flags == 0u);
                CHECK(actual->text_length == expected_len);
                CHECK(strlen(actual->text) == expected_len);
                CHECK(memcmp(actual->text,
                             expected->text != NULL ? expected->text : "",
                             expected_len) == 0);
                if (expected->font_name == NULL) {
                    CHECK(actual->font_name == NULL);
                } else {
                    CHECK(actual->font_name != NULL &&
                          strcmp(actual->font_name, expected->font_name) == 0);
                }
                text_bytes += (uint64_t)expected_len;
            }
            text_index++;
        } else {
            const QwPdfPagedImageRun *actual;
            CHECK(order[position].kind == QW_PDF_PAGED_RUN_IMAGE);
            CHECK(order[position].index == image_index);
            actual = qw_pdf_paged_page_image(paged, image_index);
            CHECK(actual != NULL);
            if (actual != NULL) {
                CHECK(actual->bbox[0] == expected->bbox.x0);
                CHECK(actual->bbox[1] == expected->bbox.y0);
                CHECK(actual->bbox[2] == expected->bbox.x1);
                CHECK(actual->bbox[3] == expected->bbox.y1);
                CHECK(actual->image_width == expected->image_width);
                CHECK(actual->image_height == expected->image_height);
                CHECK(actual->color == expected->color);
                CHECK(actual->resource_id != 0u);
                if (expected->image_name == NULL) {
                    CHECK(actual->image_name == NULL);
                } else {
                    CHECK(actual->image_name != NULL &&
                          strcmp(actual->image_name, expected->image_name) == 0);
                }
                CHECK(expected->image_media_type != NULL);
                CHECK(actual->media_type != NULL &&
                      expected->image_media_type != NULL &&
                      strcmp(actual->media_type,
                             expected->image_media_type) == 0);
                CHECK(actual->image_data != NULL);
                CHECK(actual->image_size == expected->image_size);
                if (actual->image_data != NULL && expected->image_data != NULL &&
                    actual->image_size == expected->image_size) {
                    CHECK(memcmp(actual->image_data, expected->image_data,
                                 actual->image_size) == 0);
                }
                image_bytes += (uint64_t)expected->image_size;
            }
            image_index++;
        }
    }
    CHECK(text_index == expected_text);
    CHECK(image_index == expected_images);
    CHECK(qw_pdf_paged_page_run(paged, (size_t)expected_text) == NULL);
    CHECK(qw_pdf_paged_page_image(paged, (size_t)expected_images) == NULL);
    if (out_runs != NULL) *out_runs = (uint32_t)text.run_count;
    if (out_text_bytes != NULL) *out_text_bytes = text_bytes;
    if (out_image_bytes != NULL) *out_image_bytes = image_bytes;
    qw_pdf_clear_font_cache(legacy->document);
    qw_arena_destroy(scratch);
}

static uint8_t *find_magic(uint8_t *bytes, size_t size, size_t start) {
    size_t index;
    if (size < 8u) return NULL;
    for (index = start; index + 8u <= size; index++) {
        if (memcmp(bytes + index, QW_PDF_PAGED_PAGE_MAGIC, 8u) == 0)
            return bytes + index;
    }
    return NULL;
}

static void test_build_locality_and_failure_isolation(void) {
    const char *fixture = QW_PDF_PAGED_MULTIPAGE;
    size_t pdf_size = 0u;
    uint8_t *pdf = read_file(fixture, &pdf_size);
    LegacyPdf legacy;
    QwBuffer project;
    QwPdfPagedBuildStats build_stats;
    QwReport *report = qw_report_create();
    QwPdfPagedOpenOptions open_options = QW_PDF_PAGED_OPEN_OPTIONS_INIT;
    QwPdfPagedPackage *package = NULL;
    QwPdfPagedPage *first = NULL;
    QwPdfPagedPage *second = NULL;
    QwPdfPagedPage *failed = (QwPdfPagedPage *)(uintptr_t)1;
    QwPdfPagedPageInfo first_info, second_info;
    QwPdfPagedStats stats;
    DecodeLog log;
    QwStatus status;
    uint64_t first_read, second_read;
    size_t index;
    char *first_text_copy = NULL;
    size_t first_text_len = 0u;
    memset(&legacy, 0, sizeof(legacy));
    memset(&log, 0, sizeof(log));
    memset(&build_stats, 0, sizeof(build_stats));
    CHECK(pdf != NULL && report != NULL);
    if (pdf == NULL || report == NULL) {
        free(pdf);
        qw_report_destroy(report);
        return;
    }
    CHECK(qw_pdf_paged_abi_version() == QW_PDF_PAGED_ABI_VERSION);
    CHECK(legacy_open(&legacy, pdf, pdf_size));
    status = qw_pdf_paged_build(pdf, pdf_size, NULL, &project, &build_stats,
                                report);
    CHECK(status == QW_STATUS_OK);
    CHECK(project.data != NULL && project.size > 0u);
    CHECK(build_stats.pages == 2u);
    CHECK(build_stats.resources == 0u);
    CHECK(build_stats.fallback_pages == 0u);
    CHECK(build_stats.text_runs == 6u);
    CHECK(build_stats.image_runs == 0u);
    CHECK(build_stats.text_bytes > 0u);
    CHECK(build_stats.payload_bytes > 0u);
    CHECK(build_stats.package_bytes == (uint64_t)project.size);
    CHECK(project.size >= 64u &&
          memcmp(project.data, "QWPAGE01", 8u) == 0);
    if (status != QW_STATUS_OK) goto done;

    open_options.on_page_decoded = record_decode;
    open_options.decode_user_data = &log;
    qw_report_reset(report);
    status = qw_pdf_paged_open_memory(project.data, project.size, &open_options,
                                      &package, report);
    CHECK(status == QW_STATUS_OK && package != NULL);
    if (package == NULL) goto done;
    CHECK(qw_pdf_paged_page_count(package) == 2u);
    CHECK(qw_pdf_paged_page_count(NULL) == 0u);
    CHECK(qw_pdf_paged_stats(package, &stats) == QW_STATUS_OK);
    CHECK(stats.page_count == 2u && stats.resource_count == 0u);
    CHECK(stats.package_bytes == (uint64_t)project.size);
    CHECK(stats.index_bytes_read == 64u + 2u * 48u);
    CHECK(stats.bytes_read == stats.index_bytes_read);
    CHECK(stats.pages_loaded == 0u && stats.pages_decoded == 0u);
    CHECK(stats.page_bytes_loaded == 0u && stats.cache_hits == 0u);
    CHECK(stats.resources_loaded == 0u && log.count == 0u);

    status = qw_pdf_paged_read_page(package, 0u, &first, report);
    CHECK(status == QW_STATUS_OK && first != NULL);
    CHECK(log.count == 1u && log.pages[0] == 0u);
    CHECK(qw_pdf_paged_stats(package, &stats) == QW_STATUS_OK);
    CHECK(stats.pages_loaded == 1u && stats.pages_decoded == 1u);
    CHECK(stats.cache_misses == 1u && stats.cache_hits == 0u);
    CHECK(stats.bytes_read > stats.index_bytes_read);
    CHECK(stats.page_bytes_loaded == stats.bytes_read - stats.index_bytes_read);
    CHECK(qw_pdf_paged_page_info(first, &first_info) == QW_STATUS_OK);
    CHECK(first_info.payload_bytes == stats.page_bytes_loaded);
    CHECK(log.count == 1u && log.sizes[0] == first_info.payload_bytes);
    CHECK(first_info.run_count == 4u);
    CHECK(first_info.text_run_count == 4u &&
          first_info.image_run_count == 0u);
    CHECK(first_info.has_crop_box == 0u);
    compare_page_with_legacy(&legacy, 0u, first, NULL, NULL, NULL);
    if (qw_pdf_paged_page_run(first, 0u) != NULL) {
        first_text_len = qw_pdf_paged_page_run(first, 0u)->text_length;
        first_text_copy = (char *)malloc(first_text_len + 1u);
        if (first_text_copy != NULL) {
            memcpy(first_text_copy, qw_pdf_paged_page_run(first, 0u)->text,
                   first_text_len + 1u);
        }
        CHECK(first_text_copy != NULL);
    }

    first_read = stats.bytes_read;
    status = qw_pdf_paged_read_page(package, 1u, &second, report);
    CHECK(status == QW_STATUS_OK && second != NULL);
    CHECK(log.count == 2u && log.pages[1] == 1u);
    CHECK(qw_pdf_paged_page_info(second, &second_info) == QW_STATUS_OK);
    CHECK(second_info.page_index == 1u && second_info.run_count == 2u);
    CHECK(qw_pdf_paged_stats(package, &stats) == QW_STATUS_OK);
    CHECK(stats.pages_loaded == 2u && stats.pages_decoded == 2u);
    CHECK(stats.bytes_read == first_read + second_info.payload_bytes);
    second_read = stats.bytes_read;
    compare_page_with_legacy(&legacy, 1u, second, NULL, NULL, NULL);
    qw_pdf_paged_page_destroy(second);
    second = NULL;

    qw_report_reset(report);
    {
        QwPdfPagedPage *cached = NULL;
        status = qw_pdf_paged_read_page(package, 0u, &cached, report);
        CHECK(status == QW_STATUS_OK && cached != NULL);
        CHECK(log.count == 3u && log.pages[2] == 0u);
        CHECK(qw_pdf_paged_stats(package, &stats) == QW_STATUS_OK);
        CHECK(stats.pages_loaded == 2u && stats.pages_decoded == 3u);
        CHECK(stats.cache_hits == 1u && stats.cache_misses == 2u);
        CHECK(stats.bytes_read == second_read);
        qw_pdf_paged_page_destroy(cached);
    }

    qw_report_reset(report);
    status = qw_pdf_paged_read_page(package, 2u, &failed, report);
    CHECK(status == QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(failed == NULL);
    CHECK(report_code_is(report, "pdf/paged_page_out_of_range"));
    CHECK(qw_pdf_paged_stats(package, &stats) == QW_STATUS_OK);
    CHECK(stats.pages_failed == 1u && stats.range_rejections == 1u);
    CHECK(stats.pages_decoded == 3u && stats.bytes_read == second_read);
    CHECK(log.count == 3u);
    CHECK(first_text_copy != NULL &&
          memcmp(first_text_copy, qw_pdf_paged_page_run(first, 0u)->text,
                 first_text_len + 1u) == 0);

    {
        QwPdfPagedOpenOptions low_options = QW_PDF_PAGED_OPEN_OPTIONS_INIT;
        QwPdfPagedPackage *low_package = NULL;
        DecodeLog low_log;
        memset(&low_log, 0, sizeof(low_log));
        low_options.max_page_bytes = QW_PDF_PAGED_PAGE_HEADER_BYTES;
        low_options.on_page_decoded = record_decode;
        low_options.decode_user_data = &low_log;
        qw_report_reset(report);
        status = qw_pdf_paged_open_memory(project.data, project.size,
                                          &low_options, &low_package, report);
        CHECK(status == QW_STATUS_OK && low_package != NULL);
        if (low_package != NULL) {
            QwPdfPagedStats low_stats;
            failed = (QwPdfPagedPage *)(uintptr_t)1;
            qw_report_reset(report);
            status = qw_pdf_paged_read_page(low_package, 0u, &failed, report);
            CHECK(status == QW_STATUS_ERR_RESOURCE_LIMIT);
            CHECK(failed == NULL);
            CHECK(report_code_is(report, "pdf/paged_page_budget"));
            CHECK(qw_pdf_paged_stats(low_package, &low_stats) == QW_STATUS_OK);
            CHECK(low_stats.pages_decoded == 0u && low_stats.pages_failed == 1u);
            CHECK(low_stats.budget_rejections == 1u);
            CHECK(low_stats.bytes_read == low_stats.index_bytes_read);
            CHECK(low_log.count == 0u);
            qw_pdf_paged_close(low_package);
        }
        CHECK(first_text_copy != NULL &&
              memcmp(first_text_copy, qw_pdf_paged_page_run(first, 0u)->text,
                     first_text_len + 1u) == 0);
    }
    {
        QwPdfPagedOpenOptions tiny_options = QW_PDF_PAGED_OPEN_OPTIONS_INIT;
        QwPdfPagedPackage *tiny_package = (QwPdfPagedPackage *)(uintptr_t)1;
        tiny_options.memory_limit = 32u;
        qw_report_reset(report);
        status = qw_pdf_paged_open_memory(project.data, project.size,
                                          &tiny_options, &tiny_package, report);
        CHECK(status == QW_STATUS_ERR_RESOURCE_LIMIT);
        CHECK(tiny_package == NULL);
        CHECK(qw_report_error(report) != NULL);
    }
    {
        uint8_t *copy = (uint8_t *)malloc(project.size);
        uint8_t *first_magic;
        uint8_t *second_magic;
        QwPdfPagedPackage *corrupt_package = NULL;
        QwPdfPagedPage *corrupt_page = NULL;
        DecodeLog corrupt_log;
        QwPdfPagedStats corrupt_stats;
        memset(&corrupt_log, 0, sizeof(corrupt_log));
        CHECK(copy != NULL);
        if (copy != NULL) {
            memcpy(copy, project.data, project.size);
            first_magic = find_magic(copy, project.size, 8u);
            CHECK(first_magic != NULL);
            second_magic = first_magic != NULL
                               ? find_magic(copy, project.size,
                                            (size_t)(first_magic - copy) + 8u)
                               : NULL;
            CHECK(second_magic != NULL);
            if (second_magic != NULL) {
                CHECK(find_magic(copy, project.size,
                                 (size_t)(second_magic - copy) + 8u) == NULL);
                copy[project.size - 1u] ^= 0x01u;
                qw_report_reset(report);
                open_options.on_page_decoded = record_decode;
                open_options.decode_user_data = &corrupt_log;
                status = qw_pdf_paged_open_memory(copy, project.size,
                                                  &open_options,
                                                  &corrupt_package, report);
                CHECK(status == QW_STATUS_OK && corrupt_package != NULL);
                if (corrupt_package != NULL) {
                    status = qw_pdf_paged_read_page(corrupt_package, 0u,
                                                    &corrupt_page, report);
                    CHECK(status == QW_STATUS_OK && corrupt_page != NULL);
                    if (corrupt_page != NULL)
                        qw_pdf_paged_page_destroy(corrupt_page);
                    corrupt_page = (QwPdfPagedPage *)(uintptr_t)1;
                    qw_report_reset(report);
                    status = qw_pdf_paged_read_page(corrupt_package, 1u,
                                                    &corrupt_page, report);
                    CHECK(status == QW_STATUS_ERR_FORMAT);
                    CHECK(corrupt_page == NULL);
                    CHECK(report_code_is(report, "pdf/paged_page_corrupt"));
                    CHECK(qw_pdf_paged_stats(corrupt_package, &corrupt_stats) ==
                          QW_STATUS_OK);
                    CHECK(corrupt_stats.pages_decoded == 1u);
                    CHECK(corrupt_stats.pages_failed == 1u);
                    CHECK(corrupt_stats.corrupt_rejections == 1u);
                    CHECK(corrupt_log.count == 1u &&
                          corrupt_log.pages[0] == 0u);
                    qw_pdf_paged_close(corrupt_package);
                }
                CHECK(first_text_copy != NULL &&
                      memcmp(first_text_copy,
                             qw_pdf_paged_page_run(first, 0u)->text,
                             first_text_len + 1u) == 0);
            }
            free(copy);
        }
    }
    {
        uint8_t *copy = (uint8_t *)malloc(project.size);
        QwPdfPagedPackage *bad_package = (QwPdfPagedPackage *)(uintptr_t)1;
        CHECK(copy != NULL);
        if (copy != NULL) {
            memcpy(copy, project.data, project.size);
            copy[64] ^= 0x01u;
            qw_report_reset(report);
            status = qw_pdf_paged_open_memory(copy, project.size, NULL,
                                              &bad_package, report);
            CHECK(status == QW_STATUS_ERR_FORMAT);
            CHECK(bad_package == NULL);
            CHECK(report_code_is(report, "pdf/paged_package_corrupt"));
            free(copy);
        }
    }
    {
        uint8_t *copy = (uint8_t *)malloc(project.size - 1u);
        QwPdfPagedPackage *bad_package = (QwPdfPagedPackage *)(uintptr_t)1;
        CHECK(copy != NULL);
        if (copy != NULL) {
            memcpy(copy, project.data, project.size - 1u);
            qw_report_reset(report);
            status = qw_pdf_paged_open_memory(copy, project.size - 1u, NULL,
                                              &bad_package, report);
            CHECK(status == QW_STATUS_ERR_FORMAT);
            CHECK(bad_package == NULL);
            CHECK(qw_report_error(report) != NULL);
            free(copy);
        }
    }

    CHECK(first_text_copy != NULL &&
          memcmp(first_text_copy, qw_pdf_paged_page_run(first, 0u)->text,
                 first_text_len + 1u) == 0);
    for (index = 0u; index < 16u; index++) {
        if (log.count == index + 1u) CHECK(log.pages[index] <= 2u);
    }
    qw_pdf_paged_close(package);
    package = NULL;
    CHECK(first_text_copy != NULL &&
          memcmp(first_text_copy, qw_pdf_paged_page_run(first, 0u)->text,
                 first_text_len + 1u) == 0);
    qw_pdf_paged_page_destroy(first);
    first = NULL;

    {
        const char *tmp_path = "quirewise_pdf_paged_test.qwp";
        FILE *file = fopen(tmp_path, "wb");
        QwPdfPagedOpenOptions file_options = QW_PDF_PAGED_OPEN_OPTIONS_INIT;
        QwPdfPagedPackage *file_package = NULL;
        QwPdfPagedPage *page = NULL;
        DecodeLog file_log;
        memset(&file_log, 0, sizeof(file_log));
        CHECK(file != NULL);
        if (file != NULL) {
            CHECK(fwrite(project.data, 1u, project.size, file) == project.size);
            CHECK(fclose(file) == 0);
            file_options.on_page_decoded = record_decode;
            file_options.decode_user_data = &file_log;
            qw_report_reset(report);
            status = qw_pdf_paged_open_file(tmp_path, &file_options,
                                            &file_package, report);
            CHECK(status == QW_STATUS_OK && file_package != NULL);
            if (file_package != NULL) {
                status = qw_pdf_paged_read_page(file_package, 1u, &page, report);
                CHECK(status == QW_STATUS_OK && page != NULL);
                CHECK(file_log.count == 1u && file_log.pages[0] == 1u);
                CHECK(qw_pdf_paged_stats(file_package, &stats) == QW_STATUS_OK);
                CHECK(stats.pages_decoded == 1u && stats.pages_loaded == 1u);
                CHECK(stats.bytes_read == stats.index_bytes_read +
                                             stats.page_bytes_loaded);
                qw_pdf_paged_page_destroy(page);
                qw_pdf_paged_close(file_package);
            }
            CHECK(remove(tmp_path) == 0);
        }
    }

done:
    if (package != NULL) qw_pdf_paged_close(package);
    qw_pdf_paged_page_destroy(first);
    free(first_text_copy);
    legacy_close(&legacy);
    qw_report_destroy(report);
    qw_buffer_free(&project);
    free(pdf);
}

static void test_shared_image_edit_and_save(void) {
    const char *fixture = QW_PDF_PAGED_SHARED_TWO;
    size_t pdf_size = 0u;
    uint8_t *pdf = read_file(fixture, &pdf_size);
    LegacyPdf legacy;
    QwBuffer project;
    QwPdfPagedBuildStats build_stats;
    QwReport *report = qw_report_create();
    QwPdfPagedPackage *package = NULL;
    QwPdfPagedPage *old_page = NULL;
    QwPdfPagedPage *edited_page = NULL;
    QwPdfPagedPage *page1 = NULL;
    QwPdfPagedPage *saved_page = NULL;
    QwPdfPagedPackage *saved_package = NULL;
    QwPdfPagedPageInfo info;
    QwPdfPagedStats stats;
    QwStatus status;
    uint8_t *rgb = NULL;
    uint8_t *gray = NULL;
    uint8_t *new_png = NULL;
    size_t new_png_size = 0u;
    uint32_t width = 0u, height = 0u;
    const QwPdfPagedImageRun *old_run0, *old_run1;
    const uint8_t *old_png = NULL;
    size_t old_png_size = 0u;
    QwBuffer saved, saved_again;
    size_t png_capacity;
    memset(&legacy, 0, sizeof(legacy));
    memset(&build_stats, 0, sizeof(build_stats));
    CHECK(pdf != NULL && report != NULL);
    if (pdf == NULL || report == NULL) {
        free(pdf);
        qw_report_destroy(report);
        return;
    }
    CHECK(legacy_open(&legacy, pdf, pdf_size));
    status = qw_pdf_paged_build(pdf, pdf_size, NULL, &project, &build_stats,
                                report);
    CHECK(status == QW_STATUS_OK);
    CHECK(build_stats.pages == 2u);
    CHECK(build_stats.resources == 1u);
    CHECK(build_stats.duplicate_resources == 3u);
    CHECK(build_stats.image_runs == 4u);
    CHECK(build_stats.text_runs == 0u);
    CHECK(build_stats.fallback_pages == 0u);
    if (status != QW_STATUS_OK) goto done;
    qw_report_reset(report);
    status = qw_pdf_paged_open_memory(project.data, project.size, NULL,
                                      &package, report);
    CHECK(status == QW_STATUS_OK && package != NULL);
    if (package == NULL) goto done;
    status = qw_pdf_paged_read_page(package, 0u, &old_page, report);
    CHECK(status == QW_STATUS_OK && old_page != NULL);
    CHECK(qw_pdf_paged_page_info(old_page, &info) == QW_STATUS_OK);
    CHECK(info.page_revision == 1u);
    CHECK(info.text_run_count == 0u && info.image_run_count == 2u &&
          info.run_count == 2u);
    compare_page_with_legacy(&legacy, 0u, old_page, NULL, NULL, NULL);
    old_run0 = qw_pdf_paged_page_image(old_page, 0u);
    old_run1 = qw_pdf_paged_page_image(old_page, 1u);
    CHECK(old_run0 != NULL && old_run1 != NULL);
    if (old_run0 == NULL || old_run1 == NULL) goto done;
    CHECK(old_run0->resource_id == old_run1->resource_id);
    old_png = old_run0->image_data;
    old_png_size = old_run0->image_size;
    CHECK(old_png != NULL && old_png_size > 0u);

    status = qw_pdf_paged_replace_image(package, 0u, 2u, "image/png",
                                        old_png, old_png_size, report);
    CHECK(status == QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(report_code_is(report, "pdf/paged_image_out_of_range"));
    status = qw_pdf_paged_replace_image(package, 0u, 0u, NULL, old_png,
                                        old_png_size, report);
    CHECK(status == QW_STATUS_ERR_INVALID_ARGUMENT);

    CHECK(qwpng_decode_rgb8(old_png, old_png_size, &rgb, &width, &height) ==
          QW_STATUS_OK);
    CHECK(width == old_run0->image_width && height == old_run0->image_height);
    gray = (uint8_t *)malloc((size_t)width * (size_t)height * 3u);
    CHECK(gray != NULL);
    if (rgb != NULL && gray != NULL) {
        size_t pixel, pixels = (size_t)width * (size_t)height;
        for (pixel = 0u; pixel < pixels; pixel++) {
            uint8_t g = (uint8_t)((77u * rgb[pixel * 3u] +
                                   150u * rgb[pixel * 3u + 1u] +
                                   29u * rgb[pixel * 3u + 2u] + 128u) >> 8);
            gray[pixel * 3u] = g;
            gray[pixel * 3u + 1u] = g;
            gray[pixel * 3u + 2u] = g;
        }
    }
    png_capacity = qwpng_rgb8_bound(width, height);
    new_png = (uint8_t *)malloc(png_capacity);
    CHECK(new_png != NULL);
    if (new_png != NULL && gray != NULL) {
        CHECK(qwpng_encode_rgb8(gray, width, height, new_png, png_capacity,
                                &new_png_size) == QW_STATUS_OK);
    }
    CHECK(new_png_size > 0u);
    qw_report_reset(report);
    status = qw_pdf_paged_replace_image(package, 0u, 0u, "image/png",
                                        new_png, new_png_size, report);
    CHECK(status == QW_STATUS_OK);
    CHECK(qw_pdf_paged_stats(package, &stats) == QW_STATUS_OK);
    CHECK(stats.pages_replaced == 1u);
    CHECK(stats.resources_added == 1u);
    CHECK(qw_pdf_paged_page_image(old_page, 0u)->resource_id ==
          old_run0->resource_id);
    CHECK(qw_pdf_paged_page_image(old_page, 0u)->image_size == old_png_size);
    CHECK(memcmp(qw_pdf_paged_page_image(old_page, 0u)->image_data, old_png,
                 old_png_size) == 0);

    status = qw_pdf_paged_read_page(package, 0u, &edited_page, report);
    CHECK(status == QW_STATUS_OK && edited_page != NULL);
    CHECK(qw_pdf_paged_page_info(edited_page, &info) == QW_STATUS_OK);
    CHECK(info.page_revision == 2u);
    CHECK(info.image_run_count == 2u && info.text_run_count == 0u);
    {
        const QwPdfPagedImageRun *new_run0 =
            qw_pdf_paged_page_image(edited_page, 0u);
        const QwPdfPagedImageRun *new_run1 =
            qw_pdf_paged_page_image(edited_page, 1u);
        CHECK(new_run0 != NULL && new_run1 != NULL);
        if (new_run0 != NULL && new_run1 != NULL) {
            CHECK(new_run0->resource_id == 2u);
            CHECK(new_run1->resource_id == 1u);
            CHECK(new_run0->media_type != NULL &&
                  strcmp(new_run0->media_type, "image/png") == 0);
            CHECK(new_run0->image_size == new_png_size);
            CHECK(memcmp(new_run0->image_data, new_png, new_png_size) == 0);
            CHECK(new_run1->resource_id == 1u);
            CHECK(new_run1->image_size == old_png_size);
            CHECK(memcmp(new_run1->image_data, old_png, old_png_size) == 0);
            CHECK(new_run0->image_width == old_run0->image_width &&
                  new_run0->image_height == old_run0->image_height);
            CHECK(new_run0->bbox[0] == old_run0->bbox[0] &&
                  new_run0->bbox[1] == old_run0->bbox[1] &&
                  new_run0->bbox[2] == old_run0->bbox[2] &&
                  new_run0->bbox[3] == old_run0->bbox[3]);
        }
    }
    status = qw_pdf_paged_read_page(package, 1u, &page1, report);
    CHECK(status == QW_STATUS_OK && page1 != NULL);
    CHECK(qw_pdf_paged_page_info(page1, &info) == QW_STATUS_OK);
    CHECK(info.page_revision == 1u && info.image_run_count == 2u);
    CHECK(qw_pdf_paged_page_image(page1, 0u)->resource_id == 1u);
    CHECK(qw_pdf_paged_page_image(page1, 1u)->resource_id == 1u);
    CHECK(qw_pdf_paged_page_image(page1, 0u)->image_size == old_png_size);
    CHECK(memcmp(qw_pdf_paged_page_image(page1, 0u)->image_data, old_png,
                 old_png_size) == 0);
    qw_pdf_paged_page_destroy(page1);
    page1 = NULL;

    qw_report_reset(report);
    status = qw_pdf_paged_save(package, &saved, report);
    CHECK(status == QW_STATUS_OK);
    CHECK(saved.data != NULL && saved.size > 0u);
    CHECK(qw_pdf_paged_stats(package, &stats) == QW_STATUS_OK);
    CHECK(stats.pages_reencoded == 1u);
    CHECK(stats.pages_copied_on_save == 1u);
    CHECK(stats.resources_added == 1u);
    CHECK(stats.pages_replaced == 1u);
    CHECK(stats.resources_written_on_save >= 2u);
    CHECK(stats.bytes_written > 0u);
    status = qw_pdf_paged_save(package, &saved_again, report);
    CHECK(status == QW_STATUS_OK);
    CHECK(saved_again.size == saved.size);
    CHECK(saved_again.data != NULL && saved.data != NULL &&
          memcmp(saved_again.data, saved.data, saved.size) == 0);
    qw_buffer_free(&saved_again);
    qw_report_reset(report);
    status = qw_pdf_paged_open_memory(saved.data, saved.size, NULL,
                                      &saved_package, report);
    CHECK(status == QW_STATUS_OK && saved_package != NULL);
    if (saved_package != NULL) {
        const QwPdfPagedImageRun *sr0, *sr1;
        status = qw_pdf_paged_read_page(saved_package, 0u, &saved_page, report);
        CHECK(status == QW_STATUS_OK && saved_page != NULL);
        CHECK(qw_pdf_paged_page_info(saved_page, &info) == QW_STATUS_OK);
        CHECK(info.page_revision == 2u && info.image_run_count == 2u);
        sr0 = qw_pdf_paged_page_image(saved_page, 0u);
        sr1 = qw_pdf_paged_page_image(saved_page, 1u);
        CHECK(sr0 != NULL && sr1 != NULL);
        if (sr0 != NULL && sr1 != NULL) {
            CHECK(sr0->image_size == new_png_size);
            CHECK(memcmp(sr0->image_data, new_png, new_png_size) == 0);
            CHECK(sr0->resource_id == 2u);
            CHECK(sr1->resource_id == 1u);
            CHECK(sr1->image_size == old_png_size);
            CHECK(memcmp(sr1->image_data, old_png, old_png_size) == 0);
        }
        qw_pdf_paged_page_destroy(saved_page);
        saved_page = NULL;
        status = qw_pdf_paged_read_page(saved_package, 1u, &saved_page, report);
        CHECK(status == QW_STATUS_OK && saved_page != NULL);
        CHECK(qw_pdf_paged_page_info(saved_page, &info) == QW_STATUS_OK);
        CHECK(info.page_revision == 1u);
        CHECK(qw_pdf_paged_page_image(saved_page, 0u)->resource_id == 1u);
        CHECK(qw_pdf_paged_page_image(saved_page, 1u)->resource_id == 1u);
        qw_pdf_paged_close(saved_package);
        saved_package = NULL;
    }
    qw_pdf_paged_close(package);
    package = NULL;
    CHECK(qw_pdf_paged_page_image(old_page, 0u)->resource_id == 1u);
    CHECK(qw_pdf_paged_page_image(old_page, 0u)->image_size == old_png_size);
    CHECK(memcmp(qw_pdf_paged_page_image(old_page, 0u)->image_data, old_png,
                 old_png_size) == 0);
    qw_buffer_free(&saved);

done:
    if (package != NULL) qw_pdf_paged_close(package);
    if (saved_package != NULL) qw_pdf_paged_close(saved_package);
    qw_pdf_paged_page_destroy(old_page);
    qw_pdf_paged_page_destroy(edited_page);
    qw_pdf_paged_page_destroy(page1);
    qw_pdf_paged_page_destroy(saved_page);
    qwpng_free(rgb);
    free(gray);
    free(new_png);
    legacy_close(&legacy);
    qw_report_destroy(report);
    qw_buffer_free(&project);
    free(pdf);
}

static void test_rfc_all_pages_and_resource_dedup(void) {
    const char *fixture = QW_PDF_PAGED_RFC;
    size_t pdf_size = 0u;
    uint8_t *pdf = read_file(fixture, &pdf_size);
    LegacyPdf legacy;
    QwBuffer project;
    QwPdfPagedBuildStats build_stats;
    QwReport *report = qw_report_create();
    QwPdfPagedPackage *package = NULL;
    QwPdfPagedStats stats;
    QwStatus status;
    uint32_t page_index;
    uint32_t total_runs = 0u;
    uint64_t total_text_bytes = 0u, total_image_bytes = 0u;
    memset(&legacy, 0, sizeof(legacy));
    memset(&build_stats, 0, sizeof(build_stats));
    CHECK(pdf != NULL && report != NULL);
    if (pdf == NULL || report == NULL) {
        free(pdf);
        qw_report_destroy(report);
        return;
    }
    CHECK(legacy_open(&legacy, pdf, pdf_size));
    status = qw_pdf_paged_build(pdf, pdf_size, NULL, &project, &build_stats,
                                report);
    CHECK(status == QW_STATUS_OK);
    CHECK(build_stats.pages == 114u);
    CHECK(build_stats.text_runs == 109421u);
    CHECK(build_stats.image_runs == 115u);
    CHECK(build_stats.resources == 2u);
    CHECK(build_stats.duplicate_resources == 113u);
    CHECK(build_stats.fallback_pages == 0u);
    CHECK(build_stats.text_bytes == 407418u);
    if (status != QW_STATUS_OK) goto done;
    status = qw_pdf_paged_open_memory(project.data, project.size, NULL,
                                      &package, report);
    CHECK(status == QW_STATUS_OK && package != NULL);
    if (package == NULL) goto done;
    for (page_index = 0u; page_index < 114u; page_index++) {
        QwPdfPagedPage *page = NULL;
        uint32_t runs = 0u;
        uint64_t text_bytes = 0u, image_bytes = 0u;
        status = qw_pdf_paged_read_page(package, page_index, &page, report);
        CHECK(status == QW_STATUS_OK && page != NULL);
        if (page == NULL) break;
        compare_page_with_legacy(&legacy, page_index, page, &runs,
                                 &text_bytes, &image_bytes);
        total_runs += runs;
        total_text_bytes += text_bytes;
        total_image_bytes += image_bytes;
        qw_pdf_paged_page_destroy(page);
    }
    CHECK(total_runs == 109536u);
    CHECK(total_text_bytes == 407418u);
    CHECK(total_image_bytes == 653635u);
    CHECK(qw_pdf_paged_stats(package, &stats) == QW_STATUS_OK);
    CHECK(stats.page_count == 114u && stats.resource_count == 2u);
    CHECK(stats.pages_loaded == 114u && stats.pages_decoded == 114u);
    CHECK(stats.resources_loaded == 2u);
    CHECK(stats.resource_bytes_loaded == 5733u + 73u);
    CHECK(stats.cache_hits == 113u);
    CHECK(stats.cache_misses == 116u);
    CHECK(stats.pages_failed == 0u);
    qw_pdf_paged_close(package);
    package = NULL;
    qw_buffer_free(&project);

done:
    if (package != NULL) qw_pdf_paged_close(package);
    legacy_close(&legacy);
    qw_report_destroy(report);
    qw_buffer_free(&project);
    free(pdf);
}

static void test_image_pages_order_and_fallback_shape(void) {
    const char *fixture = QW_PDF_PAGED_IMAGE;
    size_t pdf_size = 0u;
    uint8_t *pdf = read_file(fixture, &pdf_size);
    LegacyPdf legacy;
    QwBuffer project;
    QwPdfPagedBuildStats build_stats;
    QwReport *report = qw_report_create();
    QwPdfPagedPackage *package = NULL;
    QwStatus status;
    memset(&legacy, 0, sizeof(legacy));
    memset(&build_stats, 0, sizeof(build_stats));
    CHECK(pdf != NULL && report != NULL);
    if (pdf == NULL || report == NULL) {
        free(pdf);
        qw_report_destroy(report);
        return;
    }
    CHECK(legacy_open(&legacy, pdf, pdf_size));
    status = qw_pdf_paged_build(pdf, pdf_size, NULL, &project, &build_stats,
                                report);
    CHECK(status == QW_STATUS_OK);
    CHECK(build_stats.pages == 1u);
    CHECK(build_stats.image_runs == 2u);
    CHECK(build_stats.text_runs == 0u);
    CHECK(build_stats.resources >= 1u);
    CHECK(build_stats.fallback_pages == 0u);
    if (status != QW_STATUS_OK) goto done;
    status = qw_pdf_paged_open_memory(project.data, project.size, NULL,
                                      &package, report);
    CHECK(status == QW_STATUS_OK && package != NULL);
    if (package != NULL) {
        uint32_t page_index;
        for (page_index = 0u; page_index < 1u; page_index++) {
            QwPdfPagedPage *page = NULL;
            status = qw_pdf_paged_read_page(package, page_index, &page, report);
            CHECK(status == QW_STATUS_OK && page != NULL);
            if (page != NULL) {
                compare_page_with_legacy(&legacy, page_index, page, NULL,
                                         NULL, NULL);
                qw_pdf_paged_page_destroy(page);
            }
        }
        qw_pdf_paged_close(package);
        package = NULL;
    }
    qw_buffer_free(&project);

done:
    if (package != NULL) qw_pdf_paged_close(package);
    legacy_close(&legacy);
    qw_report_destroy(report);
    qw_buffer_free(&project);
    free(pdf);
}

static void test_fallback_page_report_and_marker(void) {
    const char *fixture = QW_PDF_PAGED_FALLBACK;
    size_t pdf_size = 0u;
    uint8_t *pdf = read_file(fixture, &pdf_size);
    QwBuffer project;
    QwPdfPagedBuildStats build_stats;
    QwReport *report = qw_report_create();
    QwPdfPagedPackage *package = NULL;
    QwPdfPagedPage *page = NULL;
    QwPdfPagedPageInfo info;
    QwStatus status;
    size_t order_count = 99u;
    const QwWarning *warning;
    memset(&build_stats, 0, sizeof(build_stats));
    CHECK(pdf != NULL && report != NULL);
    if (pdf == NULL || report == NULL) {
        free(pdf);
        qw_report_destroy(report);
        return;
    }
    status = qw_pdf_paged_build(pdf, pdf_size, NULL, &project, &build_stats,
                                report);
    CHECK(status == QW_STATUS_OK);
    CHECK(build_stats.pages == 1u);
    CHECK(build_stats.fallback_pages == 1u);
    CHECK(build_stats.text_runs == 0u && build_stats.image_runs == 0u);
    CHECK(build_stats.resources == 0u);
    CHECK(qw_report_failed(report) == 0);
    CHECK(qw_report_warning_count(report) >= 1u);
    warning = qw_report_warning(report, 0u);
    CHECK(warning != NULL && warning->code != NULL &&
          strcmp(warning->code, "pdf/paged_page_fallback") == 0);
    CHECK(warning != NULL && warning->message != NULL &&
          strstr(warning->message, "no supported encoded payload") != NULL);
    if (status != QW_STATUS_OK) goto done;
    status = qw_pdf_paged_open_memory(project.data, project.size, NULL,
                                      &package, report);
    CHECK(status == QW_STATUS_OK && package != NULL);
    if (package != NULL) {
        status = qw_pdf_paged_read_page(package, 0u, &page, report);
        CHECK(status == QW_STATUS_OK && page != NULL);
        if (page != NULL) {
            CHECK(qw_pdf_paged_page_info(page, &info) == QW_STATUS_OK);
            CHECK(info.is_fallback == 1u);
            CHECK(info.run_count == 0u && info.text_run_count == 0u &&
                  info.image_run_count == 0u);
            CHECK(qw_pdf_paged_page_fallback_reason(page) != NULL &&
                  strstr(qw_pdf_paged_page_fallback_reason(page),
                         "no supported encoded payload") != NULL);
            CHECK(qw_pdf_paged_page_order(page, &order_count) == NULL &&
                  order_count == 0u);
            CHECK(qw_pdf_paged_page_run(page, 0u) == NULL);
            CHECK(qw_pdf_paged_page_image(page, 0u) == NULL);
            qw_report_reset(report);
            status = qw_pdf_paged_replace_image(package, 0u, 0u, "image/png",
                                                (const uint8_t *)"x", 1u,
                                                report);
            CHECK(status == QW_STATUS_ERR_UNSUPPORTED);
            CHECK(report_code_is(report, "pdf/paged_page_unsupported"));
            qw_pdf_paged_page_destroy(page);
        }
        qw_pdf_paged_close(package);
        package = NULL;
    }
    qw_buffer_free(&project);

done:
    if (package != NULL) qw_pdf_paged_close(package);
    qw_report_destroy(report);
    qw_buffer_free(&project);
    free(pdf);
}

static void test_captured_render_resources_and_cow(void) {
    const char *fixture = QW_PDF_PAGED_SHARED_TWO;
    size_t pdf_size = 0u, saved_size = 0u;
    uint8_t *pdf = read_file(fixture, &pdf_size);
    QwBuffer project, saved1, saved2, saved_final, fallback_project;
    QwBuffer fallback_saved;
    QwReport *report = qw_report_create();
    QwPdfPagedPackage *package = NULL, *reopened = NULL, *fallback = NULL;
    QwPdfPagedPackage *fallback_again = NULL;
    QwPdfPagedPage *old0 = NULL, *page0 = NULL, *page1 = NULL;
    QwPdfPagedPage *page0_final = NULL, *page1_final = NULL;
    QwPdfPagedPage *fallback_page = NULL, *fallback_again_page = NULL;
    const QwPdfPagedImageRun *old_image;
    QwPdfPagedPageInfo info;
    QwPdfPagedRender render;
    QwPdfPagedStats stats;
    QwStatus status;
    uint8_t surface[24], surface2[24], fallback_surface[8];
    uint32_t first_render_id = 0u;
    size_t index;
    memset(&project, 0, sizeof(project));
    memset(&saved1, 0, sizeof(saved1));
    memset(&saved2, 0, sizeof(saved2));
    memset(&saved_final, 0, sizeof(saved_final));
    memset(&fallback_project, 0, sizeof(fallback_project));
    memset(&fallback_saved, 0, sizeof(fallback_saved));
    for (index = 0u; index < sizeof(surface); index++) {
        surface[index] = (uint8_t)(index * 7u + 3u);
        surface2[index] = (uint8_t)(255u - index * 5u);
    }
    for (index = 0u; index < sizeof(fallback_surface); index++)
        fallback_surface[index] = (uint8_t)(index * 11u + 1u);
    CHECK(pdf != NULL && report != NULL);
    if (pdf == NULL || report == NULL) goto done;
    status = qw_pdf_paged_build(pdf, pdf_size, NULL, &project, NULL, report);
    CHECK(status == QW_STATUS_OK);
    if (status != QW_STATUS_OK) goto done;
    status = qw_pdf_paged_open_memory(project.data, project.size, NULL,
                                      &package, report);
    CHECK(status == QW_STATUS_OK && package != NULL);
    if (package == NULL) goto done;
    status = qw_pdf_paged_read_page(package, 0u, &old0, report);
    CHECK(status == QW_STATUS_OK && old0 != NULL);
    if (old0 == NULL) goto done;
    old_image = qw_pdf_paged_page_image(old0, 0u);
    CHECK(old_image != NULL);
    if (old_image == NULL) goto done;
    CHECK(qw_pdf_paged_page_render(old0, &render) == QW_STATUS_OK);
    CHECK(render.pixels == NULL && render.pixel_bytes == 0u &&
          render.resource_id == 0u);
    CHECK(qw_pdf_paged_page_render(old0, NULL) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(qw_pdf_paged_page_render(NULL, &render) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    /* Attach one opaque captured RGBA surface to page 0. */
    status = qw_pdf_paged_attach_render(
        package, 0u, 3u, 2u, surface, sizeof(surface), 0.25,
        QW_PDF_PAGED_RENDER_PURPOSE_VIEW, report);
    CHECK(status == QW_STATUS_OK);
    CHECK(qw_pdf_paged_stats(package, &stats) == QW_STATUS_OK);
    CHECK(stats.resources_added == 1u && stats.pages_replaced == 1u);
    status = qw_pdf_paged_read_page(package, 0u, &page0, report);
    CHECK(status == QW_STATUS_OK && page0 != NULL);
    if (page0 != NULL) {
        CHECK(qw_pdf_paged_page_info(page0, &info) == QW_STATUS_OK);
        CHECK(info.page_revision == 2u && info.text_run_count == 0u &&
              info.image_run_count == 2u && info.run_count == 2u);
        CHECK(info.render_resource_id != 0u);
        first_render_id = info.render_resource_id;
        CHECK(qw_pdf_paged_page_render(page0, &render) == QW_STATUS_OK);
        CHECK(render.width == 3u && render.height == 2u &&
              render.pixel_format == QW_PDF_PAGED_RENDER_FORMAT_RGBA8 &&
              render.resource_id == first_render_id &&
              render.purpose == QW_PDF_PAGED_RENDER_PURPOSE_VIEW &&
              render.scale == 0.25 && render.pixel_bytes == sizeof(surface) &&
              render.pixels != NULL &&
              memcmp(render.pixels, surface, sizeof(surface)) == 0);
        CHECK(qw_pdf_paged_page_image(page0, 0u) != NULL &&
              qw_pdf_paged_page_image(page0, 0u)->resource_id == 1u &&
              qw_pdf_paged_page_image(page0, 0u)->image_size ==
                  old_image->image_size &&
              memcmp(qw_pdf_paged_page_image(page0, 0u)->image_data,
                     old_image->image_data, old_image->image_size) == 0);
    }
    /* Old snapshot and unrelated page did not gain/change a render. */
    CHECK(qw_pdf_paged_page_render(old0, &render) == QW_STATUS_OK);
    CHECK(render.pixels == NULL && old_image->resource_id == 1u);
    status = qw_pdf_paged_read_page(package, 1u, &page1, report);
    CHECK(status == QW_STATUS_OK && page1 != NULL);
    if (page1 != NULL) {
        CHECK(qw_pdf_paged_page_info(page1, &info) == QW_STATUS_OK);
        CHECK(info.page_revision == 1u && info.render_resource_id == 0u);
        CHECK(qw_pdf_paged_page_render(page1, &render) == QW_STATUS_OK);
        CHECK(render.pixels == NULL);
    }
    status = qw_pdf_paged_save(package, &saved1, report);
    CHECK(status == QW_STATUS_OK && saved1.size > 0u);
    status = qw_pdf_paged_save(package, &saved2, report);
    CHECK(status == QW_STATUS_OK && saved2.size == saved1.size &&
          memcmp(saved1.data, saved2.data, saved1.size) == 0);
    /* Cold reopen: page reads pull both image and type-3 render resources. */
    status = qw_pdf_paged_open_memory(saved1.data, saved1.size, NULL,
                                      &reopened, report);
    CHECK(status == QW_STATUS_OK && reopened != NULL);
    if (reopened != NULL) {
        QwPdfPagedPage *saved_page0 = NULL;
        status = qw_pdf_paged_read_page(reopened, 0u, &saved_page0, report);
        CHECK(status == QW_STATUS_OK && saved_page0 != NULL);
        if (saved_page0 != NULL) {
            CHECK(qw_pdf_paged_page_render(saved_page0, &render) ==
                  QW_STATUS_OK);
            CHECK(render.resource_id == first_render_id &&
                  render.pixels != NULL &&
                  memcmp(render.pixels, surface, sizeof(surface)) == 0);
            qw_pdf_paged_page_destroy(saved_page0);
        }
        CHECK(qw_pdf_paged_stats(reopened, &stats) == QW_STATUS_OK);
        CHECK(stats.resource_count == 2u && stats.pages_loaded == 1u &&
              stats.resources_loaded == 2u && stats.pages_decoded == 1u &&
              stats.resource_bytes_loaded ==
                  old_image->image_size + sizeof(surface) +
                      QW_PDF_PAGED_RENDER_HEADER_BYTES);
        qw_pdf_paged_close(reopened);
        reopened = NULL;
    }
    /* The identical surface on page 1 reuses the same type-3 resource. */
    status = qw_pdf_paged_attach_render(
        package, 1u, 3u, 2u, surface, sizeof(surface), 0.25,
        QW_PDF_PAGED_RENDER_PURPOSE_VIEW, report);
    CHECK(status == QW_STATUS_OK);
    CHECK(qw_pdf_paged_stats(package, &stats) == QW_STATUS_OK);
    CHECK(stats.resources_added == 1u && stats.pages_replaced == 2u);
    /* A different capture on page 0 appends one new type-3 resource only. */
    status = qw_pdf_paged_attach_render(
        package, 0u, 3u, 2u, surface2, sizeof(surface2), 2.0,
        QW_PDF_PAGED_RENDER_PURPOSE_PRINT, report);
    CHECK(status == QW_STATUS_OK);
    CHECK(qw_pdf_paged_stats(package, &stats) == QW_STATUS_OK);
    CHECK(stats.resources_added == 2u && stats.pages_replaced == 3u);
    status = qw_pdf_paged_read_page(package, 0u, &page0_final, report);
    CHECK(status == QW_STATUS_OK && page0_final != NULL);
    status = qw_pdf_paged_read_page(package, 1u, &page1_final, report);
    CHECK(status == QW_STATUS_OK && page1_final != NULL);
    if (page0_final != NULL && page1_final != NULL) {
        QwPdfPagedRender render0, render1;
        QwPdfPagedPageInfo info0, info1;
        CHECK(qw_pdf_paged_page_info(page0_final, &info0) == QW_STATUS_OK);
        CHECK(qw_pdf_paged_page_info(page1_final, &info1) == QW_STATUS_OK);
        CHECK(info0.page_revision == 3u && info1.page_revision == 2u);
        CHECK(info0.render_resource_id != 0u &&
              info1.render_resource_id == first_render_id &&
              info0.render_resource_id != info1.render_resource_id);
        CHECK(qw_pdf_paged_page_render(page0_final, &render0) ==
              QW_STATUS_OK);
        CHECK(qw_pdf_paged_page_render(page1_final, &render1) ==
              QW_STATUS_OK);
        CHECK(render0.scale == 2.0 &&
              render0.purpose == QW_PDF_PAGED_RENDER_PURPOSE_PRINT &&
              render0.pixels != NULL &&
              memcmp(render0.pixels, surface2, sizeof(surface2)) == 0);
        CHECK(render1.pixels != NULL &&
              memcmp(render1.pixels, surface, sizeof(surface)) == 0);
    }
    /* Image replacement on a rendered page keeps its type-3 dependency. */
    status = qw_pdf_paged_replace_image(
        package, 0u, 0u, "image/png", old_image->image_data,
        old_image->image_size, report);
    CHECK(status == QW_STATUS_OK);
    {
        QwPdfPagedPage *after_image = NULL;
        status = qw_pdf_paged_read_page(package, 0u, &after_image, report);
        CHECK(status == QW_STATUS_OK && after_image != NULL);
        if (after_image != NULL) {
            CHECK(qw_pdf_paged_page_info(after_image, &info) == QW_STATUS_OK);
            CHECK(info.page_revision == 4u &&
                  info.render_resource_id != 0u &&
                  info.render_resource_id != first_render_id &&
                  info.image_run_count == 2u);
            CHECK(qw_pdf_paged_page_render(after_image, &render) ==
                  QW_STATUS_OK);
            CHECK(render.pixels != NULL &&
                  memcmp(render.pixels, surface2, sizeof(surface2)) == 0);
            qw_pdf_paged_page_destroy(after_image);
        }
    }
    status = qw_pdf_paged_save(package, &saved_final, report);
    CHECK(status == QW_STATUS_OK && saved_final.size > 0u);
    saved_size = saved_final.size;
    CHECK(saved_size > saved1.size);
    status = qw_pdf_paged_open_memory(saved_final.data, saved_final.size, NULL,
                                      &reopened, report);
    CHECK(status == QW_STATUS_OK && reopened != NULL);
    if (reopened != NULL) {
        QwPdfPagedPage *final0 = NULL, *final1 = NULL;
        QwPdfPagedRender render0, render1;
        QwPdfPagedPageInfo info0, info1;
        status = qw_pdf_paged_read_page(reopened, 0u, &final0, report);
        CHECK(status == QW_STATUS_OK && final0 != NULL);
        status = qw_pdf_paged_read_page(reopened, 1u, &final1, report);
        CHECK(status == QW_STATUS_OK && final1 != NULL);
        if (final0 != NULL && final1 != NULL) {
            CHECK(qw_pdf_paged_page_info(final0, &info0) == QW_STATUS_OK);
            CHECK(qw_pdf_paged_page_info(final1, &info1) == QW_STATUS_OK);
            CHECK(info0.page_revision == 4u && info1.page_revision == 2u);
            CHECK(qw_pdf_paged_page_render(final0, &render0) == QW_STATUS_OK);
            CHECK(qw_pdf_paged_page_render(final1, &render1) == QW_STATUS_OK);
            CHECK(render0.pixels != NULL &&
                  memcmp(render0.pixels, surface2, sizeof(surface2)) == 0 &&
                  render1.pixels != NULL &&
                  memcmp(render1.pixels, surface, sizeof(surface)) == 0);
        }
        CHECK(qw_pdf_paged_stats(reopened, &stats) == QW_STATUS_OK);
        CHECK(stats.resource_count == 3u);
        qw_pdf_paged_page_destroy(final0);
        qw_pdf_paged_page_destroy(final1);
        qw_pdf_paged_close(reopened);
        reopened = NULL;
    }
    /* Invalid captures are rejected before mutation; snapshot stays intact. */
    status = qw_pdf_paged_attach_render(package, 0u, 0u, 2u, surface,
                                        sizeof(surface), 1.0,
                                        QW_PDF_PAGED_RENDER_PURPOSE_VIEW,
                                        report);
    CHECK(status == QW_STATUS_ERR_INVALID_ARGUMENT);
    status = qw_pdf_paged_attach_render(package, 0u, 3u, 2u, surface, 23u, 1.0,
                                        QW_PDF_PAGED_RENDER_PURPOSE_VIEW,
                                        report);
    CHECK(status == QW_STATUS_ERR_INVALID_ARGUMENT);
    status = qw_pdf_paged_attach_render(package, 0u, 3u, 2u, surface,
                                        sizeof(surface), NAN,
                                        QW_PDF_PAGED_RENDER_PURPOSE_VIEW,
                                        report);
    CHECK(status == QW_STATUS_ERR_INVALID_ARGUMENT);
    status = qw_pdf_paged_attach_render(package, 0u, 3u, 2u, surface,
                                        sizeof(surface), INFINITY,
                                        QW_PDF_PAGED_RENDER_PURPOSE_VIEW,
                                        report);
    CHECK(status == QW_STATUS_ERR_INVALID_ARGUMENT);
    status = qw_pdf_paged_attach_render(
        package, 0u, 3u, 2u, surface, sizeof(surface), 1.0,
        (QwPdfPagedRenderPurpose)3, report);
    CHECK(status == QW_STATUS_ERR_INVALID_ARGUMENT);
    status = qw_pdf_paged_attach_render(package, 9u, 3u, 2u, surface,
                                        sizeof(surface), 1.0,
                                        QW_PDF_PAGED_RENDER_PURPOSE_VIEW,
                                        report);
    CHECK(status == QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(report_code_is(report, "pdf/paged_page_out_of_range"));
    qw_pdf_paged_page_destroy(page0_final);
    page0_final = NULL;
    status = qw_pdf_paged_read_page(package, 0u, &page0_final, report);
    CHECK(status == QW_STATUS_OK && page0_final != NULL);
    if (page0_final != NULL) {
        CHECK(qw_pdf_paged_page_render(page0_final, &render) == QW_STATUS_OK);
        CHECK(render.pixels != NULL &&
              memcmp(render.pixels, surface2, sizeof(surface2)) == 0);
    }
    /* A fallback page can carry a render without losing its marker/reason. */
    {
        size_t fallback_size = 0u;
        uint8_t *fallback_pdf = read_file(QW_PDF_PAGED_FALLBACK, &fallback_size);
        CHECK(fallback_pdf != NULL);
        if (fallback_pdf != NULL) {
            status = qw_pdf_paged_build(fallback_pdf, fallback_size, NULL,
                                        &fallback_project, NULL, report);
            CHECK(status == QW_STATUS_OK);
            free(fallback_pdf);
            if (status == QW_STATUS_OK) {
                status = qw_pdf_paged_open_memory(fallback_project.data,
                                                  fallback_project.size, NULL,
                                                  &fallback, report);
                CHECK(status == QW_STATUS_OK && fallback != NULL);
            }
        }
    }
    if (fallback != NULL) {
        status = qw_pdf_paged_attach_render(
            fallback, 0u, 2u, 1u, fallback_surface, sizeof(fallback_surface),
            1.0, QW_PDF_PAGED_RENDER_PURPOSE_PRINT, report);
        CHECK(status == QW_STATUS_OK);
        status = qw_pdf_paged_read_page(fallback, 0u, &fallback_page, report);
        CHECK(status == QW_STATUS_OK && fallback_page != NULL);
        if (fallback_page != NULL) {
            CHECK(qw_pdf_paged_page_info(fallback_page, &info) == QW_STATUS_OK);
            CHECK(info.is_fallback == 1u && info.run_count == 0u &&
                  info.render_resource_id != 0u);
            CHECK(qw_pdf_paged_page_fallback_reason(fallback_page) != NULL &&
                  strstr(qw_pdf_paged_page_fallback_reason(fallback_page),
                         "no supported encoded payload") != NULL);
            CHECK(qw_pdf_paged_page_render(fallback_page, &render) ==
                  QW_STATUS_OK);
            CHECK(render.width == 2u && render.height == 1u &&
                  render.purpose == QW_PDF_PAGED_RENDER_PURPOSE_PRINT &&
                  render.pixels != NULL &&
                  memcmp(render.pixels, fallback_surface,
                         sizeof(fallback_surface)) == 0);
        }
        status = qw_pdf_paged_save(fallback, &fallback_saved, report);
        CHECK(status == QW_STATUS_OK && fallback_saved.size > 0u);
        if (status == QW_STATUS_OK) {
            status = qw_pdf_paged_open_memory(
                fallback_saved.data, fallback_saved.size, NULL, &fallback_again,
                report);
            CHECK(status == QW_STATUS_OK && fallback_again != NULL);
        }
        if (fallback_again != NULL) {
            status = qw_pdf_paged_read_page(fallback_again, 0u,
                                            &fallback_again_page, report);
            CHECK(status == QW_STATUS_OK && fallback_again_page != NULL);
            if (fallback_again_page != NULL) {
                CHECK(qw_pdf_paged_page_info(fallback_again_page, &info) ==
                      QW_STATUS_OK);
                CHECK(info.is_fallback == 1u && info.run_count == 0u &&
                      info.render_resource_id != 0u);
                CHECK(qw_pdf_paged_page_render(fallback_again_page, &render) ==
                      QW_STATUS_OK);
                CHECK(render.pixels != NULL &&
                      memcmp(render.pixels, fallback_surface,
                             sizeof(fallback_surface)) == 0);
                qw_pdf_paged_page_destroy(fallback_again_page);
                fallback_again_page = NULL;
            }
            CHECK(qw_pdf_paged_stats(fallback_again, &stats) == QW_STATUS_OK);
            CHECK(stats.resource_count == 1u && stats.resources_loaded == 1u);
            qw_pdf_paged_close(fallback_again);
            fallback_again = NULL;
        }
    }

done:
    if (package != NULL) qw_pdf_paged_close(package);
    if (reopened != NULL) qw_pdf_paged_close(reopened);
    if (fallback != NULL) qw_pdf_paged_close(fallback);
    if (fallback_again != NULL) qw_pdf_paged_close(fallback_again);
    qw_pdf_paged_page_destroy(old0);
    qw_pdf_paged_page_destroy(page0);
    qw_pdf_paged_page_destroy(page1);
    qw_pdf_paged_page_destroy(page0_final);
    qw_pdf_paged_page_destroy(page1_final);
    qw_pdf_paged_page_destroy(fallback_page);
    qw_pdf_paged_page_destroy(fallback_again_page);
    qw_buffer_free(&project);
    qw_buffer_free(&saved1);
    qw_buffer_free(&saved2);
    qw_buffer_free(&saved_final);
    qw_buffer_free(&fallback_project);
    qw_buffer_free(&fallback_saved);
    qw_report_destroy(report);
    free(pdf);
}

int main(void) {
    test_build_locality_and_failure_isolation();
    test_image_pages_order_and_fallback_shape();
    test_fallback_page_report_and_marker();
    test_shared_image_edit_and_save();
    test_rfc_all_pages_and_resource_dedup();
    test_captured_render_resources_and_cow();
    if (g_failures != 0) {
        fprintf(stderr, "pdf_paged_test: %d failures / %d checks\n",
                g_failures, g_checks);
        return 1;
    }
    printf("pdf_paged_test: %d checks passed\n", g_checks);
    return 0;
}
