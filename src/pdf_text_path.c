/* PDF path geometry and rasterisation: coverage masks, fill/stroke painting,
 * tiling patterns and the shared polygon rasteriser. */

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/png/png.h"
#include "quirewise/pdf/internal/pdf_internal.h"
#include "pdf_text_private.h"

QW_PDF_TEXT_LOCAL void qw_pdf_path_reset(QwPdfPathState *path) {
    path->count = 0u;
    path->subpath_count = 0u;
    path->has_current = 0;
}

QW_PDF_TEXT_LOCAL void qw_pdf_path_begin(QwPdfPathState *path, double x, double y) {
    if (path->subpath_count >= 256u) {
        return;
    }
    path->subpath_start[path->subpath_count++] = path->count;
    if (path->count < 8192u) {
        path->points[path->count].x = x;
        path->points[path->count].y = y;
        path->count++;
    }
    path->has_current = 1;
    path->current_x = x;
    path->current_y = y;
}

QW_PDF_TEXT_LOCAL void qw_pdf_path_line(QwPdfPathState *path, double x, double y) {
    if (!path->has_current) {
        qw_pdf_path_begin(path, x, y);
        return;
    }
    if (path->count < 8192u) {
        path->points[path->count].x = x;
        path->points[path->count].y = y;
        path->count++;
    }
    path->current_x = x;
    path->current_y = y;
}

#define QW_PDF_SUPERSAMPLE 4

static void qw_pdf_segment_quad(double x0, double y0, double x1,
                               double y1, double half_width,
                               QwPdfPoint quad[4]) {
    double dx = x1 - x0;
    double dy = y1 - y0;
    double length = sqrt(dx * dx + dy * dy);
    double ux;
    double uy;
    double nx;
    double ny;
    if (length <= 0.0) {
        quad[0].x = quad[1].x = quad[2].x = quad[3].x = x0;
        quad[0].y = quad[1].y = quad[2].y = quad[3].y = y0;
        return;
    }
    ux = dx / length;
    uy = dy / length;
    nx = -uy * half_width;
    ny = ux * half_width;
    (void)ux;
    (void)uy;
    quad[0].x = x0 + nx;
    quad[0].y = y0 + ny;
    quad[1].x = x1 + nx;
    quad[1].y = y1 + ny;
    quad[2].x = x1 - nx;
    quad[2].y = y1 - ny;
    quad[3].x = x0 - nx;
    quad[3].y = y0 - ny;
}

/* Fills a supersampled coverage mask for one polygon set. */
static void qw_pdf_fill_subpath_mask(const QwPdfPoint *points, size_t start,
                                    size_t end, double y, double min_x,
                                    double max_x, size_t scaled_width,
                                    size_t scaled_height, uint8_t *mask,
                                    size_t row) {
    double crossings[512];
    int winding[512];
    size_t crossing_count = 0u;
    size_t vertex;
    size_t count;
    size_t edge;
    if (end < start + 3u) {
        return;
    }
    count = end - start;
    for (vertex = start; vertex < end; ++vertex) {
        size_t next = start + ((vertex - start + 1u) % count);
        double x0 = points[vertex].x;
        double y0 = points[vertex].y;
        double x1 = points[next].x;
        double y1 = points[next].y;
        if ((y0 <= y && y1 > y) || (y1 <= y && y0 > y)) {
            double t_line = (y - y0) / (y1 - y0);
            double x_cross = x0 + t_line * (x1 - x0);
            int direction = y1 > y0 ? 1 : -1;
            if (crossing_count < 512u) {
                crossings[crossing_count] = x_cross;
                winding[crossing_count] = direction;
                crossing_count++;
            }
        }
    }
    if (crossing_count < 2u) {
        return;
    }
    for (edge = 1u; edge < crossing_count; ++edge) {
        double key_x = crossings[edge];
        int key_w = winding[edge];
        size_t slot = edge;
        while (slot > 0u && crossings[slot - 1u] > key_x) {
            crossings[slot] = crossings[slot - 1u];
            winding[slot] = winding[slot - 1u];
            slot--;
        }
        crossings[slot] = key_x;
        winding[slot] = key_w;
    }
    for (edge = 0u; edge + 1u < crossing_count; edge += 2u) {
        double left = crossings[edge];
        double right = crossings[edge + 1u];
        size_t first;
        size_t last;
        size_t column;
        int wind = 0;
        size_t k;
        for (k = 0u; k <= edge; ++k) {
            wind += winding[k];
        }
        if (wind == 0) {
            continue;
        }
        if (left < min_x) left = min_x;
        if (right > max_x) right = max_x;
        if (right <= left) continue;
        first = (size_t)((left - min_x) * QW_PDF_SUPERSAMPLE);
        last = (size_t)((right - min_x) * QW_PDF_SUPERSAMPLE + 0.999);
        if (last > scaled_width) last = scaled_width;
        for (column = first; column < last; ++column) {
            mask[row * scaled_width + column] = 255u;
        }
    }
    (void)scaled_height;
}

static void qw_pdf_build_mask(const QwPdfPoint *points,
                              const size_t *subpath_start,
                              size_t subpath_count, size_t total,
                              int even_odd, double min_x, double min_y,
                              double max_x, double max_y,
                              size_t scaled_width, size_t scaled_height,
                              uint8_t *mask, int union_mode) {
    size_t row;
    (void)min_y;
    for (row = 0u; row < scaled_height; ++row) {
        double y = max_y - ((double)row + 0.5) / (double)QW_PDF_SUPERSAMPLE;
        double crossings[512];
        int winding[512];
        size_t crossing_count = 0u;
        size_t subpath;
        size_t edge;
        if (union_mode) {
            for (subpath = 0u; subpath < subpath_count; ++subpath) {
                size_t ustart = subpath_start[subpath];
                size_t uend = (subpath + 1u < subpath_count)
                                  ? subpath_start[subpath + 1u]
                                  : total;
                qw_pdf_fill_subpath_mask(points, ustart, uend, y, min_x,
                                         max_x, scaled_width, scaled_height,
                                         mask, row);
            }
            continue;
        }
        for (subpath = 0u; subpath < subpath_count; ++subpath) {
            size_t start = subpath_start[subpath];
            size_t end = (subpath + 1u < subpath_count)
                             ? subpath_start[subpath + 1u]
                             : total;
            size_t vertex;
            size_t count;
            if (end < start + 3u) {
                continue;
            }
            count = end - start;
            for (vertex = start; vertex < end; ++vertex) {
                size_t next = start + ((vertex - start + 1u) % count);
                double x0 = points[vertex].x;
                double y0 = points[vertex].y;
                double x1 = points[next].x;
                double y1 = points[next].y;
                if ((y0 <= y && y1 > y) || (y1 <= y && y0 > y)) {
                    double t_line = (y - y0) / (y1 - y0);
                    double x_cross = x0 + t_line * (x1 - x0);
                    int direction = y1 > y0 ? 1 : -1;
                    if (crossing_count < 512u) {
                        crossings[crossing_count] = x_cross;
                        winding[crossing_count] = direction;
                        crossing_count++;
                    }
                }
            }
        }
        if (crossing_count < 2u) {
            continue;
        }
        for (edge = 1u; edge < crossing_count; ++edge) {
            double key_x = crossings[edge];
            int key_w = winding[edge];
            size_t slot = edge;
            while (slot > 0u && crossings[slot - 1u] > key_x) {
                crossings[slot] = crossings[slot - 1u];
                winding[slot] = winding[slot - 1u];
                slot--;
            }
            crossings[slot] = key_x;
            winding[slot] = key_w;
        }
        for (edge = 0u; edge + 1u < crossing_count; edge += 2u) {
            double left = crossings[edge];
            double right = crossings[edge + 1u];
            int inside = 1;
            size_t first;
            size_t last;
            size_t column;
            if (!even_odd) {
                int wind = 0;
                size_t k;
                for (k = 0u; k <= edge; ++k) {
                    wind += winding[k];
                }
                inside = wind != 0;
            }
            if (!inside) {
                continue;
            }
            if (left < min_x) left = min_x;
            if (right > max_x) right = max_x;
            if (right <= left) continue;
            first = (size_t)((left - min_x) * QW_PDF_SUPERSAMPLE);
            last = (size_t)((right - min_x) * QW_PDF_SUPERSAMPLE + 0.999);
            if (last > scaled_width) last = scaled_width;
            for (column = first; column < last; ++column) {
                mask[row * scaled_width + column] = 255u;
            }
        }
    }
}

/* Averages a supersampled mask down to per-pixel coverage. */
static void qw_pdf_downsample(const uint8_t *mask, size_t scaled_width,
                              size_t width, size_t height,
                              uint8_t *coverage) {
    size_t row;
    for (row = 0u; row < height; ++row) {
        size_t column;
        for (column = 0u; column < width; ++column) {
            size_t scaled_y = row * QW_PDF_SUPERSAMPLE;
            size_t scaled_x = column * QW_PDF_SUPERSAMPLE;
            unsigned sum = 0u;
            size_t sy;
            size_t sx;
            for (sy = 0u; sy < QW_PDF_SUPERSAMPLE; ++sy) {
                for (sx = 0u; sx < QW_PDF_SUPERSAMPLE; ++sx) {
                    sum += mask[(scaled_y + sy) * scaled_width + scaled_x + sx];
                }
            }
            coverage[row * width + column] =
                (uint8_t)(sum / (QW_PDF_SUPERSAMPLE * QW_PDF_SUPERSAMPLE));
        }
    }
}

/* Rasterises polygon sets into one image block. The optional fill mask is
 * composited first, then the stroke mask, both with 4x supersampling. */
QW_PDF_TEXT_LOCAL void qw_pdf_paint_shape2(QwPdfExtractor *extractor,
                                const QwPdfPoint *fill_points,
                                const size_t *fill_start,
                                size_t fill_subpaths, size_t fill_total,
                                int even_odd, int have_fill,
                                const QwPdfPoint *stroke_points,
                                const size_t *stroke_start,
                                size_t stroke_subpaths, size_t stroke_total,
                                uint32_t fill_colour,
                                uint32_t stroke_colour, double min_x,
                                double min_y, double max_x, double max_y) {
    size_t width;
    size_t height;
    size_t scaled_width;
    size_t scaled_height;
    uint8_t *fill_mask = NULL;
    uint8_t *stroke_mask = NULL;
    uint8_t *fill_cov = NULL;
    uint8_t *stroke_cov = NULL;
    uint8_t *rgb;
    QwPdfTextRun run;
    size_t pixel;

    if (extractor == NULL || extractor->images_only) {
        return; /* Fidelity Form projection collects source images only. */
    }
    {
        double page_width =
            extractor->page->media_x1 - extractor->page->media_x0;
        double page_height =
            extractor->page->media_y1 - extractor->page->media_y0;
        if (min_x < 0.0) min_x = 0.0;
        if (min_y < 0.0) min_y = 0.0;
        if (max_x > page_width) max_x = page_width;
        if (max_y > page_height) max_y = page_height;
        if (extractor->state.has_clip) {
            if (min_x < extractor->state.clip_x0) {
                min_x = extractor->state.clip_x0;
            }
            if (min_y < extractor->state.clip_y0) {
                min_y = extractor->state.clip_y0;
            }
            if (max_x > extractor->state.clip_x1) {
                max_x = extractor->state.clip_x1;
            }
            if (max_y > extractor->state.clip_y1) {
                max_y = extractor->state.clip_y1;
            }
        }
        if (max_x <= min_x || max_y <= min_y) {
            return;
        }
    }
    min_x = floor(min_x);
    min_y = floor(min_y);
    max_x = ceil(max_x);
    max_y = ceil(max_y);
    width = (size_t)(max_x - min_x);
    height = (size_t)(max_y - min_y);
    if (width == 0u || height == 0u || width > 2048u || height > 2048u) {
        return;
    }
    scaled_width = width * QW_PDF_SUPERSAMPLE;
    scaled_height = height * QW_PDF_SUPERSAMPLE;
    rgb = (uint8_t *)malloc(width * height * 3u);
    fill_cov = (uint8_t *)calloc(width * height, 1u);
    stroke_cov = (uint8_t *)calloc(width * height, 1u);
    if (rgb == NULL || fill_cov == NULL || stroke_cov == NULL) {
        free(rgb);
        free(fill_cov);
        free(stroke_cov);
        return;
    }
    if (have_fill) {
        fill_mask = (uint8_t *)calloc(scaled_width * scaled_height, 1u);
        if (fill_mask == NULL) {
            free(rgb);
            free(fill_cov);
            free(stroke_cov);
            return;
        }
        qw_pdf_build_mask(fill_points, fill_start, fill_subpaths, fill_total,
                          even_odd, min_x, min_y, max_x, max_y, scaled_width,
                          scaled_height, fill_mask, 0);
        qw_pdf_downsample(fill_mask, scaled_width, width, height, fill_cov);
        free(fill_mask);
    }
    if (stroke_total >= 3u) {
        stroke_mask = (uint8_t *)calloc(scaled_width * scaled_height, 1u);
        if (stroke_mask == NULL) {
            free(rgb);
            free(fill_cov);
            free(stroke_cov);
            return;
        }
        qw_pdf_build_mask(stroke_points, stroke_start, stroke_subpaths,
                          stroke_total, 0, min_x, min_y, max_x, max_y,
                          scaled_width, scaled_height, stroke_mask, 1);
        qw_pdf_downsample(stroke_mask, scaled_width, width, height,
                          stroke_cov);
        free(stroke_mask);
    }
    for (pixel = 0u; pixel < width * height; ++pixel) {
        unsigned fill_alpha = fill_cov[pixel];
        uint8_t *target = rgb + pixel * 3u;
        unsigned channel;
        for (channel = 0u; channel < 3u; ++channel) {
            double base = 255.0;
            double fill_value =
                (double)((fill_colour >> (16u - channel * 8u)) & 0xFFu);
            if (extractor->state.pattern_tiles != NULL &&
                extractor->state.pattern_width > 0u &&
                extractor->state.pattern_height > 0u) {
                long tw = (long)extractor->state.pattern_width;
                long th = (long)extractor->state.pattern_height;
                long px = (long)(min_x + (double)(pixel % width));
                long py = (long)(max_y - 1.0 - (double)(pixel / width));
                long tx = px % tw;
                long ty = py % th;
                if (tx < 0) {
                    tx += tw;
                }
                if (ty < 0) {
                    ty += th;
                }
                /* The tile is stored top-down while device y grows upwards. */
                ty = th - 1 - ty;
                fill_value = (double)extractor->state.pattern_tiles[
                    ((size_t)ty * (size_t)tw + (size_t)tx) * 3u + channel];
            }
            double stroke_value =
                (double)((stroke_colour >> (16u - channel * 8u)) & 0xFFu);
            double fill_alpha_f = (double)fill_alpha / 255.0;
            double stroke_alpha_f = (double)stroke_cov[pixel] / 255.0;
            double value = base * (1.0 - fill_alpha_f) +
                           fill_value * fill_alpha_f;
            value = value * (1.0 - stroke_alpha_f) +
                    stroke_value * stroke_alpha_f;
            target[channel] = (uint8_t)(value + 0.5);
        }
    }
    free(fill_cov);
    free(stroke_cov);
    memset(&run, 0, sizeof(run));
    run.is_image = 1;
    run.bbox.x0 = min_x;
    run.bbox.y0 = min_y;
    run.bbox.x1 = min_x + (double)width;
    run.bbox.y1 = min_y + (double)height;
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
        qw_pdf_push_run(extractor, &run);
    }
}

/* Rasterises the current path with the current fill colour. */
QW_PDF_TEXT_LOCAL void qw_pdf_load_pattern_tile(QwPdfExtractor *extractor,
                                     const char *name);
/* Renders a tiling pattern's content into one RGB tile by extracting the
 * pattern page and compositing its image runs (the painter emits one run per
 * fill, so the tile must merge them). */
QW_PDF_TEXT_LOCAL void qw_pdf_load_pattern_tile(QwPdfExtractor *extractor,
                                     const char *name) {
    QwPdfDocument *document = extractor->document;
    QwPdfObj *patterns;
    QwPdfObj *pattern;
    QwPdfObj *bbox;
    QwBuffer stream_data;
    QwError error;
    double width;
    double height;
    QwPdfPage pattern_page;
    QwPdfPageText text;
    uint8_t *tile;
    uint32_t tile_width;
    uint32_t tile_height;
    size_t run_index;
    int painted = 0;

    extractor->state.pattern_tiles = NULL;
    extractor->state.pattern_count = 0;
    if (extractor->images_only) {
        return; /* Patterns are vector painting, not source images. */
    }
    if (name == NULL || extractor->resources == NULL) {
        return;
    }
    patterns = qw_pdf_resolve(
        document, qw_pdf_dict_get(document, extractor->resources, "Pattern"));
    if (patterns == NULL) {
        return;
    }
    pattern = qw_pdf_resolve(document,
                             qw_pdf_dict_get(document, patterns, name));
    if (pattern == NULL || pattern->kind != QW_PDF_STREAM) {
        return;
    }
    if (qw_pdf_obj_number(document,
                          qw_pdf_dict_get(document, pattern, "PatternType"),
                          0.0) != 1.0) {
        return;
    }
    bbox = qw_pdf_dict_get(document, pattern, "BBox");
    if (bbox == NULL || bbox->kind != QW_PDF_ARRAY ||
        bbox->value.array.count < 4u) {
        return;
    }
    width = qw_pdf_obj_number(document, qw_pdf_array_get(document, bbox, 2),
                              0.0) -
            qw_pdf_obj_number(document, qw_pdf_array_get(document, bbox, 0),
                              0.0);
    height = qw_pdf_obj_number(document, qw_pdf_array_get(document, bbox, 3),
                               0.0) -
             qw_pdf_obj_number(document, qw_pdf_array_get(document, bbox, 1),
                               0.0);
    if (width < 1.0) width = 1.0;
    if (height < 1.0) height = 1.0;
    if (width > 512.0) width = 512.0;
    if (height > 512.0) height = 512.0;
    tile_width = (uint32_t)width;
    tile_height = (uint32_t)height;
    tile = (uint8_t *)qw_arena_alloc(extractor->arena,
                                     (size_t)tile_width * tile_height * 3u, 1);
    if (tile == NULL) {
        return;
    }
    memset(tile, 255, (size_t)tile_width * tile_height * 3u);
    qw_buffer_init(&stream_data);
    qw_error_clear(&error);
    if (qw_pdf_stream_decode(document, pattern, &stream_data, &error) !=
            QW_STATUS_OK ||
        stream_data.size == 0u) {
        qw_buffer_free(&stream_data);
        return;
    }
    memset(&pattern_page, 0, sizeof(pattern_page));
    pattern_page.media_x1 = width;
    pattern_page.media_y1 = height;
    pattern_page.content = stream_data;
    memset(&text, 0, sizeof(text));
    if (qw_pdf_extract_text(document, &pattern_page, extractor->arena, &text,
                            NULL) == QW_STATUS_OK) {
        for (run_index = 0u; run_index < text.run_count; ++run_index) {
            const QwPdfTextRun *run = &text.runs[run_index];
            uint8_t *pixels = NULL;
            uint32_t pixel_width = 0u;
            uint32_t pixel_height = 0u;
            uint32_t x;
            uint32_t y;
            if (!run->is_image || run->image_data == NULL ||
                run->image_media_type == NULL ||
                strcmp(run->image_media_type, "image/png") != 0) {
                continue;
            }
            if (qwpng_decode_rgb8(run->image_data, run->image_size,
                                        &pixels, &pixel_width, &pixel_height) != QW_STATUS_OK) {
                continue;
            }
            for (y = 0u; y < pixel_height && y < tile_height; ++y) {
                for (x = 0u; x < pixel_width && x < tile_width; ++x) {
                    size_t target =
                        ((size_t)y * tile_width + x) * 3u;
                    size_t source = ((size_t)y * pixel_width + x) * 3u;
                    tile[target] = pixels[source];
                    tile[target + 1u] = pixels[source + 1u];
                    tile[target + 2u] = pixels[source + 2u];
                }
            }
            painted = 1;
            qwpng_free(pixels);
        }
    }
    qw_buffer_free(&stream_data);
    if (painted) {
        extractor->state.pattern_tiles = tile;
        extractor->state.pattern_width = tile_width;
        extractor->state.pattern_height = tile_height;
        extractor->state.pattern_count = 1;
    }
}

QW_PDF_TEXT_LOCAL void qw_pdf_fill_path(QwPdfExtractor *extractor, int even_odd) {
    QwPdfPathState *path = &extractor->path;
    QwPdfPoint points[8192];
    size_t total = path->count;
    size_t index;
    double min_x = 0.0;
    double min_y = 0.0;
    double max_x = 0.0;
    double max_y = 0.0;

    if (total < 3u || path->subpath_count == 0u) {
        qw_pdf_path_reset(path);
        return;
    }
    for (index = 0u; index < total; ++index) {
        QwPdfPoint mapped =
            qw_pdf_apply(&extractor->state.ctm, path->points[index].x,
                         path->points[index].y);
        points[index] = mapped;
        if (index == 0u) {
            min_x = max_x = mapped.x;
            min_y = max_y = mapped.y;
        } else {
            if (mapped.x < min_x) min_x = mapped.x;
            if (mapped.x > max_x) max_x = mapped.x;
            if (mapped.y < min_y) min_y = mapped.y;
            if (mapped.y > max_y) max_y = mapped.y;
        }
    }
    qw_pdf_paint_shape2(extractor, points, path->subpath_start,
                        path->subpath_count, total, even_odd, 1, NULL, NULL,
                        0u, 0u, qw_pdf_rgb_color(&extractor->state), 0u, min_x,
                        min_y, max_x, max_y);
    qw_pdf_path_reset(path);
}

/* Appends a flattened cubic Bezier (16 segments) to the current path. */
QW_PDF_TEXT_LOCAL void qw_pdf_path_cubic(QwPdfPathState *path, double x1, double y1,
                              double x2, double y2, double x3, double y3) {
    enum { SEGMENTS = 16 };
    double start_x = path->current_x;
    double start_y = path->current_y;
    int step;
    if (!path->has_current) {
        return;
    }
    for (step = 1; step <= SEGMENTS; ++step) {
        double t = (double)step / (double)SEGMENTS;
        double u = 1.0 - t;
        double x = u * u * u * start_x + 3.0 * u * u * t * x1 +
                   3.0 * u * t * t * x2 + t * t * t * x3;
        double y = u * u * u * start_y + 3.0 * u * u * t * y1 +
                   3.0 * u * t * t * y2 + t * t * t * y3;
        qw_pdf_path_line(path, x, y);
    }
}

/* Emits the quads for one subpath, honouring the dash pattern when set.
 * Dash state (index/remaining) is carried across segments by the caller. */
static void qw_pdf_emit_stroke_quads(const QwPdfPoint *points, size_t start,
                                     size_t end, double half_width,
                                     int dash_count, const double *dash,
                                     int *dash_index, double *dash_remain,
                                     int *dash_on, QwPdfPoint *segments,
                                     size_t *segment_start,
                                     size_t *segment_count,
                                     size_t *point_count) {
    size_t vertex;
    for (vertex = start; vertex + 1u < end; ++vertex) {
        double x0 = points[vertex].x;
        double y0 = points[vertex].y;
        double x1 = points[vertex + 1u].x;
        double y1 = points[vertex + 1u].y;
        double dx = x1 - x0;
        double dy = y1 - y0;
        double length = sqrt(dx * dx + dy * dy);
        double position = 0.0;
        if (length <= 0.0) {
            continue;
        }
        if (dash_count <= 0) {
            QwPdfPoint quad[4];
            if (*point_count + 4u > 8192u || *segment_count >= 256u) {
                return;
            }
            qw_pdf_segment_quad(x0, y0, x1, y1, half_width, quad);
            segment_start[(*segment_count)++] = *point_count;
            segments[(*point_count)++] = quad[0];
            segments[(*point_count)++] = quad[1];
            segments[(*point_count)++] = quad[2];
            segments[(*point_count)++] = quad[3];
            continue;
        }
        while (position < length - 1e-9) {
            double step = length - position;
            if (step > *dash_remain) {
                step = *dash_remain;
            }
            if (*dash_on) {
                double xa = x0 + dx * (position / length);
                double ya = y0 + dy * (position / length);
                double xb = x0 + dx * ((position + step) / length);
                double yb = y0 + dy * ((position + step) / length);
                QwPdfPoint quad[4];
                if (*point_count + 4u > 8192u || *segment_count >= 256u) {
                    return;
                }
                qw_pdf_segment_quad(xa, ya, xb, yb, half_width, quad);
                segment_start[(*segment_count)++] = *point_count;
                segments[(*point_count)++] = quad[0];
                segments[(*point_count)++] = quad[1];
                segments[(*point_count)++] = quad[2];
                segments[(*point_count)++] = quad[3];
            }
            position += step;
            *dash_remain -= step;
            if (*dash_remain <= 1e-9) {
                *dash_index = (*dash_index + 1) % dash_count;
                *dash_on = !*dash_on;
                *dash_remain = dash[*dash_index];
                if (*dash_remain <= 0.0) {
                    *dash_remain = 1e-9;
                }
            }
        }
    }
}

/* Rasterises the current path as stroked segments (thick quads). Joins are
 * approximated by overlapping segment quads; curves are not interpolated. */
QW_PDF_TEXT_LOCAL void qw_pdf_stroke_path(QwPdfExtractor *extractor) {
    QwPdfPathState *path = &extractor->path;
    QwPdfPoint points[8192];
    QwPdfPoint segments[8192];
    size_t segment_start[256];
    size_t segment_count = 0u;
    size_t total = path->count;
    double half_width;
    double min_x = 0.0;
    double min_y = 0.0;
    double max_x = 0.0;
    double max_y = 0.0;
    size_t index;
    size_t subpath;
    size_t point_count = 0u;

    if (total < 2u || path->subpath_count == 0u) {
        qw_pdf_path_reset(path);
        return;
    }
    half_width = extractor->state.line_width > 0.0
                     ? extractor->state.line_width * 0.5
                     : 0.5;
    for (index = 0u; index < total; ++index) {
        points[index] = qw_pdf_apply(&extractor->state.ctm,
                                     path->points[index].x,
                                     path->points[index].y);
    }
    min_x = max_x = points[0].x;
    min_y = max_y = points[0].y;
    for (index = 0u; index < total; ++index) {
        if (points[index].x < min_x) min_x = points[index].x;
        if (points[index].x > max_x) max_x = points[index].x;
        if (points[index].y < min_y) min_y = points[index].y;
        if (points[index].y > max_y) max_y = points[index].y;
    }
    min_x -= half_width + 1.0;
    min_y -= half_width + 1.0;
    max_x += half_width + 1.0;
    max_y += half_width + 1.0;
    {
        int dash_index = 0;
        int dash_on = 1;
        double dash_remain = 0.0;
        double phase = extractor->state.dash_phase;
        int dash_count = extractor->state.dash_count;
        if (dash_count > 0) {
            dash_remain = extractor->state.dash[0];
            while (phase > 0.0 && dash_remain > 0.0) {
                double step = phase < dash_remain ? phase : dash_remain;
                phase -= step;
                dash_remain -= step;
                if (dash_remain <= 1e-9) {
                    dash_index = (dash_index + 1) % dash_count;
                    dash_on = !dash_on;
                    dash_remain = extractor->state.dash[dash_index];
                }
            }
        }
        for (subpath = 0u; subpath < path->subpath_count; ++subpath) {
            size_t start_edge = path->subpath_start[subpath];
            size_t end_edge = (subpath + 1u < path->subpath_count)
                                  ? path->subpath_start[subpath + 1u]
                                  : total;
            qw_pdf_emit_stroke_quads(points, start_edge, end_edge, half_width,
                                     dash_count, extractor->state.dash,
                                     &dash_index, &dash_remain, &dash_on,
                                     segments, segment_start, &segment_count,
                                     &point_count);
        }
    }
    if (segment_count == 0u) {
        qw_pdf_path_reset(path);
        return;
    }
    qw_pdf_paint_shape2(extractor, NULL, NULL, 0u, 0u, 0, 0, segments,
                        segment_start, segment_count, point_count, 0u,
                        qw_pdf_rgb_stroke_color(&extractor->state), min_x,
                        min_y, max_x, max_y);
    qw_pdf_path_reset(path);
}

/* Paints the current path with both the fill and the stroke colour in a single
 * image block (the `B`/`b` operators). */
QW_PDF_TEXT_LOCAL void qw_pdf_fill_and_stroke(QwPdfExtractor *extractor, int even_odd) {
    QwPdfPathState *path = &extractor->path;
    QwPdfPoint points[8192];
    QwPdfPoint segments[8192];
    size_t segment_start[256];
    size_t segment_count = 0u;
    size_t total = path->count;
    double half_width;
    double min_x = 0.0;
    double min_y = 0.0;
    double max_x = 0.0;
    double max_y = 0.0;
    size_t index;
    size_t subpath;
    size_t point_count = 0u;

    if (total < 3u || path->subpath_count == 0u) {
        qw_pdf_path_reset(path);
        return;
    }
    half_width = extractor->state.line_width > 0.0
                     ? extractor->state.line_width * 0.5
                     : 0.5;
    for (index = 0u; index < total; ++index) {
        points[index] = qw_pdf_apply(&extractor->state.ctm,
                                     path->points[index].x,
                                     path->points[index].y);
    }
    min_x = max_x = points[0].x;
    min_y = max_y = points[0].y;
    for (index = 0u; index < total; ++index) {
        if (points[index].x < min_x) min_x = points[index].x;
        if (points[index].x > max_x) max_x = points[index].x;
        if (points[index].y < min_y) min_y = points[index].y;
        if (points[index].y > max_y) max_y = points[index].y;
    }
    if (min_x > extractor->page->media_x1 || max_x < extractor->page->media_x0 ||
        min_y > extractor->page->media_y1 || max_y < extractor->page->media_y0) {
        qw_pdf_path_reset(path);
        return;
    }
    min_x -= half_width + 1.0;
    min_y -= half_width + 1.0;
    max_x += half_width + 1.0;
    max_y += half_width + 1.0;
    for (subpath = 0u; subpath < path->subpath_count; ++subpath) {
        size_t start_edge = path->subpath_start[subpath];
        size_t end_edge = (subpath + 1u < path->subpath_count)
                              ? path->subpath_start[subpath + 1u]
                              : total;
        size_t vertex;
        for (vertex = start_edge; vertex + 1u < end_edge; ++vertex) {
            double x0 = points[vertex].x;
            double y0 = points[vertex].y;
            double x1 = points[vertex + 1u].x;
            double y1 = points[vertex + 1u].y;
            double dx = x1 - x0;
            double dy = y1 - y0;
            double length = sqrt(dx * dx + dy * dy);
            if (length <= 0.0) {
                continue;
            }
            QwPdfPoint quad[4];
            if (point_count + 4u > 8192u || segment_count >= 256u) {
                break;
            }
            qw_pdf_segment_quad(x0, y0, x1, y1, half_width, quad);
            segment_start[segment_count++] = point_count;
            segments[point_count++] = quad[0];
            segments[point_count++] = quad[1];
            segments[point_count++] = quad[2];
            segments[point_count++] = quad[3];
            if ((vertex > start_edge ||
                 (vertex == start_edge && end_edge - start_edge > 2u &&
                  fabs(points[start_edge].x - points[end_edge - 1u].x) <
                      1e-6 &&
                  fabs(points[start_edge].y - points[end_edge - 1u].y) <
                      1e-6)) &&
                point_count + 4u <= 8192u && segment_count < 256u) {
                /* Joint square around the vertex shared with the previous
                 * segment (approximates the miter join). */
                segment_start[segment_count++] = point_count;
                /* Clockwise, matching the segment quads so the nonzero rule
                 * does not cancel the overlap. */
                segments[point_count].x = x0 - half_width;
                segments[point_count++].y = y0 - half_width;
                segments[point_count].x = x0 - half_width;
                segments[point_count++].y = y0 + half_width;
                segments[point_count].x = x0 + half_width;
                segments[point_count++].y = y0 + half_width;
                segments[point_count].x = x0 + half_width;
                segments[point_count++].y = y0 - half_width;
            }
        }
    }
    qw_pdf_paint_shape2(extractor, points, path->subpath_start,
                        path->subpath_count, total, even_odd, 1, segments,
                        segment_start, segment_count, point_count,
                        qw_pdf_rgb_color(&extractor->state),
                        qw_pdf_rgb_stroke_color(&extractor->state), min_x,
                        min_y, max_x, max_y);
    qw_pdf_path_reset(path);
}
