#ifndef QUIREWISE_PDF_PDF_EDIT_H
#define QUIREWISE_PDF_PDF_EDIT_H

/*
 * Quirewise::PdfEdit - optional PDF editing model (M3 PDF-D1).
 *
 * Built only when QUIREWISE_PDF_BUILD_EDIT=ON (target Quirewise::PdfEdit,
 * default OFF). The default PDF library, its public headers, exported symbols
 * and ABI are unchanged when the option is off.
 *
 * This first slice imports an unencrypted PDF from memory into the parsed
 * object model, enumerates direct page-content image draws with provenance
 * and sharing statistics, applies a copy-on-write grayscale edit to one draw,
 * and writes the whole document back through the package's object-level
 * serializer. It is deliberately bounded:
 *
 *   - Enumerated draws are `/Name Do` instructions in the page's direct
 *     content stream(s) whose resource resolves to an image XObject. Form
 *     XObject contents are not recursed into, inline images (BI..EI) are
 *     skipped, and non-image `Do` operands are ignored: none of those are
 *     reported as direct draws.
 *   - Editable images are 8-bit DeviceRGB or DeviceGray image XObjects
 *     decoded to raw samples (unfiltered or with a filter chain the library
 *     can decode, including predictors). Image masks, soft masks, explicit
 *     `/Mask`/`/Decode` arrays, other bit depths and colour spaces (CMYK,
 *     ICCBased, Indexed, DCT/JPX payloads, ...) remain enumerable with
 *     `editable == 0` and a concrete `unsupported_reason`; reading pixels or
 *     editing them returns `pdf/edit_image_unsupported` without changing the
 *     editor or output.
 *   - Grayscale uses the integer formula `(77*R + 150*G + 29*B + 128) >> 8`
 *     for DeviceRGB and keeps DeviceGray samples unchanged. Editing one draw
 *     creates a new image XObject, a new unfiltered content stream containing
 *     only the rewritten `/NewName Do` token, cloned page resources/XObject
 *     dictionary, and a cloned page dictionary; the original image, content
 *     stream, resources and other pages stay in the graph and are written
 *     unchanged. Every unselected draw keeps its original image object (same
 *     resource name on the original resource dictionary or the cloned
 *     dictionary) and all other content bytes are preserved.
 *   - Written output is rebuilt as PDF 1.7 with deterministic renumbering.
 *     Like merge/split it does not carry root outlines, form fields or tagged
 *     structure; when present, `pdf/compose_structure_dropped` is reported as
 *     a warning. Page-level dictionaries, resources, content, annotations
 *     and other reachable page objects are preserved. Encrypted sources are
 *     rejected at open.
 *
 * Like the rest of the PDF writer the editor is not thread-safe; use one
 * editor per thread. All returned draw records and string/pixel pointers are
 * borrowed from the editor and stay valid until the next mutating call
 * (`qw_pdf_edit_grayscale`) or `qw_pdf_edit_close`.
 *
 * Stable report codes on failure:
 *   pdf/edit_invalid_argument    null argument or bad out pointer
 *   pdf/edit_not_found           invalid draw instance id / index
 *   pdf/edit_encrypted           source is encrypted
 *   pdf/edit_open_failed         the source is not a usable PDF (the parser's
 *                                own more specific error code is retained when
 *                                it reported one)
 *   pdf/edit_content_unsupported direct content is not a stream or an array
 *                                of streams
 *   pdf/edit_image_unsupported   the image cannot be decoded/edited as 8-bit
 *                                DeviceRGB/DeviceGray samples
 *   pdf/edit_decode_failed       decoding produced the wrong number of
 *                                samples or failed after support checks
 *   pdf/edit_no_pages            writing a document with no pages
 *   pdf/edit_write_failed        the serializer or sink failed
 *   internal/out_of_memory       allocation failure
 */

#include <stddef.h>
#include <stdint.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf_layout.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct QwPdfEdit QwPdfEdit;

/* Instance ids pack the 0-based page and the per-page image-draw order. They
 * stay stable across edits because edits never reorder or add/remove draws. */
#define QW_PDF_EDIT_DRAW_ID(page_index, draw_index)                          \
    ((((uint64_t)(page_index)) << 32) | (uint64_t)(uint32_t)(draw_index))

typedef struct QwPdfEditDraw {
    uint64_t instance_id;      /* QW_PDF_EDIT_DRAW_ID(page_index, draw_index) */
    size_t page_index;         /* 0-based page order */
    size_t draw_index;         /* 0-based image-draw order on that page */
    size_t content_index;      /* index in a /Contents array, 0 for one stream */
    size_t content_offset;     /* byte offset of the /Name token in the decoded
                                * content stream `content_object` */
    size_t operator_offset;    /* byte offset of the `Do` operator token in
                                * the same decoded content stream */
    long long page_object;     /* page dictionary object number */
    long long contents_object; /* /Contents container: stream or array object
                                * number; 0 for a direct array */
    long long content_object;  /* stream object containing this draw */
    long long resources_object;/* page resource dictionary object number; 0 if
                                * direct or absent */
    long long xobject_dict_object; /* /XObject dictionary object number; 0 if
                                    * direct or absent */
    long long image_object;    /* image XObject object number */
    const char *resource_name; /* decoded /Name operand of the Do operator */
    uint32_t width;            /* image pixels */
    uint32_t height;
    int bits_per_component;    /* from /BitsPerComponent (8 when editable) */
    int components;            /* 1 = DeviceGray, 3 = DeviceRGB, 0 unknown/other */
    const char *color_space;   /* canonical name when recognised, else the
                                * declared name or "unknown" */
    size_t shared_draw_count;  /* direct draws in the document referencing the
                                * same image object number */
    size_t shared_page_count;  /* distinct pages with such a draw */
    int editable;              /* 1 when grayscale/pixel read is supported */
    const char *unsupported_reason; /* NULL when editable; stable short reason */
} QwPdfEditDraw;

/* Describes the copy-on-write objects created by one successful edit. */
typedef struct QwPdfEditChange {
    uint64_t instance_id;
    char new_resource_name[160]; /* resource name bound to the new image in the
                                  * cloned /XObject dictionary; for plain
                                  * original tokens it is chosen at the same
                                  * byte length so later content bytes and text
                                  * source offsets do not shift */
    long long new_page_object;      /* cloned page dictionary */
    long long new_image_object;     /* new image XObject */
    long long new_content_object;   /* clone of the content stream containing
                                     * the edited Do */
    long long new_contents_object;  /* new /Contents value: same as
                                     * new_content_object for one stream, or
                                     * the new array object for an array */
    long long new_resources_object; /* cloned page resource dictionary */
    long long new_xobject_dict_object; /* cloned /XObject dictionary */
    size_t content_offset;          /* offset of the rewritten token in the
                                     * new content stream */
} QwPdfEditChange;

/*
 * Opens an unencrypted PDF from memory. The input bytes are copied into the
 * editor's arena; the caller may release them after return. `limits` may be
 * NULL for defaults. On failure *out_edit is NULL and `report` (when non-NULL)
 * carries the diagnostic.
 */
QW_API QwStatus qw_pdf_edit_open(const uint8_t *data, size_t size,
                                 const QwLimits *limits, QwReport *report,
                                 QwPdfEdit **out_edit);

/* Releases an editor and everything it owns. NULL is accepted. */
QW_API void qw_pdf_edit_close(QwPdfEdit *edit);

QW_API size_t qw_pdf_edit_page_count(const QwPdfEdit *edit);

/* Total direct image draws in page-major, per-page draw order. */
QW_API size_t qw_pdf_edit_draw_count(const QwPdfEdit *edit);

QW_API size_t qw_pdf_edit_page_draw_count(const QwPdfEdit *edit,
                                          size_t page_index);

/* Reads one draw by its global enumeration index (0..draw_count-1) or by its
 * stable instance id. `out_draw` is overwritten on success. */
QW_API QwStatus qw_pdf_edit_draw_at(const QwPdfEdit *edit, size_t index,
                                    QwPdfEditDraw *out_draw);
QW_API QwStatus qw_pdf_edit_find_draw(const QwPdfEdit *edit,
                                      uint64_t instance_id,
                                      QwPdfEditDraw *out_draw);

/*
 * Returns decoded 8-bit samples for a draw's current image object:
 * width*height bytes for DeviceGray (one sample per pixel) or
 * width*height*3 bytes for DeviceRGB (R,G,B per pixel), top-down, tight rows.
 * The pointer is borrowed until the next mutating call or close. Unsupported
 * image kinds return QW_STATUS_ERR_UNSUPPORTED with pdf/edit_image_unsupported.
 * On failure *out_pixels is NULL and *out_pixel_size is 0.
 */
QW_API QwStatus qw_pdf_edit_read_pixels(const QwPdfEdit *edit,
                                        uint64_t instance_id,
                                        const uint8_t **out_pixels,
                                        size_t *out_pixel_size,
                                        QwReport *report);

/*
 * Applies grayscale to exactly one draw. On success the editor is updated in
 * place with copy-on-write objects only for the selected draw/page; the
 * original image/content/resources objects remain for all unselected draws
 * and pages. `out_change` may be NULL. Draw ids and enumeration order do not
 * change. On any failure the editor is unchanged and no output is produced.
 */
QW_API QwStatus qw_pdf_edit_grayscale(QwPdfEdit *edit, uint64_t instance_id,
                                      QwPdfEditChange *out_change,
                                      QwReport *report);

/*
 * Serializes the whole editor document into `sink`. The PDF is fully built
 * and validated in memory before one write to the sink; serialization and
 * sink failures leave nothing written on a fresh sink. `report` receives
 * composition limitation warnings (for example outlines/form fields/tagged
 * structure) and metrics. The editor is not modified and may still be used
 * or written again.
 */
QW_API QwStatus qw_pdf_edit_write(const QwPdfEdit *edit, QwSink *sink,
                                  QwReport *report);

/* ========================================================================
 * PDF-D2: retained page text layout plus PDF-native source mapping
 * ========================================================================
 *
 * qw_pdf_edit_text_snapshot() runs the package's existing layout producer
 * (qw_pdf_layout_extract_page) over the current editor document/page and
 * returns an independent, read-only snapshot containing:
 *
 *   - the complete, self-contained QwPdfLayoutSnapshot produced by the
 *     package (scopes, fonts, sources, glyphs, clusters, Unicode pool, all
 *     geometry/flags/mapping sources/confidence and decoded scope content);
 *     query it with qw_pdf_layout_* via qw_pdf_edit_text_snapshot_layout();
 *   - one native scope map per layout scope: page object, /Contents
 *     container/streams (array-safe), Form object/generation/name and
 *     /Resources//Matrix provenance, the resources dictionary actually used
 *     (direct, page-tree inherited or Form-inherited) and explicit unresolved
 *     reasons;
 *   - one native font map per layout font: the Font dictionary it came from
 *     (scope/resource-resolved), and, when present, Type0 DescendantFont,
 *     /ToUnicode, FontDescriptor and the resolved /FontFile, /FontFile2 or
 *     /FontFile3 stream object; absent/unresolved links have concrete
 *     reasons and object number 0 rather than a guessed number;
 *   - a byte-offset locator for each scope: a logical offset in the layout
 *     scope's decoded content is mapped to a concrete /Contents stream (index
 *     and object) plus in-stream offset. Root page content is the producer's
 *     concatenation of each decoded /Contents stream followed by one LF
 *     separator (the existing page->content convention); locations falling on
 *     such a separator or at content end are reported with is_data == 0 and
 *     in_separator / at_content_end set. Form scopes map to their Form stream.
 *   - the producer warnings that were raised during this extraction (for
 *     example pdf/layout_extract/complex_fallback) and a matching flags bit,
 *     independently of whether the caller passed a QwReport.
 *
 * Ownership and lifetime
 * ----------------------
 * - A QwPdfEditTextSnapshot is opaque, immutable and self-contained. It owns
 *   the retained layout snapshot, all mapping records and every string they
 *   borrow. It never references the editor, its QwPdfDocument, an arena or a
 *   caller buffer. It remains readable after D1 edits, write-back, or further
 *   text-snapshot calls; release it with
 *   qw_pdf_edit_text_snapshot_release(). A later text snapshot reflects the
 *   editor's current revision (after a D1 edit).
 * - Strings and pointers returned in map/warning records are borrowed from
 *   the text snapshot and are valid until its release. Records are filled by
 *   copy; the caller owns only the output structs.
 * - The layout returned by qw_pdf_edit_text_snapshot_layout() is borrowed from
 *   the text snapshot (lifetime until its release); callers may
 *   qw_pdf_layout_snapshot_retain() it if they need it longer. Use the
 *   existing qw_pdf_layout_* accessors and qw_pdf_layout_snapshot_validate().
 * - The snapshot's page text is read-only. There is no text replacement,
 *   insertion, deletion or reordering API in this slice (D3); image edits do
 *   not rewrite text, strings, fonts or font programs.
 *
 * Empty vs failure
 * ----------------
 * - A valid page with no text returns QW_STATUS_OK with a non-NULL snapshot
 *   whose info.status == QW_PDF_EDIT_TEXT_STATUS_EMPTY, layout == NULL, all
 *   layout/mapping counts == 0 and warning pdf/edit_text_empty. No glyph,
 *   source or cluster is fabricated.
 * - Other producer failures (allocation/resource/internal) return the
 *   producer's non-OK status (or pdf/edit_text_extract_failed when it had no
 *   code) with *out_snapshot == NULL and a QwReport error; no partial mapping
 *   is published. A failed qw_pdf_layout_snapshot_validate() is reported as
 *   pdf/edit_text_validate_failed. Bad arguments or an out-of-range page fail
 *   before any extraction with pdf/edit_invalid_argument /
 *   pdf/edit_page_out_of_range and never change the editor, other pages or
 *   earlier snapshots.
 * - Producer warnings (including complex-layout fallback: base horizontal/
 *   vertical layout returned instead of a partial complex refinement) are
 *   preserved in the caller's report and copied into the snapshot. D2 does
 *   not claim complete shaping for such fallback pages.
 */

typedef enum QwPdfEditTextStatus {
    QW_PDF_EDIT_TEXT_STATUS_OK = 0,
    QW_PDF_EDIT_TEXT_STATUS_EMPTY = 1
} QwPdfEditTextStatus;

#define QW_PDF_EDIT_TEXT_FLAG_COMPLEX_FALLBACK (1u << 0)
#define QW_PDF_EDIT_TEXT_FLAG_EMPTY (1u << 1)
#define QW_PDF_EDIT_TEXT_FLAG_WARNINGS (1u << 2)

#define QW_PDF_EDIT_TEXT_WARNING_EMPTY "pdf/edit_text_empty"
#define QW_PDF_EDIT_TEXT_ERROR_EXTRACT_FAILED "pdf/edit_text_extract_failed"
#define QW_PDF_EDIT_TEXT_ERROR_VALIDATE_FAILED "pdf/edit_text_validate_failed"
#define QW_PDF_EDIT_TEXT_ERROR_OFFSET_UNMAPPED "pdf/edit_text_offset_unmapped"
#define QW_PDF_EDIT_TEXT_ERROR_PAGE_RANGE "pdf/edit_page_out_of_range"

typedef struct QwPdfEditTextSnapshot QwPdfEditTextSnapshot;

typedef struct QwPdfEditTextWarning {
    const char *code;     /* borrowed; stable warning token */
    const char *message;  /* borrowed; non-empty human-readable text */
    const char *location; /* borrowed; may be NULL */
} QwPdfEditTextWarning;

typedef struct QwPdfEditTextInfo {
    QwPdfEditTextStatus status;
    uint32_t flags; /* QW_PDF_EDIT_TEXT_FLAG_* */
    size_t page_index;
    long long page_object; /* current page dict object number; 0 if unavailable */
    uint32_t scope_count;
    uint32_t font_count;
    uint32_t source_count;
    uint32_t glyph_count;
    uint32_t cluster_count;
    uint32_t unicode_count;
    size_t warning_count;
} QwPdfEditTextInfo;

/*
 * Native source of one layout scope. All object numbers are PDF-native
 * indirect object numbers from the current document (0 means "no indirect
 * object"/absent/direct according to the field's flag; it is never a guessed
 * number). For a page root scope, contents_object is the /Contents container
 * (the stream object for a single stream, or the array object; 0 for a direct
 * array) and content_stream_count is the number of decoded streams. For a
 * Form XObject scope, form_object/form_generation are the Form stream and its
 * generation, form_name is its /Name Do resource name, contents_object is 0.
 */
typedef struct QwPdfEditTextScopeMap {
    uint32_t scope_index;
    QwPdfLayoutScopeKind kind;
    uint32_t parent_scope; /* QW_PDF_LAYOUT_NO_SCOPE for the page root */
    uint32_t depth;
    size_t page_index;
    long long page_object;

    long long contents_object;  /* root: /Contents stream/array object; 0 direct */
    int contents_is_array;      /* root: /Contents resolved to an array */
    size_t content_stream_count;/* root: streams; Form: 1; other: 0 */

    long long form_object;      /* Form stream object number; 0 for page root */
    long long form_generation;
    const char *form_name;      /* Form /Name Do resource name; NULL otherwise */

    /* /Matrix provenance for Form scopes (layout matrix is copied below). */
    int form_matrix_present;    /* -1 unknown, 0 absent/identity, 1 present */
    int form_matrix_direct;     /* 1 when Matrix is a direct array */
    long long form_matrix_object; /* Matrix array object number; 0 direct/absent */
    QwPdfLayoutMatrix form_matrix; /* same value as the layout scope */

    /* Resource dictionary actually used by this scope. */
    long long resources_object; /* 0 for a direct dictionary or when unknown */
    int resources_direct;       /* 1 when the resolved resource dict is direct */
    int resources_inherited;    /* 1 when inherited (page tree or parent Form) */
    int resources_known;        /* 1 when a dictionary was resolved */

    int content_mapped;         /* 1 when qw_pdf_edit_text_locate can map offsets */
    const char *content_reason; /* borrowed reason when content_mapped == 0 */
    const char *resources_reason; /* borrowed reason when resources_known == 0 */
    const char *form_reason;    /* borrowed Form reason; NULL when fully mapped */
} QwPdfEditTextScopeMap;

/*
 * Native source chain of one layout font. `resolved == 0` means no Font
 * dictionary could be tied to this layout font; unresolved_reason then
 * explains why, and all object numbers are 0. `resolved == 1` names the Font
 * dictionary (font_dict_object, or 0 for a direct dict), optionally its Type0
 * DescendantFont, /ToUnicode stream, FontDescriptor dict and the resolved
 * font-program stream (font_file_object > 0 with the key that supplied it).
 * Optional links that do not exist keep object number 0; font_file_reason
 * gives a concrete reason (for example non-embedded standard fonts) whenever
 * font_file_object == 0. Layout kinds/embedding/base/family names remain on
 * the layout font record.
 */
typedef struct QwPdfEditTextFontMap {
    uint32_t font_index;
    int resolved;
    const char *unresolved_reason;
    uint32_t scope_index; /* scope whose resources supplied the Font dict; NO_INDEX if none */
    long long resources_object;
    int resources_direct;
    int resources_inherited;
    long long font_dict_object;
    long long descendant_object;
    const char *font_dict_base_font;   /* actual /BaseFont value, borrowed */
    const char *descendant_base_font;  /* actual descendants' /BaseFont, borrowed */
    long long tounicode_object;        /* /ToUnicode stream object; 0 absent */
    long long font_descriptor_object;  /* /FontDescriptor dict object; 0 absent */
    int font_descriptor_on_descendant; /* 1 for Type0 (descriptor on descendant) */
    long long font_file_object;        /* resolved font-program stream; 0 absent */
    int font_file_kind;                /* 0 none, 1 FontFile, 2 FontFile2, 3 FontFile3 */
    const char *font_file_key;         /* "FontFile"/"FontFile2"/"FontFile3" or NULL */
    const char *font_file_reason;      /* borrowed reason when font_file_object == 0 */
} QwPdfEditTextFontMap;

/*
 * Result of mapping a logical byte offset in a layout scope's decoded content
 * to the PDF-native stream that supplied it. is_data == 1 for a byte inside a
 * decoded /Contents stream (or Form stream); stream_index/stream_object,
 * stream_offset and stream_size are then valid. Producer-inserted LF
 * separators between /Contents streams have is_data == 0, in_separator == 1;
 * logical_offset == scope content size has at_content_end == 1 and
 * is_data == 0. For Form scopes stream_index is 0 and contents_object is 0.
 */
typedef struct QwPdfEditTextLocation {
    uint32_t scope_index;
    size_t logical_offset;
    int is_data;
    int in_separator;
    int at_content_end;
    size_t stream_index;
    long long stream_object;
    long long contents_object;
    size_t stream_offset;
    size_t stream_size;
} QwPdfEditTextLocation;

/*
 * Extracts a retained layout + native source mapping for page_index (0-based)
 * from the current editor document. On entry *out_snapshot is cleared. A page
 * with text yields a snapshot; an empty-text page yields OK + EMPTY snapshot
 * (see above); failures yield non-OK, *out_snapshot NULL and a report error.
 * The editor is never modified. `report` is optional; producer warnings and
 * pdf/edit_text_empty are appended to it when supplied.
 */
QW_API QwStatus qw_pdf_edit_text_snapshot(
    const QwPdfEdit *edit, size_t page_index,
    QwPdfEditTextSnapshot **out_snapshot, QwReport *report);

/* Releases a text snapshot; NULL is accepted. */
QW_API void qw_pdf_edit_text_snapshot_release(
    QwPdfEditTextSnapshot *snapshot);

/* Borrowed complete layout snapshot, or NULL for an empty-text snapshot. */
QW_API const QwPdfLayoutSnapshot *qw_pdf_edit_text_snapshot_layout(
    const QwPdfEditTextSnapshot *snapshot);

QW_API QwStatus qw_pdf_edit_text_snapshot_info(
    const QwPdfEditTextSnapshot *snapshot, QwPdfEditTextInfo *out_info);

QW_API size_t qw_pdf_edit_text_warning_count(
    const QwPdfEditTextSnapshot *snapshot);
QW_API QwStatus qw_pdf_edit_text_warning(
    const QwPdfEditTextSnapshot *snapshot, size_t index,
    QwPdfEditTextWarning *out_warning);

/* Fill native mapping records by layout scope/font id. */
QW_API QwStatus qw_pdf_edit_text_scope_map(
    const QwPdfEditTextSnapshot *snapshot, uint32_t scope_index,
    QwPdfEditTextScopeMap *out_map);
QW_API QwStatus qw_pdf_edit_text_font_map(
    const QwPdfEditTextSnapshot *snapshot, uint32_t font_index,
    QwPdfEditTextFontMap *out_map);

/*
 * Maps a logical byte offset in a layout scope's decoded content to its
 * native stream. Returns INVALID_ARGUMENT for NULL handles/out_location or an
 * unknown scope, UNSUPPORTED/pdf/edit_text_offset_unmapped when the scope's
 * content could not be mapped, or INVALID_ARGUMENT/pdf/edit_text_offset_unmapped
 * for an offset beyond the scope's decoded content. Locator failures never
 * modify the snapshot or editor.
 */
QW_API QwStatus qw_pdf_edit_text_locate(
    const QwPdfEditTextSnapshot *snapshot, uint32_t scope_index,
    size_t logical_offset, QwPdfEditTextLocation *out_location,
    QwReport *report);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_PDF_PDF_EDIT_H */
