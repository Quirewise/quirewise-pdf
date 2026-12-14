/* PDF image embedding: JPEG passthrough, PNG decode, CCITT/JBIG2. */

#include <stdlib.h>
#include <string.h>

#include "quirewise/core/flate.h"
#include "quirewise/ccitt/ccitt.h"
#include "quirewise/jbig2/jbig2.h"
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
static int qw_pdfw_png_decode(QwArena *arena, const QwImage *image,
                              int allow_jbig2,
                              QwPdfWImage *out) {
    const uint8_t *data = image->data;
    size_t size = image->size;
    size_t position = 8u;
    unsigned width = 0u;
    unsigned height = 0u;
    int bit_depth = 0;
    int color_type = -1;
    int interlace = 0;
    const uint8_t *palette = NULL;
    size_t palette_size = 0u;
    QwBuffer idat;
    QwBuffer inflated;
    QwError error;
    uint8_t *unfiltered;
    size_t unfiltered_stride = 0u;
    uint8_t *rgb;
    int channels;
    int status;
    size_t pixels;

    if (data == NULL || size < 8u ||
        memcmp(data, "\x89PNG\r\n\x1a\n", 8u) != 0) {
        return 0;
    }
    qw_buffer_init(&idat);
    while (position + 12u <= size) {
        unsigned length = qw_pdfw_be32(data + position);
        const uint8_t *type = data + position + 4u;
        size_t payload = position + 8u;
        if (payload + length + 4u > size) {
            qw_buffer_free(&idat);
            return 0;
        }
        if (memcmp(type, "IHDR", 4u) == 0 && length >= 13u) {
            width = qw_pdfw_be32(data + payload);
            height = qw_pdfw_be32(data + payload + 4u);
            bit_depth = data[payload + 8u];
            color_type = data[payload + 9u];
            interlace = data[payload + 12u];
        } else if (memcmp(type, "PLTE", 4u) == 0) {
            palette = data + payload;
            palette_size = length;
        } else if (memcmp(type, "IDAT", 4u) == 0) {
            if (qw_buffer_append(&idat, data + payload, length) !=
                QW_STATUS_OK) {
                qw_buffer_free(&idat);
                return 0;
            }
        } else if (memcmp(type, "IEND", 4u) == 0) {
            break;
        }
        position = payload + length + 4u;
    }
    if (width == 0u || height == 0u ||
        (interlace != 0 && interlace != 1) ||
        idat.size == 0u ||
        (bit_depth != 1 && bit_depth != 2 && bit_depth != 4 &&
         bit_depth != 8 && bit_depth != 16) ||
        (bit_depth == 16 && color_type != 0 && color_type != 2 &&
         color_type != 4 && color_type != 6) ||
        (bit_depth < 8 && color_type != 0 && color_type != 3)) {
        qw_buffer_free(&idat);
        return 0;
    }
    if (color_type == 0) {
        channels = 1;
    } else if (color_type == 2) {
        channels = 3;
    } else if (color_type == 3) {
        channels = 1;
    } else if (color_type == 4) {
        channels = 2;
    } else if (color_type == 6) {
        channels = 4;
    } else {
        qw_buffer_free(&idat);
        return 0;
    }
    qw_buffer_init(&inflated);
    qw_error_clear(&error);
    pixels = (size_t)width * (size_t)height;
    {
        size_t bytes_per_sample = bit_depth == 16 ? 2u : 1u;
        size_t expected = 0u;
        if (interlace == 1) {
            static const unsigned start_x[7] = {0u, 4u, 0u, 2u, 0u, 1u, 0u};
            static const unsigned start_y[7] = {0u, 0u, 4u, 0u, 2u, 0u, 1u};
            static const unsigned step_x[7] = {8u, 8u, 4u, 4u, 2u, 2u, 1u};
            static const unsigned step_y[7] = {8u, 8u, 8u, 4u, 4u, 2u, 2u};
            size_t pass;
            for (pass = 0u; pass < 7u; pass++) {
                size_t pass_width = width > start_x[pass]
                                        ? (width - start_x[pass] +
                                           step_x[pass] - 1u) /
                                              step_x[pass]
                                        : 0u;
                size_t pass_height = height > start_y[pass]
                                         ? (height - start_y[pass] +
                                            step_y[pass] - 1u) /
                                               step_y[pass]
                                         : 0u;
                if (pass_width == 0u || pass_height == 0u) {
                    continue;
                }
                {
                    size_t pass_row = bit_depth < 8
                                          ? (pass_width * (size_t)channels *
                                                 (size_t)bit_depth +
                                             7u) /
                                                8u
                                          : pass_width * (size_t)channels *
                                                bytes_per_sample;
                    expected += (pass_row + 1u) * pass_height;
                }
            }
        } else if (bit_depth < 8) {
            expected = (((size_t)width * (size_t)channels *
                             (size_t)bit_depth + 7u) /
                        8u) *
                           (size_t)height +
                       (size_t)height;
        } else {
            expected = (size_t)width * (size_t)channels * bytes_per_sample *
                           (size_t)height +
                       (size_t)height;
        }
        status = qw_inflate(idat.data, idat.size, expected, &inflated, &error);
    }
    qw_buffer_free(&idat);
    if (status != QW_STATUS_OK) {
        qw_buffer_free(&inflated);
        return 0;
    }
    {
        size_t row_bytes;
        if (bit_depth < 8) {
            row_bytes = ((size_t)width * (size_t)channels *
                             (size_t)bit_depth + 7u) /
                        8u;
        } else {
            size_t bytes_per_sample = bit_depth == 16 ? 2u : 1u;
            row_bytes = (size_t)width * (size_t)channels * bytes_per_sample;
        }
        unfiltered = (uint8_t *)qw_arena_alloc(
            arena, row_bytes * (size_t)height, 1);
        unfiltered_stride = row_bytes;
        if (unfiltered != NULL) {
            memset(unfiltered, 0, row_bytes * (size_t)height);
        }
    }
    if (interlace == 1) {
        static const unsigned start_x[7] = {0u, 4u, 0u, 2u, 0u, 1u, 0u};
        static const unsigned start_y[7] = {0u, 0u, 4u, 0u, 2u, 0u, 1u};
        static const unsigned step_x[7] = {8u, 8u, 4u, 4u, 2u, 2u, 1u};
        static const unsigned step_y[7] = {8u, 8u, 8u, 4u, 4u, 2u, 2u};
        size_t bytes_per_sample = bit_depth == 16 ? 2u : 1u;
        size_t pass_position = 0u;
        size_t pass;
        for (pass = 0u; unfiltered != NULL && pass < 7u; pass++) {
            size_t pass_width = width > start_x[pass]
                                    ? (width - start_x[pass] +
                                       step_x[pass] - 1u) /
                                          step_x[pass]
                                    : 0u;
            size_t pass_height = height > start_y[pass]
                                     ? (height - start_y[pass] +
                                        step_y[pass] - 1u) /
                                           step_y[pass]
                                     : 0u;
            size_t pass_row_bytes;
            size_t pass_size;
            uint8_t *pass_data;
            size_t py;
            if (pass_width == 0u || pass_height == 0u) {
                continue;
            }
            pass_row_bytes =
                bit_depth < 8
                    ? (pass_width * (size_t)channels * (size_t)bit_depth +
                       7u) /
                          8u
                    : pass_width * (size_t)channels * bytes_per_sample;
            pass_size = (pass_row_bytes + 1u) * pass_height;
            if (pass_position + pass_size > inflated.size) {
                unfiltered = NULL;
                break;
            }
            pass_data = (uint8_t *)qw_arena_alloc(arena,
                                                  pass_row_bytes * pass_height,
                                                  1);
            if (pass_data == NULL ||
                !qw_pdfw_png_unfilter(inflated.data + pass_position,
                                      pass_size,
                                      pass_row_bytes, pass_height,
                                      (int)channels * (int)bytes_per_sample,
                                      pass_data)) {
                unfiltered = NULL;
                break;
            }
            for (py = 0u; py < pass_height; py++) {
                size_t px;
                for (px = 0u; px < pass_width; px++) {
                    size_t dx = (size_t)start_x[pass] + px * step_x[pass];
                    size_t dy = (size_t)start_y[pass] + py * step_y[pass];
                    if (bit_depth < 8) {
                        unsigned mask = (1u << bit_depth) - 1u;
                        size_t source_bit = px * (size_t)bit_depth;
                        size_t target_bit = dx * (size_t)bit_depth;
                        unsigned value =
                            (unsigned)(pass_data[py * pass_row_bytes +
                                                 source_bit / 8u] >>
                                       (8u - (unsigned)bit_depth -
                                        (unsigned)(source_bit % 8u))) &
                            mask;
                        size_t target_byte =
                            dy * unfiltered_stride + target_bit / 8u;
                        unsigned shift = 8u - (unsigned)bit_depth -
                                         (unsigned)(target_bit % 8u);
                        unfiltered[target_byte] = (uint8_t)(
                            (unfiltered[target_byte] & ~(mask << shift)) |
                            (value << shift));
                    } else {
                        memcpy(unfiltered + dy * unfiltered_stride +
                                   dx * (size_t)channels * bytes_per_sample,
                               pass_data + py * pass_row_bytes +
                                   px * (size_t)channels * bytes_per_sample,
                               (size_t)channels * bytes_per_sample);
                    }
                }
            }
            pass_position += pass_size;
        }
    } else if (unfiltered == NULL ||
               !qw_pdfw_png_unfilter(
                   inflated.data, inflated.size, unfiltered_stride,
                   (size_t)height,
                   bit_depth < 8 ? 1
                                 : (int)channels * (bit_depth == 16 ? 2 : 1),
                   unfiltered)) {
        qw_buffer_free(&inflated);
        return 0;
    }
    if (unfiltered == NULL) {
        qw_buffer_free(&inflated);
        return 0;
    }
    if (bit_depth == 16) {
        if (color_type == 4) {
            uint8_t *gray16 = (uint8_t *)qw_arena_alloc(
                arena, pixels * 2u, 1);
            size_t index;
            if (gray16 == NULL) {
                qw_buffer_free(&inflated);
                return 0;
            }
            for (index = 0; index < pixels; index++) {
                const uint8_t *source = unfiltered + index * 4u;
                unsigned gray = ((unsigned)source[0] << 8) | source[1];
                unsigned alpha = ((unsigned)source[2] << 8) | source[3];
                unsigned inverse = 65535u - alpha;
                unsigned composited = (gray * alpha + 65535u * inverse) / 65535u;
                gray16[index * 2u] = (uint8_t)((composited >> 8) & 0xFFu);
                gray16[index * 2u + 1u] = (uint8_t)(composited & 0xFFu);
            }
            out->data = gray16;
            out->size = pixels * 2u;
            out->width = width;
            out->height = height;
            out->jpeg = 0;
            out->ccitt = 0;
            out->jbig2 = 0;
            out->components = 1;
            out->bits = 16;
            qw_buffer_free(&inflated);
            return 1;
        }
        if (color_type == 6) {
            /* Composite the 16-bit alpha over white and drop it. */
            uint8_t *rgb16 = (uint8_t *)qw_arena_alloc(
                arena, pixels * 6u, 1);
            size_t index;
            if (rgb16 == NULL) {
                qw_buffer_free(&inflated);
                return 0;
            }
            for (index = 0; index < pixels; index++) {
                const uint8_t *source = unfiltered + index * 8u;
                unsigned red = ((unsigned)source[0] << 8) | source[1];
                unsigned green = ((unsigned)source[2] << 8) | source[3];
                unsigned blue = ((unsigned)source[4] << 8) | source[5];
                unsigned alpha = ((unsigned)source[6] << 8) | source[7];
                unsigned inverse = 65535u - alpha;
                unsigned composited[3];
                int channel;
                composited[0] = (red * alpha + 65535u * inverse) / 65535u;
                composited[1] = (green * alpha + 65535u * inverse) / 65535u;
                composited[2] = (blue * alpha + 65535u * inverse) / 65535u;
                for (channel = 0; channel < 3; channel++) {
                    rgb16[index * 6u + (size_t)channel * 2u] =
                        (uint8_t)((composited[channel] >> 8) & 0xFFu);
                    rgb16[index * 6u + (size_t)channel * 2u + 1u] =
                        (uint8_t)(composited[channel] & 0xFFu);
                }
            }
            out->data = rgb16;
            out->size = pixels * 6u;
            out->width = width;
            out->height = height;
            out->jpeg = 0;
            out->ccitt = 0;
            out->jbig2 = 0;
            out->components = 3;
            out->bits = 16;
            qw_buffer_free(&inflated);
            return 1;
        }
        out->data = unfiltered;
        out->size = (size_t)width * (size_t)height * (size_t)channels * 2u;
        out->width = width;
        out->height = height;
        out->jpeg = 0;
        out->ccitt = 0;
        out->jbig2 = 0;
        out->components = channels;
        out->bits = 16;
        qw_buffer_free(&inflated);
        return 1;
    }
    rgb = (uint8_t *)qw_arena_alloc(arena, pixels * 3u, 1);
    if (rgb == NULL) {
        qw_buffer_free(&inflated);
        return 0;
    }
    {
        size_t index;
        size_t step = bit_depth == 16 ? 2u : 1u;
        size_t sub_row_bytes = bit_depth < 8
                                   ? ((size_t)width * (size_t)channels *
                                          (size_t)bit_depth + 7u) /
                                         8u
                                   : 0u;
        for (index = 0; index < pixels; index++) {
            unsigned sub_sample = 0u;
            if (bit_depth < 8) {
                size_t row = index / (size_t)width;
                size_t column = index % (size_t)width;
                size_t bit_offset = column * (size_t)bit_depth;
                size_t byte = bit_offset / 8u;
                unsigned shift = 8u - (unsigned)(bit_offset % 8u) -
                                 (unsigned)bit_depth;
                unsigned mask = (1u << bit_depth) - 1u;
                sub_sample = (unsigned)(unfiltered[row * sub_row_bytes + byte] >>
                                        shift) &
                             mask;
            }
            if (color_type == 0) {
                uint8_t gray = bit_depth < 8
                                   ? (uint8_t)((sub_sample * 255u +
                                                ((1u << bit_depth) - 1u) /
                                                    2u) /
                                               ((1u << bit_depth) - 1u))
                                   : unfiltered[index * step];
                rgb[index * 3u] = gray;
                rgb[index * 3u + 1u] = gray;
                rgb[index * 3u + 2u] = gray;
            } else if (color_type == 2) {
                rgb[index * 3u] = unfiltered[index * 3u * step];
                rgb[index * 3u + 1u] = unfiltered[(index * 3u + 1u) * step];
                rgb[index * 3u + 2u] = unfiltered[(index * 3u + 2u) * step];
            } else if (color_type == 4) {
                unsigned alpha = unfiltered[index * 2u + 1u];
                unsigned inverse = 255u - alpha;
                unsigned gray = (unfiltered[index * 2u] * alpha +
                                 255u * inverse) /
                                255u;
                rgb[index * 3u] = (uint8_t)gray;
                rgb[index * 3u + 1u] = (uint8_t)gray;
                rgb[index * 3u + 2u] = (uint8_t)gray;
            } else if (color_type == 3) {
                unsigned palette_index =
                    bit_depth < 8 ? sub_sample : unfiltered[index];
                if (palette == NULL ||
                    (size_t)palette_index * 3u + 2u >= palette_size) {
                    qw_buffer_free(&inflated);
                    return 0;
                }
                rgb[index * 3u] = palette[palette_index * 3u];
                rgb[index * 3u + 1u] = palette[palette_index * 3u + 1u];
                rgb[index * 3u + 2u] = palette[palette_index * 3u + 2u];
            } else {
                unsigned alpha = unfiltered[index * 4u + 3u];
                unsigned inverse = 255u - alpha;
                rgb[index * 3u] =
                    (uint8_t)((unfiltered[index * 4u] * alpha +
                               255u * inverse) /
                              255u);
                rgb[index * 3u + 1u] =
                    (uint8_t)((unfiltered[index * 4u + 1u] * alpha +
                               255u * inverse) /
                              255u);
                rgb[index * 3u + 2u] =
                    (uint8_t)((unfiltered[index * 4u + 2u] * alpha +
                               255u * inverse) /
                              255u);
            }
        }
    }
    qw_buffer_free(&inflated);
    memset(out, 0, sizeof(*out));
    if ((color_type == 0 || color_type == 2) &&
        qw_pdfw_png_bilevel(arena, unfiltered, color_type, channels, width,
                            height, allow_jbig2, out)) {
        return 1;
    }
    out->data = rgb;
    out->size = pixels * 3u;
    out->width = width;
    out->height = height;
    out->jpeg = 0;
    out->components = 3;
    return 1;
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
        if (!qw_pdfw_png_decode(writer->arena, image, !writer->pdfa,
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
    } else {
        return -1;
    }
    for (index = 0; index < writer->image_count; index++) {
        if (writer->images[index].size == decoded.size &&
            writer->images[index].width == decoded.width &&
            writer->images[index].height == decoded.height &&
            writer->images[index].jpeg == decoded.jpeg &&
            writer->images[index].ccitt == decoded.ccitt &&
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
