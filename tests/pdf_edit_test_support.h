/* Shared helpers for the split pdf_edit_test executable. */
#ifndef PDF_EDIT_TEST_SUPPORT_H
#define PDF_EDIT_TEST_SUPPORT_H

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

#ifdef __cplusplus
extern "C" {
#endif

extern int failures;

typedef struct QwTestOutput {
    QwBuffer buffer;
    QwSink sink;
} QwTestOutput;

void check(int condition, const char *message);
int output_init(QwTestOutput *output);
void output_close(QwTestOutput *output);
void output_free(QwTestOutput *output);
int read_file(const char *path, uint8_t **out_data, size_t *out_size);
int bytes_equal(const uint8_t *a, size_t a_size, const uint8_t *b, size_t b_size);
int bytes_contain(const uint8_t *data, size_t size, const char *needle);
QwPdfEdit *open_editor(const uint8_t *data, size_t size, QwReport *report);
QwPdfDocument *raw_open(const uint8_t *data, size_t size, QwArena *arena);
size_t raw_count_image_xobjects(QwPdfDocument *document);
int raw_page_image(QwPdfDocument *document, size_t page_index, const char *name, uint8_t **out_data, size_t *out_size);
long long raw_page_content_object(QwPdfDocument *document, size_t page_index);
long long raw_page_resources_object(QwPdfDocument *document, size_t page_index);
long long raw_page_object(QwPdfDocument *document, size_t page_index);
uint8_t *raw_page_content_copy(QwPdfDocument *document, size_t page_index, size_t *out_size);
int report_has_error(const QwReport *report, const char *code);
int report_has_warning(const QwReport *report, const char *code);
void expect_error(QwStatus status, QwReport *report, const char *expected_status_name, QwStatus expected_status, const char *code);
/* expected image helpers (match tests/tools/make_edit_fixtures.py) */
void expected_rgb_samples(uint8_t *out);
void expected_gray8(uint8_t *out);
int pixels_are_grayscale_rgb(const uint8_t *original, const uint8_t *got, size_t pixel_count);
void check_draw_matches_change(const QwPdfEditDraw *draw, const QwPdfEditChange *change, const char *prefix);
void check_read_pixels(const QwPdfEdit *edit, uint64_t id, const uint8_t *expected, size_t expected_size, const char *message);

/* Test entry points (order preserved by main()). */
void test_one_page_shared_image(void);
void test_two_pages_shared(void);
void test_rgb_and_gray(void);
void test_unsupported_and_nested(void);
void test_independent_and_encrypted(void);
void test_structure_warning(void);
void test_array_contents(void);
void test_page_rotate(void);
void test_rotate_draw(void);
void test_rotate_draw_close_offsets(void);

#ifdef __cplusplus
}
#endif

#endif /* PDF_EDIT_TEST_SUPPORT_H */
