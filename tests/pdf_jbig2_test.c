/* PDF JBIG2 image decoding test: a JBIG2 stream embedded in a PDF is decoded
 * back into a grayscale PNG payload by the reader. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/deflate/deflate.h"
#include "quirewise/jbig2/jbig2.h"
#include "quirewise/pdf/pdf.h"
#include "quirewise/pdf/internal/pdf_internal.h"

static int failures;

static void check(int condition, const char *message) {
    if (!condition) {
        failures++;
        fprintf(stderr, "pdf_jbig2_test: %s\n", message);
    }
}

static uint32_t read_be32(const unsigned char *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static size_t append_text(unsigned char *buffer, size_t position,
                          const char *text) {
    size_t length = strlen(text);
    memcpy(buffer + position, text, length);
    return position + length;
}

static size_t build_jbig2_pdf(unsigned char *out, unsigned width,
                              unsigned height, const unsigned char *jb2,
                              size_t jb2_size, int black_is_1) {
    size_t offsets[6];
    size_t position = 0;
    char text[360];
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
             "/Filter /JBIG2Decode /DecodeParms << /BlackIs1 %s >> "
             "/Length %zu >>\nstream\n",
             width, height, black_is_1 ? "true" : "false", jb2_size);
    position = append_text(out, position, text);
    memcpy(out + position, jb2, jb2_size);
    position += jb2_size;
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

static void test_pdf_jbig2_roundtrip(void) {
    enum { W = 67, H = 23 };
    unsigned char bits[((67 + 7) / 8) * 23];
    unsigned char pixels[W * H];
    unsigned char jb2[8192];
    size_t jb2_size = 0;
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
            int black = ((x / 2u + y / 3u) % 4u) == 0u || (x * y) % 37u == 0u;
            if (black) {
                bits[(size_t)y * ((W + 7) / 8) + (x >> 3)] |=
                    (unsigned char)(0x80u >> (x & 7u));
                pixels[(size_t)y * W + x] = 0u;
            } else {
                pixels[(size_t)y * W + x] = 255u;
            }
        }
    }
    check(qwjbig2_encode(bits, sizeof(bits), W, H, jb2, sizeof(jb2),
                              &jb2_size) == QW_STATUS_OK,
          "fixture jbig2 encode");
    check(jb2_size > 0u && jb2_size < sizeof(jb2), "fixture jbig2 size");
    {
        unsigned char check_bits[sizeof(bits)];
        memset(check_bits, 0, sizeof(check_bits));
        check(qwjbig2_decode(jb2, jb2_size, W, H, check_bits,
                                  sizeof(check_bits), NULL, NULL) == QW_STATUS_OK,
              "fixture jbig2 decodes");
        check(memcmp(bits, check_bits, sizeof(bits)) == 0,
              "fixture jbig2 round-trips");
    }
    pdf = (unsigned char *)malloc(200000);
    check(pdf != NULL, "pdf buffer");
    if (pdf == NULL) {
        return;
    }
    pdf_size = build_jbig2_pdf(pdf, W, H, jb2, jb2_size, 1);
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
                      "jbig2 image becomes png");
                check(text.runs[0].image_data != NULL &&
                          text.runs[0].image_size > 8u,
                      "jbig2 image has png bytes");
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
                    check(decoded, "jbig2 image payload decodes");
                }
            }
            qw_pdf_close(document);
        }
        qw_arena_destroy(arena);
    }
    free(pdf);
}

static unsigned char *read_all(const char *path, size_t *size) {
    FILE *file = fopen(path, "rb");
    unsigned char *data;
    long length;
    if (file == NULL) {
        return NULL;
    }
    fseek(file, 0, SEEK_END);
    length = ftell(file);
    fseek(file, 0, SEEK_SET);
    if (length <= 0) {
        fclose(file);
        return NULL;
    }
    data = (unsigned char *)malloc((size_t)length);
    if (data == NULL || fread(data, 1, (size_t)length, file) !=
                             (size_t)length) {
        free(data);
        fclose(file);
        return NULL;
    }
    fclose(file);
    *size = (size_t)length;
    return data;
}

/* Tests a PDF whose image stream is the small symbol-dictionary fixture:
 * page info + arithmetic symbol dictionary + text region. */
static void test_pdf_symbol_dictionary(void) {
    enum { W = 132, H = 14 };
    size_t jb2_size = 0u;
    size_t pbm_size = 0u;
    unsigned char *jb2 = read_all(QW_PDF_JBIG2_SYMBOL, &jb2_size);
    unsigned char *pbm = read_all(QW_PDF_JBIG2_SYMBOL_PBM, &pbm_size);
    const unsigned char *raster = NULL;
    size_t raster_size = 0u;
    size_t stride = (W + 7) / 8;
    unsigned char *pdf;
    size_t pdf_size;
    QwSource source;
    QwArena *arena;
    QwPdfDocument *document = NULL;
    check(jb2 != NULL && pbm != NULL, "symbol fixture readable");
    if (jb2 == NULL || pbm == NULL) {
        free(jb2);
        free(pbm);
        return;
    }
    {
        size_t cursor = 0;
        int newlines = 0;
        while (cursor < pbm_size && newlines < 2) {
            if (pbm[cursor] == '\n') {
                newlines++;
            }
            cursor++;
        }
        check(newlines == 2 && cursor + stride * H <= pbm_size,
              "symbol pbm header");
        raster = pbm + cursor;
    }
    pdf = (unsigned char *)malloc(200000);
    check(pdf != NULL, "symbol pdf buffer");
    if (pdf == NULL) {
        free(jb2);
        free(pbm);
        return;
    }
    pdf_size = build_jbig2_pdf(pdf, W, H, jb2, jb2_size, 1);
    arena = qw_arena_create(4096);
    check(arena != NULL, "symbol arena");
    if (arena != NULL) {
        QwPdfPageText text;
        const QwPdfPage *page;
        check(qw_source_memory(pdf, pdf_size, &source) == QW_STATUS_OK,
              "symbol pdf source");
        check(qw_pdf_open(&source, NULL, 0, NULL, arena, &document, NULL) ==
                  QW_STATUS_OK,
              "symbol pdf opens");
        qw_source_close(&source);
        if (document != NULL) {
            page = qw_pdf_page(document, 0u);
            memset(&text, 0, sizeof(text));
            check(page != NULL &&
                      qw_pdf_extract_text(document, page, arena, &text,
                                          NULL) == QW_STATUS_OK,
                  "symbol pdf text extraction");
            check(text.run_count == 1u && text.runs[0].is_image &&
                      text.runs[0].image_media_type != NULL &&
                      strcmp(text.runs[0].image_media_type, "image/png") == 0,
                  "symbol page decodes to png");
            if (text.run_count == 1u && text.runs[0].image_data != NULL) {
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
                                length, raw, ((size_t)W + 1u) * (size_t)H) ==
                                QW_STATUS_OK) {
                            int rows_ok = 1;
                            uint32_t y;
                            for (y = 0; y < H; y++) {
                                uint32_t x;
                                for (x = 0; x < W; x++) {
                                    int expected =
                                        (raster[(size_t)y * stride + x / 8u] >>
                                         (7u - (x & 7u))) &
                                        1;
                                    unsigned want = expected ? 0u : 255u;
                                    if (raw[(size_t)y * (W + 1u) + 1u + x] !=
                                        want) {
                                        rows_ok = 0;
                                        break;
                                    }
                                }
                                if (!rows_ok) {
                                    break;
                                }
                            }
                            check(rows_ok, "symbol page pixels match");
                            decoded = rows_ok;
                        }
                        free(raw);
                        if (decoded) {
                            break;
                        }
                    }
                    position += 12u + length;
                }
                check(decoded, "symbol page png decodes");
            }
            qw_pdf_close(document);
        }
        qw_arena_destroy(arena);
    }
    free(pdf);
    free(jb2);
    free(pbm);
}

/* A JBIG2 image without /BlackIs1 must still be drawn with 1 bits black.
 * This matches Ghostscript, MuPDF, PDFBox and PDF.js (all ignore BlackIs1 for
 * JBIG2Decode) and catches a polarity regression in the PNG conversion. */
static void test_pdf_jbig2_default_polarity(void) {
    enum { W = 399, H = 400 };
    size_t jb2_size = 0u;
    unsigned char *jb2 = read_all(QW_PDF_JBIG2_BENCH, &jb2_size);
    unsigned char *pdf;
    size_t pdf_size;
    QwSource source;
    QwArena *arena;
    QwPdfDocument *document = NULL;
    check(jb2 != NULL, "polarity fixture readable");
    if (jb2 == NULL) {
        return;
    }
    pdf = (unsigned char *)malloc(200000);
    check(pdf != NULL, "polarity pdf buffer");
    if (pdf != NULL) {
        pdf_size = build_jbig2_pdf(pdf, W, H, jb2, jb2_size, 0);
        arena = qw_arena_create(4096);
        check(arena != NULL, "polarity arena");
        if (arena != NULL) {
            QwPdfPageText text;
            const QwPdfPage *page;
            int status;
            memset(&source, 0, sizeof(source));
            check(qw_source_memory(pdf, pdf_size, &source) == QW_STATUS_OK,
                  "polarity pdf source");
            status = qw_pdf_open(&source, NULL, 0, NULL, arena, &document, NULL);
            qw_source_close(&source);
            if (status == QW_STATUS_OK) {
                page = qw_pdf_page(document, 0u);
                memset(&text, 0, sizeof(text));
                check(page != NULL &&
                          qw_pdf_extract_text(document, page, arena, &text,
                                              NULL) == QW_STATUS_OK,
                      "polarity text extraction");
                check(text.run_count == 1u && text.runs[0].is_image &&
                          text.runs[0].image_media_type != NULL &&
                          strcmp(text.runs[0].image_media_type,
                                 "image/png") == 0,
                      "polarity page decodes to png");
                if (text.run_count == 1u &&
                    text.runs[0].image_data != NULL) {
                    size_t position = 8u;
                    int checked = 0;
                    while (position + 12u <= text.runs[0].image_size &&
                           !checked) {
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
                                size_t black = 0u;
                                size_t y;
                                for (y = 0; y < H; y++) {
                                    size_t x;
                                    for (x = 0; x < W; x++) {
                                        if (raw[y * (W + 1u) + 1u + x] == 0u) {
                                            black++;
                                        }
                                    }
                                }
                                check(black == 10950u,
                                      "polarity default draws 1 bits black");
                                checked = 1;
                            }
                            free(raw);
                            if (checked) {
                                break;
                            }
                        }
                        position += 12u + length;
                    }
                    check(checked, "polarity png decodes");
                }
                qw_pdf_close(document);
            }
            qw_arena_destroy(arena);
        }
        free(pdf);
    }
    free(jb2);
}

int main(void) {
    test_pdf_jbig2_roundtrip();
    test_pdf_symbol_dictionary();
    test_pdf_jbig2_default_polarity();
    if (failures != 0) {
        fprintf(stderr, "pdf_jbig2_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("pdf_jbig2_test: all checks passed\n");
    return 0;
}
