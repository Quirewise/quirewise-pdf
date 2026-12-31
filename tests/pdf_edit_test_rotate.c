/* Part of the split pdf_edit_test executable (same checks as before). */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf.h"
#include "quirewise/pdf/pdf_edit.h"
#include "pdf_edit_test_support.h"

/* ------------------------------ ALG3 page rotation tests ------------------ */

static int raw_page_rotate(QwPdfDocument *document, size_t page_index) {
    const QwPdfPage *page = qw_pdf_page(document, page_index);
    return page != NULL ? page->rotate : -1;
}

static int raw_page_explicit_rotate(QwPdfDocument *document,
                                    size_t page_index,
                                    long long *out_rotate) {
    const QwPdfPage *page = qw_pdf_page(document, page_index);
    QwPdfObj *rotate;
    if (page == NULL) {
        return 0;
    }
    rotate = qw_pdf_dict_get(document, page->dict, "Rotate");
    if (rotate == NULL || rotate->kind != QW_PDF_INT) {
        return 0;
    }
    *out_rotate = (long long)qw_pdf_obj_int(document, rotate, -999);
    return 1;
}

static uint8_t *raw_image_raw_copy(QwPdfDocument *document, size_t page_index,
                                   const char *name, size_t *out_size) {
    const QwPdfPage *page = qw_pdf_page(document, page_index);
    QwPdfObj *resources;
    QwPdfObj *xobjects;
    QwPdfObj *image;
    const uint8_t *raw;
    uint8_t *copy;
    size_t size = 0u;
    *out_size = 0u;
    if (page == NULL) {
        return NULL;
    }
    resources = qw_pdf_resolve(document, page->resources);
    xobjects = qw_pdf_dict_get(document, resources, "XObject");
    image = qw_pdf_dict_get(document, xobjects, name);
    if (image == NULL || image->kind != QW_PDF_STREAM) {
        return NULL;
    }
    raw = qw_pdf_stream_raw(document, image, &size);
    if (raw == NULL) {
        return NULL;
    }
    copy = (uint8_t *)malloc(size != 0u ? size : 1u);
    if (copy == NULL) {
        return NULL;
    }
    if (size != 0u) {
        memcpy(copy, raw, size);
    }
    *out_size = size;
    return copy;
}

static int write_raw_open(const QwPdfEdit *edit, QwTestOutput *output,
                          QwArena **out_arena, QwPdfDocument **out_doc) {
    QwReport *write_report = qw_report_create();
    QwStatus write_status;
    *out_arena = NULL;
    *out_doc = NULL;
    if (!output_init(output)) {
        return 0;
    }
    write_status = qw_pdf_edit_write(
        edit, &output->sink, write_report != NULL ? write_report : NULL);
    if (write_status != QW_STATUS_OK) {
        const QwError *error =
            write_report != NULL ? qw_report_error(write_report) : NULL;
        fprintf(stderr,
                "pdf_edit_test: write failed status=%d code=%s message=%s\n",
                (int)write_status,
                error != NULL && error->code != NULL ? error->code : "",
                error != NULL && error->message != NULL ? error->message : "");
        if (write_report != NULL) {
            qw_report_destroy(write_report);
        }
        output_close(output);
        output_free(output);
        return 0;
    }
    if (write_report != NULL) {
        qw_report_destroy(write_report);
    }
    output_close(output);
    *out_arena = qw_arena_create(8192);
    if (*out_arena == NULL) {
        return 0;
    }
    *out_doc = raw_open(output->buffer.data, output->buffer.size, *out_arena);
    return *out_doc != NULL;
}

static void write_raw_close(QwTestOutput *output, QwArena *arena,
                            QwPdfDocument *document) {
    if (document != NULL) {
        qw_pdf_close(document);
    }
    if (arena != NULL) {
        qw_arena_destroy(arena);
    }
    output_free(output);
}

static int rotation_draw_identity_equal(const QwPdfEditDraw *a,
                                        const QwPdfEditDraw *b) {
    return a->instance_id == b->instance_id &&
           a->page_index == b->page_index &&
           a->draw_index == b->draw_index &&
           a->image_object == b->image_object &&
           a->content_object == b->content_object &&
           a->contents_object == b->contents_object &&
           a->content_offset == b->content_offset &&
           a->resource_name != NULL && b->resource_name != NULL &&
           strcmp(a->resource_name, b->resource_name) == 0 &&
           a->shared_draw_count == b->shared_draw_count &&
           a->shared_page_count == b->shared_page_count;
}

void test_page_rotate(void) {
    uint8_t *input = NULL;
    size_t input_size = 0u;
    uint8_t *inherited = NULL;
    size_t inherited_size = 0u;
    QwPdfEdit *edit = NULL;
    QwPdfEdit *restored = NULL;
    QwPdfEdit *inherit_edit = NULL;
    QwPdfEditHistoryInfo before;
    QwPdfEditHistoryInfo after;
    QwPdfEditDraw first_before;
    QwPdfEditDraw second_before;
    QwPdfEditDraw first_after;
    QwPdfEditDraw second_after;
    QwTestOutput output;
    QwArena *arena = NULL;
    QwArena *out_arena = NULL;
    QwPdfDocument *doc = NULL;
    uint8_t *orig_image_raw = NULL;
    size_t orig_image_raw_size = 0u;
    uint8_t *out_image_raw = NULL;
    size_t out_image_raw_size = 0u;
    uint8_t expected_rgb[16u * 16u * 3u];
    QwBuffer project;
    long long explicit_rotate = 0;

    check(read_file(QW_PDF_EDIT_FIXTURE_DIR "/one-page-two-draws.pdf",
                    &input, &input_size),
          "rotation fixture opens as file");
    check(read_file(QW_PDF_EDIT_FIXTURE_DIR "/inherited-rotate90.pdf",
                    &inherited, &inherited_size),
          "inherited rotation fixture opens as file");
    if (input == NULL || inherited == NULL) {
        free(input);
        free(inherited);
        return;
    }
    memset(&output, 0, sizeof(output));
    qw_buffer_init(&project);
    expected_rgb_samples(expected_rgb);

    memset(&first_before, 0, sizeof(first_before));
    memset(&second_before, 0, sizeof(second_before));
    edit = open_editor(input, input_size, NULL);
    check(edit != NULL, "editor opens rotation fixture");
    if (edit != NULL) {
        check(qw_pdf_edit_history_info(edit, &before) == QW_STATUS_OK &&
                  before.undo_depth == 0u && before.state_count == 1u,
              "rotation baseline history");
        arena = qw_arena_create(8192);
        doc = raw_open(input, input_size, arena);
        check(doc != NULL && raw_page_rotate(doc, 0u) == 0 &&
                  !raw_page_explicit_rotate(doc, 0u, &explicit_rotate),
              "fixture starts unrotated without explicit /Rotate");
        if (doc != NULL) {
            orig_image_raw =
                raw_image_raw_copy(doc, 0u, "Im0", &orig_image_raw_size);
            check(orig_image_raw != NULL && orig_image_raw_size > 0u,
                  "fixture image stream raw bytes captured");
        }
        if (doc != NULL) {
            qw_pdf_close(doc);
        }
        if (arena != NULL) {
            qw_arena_destroy(arena);
        }
        doc = NULL;
        arena = NULL;

        check(qw_pdf_edit_page_rotate(NULL, 0u, 90, NULL) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT,
              "NULL edit page rotation rejected");
        check(qw_pdf_edit_page_rotate(edit, 0u, 45, NULL) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT,
              "non-multiple-of-90 rotation rejected");
        check(qw_pdf_edit_page_rotate(edit, 1u, 90, NULL) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT,
              "out-of-range page rotation rejected");
        check(qw_pdf_edit_history_info(edit, &after) == QW_STATUS_OK &&
                  memcmp(&before, &after, sizeof(before)) == 0,
              "rejected rotations leave history unchanged");
        check(qw_pdf_edit_draw_at(edit, 0u, &first_before) == QW_STATUS_OK &&
                  qw_pdf_edit_draw_at(edit, 1u, &second_before) ==
                      QW_STATUS_OK,
              "baseline draws captured");
        check(qw_pdf_edit_page_rotate(edit, 0u, 90, NULL) == QW_STATUS_OK,
              "rotate page 90 clockwise");
        check(qw_pdf_edit_history_info(edit, &after) == QW_STATUS_OK &&
                  after.undo_depth == before.undo_depth + 1u &&
                  after.state_count == before.state_count + 1u &&
                  after.revision == before.revision + 1u,
              "rotation adds exactly one history revision");
        check(qw_pdf_edit_draw_count(edit) == 2u &&
                  qw_pdf_edit_draw_at(edit, 0u, &first_after) ==
                      QW_STATUS_OK &&
                  qw_pdf_edit_draw_at(edit, 1u, &second_after) ==
                      QW_STATUS_OK &&
                  rotation_draw_identity_equal(&first_before, &first_after) &&
                  rotation_draw_identity_equal(&second_before, &second_after),
              "rotation preserves draw ids, image object, content offsets, "
              "resource name and sharing");
        check_read_pixels(edit, first_before.instance_id, expected_rgb,
                          sizeof(expected_rgb),
                          "rotated page pixels are intact");
        check(qw_pdf_edit_page_rotate(edit, 0u, 45, NULL) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT,
              "invalid rotation after valid edit rejected");
        {
            QwPdfEditHistoryInfo now;
            check(qw_pdf_edit_history_info(edit, &now) == QW_STATUS_OK &&
                      memcmp(&now, &after, sizeof(now)) == 0,
                  "late invalid rotation leaves history unchanged");
        }

        check(write_raw_open(edit, &output, &out_arena, &doc),
              "rotated document writes and parses");
        if (doc != NULL) {
            check(raw_page_rotate(doc, 0u) == 90,
                  "written page carries effective /Rotate 90");
            check(raw_page_explicit_rotate(doc, 0u, &explicit_rotate) &&
                      explicit_rotate == 90,
                  "written page has explicit /Rotate 90");
            out_image_raw =
                raw_image_raw_copy(doc, 0u, "Im0", &out_image_raw_size);
            check(out_image_raw != NULL &&
                      out_image_raw_size == orig_image_raw_size &&
                      bytes_equal(out_image_raw, out_image_raw_size,
                                  orig_image_raw, orig_image_raw_size),
                  "image stream raw bytes unchanged by page rotation");
            free(out_image_raw);
            out_image_raw = NULL;
        }
        {
            QwPdfEdit *reopened =
                open_editor(output.buffer.data, output.buffer.size, NULL);
            QwPdfEditDraw r0;
            QwPdfEditDraw r1;
            check(reopened != NULL &&
                      qw_pdf_edit_draw_at(reopened, 0u, &r0) ==
                          QW_STATUS_OK &&
                      qw_pdf_edit_draw_at(reopened, 1u, &r1) ==
                          QW_STATUS_OK &&
                      r0.instance_id == first_before.instance_id &&
                      r1.instance_id == second_before.instance_id &&
                      r0.content_offset == first_before.content_offset &&
                      r1.content_offset == second_before.content_offset &&
                      r0.resource_name != NULL &&
                      strcmp(r0.resource_name, "Im0") == 0,
                  "reopened rotated document keeps draw ids, offsets and "
                  "resource name");
            if (reopened != NULL) {
                check_read_pixels(reopened, first_before.instance_id,
                                  expected_rgb, sizeof(expected_rgb),
                                  "reopened rotated page pixels intact");
                qw_pdf_edit_close(reopened);
            }
        }
        write_raw_close(&output, out_arena, doc);
        out_arena = NULL;
        doc = NULL;

        check(qw_pdf_edit_save_project(edit, &project, NULL) == QW_STATUS_OK &&
                  project.size > 0u,
              "save project containing page rotation");
        check(qw_pdf_edit_open_project(project.data, project.size, NULL, NULL,
                                       &restored) == QW_STATUS_OK &&
                  restored != NULL,
              "reopen project containing page rotation");
        if (restored != NULL) {
            QwPdfEditHistoryInfo ph;
            check(qw_pdf_edit_history_info(restored, &ph) == QW_STATUS_OK &&
                      ph.undo_depth == after.undo_depth &&
                      ph.revision == after.revision,
                  "project restores rotation revision");
            check(write_raw_open(restored, &output, &out_arena, &doc) &&
                      doc != NULL,
                  "restored project writes and parses");
            if (doc != NULL) {
                check(raw_page_rotate(doc, 0u) == 90 &&
                          raw_page_explicit_rotate(doc, 0u,
                                                   &explicit_rotate) &&
                          explicit_rotate == 90,
                      "restored project page rotation is 90");
            }
            write_raw_close(&output, out_arena, doc);
            out_arena = NULL;
            doc = NULL;
            check(qw_pdf_edit_undo(restored, NULL) == QW_STATUS_OK &&
                      write_raw_open(restored, &output, &out_arena, &doc) &&
                      doc != NULL &&
                      raw_page_rotate(doc, 0u) == 0,
                  "project undo restores unrotated page");
            write_raw_close(&output, out_arena, doc);
            out_arena = NULL;
            doc = NULL;
            check(qw_pdf_edit_redo(restored, NULL) == QW_STATUS_OK &&
                      write_raw_open(restored, &output, &out_arena, &doc) &&
                      doc != NULL && raw_page_rotate(doc, 0u) == 90,
                  "project redo restores rotated page");
            write_raw_close(&output, out_arena, doc);
            out_arena = NULL;
            doc = NULL;
            qw_pdf_edit_close(restored);
            restored = NULL;
        }

        check(qw_pdf_edit_page_rotate(edit, 0u, 270, NULL) == QW_STATUS_OK &&
                  write_raw_open(edit, &output, &out_arena, &doc) &&
                  doc != NULL && raw_page_rotate(doc, 0u) == 0,
              "incremental +270 rotation wraps back to 0");
        write_raw_close(&output, out_arena, doc);
        out_arena = NULL;
        doc = NULL;
        check(qw_pdf_edit_page_rotate(edit, 0u, -90, NULL) == QW_STATUS_OK &&
                  write_raw_open(edit, &output, &out_arena, &doc) &&
                  doc != NULL && raw_page_rotate(doc, 0u) == 270,
              "negative -90 rotation wraps to 270");
        write_raw_close(&output, out_arena, doc);
        out_arena = NULL;
        doc = NULL;
        check(qw_pdf_edit_page_rotate(edit, 0u, 90, NULL) == QW_STATUS_OK,
              "rotate +90 from 270 returns to 0");
        check(qw_pdf_edit_undo(edit, NULL) == QW_STATUS_OK &&
                  write_raw_open(edit, &output, &out_arena, &doc) &&
                  doc != NULL && raw_page_rotate(doc, 0u) == 270,
              "undo restores effective rotation 270");
        write_raw_close(&output, out_arena, doc);
        out_arena = NULL;
        doc = NULL;
        check(qw_pdf_edit_undo(edit, NULL) == QW_STATUS_OK &&
                  write_raw_open(edit, &output, &out_arena, &doc) &&
                  doc != NULL && raw_page_rotate(doc, 0u) == 0,
              "undo restores the intermediate effective rotation 0");
        write_raw_close(&output, out_arena, doc);
        out_arena = NULL;
        doc = NULL;
        check(qw_pdf_edit_redo(edit, NULL) == QW_STATUS_OK &&
                  write_raw_open(edit, &output, &out_arena, &doc) &&
                  doc != NULL && raw_page_rotate(doc, 0u) == 270,
              "redo restores effective rotation 270");
        write_raw_close(&output, out_arena, doc);
        out_arena = NULL;
        doc = NULL;
        check(qw_pdf_edit_undo(edit, NULL) == QW_STATUS_OK &&
                  qw_pdf_edit_undo(edit, NULL) == QW_STATUS_OK &&
                  qw_pdf_edit_undo(edit, NULL) == QW_STATUS_OK &&
                  write_raw_open(edit, &output, &out_arena, &doc) &&
                  doc != NULL && raw_page_rotate(doc, 0u) == 0 &&
                  !raw_page_explicit_rotate(doc, 0u, &explicit_rotate),
              "undo to baseline removes explicit /Rotate and leaves page "
              "unrotated");
        write_raw_close(&output, out_arena, doc);
        out_arena = NULL;
        doc = NULL;
    }

    /* Inherited page-tree /Rotate 90: a rotation edit writes an explicit
     * override; undo restores inheritance (no page-level /Rotate). */
    arena = qw_arena_create(8192);
    doc = raw_open(inherited, inherited_size, arena);
    check(doc != NULL && raw_page_rotate(doc, 0u) == 90 &&
              !raw_page_explicit_rotate(doc, 0u, &explicit_rotate),
          "inherited fixture starts at effective 90 without explicit /Rotate");
    if (doc != NULL) {
        qw_pdf_close(doc);
    }
    if (arena != NULL) {
        qw_arena_destroy(arena);
    }
    arena = NULL;
    doc = NULL;
    inherit_edit = open_editor(inherited, inherited_size, NULL);
    check(inherit_edit != NULL,
          "editor opens inherited rotation fixture");
    if (inherit_edit != NULL) {
        check(qw_pdf_edit_page_rotate(inherit_edit, 0u, 45, NULL) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT,
              "inherited fixture rejects non-multiple-of-90 rotation");
        check(qw_pdf_edit_page_rotate(inherit_edit, 0u, 90, NULL) ==
                      QW_STATUS_OK &&
                  write_raw_open(inherit_edit, &output, &out_arena, &doc) &&
                  doc != NULL && raw_page_rotate(doc, 0u) == 180 &&
                  raw_page_explicit_rotate(doc, 0u, &explicit_rotate) &&
                  explicit_rotate == 180,
              "inherited 90 plus 90 writes explicit /Rotate 180");
        write_raw_close(&output, out_arena, doc);
        out_arena = NULL;
        doc = NULL;
        check(qw_pdf_edit_undo(inherit_edit, NULL) == QW_STATUS_OK &&
                  write_raw_open(inherit_edit, &output, &out_arena, &doc) &&
                  doc != NULL && raw_page_rotate(doc, 0u) == 90,
              "undo restores inherited effective /Rotate 90");
        write_raw_close(&output, out_arena, doc);
        out_arena = NULL;
        doc = NULL;
        check(qw_pdf_edit_page_rotate(inherit_edit, 0u, 270, NULL) ==
                      QW_STATUS_OK &&
                  write_raw_open(inherit_edit, &output, &out_arena, &doc) &&
                  doc != NULL && raw_page_rotate(doc, 0u) == 0,
              "inherited 90 plus 270 wraps to effective rotation 0");
        write_raw_close(&output, out_arena, doc);
        out_arena = NULL;
        doc = NULL;
        qw_pdf_edit_close(inherit_edit);
    }

    qw_buffer_free(&project);
    free(orig_image_raw);
    free(out_image_raw);
    if (restored != NULL) {
        qw_pdf_edit_close(restored);
    }
    if (edit != NULL) {
        qw_pdf_edit_close(edit);
    }
    free(input);
    free(inherited);
}

/* ------------------------------ ALG3 draw instance rotation tests --------- */

static size_t count_substring(const uint8_t *data, size_t size,
                              const char *needle) {
    size_t needle_size = strlen(needle);
    size_t count = 0u;
    size_t index;
    if (needle_size == 0u || size < needle_size) {
        return 0u;
    }
    for (index = 0u; index + needle_size <= size; index++) {
        if (memcmp(data + index, needle, needle_size) == 0) {
            count++;
        }
    }
    return count;
}

void test_rotate_draw(void) {
    uint8_t *input = NULL;
    size_t input_size = 0u;
    uint8_t *flipped = NULL;
    size_t flipped_size = 0u;
    QwPdfEdit *edit = NULL;
    QwPdfEdit *restored = NULL;
    QwPdfEdit *flip_edit = NULL;
    QwPdfEditHistoryInfo before;
    QwPdfEditHistoryInfo after;
    QwPdfEditDraw d0_before;
    QwPdfEditDraw d1_before;
    QwPdfEditDraw d0_after;
    QwPdfEditDraw d1_after;
    QwTestOutput output;
    QwArena *arena = NULL;
    QwArena *out_arena = NULL;
    QwPdfDocument *doc = NULL;
    uint8_t *orig_image = NULL;
    size_t orig_image_size = 0u;
    uint8_t *out_image = NULL;
    size_t out_image_size = 0u;
    uint8_t expected_rgb[16u * 16u * 3u];
    QwBuffer project;
    QwPdfEditChange change;
    size_t prefix_len = strlen("q 0 -1 1 0 0 1 cm ");
    size_t prefix_270 = strlen("q 0 1 -1 0 1 0 cm ");

    check(read_file(QW_PDF_EDIT_FIXTURE_DIR "/one-page-two-draws.pdf",
                    &input, &input_size),
          "draw rotation fixture read");
    check(read_file(QW_PDF_EDIT_FIXTURE_DIR "/flipped-draw.pdf", &flipped,
                    &flipped_size),
          "flipped draw fixture read");
    if (input == NULL || flipped == NULL) {
        free(input);
        free(flipped);
        return;
    }
    expected_rgb_samples(expected_rgb);
    memset(&output, 0, sizeof(output));
    memset(&change, 0, sizeof(change));
    qw_buffer_init(&project);

    arena = qw_arena_create(8192);
    doc = raw_open(input, input_size, arena);
    check(doc != NULL, "draw rotation fixture raw parses");
    if (doc != NULL) {
        orig_image = raw_image_raw_copy(doc, 0u, "Im0", &orig_image_size);
        check(orig_image != NULL && orig_image_size > 0u,
              "draw rotation baseline image bytes captured");
        qw_pdf_close(doc);
    }
    if (arena != NULL) {
        qw_arena_destroy(arena);
    }
    arena = NULL;
    doc = NULL;

    edit = open_editor(input, input_size, NULL);
    check(edit != NULL, "editor opens draw rotation fixture");
    if (edit != NULL) {
        check(qw_pdf_edit_history_info(edit, &before) == QW_STATUS_OK &&
                  before.undo_depth == 0u,
              "draw rotation baseline history");
        check(qw_pdf_edit_draw_at(edit, 0u, &d0_before) == QW_STATUS_OK &&
                  qw_pdf_edit_draw_at(edit, 1u, &d1_before) == QW_STATUS_OK,
              "draw rotation baseline draws");
        check(qw_pdf_edit_rotate_draw(NULL, d1_before.instance_id, 90, NULL,
                                      NULL) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT,
              "NULL edit draw rotation rejected");
        check(qw_pdf_edit_rotate_draw(edit, d1_before.instance_id, 45, NULL,
                                      NULL) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT,
              "non-multiple-of-90 draw rotation rejected");
        check(qw_pdf_edit_rotate_draw(edit, 0xffffffffffffffffull, 90, NULL,
                                      NULL) != QW_STATUS_OK,
              "unknown draw rotation target rejected");
        check(qw_pdf_edit_history_info(edit, &after) == QW_STATUS_OK &&
                  memcmp(&before, &after, sizeof(before)) == 0,
              "rejected draw rotations leave history unchanged");

        check(qw_pdf_edit_rotate_draw(edit, d1_before.instance_id, 90,
                                      &change, NULL) == QW_STATUS_OK,
              "rotate second draw 90 clockwise");
        check(qw_pdf_edit_history_info(edit, &after) == QW_STATUS_OK &&
                  after.undo_depth == before.undo_depth + 1u &&
                  after.state_count == before.state_count + 1u &&
                  after.revision == before.revision + 1u,
              "draw rotation adds exactly one history revision");
        check(qw_pdf_edit_draw_count(edit) == 2u &&
                  qw_pdf_edit_draw_at(edit, 0u, &d0_after) == QW_STATUS_OK &&
                  qw_pdf_edit_draw_at(edit, 1u, &d1_after) == QW_STATUS_OK,
              "draws remain after instance rotation");
        check(d0_after.instance_id == d0_before.instance_id &&
                  d1_after.instance_id == d1_before.instance_id &&
                  d0_after.image_object == d0_before.image_object &&
                  d1_after.image_object == d1_before.image_object &&
                  d0_after.resource_name != NULL &&
                  d1_after.resource_name != NULL &&
                  strcmp(d0_after.resource_name, "Im0") == 0 &&
                  strcmp(d1_after.resource_name, "Im0") == 0 &&
                  d0_after.shared_draw_count == 2u &&
                  d1_after.shared_draw_count == 2u &&
                  d0_after.shared_page_count == 1u &&
                  d1_after.shared_page_count == 1u,
              "instance rotation preserves draw ids, shared image, resource "
              "name and sharing counts");
        check(d0_after.content_offset == d0_before.content_offset &&
                  d1_after.content_offset ==
                      d1_before.content_offset + prefix_len &&
                  d0_after.content_object == d1_after.content_object &&
                  d0_after.content_object != d0_before.content_object &&
                  d0_after.contents_object == d1_after.contents_object,
              "instance rotation clones the content stream and shifts only "
              "affected token offsets");
        check(change.instance_id == d1_before.instance_id &&
                  change.new_image_object == 0 &&
                  change.new_resource_name[0] == '\0' &&
                  change.new_resources_object == 0 &&
                  change.new_xobject_dict_object == 0 &&
                  change.new_page_object > 0 &&
                  change.new_content_object == d1_after.content_object &&
                  change.new_contents_object == change.new_content_object &&
                  change.content_offset == d1_after.content_offset,
              "instance rotation change describes new page/content only");
        check_read_pixels(edit, d0_before.instance_id, expected_rgb,
                          sizeof(expected_rgb),
                          "unrotated draw pixels intact");
        check_read_pixels(edit, d1_before.instance_id, expected_rgb,
                          sizeof(expected_rgb),
                          "rotated draw image pixels intact");

        check(write_raw_open(edit, &output, &out_arena, &doc),
              "instance-rotated document writes and parses");
        if (doc != NULL) {
            size_t content_size = 0u;
            uint8_t *content =
                raw_page_content_copy(doc, 0u, &content_size);
            check(content != NULL &&
                      bytes_contain(
                          content, content_size,
                          "q 16 0 0 16 60 50 cm q 0 -1 1 0 0 1 cm /Im0 Do Q Q") &&
                      bytes_contain(content, content_size,
                                    "q 16 0 0 16 10 50 cm /Im0 Do Q") &&
                      count_substring(content, content_size, "/Im0 Do") == 2u,
                  "written content wraps only the rotated draw with the "
                  "clockwise 90-degree matrix");
            out_image = raw_image_raw_copy(doc, 0u, "Im0", &out_image_size);
            check(out_image != NULL &&
                      out_image_size == orig_image_size &&
                      bytes_equal(out_image, out_image_size, orig_image,
                                  orig_image_size),
                  "instance rotation leaves the compressed image stream "
                  "bytes unchanged");
            free(out_image);
            out_image = NULL;
            free(content);
        }
        {
            QwPdfEdit *reopened =
                open_editor(output.buffer.data, output.buffer.size, NULL);
            QwPdfEditDraw r0;
            QwPdfEditDraw r1;
            check(reopened != NULL &&
                      qw_pdf_edit_draw_count(reopened) == 2u &&
                      qw_pdf_edit_draw_at(reopened, 0u, &r0) == QW_STATUS_OK &&
                      qw_pdf_edit_draw_at(reopened, 1u, &r1) ==
                          QW_STATUS_OK &&
                      r0.image_object == r1.image_object &&
                      r0.instance_id == d0_before.instance_id &&
                      r1.instance_id == d1_before.instance_id,
                  "reopened instance-rotated document keeps two draws sharing "
                  "the original image");
            if (reopened != NULL) {
                qw_pdf_edit_close(reopened);
            }
        }
        write_raw_close(&output, out_arena, doc);
        out_arena = NULL;
        doc = NULL;

        check(qw_pdf_edit_rotate_draw(edit, d0_before.instance_id, -90, NULL,
                                      NULL) == QW_STATUS_OK,
              "rotate first draw -90 (270 clockwise)");
        check(qw_pdf_edit_draw_at(edit, 0u, &d0_after) == QW_STATUS_OK &&
                  qw_pdf_edit_draw_at(edit, 1u, &d1_after) == QW_STATUS_OK &&
                  d0_after.instance_id == d0_before.instance_id &&
                  d1_after.instance_id == d1_before.instance_id &&
                  d0_after.content_offset ==
                      d0_before.content_offset + prefix_270 &&
                  d1_after.content_offset ==
                      d1_before.content_offset + prefix_270 +
                          prefix_len + 2u,
              "second instance rotation shifts offsets and preserves ids of "
              "both draws");
        check_read_pixels(edit, d0_before.instance_id, expected_rgb,
                          sizeof(expected_rgb),
                          "draw 0 pixels intact after rotation");
        check_read_pixels(edit, d1_before.instance_id, expected_rgb,
                          sizeof(expected_rgb),
                          "draw 1 pixels intact after second rotation");
        check(write_raw_open(edit, &output, &out_arena, &doc),
              "two instance rotations write and parse");
        if (doc != NULL) {
            size_t content_size = 0u;
            uint8_t *content =
                raw_page_content_copy(doc, 0u, &content_size);
            check(content != NULL &&
                      bytes_contain(
                          content, content_size,
                          "q 16 0 0 16 10 50 cm q 0 1 -1 0 1 0 cm /Im0 Do Q Q") &&
                      bytes_contain(
                          content, content_size,
                          "q 0 -1 1 0 0 1 cm /Im0 Do Q Q") &&
                      count_substring(content, content_size, "/Im0 Do") == 2u,
                  "two rotated instances carry their own clockwise wrapper "
                  "while sharing one image");
            free(content);
        }
        write_raw_close(&output, out_arena, doc);
        out_arena = NULL;
        doc = NULL;

        check(qw_pdf_edit_undo(edit, NULL) == QW_STATUS_OK &&
                  qw_pdf_edit_draw_at(edit, 0u, &d0_after) == QW_STATUS_OK &&
                  qw_pdf_edit_draw_at(edit, 1u, &d1_after) == QW_STATUS_OK &&
                  d0_after.instance_id == d0_before.instance_id &&
                  d1_after.instance_id == d1_before.instance_id &&
                  d0_after.content_offset == d0_before.content_offset &&
                  d1_after.content_offset ==
                      d1_before.content_offset + prefix_len,
              "undo restores first-rotation offsets and preserves ids");
        check(qw_pdf_edit_undo(edit, NULL) == QW_STATUS_OK &&
                  qw_pdf_edit_draw_at(edit, 0u, &d0_after) == QW_STATUS_OK &&
                  qw_pdf_edit_draw_at(edit, 1u, &d1_after) == QW_STATUS_OK &&
                  d0_after.instance_id == d0_before.instance_id &&
                  d1_after.instance_id == d1_before.instance_id &&
                  d0_after.content_offset == d0_before.content_offset &&
                  d1_after.content_offset == d1_before.content_offset,
              "undo to baseline restores offsets and preserves ids");
        check(write_raw_open(edit, &output, &out_arena, &doc) &&
                  doc != NULL,
              "baseline after undo writes");
        if (doc != NULL) {
            size_t content_size = 0u;
            uint8_t *content =
                raw_page_content_copy(doc, 0u, &content_size);
            check(content != NULL &&
                      !bytes_contain(content, content_size, " cm /Im0 Do Q Q") &&
                      count_substring(content, content_size, "/Im0 Do") == 2u,
                  "undo removes both rotation wrappers from written content");
            free(content);
        }
        write_raw_close(&output, out_arena, doc);
        out_arena = NULL;
        doc = NULL;
        check(qw_pdf_edit_redo(edit, NULL) == QW_STATUS_OK &&
                  qw_pdf_edit_redo(edit, NULL) == QW_STATUS_OK &&
                  qw_pdf_edit_draw_at(edit, 0u, &d0_after) == QW_STATUS_OK &&
                  qw_pdf_edit_draw_at(edit, 1u, &d1_after) == QW_STATUS_OK &&
                  d0_after.instance_id == d0_before.instance_id &&
                  d1_after.instance_id == d1_before.instance_id &&
                  d0_after.content_offset ==
                      d0_before.content_offset + prefix_270 &&
                  d1_after.content_offset ==
                      d1_before.content_offset + prefix_270 + prefix_len + 2u,
              "redo restores both rotations, offsets and ids");

        check(qw_pdf_edit_save_project(edit, &project, NULL) == QW_STATUS_OK &&
                  project.size > 0u,
              "save project with instance rotations");
        check(qw_pdf_edit_open_project(project.data, project.size, NULL, NULL,
                                       &restored) == QW_STATUS_OK &&
                  restored != NULL,
              "reopen project with instance rotations");
        if (restored != NULL) {
            QwPdfEditDraw pr0;
            QwPdfEditDraw pr1;
            QwPdfEditHistoryInfo ph;
            check(qw_pdf_edit_draw_count(restored) == 2u &&
                      qw_pdf_edit_draw_at(restored, 0u, &pr0) ==
                          QW_STATUS_OK &&
                      qw_pdf_edit_draw_at(restored, 1u, &pr1) ==
                          QW_STATUS_OK &&
                      pr0.instance_id == d0_before.instance_id &&
                      pr1.instance_id == d1_before.instance_id &&
                      pr0.content_offset == d0_after.content_offset &&
                      pr1.content_offset == d1_after.content_offset,
                  "restored project keeps instance-rotated ids and offsets");
            check(qw_pdf_edit_history_info(restored, &ph) == QW_STATUS_OK &&
                      ph.undo_depth == 2u,
                  "restored project keeps two undoable rotation revisions");
            check(write_raw_open(restored, &output, &out_arena, &doc) &&
                      doc != NULL,
                  "restored project writes");
            if (doc != NULL) {
                size_t content_size = 0u;
                uint8_t *content =
                    raw_page_content_copy(doc, 0u, &content_size);
                check(content != NULL &&
                          count_substring(content, content_size,
                                          " cm /Im0 Do Q Q") == 2u &&
                          count_substring(content, content_size,
                                          "/Im0 Do") == 2u,
                      "restored project writes both rotation wrappers");
                free(content);
            }
            write_raw_close(&output, out_arena, doc);
            out_arena = NULL;
            doc = NULL;
            check(qw_pdf_edit_undo(restored, NULL) == QW_STATUS_OK &&
                      qw_pdf_edit_undo(restored, NULL) == QW_STATUS_OK &&
                      write_raw_open(restored, &output, &out_arena, &doc) &&
                      doc != NULL,
                  "project undo twice writes baseline");
            if (doc != NULL) {
                size_t content_size = 0u;
                uint8_t *content =
                    raw_page_content_copy(doc, 0u, &content_size);
                check(content != NULL &&
                          count_substring(content, content_size,
                                          " cm /Im0 Do Q Q") == 0u,
                      "project undo twice removes both rotation wrappers");
                free(content);
            }
            write_raw_close(&output, out_arena, doc);
            out_arena = NULL;
            doc = NULL;
            qw_pdf_edit_close(restored);
            restored = NULL;
        }
    }

    /* Mirrored placement CTM: a visually clockwise +90 rotation must use the
     * 270-degree local matrix (0 1 -1 0 1 0) because det(CTM) < 0. */
    flip_edit = open_editor(flipped, flipped_size, NULL);
    check(flip_edit != NULL, "editor opens flipped fixture");
    if (flip_edit != NULL) {
        QwPdfEditDraw fd;
        QwPdfEditDraw fa;
        check(qw_pdf_edit_draw_count(flip_edit) == 1u &&
                  qw_pdf_edit_draw_at(flip_edit, 0u, &fd) == QW_STATUS_OK,
              "flipped fixture has one draw");
        check(qw_pdf_edit_rotate_draw(flip_edit, fd.instance_id, 90, NULL,
                                      NULL) == QW_STATUS_OK,
              "rotate mirrored-placement draw +90");
        check(qw_pdf_edit_draw_count(flip_edit) == 1u &&
                  qw_pdf_edit_draw_at(flip_edit, 0u, &fa) == QW_STATUS_OK &&
                  fa.instance_id == fd.instance_id,
              "flipped draw id survives rotation");
        check(write_raw_open(flip_edit, &output, &out_arena, &doc) &&
                  doc != NULL,
              "mirrored rotation writes and parses");
        if (doc != NULL) {
            size_t content_size = 0u;
            uint8_t *content =
                raw_page_content_copy(doc, 0u, &content_size);
            check(content != NULL &&
                      bytes_contain(
                          content, content_size,
                          "q 16 0 0 -16 10 50 cm q 0 1 -1 0 1 0 cm /Im0 Do Q Q"),
                  "mirrored CTM uses the 270-degree local matrix for visual "
                  "clockwise rotation");
            {
                uint8_t *flip_image =
                    raw_image_raw_copy(doc, 0u, "Im0", &out_image_size);
                check(flip_image != NULL && out_image_size == 4u,
                      "mirrored fixture image stream remains present");
                free(flip_image);
            }
            free(content);
        }
        write_raw_close(&output, out_arena, doc);
        out_arena = NULL;
        doc = NULL;
        qw_pdf_edit_close(flip_edit);
    }

    qw_buffer_free(&project);
    free(orig_image);
    free(out_image);
    if (restored != NULL) {
        qw_pdf_edit_close(restored);
    }
    if (edit != NULL) {
        qw_pdf_edit_close(edit);
    }
    free(input);
    free(flipped);
}

/* Regression for the case where the rotated draw's new /Name offset equals
 * another draw's previous /Name offset (18-byte 90-degree wrapper prefix). */
void test_rotate_draw_close_offsets(void) {
    uint8_t *input = NULL;
    size_t input_size = 0u;
    QwPdfEdit *edit = NULL;
    QwPdfEdit *restored = NULL;
    QwPdfEditDraw b0;
    QwPdfEditDraw b1;
    QwPdfEditDraw a0;
    QwPdfEditDraw a1;
    QwPdfEditDraw found;
    QwTestOutput output;
    QwArena *out_arena = NULL;
    QwPdfDocument *doc = NULL;
    QwBuffer project;
    size_t prefix_len = strlen("q 0 -1 1 0 0 1 cm ");

    check(read_file(QW_PDF_EDIT_FIXTURE_DIR "/close-draws.pdf", &input,
                    &input_size),
          "close-offset fixture read");
    if (input == NULL) {
        return;
    }
    memset(&output, 0, sizeof(output));
    qw_buffer_init(&project);
    edit = open_editor(input, input_size, NULL);
    check(edit != NULL, "close-offset fixture opens");
    if (edit != NULL) {
        check(qw_pdf_edit_draw_count(edit) == 2u &&
                  qw_pdf_edit_draw_at(edit, 0u, &b0) == QW_STATUS_OK &&
                  qw_pdf_edit_draw_at(edit, 1u, &b1) == QW_STATUS_OK &&
                  b0.content_offset == 0u && b1.content_offset == 18u &&
                  b0.instance_id == QW_PDF_EDIT_DRAW_ID(0u, 0u) &&
                  b1.instance_id == QW_PDF_EDIT_DRAW_ID(0u, 1u) &&
                  b0.image_object == b1.image_object,
              "close-offset fixture has two draws 18 bytes apart sharing one "
              "image");
        check(qw_pdf_edit_rotate_draw(edit, b0.instance_id, 90, NULL, NULL) ==
                  QW_STATUS_OK,
              "rotate first close-offset draw 90");
        check(qw_pdf_edit_draw_count(edit) == 2u &&
                  qw_pdf_edit_draw_at(edit, 0u, &a0) == QW_STATUS_OK &&
                  qw_pdf_edit_draw_at(edit, 1u, &a1) == QW_STATUS_OK &&
                  a0.content_offset == b0.content_offset + prefix_len &&
                  a1.content_offset == b1.content_offset + prefix_len + 2u,
              "close-offset rotation shifts both token offsets as expected");
        check(a0.instance_id == QW_PDF_EDIT_DRAW_ID(0u, 0u) &&
                  a1.instance_id == QW_PDF_EDIT_DRAW_ID(0u, 1u) &&
                  a0.instance_id != a1.instance_id &&
                  qw_pdf_edit_find_draw(edit, b0.instance_id, &found) ==
                      QW_STATUS_OK &&
                  found.instance_id == b0.instance_id &&
                  qw_pdf_edit_find_draw(edit, b1.instance_id, &found) ==
                      QW_STATUS_OK &&
                  found.instance_id == b1.instance_id,
              "close-offset rotation preserves distinct stable instance ids "
              "for both draws");
        check(qw_pdf_edit_rotate_draw(edit, b1.instance_id, 90, NULL, NULL) ==
                  QW_STATUS_OK,
              "rotate second close-offset draw after first");
        check(qw_pdf_edit_draw_at(edit, 0u, &a0) == QW_STATUS_OK &&
                  qw_pdf_edit_draw_at(edit, 1u, &a1) == QW_STATUS_OK &&
                  a0.instance_id == QW_PDF_EDIT_DRAW_ID(0u, 0u) &&
                  a1.instance_id == QW_PDF_EDIT_DRAW_ID(0u, 1u) &&
                  a0.content_offset == b0.content_offset + prefix_len &&
                  a1.content_offset ==
                      b1.content_offset + prefix_len + prefix_len + 2u,
              "second close-offset rotation keeps both ids distinct and "
              "updates offsets");
        check(qw_pdf_edit_undo(edit, NULL) == QW_STATUS_OK &&
                  qw_pdf_edit_draw_at(edit, 0u, &a0) == QW_STATUS_OK &&
                  qw_pdf_edit_draw_at(edit, 1u, &a1) == QW_STATUS_OK &&
                  a0.instance_id == QW_PDF_EDIT_DRAW_ID(0u, 0u) &&
                  a1.instance_id == QW_PDF_EDIT_DRAW_ID(0u, 1u) &&
                  a0.content_offset == b0.content_offset + prefix_len &&
                  a1.content_offset == b1.content_offset + prefix_len + 2u,
              "undo of close-offset rotation restores ids and offsets");
        check(qw_pdf_edit_undo(edit, NULL) == QW_STATUS_OK &&
                  qw_pdf_edit_draw_at(edit, 0u, &a0) == QW_STATUS_OK &&
                  qw_pdf_edit_draw_at(edit, 1u, &a1) == QW_STATUS_OK &&
                  a0.instance_id == b0.instance_id &&
                  a1.instance_id == b1.instance_id &&
                  a0.content_offset == b0.content_offset &&
                  a1.content_offset == b1.content_offset,
              "undo to close-offset baseline restores distinct original ids");
        check(qw_pdf_edit_redo(edit, NULL) == QW_STATUS_OK &&
                  qw_pdf_edit_redo(edit, NULL) == QW_STATUS_OK &&
                  qw_pdf_edit_draw_at(edit, 0u, &a0) == QW_STATUS_OK &&
                  qw_pdf_edit_draw_at(edit, 1u, &a1) == QW_STATUS_OK &&
                  a0.instance_id == b0.instance_id &&
                  a1.instance_id == b1.instance_id &&
                  a0.content_offset == b0.content_offset + prefix_len &&
                  a1.content_offset ==
                      b1.content_offset + prefix_len + prefix_len + 2u,
              "redo of close-offset rotations restores ids and offsets");
        check(write_raw_open(edit, &output, &out_arena, &doc) &&
                  doc != NULL,
              "close-offset rotated document writes");
        if (doc != NULL) {
            size_t content_size = 0u;
            uint8_t *content =
                raw_page_content_copy(doc, 0u, &content_size);
            check(content != NULL &&
                      bytes_contain(content, content_size,
                                    "q 0 -1 1 0 0 1 cm /A Do Q") &&
                      bytes_contain(content, content_size, "/B Do"),
                  "close-offset rotated output carries the /A wrapper and "
                  "keeps /B");
            free(content);
        }
        write_raw_close(&output, out_arena, doc);
        out_arena = NULL;
        doc = NULL;
        check(qw_pdf_edit_save_project(edit, &project, NULL) == QW_STATUS_OK &&
                  qw_pdf_edit_open_project(project.data, project.size, NULL,
                                           NULL, &restored) == QW_STATUS_OK &&
                  restored != NULL,
              "close-offset rotated project reopens");
        if (restored != NULL) {
            check(qw_pdf_edit_draw_count(restored) == 2u &&
                      qw_pdf_edit_draw_at(restored, 0u, &a0) ==
                          QW_STATUS_OK &&
                      qw_pdf_edit_draw_at(restored, 1u, &a1) ==
                          QW_STATUS_OK &&
                      a0.instance_id == b0.instance_id &&
                      a1.instance_id == b1.instance_id &&
                      a0.instance_id != a1.instance_id &&
                      a0.content_offset == b0.content_offset + prefix_len &&
                      a1.content_offset ==
                          b1.content_offset + prefix_len + prefix_len + 2u,
                  "replayed project keeps distinct close-offset ids and "
                  "offsets");
            check(qw_pdf_edit_undo(restored, NULL) == QW_STATUS_OK &&
                      qw_pdf_edit_undo(restored, NULL) == QW_STATUS_OK &&
                      qw_pdf_edit_draw_at(restored, 0u, &a0) ==
                          QW_STATUS_OK &&
                      qw_pdf_edit_draw_at(restored, 1u, &a1) ==
                          QW_STATUS_OK &&
                      a0.instance_id == b0.instance_id &&
                      a1.instance_id == b1.instance_id &&
                      a0.content_offset == b0.content_offset &&
                      a1.content_offset == b1.content_offset,
                  "project undo restores close-offset baseline ids");
            qw_pdf_edit_close(restored);
            restored = NULL;
        }
    }
    qw_buffer_free(&project);
    if (restored != NULL) {
        qw_pdf_edit_close(restored);
    }
    if (edit != NULL) {
        qw_pdf_edit_close(edit);
    }
    free(input);
}
