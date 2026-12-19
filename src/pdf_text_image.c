/* PDF image decoding and compositing: sample expansion, JPEG/JPX/CCITT/
 * JBIG2 paths, SMask compositing, transparency groups and PNG payloads. */

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/ccitt/ccitt.h"
#include "quirewise/jbig2/jbig2.h"
#include "quirewise/jpeg/jpeg.h"
#include "quirewise/jp2/jp2.h"
#include "quirewise/png/png.h"
#include "quirewise/core/flate.h"
#include "quirewise/pdf/internal/pdf_internal.h"
#include "pdf_text_private.h"

/* Extracts one sample from a packed PDF image row (MSB first). */
static unsigned qw_pdf_image_sample(const uint8_t *row, size_t sample_index,
                                    int bits) {
    if (bits == 8) {
        return row[sample_index];
    }
    if (bits == 16) {
        return ((unsigned)row[sample_index * 2u] << 8u) |
               row[sample_index * 2u + 1u];
    }
    {
        size_t position = sample_index * (size_t)bits;
        unsigned value = 0u;
        int i;
        for (i = 0; i < bits; ++i) {
            size_t bit = position + (size_t)i;
            value = (value << 1u) |
                    ((row[bit / 8u] >> (7u - (bit % 8u))) & 1u);
        }
        return value;
    }
}

/* Maps one decoded sample through the /Decode range into 0..255. */
static uint8_t qw_pdf_image_component(unsigned sample, int bits, double low,
                                      double high) {
    double maximum = (double)((1u << (unsigned)(bits - 1)) * 2u - 1u);
    double value = low + (double)sample * (high - low) / maximum;
    if (value <= 0.0) return 0u;
    if (value >= 1.0) return 255u;
    return (uint8_t)(value * 255.0 + 0.5);
}

/* Mirrors an RGB24 buffer horizontally and/or vertically in place. */
static void qw_pdf_mirror_rgb(uint8_t *rgb, size_t width, size_t height,
                              int flip_x, int flip_y)
{
    size_t row;
    size_t column;
    for (row = 0u; row < height; ++row) {
        if (!flip_x) continue;
        for (column = 0u; column < width / 2u; ++column) {
            uint8_t *a = rgb + (row * width + column) * 3u;
            uint8_t *b = rgb + (row * width + (width - 1u - column)) * 3u;
            uint8_t tmp0 = a[0];
            uint8_t tmp1 = a[1];
            uint8_t tmp2 = a[2];
            a[0] = b[0];
            a[1] = b[1];
            a[2] = b[2];
            b[0] = tmp0;
            b[1] = tmp1;
            b[2] = tmp2;
        }
    }
    if (!flip_y) {
        return;
    }
    for (row = 0u; row < height / 2u; ++row) {
        size_t mirrored = height - 1u - row;
        for (column = 0u; column < width; ++column) {
            uint8_t *a = rgb + (row * width + column) * 3u;
            uint8_t *b = rgb + (mirrored * width + column) * 3u;
            uint8_t tmp0 = a[0];
            uint8_t tmp1 = a[1];
            uint8_t tmp2 = a[2];
            a[0] = b[0];
            a[1] = b[1];
            a[2] = b[2];
            b[0] = tmp0;
            b[1] = tmp1;
            b[2] = tmp2;
        }
    }
}

/* Composites an /SMask (1/2/4/8-bit grayscale, same size) over white. */
static void qw_pdf_composite_smask(QwPdfDocument *document,
                                  QwPdfObj *image, uint8_t *rgb,
                                  size_t width, size_t height)
{
        QwPdfObj *smask =
            qw_pdf_stream_dict_get(document, image, "SMask");
        if (smask != NULL) {
            /* A DCTDecode soft mask is a JPEG image: decode it with the
             * built-in baseline decoder and use its luminance. */
            {
                QwPdfObj *mask_filter = qw_pdf_stream_dict_get(
                    document, smask, "Filter");
                const char *mask_filter_name = NULL;
                if (mask_filter != NULL) {
                    if (mask_filter->kind == QW_PDF_NAME) {
                        mask_filter_name = mask_filter->value.name;
                    } else if (mask_filter->kind == QW_PDF_ARRAY &&
                               mask_filter->value.array.count > 0u) {
                        QwPdfObj *last = qw_pdf_array_get(
                            document, mask_filter,
                            mask_filter->value.array.count - 1u);
                        mask_filter_name =
                            last != NULL ? qw_pdf_obj_name(document, last)
                                         : NULL;
                    }
                }
                if (mask_filter_name != NULL &&
                    strcmp(mask_filter_name, "DCTDecode") == 0) {
                    const uint8_t *mask_raw =
                        qw_pdf_stream_raw(document, smask, NULL);
                    size_t mask_raw_size = 0u;
                    uint8_t *mask_rgb = NULL;
                    uint32_t mask_width = 0u;
                    uint32_t mask_height = 0u;
                    mask_raw = qw_pdf_stream_raw(document, smask,
                                                 &mask_raw_size);
                    if (mask_raw != NULL && mask_raw_size > 0u &&
                        qwjpeg_decode_rgb8(mask_raw, mask_raw_size,
                                                &mask_rgb, &mask_width,
                                                &mask_height) &&
                        mask_width == (uint32_t)width &&
                        mask_height == (uint32_t)height) {
                        size_t pixel;
                        for (pixel = 0u;
                             pixel < (size_t)width * (size_t)height;
                             ++pixel) {
                            uint8_t *out = rgb + pixel * 3u;
                            unsigned alpha = mask_rgb[pixel * 3u];
                            unsigned inverse = 255u - alpha;
                            out[0] = (uint8_t)((out[0] * alpha +
                                                255u * inverse) / 255u);
                            out[1] = (uint8_t)((out[1] * alpha +
                                                255u * inverse) / 255u);
                            out[2] = (uint8_t)((out[2] * alpha +
                                                255u * inverse) / 255u);
                        }
                        free(mask_rgb);
                        return;
                    }
                    free(mask_rgb);
                }
            }
            long long mask_width = qw_pdf_obj_int(
                document,
                qw_pdf_stream_dict_get(document, smask, "Width"), 0);
            long long mask_height = qw_pdf_obj_int(
                document,
                qw_pdf_stream_dict_get(document, smask, "Height"), 0);
            long long mask_bits = qw_pdf_obj_int(
                document,
                qw_pdf_stream_dict_get(document, smask,
                                       "BitsPerComponent"),
                8);
            if (mask_width == (long long)width &&
                mask_height == (long long)height &&
                (mask_bits == 1 || mask_bits == 2 || mask_bits == 4 ||
                 mask_bits == 8)) {
                QwBuffer alpha;
                QwError alpha_error;
                size_t mask_row_bytes =
                    (size_t)(((uint64_t)width * (uint64_t)mask_bits +
                              7u) / 8u);
                qw_buffer_init(&alpha);
                qw_error_clear(&alpha_error);
                if (qw_pdf_stream_decode(document, smask, &alpha,
                                         &alpha_error) == QW_STATUS_OK &&
                    alpha.size >= mask_row_bytes * height) {
                    QwPdfObj *mask_decode =
                        qw_pdf_stream_dict_get(document, smask, "Decode");
                    double mask_low = 0.0;
                    double mask_high = 1.0;
                    int have_mask_decode = 0;
                    size_t pixel;
                    if (mask_decode != NULL &&
                        mask_decode->kind == QW_PDF_ARRAY &&
                        mask_decode->value.array.count >= 2u) {
                        mask_low = qw_pdf_obj_number(
                            document,
                            qw_pdf_array_get(document, mask_decode, 0),
                            0.0);
                        mask_high = qw_pdf_obj_number(
                            document,
                            qw_pdf_array_get(document, mask_decode, 1),
                            1.0);
                        have_mask_decode = 1;
                    }
                    for (pixel = 0u; pixel < width * height; ++pixel) {
                        uint32_t a;
                        if (mask_bits == 8u) {
                            a = alpha.data[pixel];
                        } else {
                            size_t source_x = pixel % width;
                            size_t source_y = pixel / width;
                            size_t bit = source_x * (size_t)mask_bits;
                            uint8_t packed =
                                alpha.data[source_y * mask_row_bytes +
                                           (bit >> 3u)];
                            unsigned shift =
                                (unsigned)(8u - (size_t)mask_bits -
                                           (bit & 7u));
                            uint32_t sample =
                                (uint32_t)((packed >> shift) &
                                           ((1u << mask_bits) - 1u));
                            a = (uint32_t)((double)sample * 255.0 /
                                           (double)((1u << mask_bits) -
                                                    1u) + 0.5);
                        }
                        if (have_mask_decode) {
                            double value = mask_low +
                                           ((double)a / 255.0) *
                                               (mask_high - mask_low);
                            if (value < 0.0) value = 0.0;
                            if (value > 1.0) value = 1.0;
                            a = (uint32_t)(value * 255.0 + 0.5);
                        }
                        size_t channel;
                        for (channel = 0u; channel < 3u; ++channel) {
                            size_t offset = pixel * 3u + channel;
                            rgb[offset] = (uint8_t)(
                                (rgb[offset] * a +
                                 255u * (255u - a) + 127u) / 255u);
                        }
                    }
                }
                qw_buffer_free(&alpha);
            }
        }
    
}

/* Wraps raw image samples (any supported colour space) in a PNG payload. */
static void qw_pdf_emit_raw_image(QwPdfExtractor *extractor, QwPdfObj *image,
                                  QwPdfTextRun *run, const uint8_t *raw,
                                  size_t raw_size) {
    QwPdfDocument *document = extractor->document;
    int bits = (int)qw_pdf_obj_int(
        document,
        qw_pdf_stream_dict_get(document, image, "BitsPerComponent"), 8);
    int kind = 0;
    int components = 0;
    int palette_components = 0;
    const uint8_t *palette = NULL;
    size_t palette_entries = 0u;
    double decode_values[8];
    int have_decode = 0;
    double white[3] = {0.9505, 1.0, 1.089};
    double matrix[9] = {1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0};
    double gamma[3] = {1.0, 1.0, 1.0};
    double lab_range[4] = {-100.0, 100.0, -100.0, 100.0};
    double palette_lab_white[3] = {0.9642, 1.0, 0.8249};
    double palette_lab_range[4] = {-100.0, 100.0, -100.0, 100.0};
    int palette_lab = 0;
    int has_matrix = 0;
    QwPdfObj *tint_transform = NULL;
    int alt_kind = 0;
    int alt_components = 0;
    double mask_values[8];
    int mask_component_count = 0;
    int have_mask = 0;
    int image_mask = 0;
    QwPdfObj *decode;
    QwPdfObj *color_space =
        qw_pdf_stream_dict_get(document, image, "ColorSpace");

    {
        QwPdfObj *image_mask_obj =
            qw_pdf_stream_dict_get(document, image, "ImageMask");
        if (image_mask_obj != NULL && image_mask_obj->kind == QW_PDF_BOOL) {
            image_mask = image_mask_obj->value.boolean;
        }
    }
    if (image_mask &&
        qw_pdf_stream_dict_get(document, image, "BitsPerComponent") == NULL) {
        bits = 1;
    }
    if (run->image_width == 0u || run->image_height == 0u ||
        !(bits == 1 || bits == 2 || bits == 4 || bits == 8 || bits == 16)) {
        return;
    }
    components = qw_pdf_color_space_info(document, color_space, &kind);
    if (components == 0 && color_space != NULL &&
        color_space->kind == QW_PDF_ARRAY) {
        QwPdfObj *family = qw_pdf_array_get(document, color_space, 0);
        const char *family_name = qw_pdf_obj_name(document, family);
        if (family_name != NULL && strcmp(family_name, "Indexed") == 0) {
            QwPdfObj *base = qw_pdf_array_get(document, color_space, 1);
            QwPdfObj *lookup = qw_pdf_array_get(document, color_space, 3);
            long long hival = qw_pdf_obj_int(
                document, qw_pdf_array_get(document, color_space, 2), 0);
            int base_kind = 0;
            int base_components =
                qw_pdf_color_space_info(document, base, &base_kind);
            if (base_components == 0 && base != NULL &&
                base->kind == QW_PDF_ARRAY) {
                QwPdfObj *base_family = qw_pdf_array_get(document, base, 0);
                const char *base_name =
                    qw_pdf_obj_name(document, base_family);
                if (base_name != NULL && strcmp(base_name, "Lab") == 0) {
                    QwPdfObj *params = qw_pdf_array_get(document, base, 1);
                    static const double default_white[3] = {0.9642, 1.0,
                                                            0.8249};
                    qw_pdf_cs_read_array(document, params, "WhitePoint",
                                         palette_lab_white, 3, default_white);
                    qw_pdf_cs_read_array(document, params, "Range",
                                         palette_lab_range, 4,
                                         palette_lab_range);
                    base_components = 3;
                    palette_lab = 1;
                }
            }
            if (base_components == 1 || base_components == 3) {
                const uint8_t *lookup_data = NULL;
                size_t lookup_size = 0u;
                QwBuffer lookup_buffer;
                int lookup_in_buffer = 0;
                if (lookup != NULL && lookup->kind == QW_PDF_STRING) {
                    lookup_data = lookup->value.string.data;
                    lookup_size = lookup->value.string.size;
                } else if (lookup != NULL && lookup->kind == QW_PDF_STREAM) {
                    QwError lookup_error;
                    qw_buffer_init(&lookup_buffer);
                    qw_error_clear(&lookup_error);
                    if (qw_pdf_stream_decode_buffer(document, lookup, NULL, 0,
                                                    &lookup_buffer,
                                                    &lookup_error) ==
                        QW_STATUS_OK) {
                        lookup_data = lookup_buffer.data;
                        lookup_size = lookup_buffer.size;
                        lookup_in_buffer = 1;
                    }
                }
                if (lookup_data != NULL && hival >= 0 && hival < 65536) {
                    size_t needed;
                    palette_components = base_components;
                    palette_entries = (size_t)hival + 1u;
                    needed = palette_entries * (size_t)palette_components;
                    if (lookup_size < needed) {
                        palette = NULL;
                    } else if (lookup_in_buffer) {
                        uint8_t *copy = (uint8_t *)qw_arena_alloc(
                            extractor->arena, needed, 1);
                        if (copy != NULL) {
                            memcpy(copy, lookup_data, needed);
                        }
                        palette = copy;
                    } else {
                        palette = lookup_data;
                    }
                    if (lookup_in_buffer) {
                        qw_buffer_free(&lookup_buffer);
                    }
                    kind = (base_components == 1) ? 4 : 5;
                    components = 1; /* one palette index per sample */
                }
            }
        }
    }
    if (components == 0 && color_space != NULL &&
        color_space->kind == QW_PDF_ARRAY) {
        QwPdfObj *family = qw_pdf_array_get(document, color_space, 0);
        const char *family_name = qw_pdf_obj_name(document, family);
        if (family_name != NULL && strcmp(family_name, "Lab") == 0) {
            QwPdfObj *params = qw_pdf_array_get(document, color_space, 1);
            static const double lab_white[3] = {0.9505, 1.0, 1.089};
            qw_pdf_cs_read_array(document, params, "WhitePoint", white, 3,
                                 lab_white);
            qw_pdf_cs_read_array(document, params, "Range", lab_range, 4,
                                 lab_range);
            kind = 6;
            components = 3;
        } else if (family_name != NULL &&
                   strcmp(family_name, "CalRGB") == 0) {
            QwPdfObj *params = qw_pdf_array_get(document, color_space, 1);
            static const double cal_white[3] = {0.9505, 1.0, 1.089};
            static const double cal_gamma[3] = {1.0, 1.0, 1.0};
            qw_pdf_cs_read_array(document, params, "WhitePoint", white, 3,
                                 cal_white);
            qw_pdf_cs_read_array(document, params, "Gamma", gamma, 3,
                                 cal_gamma);
            has_matrix = qw_pdf_dict_get(document, params, "Matrix") != NULL;
            if (has_matrix) {
                static const double identity[9] = {1.0, 0.0, 0.0, 0.0, 1.0,
                                                   0.0, 0.0, 0.0, 1.0};
                qw_pdf_cs_read_array(document, params, "Matrix", matrix, 9,
                                     identity);
            }
            kind = 7;
            components = 3;
        } else if (family_name != NULL &&
                   strcmp(family_name, "CalGray") == 0) {
            QwPdfObj *params = qw_pdf_array_get(document, color_space, 1);
            static const double gray_white[3] = {0.9505, 1.0, 1.089};
            double gray_gamma = 1.0;
            qw_pdf_cs_read_array(document, params, "WhitePoint", white, 3,
                                 gray_white);
            gray_gamma = qw_pdf_obj_number(
                document, qw_pdf_dict_get(document, params, "Gamma"), 1.0);
            gamma[0] = gray_gamma;
            kind = 8;
            components = 1;
        } else if (family_name != NULL &&
                   strcmp(family_name, "Separation") == 0) {
            QwPdfObj *alternate = qw_pdf_array_get(document, color_space, 2);
            QwPdfObj *transform = qw_pdf_array_get(document, color_space, 3);
            int alternate_kind = 0;
            int alternate_components =
                qw_pdf_color_space_info(document, alternate, &alternate_kind);
            if (alternate_components > 0 && transform != NULL) {
                tint_transform = transform;
                alt_kind = alternate_kind;
                alt_components = alternate_components;
                kind = 10;
                components = 1;
            }
        } else if (family_name != NULL &&
                   strcmp(family_name, "DeviceN") == 0) {
            QwPdfObj *colorants = qw_pdf_array_get(document, color_space, 1);
            QwPdfObj *alternate = qw_pdf_array_get(document, color_space, 2);
            QwPdfObj *transform = qw_pdf_array_get(document, color_space, 3);
            int alternate_kind = 0;
            int alternate_components =
                qw_pdf_color_space_info(document, alternate, &alternate_kind);
            size_t colorant_count =
                (colorants != NULL && colorants->kind == QW_PDF_ARRAY)
                    ? colorants->value.array.count : 0u;
            if (colorant_count >= 1u && colorant_count <= 4u &&
                alternate_components > 0 && transform != NULL) {
                tint_transform = transform;
                alt_kind = alternate_kind;
                alt_components = alternate_components;
                kind = 11;
                components = (int)colorant_count;
            }
        }
    }
    if (image_mask) {
        kind = 9;
        components = 1;
    }
    {
        QwPdfObj *mask = qw_pdf_stream_dict_get(document, image, "Mask");
        int mask_components =
            (kind == 4 || kind == 5) && palette_components > 0
                ? palette_components
                : components;
        if (mask != NULL && mask->kind == QW_PDF_ARRAY && mask_components > 0 &&
            mask_components <= 4 &&
            mask->value.array.count >= (size_t)mask_components * 2u) {
            size_t index;
            for (index = 0u; index < (size_t)mask_components * 2u; ++index) {
                mask_values[index] = qw_pdf_obj_number(
                    document, qw_pdf_array_get(document, mask, index), 0.0);
            }
            mask_component_count = mask_components;
            have_mask = 1;
        }
    }
    decode = qw_pdf_stream_dict_get(document, image, "Decode");
    if (decode != NULL && decode->kind == QW_PDF_ARRAY) {
        size_t needed = (size_t)components * 2u;
        size_t available = decode->value.array.count;
        size_t index;
        if (available >= needed && needed <= 8u) {
            for (index = 0; index < needed; ++index) {
                decode_values[index] = qw_pdf_obj_number(
                    document, qw_pdf_array_get(document, decode, index), 0.0);
            }
            have_decode = 1;
        }
    }
    if (kind == 0 || (kind != 4 && kind != 5 && kind != 9 && kind != 10 &&
                      kind != 11 && components != 1 && components != 3 &&
                      components != 4)) {
        return;
    }
    {
        size_t width = run->image_width;
        size_t height = run->image_height;
        size_t row_stride = (width * (size_t)components * (size_t)bits + 7u) / 8u;
        size_t total = row_stride * height;
        QwBuffer decoded;
        QwError decode_error;
        uint8_t *rgb = (uint8_t *)malloc(width * height * 3u);

        if (rgb == NULL || total == 0u) {
            free(rgb);
            return;
        }
        qw_buffer_init(&decoded);
        qw_error_clear(&decode_error);
        if (qw_pdf_stream_decode_buffer(document, image, raw, raw_size,
                                        &decoded, &decode_error) !=
                QW_STATUS_OK ||
            decoded.size < total) {
            qw_buffer_free(&decoded);
            free(rgb);
            return;
        }
        {
            size_t y;
            for (y = 0; y < height; ++y) {
                const uint8_t *row = decoded.data + y * row_stride;
                size_t x;
                for (x = 0; x < width; ++x) {
                    uint8_t *out = rgb + (y * width + x) * 3u;
                    if (kind == 4 || kind == 5) {
                        unsigned index =
                            qw_pdf_image_sample(row, x, bits);
                        if (index >= palette_entries) {
                            out[0] = out[1] = out[2] = 0u;
                        } else if (kind == 4) {
                            uint8_t gray =
                                palette[index * (size_t)palette_components];
                            out[0] = out[1] = out[2] = gray;
                        } else if (palette_lab) {
                            const uint8_t *entry =
                                palette + index * (size_t)palette_components;
                            double l_value = (double)entry[0] * 100.0 / 255.0;
                            double a_value = palette_lab_range[0] +
                                             (double)entry[1] *
                                                 (palette_lab_range[1] -
                                                  palette_lab_range[0]) /
                                                 255.0;
                            double b_value = palette_lab_range[2] +
                                             (double)entry[2] *
                                                 (palette_lab_range[3] -
                                                  palette_lab_range[2]) /
                                                 255.0;
                            qw_pdf_cs_lab_to_rgb(l_value, a_value, b_value,
                                                 palette_lab_white, out);
                        } else {
                            const uint8_t *entry =
                                palette + index * (size_t)palette_components;
                            out[0] = entry[0];
                            out[1] = entry[1];
                            out[2] = entry[2];
                        }
                        if (have_mask) {
                            int channel;
                            int masked = 1;
                            for (channel = 0; channel < 3; ++channel) {
                                int mask_channel =
                                    mask_component_count == 1 ? 0 : channel;
                                double low =
                                    mask_values[mask_channel * 2u] * 255.0;
                                double high =
                                    mask_values[mask_channel * 2u + 1u] * 255.0;
                                if ((double)out[channel] < low - 0.5 ||
                                    (double)out[channel] > high + 0.5) {
                                    masked = 0;
                                    break;
                                }
                            }
                            if (masked) {
                                out[0] = out[1] = out[2] = 255u;
                            }
                        }
                        continue;
                    }
                    if (kind == 6 || kind == 7 || kind == 8) {
                        double maximum = (double)((1u << (unsigned)(bits - 1)) *
                                                     2u - 1u);
                        double s0 = (double)qw_pdf_image_sample(
                                        row, kind == 8 ? x : x * 3u, bits) /
                                    maximum;
                        if (kind == 6) {
                            double s1 = (double)qw_pdf_image_sample(
                                            row, x * 3u + 1u, bits) / maximum;
                            double s2 = (double)qw_pdf_image_sample(
                                            row, x * 3u + 2u, bits) / maximum;
                            double a_value = lab_range[0] +
                                             s1 * (lab_range[1] - lab_range[0]);
                            double b_value = lab_range[2] +
                                             s2 * (lab_range[3] - lab_range[2]);
                            qw_pdf_cs_lab_to_rgb(s0 * 100.0, a_value, b_value,
                                                 white, out);
                        } else if (kind == 7) {
                            double s1 = (double)qw_pdf_image_sample(
                                            row, x * 3u + 1u, bits) / maximum;
                            double s2 = (double)qw_pdf_image_sample(
                                            row, x * 3u + 2u, bits) / maximum;
                            qw_pdf_cs_calrgb_to_rgb(s0, s1, s2, white, matrix,
                                                    has_matrix, gamma, out);
                        } else {
                            qw_pdf_cs_calgray_to_rgb(s0, white, gamma[0], out);
                        }
                        continue;
                    }
                    if (kind == 10 || kind == 11) {
                        double maximum = (double)((1u << (unsigned)(bits - 1)) *
                                                      2u - 1u);
                        double inputs[4];
                        double outputs[4] = {0.0, 0.0, 0.0, 0.0};
                        int index;
                        int converted = 0;
                        for (index = 0; index < components; ++index) {
                            inputs[index] = (double)qw_pdf_image_sample(
                                                row, x * (size_t)components +
                                                         (size_t)index,
                                                bits) / maximum;
                        }
                        if (qw_pdf_function_eval(document, tint_transform,
                                                 inputs, (size_t)components,
                                                 outputs,
                                                 (size_t)alt_components) ==
                            alt_components) {
                            if (alt_kind == 1) {
                                double gray = outputs[0];
                                uint8_t value;
                                if (gray < 0.0) gray = 0.0;
                                if (gray > 1.0) gray = 1.0;
                                value = (uint8_t)(gray * 255.0 + 0.5);
                                out[0] = value;
                                out[1] = value;
                                out[2] = value;
                                converted = 1;
                            } else if (alt_kind == 2) {
                                int c;
                                for (c = 0; c < 3; ++c) {
                                    double value = outputs[c];
                                    if (value < 0.0) value = 0.0;
                                    if (value > 1.0) value = 1.0;
                                    out[c] = (uint8_t)(value * 255.0 + 0.5);
                                }
                                converted = 1;
                            } else if (alt_kind == 3) {
                                double c = outputs[0];
                                double m = outputs[1];
                                double y_value = outputs[2];
                                double k = outputs[3];
                                if (c < 0.0) c = 0.0;
                                if (c > 1.0) c = 1.0;
                                if (m < 0.0) m = 0.0;
                                if (m > 1.0) m = 1.0;
                                if (y_value < 0.0) y_value = 0.0;
                                if (y_value > 1.0) y_value = 1.0;
                                if (k < 0.0) k = 0.0;
                                if (k > 1.0) k = 1.0;
                                out[0] = (uint8_t)((1.0 - c) * (1.0 - k) *
                                                       255.0 + 0.5);
                                out[1] = (uint8_t)((1.0 - m) * (1.0 - k) *
                                                       255.0 + 0.5);
                                out[2] = (uint8_t)((1.0 - y_value) *
                                                       (1.0 - k) * 255.0 + 0.5);
                                converted = 1;
                            }
                        }
                        if (!converted) {
                            out[0] = out[1] = out[2] = 0u;
                        }
                        continue;
                    }
                    if (kind == 9) {
                        /* Stencil mask: the decoded sample selects the colour
                         * (0 = paint, 1 = background); /Decode can invert it. */
                        int bit = qw_pdf_image_sample(row, x, bits) ? 1 : 0;
                        uint8_t gray;
                        if (have_decode) {
                            double value = decode_values[0] +
                                           (double)bit *
                                               (decode_values[1] -
                                                decode_values[0]);
                            bit = value >= 0.5 ? 1 : 0;
                        }
                        if (bit) {
                            gray = 255u;
                            out[0] = out[1] = out[2] = gray;
                        } else {
                            uint32_t paint = run->color;
                            out[0] = (uint8_t)((paint >> 16) & 0xFFu);
                            out[1] = (uint8_t)((paint >> 8) & 0xFFu);
                            out[2] = (uint8_t)(paint & 0xFFu);
                        }
                    } else if (kind == 1) {
                        uint8_t value = qw_pdf_image_component(
                            qw_pdf_image_sample(row, x, bits), bits,
                            have_decode ? decode_values[0] : 0.0,
                            have_decode ? decode_values[1] : 1.0);
                        if (have_mask) {
                            double low = mask_values[0] * 255.0;
                            double high = mask_values[1] * 255.0;
                            if ((double)value >= low - 0.5 &&
                                (double)value <= high + 0.5) {
                                value = 255u;
                            }
                        }
                        out[0] = out[1] = out[2] = value;
                    } else {
                        size_t base_index = x * (size_t)components;
                        uint8_t c = qw_pdf_image_component(
                            qw_pdf_image_sample(row, base_index, bits), bits,
                            have_decode ? decode_values[0] : 0.0,
                            have_decode ? decode_values[1] : 1.0);
                        uint8_t m = qw_pdf_image_component(
                            qw_pdf_image_sample(row, base_index + 1u, bits),
                            bits, have_decode ? decode_values[2] : 0.0,
                            have_decode ? decode_values[3] : 1.0);
                        uint8_t yv = qw_pdf_image_component(
                            qw_pdf_image_sample(row, base_index + 2u, bits),
                            bits, have_decode ? decode_values[4] : 0.0,
                            have_decode ? decode_values[5] : 1.0);
                        uint8_t k = 0u;
                        int masked = 0;
                        if (kind == 3) {
                            k = qw_pdf_image_component(
                                qw_pdf_image_sample(row, base_index + 3u,
                                                    bits),
                                bits, have_decode ? decode_values[6] : 0.0,
                                have_decode ? decode_values[7] : 1.0);
                        }
                        if (have_mask && kind != 7 && kind != 6 &&
                            kind != 8) {
                            double maximum = (double)((1u << (unsigned)
                                                           (bits - 1)) * 2u - 1u);
                            double scale = 255.0 / maximum;
                            uint8_t values[4] = {c, m, yv, k};
                            int count = kind == 3 ? 4 : 3;
                            int index;
                            masked = 1;
                            for (index = 0; index < count; ++index) {
                                double lo = mask_values[index * 2] * scale;
                                double hi = mask_values[index * 2 + 1] * scale;
                                if ((double)values[index] < lo - 0.5 ||
                                    (double)values[index] > hi + 0.5) {
                                    masked = 0;
                                    break;
                                }
                            }
                        }
                        if (masked) {
                            out[0] = out[1] = out[2] = 255u;
                        } else if (kind == 2) {
                            out[0] = c;
                            out[1] = m;
                            out[2] = yv;
                        } else {
                            out[0] = (uint8_t)(((255u - c) * (255u - k)) /
                                               255u);
                            out[1] = (uint8_t)(((255u - m) * (255u - k)) /
                                               255u);
                            out[2] = (uint8_t)(((255u - yv) * (255u - k)) /
                                               255u);
                        }
                    }
                }
            }
        }
        qw_pdf_composite_smask(document, image, rgb, width, height);

        qw_buffer_free(&decoded);
        qw_pdf_mirror_rgb(rgb, width, height, run->flip_x,
                           run->flip_y);
        {
            size_t png_bound = qwpng_rgb8_bound(run->image_width,
                                                     run->image_height);
            uint8_t *png =
                (uint8_t *)qw_arena_alloc(extractor->arena, png_bound, 1);
            size_t png_size = 0u;
            if (png != NULL &&
                qwpng_encode_rgb8(rgb, run->image_width,
                                       run->image_height, png, png_bound,
                                       &png_size) == QW_STATUS_OK) {
                run->image_media_type = "image/png";
                run->image_data = png;
                run->image_size = png_size;
            }
        }
        free(rgb);
    }
}

/* Crops a PNG image run to the active clip rectangle (bounding-box clip). */
static void qw_pdf_crop_image_run(QwPdfExtractor *extractor,
                                  QwPdfTextRun *run) {
    uint8_t *pixels = NULL;
    uint32_t width = 0u;
    uint32_t height = 0u;
    double clip_x0;
    double clip_y0;
    double clip_x1;
    double clip_y1;
    double bbox_width;
    double bbox_height;
    size_t x0;
    size_t y0;
    size_t x1;
    size_t y1;

    if (run == NULL || run->image_media_type == NULL || run->image_data == NULL ||
        strcmp(run->image_media_type, "image/png") != 0 ||
        !extractor->state.has_clip || run->bbox.x1 <= run->bbox.x0 ||
        run->bbox.y1 <= run->bbox.y0) {
        return;
    }
    clip_x0 = run->bbox.x0 > extractor->state.clip_x0
                  ? run->bbox.x0
                  : extractor->state.clip_x0;
    clip_y0 = run->bbox.y0 > extractor->state.clip_y0
                  ? run->bbox.y0
                  : extractor->state.clip_y0;
    clip_x1 = run->bbox.x1 < extractor->state.clip_x1
                  ? run->bbox.x1
                  : extractor->state.clip_x1;
    clip_y1 = run->bbox.y1 < extractor->state.clip_y1
                  ? run->bbox.y1
                  : extractor->state.clip_y1;
    if (clip_x1 <= clip_x0 || clip_y1 <= clip_y0) {
        return;
    }
    if (clip_x0 <= run->bbox.x0 && clip_y0 <= run->bbox.y0 &&
        clip_x1 >= run->bbox.x1 && clip_y1 >= run->bbox.y1) {
        return;
    }
    if (qwpng_decode_rgb8(run->image_data, run->image_size, &pixels,
                                &width, &height) != QW_STATUS_OK) {
        return;
    }
    bbox_width = run->bbox.x1 - run->bbox.x0;
    bbox_height = run->bbox.y1 - run->bbox.y0;
    x0 = (size_t)((clip_x0 - run->bbox.x0) / bbox_width * (double)width);
    x1 = (size_t)((clip_x1 - run->bbox.x0) / bbox_width * (double)width + 0.5);
    y0 = (size_t)((run->bbox.y1 - clip_y1) / bbox_height * (double)height);
    y1 = (size_t)((run->bbox.y1 - clip_y0) / bbox_height * (double)height +
                  0.5);
    if (x1 > width) x1 = width;
    if (y1 > height) y1 = height;
    if (x1 <= x0 || y1 <= y0) {
        qwpng_free(pixels);
        return;
    }
    {
        uint32_t crop_width = (uint32_t)(x1 - x0);
        uint32_t crop_height = (uint32_t)(y1 - y0);
        uint8_t *cropped =
            (uint8_t *)malloc((size_t)crop_width * crop_height * 3u);
        size_t row;
        if (cropped == NULL) {
            qwpng_free(pixels);
            return;
        }
        for (row = 0u; row < crop_height; ++row) {
            memcpy(cropped + row * crop_width * 3u,
                   pixels + ((y0 + row) * width + x0) * 3u,
                   (size_t)crop_width * 3u);
        }
        {
            size_t bound = qwpng_rgb8_bound(crop_width, crop_height);
            uint8_t *png = bound != 0u
                ? (uint8_t *)qw_arena_alloc(extractor->arena, bound, 1)
                : NULL;
            size_t png_size = 0u;
            if (png != NULL &&
                qwpng_encode_rgb8(cropped, crop_width, crop_height, png,
                                       bound, &png_size) == QW_STATUS_OK) {
                run->image_media_type = "image/png";
                run->image_data = png;
                run->image_size = png_size;
                run->image_width = crop_width;
                run->image_height = crop_height;
                run->bbox.x0 = clip_x0;
                run->bbox.y0 = clip_y0;
                run->bbox.x1 = clip_x1;
                run->bbox.y1 = clip_y1;
            }
        }
        free(cropped);
    }
    qwpng_free(pixels);
}

/* Form /Matrix (identity when absent). */
static void qw_pdf_form_matrix_local(QwPdfDocument *document, QwPdfObj *form,
                                     QwPdfMatrix *out) {
    QwPdfObj *matrix;
    int index;

    *out = qw_pdf_matrix_identity();
    matrix = qw_pdf_resolve(document,
                            qw_pdf_dict_get(document, form, "Matrix"));
    if (matrix == NULL || matrix->kind != QW_PDF_ARRAY ||
        matrix->value.array.count != 6u) {
        return;
    }
    for (index = 0; index < 6; ++index) {
        double value = qw_pdf_obj_number(
            document, qw_pdf_array_get(document, matrix, (size_t)index),
            index == 0 || index == 3 ? 1.0 : 0.0);
        switch (index) {
        case 0: out->a = value; break;
        case 1: out->b = value; break;
        case 2: out->c = value; break;
        case 3: out->d = value; break;
        case 4: out->e = value; break;
        default: out->f = value; break;
        }
    }
}

/*
 * Fidelity projection of Form XObject source images.
 *
 * Legacy extraction does not walk into Form XObjects (its text runs stay
 * page-only, which view/consumer tests rely on). Real images inside a Form
 * are still part of the faithful projection, so when `Do` paints a Form we
 * run the content interpreter in images-only mode on the decoded Form content
 * (page-level text, paths, shadings and synthetic glyph images suppressed) and
 * transform the resulting image runs from Form user space to page user space
 * through /Matrix x current CTM. Nested forms recurse through the same path.
 */
static void qw_pdf_project_form_images(QwPdfExtractor *extractor,
                                       QwPdfObj *form, const char *name) {
    QwPdfDocument *document = extractor->document;
    QwPdfObj *form_resources;
    QwPdfMatrix form_matrix;
    QwPdfMatrix total;
    QwBuffer decoded;
    QwError error;
    QwPdfPage glyph_page;
    QwPdfPageText text;
    size_t index;
    int status;

    (void)name;
    if (extractor->form_depth >= 32) {
        return;
    }
    qw_buffer_init(&decoded);
    qw_error_clear(&error);
    if (qw_pdf_stream_decode(document, form, &decoded, &error) !=
        QW_STATUS_OK) {
        qw_buffer_free(&decoded);
        return;
    }
    memset(&glyph_page, 0, sizeof(glyph_page));
    qw_buffer_init(&glyph_page.content);
    if (decoded.size > 0u &&
        qw_buffer_append(&glyph_page.content, decoded.data, decoded.size) !=
            QW_STATUS_OK) {
        qw_buffer_free(&decoded);
        qw_buffer_free(&glyph_page.content);
        return;
    }
    qw_buffer_free(&decoded);
    form_resources = qw_pdf_resolve(document,
                                    qw_pdf_dict_get(document, form, "Resources"));
    glyph_page.resources =
        form_resources != NULL ? form_resources : extractor->resources;
    glyph_page.media_x0 = extractor->page->media_x0;
    glyph_page.media_y0 = extractor->page->media_y0;
    glyph_page.media_x1 = extractor->page->media_x1;
    glyph_page.media_y1 = extractor->page->media_y1;

    memset(&text, 0, sizeof(text));
    status = qw_pdf_extract_images_only(document, &glyph_page,
                                        extractor->arena, &text,
                                        extractor->form_depth + 1);
    qw_buffer_free(&glyph_page.content);
    if (status != QW_STATUS_OK) {
        return;
    }
    qw_pdf_form_matrix_local(document, form, &form_matrix);
    total = qw_pdf_concat(&form_matrix, &extractor->state.ctm);
    for (index = 0u; index < text.run_count; ++index) {
        const QwPdfTextRun *run = &text.runs[index];
        QwPdfTextRun mapped;
        QwPdfPoint corners[4];
        size_t corner;
        if (!run->is_image || run->image_data == NULL) {
            continue;
        }
        corners[0] = qw_pdf_apply(&total, run->bbox.x0, run->bbox.y0);
        corners[1] = qw_pdf_apply(&total, run->bbox.x1, run->bbox.y0);
        corners[2] = qw_pdf_apply(&total, run->bbox.x1, run->bbox.y1);
        corners[3] = qw_pdf_apply(&total, run->bbox.x0, run->bbox.y1);
        mapped = *run;
        mapped.bbox.x0 = mapped.bbox.x1 = corners[0].x;
        mapped.bbox.y0 = mapped.bbox.y1 = corners[0].y;
        for (corner = 1u; corner < 4u; ++corner) {
            if (corners[corner].x < mapped.bbox.x0) {
                mapped.bbox.x0 = corners[corner].x;
            }
            if (corners[corner].x > mapped.bbox.x1) {
                mapped.bbox.x1 = corners[corner].x;
            }
            if (corners[corner].y < mapped.bbox.y0) {
                mapped.bbox.y0 = corners[corner].y;
            }
            if (corners[corner].y > mapped.bbox.y1) {
                mapped.bbox.y1 = corners[corner].y;
            }
        }
        if (mapped.bbox.x1 <= mapped.bbox.x0 ||
            mapped.bbox.y1 <= mapped.bbox.y0) {
            continue;
        }
        qw_pdf_push_run(extractor, &mapped);
    }
}

QW_PDF_TEXT_LOCAL void qw_pdf_show_image(QwPdfExtractor *extractor, const char *name) {
    QwPdfObj *xobjects = qw_pdf_dict_get(extractor->document,
                                         extractor->resources, "XObject");
    QwPdfObj *image;
    QwPdfObj *subtype;
    const uint8_t *raw;
    size_t raw_size = 0u;

    if (xobjects == NULL) {
        return;
    }
    image = qw_pdf_dict_get(extractor->document, xobjects, name);
    if (image == NULL) {
        return;
    }
    subtype = qw_pdf_dict_get(extractor->document, image, "Subtype");
    if (qw_pdf_obj_name(extractor->document, subtype) == NULL) {
        return;
    }
    if (strcmp(qw_pdf_obj_name(extractor->document, subtype), "Form") == 0) {
        qw_pdf_project_form_images(extractor, image, name);
        return;
    }
    if (strcmp(qw_pdf_obj_name(extractor->document, subtype), "Image") != 0) {
        return;
    }
    raw = qw_pdf_stream_raw(extractor->document, image, &raw_size);
    qw_pdf_show_image_stream(extractor, image, raw, raw_size, name);
}

QW_PDF_TEXT_LOCAL void qw_pdf_show_image_stream(QwPdfExtractor *extractor,
                                     QwPdfObj *image, const uint8_t *raw,
                                     size_t raw_size, const char *name) {
    QwPdfTextRun run;
    QwPdfMatrix combined;
    QwPdfPoint corners[4];
    size_t i;

    (void)raw;
    (void)raw_size;
    memset(&run, 0, sizeof(run));
    run.color = qw_pdf_rgb_color(&extractor->state);
    combined = extractor->state.ctm;
    corners[0] = qw_pdf_apply(&combined, 0, 0);
    corners[1] = qw_pdf_apply(&combined, 1, 0);
    corners[2] = qw_pdf_apply(&combined, 0, 1);
    corners[3] = qw_pdf_apply(&combined, 1, 1);
    memset(&run, 0, sizeof(run));
    run.is_image = 1;
    run.color = qw_pdf_rgb_color(&extractor->state);
    run.flip_x = combined.a < 0.0;
    run.flip_y = combined.d < 0.0;
    run.image_name = name != NULL
                          ? qw_arena_strdup(extractor->arena, name)
                          : NULL;
    run.image_width = (uint32_t)qw_pdf_obj_int(
        extractor->document, qw_pdf_dict_get(extractor->document, image, "Width"),
        0);
    run.image_height = (uint32_t)qw_pdf_obj_int(
        extractor->document, qw_pdf_dict_get(extractor->document, image, "Height"),
        0);
    {
        QwPdfObj *filter = qw_pdf_stream_dict_get(extractor->document, image,
                                                  "Filter");
        size_t filter_count = 0u;
        const char *filter_name = NULL;

        if (filter != NULL) {
            if (filter->kind == QW_PDF_NAME) {
                filter_count = 1u;
                filter_name = filter->value.name;
            } else if (filter->kind == QW_PDF_ARRAY) {
                filter_count = filter->value.array.count;
                if (filter_count > 0u) {
                    QwPdfObj *last = qw_pdf_array_get(
                        extractor->document, filter, filter_count - 1u);
                    filter_name = qw_pdf_obj_name(extractor->document, last);
                }
            }
        }
        if (filter_name != NULL &&
            (strcmp(filter_name, "DCTDecode") == 0 ||
             strcmp(filter_name, "DCT") == 0)) {
            run.image_media_type = "image/jpeg";
        } else if (filter_name != NULL &&
                   strcmp(filter_name, "JPXDecode") == 0) {
            run.image_media_type = "image/jp2";
        } else if (filter_name != NULL &&
                   strcmp(filter_name, "CCITTFaxDecode") == 0) {
            qw_pdf_decode_ccitt(extractor, image, &run, raw, raw_size);
        } else if (filter_name != NULL &&
                   strcmp(filter_name, "JBIG2Decode") == 0) {
            qw_pdf_decode_jbig2(extractor, image, &run, raw, raw_size);
        }
        if (run.image_media_type != NULL && run.image_data == NULL) {
            if (filter_count <= 1u) {
                if (raw != NULL && raw_size > 0u) {
                    /* `raw` points into the decoded content buffer, which is
                     * released once the page has been parsed: copy the payload
                     * so the image block keeps valid bytes. */
                    uint8_t *copy = (uint8_t *)qw_arena_alloc(
                        extractor->arena, raw_size, 1);
                    if (copy != NULL) {
                        memcpy(copy, raw, raw_size);
                        run.image_data = copy;
                        run.image_size = raw_size;
                    }
                }
            } else {
                /* Strip wrappers in front of the image codec, e.g.
                 * [/ASCII85Decode /DCTDecode]. */
                QwBuffer payload;
                QwError payload_error;
                qw_buffer_init(&payload);
                qw_error_clear(&payload_error);
                if (qw_pdf_stream_decode_partial_buffer(
                        extractor->document, image, raw, raw_size,
                        filter_count - 1u, &payload,
                        &payload_error) == QW_STATUS_OK &&
                    payload.size > 0u) {
                    uint8_t *copy = (uint8_t *)qw_arena_alloc(
                        extractor->arena, payload.size, 1);
                    if (copy != NULL) {
                        memcpy(copy, payload.data, payload.size);
                        run.image_data = copy;
                        run.image_size = payload.size;
                    }
                }
                qw_buffer_free(&payload);
            }
        }
        if (run.image_media_type != NULL &&
            strcmp(run.image_media_type, "image/jpeg") == 0 &&
            run.image_data != NULL && run.image_size > 0u) {
            QwPdfObj *dct_smask = qw_pdf_stream_dict_get(
                extractor->document, image, "SMask");
            QwPdfObj *dct_decode = qw_pdf_stream_dict_get(
                extractor->document, image, "Decode");
            if (dct_decode != NULL &&
                (dct_decode->kind != QW_PDF_ARRAY ||
                 dct_decode->value.array.count < 6u)) {
                dct_decode = NULL;
            }
            if (dct_smask != NULL || dct_decode != NULL || run.flip_x ||
                run.flip_y) {
                uint8_t *jpeg_rgb = NULL;
                uint32_t jpeg_width = 0u;
                uint32_t jpeg_height = 0u;
                if (qwjpeg_decode_rgb8(run.image_data, run.image_size,
                                            &jpeg_rgb, &jpeg_width,
                                            &jpeg_height) == QW_STATUS_OK) {
                    if (dct_smask != NULL) {
                        qw_pdf_composite_smask(extractor->document, image,
                                               jpeg_rgb, jpeg_width,
                                               jpeg_height);
                    }
                    if (dct_decode != NULL) {
                        double mapping[6];
                        size_t channel;
                        size_t pixel;
                        for (channel = 0u; channel < 6u; ++channel) {
                            mapping[channel] = qw_pdf_obj_number(
                                extractor->document,
                                qw_pdf_array_get(extractor->document,
                                                 dct_decode, channel),
                                channel % 2u == 0u ? 0.0 : 1.0);
                        }
                        for (pixel = 0u;
                             pixel < (size_t)jpeg_width * jpeg_height;
                             ++pixel) {
                            uint8_t *out = jpeg_rgb + pixel * 3u;
                            for (channel = 0u; channel < 3u; ++channel) {
                                double low = mapping[channel * 2u] * 255.0;
                                double high = mapping[channel * 2u + 1u] * 255.0;
                                double value = low +
                                    (high - low) *
                                        ((double)out[channel] / 255.0);
                                if (value <= 0.0) {
                                    out[channel] = 0u;
                                } else if (value >= 255.0) {
                                    out[channel] = 255u;
                                } else {
                                    out[channel] = (uint8_t)(value + 0.5);
                                }
                            }
                        }
                    }
                    if (run.flip_x || run.flip_y) {
                        qw_pdf_mirror_rgb(jpeg_rgb, jpeg_width, jpeg_height,
                                          run.flip_x, run.flip_y);
                    }
                    {
                        size_t bound = qwpng_rgb8_bound(jpeg_width,
                                                             jpeg_height);
                        uint8_t *png = bound != 0u
                            ? (uint8_t *)qw_arena_alloc(extractor->arena,
                                                        bound, 1)
                            : NULL;
                        size_t png_size = 0u;
                        if (png != NULL &&
                            qwpng_encode_rgb8(jpeg_rgb, jpeg_width,
                                                   jpeg_height, png, bound,
                                                   &png_size) == QW_STATUS_OK) {
                            run.image_media_type = "image/png";
                            run.image_data = png;
                            run.image_size = png_size;
                            run.image_width = jpeg_width;
                            run.image_height = jpeg_height;
                        }
                    }
                    free(jpeg_rgb);
                }
            }
        }
        if (run.image_media_type != NULL &&
            strcmp(run.image_media_type, "image/jp2") == 0 &&
            run.image_data != NULL && run.image_size > 0u) {
            QwPdfObj *jpx_smask = qw_pdf_stream_dict_get(
                extractor->document, image, "SMask");
            QwPdfObj *jpx_decode = qw_pdf_stream_dict_get(
                extractor->document, image, "Decode");
            if (jpx_decode != NULL &&
                (jpx_decode->kind != QW_PDF_ARRAY ||
                 jpx_decode->value.array.count < 6u)) {
                jpx_decode = NULL;
            }
            if (jpx_smask != NULL || jpx_decode != NULL || run.flip_x ||
                run.flip_y) {
                QwPageImage page;
                memset(&page, 0, sizeof(page));
                if (qwjp2_decode(run.image_data, run.image_size,
                                 &page) == QW_STATUS_OK &&
                    page.kind == QW_PAGE_IMAGE_RGB24 &&
                    page.data != NULL &&
                    page.width > 0u && page.height > 0u) {
                    uint8_t *rgb = (uint8_t *)malloc(page.size);
                    if (rgb != NULL) {
                        size_t pixel;
                        size_t channel;
                        memcpy(rgb, page.data, page.size);
                        if (jpx_decode != NULL) {
                            double mapping[6];
                            for (channel = 0u; channel < 6u; ++channel) {
                                mapping[channel] = qw_pdf_obj_number(
                                    extractor->document,
                                    qw_pdf_array_get(extractor->document,
                                                     jpx_decode, channel),
                                    channel % 2u == 0u ? 0.0 : 1.0);
                            }
                            for (pixel = 0u;
                                 pixel < (size_t)page.width * page.height;
                                 ++pixel) {
                                uint8_t *out = rgb + pixel * 3u;
                                for (channel = 0u; channel < 3u; ++channel) {
                                    double low = mapping[channel * 2u] * 255.0;
                                    double high =
                                        mapping[channel * 2u + 1u] * 255.0;
                                    double value = low +
                                        (high - low) *
                                            ((double)out[channel] / 255.0);
                                    if (value <= 0.0) {
                                        out[channel] = 0u;
                                    } else if (value >= 255.0) {
                                        out[channel] = 255u;
                                    } else {
                                        out[channel] = (uint8_t)(value + 0.5);
                                    }
                                }
                            }
                        }
                        if (jpx_smask != NULL) {
                            qw_pdf_composite_smask(extractor->document, image,
                                                   rgb, page.width,
                                                   page.height);
                        }
                        if (run.flip_x || run.flip_y) {
                            qw_pdf_mirror_rgb(rgb, page.width, page.height,
                                              run.flip_x, run.flip_y);
                        }
                        {
                            size_t bound = qwpng_rgb8_bound(page.width,
                                                                 page.height);
                            uint8_t *png = bound != 0u
                                ? (uint8_t *)qw_arena_alloc(extractor->arena,
                                                            bound, 1)
                                : NULL;
                            size_t png_size = 0u;
                            if (png != NULL &&
                                qwpng_encode_rgb8(rgb, page.width,
                                                       page.height, png, bound,
                                                       &png_size) == QW_STATUS_OK) {
                                run.image_media_type = "image/png";
                                run.image_data = png;
                                run.image_size = png_size;
                                run.image_width = page.width;
                                run.image_height = page.height;
                            }
                        }
                        free(rgb);
                    }
                }
                qwjp2_free(&page);
            }
        }
        if (run.image_media_type == NULL && run.image_data == NULL) {
            qw_pdf_emit_raw_image(extractor, image, &run, raw, raw_size);
        }
    }
    run.bbox.x0 = corners[0].x;
    run.bbox.y0 = corners[0].y;
    run.bbox.x1 = corners[0].x;
    run.bbox.y1 = corners[0].y;
    for (i = 1; i < 4; i++) {
        if (corners[i].x < run.bbox.x0) {
            run.bbox.x0 = corners[i].x;
        }
        if (corners[i].y < run.bbox.y0) {
            run.bbox.y0 = corners[i].y;
        }
        if (corners[i].x > run.bbox.x1) {
            run.bbox.x1 = corners[i].x;
        }
        if (corners[i].y > run.bbox.y1) {
            run.bbox.y1 = corners[i].y;
        }
    }
    if (run.bbox.x1 > run.bbox.x0 && run.bbox.y1 > run.bbox.y0) {
        qw_pdf_crop_image_run(extractor, &run);
        qw_pdf_push_run(extractor, &run);
    }
}
