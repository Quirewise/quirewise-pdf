/* M3 PDF-D1: editing model over parsed in-memory PDFs.
 *
 * Covers:
 *   - self-authored one-page fixture: two draws sharing one image XObject,
 *     edit only the second draw, first draw/pixels/image object preserved;
 *   - self-authored two-page fixture: both pages share one /Contents object,
 *     one resource dictionary and one image XObject (four direct image draws);
 *     edit one draw on one page and verify every unselected draw/page/object;
 *   - DeviceGray preservation and repeated copy-on-write edits on one page;
 *   - direct-draw enumeration boundaries (Form XObjects are not recursed,
 *     inline images are skipped, missing resources ignored) and explicit
 *     unsupported-image rejection with no mutation/output pollution;
 *   - independent historical PDFs (W3C simple-tounicode, RFC 2616) open and
 *     enumerate; unsupported edits report diagnostics;
 *   - existing DCT image fixture enumerates but rejects editing explicitly;
 *   - encrypted input is rejected at open.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf.h"
#include "quirewise/pdf/pdf_edit.h"

#ifndef QW_PDF_EDIT_FIXTURE_DIR
#  define QW_PDF_EDIT_FIXTURE_DIR "tests/fixtures/edit"
#endif
#ifndef QW_PDF_EDIT_SIMPLE
#  define QW_PDF_EDIT_SIMPLE "tests/fixtures/simple-tounicode.pdf"
#endif
#ifndef QW_PDF_EDIT_RFC
#  define QW_PDF_EDIT_RFC "tests/fixtures/real/pdf/rfc2616.pdf"
#endif
#ifndef QW_PDF_EDIT_JPEG
#  define QW_PDF_EDIT_JPEG "tests/fixtures/image-jpeg.pdf"
#endif
#ifndef QW_PDF_EDIT_ENCRYPTED
#  define QW_PDF_EDIT_ENCRYPTED "tests/fixtures/encrypted-rc4.pdf"
#endif

static int failures;

static void check(int condition, const char *message) {
    if (!condition) {
        failures++;
        fprintf(stderr, "pdf_edit_test: %s\n", message);
    }
}

typedef struct QwTestOutput {
    QwBuffer buffer;
    QwSink sink;
} QwTestOutput;

static int output_init(QwTestOutput *output) {
    memset(output, 0, sizeof(*output));
    qw_buffer_init(&output->buffer);
    return qw_sink_memory(&output->buffer, &output->sink) == QW_STATUS_OK;
}

static void output_close(QwTestOutput *output) {
    qw_sink_close(&output->sink);
    memset(&output->sink, 0, sizeof(output->sink));
}

static void output_free(QwTestOutput *output) {
    qw_buffer_free(&output->buffer);
}

static int read_file(const char *path, uint8_t **out_data,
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

static int bytes_equal(const uint8_t *a, size_t a_size, const uint8_t *b,
                       size_t b_size) {
    return a_size == b_size &&
           (a_size == 0u || memcmp(a, b, a_size) == 0);
}

static int bytes_contain(const uint8_t *data, size_t size,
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

static QwPdfEdit *open_editor(const uint8_t *data, size_t size,
                              QwReport *report) {
    QwPdfEdit *edit = NULL;
    if (qw_pdf_edit_open(data, size, NULL, report, &edit) != QW_STATUS_OK) {
        return NULL;
    }
    return edit;
}

static QwPdfDocument *raw_open(const uint8_t *data, size_t size,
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

static size_t raw_count_image_xobjects(QwPdfDocument *document) {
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

static int raw_page_image(QwPdfDocument *document, size_t page_index,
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

static long long raw_page_content_object(QwPdfDocument *document,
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

static long long raw_page_resources_object(QwPdfDocument *document,
                                           size_t page_index) {
    const QwPdfPage *page = qw_pdf_page(document, page_index);
    QwPdfObj *resources;
    if (page == NULL) {
        return 0;
    }
    resources = qw_pdf_resolve(document, page->resources);
    return resources != NULL ? resources->object_number : 0;
}

static long long raw_page_object(QwPdfDocument *document, size_t page_index) {
    const QwPdfPage *page = qw_pdf_page(document, page_index);
    return page != NULL && page->dict != NULL ? page->dict->object_number : 0;
}

static uint8_t *raw_page_content_copy(QwPdfDocument *document,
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

static int report_has_error(const QwReport *report, const char *code) {
    const QwError *error = qw_report_error(report);
    return error != NULL && error->status != QW_STATUS_OK &&
           error->code[0] != '\0' && strcmp(error->code, code) == 0 &&
           error->message[0] != '\0';
}

static int report_has_warning(const QwReport *report, const char *code) {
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

static void expect_error(QwStatus status, QwReport *report,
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

static void expected_rgb_samples(uint8_t *out) {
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

static void expected_gray8(uint8_t *out) {
    size_t y;
    size_t x;
    for (y = 0u; y < 8u; y++) {
        for (x = 0u; x < 8u; x++) {
            out[y * 8u + x] =
                (uint8_t)((x * 13u + y * 7u + (x + y) * 3u) % 256u);
        }
    }
}

static int pixels_are_grayscale_rgb(const uint8_t *original,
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

static void check_draw_matches_change(const QwPdfEditDraw *draw,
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

static void check_read_pixels(const QwPdfEdit *edit, uint64_t id,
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

static void test_one_page_shared_image(void) {
    uint8_t *input = NULL;
    size_t input_size = 0u;
    uint8_t *input_copy = NULL;
    QwReport *report;
    QwPdfEdit *edit;
    QwPdfEditDraw first;
    QwPdfEditDraw second;
    QwPdfEditDraw after_first;
    QwPdfEditDraw after_second;
    QwPdfEditChange change;
    uint8_t expected_rgb[16u * 16u * 3u];
    uint8_t expected_gray[16u * 16u * 3u];
    const uint8_t *original_pixels = NULL;
    size_t original_pixel_size = 0u;
    size_t original_content_size = 0u;
    uint8_t *original_content = NULL;
    QwArena *arena;
    QwPdfDocument *original_doc;
    QwPdfDocument *output_doc;
    QwTestOutput output;
    uint64_t id0;
    uint64_t id1;

    check(read_file(QW_PDF_EDIT_FIXTURE_DIR "/one-page-two-draws.pdf",
                    &input, &input_size),
          "open one-page fixture");
    input_copy = (uint8_t *)malloc(input_size != 0u ? input_size : 1u);
    check(input_copy != NULL && (input_size == 0u ||
                                 memcpy(input_copy, input, input_size) != NULL),
          "snapshot one-page input");
    report = qw_report_create();
    check(report != NULL, "create open report");
    edit = open_editor(input, input_size, report);
    check(edit != NULL, "editor opens one-page fixture");
    check(!qw_report_failed(report), "open has no errors");
    qw_report_destroy(report);
    if (edit == NULL) {
        free(input);
        free(input_copy);
        return;
    }
    check(qw_pdf_edit_page_count(edit) == 1u, "one page");
    check(qw_pdf_edit_draw_count(edit) == 2u, "two direct image draws");
    check(qw_pdf_edit_page_draw_count(edit, 0u) == 2u,
          "two draws on page 0");
    check(qw_pdf_edit_draw_at(edit, 0u, &first) == QW_STATUS_OK,
          "read draw 0");
    check(qw_pdf_edit_draw_at(edit, 1u, &second) == QW_STATUS_OK,
          "read draw 1");
    id0 = QW_PDF_EDIT_DRAW_ID(0u, 0u);
    id1 = QW_PDF_EDIT_DRAW_ID(0u, 1u);
    check(first.instance_id == id0 && second.instance_id == id1,
          "stable instance ids encode page and draw order");
    check(qw_pdf_edit_find_draw(edit, id1, &after_second) == QW_STATUS_OK &&
              after_second.instance_id == id1,
          "find draw by instance id");
    check(first.page_index == 0u && first.draw_index == 0u &&
              second.page_index == 0u && second.draw_index == 1u,
          "page/draw indices");
    check(first.resource_name != NULL &&
              strcmp(first.resource_name, "Im0") == 0 &&
              second.resource_name != NULL &&
              strcmp(second.resource_name, "Im0") == 0,
          "both draws use /Im0");
    check(first.image_object > 0 && first.image_object == second.image_object,
          "two draws share one image XObject object number");
    check(first.page_object > 0 && first.page_object == second.page_object &&
              first.page_object == second.page_object,
          "page object provenance");
    check(first.content_object > 0 &&
              first.content_object == second.content_object &&
              first.contents_object == first.content_object,
          "shared content stream provenance");
    check(first.resources_object > 0 && first.resources_object != 0 &&
              first.resources_object == second.resources_object &&
              first.xobject_dict_object > 0 &&
              first.xobject_dict_object == second.xobject_dict_object,
          "resources and XObject dictionary provenance");
    check(first.shared_draw_count == 2u && first.shared_page_count == 1u &&
              second.shared_draw_count == 2u &&
              second.shared_page_count == 1u,
          "sharing counts for shared image");
    check(first.width == 16u && first.height == 16u &&
              first.bits_per_component == 8 && first.components == 3 &&
              first.color_space != NULL &&
              strcmp(first.color_space, "DeviceRGB") == 0 && first.editable &&
              first.unsupported_reason == NULL,
          "draw 0 decoded image description");
    check(second.width == 16u && second.height == 16u &&
              second.editable && second.unsupported_reason == NULL,
          "draw 1 decoded image description");
    check(second.content_offset > first.content_offset && first.content_offset > 0u,
          "draw instruction offsets are ordered");

    expected_rgb_samples(expected_rgb);
    {
        const uint8_t *pixels = NULL;
        size_t pixel_size = 0u;
        check(qw_pdf_edit_read_pixels(edit, id0, &pixels, &pixel_size,
                                      NULL) == QW_STATUS_OK,
              "read draw 0 pixels");
        check(pixel_size == sizeof(expected_rgb) &&
                  pixels != NULL &&
                  bytes_equal(pixels, pixel_size, expected_rgb,
                              sizeof(expected_rgb)),
              "decoded RGB pixels match fixture");
        original_pixels = pixels;
        original_pixel_size = pixel_size;
    }
    check_read_pixels(edit, id1, expected_rgb, sizeof(expected_rgb),
                      "draw 1 originally has the same RGB pixels");

    /* Verify recorded offsets line up with the original decoded page content. */
    arena = qw_arena_create(8192);
    original_doc = raw_open(input, input_size, arena);
    check(original_doc != NULL, "raw parser opens original fixture");
    if (original_doc != NULL) {
        size_t content_size = 0u;
        uint8_t *content = raw_page_content_copy(original_doc, 0u,
                                                 &content_size);
        original_content = content;
        original_content_size = content_size;
        check(content != NULL && first.content_offset + 7u <= content_size &&
                  memcmp(content + first.content_offset, "/Im0 Do", 7u) == 0,
              "draw 0 offset points at /Im0 Do");
        check(content != NULL && second.content_offset + 7u <= content_size &&
                  memcmp(content + second.content_offset, "/Im0 Do", 7u) == 0,
              "draw 1 offset points at /Im0 Do");
        check(content != NULL && first.operator_offset + 2u <= content_size &&
                  memcmp(content + first.operator_offset, "Do", 2u) == 0 &&
                  second.operator_offset + 2u <= content_size &&
                  memcmp(content + second.operator_offset, "Do", 2u) == 0,
              "draw operator offsets point at Do");
        check(raw_count_image_xobjects(original_doc) == 1u,
              "original fixture has one image XObject");
        check(raw_page_content_object(original_doc, 0u) ==
                  first.content_object &&
                  raw_page_resources_object(original_doc, 0u) ==
                      first.resources_object,
              "editor provenance matches raw parsed object numbers");
    }
    check(qw_pdf_edit_write(edit, NULL, NULL) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "write rejects null sink");
    report = qw_report_create();
    memset(&change, 0, sizeof(change));
    check(qw_pdf_edit_grayscale(edit, id1, &change, report) == QW_STATUS_OK,
          "grayscale edit of second draw succeeds");
    check(!qw_report_failed(report), "successful edit has no report error");
    qw_report_destroy(report);
    check(change.instance_id == id1, "change reports edited instance id");
    check(change.new_resource_name[0] != '\0', "change reports new name");
    check(change.new_image_object > 0 && change.new_image_object != first.image_object,
          "edit creates a new image object");
    check(change.new_content_object > 0 &&
              change.new_content_object != first.content_object &&
              change.new_contents_object == change.new_content_object,
          "edit clones the single content stream");
    check(change.new_resources_object > 0 &&
              change.new_resources_object != first.resources_object &&
              change.new_xobject_dict_object > 0 &&
              change.new_xobject_dict_object != first.xobject_dict_object &&
              change.new_page_object > 0 &&
              change.new_page_object != first.page_object,
          "edit clones page resources, XObject dict and page dict");
    check(change.content_offset == second.content_offset &&
              change.new_resource_name[0] != '\0',
          "change keeps the Do token offset and names the new resource");

    check(qw_pdf_edit_draw_count(edit) == 2u,
          "draw count remains two after edit");
    check(qw_pdf_edit_find_draw(edit, id0, &after_first) == QW_STATUS_OK &&
              qw_pdf_edit_find_draw(edit, id1, &after_second) == QW_STATUS_OK,
          "ids stable after edit");
    check(after_first.image_object == first.image_object &&
              after_first.resource_name != NULL &&
              strcmp(after_first.resource_name, "Im0") == 0,
          "unselected draw keeps original image object and name");
    check(after_first.shared_draw_count == 1u &&
              after_first.shared_page_count == 1u,
          "original image is no longer shared after separating one draw");
    check(after_first.content_object == change.new_content_object &&
              after_first.page_object == change.new_page_object &&
              after_first.resources_object == change.new_resources_object &&
              after_first.xobject_dict_object == change.new_xobject_dict_object,
          "unselected draw on edited page uses cloned page-local objects");
    check_draw_matches_change(&after_second, &change, "one-page");
    check_read_pixels(edit, id0, expected_rgb, sizeof(expected_rgb),
                      "unselected draw pixels unchanged in editor");
    {
        const uint8_t *pixels = NULL;
        size_t pixel_size = 0u;
        check(qw_pdf_edit_read_pixels(edit, id1, &pixels, &pixel_size,
                                      NULL) == QW_STATUS_OK,
              "read edited draw pixels");
        check(pixel_size == sizeof(expected_gray) &&
                  pixels != NULL &&
                  pixels_are_grayscale_rgb(expected_rgb, pixels, 256u),
              "edited draw pixels follow grayscale formula");
        check(pixels != NULL && pixels[0] == 18u && pixels[1] == 18u &&
                  pixels[2] == 18u && pixels[3] == 77u &&
                  pixels[4] == 77u && pixels[5] == 77u &&
                  pixels[6] == 149u && pixels[7] == 149u &&
                  pixels[8] == 149u && pixels[9] == 29u &&
                  pixels[10] == 29u && pixels[11] == 29u &&
                  pixels[12] == 255u && pixels[13] == 255u &&
                  pixels[14] == 255u && pixels[15] == 0u &&
                  pixels[16] == 0u && pixels[17] == 0u &&
                  pixels[18] == 80u && pixels[19] == 80u &&
                  pixels[20] == 80u && pixels[21] == 2u &&
                  pixels[22] == 2u && pixels[23] == 2u,
              "grayscale formula known vectors");
        if (pixels != NULL) {
            memcpy(expected_gray, pixels, pixel_size);
        }
    }

    check(output_init(&output), "one-page output sink");
    report = qw_report_create();
    check(qw_pdf_edit_write(edit, &output.sink, report) == QW_STATUS_OK,
          "write edited one-page document");
    check(!qw_report_failed(report), "write report has no error");
    qw_report_destroy(report);
    output_close(&output);
    check(output.buffer.size > 0u &&
              memcmp(output.buffer.data, "%PDF-", 5u) == 0,
          "output has PDF header");
    check(bytes_equal(input, input_size, input_copy, input_size),
          "input bytes unchanged after editing (editor copied them)");

    /* Raw structural verification of the written file. */
    {
        QwArena *out_arena = qw_arena_create(8192);
        output_doc = raw_open(output.buffer.data, output.buffer.size,
                              out_arena);
        check(output_doc != NULL, "written one-page output parses");
        if (output_doc != NULL) {
            size_t content_size = 0u;
            uint8_t *content = raw_page_content_copy(output_doc, 0u,
                                                     &content_size);
            size_t name_len = strlen(change.new_resource_name);
            size_t expected_size =
                original_content_size - 4u + 1u + name_len;
            uint8_t *old_pixels = NULL;
            size_t old_pixel_size = 0u;
            uint8_t *new_pixels = NULL;
            size_t new_pixel_size = 0u;
            check(raw_count_image_xobjects(output_doc) == 2u,
                  "output contains original plus new image XObject");
            check(raw_page_image(output_doc, 0u, "Im0", &old_pixels,
                                 &old_pixel_size) &&
                      old_pixel_size == sizeof(expected_rgb) &&
                      bytes_equal(old_pixels, old_pixel_size, expected_rgb,
                                  sizeof(expected_rgb)),
                  "output /Im0 still resolves to unchanged original image");
            check(raw_page_image(output_doc, 0u, change.new_resource_name,
                                 &new_pixels, &new_pixel_size) &&
                      new_pixel_size == sizeof(expected_gray) &&
                      bytes_equal(new_pixels, new_pixel_size, expected_gray,
                                  sizeof(expected_gray)),
                  "output new resource resolves to grayscale image");
            check(content != NULL && original_content != NULL &&
                      content_size == expected_size,
                  "output content has replaced token length");
            if (content != NULL && original_content != NULL &&
                content_size == expected_size &&
                change.content_offset + 4u <= original_content_size &&
                change.content_offset <= content_size) {
                check(memcmp(content, original_content,
                             change.content_offset) == 0,
                      "output content prefix unchanged");
                check(content[change.content_offset] == '/' &&
                          memcmp(content + change.content_offset + 1u,
                                 change.new_resource_name, name_len) == 0,
                      "output content contains /NewName token");
                check(memcmp(content + change.content_offset + 1u + name_len,
                             original_content + change.content_offset + 4u,
                             original_content_size -
                                 change.content_offset - 4u) == 0,
                      "output content suffix unchanged");
            }
            free(old_pixels);
            free(new_pixels);
            free(content);
            qw_pdf_close(output_doc);
        }
        qw_arena_destroy(out_arena);
    }

    /* Reopen the written output with the editor. */
    report = qw_report_create();
    {
        QwPdfEdit *reopened =
            open_editor(output.buffer.data, output.buffer.size, report);
        check(reopened != NULL, "written one-page output reopens in editor");
        if (reopened != NULL) {
            QwPdfEditDraw a;
            QwPdfEditDraw b;
            check(qw_pdf_edit_page_count(reopened) == 1u &&
                      qw_pdf_edit_draw_count(reopened) == 2u,
                  "reopened draw count is two");
            check(qw_pdf_edit_draw_at(reopened, 0u, &a) == QW_STATUS_OK &&
                      qw_pdf_edit_draw_at(reopened, 1u, &b) ==
                          QW_STATUS_OK,
                  "reopened draws readable");
            check(a.instance_id == id0 && b.instance_id == id1,
                  "reopened ids stable");
            check(a.image_object != b.image_object &&
                      a.resource_name != NULL &&
                      strcmp(a.resource_name, "Im0") == 0 &&
                      b.resource_name != NULL &&
                      strcmp(b.resource_name, change.new_resource_name) == 0,
                  "reopened draws preserve old/new resource and image identity");
            check(a.shared_draw_count == 1u && b.shared_draw_count == 1u &&
                      a.shared_page_count == 1u && b.shared_page_count == 1u,
                  "reopened shared counts are one");
            check(a.page_object == b.page_object &&
                      a.content_object == b.content_object &&
                      a.resources_object == b.resources_object &&
                      a.xobject_dict_object == b.xobject_dict_object &&
                      a.page_object > 0,
                  "reopened draws share the page-local cloned objects");
            check(a.editable && b.editable, "reopened draws editable");
            check(a.content_offset == first.content_offset &&
                      b.content_offset == second.content_offset,
                  "reopened content offsets");
            check_read_pixels(reopened, id0, expected_rgb,
                              sizeof(expected_rgb),
                              "reopened unselected pixels unchanged");
            check_read_pixels(reopened, id1, expected_gray,
                              sizeof(expected_gray),
                              "reopened edited pixels grayscale");
            qw_pdf_edit_close(reopened);
        }
    }
    qw_report_destroy(report);

    (void)original_pixels;
    (void)original_pixel_size;
    free(input);
    free(input_copy);
    free(original_content);
    output_free(&output);
    if (original_doc != NULL) {
        qw_pdf_close(original_doc);
    }
    qw_arena_destroy(arena);
    qw_pdf_edit_close(edit);
}

static void test_two_pages_shared(void) {
    uint8_t *input = NULL;
    size_t input_size = 0u;
    uint8_t *input_copy = NULL;
    QwReport *report;
    QwPdfEdit *edit;
    QwPdfEditDraw draw[4];
    QwPdfEditDraw after[4];
    QwPdfEditChange change;
    uint8_t expected_rgb[16u * 16u * 3u];
    uint8_t expected_gray[16u * 16u * 3u];
    QwArena *arena;
    QwPdfDocument *original_doc = NULL;
    QwTestOutput baseline;
    QwTestOutput output;
    uint64_t original_image;
    uint64_t new_image;
    uint64_t edited_id = QW_PDF_EDIT_DRAW_ID(0u, 1u);
    size_t original_content_size = 0u;
    uint8_t *original_content = NULL;
    size_t original_page1_content_size = 0u;
    uint8_t *original_page1_content = NULL;
    size_t index;

    check(read_file(QW_PDF_EDIT_FIXTURE_DIR "/two-pages-shared.pdf",
                    &input, &input_size),
          "open two-page shared fixture");
    input_copy = (uint8_t *)malloc(input_size != 0u ? input_size : 1u);
    check(input_copy != NULL && (input_size == 0u ||
                                 memcpy(input_copy, input, input_size) != NULL),
          "snapshot two-page input");
    report = qw_report_create();
    edit = open_editor(input, input_size, report);
    check(edit != NULL, "editor opens two-page fixture");
    check(!qw_report_failed(report), "two-page open has no errors");
    qw_report_destroy(report);
    if (edit == NULL) {
        free(input);
        free(input_copy);
        return;
    }
    check(qw_pdf_edit_page_count(edit) == 2u, "two pages");
    check(qw_pdf_edit_draw_count(edit) == 4u,
          "four direct image draws in total");
    check(qw_pdf_edit_page_draw_count(edit, 0u) == 2u &&
              qw_pdf_edit_page_draw_count(edit, 1u) == 2u,
          "two draws per page");
    for (index = 0u; index < 4u; index++) {
        check(qw_pdf_edit_draw_at(edit, index, &draw[index]) == QW_STATUS_OK,
              "read shared draw");
        check(draw[index].page_index == index / 2u &&
                  draw[index].draw_index == index % 2u &&
                  draw[index].instance_id ==
                      QW_PDF_EDIT_DRAW_ID(index / 2u, index % 2u),
              "shared draw index/id provenance");
    }
    check(draw[0].image_object > 0 &&
              draw[0].image_object == draw[1].image_object &&
              draw[0].image_object == draw[2].image_object &&
              draw[0].image_object == draw[3].image_object,
          "all four draws reference one image XObject");
    check(draw[0].shared_draw_count == 4u &&
              draw[0].shared_page_count == 2u &&
              draw[3].shared_draw_count == 4u &&
              draw[3].shared_page_count == 2u,
          "shared image counts are four draws / two pages");
    check(draw[0].content_object > 0 &&
              draw[0].content_object == draw[1].content_object &&
              draw[0].content_object == draw[2].content_object &&
              draw[0].content_object == draw[3].content_object &&
              draw[0].contents_object == draw[0].content_object,
          "both pages share one content stream object");
    check(draw[0].resources_object > 0 &&
              draw[0].resources_object == draw[3].resources_object &&
              draw[0].xobject_dict_object > 0 &&
              draw[0].xobject_dict_object == draw[3].xobject_dict_object,
          "both pages share one resources and one XObject dictionary");
    check(draw[0].page_object > 0 &&
              draw[2].page_object > 0 &&
              draw[0].page_object != draw[2].page_object,
          "pages have distinct page dictionary objects");
    check(draw[0].editable && draw[3].editable &&
              draw[0].color_space != NULL &&
              strcmp(draw[0].color_space, "DeviceRGB") == 0,
          "shared Flate image is decoded for editing");
    original_image = (uint64_t)draw[0].image_object;
    expected_rgb_samples(expected_rgb);
    check_read_pixels(edit, draw[0].instance_id, expected_rgb,
                      sizeof(expected_rgb),
                      "shared Flate image decodes to expected RGB pixels");
    check_read_pixels(edit, draw[3].instance_id, expected_rgb,
                      sizeof(expected_rgb),
                      "other page draw initially has the same pixels");

    arena = qw_arena_create(8192);
    original_doc = raw_open(input, input_size, arena);
    check(original_doc != NULL, "raw parser opens shared fixture");
    if (original_doc != NULL) {
        original_content = raw_page_content_copy(original_doc, 0u,
                                                 &original_content_size);
        original_page1_content = raw_page_content_copy(
            original_doc, 1u, &original_page1_content_size);
        check(raw_count_image_xobjects(original_doc) == 1u &&
                  raw_page_resources_object(original_doc, 0u) ==
                      raw_page_resources_object(original_doc, 1u) &&
                  raw_page_content_object(original_doc, 0u) ==
                      raw_page_content_object(original_doc, 1u),
              "raw original shares resources and content objects");
        check(original_content != NULL && original_page1_content != NULL &&
                  bytes_equal(original_content, original_content_size,
                              original_page1_content,
                              original_page1_content_size),
              "original pages share identical decoded content bytes");
        check(original_content != NULL &&
                  draw[0].content_offset + 7u <= original_content_size &&
                  draw[1].content_offset + 7u <= original_content_size &&
                  memcmp(original_content + draw[0].content_offset,
                         "/Im0 Do", 7u) == 0 &&
                  memcmp(original_content + draw[1].content_offset,
                         "/Im0 Do", 7u) == 0,
              "shared draw offsets point at /Im0 Do");
    }

    /* Baseline write before the edit (determinism / unchanged unedited doc). */
    check(output_init(&baseline), "baseline sink");
    report = qw_report_create();
    check(qw_pdf_edit_write(edit, &baseline.sink, report) == QW_STATUS_OK,
          "write unedited shared fixture");
    qw_report_destroy(report);
    output_close(&baseline);

    report = qw_report_create();
    memset(&change, 0, sizeof(change));
    check(qw_pdf_edit_grayscale(edit, edited_id, &change, report) ==
              QW_STATUS_OK,
          "grayscale edit of page 0 draw 1 succeeds");
    check(!qw_report_failed(report), "shared edit has no report error");
    qw_report_destroy(report);
    new_image = (uint64_t)change.new_image_object;
    check(new_image > 0 && new_image != original_image,
          "shared edit creates distinct new image");
    check(change.new_page_object > 0 &&
              change.new_page_object != draw[0].page_object &&
              change.new_page_object != draw[2].page_object,
          "target page dict cloned");
    check(change.new_resources_object > 0 &&
              change.new_resources_object != draw[0].resources_object &&
              change.new_xobject_dict_object > 0 &&
              change.new_xobject_dict_object != draw[0].xobject_dict_object,
          "target resources/XObject dict cloned");
    check(change.new_content_object > 0 &&
              change.new_content_object != draw[0].content_object &&
              change.new_contents_object == change.new_content_object,
          "target content stream cloned");

    for (index = 0u; index < 4u; index++) {
        check(qw_pdf_edit_draw_at(edit, index, &after[index]) ==
                  QW_STATUS_OK,
              "enumerate after shared edit");
        check(after[index].instance_id == draw[index].instance_id,
              "ids stable across shared edit");
    }
    /* Page 0 draw 0: unselected draw on edited page keeps original image. */
    check(after[0].image_object == draw[0].image_object &&
              after[0].resource_name != NULL &&
              strcmp(after[0].resource_name, "Im0") == 0 &&
              after[0].page_object == change.new_page_object &&
              after[0].content_object == change.new_content_object &&
              after[0].resources_object == change.new_resources_object &&
              after[0].xobject_dict_object ==
                  change.new_xobject_dict_object &&
              after[0].content_offset == draw[0].content_offset,
          "page 0 draw 0 stays original image on cloned page-local objects");
    check(after[0].shared_draw_count == 3u &&
              after[0].shared_page_count == 2u,
          "original image remains shared by three draws on two pages");
    check_draw_matches_change(&after[1], &change, "shared");
    check_read_pixels(edit, draw[0].instance_id, expected_rgb,
                      sizeof(expected_rgb),
                      "page 0 draw 0 pixels unchanged");
    {
        const uint8_t *pixels = NULL;
        size_t pixel_size = 0u;
        check(qw_pdf_edit_read_pixels(edit, edited_id, &pixels,
                                      &pixel_size, NULL) == QW_STATUS_OK,
              "read edited shared draw pixels");
        check(pixel_size == sizeof(expected_gray) && pixels != NULL &&
                  pixels_are_grayscale_rgb(expected_rgb, pixels, 256u),
              "edited shared draw pixels grayscale");
        if (pixels != NULL) {
            memcpy(expected_gray, pixels, pixel_size);
        }
    }
    /* Page 1: both draws and the page-local objects stay original. */
    for (index = 2u; index < 4u; index++) {
        check(after[index].page_object == draw[index].page_object &&
                  after[index].image_object == draw[index].image_object &&
                  after[index].content_object == draw[index].content_object &&
                  after[index].contents_object ==
                      draw[index].contents_object &&
                  after[index].resources_object ==
                      draw[index].resources_object &&
                  after[index].xobject_dict_object ==
                      draw[index].xobject_dict_object &&
                  after[index].content_offset == draw[index].content_offset &&
                  after[index].resource_name != NULL &&
                  strcmp(after[index].resource_name, "Im0") == 0,
              "unselected page's draw, content and resource identity unchanged");
        check(after[index].shared_draw_count == 3u &&
                  after[index].shared_page_count == 2u,
              "unselected page draws count toward original image sharing");
        check_read_pixels(edit, draw[index].instance_id, expected_rgb,
                          sizeof(expected_rgb),
                          "unselected page draw pixels unchanged");
    }

    check(output_init(&output), "shared output sink");
    report = qw_report_create();
    check(qw_pdf_edit_write(edit, &output.sink, report) == QW_STATUS_OK,
          "write edited shared document");
    check(!qw_report_failed(report), "shared write report has no error");
    qw_report_destroy(report);
    output_close(&output);
    check(output.buffer.size > 0u, "shared output has bytes");
    check(!bytes_equal(output.buffer.data, output.buffer.size,
                       baseline.buffer.data, baseline.buffer.size),
          "edited output differs from unedited baseline");
    check(bytes_equal(input, input_size, input_copy, input_size),
          "shared input bytes unchanged");

    /* Raw structural verification of output object sharing and bytes. */
    {
        QwArena *out_arena = qw_arena_create(8192);
        QwPdfDocument *out_doc = raw_open(output.buffer.data,
                                          output.buffer.size, out_arena);
        check(out_doc != NULL, "written shared output parses");
        if (out_doc != NULL) {
            size_t size0 = 0u;
            size_t size1 = 0u;
            uint8_t *content0 = raw_page_content_copy(out_doc, 0u, &size0);
            uint8_t *content1 = raw_page_content_copy(out_doc, 1u, &size1);
            uint8_t *old_p0 = NULL;
            uint8_t *old_p1 = NULL;
            uint8_t *new_p0 = NULL;
            size_t old_p0_size = 0u;
            size_t old_p1_size = 0u;
            size_t new_p0_size = 0u;
            size_t name_len = strlen(change.new_resource_name);
            check(raw_count_image_xobjects(out_doc) == 2u,
                  "shared output has exactly original + new image XObjects");
            check(raw_page_content_object(out_doc, 0u) !=
                      raw_page_content_object(out_doc, 1u) &&
                      raw_page_resources_object(out_doc, 0u) !=
                          raw_page_resources_object(out_doc, 1u) &&
                      raw_page_object(out_doc, 0u) !=
                          raw_page_object(out_doc, 1u),
                  "output page 0 uses cloned page/content/resources objects");
            check(content1 != NULL && original_page1_content != NULL &&
                      bytes_equal(content1, size1, original_page1_content,
                                  original_page1_content_size),
                  "output page 1 content stream bytes unchanged");
            check(content0 != NULL && original_content != NULL &&
                      size0 == original_content_size - 4u + 1u + name_len,
                  "output page 0 content keeps length minus token diff");
            if (content0 != NULL && original_content != NULL &&
                change.content_offset + 4u <= original_content_size &&
                change.content_offset <= size0) {
                check(memcmp(content0, original_content,
                             change.content_offset) == 0,
                      "output page 0 content prefix unchanged");
                check(content0[change.content_offset] == '/' &&
                          memcmp(content0 + change.content_offset + 1u,
                                 change.new_resource_name, name_len) == 0,
                      "output page 0 content has renamed token");
                check(memcmp(content0 + change.content_offset + 1u + name_len,
                             original_content + change.content_offset + 4u,
                             original_content_size -
                                 change.content_offset - 4u) == 0,
                      "output page 0 content suffix unchanged");
            }
            check(raw_page_image(out_doc, 0u, "Im0", &old_p0,
                                 &old_p0_size) &&
                      bytes_equal(old_p0, old_p0_size, expected_rgb,
                                  sizeof(expected_rgb)),
                  "output page 0 original /Im0 bytes unchanged");
            check(raw_page_image(out_doc, 1u, "Im0", &old_p1,
                                 &old_p1_size) &&
                      bytes_equal(old_p1, old_p1_size, expected_rgb,
                                  sizeof(expected_rgb)),
                  "output page 1 original /Im0 bytes unchanged");
            check(raw_page_image(out_doc, 0u, change.new_resource_name,
                                 &new_p0, &new_p0_size) &&
                      bytes_equal(new_p0, new_p0_size, expected_gray,
                                  sizeof(expected_gray)),
                  "output page 0 new resource holds grayscale pixels");
            free(content0);
            free(content1);
            free(old_p0);
            free(old_p1);
            free(new_p0);
            qw_pdf_close(out_doc);
        }
        qw_arena_destroy(out_arena);
    }

    /* Reopen with the editor and re-check identity/sharing/pixels. */
    report = qw_report_create();
    {
        QwPdfEdit *reopened =
            open_editor(output.buffer.data, output.buffer.size, report);
        check(reopened != NULL, "written shared output reopens in editor");
        if (reopened != NULL) {
            QwPdfEditDraw r[4];
            for (index = 0u; index < 4u; index++) {
                check(qw_pdf_edit_draw_at(reopened, index, &r[index]) ==
                          QW_STATUS_OK,
                      "reopened shared draw readable");
            }
            check(qw_pdf_edit_page_count(reopened) == 2u &&
                      qw_pdf_edit_draw_count(reopened) == 4u,
                  "reopened shared counts");
            check(r[0].image_object == r[2].image_object &&
                      r[0].image_object == r[3].image_object &&
                      r[1].image_object != r[0].image_object &&
                      r[1].resource_name != NULL &&
                      strcmp(r[1].resource_name,
                             change.new_resource_name) == 0 &&
                      r[0].resource_name != NULL &&
                      strcmp(r[0].resource_name, "Im0") == 0 &&
                      r[2].resource_name != NULL &&
                      strcmp(r[2].resource_name, "Im0") == 0 &&
                      r[3].resource_name != NULL &&
                      strcmp(r[3].resource_name, "Im0") == 0,
                  "reopened old/new image and resource identities");
            check(r[0].shared_draw_count == 3u &&
                      r[0].shared_page_count == 2u &&
                      r[2].shared_draw_count == 3u &&
                      r[2].shared_page_count == 2u &&
                      r[1].shared_draw_count == 1u &&
                      r[1].shared_page_count == 1u,
                  "reopened sharing statistics");
            check(r[0].page_object == r[1].page_object &&
                      r[0].content_object == r[1].content_object &&
                      r[0].resources_object == r[1].resources_object &&
                      r[2].page_object == r[3].page_object &&
                      r[2].content_object == r[3].content_object &&
                      r[2].resources_object == r[3].resources_object &&
                      r[0].page_object != r[2].page_object &&
                      r[0].content_object != r[2].content_object &&
                      r[0].resources_object != r[2].resources_object,
                  "reopened pages keep page-local sharing and isolation");
            check(r[0].content_offset == draw[0].content_offset &&
                      r[1].content_offset == draw[1].content_offset &&
                      r[2].content_offset == draw[2].content_offset &&
                      r[3].content_offset == draw[3].content_offset,
                  "reopened shared content offsets");
            check_read_pixels(reopened, r[0].instance_id, expected_rgb,
                              sizeof(expected_rgb),
                              "reopened page 0 draw 0 RGB unchanged");
            check_read_pixels(reopened, r[1].instance_id, expected_gray,
                              sizeof(expected_gray),
                              "reopened page 0 draw 1 grayscale");
            check_read_pixels(reopened, r[2].instance_id, expected_rgb,
                              sizeof(expected_rgb),
                              "reopened page 1 draw 0 RGB unchanged");
            check_read_pixels(reopened, r[3].instance_id, expected_rgb,
                              sizeof(expected_rgb),
                              "reopened page 1 draw 1 RGB unchanged");
            qw_pdf_edit_close(reopened);
        }
    }
    qw_report_destroy(report);

    free(input);
    free(input_copy);
    free(original_content);
    free(original_page1_content);
    output_free(&baseline);
    output_free(&output);
    if (original_doc != NULL) {
        qw_pdf_close(original_doc);
    }
    qw_arena_destroy(arena);
    qw_pdf_edit_close(edit);
}

static void test_rgb_and_gray(void) {
    uint8_t *input = NULL;
    size_t input_size = 0u;
    QwReport *report;
    QwPdfEdit *edit;
    QwPdfEditDraw draw0;
    QwPdfEditDraw draw1;
    QwPdfEditDraw after0;
    QwPdfEditDraw after1;
    QwPdfEditChange gray_change;
    QwPdfEditChange rgb_change;
    uint8_t expected_rgb[16u * 16u * 3u];
    uint8_t expected_gray_original[8u * 8u];
    uint8_t expected_gray_new[8u * 8u];
    uint8_t expected_rgb_gray[16u * 16u * 3u];
    const uint8_t *pixels = NULL;
    size_t pixel_size = 0u;
    QwTestOutput output;

    check(read_file(QW_PDF_EDIT_FIXTURE_DIR "/rgb-and-gray.pdf", &input,
                    &input_size),
          "open rgb-and-gray fixture");
    report = qw_report_create();
    edit = open_editor(input, input_size, report);
    check(edit != NULL, "editor opens rgb-and-gray");
    qw_report_destroy(report);
    if (edit == NULL) {
        free(input);
        return;
    }
    check(qw_pdf_edit_page_count(edit) == 1u &&
              qw_pdf_edit_draw_count(edit) == 2u,
          "rgb-and-gray has two draws on one page");
    check(qw_pdf_edit_draw_at(edit, 0u, &draw0) == QW_STATUS_OK &&
              qw_pdf_edit_draw_at(edit, 1u, &draw1) == QW_STATUS_OK,
          "read rgb/gray draws");
    check(draw0.components == 3 && draw0.color_space != NULL &&
              strcmp(draw0.color_space, "DeviceRGB") == 0 &&
              draw0.width == 16u && draw0.height == 16u && draw0.editable &&
              draw0.resource_name != NULL &&
              strcmp(draw0.resource_name, "ImRGB") == 0,
          "rgb draw description");
    check(draw1.components == 1 && draw1.color_space != NULL &&
              strcmp(draw1.color_space, "DeviceGray") == 0 &&
              draw1.width == 8u && draw1.height == 8u && draw1.editable &&
              draw1.resource_name != NULL &&
              strcmp(draw1.resource_name, "ImG") == 0,
          "gray draw description");
    check(draw0.image_object != draw1.image_object &&
              draw0.shared_draw_count == 1u &&
              draw1.shared_draw_count == 1u,
          "rgb and gray images are separate");
    expected_rgb_samples(expected_rgb);
    expected_gray8(expected_gray_original);
    check_read_pixels(edit, draw0.instance_id, expected_rgb,
                      sizeof(expected_rgb), "rgb draw initial pixels");
    check_read_pixels(edit, draw1.instance_id, expected_gray_original,
                      sizeof(expected_gray_original),
                      "gray draw initial pixels");

    /* Edit the DeviceGray draw first: samples must be preserved byte for byte. */
    report = qw_report_create();
    memset(&gray_change, 0, sizeof(gray_change));
    check(qw_pdf_edit_grayscale(edit, draw1.instance_id, &gray_change,
                                report) == QW_STATUS_OK,
          "grayscale edit of DeviceGray draw succeeds");
    check(!qw_report_failed(report), "gray edit report has no error");
    qw_report_destroy(report);
    check(gray_change.new_image_object > 0 &&
              gray_change.new_image_object != draw1.image_object,
          "DeviceGray edit creates a new image object");
    check(qw_pdf_edit_find_draw(edit, draw1.instance_id, &after1) ==
              QW_STATUS_OK,
          "gray edited draw found");
    check_draw_matches_change(&after1, &gray_change, "gray");
    check(after1.components == 1 && after1.color_space != NULL &&
              strcmp(after1.color_space, "DeviceGray") == 0,
          "edited DeviceGray image remains DeviceGray");
    check(qw_pdf_edit_find_draw(edit, draw0.instance_id, &after0) ==
              QW_STATUS_OK,
          "RGB draw found after gray edit");
    check(after0.image_object == draw0.image_object &&
              after0.content_object == gray_change.new_content_object &&
              after0.resources_object == gray_change.new_resources_object &&
              after0.page_object == gray_change.new_page_object,
          "RGB draw keeps original image on cloned page-local objects");
    check_read_pixels(edit, draw1.instance_id, expected_gray_original,
                      sizeof(expected_gray_original),
                      "DeviceGray samples preserved");
    check_read_pixels(edit, draw0.instance_id, expected_rgb,
                      sizeof(expected_rgb), "RGB pixels unchanged by gray edit");
    memcpy(expected_gray_new, expected_gray_original,
           sizeof(expected_gray_new));

    /* Edit the DeviceRGB draw on the already-cloned page. */
    report = qw_report_create();
    memset(&rgb_change, 0, sizeof(rgb_change));
    check(qw_pdf_edit_grayscale(edit, draw0.instance_id, &rgb_change,
                                report) == QW_STATUS_OK,
          "grayscale edit of RGB draw after gray edit succeeds");
    check(!qw_report_failed(report), "rgb edit report has no error");
    qw_report_destroy(report);
    check(rgb_change.new_image_object > 0 &&
              rgb_change.new_image_object != draw0.image_object &&
              rgb_change.new_image_object != gray_change.new_image_object &&
              rgb_change.new_resource_name[0] != '\0' &&
              strcmp(rgb_change.new_resource_name,
                     gray_change.new_resource_name) != 0,
          "second edit creates distinct image and resource name");
    check(qw_pdf_edit_draw_count(edit) == 2u,
          "draw count unchanged after two edits");
    check(qw_pdf_edit_find_draw(edit, draw0.instance_id, &after0) ==
              QW_STATUS_OK &&
              qw_pdf_edit_find_draw(edit, draw1.instance_id, &after1) ==
                  QW_STATUS_OK,
          "both draws found after two edits");
    check_draw_matches_change(&after0, &rgb_change, "rgb-after-gray");
    check(after1.image_object == gray_change.new_image_object &&
              after1.resource_name != NULL &&
              strcmp(after1.resource_name,
                     gray_change.new_resource_name) == 0 &&
              after1.content_object == rgb_change.new_content_object &&
              after1.resources_object == rgb_change.new_resources_object &&
              after1.xobject_dict_object ==
                  rgb_change.new_xobject_dict_object,
          "earlier gray edit's new image persists on second clone");
    check(after1.shared_draw_count == 1u &&
              after0.shared_draw_count == 1u,
          "edited images are each referenced once");
    check(qw_pdf_edit_read_pixels(edit, draw0.instance_id, &pixels,
                                  &pixel_size, NULL) == QW_STATUS_OK,
          "read RGB edited pixels");
    check(pixel_size == sizeof(expected_rgb_gray) && pixels != NULL &&
              pixels_are_grayscale_rgb(expected_rgb, pixels, 256u),
          "RGB draw edited to grayscale formula");
    if (pixels != NULL) {
        memcpy(expected_rgb_gray, pixels, pixel_size);
    }
    check_read_pixels(edit, draw1.instance_id, expected_gray_new,
                      sizeof(expected_gray_new),
                      "gray draw pixels preserved across RGB edit");

    check(output_init(&output), "rgb-gray output sink");
    report = qw_report_create();
    check(qw_pdf_edit_write(edit, &output.sink, report) == QW_STATUS_OK,
          "write rgb-and-gray edited document");
    check(!qw_report_failed(report), "rgb-gray write report has no error");
    qw_report_destroy(report);
    output_close(&output);
    {
        QwArena *arena = qw_arena_create(8192);
        QwPdfDocument *doc = raw_open(output.buffer.data,
                                      output.buffer.size, arena);
        check(doc != NULL, "written rgb-and-gray output parses");
        if (doc != NULL) {
            uint8_t *rgb_pixels = NULL;
            uint8_t *gray_pixels = NULL;
            size_t rgb_size = 0u;
            size_t gray_size = 0u;
            check(raw_count_image_xobjects(doc) == 4u,
                  "rgb-and-gray output retains two originals plus two new image objects");
            check(raw_page_image(doc, 0u, rgb_change.new_resource_name,
                                 &rgb_pixels, &rgb_size) &&
                      bytes_equal(rgb_pixels, rgb_size,
                                  expected_rgb_gray,
                                  sizeof(expected_rgb_gray)),
                  "output RGB draw is grayscale");
            check(raw_page_image(doc, 0u, gray_change.new_resource_name,
                                 &gray_pixels, &gray_size) &&
                      bytes_equal(gray_pixels, gray_size,
                                  expected_gray_new,
                                  sizeof(expected_gray_new)),
                  "output DeviceGray draw preserved");
            free(rgb_pixels);
            free(gray_pixels);
            qw_pdf_close(doc);
        }
        qw_arena_destroy(arena);
    }
    report = qw_report_create();
    {
        QwPdfEdit *reopened =
            open_editor(output.buffer.data, output.buffer.size, report);
        check(reopened != NULL, "rgb-and-gray output reopens");
        if (reopened != NULL) {
            check_read_pixels(reopened, draw0.instance_id, expected_rgb_gray,
                              sizeof(expected_rgb_gray),
                              "reopened RGB grayscale pixels");
            check_read_pixels(reopened, draw1.instance_id, expected_gray_new,
                              sizeof(expected_gray_new),
                              "reopened DeviceGray pixels preserved");
            check(qw_pdf_edit_draw_count(reopened) == 2u,
                  "reopened rgb-and-gray draw count");
            qw_pdf_edit_close(reopened);
        }
    }
    qw_report_destroy(report);
    output_free(&output);
    free(input);
    qw_pdf_edit_close(edit);
}

static void test_unsupported_and_nested(void) {
    uint8_t *input = NULL;
    size_t input_size = 0u;
    uint8_t *input_copy = NULL;
    QwReport *report;
    QwPdfEdit *edit;
    QwPdfEditDraw draws[3];
    QwPdfEditDraw after[3];
    QwPdfEditDraw draw;
    QwPdfEditChange change;
    uint8_t expected8[8u * 8u * 3u];
    QwTestOutput baseline;
    QwTestOutput after_failure;
    QwTestOutput output;
    const uint8_t *pixels = NULL;
    size_t pixel_size = 0u;
    size_t index;

    check(read_file(QW_PDF_EDIT_FIXTURE_DIR "/unsupported-and-nested.pdf",
                    &input, &input_size),
          "open unsupported/nested fixture");
    input_copy = (uint8_t *)malloc(input_size != 0u ? input_size : 1u);
    check(input_copy != NULL && (input_size == 0u ||
                                 memcpy(input_copy, input, input_size) != NULL),
          "snapshot unsupported fixture input");
    report = qw_report_create();
    edit = open_editor(input, input_size, report);
    check(edit != NULL, "editor opens unsupported/nested fixture");
    qw_report_destroy(report);
    if (edit == NULL) {
        free(input);
        free(input_copy);
        return;
    }
    check(qw_pdf_edit_draw_count(edit) == 3u,
          "only three direct image draws are enumerated (not Form/inline/missing)");
    memset(draws, 0, sizeof(draws));
    memset(after, 0, sizeof(after));
    for (index = 0u; index < 3u; index++) {
        check(qw_pdf_edit_draw_at(edit, index, &draws[index]) ==
                  QW_STATUS_OK,
              "read direct draw");
    }
    check(draws[0].resource_name != NULL &&
              strcmp(draws[0].resource_name, "Im0") == 0 &&
              draws[0].editable && draws[0].width == 8u &&
              draws[0].height == 8u && draws[0].components == 3,
          "direct RGB image is editable first draw");
    check(draws[1].resource_name != NULL &&
              strcmp(draws[1].resource_name, "ImDCT") == 0 &&
              !draws[1].editable && draws[1].unsupported_reason != NULL &&
              draws[1].unsupported_reason[0] != '\0',
          "DCT image is enumerable but marked unsupported");
    check(draws[2].resource_name != NULL &&
              strcmp(draws[2].resource_name, "ImCMYK") == 0 &&
              !draws[2].editable && draws[2].unsupported_reason != NULL &&
              draws[2].unsupported_reason[0] != '\0',
          "CMYK image is enumerable but marked unsupported");
    check(draws[0].shared_draw_count == 1u &&
              draws[0].shared_page_count == 1u,
          "Form-internal draw does not inflate direct sharing counts");
    check(draws[0].content_offset > 0u &&
              draws[0].content_offset < draws[1].content_offset &&
              draws[1].content_offset < draws[2].content_offset,
          "offsets skip inline image data and Form/CMYK order");
    {
        static const uint8_t special[8][3] = {
            {10, 20, 30},   {255, 0, 0}, {0, 255, 0},   {0, 0, 255},
            {255, 255, 255}, {0, 0, 0},  {128, 64, 32}, {1, 2, 3}};
        size_t i;
        for (i = 0u; i < sizeof(expected8); i++) {
            size_t pixel = i / 3u;
            size_t x = pixel % 8u;
            size_t y = pixel / 8u;
            if (pixel < 8u) {
                expected8[i] = special[pixel][i % 3u];
            } else if (i % 3u == 0u) {
                expected8[i] =
                    (uint8_t)((x * 17u + y * 3u + 5u) % 256u);
            } else if (i % 3u == 1u) {
                expected8[i] =
                    (uint8_t)((y * 19u + x * 5u + 20u) % 256u);
            } else {
                expected8[i] =
                    (uint8_t)((x * 7u + y * 29u + 40u) % 256u);
            }
        }
        check_read_pixels(edit, draws[0].instance_id, expected8,
                          sizeof(expected8),
                          "direct image pixels decoded before rejection tests");
    }

    check(output_init(&baseline), "baseline sink for failure test");
    report = qw_report_create();
    check(qw_pdf_edit_write(edit, &baseline.sink, report) == QW_STATUS_OK,
          "baseline write before rejected edits");
    qw_report_destroy(report);
    output_close(&baseline);

    /* Unsupported read/edit and invalid id must all fail with diagnostics. */
    report = qw_report_create();
    memset(&change, 0, sizeof(change));
    expect_error(qw_pdf_edit_grayscale(edit, draws[1].instance_id,
                                       &change, report),
                 report, "UNSUPPORTED", QW_STATUS_ERR_UNSUPPORTED,
                 "pdf/edit_image_unsupported");
    qw_report_destroy(report);
    report = qw_report_create();
    expect_error(qw_pdf_edit_read_pixels(edit, draws[2].instance_id,
                                         &pixels, &pixel_size, report),
                 report, "UNSUPPORTED", QW_STATUS_ERR_UNSUPPORTED,
                 "pdf/edit_image_unsupported");
    check(pixels == NULL && pixel_size == 0u,
          "failed read_pixels clears outputs");
    qw_report_destroy(report);
    report = qw_report_create();
    memset(&change, 0, sizeof(change));
    expect_error(qw_pdf_edit_grayscale(edit, draws[2].instance_id,
                                       &change, report),
                 report, "UNSUPPORTED", QW_STATUS_ERR_UNSUPPORTED,
                 "pdf/edit_image_unsupported");
    qw_report_destroy(report);
    report = qw_report_create();
    expect_error(qw_pdf_edit_grayscale(edit, QW_PDF_EDIT_DRAW_ID(0u, 9u),
                                       NULL, report),
                 report, "INVALID_ARGUMENT",
                 QW_STATUS_ERR_INVALID_ARGUMENT, "pdf/edit_not_found");
    qw_report_destroy(report);
    check(qw_pdf_edit_draw_count(edit) == 3u,
          "rejected edits leave draw count unchanged");
    for (index = 0u; index < 3u; index++) {
        check(qw_pdf_edit_draw_at(edit, index, &after[index]) ==
                      QW_STATUS_OK &&
                  after[index].image_object == draws[index].image_object &&
                  after[index].content_object ==
                      draws[index].content_object &&
                  after[index].resources_object ==
                      draws[index].resources_object &&
                  after[index].editable == draws[index].editable,
              "rejected edits leave draw records unchanged");
    }
    check_read_pixels(edit, draws[0].instance_id, expected8,
                      sizeof(expected8),
                      "rejected edits leave pixels unchanged");
    check(output_init(&after_failure), "post-failure sink");
    report = qw_report_create();
    check(qw_pdf_edit_write(edit, &after_failure.sink, report) ==
              QW_STATUS_OK,
          "write after rejected edits");
    qw_report_destroy(report);
    output_close(&after_failure);
    check(bytes_equal(baseline.buffer.data, baseline.buffer.size,
                      after_failure.buffer.data, after_failure.buffer.size),
          "rejected edits do not pollute output bytes");
    check(bytes_equal(input, input_size, input_copy, input_size),
          "rejected edits do not modify input");

    /* A supported direct draw can still be edited after rejections. */
    report = qw_report_create();
    memset(&change, 0, sizeof(change));
    check(qw_pdf_edit_grayscale(edit, draws[0].instance_id, &change,
                                report) == QW_STATUS_OK,
          "support direct RGB draw remains editable");
    qw_report_destroy(report);
    check(qw_pdf_edit_draw_count(edit) == 3u,
          "draw count still three after editing Im0");
    check(qw_pdf_edit_draw_at(edit, 0u, &after[0]) == QW_STATUS_OK &&
              qw_pdf_edit_draw_at(edit, 1u, &after[1]) == QW_STATUS_OK &&
              qw_pdf_edit_draw_at(edit, 2u, &after[2]) == QW_STATUS_OK,
          "read draws after supported edit");
    check(after[0].image_object == change.new_image_object &&
              after[1].image_object == draws[1].image_object &&
              after[2].image_object == draws[2].image_object &&
              after[1].editable == 0 && after[2].editable == 0,
          "only supported draw image changed");
    check(output_init(&output), "unsupported fixture edited output sink");
    report = qw_report_create();
    check(qw_pdf_edit_write(edit, &output.sink, report) == QW_STATUS_OK,
          "write fixture with unsupported draws after editing Im0");
    check(!qw_report_failed(report), "edited output write has no errors");
    qw_report_destroy(report);
    output_close(&output);
    {
        QwArena *arena = qw_arena_create(8192);
        QwPdfDocument *doc = raw_open(output.buffer.data,
                                      output.buffer.size, arena);
        check(doc != NULL, "unsupported fixture output parses");
        if (doc != NULL) {
            size_t content_size = 0u;
            uint8_t *content = raw_page_content_copy(doc, 0u,
                                                     &content_size);
            check(content != NULL &&
                      bytes_contain(content, content_size, "BI /W 7") &&
                      bytes_contain(content, content_size, "/Fm1 Do") &&
                      bytes_contain(content, content_size, "/ImDCT Do") &&
                      bytes_contain(content, content_size, "/ImCMYK Do") &&
                      bytes_contain(content, content_size,
                                    change.new_resource_name),
                  "output preserves inline image, Form Do and unsupported draws");
            check(raw_count_image_xobjects(doc) == 4u,
                  "output retains three original image XObjects plus new one");
            free(content);
            qw_pdf_close(doc);
        }
        qw_arena_destroy(arena);
    }
    report = qw_report_create();
    {
        QwPdfEdit *reopened =
            open_editor(output.buffer.data, output.buffer.size, report);
        check(reopened != NULL, "unsupported fixture edited output reopens");
        if (reopened != NULL) {
            QwPdfEditDraw r0;
            QwPdfEditDraw r1;
            QwPdfEditDraw r2;
            const uint8_t *edited_pixels = NULL;
            size_t edited_size = 0u;
            check(qw_pdf_edit_draw_count(reopened) == 3u,
                  "reopened still reports exactly three direct draws");
            check(qw_pdf_edit_draw_at(reopened, 0u, &r0) == QW_STATUS_OK &&
                      qw_pdf_edit_draw_at(reopened, 1u, &r1) ==
                          QW_STATUS_OK &&
                      qw_pdf_edit_draw_at(reopened, 2u, &r2) ==
                          QW_STATUS_OK,
                  "reopened direct draws readable");
            check(r0.editable && r0.resource_name != NULL &&
                      strcmp(r0.resource_name,
                             change.new_resource_name) == 0 &&
                      r0.image_object == change.new_image_object,
                  "reopened edited draw keeps new resource and image");
            check(qw_pdf_edit_read_pixels(reopened, r0.instance_id,
                                          &edited_pixels, &edited_size,
                                          NULL) == QW_STATUS_OK &&
                      edited_size == sizeof(expected8) &&
                      edited_pixels != NULL &&
                      pixels_are_grayscale_rgb(expected8,
                                               edited_pixels, 64u),
                  "reopened edited draw pixels are grayscale");
            check(!r1.editable && r1.unsupported_reason != NULL &&
                      strcmp(r1.resource_name, "ImDCT") == 0 &&
                      !r2.editable && r2.unsupported_reason != NULL &&
                      strcmp(r2.resource_name, "ImCMYK") == 0,
                  "reopened unsupported draws remain non-editable");
            qw_pdf_edit_close(reopened);
        }
    }
    qw_report_destroy(report);
    free(input);
    free(input_copy);
    output_free(&baseline);
    output_free(&after_failure);
    output_free(&output);
    qw_pdf_edit_close(edit);
}

static void test_independent_and_encrypted(void) {
    uint8_t *simple = NULL;
    size_t simple_size = 0u;
    uint8_t *rfc = NULL;
    size_t rfc_size = 0u;
    uint8_t *jpeg = NULL;
    size_t jpeg_size = 0u;
    uint8_t *encrypted = NULL;
    size_t encrypted_size = 0u;
    QwReport *report = NULL;
    QwPdfEdit *edit;
    QwPdfEditDraw draw;
    QwTestOutput output;
    size_t simple_pages;
    size_t rfc_pages;

    check(read_file(QW_PDF_EDIT_SIMPLE, &simple, &simple_size),
          "read W3C simple-tounicode fixture");
    check(read_file(QW_PDF_EDIT_RFC, &rfc, &rfc_size),
          "read RFC 2616 fixture");
    check(read_file(QW_PDF_EDIT_JPEG, &jpeg, &jpeg_size),
          "read DCT image fixture");
    check(read_file(QW_PDF_EDIT_ENCRYPTED, &encrypted, &encrypted_size),
          "read encrypted fixture");

    /* Historical W3C dummy PDF: open, enumerate and serialize unchanged. */
    report = qw_report_create();
    edit = simple != NULL ? open_editor(simple, simple_size, report) : NULL;
    check(edit != NULL, "editor opens W3C simple-tounicode PDF");
    qw_report_destroy(report);
    report = NULL;
    if (edit != NULL) {
        simple_pages = qw_pdf_edit_page_count(edit);
        check(simple_pages >= 1u, "W3C PDF has pages");
        check(qw_pdf_edit_draw_count(edit) == 0u,
              "W3C PDF has no direct image draws");
        check(qw_pdf_edit_draw_at(edit, 0u, &draw) != QW_STATUS_OK,
              "out-of-range draw lookup fails");
        report = qw_report_create();
        expect_error(qw_pdf_edit_grayscale(edit, QW_PDF_EDIT_DRAW_ID(0u, 0u),
                                           NULL, report),
                     report, "INVALID_ARGUMENT",
                     QW_STATUS_ERR_INVALID_ARGUMENT, "pdf/edit_not_found");
        qw_report_destroy(report);
        report = qw_report_create();
        check(output_init(&output), "W3C output sink");
        check(qw_pdf_edit_write(edit, &output.sink, report) == QW_STATUS_OK,
              "write W3C PDF through serializer");
        check(!qw_report_failed(report), "W3C write has no error");
        qw_report_destroy(report);
        report = NULL;
        output_close(&output);
        {
            QwArena *arena = qw_arena_create(8192);
            QwPdfDocument *doc = raw_open(output.buffer.data,
                                          output.buffer.size, arena);
            check(doc != NULL && qw_pdf_page_count(doc) == simple_pages,
                  "W3C rewritten PDF reopens with same page count");
            if (doc != NULL) {
                const QwPdfPage *page = qw_pdf_page(doc, 0u);
                check(page != NULL && page->content.size > 0u,
                      "W3C rewritten PDF keeps page content");
                qw_pdf_close(doc);
            }
            qw_arena_destroy(arena);
        }
        output_free(&output);
        qw_pdf_edit_close(edit);
    }

    /* RFC 2616: open and enumerate independent real-world PDF; reject edit. */
    report = qw_report_create();
    edit = rfc != NULL ? open_editor(rfc, rfc_size, report) : NULL;
    check(edit != NULL, "editor opens RFC 2616 PDF");
    qw_report_destroy(report);
    report = NULL;
    if (edit != NULL) {
        rfc_pages = qw_pdf_edit_page_count(edit);
        check(rfc_pages > 10u, "RFC 2616 has many pages");
        check(qw_pdf_edit_draw_count(edit) == 0u,
              "RFC 2616 has no direct image draws");
        report = qw_report_create();
        expect_error(qw_pdf_edit_grayscale(edit, QW_PDF_EDIT_DRAW_ID(0u, 0u),
                                           NULL, report),
                     report, "INVALID_ARGUMENT",
                     QW_STATUS_ERR_INVALID_ARGUMENT, "pdf/edit_not_found");
        qw_report_destroy(report);
        report = NULL;
        qw_pdf_edit_close(edit);
    }

    /* Existing DCT JPEG image PDF: direct draw enumerable, edit rejected. */
    report = qw_report_create();
    edit = jpeg != NULL ? open_editor(jpeg, jpeg_size, report) : NULL;
    check(edit != NULL, "editor opens image-jpeg PDF");
    qw_report_destroy(report);
    report = NULL;
    if (edit != NULL) {
        size_t count = qw_pdf_edit_draw_count(edit);
        check(count >= 1u, "image-jpeg has at least one direct image draw");
        if (count >= 1u) {
            check(qw_pdf_edit_draw_at(edit, 0u, &draw) == QW_STATUS_OK,
                  "read image-jpeg draw");
            check(!draw.editable && draw.unsupported_reason != NULL &&
                      draw.unsupported_reason[0] != '\0' &&
                      draw.resource_name != NULL,
                  "DCT image draw enumerable but explicitly non-editable");
            report = qw_report_create();
            expect_error(qw_pdf_edit_grayscale(edit, draw.instance_id, NULL,
                                               report),
                         report, "UNSUPPORTED",
                         QW_STATUS_ERR_UNSUPPORTED,
                         "pdf/edit_image_unsupported");
            qw_report_destroy(report);
            report = NULL;
            report = qw_report_create();
            {
                const uint8_t *pixels = NULL;
                size_t pixel_size = 0u;
                expect_error(qw_pdf_edit_read_pixels(edit, draw.instance_id,
                                                     &pixels, &pixel_size,
                                                     report),
                             report, "UNSUPPORTED",
                             QW_STATUS_ERR_UNSUPPORTED,
                             "pdf/edit_image_unsupported");
                check(pixels == NULL && pixel_size == 0u,
                      "DCT pixel read failure clears outputs");
            }
            qw_report_destroy(report);
            report = NULL;
        }
        qw_pdf_edit_close(edit);
    }

    /* Encrypted source is rejected at open with an explicit diagnostic. */
    report = qw_report_create();
    {
        QwPdfEdit *rejected = NULL;
        QwStatus status = encrypted != NULL
                              ? qw_pdf_edit_open(encrypted, encrypted_size,
                                                 NULL, report, &rejected)
                              : QW_STATUS_ERR_FORMAT;
        check(status == QW_STATUS_ERR_SECURITY && rejected == NULL,
              "encrypted source rejected at open");
        check(report_has_error(report, "pdf/edit_encrypted"),
              "encrypted source diagnostic code");
        qw_report_destroy(report);
        report = NULL;
    }

    free(simple);
    free(rfc);
    free(jpeg);
    free(encrypted);
}

static void test_structure_warning(void) {
    uint8_t *input = NULL;
    size_t input_size = 0u;
    QwReport *report;
    QwPdfEdit *edit;
    QwPdfEditDraw draw;
    QwPdfEditChange change;
    QwTestOutput output;
    uint8_t expected8[8u * 8u * 3u];
    size_t i;

    check(read_file(QW_PDF_EDIT_FIXTURE_DIR "/with-structure.pdf", &input,
                    &input_size),
          "read structure fixture");
    report = qw_report_create();
    edit = input != NULL ? open_editor(input, input_size, report) : NULL;
    check(edit != NULL, "editor opens fixture with root structures");
    qw_report_destroy(report);
    if (edit == NULL) {
        free(input);
        return;
    }
    check(qw_pdf_edit_draw_count(edit) == 1u,
          "structure fixture has one direct image draw");
    check(qw_pdf_edit_draw_at(edit, 0u, &draw) == QW_STATUS_OK &&
              draw.editable,
          "structure fixture draw is editable");
    {
        static const uint8_t special[8][3] = {
            {10, 20, 30},   {255, 0, 0}, {0, 255, 0},   {0, 0, 255},
            {255, 255, 255}, {0, 0, 0},  {128, 64, 32}, {1, 2, 3}};
        for (i = 0u; i < sizeof(expected8); i++) {
            size_t pixel = i / 3u;
            size_t x = pixel % 8u;
            size_t y = pixel / 8u;
            if (pixel < 8u) {
                expected8[i] = special[pixel][i % 3u];
            } else if (i % 3u == 0u) {
                expected8[i] =
                    (uint8_t)((x * 17u + y * 3u + 5u) % 256u);
            } else if (i % 3u == 1u) {
                expected8[i] =
                    (uint8_t)((y * 19u + x * 5u + 20u) % 256u);
            } else {
                expected8[i] =
                    (uint8_t)((x * 7u + y * 29u + 40u) % 256u);
            }
        }
    }
    report = qw_report_create();
    memset(&change, 0, sizeof(change));
    check(qw_pdf_edit_grayscale(edit, draw.instance_id, &change, report) ==
              QW_STATUS_OK,
          "edit succeeds on document with root structures");
    check(!qw_report_failed(report), "edit itself does not report error");
    qw_report_destroy(report);

    check(output_init(&output), "structure output sink");
    report = qw_report_create();
    check(qw_pdf_edit_write(edit, &output.sink, report) == QW_STATUS_OK,
          "write document with root structures");
    check(qw_report_error(report) == NULL ||
              qw_report_error(report)->status == QW_STATUS_OK,
          "structure write has no error");
    check(report_has_warning(report, "pdf/compose_structure_dropped"),
          "write reports composition structure limitation warning");
    qw_report_destroy(report);
    output_close(&output);
    {
        QwArena *arena = qw_arena_create(8192);
        QwPdfDocument *doc = raw_open(output.buffer.data,
                                      output.buffer.size, arena);
        check(doc != NULL && qw_pdf_page_count(doc) == 1u,
              "structure output reopens with its page");
        if (doc != NULL) {
            uint8_t *edited_pixels = NULL;
            size_t edited_size = 0u;
            check(qw_pdf_dict_get(doc, doc->root, "Outlines") == NULL &&
                      qw_pdf_dict_get(doc, doc->root, "AcroForm") == NULL &&
                      qw_pdf_dict_get(doc, doc->root, "StructTreeRoot") ==
                          NULL,
                  "root outlines/form/tagged structures are explicitly dropped");
            check(raw_count_image_xobjects(doc) == 2u,
                  "structure output has original plus edited image");
            check(raw_page_image(doc, 0u, change.new_resource_name,
                                 &edited_pixels, &edited_size) &&
                      edited_size == sizeof(expected8) &&
                      pixels_are_grayscale_rgb(expected8, edited_pixels,
                                               64u),
                  "structure output edited image is grayscale");
            free(edited_pixels);
            qw_pdf_close(doc);
        }
        qw_arena_destroy(arena);
    }
    report = qw_report_create();
    {
        QwPdfEdit *reopened =
            open_editor(output.buffer.data, output.buffer.size, report);
        check(reopened != NULL, "structure output reopens in editor");
        if (reopened != NULL) {
            QwPdfEditDraw after;
            check(qw_pdf_edit_draw_count(reopened) == 1u &&
                      qw_pdf_edit_draw_at(reopened, 0u, &after) ==
                          QW_STATUS_OK &&
                      after.image_object == change.new_image_object,
                  "edited draw survives serialization with dropped structures");
            qw_pdf_edit_close(reopened);
        }
    }
    qw_report_destroy(report);
    output_free(&output);
    free(input);
    qw_pdf_edit_close(edit);
}

static void test_array_contents(void) {
    uint8_t *input = NULL;
    size_t input_size = 0u;
    QwReport *report;
    QwPdfEdit *edit;
    QwPdfEditDraw before0;
    QwPdfEditDraw before1;
    QwPdfEditDraw after0;
    QwPdfEditDraw after1;
    QwPdfEditChange change;
    uint8_t expected8[8u * 8u * 3u];
    uint8_t expected_gray[8u * 8u * 3u];
    QwTestOutput output;
    size_t i;

    check(read_file(QW_PDF_EDIT_FIXTURE_DIR "/array-contents.pdf", &input,
                    &input_size),
          "read array-contents fixture");
    report = qw_report_create();
    edit = input != NULL ? open_editor(input, input_size, report) : NULL;
    check(edit != NULL, "editor opens array-contents fixture");
    qw_report_destroy(report);
    if (edit == NULL) {
        free(input);
        return;
    }
    check(qw_pdf_edit_page_count(edit) == 1u &&
              qw_pdf_edit_draw_count(edit) == 2u,
          "array-contents has two draws on one page");
    check(qw_pdf_edit_draw_at(edit, 0u, &before0) == QW_STATUS_OK &&
              qw_pdf_edit_draw_at(edit, 1u, &before1) == QW_STATUS_OK,
          "read array-content draws");
    check(before0.content_index == 0u && before1.content_index == 1u &&
              before0.contents_object > 0u &&
              before0.contents_object == before1.contents_object &&
              before0.content_object > 0u &&
              before1.content_object > 0u &&
              before0.content_object != before1.content_object,
          "array provenance distinguishes stream and /Contents array objects");
    check(before0.image_object == before1.image_object &&
              before0.image_object > 0 &&
              before0.shared_draw_count == 2u &&
              before0.shared_page_count == 1u &&
              before0.editable && before1.editable,
          "draws in separate streams share one image object");
    {
        static const uint8_t special[8][3] = {
            {10, 20, 30},   {255, 0, 0}, {0, 255, 0},   {0, 0, 255},
            {255, 255, 255}, {0, 0, 0},  {128, 64, 32}, {1, 2, 3}};
        for (i = 0u; i < sizeof(expected8); i++) {
            size_t pixel = i / 3u;
            size_t x = pixel % 8u;
            size_t y = pixel / 8u;
            if (pixel < 8u) {
                expected8[i] = special[pixel][i % 3u];
            } else if (i % 3u == 0u) {
                expected8[i] =
                    (uint8_t)((x * 17u + y * 3u + 5u) % 256u);
            } else if (i % 3u == 1u) {
                expected8[i] =
                    (uint8_t)((y * 19u + x * 5u + 20u) % 256u);
            } else {
                expected8[i] =
                    (uint8_t)((x * 7u + y * 29u + 40u) % 256u);
            }
        }
    }
    check_read_pixels(edit, before0.instance_id, expected8,
                      sizeof(expected8), "array draw 0 pixels");
    check_read_pixels(edit, before1.instance_id, expected8,
                      sizeof(expected8), "array draw 1 pixels");

    report = qw_report_create();
    memset(&change, 0, sizeof(change));
    check(qw_pdf_edit_grayscale(edit, before1.instance_id, &change,
                                report) == QW_STATUS_OK,
          "edit draw in second content stream succeeds");
    check(!qw_report_failed(report), "array edit report has no error");
    qw_report_destroy(report);
    check(change.new_content_object > 0 &&
              change.new_content_object != before0.content_object &&
              change.new_content_object != before1.content_object &&
              change.new_contents_object > 0 &&
              change.new_contents_object != change.new_content_object &&
              change.new_contents_object != before0.contents_object,
          "array edit clones the changed stream and the /Contents array");
    check(change.new_image_object > 0 &&
              change.new_image_object != before0.image_object &&
              change.new_page_object > 0 &&
              change.new_resources_object > 0 &&
              change.new_xobject_dict_object > 0,
          "array edit creates new page/image/resources objects");
    check(qw_pdf_edit_find_draw(edit, before0.instance_id, &after0) ==
              QW_STATUS_OK &&
              qw_pdf_edit_find_draw(edit, before1.instance_id, &after1) ==
                  QW_STATUS_OK,
          "array draws found after edit");
    check(after0.image_object == before0.image_object &&
              after0.resource_name != NULL &&
              strcmp(after0.resource_name, "Im0") == 0 &&
              after0.content_object == before0.content_object &&
              after0.content_index == 0u &&
              after0.contents_object == change.new_contents_object &&
              after0.resources_object == change.new_resources_object &&
              after0.page_object == change.new_page_object &&
              after0.shared_draw_count == 1u,
          "unmodified first stream stays original inside new /Contents array");
    check_draw_matches_change(&after1, &change, "array");
    check(after1.content_index == 1u &&
              after1.content_object != after0.content_object &&
              after1.contents_object == after0.contents_object,
          "edited second stream and shared array identity");
    check_read_pixels(edit, before0.instance_id, expected8,
                      sizeof(expected8), "array unselected draw pixels unchanged");
    {
        const uint8_t *pixels = NULL;
        size_t size = 0u;
        check(qw_pdf_edit_read_pixels(edit, before1.instance_id, &pixels,
                                      &size, NULL) == QW_STATUS_OK &&
                  size == sizeof(expected_gray) && pixels != NULL &&
                  pixels_are_grayscale_rgb(expected8, pixels, 64u),
              "array edited draw pixels grayscale");
        if (pixels != NULL) {
            memcpy(expected_gray, pixels, size);
        }
    }

    check(output_init(&output), "array output sink");
    report = qw_report_create();
    check(qw_pdf_edit_write(edit, &output.sink, report) == QW_STATUS_OK,
          "write array-contents edited document");
    check(!qw_report_failed(report), "array write has no error");
    qw_report_destroy(report);
    output_close(&output);
    {
        QwArena *arena = qw_arena_create(8192);
        QwPdfDocument *doc = raw_open(output.buffer.data,
                                      output.buffer.size, arena);
        check(doc != NULL && qw_pdf_page_count(doc) == 1u,
              "array output parses");
        if (doc != NULL) {
            const QwPdfPage *page = qw_pdf_page(doc, 0u);
            QwPdfObj *contents =
                qw_pdf_dict_get(doc, page->dict, "Contents");
            QwPdfObj *stream0 = qw_pdf_array_get(doc, contents, 0u);
            QwPdfObj *stream1 = qw_pdf_array_get(doc, contents, 1u);
            check(contents != NULL && contents->kind == QW_PDF_ARRAY &&
                      contents->value.array.count == 2u &&
                      stream0 != NULL && stream0->kind == QW_PDF_STREAM &&
                      stream1 != NULL && stream1->kind == QW_PDF_STREAM &&
                      stream0->object_number != stream1->object_number,
                  "output /Contents is a two-stream array");
            check(raw_count_image_xobjects(doc) == 2u,
                  "array output has original plus new image objects");
            qw_pdf_close(doc);
        }
        qw_arena_destroy(arena);
    }
    report = qw_report_create();
    {
        QwPdfEdit *reopened =
            open_editor(output.buffer.data, output.buffer.size, report);
        check(reopened != NULL, "array-contents output reopens");
        if (reopened != NULL) {
            QwPdfEditDraw r0;
            QwPdfEditDraw r1;
            check(qw_pdf_edit_draw_count(reopened) == 2u &&
                      qw_pdf_edit_draw_at(reopened, 0u, &r0) ==
                          QW_STATUS_OK &&
                      qw_pdf_edit_draw_at(reopened, 1u, &r1) ==
                          QW_STATUS_OK,
                  "reopened array draws");
            check(r0.content_index == 0u && r1.content_index == 1u &&
                      r0.content_object != r1.content_object &&
                      r0.contents_object == r1.contents_object &&
                      r0.image_object != r1.image_object,
                  "reopened array stream/content/image identities");
            check_read_pixels(reopened, before0.instance_id, expected8,
                              sizeof(expected8),
                              "reopened unselected stream pixels");
            check_read_pixels(reopened, before1.instance_id, expected_gray,
                              sizeof(expected_gray),
                              "reopened edited stream pixels");
            qw_pdf_edit_close(reopened);
        }
    }
    qw_report_destroy(report);
    output_free(&output);
    free(input);
    qw_pdf_edit_close(edit);
}

int main(void) {
    test_one_page_shared_image();
    test_two_pages_shared();
    test_rgb_and_gray();
    test_unsupported_and_nested();
    test_independent_and_encrypted();
    test_structure_warning();
    test_array_contents();
    if (failures != 0) {
        fprintf(stderr, "pdf_edit_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("pdf_edit_test: all checks passed\n");
    return 0;
}
