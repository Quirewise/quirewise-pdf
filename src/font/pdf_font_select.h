#ifndef QUIREWISE_PDF_FONT_SELECT_H
#define QUIREWISE_PDF_FONT_SELECT_H

/*
 * T06 standard-14 / CJK font selection and fallback (internal to
 * quirewise-pdf, not installed).
 *
 * K2 split: T04 resolves the source mapping (code/CID/GID/Unicode), T05 owns
 * font sources and policy, and this module decides which actual face (or
 * self-authored symbol glyph / Type3 CharProcs entry) paints each mapped
 * code.  The original PDF width and position always win: the selection result
 * carries the original advance (from /Widths, the standard-14 AFM table, or an
 * explicitly flagged estimate) separately from the replacement face advance.
 *
 * Selection order per font:
 *   1. the document's own embedded program when T04 resolved a real GID;
 *   2. standard-14 description/style match against explicitly enabled
 *      user/system font sources (same-name first, then style-compatible
 *      families), only when the provider actually indexed host faces;
 *   3. built-in assets by script (Noto Sans for Latin/Greek/Cyrillic/symbols,
 *      Noto Sans SC for Han/kana/Bopomofo/CJK punctuation);
 *   4. per-codepoint coverage fallback through T05 (configured user dirs,
 *      enabled system dirs, then built-in) for gaps such as Traditional
 *      Chinese, Hangul, rare Han or uncovered symbols;
 *   5. self-authored Symbol/ZapfDingbats glyphs for their base subset;
 *   6. an explicit missing diagnostic.  .notdef or a blank box is never
 *      reported as coverage.
 *
 * Symbol and ZapfDingbats built-in codes are mapped through their own
 * encodings (Symbol 0x61 is U+03B1 alpha, not ASCII "a").  A symbol code with
 * no mapping, a non-whitespace code with no available glyph, a real
 * whitespace, an opaque embedded program, a Type3 glyph name and an embedded
 * glyph are all distinct statuses so T11 can report them separately.
 *
 * Provider lifetime: results borrow faces and bytes from the T05 provider.
 * They remain valid until the next provider configuration change, refresh or
 * destroy; T06 does not outlive or refresh the provider.
 */
#include <stddef.h>
#include <stdint.h>

#include "quirewise/core/core.h"
#include "quirewise/core/report.h"
#include "quirewise/pdf/pdf_model.h"
#include "quirewise/pdf/pdf_layout.h"
#include "pdf_font_mapping.h"
#include "pdf_font_source.h"
#include "pdf_font_standard14.h"
#include "pdf_font_widths.h"
#include "pdf_font_selftype.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum QwPdfFontSelStatus {
    QW_PDF_FONT_SEL_STATUS_NONE = 0,
    QW_PDF_FONT_SEL_MAPPED_EMBEDDED = 1, /* T04 GID from the document program */
    QW_PDF_FONT_SEL_MAPPED_BUILTIN = 2,  /* built-in Noto Sans/SC GID */
    QW_PDF_FONT_SEL_MAPPED_USER = 3,     /* configured user-directory GID */
    QW_PDF_FONT_SEL_MAPPED_SYSTEM = 4,   /* enabled host system GID */
    QW_PDF_FONT_SEL_MAPPED_SELFTYPE = 5, /* self-authored symbol/dingbat glyph */
    QW_PDF_FONT_SEL_WHITESPACE_MAPPED = 6,   /* real blank, face has a blank glyph */
    QW_PDF_FONT_SEL_WHITESPACE_UNMAPPED = 7, /* real blank, no glyph needed */
    QW_PDF_FONT_SEL_MISSING_UNMAPPED = 8,    /* no Unicode/symbol/Type3 mapping */
    QW_PDF_FONT_SEL_MISSING_NO_GLYPH = 9,    /* Unicode known, no available glyph */
    QW_PDF_FONT_SEL_TYPE3_GLYPH = 10,        /* Type3 CharProcs entry, no GID */
    QW_PDF_FONT_SEL_UNKNOWN_OPAQUE = 11      /* opaque embedded: not a missing code */
} QwPdfFontSelStatus;

typedef enum QwPdfFontSelScript {
    QW_PDF_FONT_SCRIPT_COMMON = 0,
    QW_PDF_FONT_SCRIPT_LATIN,
    QW_PDF_FONT_SCRIPT_GREEK,
    QW_PDF_FONT_SCRIPT_CYRILLIC,
    QW_PDF_FONT_SCRIPT_HAN,
    QW_PDF_FONT_SCRIPT_KANA,
    QW_PDF_FONT_SCRIPT_BOPOMOFO,
    QW_PDF_FONT_SCRIPT_HANGUL,
    QW_PDF_FONT_SCRIPT_CJK_PUNCT,
    QW_PDF_FONT_SCRIPT_SYMBOL,
    QW_PDF_FONT_SCRIPT_OTHER
} QwPdfFontSelScript;

#define QW_PDF_FONT_SEL_FLAG_SUBSTITUTED (1u << 0)
#define QW_PDF_FONT_SEL_FLAG_FALLBACK (1u << 1)
#define QW_PDF_FONT_SEL_FLAG_STYLE_SUBSTITUTED (1u << 2)
#define QW_PDF_FONT_SEL_FLAG_SYMBOL_MAPPED (1u << 3)
#define QW_PDF_FONT_SEL_FLAG_SYMBOL_SELF (1u << 4)
#define QW_PDF_FONT_SEL_FLAG_COVERAGE_FALLBACK (1u << 5)
#define QW_PDF_FONT_SEL_FLAG_EMBEDDED_PARTIAL (1u << 6)
#define QW_PDF_FONT_SEL_FLAG_UNMAPPED_SOURCE (1u << 7)
#define QW_PDF_FONT_SEL_FLAG_MULTI_SCALAR (1u << 8)
#define QW_PDF_FONT_SEL_FLAG_SYSTEM_DISABLED (1u << 9)
#define QW_PDF_FONT_SEL_FLAG_DETERMINISTIC (1u << 10)
#define QW_PDF_FONT_SEL_FLAG_NO_FALLBACK_FACE (1u << 11)

typedef struct QwPdfFontSelectionOptions {
    size_t struct_size;
    /* 1 (default): when T05 actually indexed user/system faces, try
     * style-compatible host families before the built-in replacement for
     * standard-14 text fonts.  0: always use built-in replacement faces. */
    int prefer_host_style;
    uint32_t reserved;
} QwPdfFontSelectionOptions;

void qw_pdf_font_selection_options_init(QwPdfFontSelectionOptions *options);

typedef struct QwPdfFontSelDiag {
    int severity;       /* 0 = info, 1 = warning, 2 = error */
    const char *code;   /* stable token, "pdf/select/..." */
    uint32_t codepoint; /* 0 for font-level diagnostics */
    const char *message;
} QwPdfFontSelDiag;

typedef struct QwPdfFontSelectionResult {
    size_t struct_size;
    QwPdfFontSelStatus status;
    QwPdfFontSelScript script;
    uint32_t flags; /* QW_PDF_FONT_SEL_FLAG_* */
    QwPdfStd14Font standard14; /* identified standard-14 face (NONE if none) */
    QwPdfStd14Font self_font;  /* font for a self-authored glyph */
    QwPdfLayoutFontSource origin; /* actual face origin (EMBEDDED/USER/SYSTEM/BUILTIN) */
    QwPdfFontSourceFace *face; /* borrowed T05 face; NULL for self/Type3/missing */
    uint32_t gid;              /* selected face GID; 0 when not a face GID */
    uint32_t unicode;          /* primary scalar (symbol-mapped when applicable) */
    uint32_t symbol_code;      /* raw code for a self-authored symbol glyph */
    const char *glyph_name;    /* borrowed: T04 Differences/Type3 or symbol name */
    const char *face_family;   /* borrowed: chosen face family or "self:Symbol" */
    const char *diagnostic;    /* primary stable token, "pdf/select/..." */
    QwPdfFontWidth width;      /* original vs replacement advance */
    int is_whitespace;
    int from_self_glyph;
    int substituted;
    int fallback;
    int style_substituted;
} QwPdfFontSelectionResult;

typedef struct QwPdfFontSelection QwPdfFontSelection;

typedef struct QwPdfFontSelectionInfo {
    size_t struct_size;
    QwPdfStd14Font standard14;
    int symbol_font;
    int has_embedded_program;
    int embedded_face_resolved;
    int host_faces_indexed;
    int system_disabled;
    int deterministic;
    const char *base_name;
    const char *resource_name;
    QwPdfMappingFontInfo mapping;
} QwPdfFontSelectionInfo;

/*
 * Creates a selection handle for one PDF font dictionary.  `mapping` must be
 * the T04 mapping handle for the same `font_dict` (it supplies the font kind,
 * embedding, name and stream on which codes are resolved).  `resources` is
 * the enclosing scope's resource dictionary.  `report` (optional) receives
 * T06 warnings; the full diagnostic list is always available on the handle.
 */
int qw_pdf_font_selection_create(
    QwPdfDocument *document, QwPdfObj *resources, QwPdfObj *font_dict,
    QwPdfFontMapping *mapping, QwPdfFontSourceProvider *provider,
    const QwPdfFontSelectionOptions *options, QwReport *report,
    QwPdfFontSelection **out_selection, QwError *error);

void qw_pdf_font_selection_destroy(QwPdfFontSelection **selection);

/*
 * Selects the actual font/glyph for one T04 mapped code.  Missing glyphs are
 * a normal outcome (status MISSING_*), not an error; only invalid arguments
 * fail.  Results are valid until the selection or its provider is destroyed
 * or reconfigured.
 */
int qw_pdf_font_selection_select_code(QwPdfFontSelection *selection,
                                      const QwPdfMappedCode *code,
                                      QwPdfFontSelectionResult *out_result,
                                      QwError *error);

void qw_pdf_font_selection_info(const QwPdfFontSelection *selection,
                                QwPdfFontSelectionInfo *out_info);
QwPdfStd14Font qw_pdf_font_selection_standard14(
    const QwPdfFontSelection *selection);
size_t qw_pdf_font_selection_diagnostic_count(
    const QwPdfFontSelection *selection);
const QwPdfFontSelDiag *qw_pdf_font_selection_diagnostic(
    const QwPdfFontSelection *selection, size_t index);

/*
 * Outline bridges for T11 (return 0 when the selected glyph has no outline
 * available through this helper, with error code "pdf/select/outline_..."):
 *  - ttf: single-face TrueType face (built-in/user/system/embedded TTF),
 *    quadratic outline from qw_pdf_glyph_outline; caller frees with
 *    qw_pdf_glyph_outline_free;
 *  - self: the borrowed self-authored polygon glyph for MAPPED_SELFTYPE.
 * CFF/Type1/TTC outlines stay with the existing CFF/Type1/TTC readers; the
 * face/GID result and face bytes remain available on the result.
 */
int qw_pdf_font_selection_ttf_outline(const QwPdfFontSelectionResult *result,
                                      QwPdfGlyphOutline *outline,
                                      QwError *error);
int qw_pdf_font_selection_self_outline(const QwPdfFontSelectionResult *result,
                                       QwPdfSelftypeGlyph *outline);

const char *qw_pdf_font_sel_status_token(QwPdfFontSelStatus status);
const char *qw_pdf_font_sel_script_token(QwPdfFontSelScript script);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_PDF_FONT_SELECT_H */
