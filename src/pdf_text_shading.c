/* PDF axial/radial shading rasterisation. */

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/png/png.h"
#include "quirewise/pdf/internal/pdf_internal.h"
#include "pdf_text_private.h"

/* Renders an axial (type 2) or radial (type 3) shading into a full-page RGB
 * image block. Clipping to the current path is not applied. */
QW_PDF_TEXT_LOCAL void qw_pdf_show_shading(QwPdfExtractor *extractor, const char *name) {
    QwPdfObj *resources = extractor->resources;
    QwPdfObj *shadings;
    QwPdfObj *shading;
    long long shading_type;
    QwPdfObj *coords;
    QwPdfObj *function;
    QwPdfObj *color_space;
    double x0 = 0.0;
    double y0 = 0.0;
    double x1 = 1.0;
    double y1 = 0.0;
    double r0 = 0.0;
    double r1 = 1.0;
    double page_width;
    double page_height;
    int color_kind = 0;
    int color_components = 0;
    size_t width;
    size_t height;
    uint8_t *rgb;
    QwPdfTextRun run;
    size_t pixel;

    if (extractor == NULL || extractor->images_only) {
        return; /* Shadings are vector painting, not source images. */
    }
    if (resources == NULL || name == NULL) {
        return;
    }
    shadings = qw_pdf_dict_get(extractor->document, resources, "Shading");
    if (shadings == NULL) {
        return;
    }
    shading = qw_pdf_dict_get(extractor->document, shadings, name);
    if (shading != NULL) {
        shading = qw_pdf_resolve(extractor->document, shading);
    }
    if (shading == NULL) {
        return;
    }
    shading_type = qw_pdf_obj_int(
        extractor->document,
        qw_pdf_dict_get(extractor->document, shading, "ShadingType"), 0);
    coords = qw_pdf_resolve(extractor->document,
                            qw_pdf_dict_get(extractor->document, shading,
                                            "Coords"));
    function = qw_pdf_resolve(extractor->document,
                              qw_pdf_dict_get(extractor->document, shading,
                                              "Function"));
    color_space = qw_pdf_resolve(
        extractor->document,
        qw_pdf_dict_get(extractor->document, shading, "ColorSpace"));
    if ((shading_type != 2 && shading_type != 3) || coords == NULL ||
        function == NULL || color_space == NULL) {
        return;
    }
    color_components = qw_pdf_color_space_info(extractor->document,
                                               color_space, &color_kind);
    if (color_components < 1 || color_components > 4) {
        return;
    }
    if (coords->kind == QW_PDF_ARRAY && coords->value.array.count >= 4u) {
        if (shading_type == 3 && coords->value.array.count >= 6u) {
            /* Radial: [x0 y0 r0 x1 y1 r1]. */
            x0 = qw_pdf_obj_number(
                extractor->document,
                qw_pdf_array_get(extractor->document, coords, 0), 0.0);
            y0 = qw_pdf_obj_number(
                extractor->document,
                qw_pdf_array_get(extractor->document, coords, 1), 0.0);
            r0 = qw_pdf_obj_number(
                extractor->document,
                qw_pdf_array_get(extractor->document, coords, 2), 0.0);
            r1 = qw_pdf_obj_number(
                extractor->document,
                qw_pdf_array_get(extractor->document, coords, 5), 1.0);
        } else {
            x0 = qw_pdf_obj_number(
                extractor->document,
                qw_pdf_array_get(extractor->document, coords, 0), 0.0);
            y0 = qw_pdf_obj_number(
                extractor->document,
                qw_pdf_array_get(extractor->document, coords, 1), 0.0);
            x1 = qw_pdf_obj_number(
                extractor->document,
                qw_pdf_array_get(extractor->document, coords, 2), 1.0);
            y1 = qw_pdf_obj_number(
                extractor->document,
                qw_pdf_array_get(extractor->document, coords, 3), 0.0);
        }
    }
    page_width = extractor->page->media_x1 - extractor->page->media_x0;
    page_height = extractor->page->media_y1 - extractor->page->media_y0;
    width = (size_t)page_width;
    height = (size_t)page_height;
    if (width == 0u || height == 0u || width > 8192u || height > 8192u) {
        return;
    }
    rgb = (uint8_t *)malloc(width * height * 3u);
    if (rgb == NULL) {
        return;
    }
    for (pixel = 0u; pixel < width * height; ++pixel) {
        size_t px = pixel % width;
        size_t py = pixel / width;
        double x = (double)px + (shading_type == 3 ? 0.5 : 0.0);
        double y = page_height -
                   ((double)py + (shading_type == 3 ? 0.5 : 0.0));
        double t = 0.0;
        double inputs[1];
        double outputs[4] = {0.0, 0.0, 0.0, 0.0};
        int produced;
        if (shading_type == 2) {
            double dx = x1 - x0;
            double dy = y1 - y0;
            double length_squared = dx * dx + dy * dy;
            if (length_squared > 0.0) {
                t = ((x - x0) * dx + (y - y0) * dy) / length_squared;
            }
        } else {
            double center_distance =
                sqrt((x - x0) * (x - x0) + (y - y0) * (y - y0));
            if (r1 > r0) {
                t = (center_distance - r0) / (r1 - r0);
            }
        }
        if (t < 0.0) t = 0.0;
        if (t > 1.0) t = 1.0;
        inputs[0] = t;
        produced = qw_pdf_function_eval(extractor->document, function, inputs,
                                        1u, outputs,
                                        (size_t)color_components);
        if (produced != color_components) {
            rgb[pixel * 3u] = rgb[pixel * 3u + 1u] = rgb[pixel * 3u + 2u] =
                (uint8_t)(t * 255.0 + 0.5);
            continue;
        }
        {
            int channel;
            for (channel = 0; channel < 3; ++channel) {
                double value = outputs[color_components == 1 ? 0 : channel];
                if (value < 0.0) value = 0.0;
                if (value > 1.0) value = 1.0;
                rgb[pixel * 3u + (size_t)channel] =
                    (uint8_t)(value * 255.0 + 0.5);
            }
        }
    }
    memset(&run, 0, sizeof(run));
    run.is_image = 1;
    run.bbox.x0 = 0.0;
    run.bbox.y0 = 0.0;
    run.bbox.x1 = page_width;
    run.bbox.y1 = page_height;
    run.image_width = (uint32_t)width;
    run.image_height = (uint32_t)height;
    {
        size_t bound = qwpng_rgb8_bound((uint32_t)width,
                                             (uint32_t)height);
        uint8_t *png = bound != 0u
            ? (uint8_t *)qw_arena_alloc(extractor->arena, bound, 1)
            : NULL;
        size_t png_size = 0u;
        if (png != NULL &&
            qwpng_encode_rgb8(rgb, (uint32_t)width, (uint32_t)height, png,
                                   bound, &png_size) == QW_STATUS_OK) {
            run.image_media_type = "image/png";
            run.image_data = png;
            run.image_size = png_size;
        }
    }
    free(rgb);
    if (run.image_data != NULL) {
        run.bbox.x1 = page_width;
        run.bbox.y1 = page_height;
        qw_pdf_push_run(extractor, &run);
    }
}
