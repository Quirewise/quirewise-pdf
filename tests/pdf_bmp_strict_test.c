/* Strict PDF-profile BMP rejection regression test.
 *
 * quirewise-pdf decodes BMP files through quirewise-bmp's strict
 * QW_BMP_DECODE_MODE_PDF profile. A rejected BMP must keep the historical
 * fallback: write succeeds, the report carries exactly one
 * pdf/image_not_embedded warning, the placeholder page is A4 without an image
 * XObject, and no /SMask is emitted. A valid control with the same RLE8
 * palette/header layout but an end-of-bitmap opcode must embed an image.
 * This file uses only the public PDF/core API and builds its own inputs.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf.h"

static int g_checks;
static int g_failures;

#define CHECK(condition)                                                       \
    do {                                                                       \
        g_checks++;                                                            \
        if (!(condition)) {                                                    \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__,             \
                    #condition);                                               \
            g_failures++;                                                      \
        }                                                                      \
    } while (0)

static void put16(uint8_t *p, unsigned value) {
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
}

static void put32(uint8_t *p, uint32_t value) {
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
    p[2] = (uint8_t)(value >> 16);
    p[3] = (uint8_t)(value >> 24);
}

/* Writes a 54-byte BMP header plus palette/pixel area left for the caller. */
static void bmp_header(uint8_t *buf, size_t size, uint32_t pixel_offset,
                       uint32_t dib_size, uint32_t width, uint32_t height,
                       uint16_t bpp, uint32_t compression, uint32_t clrused) {
    memset(buf, 0, size);
    buf[0] = 'B';
    buf[1] = 'M';
    put32(buf + 2, (uint32_t)size);
    put32(buf + 10, pixel_offset);
    put32(buf + 14, dib_size);
    put32(buf + 18, width);
    put32(buf + 22, height);
    put16(buf + 26, 1); /* planes */
    put16(buf + 28, bpp);
    put32(buf + 30, compression);
    put32(buf + 46, clrused);
}

static int buffer_contains(const QwBuffer *buffer, const char *needle) {
    size_t needle_size = strlen(needle);
    size_t index;
    if (buffer == NULL || needle_size == 0u || buffer->size < needle_size) {
        return 0;
    }
    for (index = 0; index + needle_size <= buffer->size; index++) {
        if (memcmp(buffer->data + index, needle, needle_size) == 0) {
            return 1;
        }
    }
    return 0;
}

/* expect_embedded: 1 for the valid RLE8 control, 0 for the six rejections. */
static void check_case(const char *label, const uint8_t *bmp, size_t bmp_size,
                       int expect_embedded) {
    QwError error;
    QwDocumentBuilder *builder;
    QwDocument *document;
    QwSection *section;
    QwBlock *block;
    QwImage image;
    QwBuffer output;
    QwSink sink;
    QwWriteOptions options;
    QwReport *report;
    int status = 0;
    size_t index;
    size_t warning_count = 0;
    int saw_warning = 0;

    qw_error_clear(&error);
    builder = qw_document_builder_create(&error);
    CHECK(builder != NULL);
    if (builder == NULL) return;
    section = qw_builder_add_flow_section(builder);
    CHECK(section != NULL);
    block = section != NULL
                ? qw_flow_section_add_block(section, QW_BLOCK_FIGURE)
                : NULL;
    CHECK(block != NULL);
    memset(&image, 0, sizeof(image));
    image.href = qw_arena_strdup(qw_document_builder_arena(builder),
                                 "media/bmp.bmp");
    image.alt = qw_arena_strdup(qw_document_builder_arena(builder), "BMP");
    image.media_type = qw_arena_strdup(qw_document_builder_arena(builder),
                                       "image/bmp");
    image.data = bmp;
    image.size = bmp_size;
    image.pixel_width = 2;
    image.pixel_height = 2;
    CHECK(block != NULL &&
          qw_block_set_figure(block, &image, NULL) == QW_STATUS_OK);
    document = qw_document_builder_finish(builder, &error);
    CHECK(document != NULL);
    if (document == NULL) return;

    qw_buffer_init(&output);
    qw_write_options_init(&options);
    report = qw_report_create();
    CHECK(report != NULL);
    CHECK(qw_sink_memory(&output, &sink) == QW_STATUS_OK);
    status = qw_write(document, "pdf", &options, &sink, report);
    qw_sink_close(&sink);
    CHECK(status == QW_STATUS_OK);
    CHECK(output.size > 0u);
    if (report != NULL) {
        warning_count = qw_report_warning_count(report);
        for (index = 0; index < warning_count; index++) {
            const QwWarning *warning = qw_report_warning(report, index);
            if (warning != NULL && warning->code != NULL &&
                strcmp(warning->code, "pdf/image_not_embedded") == 0) {
                saw_warning = 1;
            }
        }
    }
    if (expect_embedded) {
        CHECK(!saw_warning);
        CHECK(warning_count == 0u);
        CHECK(buffer_contains(&output, "/Subtype /Image"));
        CHECK(buffer_contains(&output,
                              "/Width 2 /Height 2 /BitsPerComponent 8"));
        CHECK(buffer_contains(&output, "/ColorSpace /DeviceRGB"));
        CHECK(!buffer_contains(&output, "/SMask"));
    } else {
        CHECK(saw_warning);
        CHECK(warning_count == 1u);
        CHECK(!buffer_contains(&output, "/Subtype /Image"));
        CHECK(!buffer_contains(&output, "/Im1 Do"));
        CHECK(!buffer_contains(&output, "/SMask"));
        CHECK(buffer_contains(&output, "/MediaBox [0 0 595 842]"));
    }
    if (report != NULL) qw_report_destroy(report);
    qw_buffer_free(&output);
    qw_document_free(document);
    (void)label;
}

int main(void) {
    QwError register_error;
    uint8_t rgb16[62];      /* 16-bit BI_RGB: not in the strict PDF set */
    uint8_t truncated[20];  /* BMP magic but fewer than 54 bytes */
    uint8_t non_bmp[62];    /* P6 stream prefix: not BMP/PNG/JPEG */
    uint8_t rle8_bad[70];   /* RLE8 stream without end-of-bitmap opcode */
    uint8_t rle8_ok[72];    /* same bytes plus 00 01: valid control */
    uint8_t overlap[74];    /* BITFIELDS R and G masks overlap */
    uint8_t alpha_mask[86]; /* 56-byte DIB with nonzero alpha mask at +66 */

    qw_error_clear(&register_error);
    CHECK(quirewise_pdf_register(&register_error) == QW_STATUS_OK);

    bmp_header(rgb16, sizeof(rgb16), 54u, 40u, 2u, 2u, 16u, 0u, 0u);
    check_case("BI_RGB 16-bit", rgb16, sizeof(rgb16), 0);

    memset(truncated, 0, sizeof(truncated));
    truncated[0] = 'B';
    truncated[1] = 'M';
    put32(truncated + 10, 54u);
    check_case("truncated header", truncated, sizeof(truncated), 0);

    memset(non_bmp, 0, sizeof(non_bmp));
    memcpy(non_bmp, "P6\n2 1\n255\n", 11u);
    check_case("non-BMP prefix", non_bmp, sizeof(non_bmp), 0);

    /* 2x2 8-bit RLE8, palette entries idx0=RGB(11,22,33) idx1=RGB(44,55,66).
     * Stream: run 2 of idx0, EOL, run 2 of idx1, EOL [, EOB]. */
    bmp_header(rle8_bad, sizeof(rle8_bad), 62u, 40u, 2u, 2u, 8u, 1u, 2u);
    rle8_bad[54] = 0x33u; rle8_bad[55] = 0x22u; rle8_bad[56] = 0x11u;
    rle8_bad[58] = 0x66u; rle8_bad[59] = 0x55u; rle8_bad[60] = 0x44u;
    rle8_bad[62] = 0x02u; rle8_bad[63] = 0x00u; rle8_bad[64] = 0x00u;
    rle8_bad[65] = 0x00u; rle8_bad[66] = 0x02u; rle8_bad[67] = 0x01u;
    rle8_bad[68] = 0x00u; rle8_bad[69] = 0x00u;
    check_case("RLE8 without EOB", rle8_bad, sizeof(rle8_bad), 0);

    bmp_header(rle8_ok, sizeof(rle8_ok), 62u, 40u, 2u, 2u, 8u, 1u, 2u);
    rle8_ok[54] = 0x33u; rle8_ok[55] = 0x22u; rle8_ok[56] = 0x11u;
    rle8_ok[58] = 0x66u; rle8_ok[59] = 0x55u; rle8_ok[60] = 0x44u;
    rle8_ok[62] = 0x02u; rle8_ok[63] = 0x00u; rle8_ok[64] = 0x00u;
    rle8_ok[65] = 0x00u; rle8_ok[66] = 0x02u; rle8_ok[67] = 0x01u;
    rle8_ok[68] = 0x00u; rle8_ok[69] = 0x00u; rle8_ok[70] = 0x00u;
    rle8_ok[71] = 0x01u;
    check_case("RLE8 with EOB (control)", rle8_ok, sizeof(rle8_ok), 1);

    /* 16-bit BITFIELDS: R and G both claim bits 11..15. */
    bmp_header(overlap, sizeof(overlap), 66u, 40u, 2u, 2u, 16u, 3u, 0u);
    put32(overlap + 54, 0x0000f800u);
    put32(overlap + 58, 0x0000f800u);
    put32(overlap + 62, 0x0000001fu);
    check_case("BITFIELDS overlap", overlap, sizeof(overlap), 0);

    /* 56-byte DIB: RGB masks are valid but the alpha mask at +66 is nonzero. */
    bmp_header(alpha_mask, sizeof(alpha_mask), 70u, 56u, 2u, 2u, 32u, 3u, 0u);
    put32(alpha_mask + 54, 0x00ff0000u);
    put32(alpha_mask + 58, 0x0000ff00u);
    put32(alpha_mask + 62, 0x000000ffu);
    put32(alpha_mask + 66, 0xff000000u);
    check_case("BITMAPV3 alpha mask", alpha_mask, sizeof(alpha_mask), 0);

    if (g_failures != 0) {
        fprintf(stderr, "quirewise_pdf_bmp_strict_test: %d of %d checks failed\n",
                g_failures, g_checks);
        return 1;
    }
    printf("quirewise_pdf_bmp_strict_test: %d checks passed\n", g_checks);
    return 0;
}
