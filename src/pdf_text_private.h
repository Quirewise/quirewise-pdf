#ifndef QW_PDF_TEXT_PRIVATE_H
#define QW_PDF_TEXT_PRIVATE_H

/* Shared text-extraction state and content-interpreter entry points. These are
 * translation-unit internals of the PDF package, not installed API. */

#include <stddef.h>
#include <stdint.h>

#include "quirewise/pdf/internal/pdf_internal.h"
#include "pdf_encoding.h"

#if defined(__GNUC__) && !defined(_WIN32)
#define QW_PDF_TEXT_LOCAL __attribute__((visibility("hidden")))
#else
#define QW_PDF_TEXT_LOCAL
#endif

typedef struct QwPdfMatrix {
    double a, b, c, d, e, f;
} QwPdfMatrix;

typedef struct QwPdfPoint {
    double x, y;
} QwPdfPoint;

struct QwPdfHorizontalMetrics;

typedef struct QwPdfFont {
    char *resource_name;
    QwPdfObj *dict;
    const uint8_t *embed_data;
    size_t embed_size;
    uint16_t units_per_em;
    int is_cff;
    const uint8_t *cff_data;
    size_t cff_size;
    int type0;
    QwPdfEncoding *encoding;
    QwPdfCMap *cmap;
    const char *base_name;
    long long first_char;
    double *widths;
    size_t width_count;
    /* Effective horizontal metrics shared with the horizontal layout producer
     * (pdf_horizontal_metrics.h); NULL when the font dictionary could not be
     * read. */
    struct QwPdfHorizontalMetrics *metrics;
} QwPdfFont;

typedef struct QwPdfGState {
    QwPdfMatrix ctm;
    QwPdfMatrix text_matrix;
    QwPdfMatrix line_matrix;
    QwPdfFont *font;
    double font_size;
    int font_is_type3;
    QwPdfObj *font_dict;
    QwPdfObj *font_char_procs;
    QwPdfObj *font_encoding;
    double font_matrix[6];
    double char_spacing;
    double word_spacing;
    double horizontal_scale;
    double leading;
    double rise;
    double fill[4];
    int fill_components;
    double stroke[4];
    int stroke_components;
    double line_width;
    int dash_count;
    double dash[16];
    double dash_phase;
    int has_clip;
    double clip_x0;
    double clip_y0;
    double clip_x1;
    double clip_y1;
    const uint8_t *pattern_tiles; /* RGB tiles, one per pattern colour */
    uint32_t pattern_width;
    uint32_t pattern_height;
    int pattern_count;
} QwPdfGState;

typedef struct QwPdfPathState {
    QwPdfPoint points[8192];
    size_t count;
    size_t subpath_start[256];
    size_t subpath_count;
    int has_current;
    double current_x;
    double current_y;
} QwPdfPathState;

typedef struct QwPdfExtractor {
    QwPdfDocument *document;
    QwArena *arena;
    QwReport *report;
    const QwPdfPage *page;
    QwPdfObj *resources;
    unsigned text_flags;

    QwPdfGState state;
    QwPdfGState stack[32];
    size_t stack_depth;

    QwPdfFont **fonts;
    size_t font_count;
    size_t font_capacity;

    QwPdfTextRun *runs;
    size_t run_count;
    size_t run_capacity;

    /* End of the last non-empty text run in page space. Used to recognise a
     * word gap between two positioned text runs (for example a TeX TJ array)
     * without turning kerning or a new line into a space. */
    int has_text_tail;
    int text_tail_space;
    double text_tail_x;
    double text_tail_y;
    double text_tail_dir_x;
    double text_tail_dir_y;
    double text_tail_size;
    /* Glyph images painted while showing a string are part of the same text
     * run and must not break the word-gap tail. */
    int in_text_show;
    /* Fidelity helper: when set, the interpreter collects only real source
     * images (Image XObject `Do` and inline images). Text, vector paths,
     * shadings and synthetic glyph images are suppressed so Form XObjects can
     * be projected into the fidelity run list without changing legacy text
     * extraction. Used only by qw_pdf_extract_images_only(). */
    int images_only;
    /* Current Form recursion depth for image projection (0 = page content). */
    int form_depth;

    int warned_no_tounicode;
    QwPdfPathState path;
} QwPdfExtractor;

typedef struct QwPdfOperand {
    int kind; /* 0 number, 1 name, 2 string, 3 array */
    double number;
    const char *name;
    uint8_t *string;
    size_t string_size;
    struct QwPdfOperand *array;
    size_t array_count;
} QwPdfOperand;

typedef struct QwPdfContentLexer {
    const uint8_t *data;
    size_t size;
    size_t position;
    QwArena *arena;
} QwPdfContentLexer;

QW_PDF_TEXT_LOCAL QwPdfPoint qw_pdf_apply(const QwPdfMatrix *matrix, double x, double y);
QW_PDF_TEXT_LOCAL QwPdfMatrix qw_pdf_concat(const QwPdfMatrix *first, const QwPdfMatrix *second);
QW_PDF_TEXT_LOCAL void qw_pdf_fill_and_stroke(QwPdfExtractor *extractor, int even_odd);
QW_PDF_TEXT_LOCAL void qw_pdf_fill_path(QwPdfExtractor *extractor, int even_odd);
QW_PDF_TEXT_LOCAL QwPdfFont *qw_pdf_find_font(QwPdfExtractor *extractor, const char *resource_name);
QW_PDF_TEXT_LOCAL int qw_pdf_is_space(uint8_t c);
QW_PDF_TEXT_LOCAL QwPdfFont *qw_pdf_load_font(QwPdfExtractor *extractor, const char *resource_name);
QW_PDF_TEXT_LOCAL void qw_pdf_load_pattern_tile(QwPdfExtractor *extractor, const char *name);
QW_PDF_TEXT_LOCAL QwPdfMatrix qw_pdf_matrix_identity(void);
QW_PDF_TEXT_LOCAL void qw_pdf_matrix_translate(QwPdfMatrix *matrix, double tx, double ty);
QW_PDF_TEXT_LOCAL void qw_pdf_path_begin(QwPdfPathState *path, double x, double y);
QW_PDF_TEXT_LOCAL void qw_pdf_path_cubic(QwPdfPathState *path, double x1, double y1, double x2, double y2, double x3, double y3);
QW_PDF_TEXT_LOCAL void qw_pdf_path_line(QwPdfPathState *path, double x, double y);
QW_PDF_TEXT_LOCAL void qw_pdf_path_reset(QwPdfPathState *path);
QW_PDF_TEXT_LOCAL int qw_pdf_read_hex(QwPdfContentLexer *lexer, uint8_t **out, size_t *out_size);
QW_PDF_TEXT_LOCAL int qw_pdf_read_literal(QwPdfContentLexer *lexer, uint8_t **out, size_t *out_size);
QW_PDF_TEXT_LOCAL const char *qw_pdf_read_name(QwPdfContentLexer *lexer);
QW_PDF_TEXT_LOCAL int qw_pdf_read_number(QwPdfContentLexer *lexer, double *out);
QW_PDF_TEXT_LOCAL int qw_pdf_read_token_text(QwPdfContentLexer *lexer, char *out, size_t capacity);
QW_PDF_TEXT_LOCAL void qw_pdf_show_image(QwPdfExtractor *extractor, const char *name);
QW_PDF_TEXT_LOCAL void qw_pdf_show_image_stream(QwPdfExtractor *extractor, QwPdfObj *image, const uint8_t *raw, size_t raw_size, const char *name);
/* Runs the legacy content interpreter in images-only mode for a Form
 * XObject's decoded content. Emits only real image runs (no text, paths,
 * shadings or synthetic glyph images); used to project Form images into the
 * fidelity QwPdfPageText. */
QW_PDF_TEXT_LOCAL int qw_pdf_extract_images_only(QwPdfDocument *document, const QwPdfPage *page, QwArena *arena, QwPdfPageText *text, int form_depth);
QW_PDF_TEXT_LOCAL void qw_pdf_show_shading(QwPdfExtractor *extractor, const char *name);
QW_PDF_TEXT_LOCAL void qw_pdf_show_string(QwPdfExtractor *extractor, const uint8_t *data, size_t size);
QW_PDF_TEXT_LOCAL void qw_pdf_skip_space(QwPdfContentLexer *lexer);
QW_PDF_TEXT_LOCAL void qw_pdf_stroke_path(QwPdfExtractor *extractor);


/* Colour-space resolution and PDF Function evaluation. */
QW_PDF_TEXT_LOCAL int qw_pdf_color_space_info(QwPdfDocument *document, QwPdfObj *space, int *out_kind);
QW_PDF_TEXT_LOCAL void qw_pdf_cs_calgray_to_rgb(double value, const double white[3], double gamma, uint8_t out[3]);
QW_PDF_TEXT_LOCAL void qw_pdf_cs_calrgb_to_rgb(double r, double g, double b, const double white[3], const double matrix[9], int has_matrix, const double gamma[3], uint8_t out[3]);
QW_PDF_TEXT_LOCAL void qw_pdf_cs_lab_to_rgb(double l, double a, double b, const double white[3], uint8_t out[3]);
QW_PDF_TEXT_LOCAL void qw_pdf_cs_read_array(QwPdfDocument *document, QwPdfObj *dict, const char *key, double *out, size_t count, const double *fallback);
QW_PDF_TEXT_LOCAL int qw_pdf_function_eval(QwPdfDocument *document, QwPdfObj *function, const double *inputs, size_t input_count, double *outputs, size_t max_outputs);


/* Image decoding/compositing helpers shared with the image module. */
QW_PDF_TEXT_LOCAL int qw_pdf_push_run(QwPdfExtractor *extractor, const QwPdfTextRun *run);
QW_PDF_TEXT_LOCAL uint32_t qw_pdf_rgb_color(const QwPdfGState *state);
QW_PDF_TEXT_LOCAL void qw_pdf_decode_jbig2(QwPdfExtractor *extractor, QwPdfObj *image, QwPdfTextRun *run, const uint8_t *raw, size_t raw_size);
QW_PDF_TEXT_LOCAL void qw_pdf_decode_ccitt(QwPdfExtractor *extractor, QwPdfObj *image, QwPdfTextRun *run, const uint8_t *raw, size_t raw_size);


/* Path rasterisation helpers shared with shading/content. */
QW_PDF_TEXT_LOCAL void qw_pdf_paint_shape2(QwPdfExtractor *extractor, const QwPdfPoint *fill_points, const size_t *fill_start, size_t fill_subpaths, size_t fill_total, int even_odd, int have_fill, const QwPdfPoint *stroke_points, const size_t *stroke_start, size_t stroke_subpaths, size_t stroke_total, uint32_t fill_colour, uint32_t stroke_colour, double min_x, double min_y, double max_x, double max_y);
QW_PDF_TEXT_LOCAL uint32_t qw_pdf_rgb_stroke_color(const QwPdfGState *state);

/* Word-gap recognition between positioned text runs (pdf_text_spacing.c). */
QW_PDF_TEXT_LOCAL int qw_pdf_text_word_gap(const QwPdfExtractor *extractor, const QwPdfFont *font, double start_x, double start_y, double dir_x, double dir_y, double current_size, const uint8_t *text, size_t text_size);
QW_PDF_TEXT_LOCAL void qw_pdf_text_note_tail(QwPdfExtractor *extractor, double end_x, double end_y, double dir_x, double dir_y, double effective_size, const char *last_text);

#endif /* QW_PDF_TEXT_PRIVATE_H */
