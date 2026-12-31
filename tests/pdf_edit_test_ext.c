/* Part of the split pdf_edit_test executable (same checks as before). */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf.h"
#include "quirewise/pdf/pdf_edit.h"
#include "pdf_edit_test_support.h"

void test_rgb_and_gray(void) {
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

void test_unsupported_and_nested(void) {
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
              draws[1].editable && draws[1].width == 8u &&
              draws[1].height == 8u && draws[1].components == 3 &&
              draws[1].unsupported_reason == NULL,
          "DCT image is enumerable and editable (8-bit DeviceRGB JPEG)");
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
    expect_error(qw_pdf_edit_read_pixels(edit, draws[1].instance_id,
                                         &pixels, &pixel_size, report),
                 report, "FORMAT", QW_STATUS_ERR_FORMAT,
                 "pdf/edit_decode_failed");
    check(pixels == NULL && pixel_size == 0u,
          "placeholder DCT payload read failure clears outputs");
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
              after[1].editable == 1 && after[2].editable == 0,
          "only the selected draw image changed; DCT stays editable, CMYK "
          "remains unsupported");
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
            check(r1.editable && r1.unsupported_reason == NULL &&
                      strcmp(r1.resource_name, "ImDCT") == 0 &&
                      r1.width == 8u && r1.height == 8u &&
                      !r2.editable && r2.unsupported_reason != NULL &&
                      strcmp(r2.resource_name, "ImCMYK") == 0,
                  "reopened DCT draw is editable; CMYK draw remains "
                  "non-editable");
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

void test_independent_and_encrypted(void) {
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

    /* Existing DCT JPEG image PDF: direct draw enumerable and editable; the
     * pixels decode through the standalone JPEG decoder. */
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
            check(draw.editable && draw.unsupported_reason == NULL &&
                      draw.width == 32u && draw.height == 24u &&
                      draw.components == 3 && draw.resource_name != NULL,
                  "DCT image draw enumerable and editable");
            report = qw_report_create();
            {
                const uint8_t *pixels = NULL;
                size_t pixel_size = 0u;
                check(qw_pdf_edit_read_pixels(edit, draw.instance_id,
                                              &pixels, &pixel_size,
                                              report) == QW_STATUS_OK &&
                          pixels != NULL &&
                          pixel_size == 32u * 24u * 3u &&
                          !qw_report_failed(report),
                      "DCT pixels decode through the public JPEG decoder");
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

void test_structure_warning(void) {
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

void test_array_contents(void) {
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
