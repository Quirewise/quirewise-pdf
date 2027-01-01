/* PDF image embedding: JPEG passthrough, PNG decode, CCITT/JBIG2. */

#include <stdlib.h>
#include <string.h>

#include "quirewise/core/flate.h"
#include "quirewise/ccitt/ccitt.h"
#include "quirewise/jbig2/jbig2.h"
#include "quirewise/png/png.h"
#include "quirewise/bmp/bmp.h"
#include "quirewise/pdf/internal/pdf_internal.h"
#include "pdf_write_private.h"

/* -------------------------------------------------------------- images --- */

static unsigned qw_pdfw_be32(const uint8_t *p) {
    return ((unsigned)p[0] << 24) | ((unsigned)p[1] << 16) |
           ((unsigned)p[2] << 8) | p[3];
}

static unsigned qw_pdfw_be16(const uint8_t *p) {
    return ((unsigned)p[0] << 8) | p[1];
}

static int qw_pdfw_png_unfilter(const uint8_t *raw, size_t raw_size,
                                size_t stride, size_t height, int bpp,
                                uint8_t *out) {
    size_t row_size = stride + 1u;
    size_t y;
    if (raw_size < row_size * height) {
        return 0;
    }
    for (y = 0; y < height; y++) {
        const uint8_t *source = raw + y * row_size;
        uint8_t *target = out + y * stride;
        uint8_t filter = source[0];
        size_t x;
        for (x = 0; x < stride; x++) {
            unsigned left = x >= (size_t)bpp
                                ? target[x - (size_t)bpp]
                                : 0u;
            unsigned up = y > 0 ? out[(y - 1u) * stride + x] : 0u;
            unsigned up_left =
                (y > 0 && x >= (size_t)bpp)
                    ? out[(y - 1u) * stride + x - (size_t)bpp]
                    : 0u;
            unsigned value = source[1u + x];
            switch (filter) {
            case 0:
                break;
            case 1:
                value += left;
                break;
            case 2:
                value += up;
                break;
            case 3:
                value += (left + up) / 2u;
                break;
            case 4: {
                int p = (int)left + (int)up - (int)up_left;
                int pa = p - (int)left;
                int pb = p - (int)up;
                int pc = p - (int)up_left;
                if (pa < 0) pa = -pa;
                if (pb < 0) pb = -pb;
                if (pc < 0) pc = -pc;
                if (pa <= pb && pa <= pc) {
                    value += left;
                } else if (pb <= pc) {
                    value += up;
                } else {
                    value += up_left;
                }
                break;
            }
            default:
                return 0;
            }
            target[x] = (uint8_t)value;
        }
    }
    return 1;
}

static int qw_pdfw_png_bilevel(QwArena *arena, const uint8_t *samples,
                               int color_type, int channels, unsigned width,
                               unsigned height, int allow_jbig2,
                               QwPdfWImage *out) {
    size_t pixels = (size_t)width * (size_t)height;
    size_t stride = qwccitt_row_bytes(width);
    size_t packed_size = stride * (size_t)height;
    uint8_t *packed;
    uint8_t *ccitt = NULL;
    size_t ccitt_size = 0u;
    uint8_t *jbig2 = NULL;
    size_t jbig2_size = 0u;
    unsigned x;
    unsigned y;
    if (width == 0u || height == 0u) {
        return 0;
    }
    for (y = 0; y < height; y++) {
        for (x = 0; x < width; x++) {
            const uint8_t *pixel =
                samples + ((size_t)y * width + x) * (size_t)channels;
            unsigned value = pixel[0];
            int c;
            if (value != 0u && value != 255u) {
                return 0;
            }
            for (c = 1; c < channels; c++) {
                if (pixel[c] != (uint8_t)value) {
                    return 0;
                }
            }
        }
    }
    (void)color_type;
    packed = (uint8_t *)qw_arena_zalloc(arena, packed_size, 1);
    if (packed == NULL) {
        return 0;
    }
    for (y = 0; y < height; y++) {
        for (x = 0; x < width; x++) {
            if (samples[((size_t)y * width + x) * (size_t)channels] == 0u) {
                packed[(size_t)y * stride + (size_t)x / 8u] |=
                    (uint8_t)(0x80u >> (x & 7u));
            }
        }
    }
    {
        size_t bound = qwccitt_g4_bound(width, height);
        if (bound == 0u) {
            return 0;
        }
        ccitt = (uint8_t *)qw_arena_alloc(arena, bound, 1);
        if (ccitt == NULL ||
            qwccitt_g4_encode(packed, packed_size, width, height, ccitt,
                                    bound, &ccitt_size) != QW_STATUS_OK ||
            ccitt_size == 0u) {
            return 0;
        }
    }
    if (allow_jbig2) {
        size_t bound = qwjbig2_encode_bound(width, height);
        jbig2 = (uint8_t *)qw_arena_alloc(arena, bound, 1);
        if (jbig2 != NULL &&
            qwjbig2_encode(packed, packed_size, width, height, jbig2,
                           bound, &jbig2_size) == QW_STATUS_OK &&
            jbig2_size != 0u && jbig2_size < ccitt_size) {
            out->data = jbig2;
            out->size = jbig2_size;
            out->ccitt = 0;
            out->jbig2 = 1;
        } else {
            jbig2 = NULL;
            jbig2_size = 0u;
        }
    }
    if (jbig2 == NULL) {
        out->data = ccitt;
        out->size = ccitt_size;
        out->ccitt = 1;
        out->jbig2 = 0;
    }
    out->width = width;
    out->height = height;
    out->jpeg = 0;
    out->components = 1;
    (void)pixels;
    return 1;
}
/* Keep straight colour and opacity separate for PDF soft masks. PDF/A
 * retains the existing opaque output policy. Skip masks for opaque images. */
static int qw_pdfw_png_planes(QwArena *arena, const uint8_t *samples,
                              size_t count, unsigned components,
                              unsigned bytes, const uint8_t *key,
                              int flatten, QwPdfWImage *out) {
    size_t color_bytes = components * bytes;
    size_t stride = color_bytes + (key == NULL ? bytes : 0u);
    unsigned max = bytes == 1u ? 255u : 65535u;
    int opaque = 1;
    size_t i;
    if (count > SIZE_MAX / stride) return 0;
    out->size = count * color_bytes;
    out->data = (uint8_t *)qw_arena_alloc(arena, out->size, 1);
    if (out->data == NULL) return 0;
    if (!flatten) {
        out->alpha_size = count * bytes;
        out->alpha = (uint8_t *)qw_arena_alloc(arena, out->alpha_size, 1);
        if (out->alpha == NULL) return 0;
    }
    for (i = 0; i < count; ++i) {
        const uint8_t *src = samples + i * stride;
        uint8_t *dst = out->data + i * color_bytes;
        unsigned a;
        if (key != NULL) {
            a = memcmp(src, key, color_bytes) == 0 ? 0u : max;
        } else {
            a = bytes == 1u ? src[color_bytes] : qw_pdfw_be16(src + color_bytes);
        }
        if (a != max) opaque = 0;
        if (!flatten) {
            memcpy(dst, src, color_bytes);
            if (bytes == 2u) out->alpha[i * bytes] = (uint8_t)(a >> 8);
            out->alpha[(i + 1u) * bytes - 1u] = (uint8_t)a;
        } else {
            size_t ch;
            for (ch = 0; ch < color_bytes; ch += bytes) {
                unsigned v = bytes == 1u ? src[ch] : qw_pdfw_be16(src + ch);
                unsigned c = (v * a + max * (max - a)) / max;
                if (bytes == 2u) dst[ch] = (uint8_t)(c >> 8);
                dst[ch + bytes - 1u] = (uint8_t)c;
            }
        }
    }
    if (opaque) {
        out->alpha = NULL;
        out->alpha_size = 0u;
    }
    out->components = (int)components;
    out->bits = (int)(8u * bytes);
    return 1;
}

static int qw_pdfw_png_collect_idat(const uint8_t *data, size_t size,
                                    QwBuffer *idat, uint32_t *out_width,
                                    uint32_t *out_height, int *out_channels,
                                    const uint8_t **key) {
    size_t position = 8u;
    unsigned width = 0u;
    unsigned height = 0u;
    int channels = 0;
    int have_header = 0;

    while (position + 12u <= size) {
        unsigned length = qw_pdfw_be32(data + position);
        const uint8_t *type = data + position + 4u;
        size_t payload = position + 8u;
        if (payload + length + 4u > size) {
            return 0;
        }
        if (memcmp(type, "IHDR", 4u) == 0 && length >= 13u) {
            int bit_depth = data[payload + 8u];
            int color_type = data[payload + 9u];
            width = qw_pdfw_be32(data + payload);
            height = qw_pdfw_be32(data + payload + 4u);
            if (bit_depth == 16 && color_type == 0) {
                channels = 1;
            } else if (bit_depth == 16 && color_type == 2) {
                channels = 3;
            } else if (bit_depth == 16 && color_type == 4) {
                channels = 2;
            } else if (bit_depth == 16 && color_type == 6) {
                channels = 4;
            } else {
                return 0;
            }
            have_header = 1;
        } else if (memcmp(type, "tRNS", 4u) == 0) {
            if ((channels != 1 && channels != 3) || *key != NULL ||
                length != (unsigned)channels * 2u || idat->size != 0u) return 0;
            *key = data + payload;
        } else if (memcmp(type, "IDAT", 4u) == 0) {
            if (qw_buffer_append(idat, data + payload, length) !=
                QW_STATUS_OK) {
                return 0;
            }
        } else if (memcmp(type, "IEND", 4u) == 0) {
            break;
        }
        position = payload + length + 4u;
    }
    if (!have_header || width == 0u || height == 0u || idat->size == 0u) {
        return 0;
    }
    *out_width = width;
    *out_height = height;
    *out_channels = channels;
    return 1;
}

/* PDF-specific 16-bit sample preservation path. */
static int qw_pdfw_png_decode16(QwArena *arena, const uint8_t *data,
                                size_t size, int flatten, QwPdfWImage *out) {
    const uint8_t *key = NULL;
    QwBuffer idat;
    QwBuffer inflated;
    QwError error;
    uint32_t width = 0u;
    uint32_t height = 0u;
    int channels = 0;
    size_t row_bytes;
    size_t pixels;
    uint8_t *unfiltered;
    int status;
    int interlace = data[28];
    int bit_depth = data[24];

    if (bit_depth != 16) {
        return 0;
    }
    qw_buffer_init(&idat);
    if (!qw_pdfw_png_collect_idat(data, size, &idat, &width, &height,
                                  &channels, &key)) {
        qw_buffer_free(&idat);
        return 0;
    }
    qw_buffer_init(&inflated);
    qw_error_clear(&error);
    row_bytes = (size_t)width * (size_t)channels * 2u;
    {
        size_t expected = 0u;
        if (interlace == 1) {
            static const unsigned start_x[7] = {0u, 4u, 0u, 2u, 0u, 1u, 0u};
            static const unsigned start_y[7] = {0u, 0u, 4u, 0u, 2u, 0u, 1u};
            static const unsigned step_x[7] = {8u, 8u, 4u, 4u, 2u, 2u, 1u};
            static const unsigned step_y[7] = {8u, 8u, 8u, 4u, 4u, 2u, 2u};
            size_t pass;
            for (pass = 0u; pass < 7u; pass++) {
                size_t pass_width =
                    width > start_x[pass]
                        ? (width - start_x[pass] + step_x[pass] - 1u) /
                              step_x[pass]
                        : 0u;
                size_t pass_height =
                    height > start_y[pass]
                        ? (height - start_y[pass] + step_y[pass] - 1u) /
                              step_y[pass]
                        : 0u;
                if (pass_width == 0u || pass_height == 0u) {
                    continue;
                }
                expected += (pass_width * (size_t)channels * 2u + 1u) *
                            pass_height;
            }
        } else if (interlace == 0) {
            expected = (row_bytes + 1u) * (size_t)height;
        } else {
            qw_buffer_free(&idat);
            qw_buffer_free(&inflated);
            return 0;
        }
        status = qw_inflate(idat.data, idat.size, expected, &inflated,
                            &error);
    }
    qw_buffer_free(&idat);
    if (status != QW_STATUS_OK) {
        qw_buffer_free(&inflated);
        return 0;
    }
    pixels = (size_t)width * (size_t)height;
    unfiltered =
        (uint8_t *)qw_arena_alloc(arena, row_bytes * (size_t)height, 1);
    if (unfiltered == NULL) {
        qw_buffer_free(&inflated);
        return 0;
    }
    memset(unfiltered, 0, row_bytes * (size_t)height);
    if (interlace == 1) {
        static const unsigned start_x[7] = {0u, 4u, 0u, 2u, 0u, 1u, 0u};
        static const unsigned start_y[7] = {0u, 0u, 4u, 0u, 2u, 0u, 1u};
        static const unsigned step_x[7] = {8u, 8u, 4u, 4u, 2u, 2u, 1u};
        static const unsigned step_y[7] = {8u, 8u, 8u, 4u, 4u, 2u, 2u};
        size_t pass_position = 0u;
        size_t pass;
        for (pass = 0u; pass < 7u; pass++) {
            size_t pass_width =
                width > start_x[pass]
                    ? (width - start_x[pass] + step_x[pass] - 1u) /
                          step_x[pass]
                    : 0u;
            size_t pass_height =
                height > start_y[pass]
                    ? (height - start_y[pass] + step_y[pass] - 1u) /
                          step_y[pass]
                    : 0u;
            size_t pass_row;
            size_t pass_size;
            uint8_t *pass_data;
            size_t py;
            if (pass_width == 0u || pass_height == 0u) {
                continue;
            }
            pass_row = pass_width * (size_t)channels * 2u;
            pass_size = (pass_row + 1u) * pass_height;
            if (pass_position + pass_size > inflated.size) {
                qw_buffer_free(&inflated);
                return 0;
            }
            pass_data = (uint8_t *)qw_arena_alloc(arena,
                                                  pass_row * pass_height, 1);
            if (pass_data == NULL ||
                !qw_pdfw_png_unfilter(inflated.data + pass_position,
                                      pass_size, pass_row, pass_height,
                                      channels * 2, pass_data)) {
                qw_buffer_free(&inflated);
                return 0;
            }
            for (py = 0u; py < pass_height; py++) {
                size_t px;
                for (px = 0u; px < pass_width; px++) {
                    size_t dx = (size_t)start_x[pass] + px * step_x[pass];
                    size_t dy = (size_t)start_y[pass] + py * step_y[pass];
                    memcpy(unfiltered + dy * row_bytes +
                               dx * (size_t)channels * 2u,
                           pass_data + py * pass_row +
                               px * (size_t)channels * 2u,
                           (size_t)channels * 2u);
                }
            }
            pass_position += pass_size;
        }
    } else if (inflated.size < (row_bytes + 1u) * (size_t)height ||
               !qw_pdfw_png_unfilter(inflated.data, inflated.size, row_bytes,
                                     (size_t)height, channels * 2,
                                     unfiltered)) {
        qw_buffer_free(&inflated);
        return 0;
    }
    qw_buffer_free(&inflated);
    if (channels == 2 || channels == 4 || key != NULL) {
        out->width = width;
        out->height = height;
        return qw_pdfw_png_planes(arena, unfiltered, pixels,
                                  channels <= 2 ? 1u : 3u, 2u, key,
                                  flatten, out);
    }
    out->data = unfiltered;
    out->size = pixels * (size_t)channels * 2u;
    out->width = width;
    out->height = height;
    out->jpeg = 0;
    out->ccitt = 0;
    out->jbig2 = 0;
    out->components = channels;
    out->bits = 16;
    return 1;
}

/* The shared PNG decoder expands transparency and palettes to RGBA. */
static int qw_pdfw_png_decode8(QwArena *arena, const QwImage *image,
                               int pdfa, int color_type,
                               QwPdfWImage *out) {
    QwPngImage decoded;
    uint32_t width;
    uint32_t height;
    size_t pixels;

    memset(&decoded, 0, sizeof(decoded));
    if (qwpng_decode(image->data, image->size, &decoded) != QW_STATUS_OK) {
        return 0;
    }
    width = decoded.width;
    height = decoded.height;
    pixels = (size_t)width * (size_t)height;
    if (width == 0u || height == 0u || decoded.pixels == NULL ||
        decoded.stride != (size_t)width * (size_t)decoded.format) {
        qwpng_image_release(&decoded);
        return 0;
    }
    if (decoded.format == QW_PNG_PIXEL_GRAY8) {
        if (color_type == 0 &&
            qw_pdfw_png_bilevel(arena, decoded.pixels, 0, 1, width, height,
                                !pdfa, out)) {
            out->bits = 8;
            qwpng_image_release(&decoded);
            return 1;
        }
        {
            uint8_t *rgb = (uint8_t *)qw_arena_alloc(arena, pixels * 3u, 1);
            size_t index;
            if (rgb == NULL) {
                qwpng_image_release(&decoded);
                return 0;
            }
            for (index = 0; index < pixels; index++) {
                uint8_t gray = decoded.pixels[index];
                rgb[index * 3u] = gray;
                rgb[index * 3u + 1u] = gray;
                rgb[index * 3u + 2u] = gray;
            }
            out->data = rgb;
            out->size = pixels * 3u;
            out->width = width;
            out->height = height;
            out->jpeg = 0;
            out->ccitt = 0;
            out->jbig2 = 0;
            out->components = 3;
            out->bits = 8;
        }
        qwpng_image_release(&decoded);
        return 1;
    }
    if (decoded.format == QW_PNG_PIXEL_RGB24) {
        if (color_type == 2 &&
            qw_pdfw_png_bilevel(arena, decoded.pixels, 2, 3, width, height,
                                !pdfa, out)) {
            out->bits = 8;
            qwpng_image_release(&decoded);
            return 1;
        }
        {
            uint8_t *rgb = (uint8_t *)qw_arena_alloc(arena, pixels * 3u, 1);
            if (rgb == NULL) {
                qwpng_image_release(&decoded);
                return 0;
            }
            memcpy(rgb, decoded.pixels, pixels * 3u);
            out->data = rgb;
            out->size = pixels * 3u;
            out->width = width;
            out->height = height;
            out->jpeg = 0;
            out->ccitt = 0;
            out->jbig2 = 0;
            out->components = 3;
            out->bits = 8;
        }
        qwpng_image_release(&decoded);
        return 1;
    }
    if (decoded.format == QW_PNG_PIXEL_RGBA32) {
        int ok;
        out->width = width;
        out->height = height;
        ok = qw_pdfw_png_planes(arena, decoded.pixels, pixels, 3u, 1u,
                                NULL, pdfa, out);
        qwpng_image_release(&decoded);
        return ok;
    }
    qwpng_image_release(&decoded);
    return 0;
}

static int qw_pdfw_png_decode(QwArena *arena, const QwImage *image,
                              int pdfa, QwPdfWImage *out) {
    const uint8_t *data = image->data;
    size_t size = image->size;
    uint32_t width = 0u;
    uint32_t height = 0u;

    memset(out, 0, sizeof(*out));
    if (data == NULL || size < 33u || !qwpng_probe(data, size) ||
        data[24] > 16u) {
        return 0;
    }
    if (qwpng_peek_dimensions(data, size, &width, &height) != QW_STATUS_OK ||
        width == 0u || height == 0u) {
        return 0;
    }
    if (data[24] == 16u) {
        return qw_pdfw_png_decode16(arena, data, size, pdfa, out);
    }
    return qw_pdfw_png_decode8(arena, image, pdfa, data[25], out);
}

static int qw_pdfw_jpeg_info(const uint8_t *data, size_t size,
                             unsigned *width, unsigned *height,
                             int *components) {
    size_t position = 2u;
    if (data == NULL || size < 4u || data[0] != 0xFFu || data[1] != 0xD8u) {
        return 0;
    }
    while (position + 4u <= size) {
        unsigned marker;
        unsigned length;
        if (data[position] != 0xFFu) {
            position++;
            continue;
        }
        marker = data[position + 1u];
        if (marker == 0xD8u || marker == 0xD9u) {
            position += 2u;
            continue;
        }
        if (marker == 0xDAu) {
            break;
        }
        length = qw_pdfw_be16(data + position + 2u);
        if (length < 2u || position + 2u + length > size) {
            return 0;
        }
        if ((marker >= 0xC0u && marker <= 0xC3u) ||
            (marker >= 0xC5u && marker <= 0xC7u) ||
            (marker >= 0xC9u && marker <= 0xCBu) ||
            (marker >= 0xCDu && marker <= 0xCFu)) {
            if (length < 8u) {
                return 0;
            }
            *height = qw_pdfw_be16(data + position + 5u);
            *width = qw_pdfw_be16(data + position + 7u);
            *components = data[position + 9u];
            return *width > 0u && *height > 0u;
        }
        position += 2u + length;
    }
    return 0;
}

/*
 * BMP files are decoded by the standalone quirewise-bmp package. The PDF
 * writer calls its strict compatibility profile (QW_BMP_DECODE_MODE_PDF),
 * which preserves this writer's historical accept/reject set and RGB24
 * output bytes: BM files only, DIB header >= 40, 1/4/8/24/32-bit BI_RGB,
 * 8-bit BI_RLE8 / 4-bit BI_RLE4 with a mandatory end-of-bitmap opcode and
 * strict bounds, 16/32-bit BI_BITFIELDS with fixed masks, no alpha mask, and
 * 32-bit BI_RGB alpha compositing over white only when any alpha sample is
 * nonzero. Other encodings return 0 here.
 *
 * The decoded RGB24 buffer is copied into the writer arena because
 * QwPdfWImage lives until the document is emitted; the BMP-owned buffer is
 * released immediately. A rejected BMP keeps the legacy fallback:
 * qw_pdfw_add_image() returns -1 and the figure becomes a placeholder with
 * the pdf/image_not_embedded warning. There is no fallback to an old local
 * decoder.
 */
static int qw_pdfw_bmp_decode(QwArena *arena, const QwImage *image,
                              QwPdfWImage *out) {
    QwBmpImage bmp;
    QwBmpDecodeOptions options;
    uint8_t *rgb;
    size_t expected;

    memset(&bmp, 0, sizeof(bmp));
    qwbmp_decode_options_init(&options);
    options.mode = QW_BMP_DECODE_MODE_PDF;
    if (qwbmp_decode_ex(image->data, image->size, &bmp, &options) !=
        QW_STATUS_OK) {
        return 0;
    }
    if (bmp.format != QW_BMP_PIXEL_RGB24 || bmp.width == 0u ||
        bmp.height == 0u || bmp.width > 65535u || bmp.height > 65535u ||
        bmp.size != (size_t)bmp.width * (size_t)bmp.height * 3u ||
        bmp.pixels == NULL) {
        qwbmp_image_release(&bmp);
        return 0;
    }
    expected = bmp.size;
    rgb = (uint8_t *)qw_arena_alloc(arena, expected, 1);
    if (rgb == NULL) {
        qwbmp_image_release(&bmp);
        return 0;
    }
    memcpy(rgb, bmp.pixels, expected);
    out->data = rgb;
    out->size = expected;
    out->width = bmp.width;
    out->height = bmp.height;
    out->jpeg = 0;
    out->ccitt = 0;
    out->jbig2 = 0;
    out->components = 3;
    out->cmyk = 0;
    out->bits = 8;
    qwbmp_image_release(&bmp);
    return 1;
}

QW_PDF_WRITE_LOCAL long qw_pdfw_add_image(QwPdfWriter *writer, const QwImage *image) {
    QwPdfWImage decoded;
    QwPdfWImage *grown;
    size_t index;
    if (image == NULL || image->data == NULL || image->size == 0u) {
        return -1;
    }
    memset(&decoded, 0, sizeof(decoded));
    if (image->size >= 8u &&
        memcmp(image->data, "\x89PNG\r\n\x1a\n", 8u) == 0) {
        if (!qw_pdfw_png_decode(writer->arena, image, writer->pdfa,
                            &decoded)) {
            return -1;
        }
    } else if (image->size >= 2u && image->data[0] == 0xFFu &&
               image->data[1] == 0xD8u) {
        unsigned width = 0u;
        unsigned height = 0u;
        int components = 0;
        uint8_t *copy;
        if (!qw_pdfw_jpeg_info(image->data, image->size, &width, &height,
                               &components)) {
            width = image->pixel_width;
            height = image->pixel_height;
            components = 3;
        }
        if (width == 0u || height == 0u ||
            (components != 1 && components != 3 && components != 4)) {
            return -1;
        }
        copy = (uint8_t *)qw_arena_alloc(writer->arena, image->size, 1);
        if (copy == NULL) {
            return -1;
        }
        memcpy(copy, image->data, image->size);
        decoded.data = copy;
        decoded.size = image->size;
        decoded.width = width;
        decoded.height = height;
        decoded.jpeg = 1;
        decoded.components = components;
        decoded.cmyk = components == 4;
    } else if (image->size >= 2u && image->data[0] == 'B' &&
               image->data[1] == 'M') {
        if (!qw_pdfw_bmp_decode(writer->arena, image, &decoded)) {
            return -1;
        }
    } else {
        return -1;
    }
    for (index = 0; index < writer->image_count; index++) {
        if (writer->images[index].size == decoded.size &&
            writer->images[index].width == decoded.width &&
            writer->images[index].height == decoded.height &&
            writer->images[index].jpeg == decoded.jpeg &&
            writer->images[index].ccitt == decoded.ccitt &&
            writer->images[index].jbig2 == decoded.jbig2 &&
            writer->images[index].bits == decoded.bits &&
            writer->images[index].components == decoded.components &&
            writer->images[index].alpha_size == decoded.alpha_size &&
            (!decoded.alpha_size ||
             memcmp(writer->images[index].alpha, decoded.alpha,
                    decoded.alpha_size) == 0) &&
            memcmp(writer->images[index].data, decoded.data, decoded.size) ==
                0) {
            return (long)index;
        }
    }
    grown = (QwPdfWImage *)qw_arena_alloc(
        writer->arena, (writer->image_count + 1u) * sizeof(QwPdfWImage),
        sizeof(void *));
    if (grown == NULL) {
        return -1;
    }
    if (writer->image_count > 0u) {
        memcpy(grown, writer->images,
               writer->image_count * sizeof(QwPdfWImage));
    }
    grown[writer->image_count] = decoded;
    writer->images = grown;
    writer->image_count++;
    return (long)(writer->image_count - 1u);
}

/*
 * Adds a fully opaque RGBA8 image (tight rows, R,G,B,A, top-down) as a raw
 * DeviceRGB XObject. Used by the positioned PDF dialect; the alpha channel is
 * validated by the caller and is not embedded. Identical pixel data is
 * deduplicated so two placements of one resource share one XObject.
 */
QW_PDF_WRITE_LOCAL long qw_pdfw_add_rgba_image(QwPdfWriter *writer,
                                                unsigned width,
                                                unsigned height,
                                                const uint8_t *rgba) {
    QwPdfWImage decoded;
    QwPdfWImage *grown;
    uint8_t *rgb;
    size_t pixels;
    size_t index;
    if (writer == NULL || rgba == NULL || width == 0u || height == 0u) {
        return -1;
    }
#if SIZE_MAX <= UINT32_MAX
    /* Only meaningful where size_t is 32-bit; on 64-bit every unsigned
     * width fits after multiplication by four. */
    if ((size_t)width > SIZE_MAX / 4u) {
        return -1;
    }
#endif
    if ((size_t)height > SIZE_MAX / ((size_t)width * 4u)) {
        return -1;
    }
    pixels = (size_t)width * (size_t)height;
    if (pixels > SIZE_MAX / 3u) {
        return -1;
    }
    rgb = (uint8_t *)qw_arena_alloc(writer->arena, pixels * 3u, 1);
    if (rgb == NULL) {
        return -1;
    }
    for (index = 0u; index < pixels; index++) {
        rgb[index * 3u] = rgba[index * 4u];
        rgb[index * 3u + 1u] = rgba[index * 4u + 1u];
        rgb[index * 3u + 2u] = rgba[index * 4u + 2u];
    }
    memset(&decoded, 0, sizeof(decoded));
    decoded.data = rgb;
    decoded.size = pixels * 3u;
    decoded.width = width;
    decoded.height = height;
    decoded.bits = 8;
    decoded.components = 3;
    for (index = 0u; index < writer->image_count; index++) {
        const QwPdfWImage *existing = &writer->images[index];
        if (existing->size == decoded.size &&
            existing->width == decoded.width &&
            existing->height == decoded.height &&
            existing->jpeg == 0 && existing->ccitt == 0 &&
            existing->jbig2 == 0 && existing->bits == 8 &&
            existing->components == 3 && existing->alpha_size == 0u &&
            memcmp(existing->data, decoded.data, decoded.size) == 0) {
            return (long)index;
        }
    }
    grown = (QwPdfWImage *)qw_arena_alloc(
        writer->arena, (writer->image_count + 1u) * sizeof(QwPdfWImage),
        sizeof(void *));
    if (grown == NULL) {
        return -1;
    }
    if (writer->image_count > 0u) {
        memcpy(grown, writer->images,
               writer->image_count * sizeof(QwPdfWImage));
    }
    grown[writer->image_count] = decoded;
    writer->images = grown;
    writer->image_count++;
    return (long)(writer->image_count - 1u);
}

QW_PDF_WRITE_LOCAL int qw_pdfw_page_add_image(QwPdfWPage *page, QwArena *arena,
                                  size_t image_id) {
    size_t *grown;
    size_t index;
    for (index = 0; index < page->image_count; index++) {
        if (page->image_ids[index] == image_id) {
            return QW_STATUS_OK;
        }
    }
    grown = (size_t *)qw_arena_alloc(arena,
                                     (page->image_count + 1u) * sizeof(size_t),
                                     sizeof(size_t));
    if (grown == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    if (page->image_count > 0u) {
        memcpy(grown, page->image_ids, page->image_count * sizeof(size_t));
    }
    grown[page->image_count] = image_id;
    page->image_ids = grown;
    page->image_count++;
    return QW_STATUS_OK;
}
