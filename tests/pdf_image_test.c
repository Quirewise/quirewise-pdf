#include <stdio.h>

#include "pdf_image_fixture_macros.h"
#include <string.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf.h"
#include "quirewise/png/png.h"

static const char *qw_pdf_fixture_path(const char *name) {
    static char buffers[8][1024];
    static size_t next;
    char *buffer = buffers[next++ % 8u];
    snprintf(buffer, sizeof(buffers[0]), "%s/%s", QW_PDF_FIXTURE_DIR, name);
    return buffer;
}

#define QW_PDF_FIXTURE_PATH(name) qw_pdf_fixture_path(name)



#ifndef QW_PDF_IMAGE_JPEG
#  define QW_PDF_IMAGE_JPEG "image-jpeg.pdf"
#endif
#ifndef QW_PDF_IMAGE_JPX
#  define QW_PDF_IMAGE_JPX "image-jpx.pdf"
#endif
#ifndef QW_PDF_IMAGE_DCT_DECODE
#  define QW_PDF_IMAGE_DCT_DECODE "image-dct-decode.pdf"
#endif
#ifndef QW_PDF_IMAGE_CMYK_JPEG
#  define QW_PDF_IMAGE_CMYK_JPEG "image-cmyk-jpeg.pdf"
#endif
#ifndef QW_PDF_IMAGE_GRAY16_MASK
#  define QW_PDF_IMAGE_GRAY16_MASK "image-gray16-mask.pdf"
#endif
#ifndef QW_PDF_IMAGE_DCT_SMASK_MASK
#  define QW_PDF_IMAGE_DCT_SMASK_MASK "image-dct-smask-mask.pdf"
#endif
#ifndef QW_PDF_IMAGE_JPX_DECODE
#  define QW_PDF_IMAGE_JPX_DECODE "image-jpx-decode.pdf"
#endif
#ifndef QW_PDF_IMAGE_JPX_SMASK
#  define QW_PDF_IMAGE_JPX_SMASK "image-jpx-smask.pdf"
#endif
#ifndef QW_PDF_PAGE_ROTATE90
#  define QW_PDF_PAGE_ROTATE90 "page-rotate90.pdf"
#endif
#ifndef QW_PDF_PAGE_ROTATE270
#  define QW_PDF_PAGE_ROTATE270 "page-rotate270.pdf"
#endif
#ifndef QW_PDF_SHADING_AXIAL
#  define QW_PDF_SHADING_AXIAL "shading-axial.pdf"
#endif
#ifndef QW_PDF_SHADING_RADIAL
#  define QW_PDF_SHADING_RADIAL "shading-radial.pdf"
#endif
#ifndef QW_PDF_FILL_RECT
#  define QW_PDF_FILL_RECT "fill-rect.pdf"
#endif
#ifndef QW_PDF_FILL_TRIANGLE
#  define QW_PDF_FILL_TRIANGLE "fill-triangle.pdf"
#endif
#ifndef QW_PDF_STROKE_RECT
#  define QW_PDF_STROKE_RECT "stroke-rect.pdf"
#endif
#ifndef QW_PDF_CLIP_FILL
#  define QW_PDF_CLIP_FILL "clip-fill.pdf"
#endif
#ifndef QW_PDF_CLIP_IMAGE
#  define QW_PDF_CLIP_IMAGE "clip-image.pdf"
#endif
#ifndef QW_PDF_CROPBOX
#  define QW_PDF_CROPBOX "cropbox.pdf"
#endif
#ifndef QW_PDF_DASH_LINE
#  define QW_PDF_DASH_LINE "dash-line.pdf"
#endif
#ifndef QW_PDF_BEZIER_CIRCLE
#  define QW_PDF_BEZIER_CIRCLE "bezier-circle.pdf"
#endif
#ifndef QW_PDF_TYPE3_GLYPH
#  define QW_PDF_TYPE3_GLYPH "type3-glyph.pdf"
#endif
#ifndef QW_PDF_TYPE3_TWO
#  define QW_PDF_TYPE3_TWO "type3-two.pdf"
#endif
#ifndef QW_PDF_TTF_TEXT
#  define QW_PDF_TTF_TEXT "ttf-text.pdf"
#endif
#ifndef QW_PDF_CFF_TEXT
#  define QW_PDF_CFF_TEXT "cff-text.pdf"
#endif
#ifndef QW_PDF_TILING_PATTERN
#  define QW_PDF_TILING_PATTERN "tiling-pattern.pdf"
#endif
#ifndef QW_PDF_IMAGE_CHAIN
#  define QW_PDF_IMAGE_CHAIN "image-chain-a85-dct.pdf"
#endif
#ifndef QW_PDF_IMAGE_CMYK
#  define QW_PDF_IMAGE_CMYK "image-raw-cmyk.pdf"
#endif
#ifndef QW_PDF_IMAGE_RGB16
#  define QW_PDF_IMAGE_RGB16 "image-raw-rgb16.pdf"
#endif
#ifndef QW_PDF_IMAGE_INDEXED8
#  define QW_PDF_IMAGE_INDEXED8 "image-indexed8.pdf"
#endif
#ifndef QW_PDF_IMAGE_INDEXED4_MASK
#  define QW_PDF_IMAGE_INDEXED4_MASK "image-indexed4-mask.pdf"
#endif
#ifndef QW_PDF_IMAGE_INDEXED1
#  define QW_PDF_IMAGE_INDEXED1 "image-indexed1.pdf"
#endif
#ifndef QW_PDF_IMAGE_GRAY1
#  define QW_PDF_IMAGE_GRAY1 "image-gray1-inverted.pdf"
#endif
#ifndef QW_PDF_IMAGE_LAB
#  define QW_PDF_IMAGE_LAB "image-lab.pdf"
#endif
#ifndef QW_PDF_IMAGE_CALRGB
#  define QW_PDF_IMAGE_CALRGB "image-calrgb.pdf"
#endif
#ifndef QW_PDF_IMAGE_CALGRAY
#  define QW_PDF_IMAGE_CALGRAY "image-calgray.pdf"
#endif
#ifndef QW_PDF_IMAGE_SMASK
#  define QW_PDF_IMAGE_SMASK "image-smask.pdf"
#endif
#ifndef QW_PDF_PAGE_REALS
#  define QW_PDF_PAGE_REALS "page-reals.pdf"
#endif
#ifndef QW_PDF_IMAGE_MASK_KEY
#  define QW_PDF_IMAGE_MASK_KEY "image-mask-key.pdf"
#endif
#ifndef QW_PDF_IMAGE_STENCIL
#  define QW_PDF_IMAGE_STENCIL "image-mask-stencil.pdf"
#endif
#ifndef QW_PDF_IMAGE_G32D
#  define QW_PDF_IMAGE_G32D "image-ccitt-g32d.pdf"
#endif
#ifndef QW_PDF_IMAGE_INDEXED_LAB
#  define QW_PDF_IMAGE_INDEXED_LAB "image-indexed-lab.pdf"
#endif
#ifndef QW_PDF_IMAGE_INLINE_RAW
#  define QW_PDF_IMAGE_INLINE_RAW "image-inline-raw.pdf"
#endif
#ifndef QW_PDF_IMAGE_INLINE_FLATE
#  define QW_PDF_IMAGE_INLINE_FLATE "image-inline-flate.pdf"
#endif
#ifndef QW_PDF_IMAGE_INLINE_DCT
#  define QW_PDF_IMAGE_INLINE_DCT "image-inline-dct.pdf"
#endif
#ifndef QW_PDF_IMAGE_SEPARATION
#  define QW_PDF_IMAGE_SEPARATION "image-separation.pdf"
#endif
#ifndef QW_PDF_IMAGE_DEVICEN
#  define QW_PDF_IMAGE_DEVICEN "image-devicen.pdf"
#endif
#ifndef QW_PDF_IMAGE_TYPE4
#  define QW_PDF_IMAGE_TYPE4 "image-type4.pdf"
#endif
#ifndef QW_PDF_IMAGE_CMYK
#  define QW_PDF_IMAGE_CMYK "image-cmyk.pdf"
#endif
#ifndef QW_PDF_IMAGE_GROUP4
#  define QW_PDF_IMAGE_GROUP4 "image-group4.pdf"
#endif
#ifndef QW_PDF_IMAGE_INDEXED_STREAM
#  define QW_PDF_IMAGE_INDEXED_STREAM "image-indexed-stream.pdf"
#endif
#ifndef QW_PDF_IMAGE_ALPHA_SMASK
#  define QW_PDF_IMAGE_ALPHA_SMASK "image-alpha-smask.pdf"
#endif
#ifndef QW_PDF_IMAGE_SMASK_DECODE
#  define QW_PDF_IMAGE_SMASK_DECODE "image-smask-decode.pdf"
#endif
#ifndef QW_PDF_IMAGE_FLIP_H
#  define QW_PDF_IMAGE_FLIP_H "image-flip-h.pdf"
#endif
#ifndef QW_PDF_IMAGE_FLIP_V
#  define QW_PDF_IMAGE_FLIP_V "image-flip-v.pdf"
#endif
#ifndef QW_PDF_IMAGE_FLIP_BOTH
#  define QW_PDF_IMAGE_FLIP_BOTH "image-flip-both.pdf"
#endif
#ifndef QW_PDF_IMAGE_SMASK_1BIT
#  define QW_PDF_IMAGE_SMASK_1BIT "image-smask-1bit.pdf"
#endif
#ifndef QW_PDF_IMAGE_SMASK_4BIT
#  define QW_PDF_IMAGE_SMASK_4BIT "image-smask-4bit.pdf"
#endif
#ifndef QW_PDF_IMAGE_DCT_SMASK
#  define QW_PDF_IMAGE_DCT_SMASK "image-dct-smask.pdf"
#endif
#ifndef QW_PDF_IMAGE_DCT_FLIP
#  define QW_PDF_IMAGE_DCT_FLIP "image-dct-flip.pdf"
#endif
#ifndef QW_PDF_IMAGE_FILTER_HEX
#  define QW_PDF_IMAGE_FILTER_HEX "image-filter-hex.pdf"
#endif
#ifndef QW_PDF_IMAGE_FILTER_LZW
#  define QW_PDF_IMAGE_FILTER_LZW "image-filter-lzw.pdf"
#endif
#ifndef QW_PDF_IMAGE_FILTER_PREDICTOR
#  define QW_PDF_IMAGE_FILTER_PREDICTOR "image-filter-predictor.pdf"
#endif
#ifndef QW_PDF_IMAGE_MASK_KEY
#  define QW_PDF_IMAGE_MASK_KEY "image-mask-key.pdf"
#endif
#ifndef QW_PDF_IMAGE_STENCIL
#  define QW_PDF_IMAGE_STENCIL "image-stencil.pdf"
#endif
#ifndef QW_PDF_IMAGE_GRAY_DECODE
#  define QW_PDF_IMAGE_GRAY_DECODE "image-gray-decode.pdf"
#endif
#ifndef QW_PDF_IMAGE_INLINE_DECODE
#  define QW_PDF_IMAGE_INLINE_DECODE "image-inline-decode.pdf"
#endif
#ifndef QW_PDF_IMAGE_INLINE_CCITT
#  define QW_PDF_IMAGE_INLINE_CCITT "image-inline-ccitt.pdf"
#endif
#ifndef QW_PDF_IMAGE_INLINE_STENCIL
#  define QW_PDF_IMAGE_INLINE_STENCIL "image-inline-stencil.pdf"
#endif
#ifndef QW_PDF_IMAGE_INLINE_FILTER_ARRAY
#  define QW_PDF_IMAGE_INLINE_FILTER_ARRAY "image-inline-filter-array.pdf"
#endif
#ifndef QW_PDF_IMAGE_INLINE_INDEXED
#  define QW_PDF_IMAGE_INLINE_INDEXED "image-inline-indexed.pdf"
#endif
#ifndef QW_PDF_IMAGE_INLINE_MASK
#  define QW_PDF_IMAGE_INLINE_MASK "image-inline-mask.pdf"
#endif
#ifndef QW_PDF_IMAGE_INLINE_IM_MASK
#  define QW_PDF_IMAGE_INLINE_IM_MASK "image-inline-im-mask.pdf"
#endif
#ifndef QW_PDF_IMAGE_JPX
#  define QW_PDF_IMAGE_JPX "image-jpx.pdf"
#endif
#ifndef QW_PDF_IMAGE_DCT_DECODE
#  define QW_PDF_IMAGE_DCT_DECODE "image-dct-decode.pdf"
#endif

static int fail(const char *message) {
    fprintf(stderr, "pdf_image_test: %s\n", message);
    return 1;
}

static const QwFixedBlock *first_image_block(const char *path,
                                             QwDocument **out_document) {
    QwReadOptions options;
    QwSource source;
    QwError error;
    QwDocument *document = NULL;
    const QwFixedView *fixed;
    const QwFixedBlock *result = NULL;
    int status;

    *out_document = NULL;
    qw_read_options_init(&options);
    options.format_hint = "pdf";
    qw_error_clear(&error);
    status = qw_source_file(path, &source, &error);
    if (status != QW_STATUS_OK) {
        return NULL;
    }
    status = qw_read(&source, &options, &document, NULL);
    qw_source_close(&source);
    if (status != QW_STATUS_OK || document == NULL) {
        qw_document_free(document);
        return NULL;
    }
    fixed = qw_document_fixed(document);
    if (fixed != NULL) {
        size_t page, block;
        for (page = 0; page < fixed->page_count && result == NULL; page++) {
            for (block = 0; block < fixed->pages[page].block_count; block++) {
                const QwFixedBlock *candidate = &fixed->pages[page].blocks[block];
                if (candidate->kind == QW_FIXED_IMAGE) {
                    result = candidate;
                    break;
                }
            }
        }
    }
    *out_document = document;
    return result;
}

static int check_image_named(const char *path, const char *media_type,
                             unsigned char first, unsigned char second) {
    QwDocument *document = NULL;
    const QwFixedBlock *block = first_image_block(path, &document);

    if (block == NULL) {
        qw_document_free(document);
        fprintf(stderr, "pdf_image_test[%s]: no Fixed image block\n", path);
        return 1;
    }
    if (block->image.size < 4u || block->image.data == NULL) {
        qw_document_free(document);
        fprintf(stderr, "pdf_image_test[%s]: empty payload\n", path);
        return 1;
    }
    if (block->image.media_type == NULL ||
        strcmp(block->image.media_type, media_type) != 0) {
        qw_document_free(document);
        fprintf(stderr, "pdf_image_test[%s]: media type %s, expected %s\n",
                path, block->image.media_type ? block->image.media_type
                                              : "(none)",
                media_type);
        return 1;
    }
    if (block->image.data[0] != first || block->image.data[1] != second) {
        qw_document_free(document);
        fprintf(stderr,
                "pdf_image_test[%s]: signature %02X %02X, expected %02X %02X\n",
                path, block->image.data[0], block->image.data[1], first,
                second);
        return 1;
    }
    if (block->image.pixel_width == 0u || block->image.pixel_height == 0u) {
        qw_document_free(document);
        return fail("pixel dimensions were not recorded");
    }
    qw_document_free(document);
    return 0;
}

static int check_image(const char *path, const char *media_type,
                       unsigned char first, unsigned char second) {
    return check_image_named(path, media_type, first, second);
}

static int check_image_rgb_pattern(const char *path) {
    QwDocument *document = NULL;
    const QwFixedBlock *block = first_image_block(path, &document);
    uint8_t *pixels = NULL;
    uint32_t width = 0u;
    uint32_t height = 0u;
    int ok = 0;
    size_t i;
    if (block == NULL) {
        qw_document_free(document);
        return fail("raw predictor fixture has no Fixed image block");
    }
    if (qwpng_decode_rgb8(block->image.data, block->image.size, &pixels,
                          &width, &height) != QW_STATUS_OK ||
        width != 4u || height != 4u || pixels == NULL) {
        qw_document_free(document);
        return fail("raw predictor PNG payload did not decode");
    }
    for (i = 0u; i < 16u; i++) {
        size_t x = i % 4u;
        size_t y = i / 4u;
        if (pixels[i * 3u] != (uint8_t)(x * 60u) ||
            pixels[i * 3u + 1u] != (uint8_t)(y * 60u) ||
            pixels[i * 3u + 2u] != (uint8_t)((x + y) * 30u)) {
            ok = 0;
            break;
        }
        ok = 1;
    }
    qwpng_free(pixels);
    qw_document_free(document);
    if (!ok) {
        return fail("raw predictor PNG pixels differ from source samples");
    }
    return 0;
}

static int check_image_4bit_pattern(const char *path) {
    QwDocument *document = NULL;
    const QwFixedBlock *block = first_image_block(path, &document);
    uint8_t *pixels = NULL;
    uint32_t width = 0u;
    uint32_t height = 0u;
    int ok = 1;
    size_t i;
    if (block == NULL) {
        qw_document_free(document);
        return fail("4-bit predictor fixture has no Fixed image block");
    }
    if (qwpng_decode_rgb8(block->image.data, block->image.size, &pixels,
                          &width, &height) != QW_STATUS_OK ||
        width != 4u || height != 4u || pixels == NULL) {
        qw_document_free(document);
        return fail("4-bit predictor PNG payload did not decode");
    }
    for (i = 0u; i < 16u; i++) {
        uint8_t expected = (uint8_t)((i % 4u) * 85u);
        if (pixels[i * 3u] != expected ||
            pixels[i * 3u + 1u] != expected ||
            pixels[i * 3u + 2u] != expected) {
            ok = 0;
            break;
        }
    }
    qwpng_free(pixels);
    qw_document_free(document);
    if (!ok) {
        return fail("4-bit predictor PNG pixels differ from source samples");
    }
    return 0;
}

static int check_image_packed_gray_pattern(const char *path, unsigned mask) {
    QwDocument *document = NULL;
    const QwFixedBlock *block = first_image_block(path, &document);
    uint8_t *pixels = NULL;
    uint32_t width = 0u;
    uint32_t height = 0u;
    int ok = 1;
    size_t i;
    if (block == NULL) {
        qw_document_free(document);
        return fail("packed gray predictor fixture has no Fixed image block");
    }
    if (qwpng_decode_rgb8(block->image.data, block->image.size, &pixels,
                          &width, &height) != QW_STATUS_OK ||
        width != 8u || height != 4u || pixels == NULL) {
        qw_document_free(document);
        return fail("packed gray predictor PNG payload did not decode");
    }
    for (i = 0u; i < 32u; i++) {
        uint8_t expected = (uint8_t)(((i % 8u) & mask) * 255u / mask);
        if (pixels[i * 3u] != expected ||
            pixels[i * 3u + 1u] != expected ||
            pixels[i * 3u + 2u] != expected) {
            ok = 0;
            break;
        }
    }
    qwpng_free(pixels);
    qw_document_free(document);
    if (!ok) {
        return fail("packed gray predictor PNG pixels differ from source samples");
    }
    return 0;
}

static int check_page_size(const char *path, double width, double height) {
    QwReadOptions options;
    QwSource source;
    QwError error;
    QwDocument *document = NULL;
    const QwFixedView *fixed;
    int status;
    int ok;

    qw_read_options_init(&options);
    options.format_hint = "pdf";
    qw_error_clear(&error);
    status = qw_source_file(path, &source, &error);
    if (status != QW_STATUS_OK) {
        return fail("cannot open the page-size fixture");
    }
    status = qw_read(&source, &options, &document, NULL);
    qw_source_close(&source);
    if (status != QW_STATUS_OK || document == NULL) {
        qw_document_free(document);
        return fail("page-size fixture read failed");
    }
    fixed = qw_document_fixed(document);
    ok = fixed != NULL && fixed->page_count == 1u &&
         fixed->pages[0].width > width - 0.001 &&
         fixed->pages[0].width < width + 0.001 &&
         fixed->pages[0].height > height - 0.001 &&
         fixed->pages[0].height < height + 0.001;
    qw_document_free(document);
    if (!ok) {
        return fail("fractional /MediaBox was not parsed as reals");
    }
    return 0;
}

int main(void) {
    QwError error;

    qw_error_clear(&error);
    if (quirewise_pdf_register(&error) != QW_STATUS_OK) {
        return fail("registration failed");
    }
    /* JPEG starts with FF D8, JPEG 2000 with 00 00 00 0C 6A 50. */
    if (check_image(QW_PDF_IMAGE_JPEG, "image/jpeg", 0xFFu, 0xD8u) != 0) {
        return 1;
    }
    if (check_image(QW_PDF_IMAGE_JPX, "image/jp2", 0x00u, 0x00u) != 0) {
        return 1;
    }
    if (check_image(QW_PDF_IMAGE_DCT_DECODE, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_IMAGE_CMYK_JPEG, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_IMAGE_GRAY16_MASK, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_IMAGE_DCT_SMASK_MASK, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_IMAGE_JPX_DECODE, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_IMAGE_JPX_SMASK, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_PAGE_ROTATE90, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_PAGE_ROTATE270, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_SHADING_AXIAL, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_SHADING_RADIAL, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_FILL_RECT, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_FILL_TRIANGLE, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_STROKE_RECT, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_CLIP_FILL, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_CLIP_IMAGE, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_CROPBOX, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_DASH_LINE, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_BEZIER_CIRCLE, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_TYPE3_GLYPH, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_TYPE3_TWO, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_TTF_TEXT, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_CFF_TEXT, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_TILING_PATTERN, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    /* [/ASCII85Decode /DCTDecode]: the wrappers are stripped first. */
    if (check_image(QW_PDF_IMAGE_CHAIN, "image/jpeg", 0xFFu, 0xD8u) != 0) {
        return 1;
    }
    /* Raw CMYK and raw 16-bit RGB samples are wrapped as PNG. */
    if (check_image(QW_PDF_IMAGE_CMYK, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_IMAGE_RGB16, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    /* FlateDecode raw DeviceRGB with a PNG Up predictor is decoded before
     * wrapping the samples in a PNG payload. */
    if (check_image(QW_PDF_FIXTURE_PATH("image-raw-flate-predictor.pdf"),
                    "image/png", 0x89u, 'P') != 0 ||
        check_image_rgb_pattern(QW_PDF_FIXTURE_PATH(
            "image-raw-flate-predictor.pdf")) != 0) {
        return 1;
    }
    /* PNG Sub filter uses bytes-per-pixel distance (Colors * Bits / 8). */
    if (check_image(QW_PDF_FIXTURE_PATH("image-raw-flate-png-sub-predictor.pdf"),
                    "image/png", 0x89u, 'P') != 0 ||
        check_image_rgb_pattern(QW_PDF_FIXTURE_PATH(
            "image-raw-flate-png-sub-predictor.pdf")) != 0) {
        return 1;
    }
    /* Packed 4-bit PNG predictor samples: 12 bits/pixel => bpp=2 bytes. */
    if (check_image(QW_PDF_FIXTURE_PATH("image-raw-flate-png-sub4-predictor.pdf"),
                    "image/png", 0x89u, 'P') != 0 ||
        check_image_4bit_pattern(QW_PDF_FIXTURE_PATH(
            "image-raw-flate-png-sub4-predictor.pdf")) != 0) {
        return 1;
    }
    /* Rows exercise all four PNG filters (Sub/Up/Average/Paeth) with bpp=3. */
    if (check_image(QW_PDF_FIXTURE_PATH("image-raw-flate-png-filters.pdf"),
                    "image/png", 0x89u, 'P') != 0 ||
        check_image_rgb_pattern(QW_PDF_FIXTURE_PATH(
            "image-raw-flate-png-filters.pdf")) != 0) {
        return 1;
    }
    /* PNG Sub with 16-bit RGB samples: bpp=6 bytes. */
    if (check_image(QW_PDF_FIXTURE_PATH("image-raw-flate-png-sub16-predictor.pdf"),
                    "image/png", 0x89u, 'P') != 0 ||
        check_image_rgb_pattern(QW_PDF_FIXTURE_PATH(
            "image-raw-flate-png-sub16-predictor.pdf")) != 0) {
        return 1;
    }
    /* Lowest packed sample widths for TIFF (1-bit) and PNG Sub (2-bit). */
    if (check_image(QW_PDF_FIXTURE_PATH("image-raw-flate-tiff1-predictor.pdf"),
                    "image/png", 0x89u, 'P') != 0 ||
        check_image_packed_gray_pattern(QW_PDF_FIXTURE_PATH(
            "image-raw-flate-tiff1-predictor.pdf"), 1u) != 0) {
        return 1;
    }
    if (check_image(QW_PDF_FIXTURE_PATH("image-raw-flate-png-sub2-predictor.pdf"),
                    "image/png", 0x89u, 'P') != 0 ||
        check_image_packed_gray_pattern(QW_PDF_FIXTURE_PATH(
            "image-raw-flate-png-sub2-predictor.pdf"), 3u) != 0) {
        return 1;
    }
    if (check_image(QW_PDF_FIXTURE_PATH("image-raw-flate-tiff2-predictor.pdf"),
                    "image/png", 0x89u, 'P') != 0 ||
        check_image_packed_gray_pattern(QW_PDF_FIXTURE_PATH(
            "image-raw-flate-tiff2-predictor.pdf"), 3u) != 0) {
        return 1;
    }
    if (check_image(QW_PDF_FIXTURE_PATH("image-raw-flate-png-sub1-predictor.pdf"),
                    "image/png", 0x89u, 'P') != 0 ||
        check_image_packed_gray_pattern(QW_PDF_FIXTURE_PATH(
            "image-raw-flate-png-sub1-predictor.pdf"), 1u) != 0) {
        return 1;
    }
    /* FlateDecode raw DeviceRGB with a TIFF horizontal predictor (2). */
    if (check_image(QW_PDF_FIXTURE_PATH("image-raw-flate-tiff-predictor.pdf"),
                    "image/png", 0x89u, 'P') != 0 ||
        check_image_rgb_pattern(QW_PDF_FIXTURE_PATH(
            "image-raw-flate-tiff-predictor.pdf")) != 0) {
        return 1;
    }
    /* The same TIFF horizontal predictor with 16-bit DeviceRGB samples. */
    if (check_image(QW_PDF_FIXTURE_PATH("image-raw-flate-tiff16-predictor.pdf"),
                    "image/png", 0x89u, 'P') != 0 ||
        check_image_rgb_pattern(QW_PDF_FIXTURE_PATH(
            "image-raw-flate-tiff16-predictor.pdf")) != 0) {
        return 1;
    }
    /* Packed 4-bit TIFF samples use the same horizontal predictor. */
    if (check_image(QW_PDF_FIXTURE_PATH("image-raw-flate-tiff4-predictor.pdf"),
                    "image/png", 0x89u, 'P') != 0 ||
        check_image_4bit_pattern(QW_PDF_FIXTURE_PATH(
            "image-raw-flate-tiff4-predictor.pdf")) != 0) {
        return 1;
    }
    /* Indexed palettes (8-bit and packed 1-bit) and /Decode inversion. */
    if (check_image(QW_PDF_IMAGE_INDEXED8, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_IMAGE_INDEXED4_MASK, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_IMAGE_INDEXED1, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_IMAGE_GRAY1, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    /* Lab / CalRGB / CalGray colour spaces and an /SMask alpha channel. */
    if (check_image(QW_PDF_IMAGE_LAB, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_IMAGE_CALRGB, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_IMAGE_CALGRAY, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_IMAGE_SMASK, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_page_size(QW_PDF_PAGE_REALS, 8.5, 11.25) != 0) {
        return 1;
    }
    /* /Mask colour-key masking and /ImageMask stencil masks. */
    if (check_image(QW_PDF_IMAGE_MASK_KEY, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_IMAGE_STENCIL, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    /* Two-dimensional Group 3 CCITT (K > 0). */
    if (check_image(QW_PDF_IMAGE_G32D, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    /* /Indexed palette with a Lab base space. */
    if (check_image(QW_PDF_IMAGE_INDEXED_LAB, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    /* Inline images (BI/ID/EI). */
    if (check_image(QW_PDF_IMAGE_INLINE_RAW, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_IMAGE_INLINE_FLATE, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_IMAGE_INLINE_DCT, "image/jpeg", 0xFFu, 0xD8u) != 0) {
        return 1;
    }
    /* Separation and DeviceN colour spaces. */
    if (check_image(QW_PDF_IMAGE_SEPARATION, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_IMAGE_DEVICEN, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    /* PostScript calculator (type 4) tint transform. */
    if (check_image(QW_PDF_IMAGE_TYPE4, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    /* Four-component DeviceCMYK samples and Group 4 with array DecodeParms. */
    if (check_image(QW_PDF_IMAGE_CMYK, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_IMAGE_GROUP4, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    /* Indexed lookup stored as a stream, and an /SMask alpha channel. */
    if (check_image(QW_PDF_IMAGE_INDEXED_STREAM, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_IMAGE_ALPHA_SMASK, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_IMAGE_SMASK_DECODE, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_IMAGE_FLIP_H, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_IMAGE_FLIP_V, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_IMAGE_FLIP_BOTH, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_IMAGE_SMASK_1BIT, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_IMAGE_SMASK_4BIT, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_IMAGE_DCT_SMASK, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_IMAGE_DCT_FLIP, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    /* Image stream filters: ASCIIHex, LZW and Flate with a PNG predictor. */
    if (check_image(QW_PDF_IMAGE_FILTER_HEX, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_IMAGE_FILTER_LZW, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_IMAGE_FILTER_PREDICTOR, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    /* Masks and Decode arrays. */
    if (check_image(QW_PDF_IMAGE_MASK_KEY, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_IMAGE_STENCIL, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_IMAGE_GRAY_DECODE, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    /* Inline image carrying an inline /D decode array. */
    if (check_image(QW_PDF_IMAGE_INLINE_DECODE, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    /* Inline CCITT with /DP, stencil with /D and a filter array. */
    if (check_image(QW_PDF_IMAGE_INLINE_CCITT, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_IMAGE_INLINE_STENCIL, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_IMAGE_INLINE_FILTER_ARRAY, "image/png", 0x89u,
                    'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_IMAGE_INLINE_INDEXED, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_IMAGE_INLINE_MASK, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_IMAGE_INLINE_IM_MASK, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    if (check_image(QW_PDF_IMAGE_JPX, "image/jp2", 0x00u, 0x00u) != 0) {
        return 1;
    }
    if (check_image(QW_PDF_IMAGE_DCT_DECODE, "image/png", 0x89u, 'P') != 0) {
        return 1;
    }
    puts("pdf_image_test: ok");
    return 0;
}
