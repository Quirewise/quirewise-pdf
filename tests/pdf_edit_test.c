/* Part of the split pdf_edit_test executable (same checks as before). */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf.h"
#include "quirewise/pdf/pdf_edit.h"
#include "pdf_edit_test_support.h"

void test_one_page_shared_image(void) {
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

void test_two_pages_shared(void) {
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


int main(void) {
    test_one_page_shared_image();
    test_two_pages_shared();
    test_rgb_and_gray();
    test_unsupported_and_nested();
    test_independent_and_encrypted();
    test_structure_warning();
    test_array_contents();
    test_page_rotate();
    test_rotate_draw();
    test_rotate_draw_close_offsets();
    if (failures != 0) {
        fprintf(stderr, "pdf_edit_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("pdf_edit_test: all checks passed\n");
    return 0;
}
