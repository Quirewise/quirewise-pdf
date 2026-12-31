/* Deterministic CCITT stream helper for the PDF edit fixtures.
 *
 * Reads tests/tools/data/scan-lowbit-gray.orig.raw (160x120 8-bit Gray,
 * 19200 bytes), turns it into a packed bilevel ink bitmap (1 = black where
 * the gray sample is < 128) and encodes the same bitmap with the public
 * quirewise-ccitt package into Group 4, Group 3 one-dimensional and Group 3
 * two-dimensional streams.  The Python wrapper base64-encodes the emitted
 * files under tools/data/ccitt-stream-*.b64 and builds the PDFs.
 *
 * Manual build (prefix from a shared review/build prefix):
 *   gcc -I <prefix>/include tests/tools/ccitt_stream_tool.c \
 *       -L <prefix>/lib -lquirewise_ccitt -o <out>/ccitt_stream_tool.exe
 *   PATH=<prefix>/bin;... <out>/ccitt_stream_tool.exe <out-dir> <orig.raw>
 * Usage: ccitt_stream_tool <out-dir> <scan-lowbit-gray.orig.raw>
 */
#include "quirewise/ccitt/ccitt.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CCITT_W 160u
#define CCITT_H 120u

static int write_file(const char *dir, const char *name, const uint8_t *data,
                      size_t size)
{
    char path[1024];
    FILE *file;
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    file = fopen(path, "wb");
    if (file == NULL) return 0;
    if (size != 0u && fwrite(data, 1u, size, file) != size) {
        fclose(file);
        return 0;
    }
    fclose(file);
    return 1;
}

int main(int argc, char **argv)
{
    FILE *file;
    long length;
    uint8_t *gray;
    uint8_t *bits;
    uint8_t *out;
    size_t stride = qwccitt_row_bytes(CCITT_W);
    size_t bits_size = stride * CCITT_H;
    size_t bound, out_size;
    uint32_t x, y;
    int ok = 1;

    if (argc != 3) {
        fprintf(stderr, "usage: ccitt_stream_tool <out-dir> <orig.raw>\n");
        return 2;
    }
    file = fopen(argv[2], "rb");
    if (file == NULL) { fprintf(stderr, "cannot open %s\n", argv[2]); return 2; }
    if (fseek(file, 0L, SEEK_END) != 0) { fclose(file); return 2; }
    length = ftell(file);
    if (length != (long)(CCITT_W * CCITT_H) || fseek(file, 0L, SEEK_SET) != 0) {
        fclose(file);
        fprintf(stderr, "orig.raw must be 160x120 Gray8\n");
        return 2;
    }
    gray = (uint8_t *)malloc((size_t)length);
    bits = (uint8_t *)calloc(1u, bits_size);
    if (gray == NULL || bits == NULL) return 2;
    if (fread(gray, 1u, (size_t)length, file) != (size_t)length) {
        fclose(file);
        free(gray); free(bits);
        return 2;
    }
    fclose(file);
    for (y = 0u; y < CCITT_H; y++) {
        for (x = 0u; x < CCITT_W; x++) {
            /* ink bitmap: 1 = black (dark gray sample) */
            if (gray[(size_t)y * CCITT_W + x] < 128u) {
                bits[(size_t)y * stride + (x >> 3)] |=
                    (uint8_t)(0x80u >> (x & 7u));
            }
        }
    }
    free(gray);

    bound = qwccitt_g4_bound(CCITT_W, CCITT_H);
    out = (uint8_t *)malloc(bound);
    if (out == NULL) ok = 0;
    if (ok && (qwccitt_g4_encode(bits, bits_size, CCITT_W, CCITT_H, out,
                                 bound, &out_size) != QW_STATUS_OK ||
               !write_file(argv[1], "ccitt-g4.bin", out, out_size))) {
        ok = 0;
    }
    free(out);

    bound = qwccitt_g3_1d_bound(CCITT_W, CCITT_H);
    out = (uint8_t *)malloc(bound);
    if (out == NULL) ok = 0;
    if (ok && (qwccitt_g3_1d_encode(bits, bits_size, CCITT_W, CCITT_H, out,
                                    bound, &out_size) != QW_STATUS_OK ||
               !write_file(argv[1], "ccitt-g3-1d.bin", out, out_size))) {
        ok = 0;
    }
    free(out);

    bound = qwccitt_g3_2d_bound(CCITT_W, CCITT_H);
    out = (uint8_t *)malloc(bound);
    if (out == NULL) ok = 0;
    if (ok && (qwccitt_g3_2d_encode(bits, bits_size, CCITT_W, CCITT_H, out,
                                    bound, &out_size) != QW_STATUS_OK ||
               !write_file(argv[1], "ccitt-g3-2d.bin", out, out_size))) {
        ok = 0;
    }
    free(out);
    free(bits);
    if (!ok) {
        fprintf(stderr, "CCITT stream generation failed\n");
        return 1;
    }
    return 0;
}
