#ifndef QUIREWISE_PDF_PDF_FONT_RENDER_H
#define QUIREWISE_PDF_PDF_FONT_RENDER_H

/*
 * Quirewise::Pdf - font selection/outline bridge for the display-list text layout.
 *
 * Given one layout snapshot, this public bridge resolves every glyph through
 * the font selection/fallback engine and reports what a renderer has to draw:
 *
 *   FACE           - draw `gid` from the selected face program bytes
 *                    (`program`/`program_size`/`program_kind`/`units_per_em`);
 *                    the program may be the embedded document program or a
 *                    built-in/user/system replacement face;
 *   SELF           - draw the self-authored Symbol/ZapfDingbats polygon
 *                    outline (`self_outline`, 1000/em units, y up, nonzero
 *                    winding, scale by the layout glyph matrix);
 *   WHITESPACE     - a real blank code: advance only, no ink;
 *   MISSING_*      - a true missing glyph: advance only, must be counted;
 *   TYPE3          - Type 3 CharProc; the caller keeps the existing Type 3
 *                    drawing path (layout gid is NO_GID);
 *   UNKNOWN_OPAQUE - opaque embedded program whose code mapping is unknown:
 *                    never counted as a missing glyph.
 *
 * MAPPED_* does not mean visible: layout `visibility` (Tr 3/7) is the caller's
 * decision. Tr 3/7 are not reported as missing bytes here.
 *
 * The bridge keeps selection/provider private structures out of the public
 * header. The resolver owns the selection handles, the font-source provider
 * and the mapping handles; all strings and program/outline pointers in
 * QwPdfFontDrawGlyph are borrowed and valid until
 * qw_pdf_font_renderer_destroy().
 *
 * Font policy: a renderer is created either with the historical
 * deterministic flag (built-in Noto assets only) or with explicit
 * QwPdfFontRenderOptions. The default policy keeps host system directories
 * off and does not probe them.
 *
 * Versioning: ABI 2 adds QwPdfFontRenderOptions, the options-aware creator
 * and the diagnostic snapshot. The layout/PDF models are unchanged.
 */

#include <stddef.h>
#include <stdint.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf_layout.h"
#include "quirewise/pdf/pdf_model.h"

#ifdef __cplusplus
extern "C" {
#endif

#define QW_PDF_FONT_RENDER_ABI_VERSION 2u
#define QW_PDF_FONT_RENDER_ERROR_INVALID_ARGUMENT \
    "pdf/font_render/invalid_argument"
#define QW_PDF_FONT_RENDER_ERROR_OUT_OF_MEMORY \
    "pdf/font_render/out_of_memory"
#define QW_PDF_FONT_RENDER_ERROR_INTERNAL "pdf/font_render/internal"

typedef enum QwPdfFontDrawKind {
    QW_PDF_FONT_DRAW_NONE = 0,
    QW_PDF_FONT_DRAW_FACE = 1,
    QW_PDF_FONT_DRAW_SELF = 2,
    QW_PDF_FONT_DRAW_WHITESPACE = 3,
    QW_PDF_FONT_DRAW_MISSING_UNMAPPED = 4,
    QW_PDF_FONT_DRAW_MISSING_NO_GLYPH = 5,
    QW_PDF_FONT_DRAW_TYPE3 = 6,
    QW_PDF_FONT_DRAW_UNKNOWN_OPAQUE = 7
} QwPdfFontDrawKind;

/* Mirrors the selection flags under stable public names. */
#define QW_PDF_FONT_DRAW_FLAG_SUBSTITUTED (1u << 0)
#define QW_PDF_FONT_DRAW_FLAG_FALLBACK (1u << 1)
#define QW_PDF_FONT_DRAW_FLAG_STYLE_SUBSTITUTED (1u << 2)
#define QW_PDF_FONT_DRAW_FLAG_SYMBOL_MAPPED (1u << 3)
#define QW_PDF_FONT_DRAW_FLAG_SYMBOL_SELF (1u << 4)
#define QW_PDF_FONT_DRAW_FLAG_COVERAGE_FALLBACK (1u << 5)
#define QW_PDF_FONT_DRAW_FLAG_EMBEDDED_PARTIAL (1u << 6)
#define QW_PDF_FONT_DRAW_FLAG_UNMAPPED_SOURCE (1u << 7)
#define QW_PDF_FONT_DRAW_FLAG_SYSTEM_DISABLED (1u << 8)
#define QW_PDF_FONT_DRAW_FLAG_DETERMINISTIC (1u << 9)
#define QW_PDF_FONT_DRAW_FLAG_NO_FALLBACK_FACE (1u << 10)

typedef enum QwPdfFontDrawProgram {
    QW_PDF_FONT_PROGRAM_NONE = 0,
    QW_PDF_FONT_PROGRAM_TRUETYPE = 1,
    QW_PDF_FONT_PROGRAM_CFF = 2,
    QW_PDF_FONT_PROGRAM_CFF2 = 3,
    QW_PDF_FONT_PROGRAM_OPAQUE = 4
} QwPdfFontDrawProgram;

/* Borrowed self-authored polygon outline: 1000/em units, y up. */
typedef struct QwPdfFontDrawOutline {
    const int16_t *xs;
    const int16_t *ys;
    const uint16_t *contour_counts; /* points per contour */
    uint32_t contour_count;
    uint32_t point_count;
    uint32_t advance; /* 1/1000 em */
    uint32_t reserved;
} QwPdfFontDrawOutline;

typedef struct QwPdfFontDrawGlyph {
    size_t struct_size; /* input: sizeof(QwPdfFontDrawGlyph) */
    QwPdfFontDrawKind kind;
    uint32_t flags; /* QW_PDF_FONT_DRAW_FLAG_* */
    QwPdfLayoutFontSource origin;
    QwPdfFontDrawProgram program_kind;
    const uint8_t *program; /* borrowed; NULL when no face program */
    size_t program_size;
    uint32_t units_per_em;
    uint32_t face_index;
    uint32_t gid; /* face GID when kind == QW_PDF_FONT_DRAW_FACE */
    QwPdfFontDrawOutline self_outline;
    const char *family;     /* borrowed */
    const char *diagnostic; /* borrowed stable "pdf/select/..." token */
    uint32_t unicode;
    uint32_t symbol_code;
    int is_whitespace;
    int from_self_glyph;
    uint32_t reserved;
} QwPdfFontDrawGlyph;

typedef struct QwPdfFontRenderer QwPdfFontRenderer;

/* Font-source policy for qw_pdf_font_renderer_create_ex().
 * QW_PDF_FONT_RENDER_ALLOW_USER_DIRS selects explicit user directories;
 * QW_PDF_FONT_RENDER_ALLOW_SYSTEM selects explicit or platform system
 * directories; QW_PDF_FONT_RENDER_DETERMINISTIC ignores both. The default is
 * ALLOW_USER_DIRS with no configured directories and system off (offline and
 * deterministic in effect). Strings are borrowed for the call. */
#define QW_PDF_FONT_RENDER_ALLOW_USER_DIRS (1u << 0)
#define QW_PDF_FONT_RENDER_ALLOW_SYSTEM (1u << 1)
#define QW_PDF_FONT_RENDER_DETERMINISTIC (1u << 2)
#define QW_PDF_FONT_RENDER_FLAGS_KNOWN \
    (QW_PDF_FONT_RENDER_ALLOW_USER_DIRS | \
     QW_PDF_FONT_RENDER_ALLOW_SYSTEM | \
     QW_PDF_FONT_RENDER_DETERMINISTIC)

typedef struct QwPdfFontRenderOptions {
    size_t struct_size;
    uint32_t flags;
    uint32_t reserved;
    size_t user_dir_count;
    const char *const *user_dirs;
    size_t system_dir_count;
    const char *const *system_dirs;
} QwPdfFontRenderOptions;

QW_API void qw_pdf_font_render_options_init(QwPdfFontRenderOptions *options);

/* One source/selection diagnostic. Strings are malloc-owned and released with
 * qw_pdf_font_renderer_diagnostics_free(). `stage` is 0 (font source) or
 * 1 (font selection). `path` may be NULL. */
typedef struct QwPdfFontRenderDiagnostic {
    uint32_t severity;      /* 0 info, 1 warning, 2 error */
    uint32_t stage;         /* 0 source, 1 selection */
    uint32_t codepoint;
    uint32_t reserved;
    char *code;
    char *message;
    char *path;
} QwPdfFontRenderDiagnostic;

/*
 * Creates a font resolver for `layout`. `arena` must outlive the renderer;
 * it owns the font-mapping handles and decoded strings. `deterministic` 1 uses
 * the built-in Noto replacement assets only. Returns QW_STATUS_OK with
 * *out_renderer set, or the first stable error token with *out_renderer NULL.
 */
QW_API int qw_pdf_font_renderer_create(QwPdfDocument *document,
                                       const QwPdfLayoutSnapshot *layout,
                                       int deterministic, QwArena *arena,
                                       QwReport *report,
                                       QwPdfFontRenderer **out_renderer,
                                       QwError *error);

/* Options-aware creator. `options` must be initialised with
 * qw_pdf_font_render_options_init(); its struct_size must equal
 * sizeof(QwPdfFontRenderOptions). A NULL options pointer uses the historical
 * deterministic policy (built-in assets only). */
QW_API int qw_pdf_font_renderer_create_ex(
    QwPdfDocument *document, const QwPdfLayoutSnapshot *layout,
    const QwPdfFontRenderOptions *options, QwArena *arena, QwReport *report,
    QwPdfFontRenderer **out_renderer, QwError *error);

QW_API void qw_pdf_font_renderer_destroy(QwPdfFontRenderer **renderer);

/*
 * Resolves one layout glyph. `out_glyph` must be non-NULL; its struct_size must be
 * 0 or sizeof(QwPdfFontDrawGlyph). Missing glyphs and whitespace are normal
 * outcomes, not errors.
 */
QW_API int qw_pdf_font_renderer_glyph(QwPdfFontRenderer *renderer,
                                      uint32_t glyph_id,
                                      QwPdfFontDrawGlyph *out_glyph,
                                      QwError *error);

/* Collects font-source and font-selection diagnostics. Every layout glyph is
 * resolved first so directory and substitution events are populated. The
 * returned array and its strings are malloc-owned; release them with
 * qw_pdf_font_renderer_diagnostics_free(). NULL/0 is returned when there are
 * no diagnostics (with QW_STATUS_OK). */
QW_API int qw_pdf_font_renderer_diagnostics(
    QwPdfFontRenderer *renderer, QwPdfFontRenderDiagnostic **out_items,
    size_t *out_count);
QW_API void qw_pdf_font_renderer_diagnostics_free(
    QwPdfFontRenderDiagnostic *items, size_t count);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_PDF_PDF_FONT_RENDER_H */
