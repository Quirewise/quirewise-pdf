#ifndef QW_PDF_PROVIDER_PROJECT_INTERNAL_H
#define QW_PDF_PROVIDER_PROJECT_INTERNAL_H

/* Shared records and helpers between the PDF Flow projection's record
 * builders (pdf_provider_project_records.c) and its Flow emission/loss/entry
 * unit (pdf_provider_project.c). Private to the PDF executable package. */

#include "quirewise/core/ir.h"
#include "quirewise/core/report.h"
#include "quirewise/pdf/pdf_layout.h"
#include "quirewise/pdf/pdf_reading_order.h"

typedef struct QwProjStyle {
    const char *font_name; /* borrowed from the layout snapshot */
    double font_size;
    uint32_t color;        /* 0 = unspecified; else 0xAARRGGBB */
    uint32_t flags;        /* QW_STYLE_BOLD / QW_STYLE_ITALIC */
    int valid;
} QwProjStyle;

typedef struct QwProjClusters {
    size_t count;          /* complex-layout clusters (reading-order space) */
    size_t analysis_count; /* page-analysis layout clusters (paint/logical space) */
    char **text;      /* reading-order position -> UTF-8 (malloc) */
    size_t *length;
    uint8_t *selected;
    uint32_t *analysis_index; /* layout cluster -> analysis cluster */
    size_t actual_text_count;
    size_t hidden_omitted;
    size_t unknown_omitted;
    size_t dedup_hidden;
    size_t ocr_selected;
    size_t unmapped_visible;
    size_t type3_out_of_page;
    size_t nonblank_hidden;
} QwProjClusters;

typedef struct QwProjLines {
    size_t count;
    char **text;
    size_t *bytes;
    QwProjStyle *style;
    size_t *script; /* selected clusters with a reduced size on the line */
} QwProjLines;

typedef struct QwProjBlock {
    const QwPdfReadingBlock *src;
    QwPdfReadingBlockKind t14_kind;
    QwBlockKind flow_kind;
    int heading_level;
    int is_table;
    int geometry_only;
    int has_text;
    int has_script;
    QwBBox bbox;
    QwProjStyle style;
    char *text;
    size_t text_bytes;
    size_t rows;
    size_t cols;
    char **cells; /* rows * cols malloc strings, NULL for empty */
} QwProjBlock;

typedef struct QwProjImage {
    QwBBox bbox;      /* IR page space */
    size_t insertion; /* before reading-order block index; block_count = last */
    const char *name;
    const char *media_type;
    const uint8_t *data;
    size_t size;
    uint32_t pixel_width;
    uint32_t pixel_height;
} QwProjImage;

void qw_proj_to_ir_bbox(const QwPdfPage *page, QwBBox *bbox);
size_t qw_proj_trim_bounds(const char *text, size_t bytes, size_t *start,
                           size_t *end);
double qw_proj_confidence(uint32_t confidence);
void qw_proj_union_bbox(QwBBox *target, const QwBBox *other);
QwStatus qw_proj_append_piece(QwBuffer *out, const char *text, size_t bytes,
                              int hyphen_break);
int qw_proj_ends_terminal(const char *text, size_t bytes);
int qw_proj_starts_numbered(const char *text, size_t bytes);

void qw_proj_clusters_free(QwProjClusters *clusters);
QwStatus qw_proj_prepare_clusters(QwProjClusters *clusters,
                                  const QwPdfReadingOrder *order,
                                  const QwPdfPageAnalysis *analysis,
                                  const QwPdfLayoutSnapshot *layout);
void qw_proj_lines_free(QwProjLines *lines);
QwStatus qw_proj_build_lines(QwProjLines *lines,
                             const QwPdfReadingOrder *order,
                             const QwProjClusters *clusters,
                             const QwPdfLayoutSnapshot *layout,
                             const QwPdfPageAnalysis *analysis,
                             const QwPdfPageText *legacy);
void qw_proj_blocks_free(QwProjBlock *blocks, size_t count);
QwStatus qw_proj_build_blocks(QwProjBlock **out_blocks, size_t *out_count,
                              const QwPdfPage *page,
                              const QwPdfReadingOrder *order,
                              const QwProjLines *lines);
QwStatus qw_proj_load_images(QwProjImage **out_images, size_t *out_count,
                             const QwPdfPageText *legacy,
                             const QwPdfPage *page,
                             const QwPdfPageAnalysis *analysis,
                             const QwPdfPageAnalysisInfo *ainfo,
                             const QwProjBlock *blocks, size_t block_count,
                             QwArena *arena, QwReport *report,
                             size_t page_index);

#endif /* QW_PDF_PROVIDER_PROJECT_INTERNAL_H */
