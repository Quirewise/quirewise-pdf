#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pdf_glyph.h"

static void put16(uint8_t *bytes, size_t offset, unsigned value)
{
    bytes[offset] = (uint8_t)((value >> 8) & 0xFFu);
    bytes[offset + 1u] = (uint8_t)(value & 0xFFu);
}

static void put32(uint8_t *bytes, size_t offset, unsigned long value)
{
    bytes[offset] = (uint8_t)((value >> 24) & 0xFFu);
    bytes[offset + 1u] = (uint8_t)((value >> 16) & 0xFFu);
    bytes[offset + 2u] = (uint8_t)((value >> 8) & 0xFFu);
    bytes[offset + 3u] = (uint8_t)(value & 0xFFu);
}

/* Writes the sfnt header plus one cmap table; the caller fills the cmap
 * records and subtables that follow at offset 28. */
static void write_sfnt(uint8_t *bytes, const char *version, unsigned records,
                       unsigned cmap_length)
{
    memset(bytes, 0, 12u + 16u);
    memcpy(bytes, version, 4u);
    put16(bytes, 4u, 1u);
    memcpy(bytes + 12u, "cmap", 4u);
    put32(bytes, 16u, 0u);
    put32(bytes, 20u, 12u + 16u);
    put32(bytes, 24u, cmap_length);
    put16(bytes, 28u, 0u);
    put16(bytes, 30u, records);
}

/* A 'true'-tagged sfnt (Apple's legacy TrueType signature) whose only cmap is
 * the Macintosh (1,0) byte table, exactly like legacy subset fonts. */
static int test_mac_cmap_only(void)
{
    uint8_t font[12u + 16u + 12u + 262u];
    size_t code;

    write_sfnt(font, "true", 1u, 12u + 262u);
    put16(font, 32u, 1u);          /* record[0] platform = Macintosh */
    put16(font, 34u, 0u);          /* record[0] encoding = Roman */
    put32(font, 36u, 12u);         /* record[0] subtable offset */
    put16(font, 40u, 0u);          /* format 0 */
    put16(font, 42u, 262u);        /* length */
    put16(font, 44u, 0u);          /* language */
    for (code = 1u; code <= 11u; ++code) {
        font[46u + code] = (uint8_t)code;
    }
    for (code = 1u; code <= 11u; ++code) {
        if (qw_pdf_glyph_gid_for_code(font, sizeof(font), (uint32_t)code) !=
            (uint32_t)code) {
            fprintf(stderr, "glyph mapping: mac cmap code %zu unresolved\n",
                    code);
            return 1;
        }
    }
    if (qw_pdf_glyph_gid_for_code(font, sizeof(font), 0x41u) != 0u) {
        fputs("glyph mapping: unmapped code must stay 0\n", stderr);
        return 1;
    }
    return 0;
}

/* A font that carries both a Macintosh table and a Windows Unicode table: the
 * Unicode mapping has to win, the Macintosh one is only the fallback. */
static int test_unicode_preferred(void)
{
    uint8_t font[12u + 16u + 20u + 262u + 32u];
    size_t mac = 28u + 20u;
    size_t win = 28u + 20u + 262u;

    write_sfnt(font, "true", 2u, 20u + 262u + 32u);
    put16(font, 32u, 1u);          /* record[0] platform = Macintosh */
    put16(font, 34u, 0u);
    put32(font, 36u, 20u);
    put16(font, 40u, 3u);          /* record[1] platform = Windows */
    put16(font, 42u, 1u);          /* record[1] encoding = Unicode BMP */
    put32(font, 44u, 20u + 262u);
    /* Macintosh table maps 'A' to glyph 9, Windows table to glyph 7. */
    put16(font, mac, 0u);
    put16(font, mac + 2u, 262u);
    put16(font, mac + 4u, 0u);
    font[mac + 6u + 0x41u] = 9u;
    put16(font, win, 4u);          /* format 4 */
    put16(font, win + 2u, 32u);
    put16(font, win + 4u, 0u);
    put16(font, win + 6u, 4u);     /* segCountX2 = 2 segments */
    put16(font, win + 8u, 4u);
    put16(font, win + 10u, 1u);
    put16(font, win + 12u, 0u);
    put16(font, win + 14u, 0x41u);
    put16(font, win + 16u, 0xFFFFu);
    put16(font, win + 20u, 0x41u);
    put16(font, win + 22u, 0xFFFFu);
    put16(font, win + 24u, 0xFFC6u); /* 'A' -> glyph 7 */
    put16(font, win + 26u, 1u);
    put16(font, win + 28u, 0u);
    put16(font, win + 30u, 0u);
    if (qw_pdf_glyph_gid_for_code(font, sizeof(font), 0x41u) != 7u) {
        fputs("glyph mapping: unicode cmap must take precedence\n", stderr);
        return 1;
    }
    return 0;
}

/* Default font for the optional outline sweep: an explicit argument, then
 * QUIREWISE_TEST_FONT, then the platform font directory derived from the
 * SystemRoot/WINDIR environment instead of a hard-coded drive path. The
 * sweep is skipped when no font is available. */
static const char *default_font_path(void)
{
    const char *override = getenv("QUIREWISE_TEST_FONT");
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
    if (snprintf(path, sizeof(path), "%s\\Fonts\\arial.ttf", root) <= 0) {
        return NULL;
    }
    return path;
}

int main(int argc, char **argv)
{
    FILE *file;
    long size;
    uint8_t *data;
    const char *path = argc > 1 ? argv[1] : default_font_path();
    size_t gid;
    size_t checked = 0;

    if (test_mac_cmap_only() != 0 || test_unicode_preferred() != 0) {
        return 1;
    }

    if (path == NULL) {
        printf("glyph outline: font not specified, skipped\n");
        return 0;
    }
    file = fopen(path, "rb");
    if (file == NULL) {
        printf("glyph outline: font not found, skipped\n");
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
    for (gid = 33u; gid < 200u; ++gid) {
        QwPdfGlyphOutline outline;
        size_t index;
        int has_points;
        if (!qw_pdf_glyph_outline(data, (size_t)size, (uint32_t)gid,
                                  &outline)) {
            continue;
        }
        has_points = outline.count > 0u;
        for (index = 0u; index < outline.count; ++index) {
            if (outline.x[index] < -4096 || outline.x[index] > 4096 ||
                outline.y[index] < -4096 || outline.y[index] > 4096) {
                /* Coordinates must stay inside the em box for a sane font. */
                fputs("glyph outline: point outside the em box\n", stderr);
                qw_pdf_glyph_outline_free(&outline);
                free(data);
                return 1;
            }
        }
        qw_pdf_glyph_outline_free(&outline);
        if (has_points) {
            checked++;
        }
    }
    printf("glyph outline: %zu glyphs decoded\n", checked);
    free(data);
    return checked > 20u ? 0 : 1;
}
