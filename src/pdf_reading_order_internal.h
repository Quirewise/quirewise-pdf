#ifndef QUIREWISE_PDF_READING_ORDER_INTERNAL_H
#define QUIREWISE_PDF_READING_ORDER_INTERNAL_H

/*
 * Private working state shared by pdf_reading_order.c (entry, lifecycle and
 * orchestration), pdf_reading_order_output.c (output records and text) and
 * the stage units: lines, roles, columns, blocks.
 */

#include <stddef.h>
#include <stdint.h>

#include "quirewise/pdf/pdf_reading_order.h"

/* Per-cluster working flags. */
#define RO_CLUSTER_UNMAPPED (1u << 0)
#define RO_CLUSTER_MATH (1u << 1)
#define RO_CLUSTER_ARTIFACT (1u << 2)
#define RO_CLUSTER_RTL (1u << 3)
#define RO_CLUSTER_VERTICAL (1u << 4)
#define RO_CLUSTER_WHITESPACE (1u << 5)
#define RO_CLUSTER_ACTUAL_TEXT (1u << 6)

typedef struct RoCluster {
    uint32_t id;
    uint32_t font;
    uint32_t flags;
    uint32_t mcid;
    uint32_t struct_element;   /* 1-based, 0 = none */
    uint32_t actual_text_span; /* 1-based, 0 = none */
    uint32_t writing_mode;
    uint32_t direction;
    double dir_x, dir_y;
    double ref_x, ref_y;
    double perp;
    double pos;
    double size;               /* selection-cell up length */
    double center_x, center_y;
    QwPdfLayoutRect bbox;
    QwPdfLayoutRect ink;
    int ink_valid;
} RoCluster;

typedef struct RoLine {
    uint32_t *clusters;        /* K1 cluster ids, in reading order inside the line */
    size_t count;
    size_t capacity;
    double dir_x, dir_y;
    double anchor;
    double max_up;
    double size;
    int has_ink;
    uint32_t paint_first, paint_last;
    QwPdfLayoutRect bbox;
    QwPdfLayoutRect ink;
    uint32_t writing_mode;
    uint32_t direction;
    uint32_t flags;            /* QW_PDF_READING_LINE_FLAG_* */
    uint32_t role;             /* QwPdfReadingBlockKind */
    uint32_t table;            /* 1-based table id; 0 = none */
    uint32_t row;              /* 0-based row inside the table */
    uint32_t cell;             /* 0-based cell inside the row */
    uint32_t column;           /* 0-based column, NO_INDEX when none */
    size_t region;             /* segmentation region id */
    size_t order;              /* final reading-order line ordinal */
    int spanning;
    int formula;               /* display formula line */
    double orig_top;           /* bbox.y1, for ordering */
    double orig_center_y;
    double origin_x;
    double origin_y;
    char *text;                /* preliminary/effective line text (owned) */
    size_t text_bytes;
} RoLine;

typedef struct RoTable {
    size_t *cells;             /* line indices, row-major */
    size_t cell_count;
    size_t cell_capacity;
    size_t *row_first;         /* [row_total] first index into cells */
    size_t *row_count;         /* [row_total] number of cells in the row */
    size_t row_total;
    size_t row_capacity;
    QwPdfLayoutRect bbox;
    uint32_t first_paint;
    int spanning;
} RoTable;

typedef struct RoImage {       /* real image bounding box (spanning hints) */
    QwPdfLayoutRect bbox;
    uint32_t paint_index;
} RoImage;

typedef struct RoSpanGroup {
    size_t *lines;             /* line indices, top to bottom */
    size_t count;
    size_t capacity;
    QwPdfLayoutRect bbox;
    int has_bbox;
    int is_image;
} RoSpanGroup;

typedef struct RoBlock {
    QwPdfReadingBlockKind kind;
    uint32_t flags;
    uint32_t confidence;
    uint32_t order_source;
    size_t order_line_start;   /* into order_lines[] */
    size_t line_count;
    size_t para_start;         /* into paragraphs[] */
    size_t para_count;
    size_t orig_rank;          /* geometric block order */
    size_t structure_rank;     /* QW_PDF_READING_ORDER_NO_INDEX when untagged */
    int structure_tagged;
    int copyable;
    uint32_t column;
    uint32_t first_paint;
    uint32_t last_paint;
    QwPdfLayoutRect bbox;
    QwPdfLayoutRect ink;
    int has_ink;
    size_t final_line_start;   /* into final line order */
    size_t cluster_first;
    size_t cluster_count;
} RoBlock;

typedef struct RoPara {
    QwPdfReadingBlockKind kind;
    uint32_t flags;
    uint32_t confidence;
    size_t block;
    size_t order_line_start;
    size_t line_count;
    size_t final_line_start;
    size_t cluster_first;
    size_t cluster_count;
    QwPdfLayoutRect bbox;
    uint32_t first_paint;
} RoPara;

typedef struct RoBuild {
    const QwPdfLayoutSnapshot *layout;
    const QwPdfPageAnalysis *analysis;
    unsigned flags;
    int layout_matches_analysis; /* structure hints usable */
    int use_structure;           /* structure ordering/roles requested */
    int tagged;
    int structure_conflict;
    int structure_valid;
    int ignore_structure;

    uint32_t page_index;
    uint32_t page_count;
    QwPdfLayoutPageInfo page_info;
    QwPdfLayoutRect frame;       /* crop box (or media box) */
    double page_width, page_height;

    size_t cluster_count;
    RoCluster *clusters;
    RoLine *lines;
    size_t line_count, line_capacity;
    RoTable *tables;
    size_t table_count, table_capacity;
    RoImage *images;
    size_t image_count;
    RoSpanGroup *span_groups;
    size_t span_group_count, span_group_capacity;

    size_t *order_lines;         /* line indices before block reorder */
    size_t order_line_count;
    size_t *final_lines;         /* line indices after reorder */
    RoBlock *blocks;
    size_t block_count, block_capacity;
    RoPara *paras;
    size_t para_count, para_capacity;
    size_t *block_order;         /* final block order (indices into blocks) */

    /* Decision state. */
    uint32_t page_flags;
    uint32_t order_source;
    uint32_t confidence;
    uint32_t column_count;
    double *col_x0;              /* [column_count] column left edge */
    double *col_x1;              /* [column_count] column right edge */
    size_t col_capacity;
    double *gutter_x0;           /* [gutter_count] detected vertical gutters */
    double *gutter_x1;
    size_t gutter_count, gutter_capacity;
    double body_x0, body_x1, body_y0, body_y1;
    int ambiguous_columns;
    int rtl_columns;
    int reordered;
    int has_rtl, has_ltr, has_vertical, has_horizontal;

    /* Analysis-derived hints. */
    size_t actual_text_count;
    uint32_t *span_owner;        /* [actual_text_count] K1 cluster emitting span */
    size_t analysis_cluster_count;
    size_t structure_element_count;
    size_t image_hint_count;

    QwError *error;
} RoBuild;

struct QwPdfReadingOrder {
    QwPdfSemanticResult *owned_semantic;
    QwPdfPageAnalysis *owned_analysis;
    const QwPdfLayoutSnapshot *layout;
    const QwPdfPageAnalysis *analysis;
    QwPdfReadingOrderInfo info;
    QwPdfReadingLine *lines;
    QwPdfReadingBlock *blocks;
    QwPdfReadingParagraph *paragraphs;
    QwPdfReadingFormulaSpan *formulas;
    size_t formula_count;
    uint32_t *cluster_order;
    uint32_t *original_index;
    char *text_variants[4];
    size_t text_bytes[4];
    QwWarning *diagnostics;
    size_t diagnostic_count;
    char **diag_strings;
    size_t diag_string_count;
};


/* Shared low-level helpers (pdf_reading_order_lines.c). */
int ro_set_error(QwError *error, int status, const char *code,
                 const char *message);
uint32_t ro_utf8_encode(uint32_t scalar, char *out);
int ro_valid_scalar(uint32_t scalar);
int ro_font_is_math(const char *base_name, const char *family_name);
double ro_median_line_size(const RoBuild *build);
int ro_line_has_bullet(const char *text, size_t bytes);
int ro_line_has_numbered_item(const char *text, size_t bytes);
int ro_line_starts_caption(const char *text, size_t bytes);
int ro_line_is_heading_text(const char *text, size_t bytes);
int ro_text_has_terminal_punctuation(const char *text, size_t bytes);
int ro_text_starts_continuation(const char *text, size_t bytes);
int ro_text_ends_hyphen(const char *text, size_t bytes);
size_t ro_trimmed_length(const char *text, size_t bytes);
int ro_line_contains_math_operator(const char *text, size_t bytes);
int ro_font_is_bold_like(const char *base_name);

/* Stage helpers. */
int ro_build_cluster_info(RoBuild *build);
int ro_build_lines(RoBuild *build);
int ro_split_lines(RoBuild *build);
int ro_detect_tables(RoBuild *build);
int ro_classify_roles(RoBuild *build, double *out_median_size);
int ro_detect_columns(RoBuild *build);
int ro_detect_formulas(RoBuild *build);
int ro_build_order_lines(RoBuild *build);
int ro_segment_blocks(RoBuild *build);
int ro_apply_structure(RoBuild *build);
int ro_apply_paragraph_flags(RoBuild *build);
int ro_finalize_block_order(RoBuild *build);
int ro_order_and_segment(RoBuild *build);

/* Output assembly (pdf_reading_order_output.c). */
int ro_build_output(RoBuild *build, QwPdfReadingOrder *order, QwError *error);
void ro_copy_warnings(QwPdfReadingOrder *order, const QwWarning *warning);
void ro_build_teardown(RoBuild *build);

#endif /* QUIREWISE_PDF_READING_ORDER_INTERNAL_H */
