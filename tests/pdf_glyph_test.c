#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pdf_glyph.h"

int main(int argc, char **argv)
{
    FILE *file;
    long size;
    uint8_t *data;
    const char *path = argc > 1 ? argv[1] : "C:/Windows/Fonts/arial.ttf";
    size_t gid;
    size_t checked = 0;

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
