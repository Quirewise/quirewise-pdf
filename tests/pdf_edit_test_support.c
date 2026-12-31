/* Shared helpers for the split pdf_edit_test executable. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf.h"
#include "quirewise/pdf/pdf_edit.h"
#include "pdf_edit_test_support.h"

int failures;

void check(int condition, const char *message) {
    if (!condition) {
        failures++;
        fprintf(stderr, "pdf_edit_test: %s\n", message);
    }
}


int output_init(QwTestOutput *output) {
    memset(output, 0, sizeof(*output));
    qw_buffer_init(&output->buffer);
    return qw_sink_memory(&output->buffer, &output->sink) == QW_STATUS_OK;
}

void output_close(QwTestOutput *output) {
    qw_sink_close(&output->sink);
    memset(&output->sink, 0, sizeof(output->sink));
}

void output_free(QwTestOutput *output) {
    qw_buffer_free(&output->buffer);
}

int read_file(const char *path, uint8_t **out_data,
                     size_t *out_size) {
    FILE *file;
    long length;
    uint8_t *data;
    *out_data = NULL;
    *out_size = 0u;
    file = fopen(path, "rb");
    if (file == NULL) {
        fprintf(stderr, "pdf_edit_test: cannot open %s\n", path);
        return 0;
    }
    if (fseek(file, 0L, SEEK_END) != 0) {
        fclose(file);
        return 0;
    }
    length = ftell(file);
    if (length < 0 || fseek(file, 0L, SEEK_SET) != 0) {
        fclose(file);
        return 0;
    }
    data = (uint8_t *)malloc((size_t)length != 0u ? (size_t)length : 1u);
    if (data == NULL) {
        fclose(file);
        return 0;
    }
    if ((size_t)length != 0u &&
        fread(data, 1u, (size_t)length, file) != (size_t)length) {
        free(data);
        fclose(file);
        return 0;
    }
    fclose(file);
    *out_data = data;
    *out_size = (size_t)length;
    return 1;
}

int bytes_equal(const uint8_t *a, size_t a_size, const uint8_t *b,
                       size_t b_size) {
    return a_size == b_size &&
           (a_size == 0u || memcmp(a, b, a_size) == 0);
}

int bytes_contain(const uint8_t *data, size_t size,
                         const char *needle) {
    size_t needle_size = strlen(needle);
    size_t index;
    if (needle_size == 0u || size < needle_size) {
        return 0;
    }
    for (index = 0u; index + needle_size <= size; index++) {
        if (memcmp(data + index, needle, needle_size) == 0) {
            return 1;
        }
    }
    return 0;
}

QwPdfEdit *open_editor(const uint8_t *data, size_t size,
                              QwReport *report) {
    QwPdfEdit *edit = NULL;
    if (qw_pdf_edit_open(data, size, NULL, report, &edit) != QW_STATUS_OK) {
        return NULL;
    }
    return edit;
}

QwPdfDocument *raw_open(const uint8_t *data, size_t size,
                               QwArena *arena) {
    QwSource source;
    QwPdfDocument *document = NULL;
    if (qw_source_memory(data, size, &source) != QW_STATUS_OK) {
        return NULL;
    }
    if (qw_pdf_open_ex(&source, NULL, 0, NULL, 0, arena, &document, NULL) !=
        QW_STATUS_OK) {
        qw_source_close(&source);
        return NULL;
    }
    qw_source_close(&source);
    return document;
}

size_t raw_count_image_xobjects(QwPdfDocument *document) {
    size_t count = 0u;
    size_t number;
    size_t limit = document->xref_capacity;
    if (document->max_object_seen + 1u > limit) {
        limit = document->max_object_seen + 1u;
    }
    for (number = 1u; number < limit; number++) {
        QwPdfObj ref;
        QwPdfObj *object;
        const char *subtype;
        memset(&ref, 0, sizeof(ref));
        ref.kind = QW_PDF_REF;
        ref.value.ref.number = (long long)number;
        object = qw_pdf_resolve(document, &ref);
        if (object == NULL || object->kind != QW_PDF_STREAM) {
            continue;
        }
        subtype = qw_pdf_obj_name(
            document, qw_pdf_stream_dict_get(document, object, "Subtype"));
        if (subtype != NULL && strcmp(subtype, "Image") == 0) {
            count++;
        }
    }
    return count;
}

int raw_page_image(QwPdfDocument *document, size_t page_index,
                          const char *name, uint8_t **out_data,
                          size_t *out_size) {
    const QwPdfPage *page = qw_pdf_page(document, page_index);
    QwPdfObj *resources;
    QwPdfObj *xobjects;
    QwPdfObj *image;
    QwBuffer decoded;
    QwError error;
    uint8_t *copy;
    *out_data = NULL;
    *out_size = 0u;
    if (page == NULL) {
        return 0;
    }
    resources = qw_pdf_resolve(document, page->resources);
    xobjects = qw_pdf_dict_get(document, resources, "XObject");
    image = qw_pdf_dict_get(document, xobjects, name);
    if (image == NULL || image->kind != QW_PDF_STREAM) {
        return 0;
    }
    qw_buffer_init(&decoded);
    qw_error_clear(&error);
    if (qw_pdf_stream_decode(document, image, &decoded, &error) !=
        QW_STATUS_OK) {
        qw_buffer_free(&decoded);
        return 0;
    }
    copy = (uint8_t *)malloc(decoded.size != 0u ? decoded.size : 1u);
    if (copy == NULL) {
        qw_buffer_free(&decoded);
        return 0;
    }
    if (decoded.size != 0u) {
        memcpy(copy, decoded.data, decoded.size);
    }
    *out_data = copy;
    *out_size = decoded.size;
    qw_buffer_free(&decoded);
    return 1;
}

long long raw_page_content_object(QwPdfDocument *document,
                                         size_t page_index) {
    const QwPdfPage *page = qw_pdf_page(document, page_index);
    QwPdfObj *contents;
    if (page == NULL) {
        return 0;
    }
    contents = qw_pdf_dict_get(document, page->dict, "Contents");
    contents = qw_pdf_resolve(document, contents);
    return contents != NULL ? contents->object_number : 0;
}

long long raw_page_resources_object(QwPdfDocument *document,
                                           size_t page_index) {
    const QwPdfPage *page = qw_pdf_page(document, page_index);
    QwPdfObj *resources;
    if (page == NULL) {
        return 0;
    }
    resources = qw_pdf_resolve(document, page->resources);
    return resources != NULL ? resources->object_number : 0;
}

long long raw_page_object(QwPdfDocument *document, size_t page_index) {
    const QwPdfPage *page = qw_pdf_page(document, page_index);
    return page != NULL && page->dict != NULL ? page->dict->object_number : 0;
}

uint8_t *raw_page_content_copy(QwPdfDocument *document,
                                      size_t page_index, size_t *out_size) {
    const QwPdfPage *page = qw_pdf_page(document, page_index);
    uint8_t *copy;
    *out_size = 0u;
    if (page == NULL) {
        return NULL;
    }
    copy = (uint8_t *)malloc(page->content.size != 0u ? page->content.size
                                                      : 1u);
    if (copy == NULL) {
        return NULL;
    }
    if (page->content.size != 0u) {
        memcpy(copy, page->content.data, page->content.size);
    }
    *out_size = page->content.size;
    return copy;
}

int report_has_error(const QwReport *report, const char *code) {
    const QwError *error = qw_report_error(report);
    return error != NULL && error->status != QW_STATUS_OK &&
           error->code[0] != '\0' && strcmp(error->code, code) == 0 &&
           error->message[0] != '\0';
}

int report_has_warning(const QwReport *report, const char *code) {
    size_t index;
    if (report == NULL) {
        return 0;
    }
    for (index = 0u; index < qw_report_warning_count(report); index++) {
        const QwWarning *warning = qw_report_warning(report, index);
        if (warning != NULL && warning->code != NULL &&
            strcmp(warning->code, code) == 0 && warning->message != NULL &&
            warning->message[0] != '\0') {
            return 1;
        }
    }
    return 0;
}

void expect_error(QwStatus status, QwReport *report,
                         const char *expected_status_name,
                         QwStatus expected_status, const char *code) {
    char message[256];
    const QwError *error = qw_report_error(report);
    snprintf(message, sizeof(message), "%s returns %s with code %s", code,
             expected_status_name, code);
    check(status == expected_status, message);
    snprintf(message, sizeof(message), "%s diagnostic code is %s (got %s)", code,
             code, error != NULL ? error->code : "(null)");
    check(report_has_error(report, code), message);
}

/* ---- expected image helpers (match tests/tools/make_edit_fixtures.py) ---- */

void expected_rgb_samples(uint8_t *out) {
    static const uint8_t special[8][3] = {
        {10, 20, 30},   {255, 0, 0}, {0, 255, 0},   {0, 0, 255},
        {255, 255, 255}, {0, 0, 0},  {128, 64, 32}, {1, 2, 3}};
    size_t index;
    for (index = 0u; index < 256u; index++) {
        size_t x = index % 16u;
        size_t y = index / 16u;
        if (index < 8u) {
            out[index * 3u + 0u] = special[index][0];
            out[index * 3u + 1u] = special[index][1];
            out[index * 3u + 2u] = special[index][2];
        } else {
            out[index * 3u + 0u] =
                (uint8_t)((x * 17u + y * 3u + 5u) % 256u);
            out[index * 3u + 1u] =
                (uint8_t)((y * 19u + x * 5u + 20u) % 256u);
            out[index * 3u + 2u] =
                (uint8_t)((x * 7u + y * 29u + 40u) % 256u);
        }
    }
}

void expected_gray8(uint8_t *out) {
    size_t y;
    size_t x;
    for (y = 0u; y < 8u; y++) {
        for (x = 0u; x < 8u; x++) {
            out[y * 8u + x] =
                (uint8_t)((x * 13u + y * 7u + (x + y) * 3u) % 256u);
        }
    }
}

int pixels_are_grayscale_rgb(const uint8_t *original,
                                    const uint8_t *got, size_t pixel_count) {
    size_t index;
    for (index = 0u; index < pixel_count; index++) {
        unsigned red = original[index * 3u + 0u];
        unsigned green = original[index * 3u + 1u];
        unsigned blue = original[index * 3u + 2u];
        uint8_t expected =
            (uint8_t)((77u * red + 150u * green + 29u * blue + 128u) >> 8);
        if (got[index * 3u + 0u] != expected ||
            got[index * 3u + 1u] != expected ||
            got[index * 3u + 2u] != expected) {
            return 0;
        }
    }
    return 1;
}

void check_draw_matches_change(const QwPdfEditDraw *draw,
                                      const QwPdfEditChange *change,
                                      const char *prefix) {
    char message[256];
    snprintf(message, sizeof(message), "%s edited draw id", prefix);
    check(draw->instance_id == change->instance_id, message);
    snprintf(message, sizeof(message), "%s edited draw page object", prefix);
    check(draw->page_object == change->new_page_object, message);
    snprintf(message, sizeof(message), "%s edited draw image object", prefix);
    check(draw->image_object == change->new_image_object, message);
    snprintf(message, sizeof(message), "%s edited draw content object", prefix);
    check(draw->content_object == change->new_content_object, message);
    snprintf(message, sizeof(message), "%s edited draw contents object",
             prefix);
    check(draw->contents_object == change->new_contents_object, message);
    snprintf(message, sizeof(message), "%s edited draw resources object",
             prefix);
    check(draw->resources_object == change->new_resources_object, message);
    snprintf(message, sizeof(message), "%s edited draw XObject dict object",
             prefix);
    check(draw->xobject_dict_object == change->new_xobject_dict_object,
          message);
    snprintf(message, sizeof(message), "%s edited draw resource name", prefix);
    check(draw->resource_name != NULL &&
              strcmp(draw->resource_name, change->new_resource_name) == 0,
          message);
    snprintf(message, sizeof(message), "%s edited draw offset", prefix);
    check(draw->content_offset == change->content_offset, message);
    snprintf(message, sizeof(message), "%s edited draw shared counts", prefix);
    check(draw->shared_draw_count == 1u && draw->shared_page_count == 1u,
          message);
}

void check_read_pixels(const QwPdfEdit *edit, uint64_t id,
                              const uint8_t *expected, size_t expected_size,
                              const char *message) {
    const uint8_t *pixels = NULL;
    size_t size = 0u;
    QwStatus status = qw_pdf_edit_read_pixels(edit, id, &pixels, &size, NULL);
    check(status == QW_STATUS_OK, message);
    check(pixels != NULL && size == expected_size &&
              bytes_equal(pixels, size, expected, expected_size),
          message);
}

/* ------------------------------------------------------------ test cases --- */
