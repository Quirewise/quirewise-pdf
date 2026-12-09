/* PNG encoder (base) and PDF CCITT image decoding tests. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/ccitt/ccitt.h"
#include "quirewise/deflate/deflate.h"
#include "quirewise/png/png.h"
#include "quirewise/pdf/pdf.h"
#include "quirewise/pdf/internal/pdf_internal.h"

static int failures;

static void check(int condition, const char *message) {
    if (!condition) {
        failures++;
        fprintf(stderr, "pdf_ccitt_test: %s\n", message);
    }
}

static uint32_t read_be32(const unsigned char *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

/* ------------------------------------------------------------------ PNG --- */

static void test_png_encoder(void) {
    enum { W = 37, H = 19 };
    unsigned char pixels[W * H];
    size_t bound = qwpng_gray8_bound(W, H);
    unsigned char *png = (unsigned char *)malloc(bound);
    size_t png_size = 0;
    size_t index;
    check(bound > 0, "png bound");
    for (index = 0; index < sizeof(pixels); index++) {
        pixels[index] = (index % 7u) < 3u ? 0u : 255u;
    }
    check(qwpng_encode_gray8(pixels, W, H, png, bound, &png_size) == QW_STATUS_OK,
          "png encode");
    check(png_size > 8u &&
              memcmp(png, "\x89PNG\r\n\x1a\n", 8u) == 0,
          "png signature");
    if (png_size > 33u) {
        check(memcmp(png + 12, "IHDR", 4u) == 0, "png IHDR");
        check(read_be32(png + 16) == W && read_be32(png + 20) == H,
              "png dimensions");
        check(png[24] == 8u && png[25] == 0u, "png gray8");
        {
            size_t position = 8u;
            int found_idat = 0;
            while (position + 12u <= png_size) {
                uint32_t length = read_be32(png + position);
                const unsigned char *type = png + position + 4u;
                if (memcmp(type, "IDAT", 4u) == 0) {
                    unsigned char *raw = (unsigned char *)malloc(
                        ((size_t)W + 1u) * (size_t)H);
                    check(raw != NULL, "idat buffer");
                    if (raw != NULL) {
                        check(qwdeflate_inflate_zlib(
                                  png + position + 8u, length, raw,
                                  ((size_t)W + 1u) * (size_t)H) == QW_STATUS_OK,
                              "idat inflates");
                        {
                            size_t row;
                            int rows_ok = 1;
                            for (row = 0; row < H; row++) {
                                if (raw[row * (W + 1u)] != 0u ||
                                    memcmp(raw + row * (W + 1u) + 1u,
                                           pixels + row * W, W) != 0) {
                                    rows_ok = 0;
                                    break;
                                }
                            }
                            check(rows_ok, "png rows round-trip");
                        }
                        free(raw);
                    }
                    found_idat = 1;
                    break;
                }
                position += 12u + length;
            }
            check(found_idat, "png has IDAT");
        }
    }
    free(png);
}

/* ------------------------------------------------------------------ PDF --- */

static size_t append_text(unsigned char *buffer, size_t position,
                          const char *text) {
    size_t length = strlen(text);
    memcpy(buffer + position, text, length);
    return position + length;
}

/* Builds a one-page PDF whose single image is a CCITT Group 4 stream. */
static size_t build_ccitt_pdf(unsigned char *out, unsigned width,
                              unsigned height, const unsigned char *g4,
                              size_t g4_size, int black_is_1) {
    size_t offsets[6];
    size_t position = 0;
    char text[320];
    const char *content = "q 100 0 0 100 0 0 cm /Im0 Do Q\n";
    size_t content_size = strlen(content);
    position = append_text(out, position, "%PDF-1.7\n");
    offsets[1] = position;
    position = append_text(out, position,
                           "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\n"
                           "endobj\n");
    offsets[2] = position;
    position = append_text(out, position,
                           "2 0 obj\n<< /Type /Pages /Count 1 "
                           "/Kids [3 0 R] >>\nendobj\n");
    offsets[3] = position;
    snprintf(text, sizeof(text),
             "3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %u %u] "
             "/Resources << /XObject << /Im0 4 0 R >> >> "
             "/Contents 5 0 R >>\nendobj\n",
             width, height);
    position = append_text(out, position, text);
    offsets[4] = position;
    snprintf(text, sizeof(text),
             "4 0 obj\n<< /Type /XObject /Subtype /Image /Width %u "
             "/Height %u /BitsPerComponent 1 /ColorSpace /DeviceGray "
             "/Filter /CCITTFaxDecode /DecodeParms << /K -1 /Columns %u "
             "/Rows %u /BlackIs1 %s >> /Length %zu >>\nstream\n",
             width, height, width, height, black_is_1 ? "true" : "false",
             g4_size);
    position = append_text(out, position, text);
    memcpy(out + position, g4, g4_size);
    position += g4_size;
    position = append_text(out, position, "\nendstream\nendobj\n");
    offsets[5] = position;
    snprintf(text, sizeof(text), "5 0 obj\n<< /Length %zu >>\nstream\n",
             content_size);
    position = append_text(out, position, text);
    memcpy(out + position, content, content_size);
    position += content_size;
    position = append_text(out, position, "\nendstream\nendobj\n");
    {
        size_t xref = position;
        size_t object;
        position = append_text(out, position, "xref\n0 6\n0000000000 65535 f \n");
        for (object = 1; object <= 5; object++) {
            snprintf(text, sizeof(text), "%010zu 00000 n \n", offsets[object]);
            position = append_text(out, position, text);
        }
        snprintf(text, sizeof(text),
                 "trailer\n<< /Size 6 /Root 1 0 R >>\nstartxref\n%zu\n"
                 "%%%%EOF\n",
                 xref);
        position = append_text(out, position, text);
    }
    return position;
}

static void test_pdf_ccitt_roundtrip(void) {
    enum { W = 61, H = 17 };
    unsigned char bits[(61 + 7) / 8 * 17];
    unsigned char pixels[W * H];
    unsigned char g4[4096];
    size_t g4_size = 0;
    unsigned char *pdf;
    size_t pdf_size;
    QwSource source;
    QwArena *arena;
    QwPdfDocument *document = NULL;
    const QwPdfPage *page;
    QwPdfPageText text;
    uint32_t x;
    uint32_t y;
    memset(bits, 0, sizeof(bits));
    for (y = 0; y < H; y++) {
        for (x = 0; x < W; x++) {
            int black = ((x / 3u + y / 2u) % 5u) == 0u;
            if (black) {
                bits[(size_t)y * ((W + 7) / 8) + (x >> 3)] |=
                    (unsigned char)(0x80u >> (x & 7u));
                pixels[(size_t)y * W + x] = 0u;
            } else {
                pixels[(size_t)y * W + x] = 255u;
            }
        }
    }
    check(qwccitt_g4_encode(bits, sizeof(bits), W, H, g4, sizeof(g4),
                                 &g4_size) == QW_STATUS_OK,
          "fixture g4 encode");
    {
        unsigned char check_bits[sizeof(bits)];
        memset(check_bits, 0, sizeof(check_bits));
        check(qwccitt_g4_decode(g4, g4_size, W, H, check_bits,
                                     sizeof(check_bits)) == QW_STATUS_OK,
              "fixture g4 decodes");
        check(memcmp(bits, check_bits, sizeof(bits)) == 0,
              "fixture g4 round-trips");
    }
    pdf = (unsigned char *)malloc(200000);
    check(pdf != NULL, "pdf buffer");
    if (pdf == NULL) {
        return;
    }
    pdf_size = build_ccitt_pdf(pdf, W, H, g4, g4_size, 1);
    arena = qw_arena_create(4096);
    check(arena != NULL, "arena");
    if (arena != NULL) {
        check(qw_source_memory(pdf, pdf_size, &source) == QW_STATUS_OK,
              "pdf source");
        check(qw_pdf_open(&source, NULL, 0, NULL, arena, &document, NULL) ==
                  QW_STATUS_OK,
              "pdf opens");
        qw_source_close(&source);
        if (document != NULL) {
            page = qw_pdf_page(document, 0u);
            check(page != NULL, "pdf page");
            memset(&text, 0, sizeof(text));
            check(page != NULL &&
                      qw_pdf_extract_text(document, page, arena, &text,
                                          NULL) == QW_STATUS_OK,
                  "pdf text extraction");
            check(text.run_count == 1u && text.runs[0].is_image,
                  "pdf exposes one image run");
            if (text.run_count == 1u && text.runs[0].is_image) {
                check(text.runs[0].image_media_type != NULL &&
                          strcmp(text.runs[0].image_media_type, "image/png") ==
                              0,
                      "ccitt image becomes png");
                check(text.runs[0].image_data != NULL &&
                          text.runs[0].image_size > 8u,
                      "ccitt image has png bytes");
                if (text.runs[0].image_data != NULL) {
                    size_t position = 8u;
                    int decoded = 0;
                    while (position + 12u <= text.runs[0].image_size) {
                        uint32_t length =
                            read_be32(text.runs[0].image_data + position);
                        const unsigned char *type =
                            text.runs[0].image_data + position + 4u;
                        if (memcmp(type, "IDAT", 4u) == 0) {
                            unsigned char *raw = (unsigned char *)malloc(
                                ((size_t)W + 1u) * (size_t)H);
                            if (raw != NULL &&
                                qwdeflate_inflate_zlib(
                                    text.runs[0].image_data + position + 8u,
                                    length, raw,
                                    ((size_t)W + 1u) * (size_t)H) == QW_STATUS_OK) {
                                int rows_ok = 1;
                                for (y = 0; y < H; y++) {
                                    if (memcmp(raw + (size_t)y * (W + 1u) + 1u,
                                               pixels + (size_t)y * W,
                                               W) != 0) {
                                        rows_ok = 0;
                                        break;
                                    }
                                }
                                if (!rows_ok) {
                                    size_t probe;
                                    for (probe = 0;
                                         probe < ((size_t)W + 1u) * H;
                                         probe++) {
                                        size_t row = probe / (W + 1u);
                                        size_t column = probe % (W + 1u);
                                        unsigned got;
                                        unsigned want;
                                        if (column == 0u) {
                                            continue;
                                        }
                                        got = raw[probe];
                                        want = pixels[row * W + column - 1u];
                                        if (got != want) {
                                            fprintf(stderr,
                                                    "pdf_ccitt_test: mismatch "
                                                    "row=%zu col=%zu got=%u "
                                                    "want=%u\n",
                                                    row, column - 1u, got,
                                                    want);
                                            break;
                                        }
                                    }
                                }
                                check(rows_ok, "decoded pixels match input");
                                decoded = rows_ok;
                            }
                            free(raw);
                            if (decoded) {
                                break;
                            }
                        }
                        position += 12u + length;
                    }
                    check(decoded, "ccitt image payload decodes");
                }
            }
            qw_pdf_close(document);
        }
        qw_arena_destroy(arena);
    }
    free(pdf);
}

int main(void) {
    test_png_encoder();
    test_pdf_ccitt_roundtrip();
    if (failures != 0) {
        fprintf(stderr, "pdf_ccitt_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("pdf_ccitt_test: all checks passed\n");
    return 0;
}
