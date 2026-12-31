/* M8-ALG3: /Indexed (1/2/4/8-bit samples, DeviceRGB PLTE string or stream)
 * expansion to the 8-bit RGB edit view.  Compiled with the text Image edit
 * model (QUIREWISE_PDF_BUILD_EDIT). */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf.h"
#include "quirewise/pdf/pdf_edit.h"
#include "quirewise/pdf/internal/pdf_internal.h"
#include "pdf_edit_internal.h"

static unsigned qw_pe_indexed_sample_value(const uint8_t *row, uint32_t x,
                                           int bits) {
    unsigned bitpos = x * (unsigned)bits;
    unsigned shift = 8u - (unsigned)bits - (bitpos & 7u);
    return ((unsigned)row[bitpos >> 3u] >> shift) &
           ((1u << (unsigned)bits) - 1u);
}

/* Expand a 1/2/4/8-bit /Indexed /DeviceRGB image with a string or stream PLTE
 * lookup into an 8-bit RGB view.  The palette index of every sample must be
 * <= hival (validated when the draw is described and defensively here). */
QwStatus qw_pe_decode_indexed_rgb(QwPdfEdit *edit, QwPdfObj *image,
                                         const QwPeImageInfo *info,
                                         uint8_t **out_pixels,
                                         size_t *out_size, QwReport *report) {
    QwPdfDocument *document = edit->document;
    QwPdfObj *cs = qw_pdf_stream_dict_get(document, image, "ColorSpace");
    QwPdfObj *base;
    QwPdfObj *lookup;
    const char *base_name;
    long long hival;
    uint8_t palette[768];
    size_t needed;
    QwBuffer lookup_buf;
    QwBuffer decoded;
    QwError error;
    const uint8_t *raw = NULL;
    size_t raw_size = 0u;
    uint64_t row_bytes64;
    uint64_t expected_raw64;
    uint64_t expected64;
    size_t row_bytes;
    size_t expected_raw;
    size_t expected;
    uint8_t *rgb;
    uint32_t y;
    uint32_t x;
    int bpc = info->source_bits;

    qw_buffer_init(&lookup_buf);
    qw_buffer_init(&decoded);
    cs = cs != NULL ? qw_pdf_resolve(document, cs) : NULL;
    if (cs == NULL || cs->kind != QW_PDF_ARRAY ||
        cs->value.array.count < 4u) {
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          "pdf/edit_decode_failed",
                          "the Indexed colour space is incomplete");
    }
    base = qw_pdf_array_get(document, cs, 1u);
    base_name = qw_pdf_obj_name(document, base);
    hival = qw_pdf_obj_int(document, qw_pdf_array_get(document, cs, 2u), -1);
    if (base_name == NULL ||
        !(strcmp(base_name, "DeviceRGB") == 0 ||
          strcmp(base_name, "RGB") == 0) ||
        hival < 0 || hival > 255) {
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          "pdf/edit_decode_failed",
                          "the Indexed colour space is not a DeviceRGB palette");
    }
    lookup = qw_pdf_array_get(document, cs, 3u);
    lookup = lookup != NULL ? qw_pdf_resolve(document, lookup) : NULL;
    needed = ((size_t)hival + 1u) * 3u;
    if (lookup != NULL && lookup->kind == QW_PDF_STRING) {
        if (lookup->value.string.data == NULL ||
            lookup->value.string.size < needed) {
            return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                              "pdf/edit_decode_failed",
                              "the Indexed lookup table is too short");
        }
        memcpy(palette, lookup->value.string.data, needed);
    } else if (lookup != NULL && lookup->kind == QW_PDF_STREAM) {
        qw_error_clear(&error);
        if (qw_pdf_stream_decode_buffer(document, lookup, NULL, 0,
                                        &lookup_buf,
                                        &error) != QW_STATUS_OK ||
            lookup_buf.data == NULL || lookup_buf.size < needed) {
            qw_buffer_free(&lookup_buf);
            return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                              "pdf/edit_decode_failed",
                              "the Indexed lookup table stream could not be "
                              "decoded or is too short");
        }
        memcpy(palette, lookup_buf.data, needed);
        qw_buffer_free(&lookup_buf);
    } else {
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          "pdf/edit_decode_failed",
                          "the Indexed lookup table is missing");
    }
    if (image->stream_offset == 0u && image->stream_decoded &&
        image->stream_data != NULL) {
        raw = image->stream_data;
        raw_size = image->stream_size;
    } else {
        qw_error_clear(&error);
        if (qw_pdf_stream_decode(document, image, &decoded, &error) !=
            QW_STATUS_OK) {
            qw_buffer_free(&decoded);
            return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                              "pdf/edit_decode_failed",
                              "the Indexed image sample stream could not be "
                              "decoded");
        }
        raw = decoded.data;
        raw_size = decoded.size;
    }
    row_bytes64 = ((uint64_t)info->width * (uint64_t)bpc + 7u) / 8u;
    expected_raw64 = row_bytes64 * (uint64_t)info->height;
    expected64 = (uint64_t)info->width * (uint64_t)info->height * 3u;
    if (row_bytes64 == 0u || expected_raw64 > (uint64_t)SIZE_MAX ||
        expected64 > (uint64_t)SIZE_MAX) {
        qw_buffer_free(&decoded);
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          "pdf/edit_decode_failed",
                          "Indexed image dimensions overflow the RGB sample "
                          "size");
    }
    row_bytes = (size_t)row_bytes64;
    expected_raw = (size_t)expected_raw64;
    expected = (size_t)expected64;
    if (raw == NULL || raw_size != expected_raw) {
        qw_buffer_free(&decoded);
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          "pdf/edit_decode_failed",
                          "the Indexed image sample stream has an unexpected "
                          "length");
    }
    rgb = (uint8_t *)qw_arena_alloc(edit->arena, expected, 1);
    if (rgb == NULL) {
        qw_buffer_free(&decoded);
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot retain the expanded RGB samples");
    }
    for (y = 0u; y < info->height; y++) {
        const uint8_t *row = raw + (size_t)y * row_bytes;
        uint8_t *dst =
            rgb + (size_t)y * (size_t)info->width * 3u;
        for (x = 0u; x < info->width; x++) {
            unsigned index = qw_pe_indexed_sample_value(row, x, bpc);
            if (index > (unsigned)hival) {
                qw_buffer_free(&decoded);
                return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                                  "pdf/edit_decode_failed",
                                  "an Indexed image sample index is above "
                                  "hival");
            }
            dst[x * 3u] = palette[index * 3u];
            dst[x * 3u + 1u] = palette[index * 3u + 1u];
            dst[x * 3u + 2u] = palette[index * 3u + 2u];
        }
    }
    qw_buffer_free(&decoded);
    *out_pixels = rgb;
    *out_size = expected;
    return QW_STATUS_OK;
}
