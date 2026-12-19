#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pdf_cff_glyph.h"

#ifndef QUIREWISE_CFF_MINIMAL
#define QUIREWISE_CFF_MINIMAL "tests/data/cff/minimal.cff"
#endif
#ifndef QUIREWISE_CFF_HVCURVE
#define QUIREWISE_CFF_HVCURVE "tests/data/cff/hvcurve.cff"
#endif
#ifndef QUIREWISE_CFF_CALLSUBR
#define QUIREWISE_CFF_CALLSUBR "tests/data/cff/callsubr.cff"
#endif

/* Extracts the CFF table from an OpenType/CFF font program. */
static uint8_t *cff_table(const uint8_t *font, size_t size, size_t *out_size)
{
    uint16_t table_count;
    uint16_t index;
    if (size < 12u || memcmp(font, "OTTO", 4u) != 0) {
        return NULL;
    }
    table_count = (uint16_t)((font[4] << 8) | font[5]);
    for (index = 0u; index < table_count; ++index) {
        size_t record = 12u + (size_t)index * 16u;
        uint32_t offset;
        uint32_t length;
        if (record + 16u > size) {
            return NULL;
        }
        if (memcmp(font + record, "CFF ", 4u) != 0) {
            continue;
        }
        offset = ((uint32_t)font[record + 8u] << 24) |
                 ((uint32_t)font[record + 9u] << 16) |
                 ((uint32_t)font[record + 10u] << 8) |
                 (uint32_t)font[record + 11u];
        length = ((uint32_t)font[record + 12u] << 24) |
                 ((uint32_t)font[record + 13u] << 16) |
                 ((uint32_t)font[record + 14u] << 8) |
                 (uint32_t)font[record + 15u];
        if ((size_t)offset > size || (size_t)length > size - offset) {
            return NULL;
        }
        *out_size = length;
        return (uint8_t *)(font + offset);
    }
    return NULL;
}

/* The minimal fixture is a two-glyph CFF whose glyph 1 is a 500x500 square
 * drawn with rmoveto/rlineto; the interpreter must reproduce it exactly. */
static int check_minimal_cff(const char *path)
{
    FILE *file;
    long size;
    uint8_t *data;
    QwPdfCffGlyph glyph;
    int ok = 1;

    file = fopen(path, "rb");
    if (file == NULL) {
        return 0;
    }
    fseek(file, 0, SEEK_END);
    size = ftell(file);
    fseek(file, 0, SEEK_SET);
    data = (uint8_t *)malloc((size_t)size);
    if (data == NULL || fread(data, 1, (size_t)size, file) != (size_t)size) {
        fclose(file);
        free(data);
        return 0;
    }
    fclose(file);
    if (qw_pdf_cff_glyph_count(data, (size_t)size) != 2u) {
        ok = 0;
    }
    if (ok && !qw_pdf_cff_glyph_outline(data, (size_t)size, 1u, &glyph)) {
        ok = 0;
    }
    if (ok) {
        /* The move point is the contour's first vertex, so the square yields
         * four points starting at the origin. */
        if (glyph.count != 4u || glyph.contour_count != 1u ||
            glyph.x[0] != 0.0f || glyph.y[0] != 0.0f ||
            glyph.x[1] != 500.0f || glyph.y[1] != 0.0f ||
            glyph.x[2] != 500.0f || glyph.y[2] != 500.0f ||
            glyph.x[3] != 0.0f || glyph.y[3] != 500.0f) {
            ok = 0;
        }
        qw_pdf_cff_glyph_free(&glyph);
    }
    free(data);
    return ok;
}

/* The hvcurve fixture draws one hvcurveto with four operands, whose endpoint
 * must be (2,2) in glyph units: this locks the alternate-curve operand
 * semantics. */
static int check_hvcurve(const char *path)
{
    FILE *file;
    long size;
    uint8_t *data;
    QwPdfCffGlyph glyph;
    int ok = 1;

    file = fopen(path, "rb");
    if (file == NULL) {
        return 0;
    }
    fseek(file, 0, SEEK_END);
    size = ftell(file);
    fseek(file, 0, SEEK_SET);
    data = (uint8_t *)malloc((size_t)size);
    if (data == NULL || fread(data, 1, (size_t)size, file) != (size_t)size) {
        fclose(file);
        free(data);
        return 0;
    }
    fclose(file);
    if (!qw_pdf_cff_glyph_outline(data, (size_t)size, 1u, &glyph)) {
        ok = 0;
    }
    if (ok) {
        if (glyph.count == 0u ||
            glyph.x[glyph.count - 1u] < 1.99f ||
            glyph.x[glyph.count - 1u] > 2.01f ||
            glyph.y[glyph.count - 1u] < 1.99f ||
            glyph.y[glyph.count - 1u] > 2.01f) {
            ok = 0;
        }
        qw_pdf_cff_glyph_free(&glyph);
    }
    free(data);
    return ok;
}

/* The callsubr fixture pushes 100 50 in the charstring and calls a subr that
 * performs rlineto: the shared operand stack must yield the point (100,50). */
static int check_callsubr(const char *path)
{
    FILE *file;
    long size;
    uint8_t *data;
    QwPdfCffGlyph glyph;
    int ok = 1;

    file = fopen(path, "rb");
    if (file == NULL) {
        return 0;
    }
    fseek(file, 0, SEEK_END);
    size = ftell(file);
    fseek(file, 0, SEEK_SET);
    data = (uint8_t *)malloc((size_t)size);
    if (data == NULL || fread(data, 1, (size_t)size, file) != (size_t)size) {
        fclose(file);
        free(data);
        return 0;
    }
    fclose(file);
    if (!qw_pdf_cff_glyph_outline(data, (size_t)size, 1u, &glyph)) {
        ok = 0;
    }
    if (ok) {
        if (glyph.count != 2u || glyph.x[0] != 0.0f || glyph.y[0] != 0.0f ||
            glyph.x[1] < 99.99f || glyph.x[1] > 100.01f ||
            glyph.y[1] < 49.99f || glyph.y[1] > 50.01f) {
            ok = 0;
        }
        qw_pdf_cff_glyph_free(&glyph);
    }
    free(data);
    return ok;
}

/* Default OpenType/CFF font for the optional sweep: an explicit argument,
 * then QUIREWISE_TEST_CFF_FONT, then the platform font directory derived
 * from SystemRoot/WINDIR instead of a hard-coded drive path. The sweep is
 * skipped when no font is available. */
static const char *default_cff_font_path(void)
{
    const char *override = getenv("QUIREWISE_TEST_CFF_FONT");
    static char path[512];
    const char *root;
    if (override != NULL && override[0] != '\0') {
        return override;
    }
    root = getenv("SystemRoot");
    if (root == NULL || root[0] == '\0') {
        root = getenv("WINDIR");
    }
    if (root == NULL || root[0] == '\0') {
        return NULL;
    }
    if (snprintf(path, sizeof(path), "%s\\Fonts\\ROGFonts-Regular_0.otf",
                 root) <= 0) {
        return NULL;
    }
    return path;
}

int main(int argc, char **argv)
{
    FILE *file;
    long size;
    uint8_t *data;
    const char *path = argc > 1 ? argv[1] : default_cff_font_path();
    uint8_t *cff;
    size_t cff_size = 0u;
    uint32_t glyph_count;
    uint32_t gid;
    size_t decoded = 0u;

    if (path == NULL) {
        printf("cff glyph: font not specified, skipped\n");
        return 0;
    }
    file = fopen(path, "rb");
    if (file == NULL) {
        printf("cff glyph: font not found, skipped\\n");
        return 0;
    }
    fseek(file, 0, SEEK_END);
    size = ftell(file);
    fseek(file, 0, SEEK_SET);
    data = (uint8_t *)malloc((size_t)size);
    if (data == NULL || fread(data, 1, (size_t)size, file) != (size_t)size) {
        fclose(file);
        free(data);
        return 1;
    }
    fclose(file);
    cff = cff_table(data, (size_t)size, &cff_size);
    if (cff == NULL) {
        printf("cff glyph: no CFF table, skipped\\n");
        free(data);
        return 0;
    }
    glyph_count = qw_pdf_cff_glyph_count(cff, cff_size);
    printf("cff glyph: %u glyphs\\n", glyph_count);
    for (gid = 0u; gid < glyph_count; ++gid) {
        QwPdfCffGlyph glyph;
        size_t index;
        if (!qw_pdf_cff_glyph_outline(cff, cff_size, gid, &glyph)) {
            continue;
        }
        for (index = 0u; index < glyph.count; ++index) {
            if (glyph.x[index] < -2000.0f || glyph.x[index] > 2000.0f ||
                glyph.y[index] < -2000.0f || glyph.y[index] > 2000.0f) {
                fputs("cff glyph: point outside the em box\\n", stderr);
                qw_pdf_cff_glyph_free(&glyph);
                free(data);
                return 1;
            }
        }
        if (glyph.count > 0u) {
            decoded++;
        }
        qw_pdf_cff_glyph_free(&glyph);
    }
    printf("cff glyph: %zu outlines decoded\\n", decoded);
    if (!check_hvcurve(argc > 3 ? argv[3] : QUIREWISE_CFF_HVCURVE)) {
        fputs("cff glyph: hvcurveto endpoint mismatch\n", stderr);
        free(data);
        return 1;
    }
    if (!check_callsubr(argc > 4 ? argv[4] : QUIREWISE_CFF_CALLSUBR)) {
        fputs("cff glyph: callsubr operand sharing mismatch\n", stderr);
        free(data);
        return 1;
    }
    if (!check_minimal_cff(argc > 2 ? argv[2] : QUIREWISE_CFF_MINIMAL)) {
        fputs("cff glyph: minimal square mismatch\n", stderr);
        free(data);
        return 1;
    }
    {
        uint32_t gid = 0u;
        if (!qw_pdf_cff_gid_for_name(cff, cff_size, "space", &gid)) {
            fputs("cff glyph: 'space' not found in the charset\n", stderr);
            free(data);
            return 1;
        }
        if (qw_pdf_cff_gid_for_name(cff, cff_size, "no-such-glyph-name",
                                    &gid)) {
            fputs("cff glyph: unknown name resolved\n", stderr);
            free(data);
            return 1;
        }
    }
    free(data);
    return decoded > 0u ? 0 : 1;
}
