#ifndef QUIREWISE_PDF_PDF_EDIT_H
#define QUIREWISE_PDF_PDF_EDIT_H

/*
 * Quirewise::PdfEdit - optional PDF editing model (M3 PDF-D1).
 *
 * Built only when QUIREWISE_PDF_BUILD_EDIT=ON (target Quirewise::PdfEdit,
 * default OFF). The default PDF library, its public headers, exported symbols
 * and ABI are unchanged when the option is off.
 *
 * PDF-D1 imports an unencrypted PDF from memory into the parsed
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
 *     can decode, including predictors).  1/2/4-bit DeviceGray images are
 *     also editable as an expanded 8-bit Gray view (packed rows unpacked and
 *     samples scaled linearly onto 0..255: 1-bit 0/255, 2-bit 0/85/170/255,
 *     4-bit multiples of 17; 1-bit DeviceGray may instead use CCITTFaxDecode,
 *     with /BlackIs1 accepted without flip and EncodedByteAlign/DamagedRows
 *     rejected).  1/2/4/8-bit /Indexed images with a DeviceRGB PLTE lookup
 *     (string or stream, no index above hival) expand to 8-bit RGB.  Draws
 *     report bits_per_component=8 and components 1 or 3 (Indexed expands to
 *     RGB); the original stream stays untouched until a replacement writes
 *     8-bit.  Image masks, soft masks, `/Mask`/`/Decode`, 16-bit, low-bit
 *     non-Gray, other colour spaces (CMYK, ICCBased, Indexed outside the rule),
 *     unsupported payloads (JPX/JBIG2, DCT outside 8-bit, CCITT outside 1-bit
 *     Gray) stay enumerable with editable==0 and a concrete unsupported_reason;
 *     reading/editing them returns pdf/edit_image_unsupported unchanged.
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
 * (`qw_pdf_edit_grayscale`, `qw_pdf_edit_replace_draw_rgba8`,
 * `qw_pdf_edit_delete_draw`, `qw_pdf_edit_replace_all_rgba8`,
 * `qw_pdf_edit_undo`, `qw_pdf_edit_redo`) or `qw_pdf_edit_close`.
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

/* Instance ids pack the 0-based page and a stable per-page image-draw slot.
 * Slots are assigned in current draw order when an editor is opened. Within
 * one editor session a surviving draw keeps its slot/id across grayscale,
 * replace, replace-all, deletion of another draw, and undo/redo. Deleting a
 * draw removes only its slot from enumeration; remaining draw_index values
 * may therefore have gaps, while qw_pdf_edit_draw_at() remains dense over
 * live draws. Writing and reopening assigns fresh densely-ordered slots from
 * the remaining draws because the PDF format stores no editor-slot ids. */
#define QW_PDF_EDIT_DRAW_ID(page_index, draw_index)                          \
    ((((uint64_t)(page_index)) << 32) | (uint64_t)(uint32_t)(draw_index))

typedef struct QwPdfEditDraw {
    uint64_t instance_id;      /* QW_PDF_EDIT_DRAW_ID(page_index, draw_index) */
    size_t page_index;         /* 0-based page order */
    size_t draw_index;         /* stable 0-based per-page draw slot; after a
                                * deletion of another draw this can be a gap */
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

/* Describes the copy-on-write objects created by one successful single-draw
 * edit (grayscale, replace). For deletion new_image_object is 0 and
 * new_resource_name is empty; the other new_* objects describe the cloned
 * page/resource/content objects. */
typedef struct QwPdfEditChange {
    uint64_t instance_id;
    char new_resource_name[160]; /* resource name bound to the new image in the
                                  * cloned /XObject dictionary; for plain
                                  * original tokens it is chosen at the same
                                  * byte length so later content bytes and text
                                  * source offsets do not shift */
    long long new_page_object;      /* cloned page dictionary */
    long long new_image_object;     /* new image XObject; 0 for delete */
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
 * 1/2/4-bit DeviceGray sources are expanded to this 8-bit Gray view (row
 * padding bits ignored, samples scaled to 0..255) and the pointer owns the
 * expanded bytes in the edit arena; the packed source stream is unchanged.
 * Unfiltered samples and DCTDecode (JPEG) 8-bit DeviceGray/DeviceRGB images
 * (decoded through the public quirewise-jpeg decoder) are supported; see
 * qw_pdf_edit_replace_draw_image8() for the exact DCT editability rule.
 * The pointer is borrowed until the next mutating call or close. Unsupported
 * image kinds return QW_STATUS_ERR_UNSUPPORTED with pdf/edit_image_unsupported
 * (a structurally editable DCT image with an invalid/mismatched JPEG payload
 * fails with pdf/edit_decode_failed instead). On failure *out_pixels is NULL
 * and *out_pixel_size is 0.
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
 * change; a successful edit adds one undoable history revision. On any
 * failure the editor and history are unchanged and no output is produced.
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
 *   caller buffer. It remains readable after D1/D3 edits, undo/redo,
 *   write-back, or further
 *   text-snapshot calls; release it with
 *   qw_pdf_edit_text_snapshot_release(). A later text snapshot reflects the
 *   editor's current revision (after a D1/D3 edit or undo/redo).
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

/* ========================================================================
 * PDF-D3A: replace/delete draw, shared replace-all, bounded history
 * ========================================================================
 *
 * All write operations below are copy-on-write and validate fully before
 * committing. A failed call leaves every REACHABLE document page, resource,
 * content stream, draw enumeration entry, current revision, undo/redo history
 * state and previously returned text snapshot unchanged; no partial output is
 * produced. A successful call creates exactly one new history revision.
 *
 * Deferred object registration (P3 fix): newly created copy-on-write objects
 * are batched without touching the parsed document. The commit helper
 * registers the batch only after the replacement page content has been
 * decoded, post-edit revision state captured, history capacity reserved and
 * enough object-table capacity reserved for the batch; that final reserve can
 * fail before any registration/apply, while registration itself cannot fail.
 * Therefore ordinary validation, format, image, resource-name, history and
 * RGBA failures - and OOM failures during page building, content capture or
 * history/capacity reservation - leave no new object-table entries, no page /
 * history mutation and no partial output. D3B qw_pdf_edit_open_project()
 * discards the whole replay editor on failure, so no editor is returned.
 *
 * Replace one draw
 * ----------------
 * qw_pdf_edit_replace_draw_rgba8() accepts a caller-owned top-down, tight
 * 8-bit RGBA8 pixel block (`QwPdfEditRgba8`) for one existing draw. Its
 * width and height must equal the draw's image dimensions; every alpha byte
 * must be 255. Both are checked before any mutation: a size mismatch reports
 * pdf/edit_size_mismatch (INVALID_ARGUMENT), a non-opaque pixel reports
 * pdf/edit_alpha_not_opaque (UNSUPPORTED), and a width*height*4 overflow
 * reports pdf/edit_rgba_overflow (RESOURCE_LIMIT). No alpha is dropped
 * silently, no soft mask is synthesized and no JPEG is created: the new
 * image is an unfiltered 8-bit DeviceRGB XObject (three RGB bytes per pixel).
 * The target page/resources/XObject dict/content stream are cloned exactly
 * as for grayscale; ONLY the target draw is rebound via a fresh resource
 * name of exactly the original token's byte length (one-character names are
 * supported from the 62-char A-Za-z0-9 set, and broader base62 candidates
 * cover longer names), so text-source offsets and all non-image content
 * bytes stay fixed. If no fresh same-length name exists (for example all
 * candidates are already used, or the decoded token name is longer than 159
 * characters), the operation fails BEFORE any mutation with RESOURCE_LIMIT /
 * pdf/edit_resource_name_unavailable; it never falls back to a different-
 * length name and never shifts content length or text offsets. The original
 * image object and every unselected draw/page remain intact. `out_change`
 * may be NULL and otherwise has the same meaning as for grayscale. This
 * operation also works when the target image was originally DeviceGray (the
 * new image is DeviceRGB).
 *
 * Delete one draw
 * ---------------
 * qw_pdf_edit_delete_draw() removes one draw's visible painting without
 * decoding its image, so it is allowed for any enumerated direct draw
 * (including an unsupported image kind). Only the target `/Name Do`
 * instruction bytes are replaced with equal-length spaces; all surrounding
 * text/graphics operators, q/Q pairs, resources and bytes remain identical
 * and all source/content offsets are preserved. The target page dictionary,
 * resources/XObject dictionaries and content stream (and array, if any) are
 * cloned; no XObject entry is removed (an unused entry may remain, which is
 * valid and keeps old image objects reachable), and unselected draws/pages
 * keep original objects. `out_change` (optional) reports the cloned
 * page/content/resources objects with new_image_object == 0 and an empty
 * new_resource_name; content_offset is the neutralized token's offset.
 *
 * In-session id rule after deletion: the target's slot disappears; every
 * surviving draw keeps its original `instance_id`/`draw_index` (so gaps can
 * appear). `qw_pdf_edit_draw_count()`/`page_draw_count()` count live draws,
 * `draw_at()` is dense over live draws in page-major/ascending-slot order,
 * and `find_draw()` rejects the deleted id until undo restores it. Writing
 * and reopening recomputes dense slots from the remaining draws (the PDF has
 * no editor-slot metadata), so reopen ids follow the reopened enumeration.
 *
 * Replace ALL references to an image object (shared preservation)
 * ---------------------------------------------------------------
 * qw_pdf_edit_replace_all_rgba8() uses a draw instance to locate its image
 * object and applies the same RGBA8 rules/dimensions to EVERY enumerated
 * direct draw in the document whose `image_object` equals that object. It
 * validates all affected draws (editable, same width/height, RGBA size/alpha)
 * before any mutation; if any check fails, nothing changes. On success one
 * fresh DeviceRGB image XObject is created and shared by all affected draws
 * (no per-draw image copies). Each affected page gets one cloned page
 * dictionary/resources/XObject dictionary and cloned content stream(s); for
 * each distinct affected resource token (name + token length) a fresh
 * same-length resource name is added to the cloned XObject dict, bound to the
 * one new image object, and every affected draw's `/Name Do` token is
 * rewritten to its fresh name. If any distinct affected token has no fresh
 * same-length name (same rules as single replace), replace-all rejects
 * before any mutation with RESOURCE_LIMIT /
 * pdf/edit_resource_name_unavailable. The old resource entries remain bound
 * to the old image object, so the old image bytes/object and any
 * non-enumerated users (for example Form XObjects) are preserved; no other
 * draws/pages or text bytes/offsets change. All affected pages commit
 * atomically as one history revision. `out_info` (optional) reports the
 * old/new image objects, affected draw/page counts and the resulting
 * revision.
 *
 * Bounded linear history and revision semantics
 * ----------------------------------------------
 * Every successful grayscale/replace/delete/replace-all creates one linear
 * revision state; failed operations do not enter history. The initial
 * opened state has revision 0 (next_revision 1). A new successful edit gets
 * the next monotonically increasing revision id (even after an undo); undo
 * and redo move the current state to the previous/next stored revision and
 * report that state's revision id again. A new edit after undo discards the
 * redo branch (redo_depth becomes 0); undo/redo at an end returns
 * QW_STATUS_ERR_EMPTY with pdf/edit_history_empty and changes nothing.
 * History is bounded to at most history_limit undoable steps: at most
 * history_limit+1 states are kept (default QW_PDF_EDIT_HISTORY_DEFAULT_LIMIT,
 * hard maximum QW_PDF_EDIT_HISTORY_MAX_LIMIT). When a new edit exceeds the
 * bound, the oldest state is reclaimed; the caller report receives warning
 * pdf/edit_history_truncated and history_info.dropped_state_count increases.
 * qw_pdf_edit_set_history_limit() may lower/raise the bound (0 disables
 * undo; > maximum reports pdf/edit_history_limit + RESOURCE_LIMIT); lowering
 * it trims oldest/redo states without failing. Restoring a revision restores
 * page dict/resources objects, content bytes, draw enumeration and D2 text
 * semantics for that revision; already-returned independent text snapshots
 * and caller-owned data remain readable and are never invalidated.
 *
 * Persistence gap (explicit): history/redo and revision ids are IN-MEMORY
 * only. Writing the current PDF and reopening it yields the current image,
 * text and editing state, editable again, but history starts fresh at
 * revision 0; cross-process undo/redo or an edit-journal format is NOT
 * implemented in D3A and is not claimed.
 */

#define QW_PDF_EDIT_HISTORY_DEFAULT_LIMIT 8u
#define QW_PDF_EDIT_HISTORY_MAX_LIMIT 64u
#define QW_PDF_EDIT_HISTORY_TRUNCATED_WARNING "pdf/edit_history_truncated"
#define QW_PDF_EDIT_HISTORY_EMPTY_ERROR "pdf/edit_history_empty"
#define QW_PDF_EDIT_HISTORY_LIMIT_ERROR "pdf/edit_history_limit"
#define QW_PDF_EDIT_RGBA_OVERFLOW_ERROR "pdf/edit_rgba_overflow"
#define QW_PDF_EDIT_ALPHA_ERROR "pdf/edit_alpha_not_opaque"
#define QW_PDF_EDIT_SIZE_ERROR "pdf/edit_size_mismatch"
#define QW_PDF_EDIT_RESOURCE_NAME_ERROR "pdf/edit_resource_name_unavailable"

/* Caller-owned opaque RGBA8 pixel block for replace/replace-all. Pixels are
 * top-down, tight rows, four bytes per pixel (R,G,B,A in memory order), and
 * `size` must be exactly width*height*4. Every alpha byte must be 255. */
typedef struct QwPdfEditRgba8 {
    uint32_t width;
    uint32_t height;
    const uint8_t *pixels;
    size_t size;
} QwPdfEditRgba8;

typedef struct QwPdfEditReplaceAllInfo {
    uint64_t instance_id;       /* caller's target draw id */
    long long old_image_object; /* old image object identified by target */
    long long new_image_object; /* the one new shared image XObject */
    size_t affected_draw_count; /* enumerated direct draws rebound */
    size_t affected_page_count; /* pages cloned/updated atomically */
    uint64_t revision;          /* revision created by this operation */
} QwPdfEditReplaceAllInfo;

typedef struct QwPdfEditHistoryInfo {
    size_t history_limit;      /* max undoable steps (default 8, max 64) */
    size_t undo_depth;         /* available undo steps (can_undo if > 0) */
    size_t redo_depth;         /* available redo steps (can_redo if > 0) */
    size_t state_count;        /* stored checkpoints incl. current */
    uint64_t revision;         /* current state's revision id */
    uint64_t next_revision;    /* revision id next successful edit will get */
    size_t dropped_state_count;/* oldest states reclaimed by the bound/setter */
    size_t cleared_redo_count; /* redo states discarded by new edits/setter */
} QwPdfEditHistoryInfo;

/*
 * Replaces exactly one draw with the caller's opaque RGBA8 block (same
 * dimensions), creates one DeviceRGB image XObject, COW page/resources/
 * content, and adds one history revision. `out_change` may be NULL.
 * Failures: pdf/edit_invalid_argument (NULL handles/dims/buffer),
 * pdf/edit_rgba_overflow, pdf/edit_size_mismatch, pdf/edit_alpha_not_opaque,
 * pdf/edit_not_found, pdf/edit_image_unsupported, pdf/edit_content_unsupported,
 * pdf/edit_decode_failed, internal/out_of_memory; none change the editor.
 */
QW_API QwStatus qw_pdf_edit_replace_draw_rgba8(
    QwPdfEdit *edit, uint64_t instance_id, const QwPdfEditRgba8 *rgba,
    QwPdfEditChange *out_change, QwReport *report);

/*
 * ALG3 alpha/SMask slice: replaces one draw with an RGBA8 block of the same
 * dimensions, accepting any alpha.  If every alpha byte is 255 this behaves
 * exactly like qw_pdf_edit_replace_draw_rgba8() (DeviceRGB, no SMask, journal
 * event 2).  If any alpha is not 255, the replacement is an unfiltered 8-bit
 * DeviceRGB image XObject plus an unfiltered 8-bit DeviceGray /SMask image
 * XObject whose samples are the alpha bytes (PDF SMask convention: 0 fully
 * transparent, 255 opaque); RGB bytes are stored unchanged with straight
 * alpha (no premultiplication, no colour conversion).  The draw is rebound
 * through the same fresh same-length resource name; page/resources/content
 * are COW-cloned exactly as for replace_draw_rgba8, one history revision is
 * added and the project journal records event 10 so undo/redo/save/reopen
 * replay preserve the SMask.  The original image object and all unselected
 * draws/pages remain intact.  A target image that already carries /SMask is
 * accepted by this alpha API (the caller supplies the complete new RGB +
 * alpha pixels); the old opaque grayscale/replace APIs keep rejecting such
 * targets as before.  An opaque block supplied to this alpha API for an
 * existing /SMask target replaces it with a plain DeviceRGB image (removing
 * the SMask) and records event 10 so replay removes it as well.
 * Failures: pdf/edit_invalid_argument, pdf/edit_rgba_overflow,
 * pdf/edit_size_mismatch, pdf/edit_not_found, pdf/edit_image_unsupported,
 * pdf/edit_content_unsupported, pdf/edit_resource_name_unavailable,
 * pdf/edit_decode_failed, internal/out_of_memory; none change the editor.
 */
QW_API QwStatus qw_pdf_edit_replace_draw_rgba8_alpha(
    QwPdfEdit *edit, uint64_t instance_id, const QwPdfEditRgba8 *rgba,
    QwPdfEditChange *out_change, QwReport *report);

/* Explicit 8-bit DeviceGray (+ optional SMask) replacement block.  `gray`
 * holds width*height tight gray samples; `alpha` may be NULL for an opaque
 * image or must hold width*height alpha samples. */
typedef struct QwPdfEditGray8Alpha {
    uint32_t width;
    uint32_t height;
    const uint8_t *gray;
    size_t gray_size;   /* must equal width*height */
    const uint8_t *alpha; /* NULL = opaque; else width*height alpha samples */
    size_t alpha_size;  /* 0 when alpha is NULL, else width*height */
} QwPdfEditGray8Alpha;

/*
 * ALG3 R1 Gray-preserving replacement (same dimensions): writes an
 * unfiltered 8-bit DeviceGray
 * image (same resource-name/COW rules) and, when alpha is non-NULL and not
 * all 255, an unfiltered 8-bit DeviceGray /SMask.  Opaque input removes any
 * SMask on an existing-SMask target; targets carrying /SMask are accepted
 * with caller-supplied gray+alpha (old opaque/gray APIs keep rejecting
 * them).  Journal event 11 stores width*height gray bytes, optionally
 * followed by width*height alpha bytes, so undo/redo/save/reopen replay
 * preserves DeviceGray and the SMask.  Failures leave the editor unchanged.
 */
QW_API QwStatus qw_pdf_edit_replace_draw_gray8_alpha(
    QwPdfEdit *edit, uint64_t instance_id, const QwPdfEditGray8Alpha *gray,
    QwPdfEditChange *out_change, QwReport *report);

/*
 * ALG3 R2 resized Gray-preserving replacement: same validation, output
 * colour/SMask rules and journal event 11 payload as
 * qw_pdf_edit_replace_draw_gray8_alpha(), but gray->width/height may differ
 * from the target draw's dimensions.  Same dimensions behave identically to
 * the same-size API.  When dimensions differ, the new image keeps the
 * original page-space pixel scale and placement centre: the cloned content
 * replaces the draw as
 *   q sx 0 0 sy 0.5*(1-sx) 0.5*(1-sy) cm <fresh-name> Do Q
 * where sx = new_width/old_width and sy = new_height/old_height (the wrapper
 * acts on the image unit square before the existing CTM; the centre of the
 * placed quad is unchanged, so a larger rotated scan canvas is not scaled
 * down or cropped by this API).  The fresh resource name is the same length
 * as the original token; the page /MediaBox, /CropBox, /Rotate, /UserUnit,
 * resources of other objects and every other draw/page remain unchanged, and
 * no page is flattened.  Stable draw-slot offsets are migrated across the
 * inserted wrapper; out_change->content_offset is the shifted offset of the
 * replaced draw.  The page-content text the wrapper wraps is not rewritten
 * beyond the selected /Name Do instruction.
 *
 * Journal event 11 stores the new width/height and the width*height (or
 * 2*width*height) gray payload; project replay calls this resized path when
 * the stored dimensions differ from the current draw, so undo/redo/save/reopen
 * reconstruct the wrapper deterministically.  Older readers that only know
 * the same-size event-11 path fail closed on replay (they reject the size
 * mismatch) rather than silently misplacing the image.  All failures are
 * atomic and use the same stable codes as the same-size API, plus
 * pdf/edit_size_mismatch when the placement prefix/matrix cannot be
 * represented; none change the editor/history/output.
 */
QW_API QwStatus qw_pdf_edit_replace_draw_gray8_alpha_resized(
    QwPdfEdit *edit, uint64_t instance_id, const QwPdfEditGray8Alpha *gray,
    QwPdfEditChange *out_change, QwReport *report);

/*
 * ALG3 embedded-image rewrite through the public image interfaces.
 *
 * DCTDecode (JPEG) images whose declared /ColorSpace is DeviceGray or
 * DeviceRGB, /BitsPerComponent 8, with no /SMask, /Mask or /Decode and whose
 * filter chain is zero or more supported lossless wrappers (ASCII85/ASCIIHex/
 * RunLength/LZW/Flate) followed by DCTDecode are now editable reads: the
 * wrapper stages are stripped, the payload is decoded by the standalone
 * quirewise-jpeg decoder (qwjpeg_decode_image), and the decoded samples must
 * match the declared width/height/components exactly.  JPEG APP1/Exif
 * metadata (including an EXIF Orientation tag, e.g. 6 = rotate 90 CW) has no
 * PDF image semantics: the decoder skips it and the editor never rotates or
 * flips the stored sample grid for it; read/scan/apply use the stored
 * orientation only (fixture scan-exif-gray.pdf pins Orientation=6 against
 * the untagged reference).  JPEG/JPX/JBIG2 and CCITT outside their rules,
 * palette/ICC/CMYK colour and 16-bit samples are
 * still reported unsupported by the draw descriptor and read_pixels.
 * 1/2/4/8-bit DeviceGray and CCITTFaxDecode 1-bit Gray use the expanded view
 * of qw_pdf_edit_read_pixels (README lists CCITT DecodeParms policy); all
 * replacements write 8-bit XObjects and undo restores the packed source.
 *
 * qw_pdf_edit_replace_draw_image8() replaces one draw with an opaque 8-bit
 * DeviceGray (components 1) or DeviceRGB (components 3) image supplied as
 * top-down tight samples.  `encoding` selects the written image object:
 *   QW_PDF_EDIT_IMAGE_ENCODING_LOSSLESS (0): unfiltered same-as-input
 *       samples (exactly the existing lossless image representation), or
 *   QW_PDF_EDIT_IMAGE_ENCODING_JPEG (1): baseline JFIF JPEG produced by the
 *       standalone quirewise-jpeg encoder (qwjpeg_encode_rgb8, fixed quality
 *       85); this is lossy and is only allowed when allow_lossy != 0.  When
 *       allow_lossy == 0 the call is rejected with QW_STATUS_ERR_UNSUPPORTED /
 *       "pdf/edit_lossy_not_allowed" and the editor, history and original
 *       image are untouched.  Encoder failures report
 *       "pdf/edit_encode_failed" and also leave the original untouched.
 *
 * The replacement is copy-on-write for the selected draw only: a new image
 * XObject (plus SMask if an alpha API was used; this API is opaque) and a new
 * page/content/resources chain are created, the page boxes, /Rotate,
 * /UserUnit, other draws, other pages and the original image object(s) stay
 * intact even when the original image is shared by several draws or across
 * pages; the target's resource name keeps its token length.  Rotation of the
 * existing placement is unchanged (use rotate_draw for orientation changes).
 * A target draw whose image has an /SMask is accepted and replaced by the
 * plain opaque image (the old SMask is removed), mirroring the alpha APIs.
 *
 * One history revision is added and journal event 13 stores width/height,
 * the draw instance id and payload bytes [components, encoding, samples]
 * (2 + width*height*components bytes); undo/redo and project save/open replay
 * the same replacement (JPEG encoding is deterministic for identical input
 * bytes).  Older readers reject event 13 as an unknown event type (fail
 * closed).  Errors: pdf/edit_invalid_argument, pdf/edit_not_found,
 * pdf/edit_image_unsupported, pdf/edit_size_mismatch,
 * pdf/edit_lossy_not_allowed, pdf/edit_encode_failed, pdf/edit_rgba_overflow,
 * internal/out_of_memory; every failure leaves the editor, history, output
 * and original image unchanged (out_change is only written on success).
 */
#define QW_PDF_EDIT_IMAGE_ENCODING_LOSSLESS 0u
#define QW_PDF_EDIT_IMAGE_ENCODING_JPEG 1u
#define QW_PDF_EDIT_LOSSY_ERROR "pdf/edit_lossy_not_allowed"
#define QW_PDF_EDIT_ENCODE_ERROR "pdf/edit_encode_failed"

typedef struct QwPdfEditImage8 {
    size_t struct_size;      /* input: 0 or sizeof(this struct) */
    uint32_t width;
    uint32_t height;
    int components;          /* 1 DeviceGray, 3 DeviceRGB */
    const uint8_t *samples;  /* top-down tight 8-bit samples */
    size_t samples_size;     /* must equal width*height*components */
    uint32_t encoding;       /* QW_PDF_EDIT_IMAGE_ENCODING_* */
    int allow_lossy;         /* required non-zero for JPEG encoding */
} QwPdfEditImage8;

QW_API QwStatus qw_pdf_edit_replace_draw_image8(
    QwPdfEdit *edit, uint64_t instance_id, const QwPdfEditImage8 *image,
    QwPdfEditChange *out_change, QwReport *report);

/*
 * Capture-correction applicability: implemented PDF corrections are the S0
 * centre crop (scan_preview), the expanded rotated canvas
 * (scan_preview_expanded), the page-box reframe (scan_reframe_expanded),
 * document-quad perspective rectification (Vision qwv_detect_document_quad +
 * ImgProc qwimg_scan_perspective_u8, see the quad/perspective APIs below),
 * column dewarp (Vision qwv_estimate_dewarp + ImgProc
 * qwimg_scan_remap_columns_u8, see below) and an arbitrary rectangle crop
 * (scan_preview_crop/scan_apply_crop).  Vision estimates only; corrections
 * apply only when Vision state == QWV_DETECTION_FOUND (see Vision
 * docs/THRESHOLDS.md) and only to an eligible IMAGE_ONLY page with a single
 * editable 8-bit DeviceGray/DeviceRGB raster draw.  Pages with vector text,
 * annotations or multiple draws are refused by eligibility (scan.* reasons)
 * before any correction and are never flattened or lossy re-encoded:
 * preview/apply return pdf/scan_not_eligible with zeroed outputs and unchanged
 * editor/history/bytes, with no silent fallback to another correction.
 *
 * ALG3 scan eligibility (S0 foundation; read-only, no mutation): runs the
 * PDF page analysis on `page_index` and reports whether the page is a
 * conservative scan candidate: QwPdfPageClass IMAGE_ONLY, scan-candidate/
 * real-image/page-covering-image flags present, zero visible text bytes, no
 * non-empty /Annots entry (an empty array is treated as no annotations),
 * exactly one direct image draw on the page
 * and that draw editable.  The API never flattens or mutates the page.
 * `out_info->reason` is a static token: "scan.eligible",
 * "scan.page_not_image_only", "scan.not_scan_candidate",
 * "scan.no_page_covering_image", "scan.visible_text",
 * "scan.annotations_present", "scan.not_single_draw", or
 * "scan.draw_unsupported"; scan.not_scan_candidate and scan.visible_text are
 * defensive tokens (current page analysis rejects those pages earlier).  On
 * success returns QW_STATUS_OK and fills
 * *out_info (including draw_instance_id when eligible); invalid arguments,
 * out-of-range page or analysis failure return an error and leave *out_info
 * zeroed when out_info is non-NULL.
 */
typedef struct QwPdfEditScanEligibility {
    size_t struct_size;              /* input: 0 or sizeof(this struct) */
    int eligible;                    /* 1 when all S0 checks pass */
    uint32_t page_class;             /* QwPdfPageClass value */
    uint32_t flags;                  /* QwPdfPageAnalysisInfo.flags */
    uint32_t confidence;             /* QwPdfPageClassConfidence value */
    uint32_t image_count;            /* semantic real source-image paints */
    uint32_t page_covering_image_count;
    uint32_t visible_text_bytes;
    double page_image_coverage;
    uint64_t draw_instance_id;       /* single direct draw id when eligible */
    const char *reason;              /* static token, never NULL on OK */
} QwPdfEditScanEligibility;

QW_API QwStatus qw_pdf_edit_scan_eligibility(
    QwPdfEdit *edit, size_t page_index, QwPdfEditScanEligibility *out_info,
    QwReport *report);

/*
 * ALG3 PDF scan deskew S0 (8-bit DeviceGray and DeviceRGB opaque image-only
 * pages, including 1/2/4-bit or CCITT 1-bit DeviceGray sources exposed as
 * expanded 8-bit Gray views).  Requires
 * QUIREWISE_PDF_BUILD_SCAN=ON (which in turn requires BUILD_EDIT); without
 * it detect/preview/apply return QW_STATUS_ERR_UNSUPPORTED with code
 * "pdf/scan_not_built" and leave outputs zeroed exactly as for errors.
 *
 * Scan targets are the same draws the edit model can read: 8-bit DeviceGray
 * or DeviceRGB, plus Indexed PLTE and CCITT 1-bit / 1/2/4-bit DeviceGray
 * expanded to 8-bit RGB/Gray (apply writes an 8-bit XObject), without /SMask, /Mask or /Decode;
 * filters are lossless wrappers or a final DCTDecode/JPEG or CCITTFaxDecode
 * stage decoded by the public jpeg/ccitt packages (CCITT DecodeParms is in
 * README).  qw_pdf_edit_scan_detect() runs the read-only eligibility check
 * and, when eligible, reads the single editable draw's 8-bit pixels and
 * asks Vision for a skew estimate.  SMask/Mask/Decode targets, 16-bit,
 * other non-8-bit colour, Indexed/ICCBased/CMYK, JPX/JBIG2 and CCITT
 * outside 1-bit DeviceGray stay non-editable and are rejected through the
 * eligibility reason "scan.draw_unsupported"; preview/apply return
 * pdf/scan_not_eligible without changing the editor, history or bytes.
 * DeviceGray draws feed Vision
 * pixels and asks Vision for a skew estimate.  DeviceGray draws feed Vision
 * directly; for DeviceRGB draws an 8-bit luminance proxy
 * (77*R + 150*G + 29*B + 128) >> 8 is computed per pixel for the
 * single-channel detection view (the stored image and preview pixels keep
 * all three channels).  It never mutates the page, history or output.
 * `out->eligible` repeats the eligibility result; when eligible but the draw
 * is not an 8-bit DeviceGray (components 1) or DeviceRGB (components 3)
 * draw, the call fails with QW_STATUS_ERR_UNSUPPORTED /
 * "pdf/scan_color_unsupported".
 * Otherwise it returns QW_STATUS_OK with detected=1 only when Vision state is
 * FOUND; detection_state is the numeric Vision state (0 NONE, 1
 * LOW_CONFIDENCE, 2 FOUND); reason is a static token: an eligibility reason
 * when eligible==0, otherwise "scan.detected", "scan.low_confidence" or
 * "scan.not_detected".  baseline_angle_degrees is positive when text
 * baselines descend to the right in stored top-down coordinates;
 * correction_angle_degrees = -baseline and is the clockwise ImgProc rotation.
 *
 * qw_pdf_edit_scan_preview() recomputes the same detection and returns a
 * malloc-owned, tight top-down image for the corrected draw whose layout
 * follows the target draw: width*height bytes for DeviceGray (components 1)
 * or width*height*3 bytes for DeviceRGB (components 3, RGB interleaved).
 * S0 keeps the source pixel dimensions: the full result is rotated by
 * correction_angle_degrees about the source center with ImgProc
 * qwimg_scan_rotate_u8 (bilinear, fill 255; for RGB each channel is rotated
 * independently with the same parameters and then re-interleaved), then the
 * center window of
 * source_width x source_height is cropped (crop_x/crop_y are its offsets in
 * the rotated_width x rotated_height canvas).  No page, image, history or
 * output bytes change.  Preview fails with "pdf/scan_not_eligible",
 * "pdf/scan_low_confidence" or "pdf/scan_not_detected" when the page/result
 * cannot be applied.  qw_pdf_edit_scan_preview_destroy() frees preview->pixels
 * and zeroes the structure; it is safe on NULL, zeroed, or after a failed
 * preview.  On any error the preview is all-zero with pixels == NULL.
 *
 * qw_pdf_edit_scan_apply() requires the same detected state and, after
 * building the corrected pixels, performs exactly one atomic replacement:
 * for a DeviceGray draw qw_pdf_edit_replace_draw_gray8_alpha() with
 * alpha == NULL (unfiltered 8-bit DeviceGray, same dimensions, journal event
 * 11 storing the 1x gray payload); for a DeviceRGB draw
 * qw_pdf_edit_replace_draw_image8() with lossless unfiltered RGB samples of
 * the same dimensions (journal event 13 storing the RGB payload).  Both keep
 * a same-length resource name and unchanged content bytes and replay through
 * undo/redo/save/reopen.  Apply does
 * not change the CTM, page boxes or page Rotate and does not flatten or
 * rasterize any page content; mixed pages were already rejected by
 * eligibility.  `out_change` is written only on success.  `out_info` fields
 * describe the applied result (same dimensions as the source).
 * `out_info->width`/`height` are pixel dimensions; the byte layout follows
 * the draw components.  Low
 * confidence/absent detection, ineligible pages, unsupported-colour draws, budget
 * failures and allocation failures leave the editor/history/output unchanged.
 * Every error path zeroes *out (when non-NULL); failures use
 * pdf/edit_invalid_argument, pdf/edit_not_found, pdf/scan_not_eligible,
 * pdf/scan_not_detected, pdf/scan_low_confidence, pdf/scan_color_unsupported,
 * pdf/scan_not_built, pdf/scan_resource_limit (QW_STATUS_ERR_RESOURCE_LIMIT)
 * or internal/out_of_memory.
 */
typedef struct QwPdfEditScanDetection {
    size_t struct_size;              /* input: 0 or sizeof(this struct) */
    int eligible;                    /* 1 when the eligibility checks pass */
    int detected;                    /* 1 when Vision state is FOUND */
    uint32_t detection_state;        /* 0 NONE, 1 LOW_CONFIDENCE, 2 FOUND */
    double baseline_angle_degrees;   /* positive: baselines descend right */
    double correction_angle_degrees; /* -baseline, clockwise correction */
    double confidence;               /* Vision confidence, 0 when absent */
    uint64_t ink_pixels;             /* Vision ink sample count */
    uint32_t width;                  /* direct draw pixel width */
    uint32_t height;                 /* direct draw pixel height */
    uint64_t draw_instance_id;       /* eligible direct draw; 0 when absent */
    const char *reason;              /* static token; never NULL on OK */
} QwPdfEditScanDetection;

typedef struct QwPdfEditScanPreview {
    size_t struct_size;              /* input: 0 or sizeof(this struct) */
    uint32_t detection_state;        /* numeric Vision state, 2 FOUND */
    double baseline_angle_degrees;
    double correction_angle_degrees;
    double confidence;
    uint64_t ink_pixels;
    uint64_t draw_instance_id;
    uint32_t source_width;           /* original draw dimensions */
    uint32_t source_height;
    uint32_t rotated_width;          /* expanded rotated canvas */
    uint32_t rotated_height;
    uint32_t crop_x;                 /* center-crop offset in rotated canvas */
    uint32_t crop_y;
    uint32_t width;                  /* returned pixels: == source dimensions */
    uint32_t height;
    uint8_t *pixels;                 /* malloc-owned tight samples (Gray/RGB), NULL on error */
    size_t pixels_size;              /* width * height * components (1 or 3) */
    const char *reason;              /* "scan.preview_ready"/"scan.preview_expanded_ready" */
} QwPdfEditScanPreview;

typedef struct QwPdfEditScanApplyInfo {
    size_t struct_size;              /* input: 0 or sizeof(this struct) */
    uint32_t detection_state;        /* numeric Vision state, 2 FOUND */
    double baseline_angle_degrees;
    double correction_angle_degrees;
    double confidence;
    uint64_t ink_pixels;
    uint64_t draw_instance_id;
    uint32_t width;                  /* resulting DeviceGray image dimensions */
    uint32_t height;
} QwPdfEditScanApplyInfo;

QW_API QwStatus qw_pdf_edit_scan_detect(
    QwPdfEdit *edit, size_t page_index, QwPdfEditScanDetection *out,
    QwReport *report);
QW_API QwStatus qw_pdf_edit_scan_preview(
    QwPdfEdit *edit, size_t page_index, QwPdfEditScanPreview *out,
    QwReport *report);
QW_API void qw_pdf_edit_scan_preview_destroy(QwPdfEditScanPreview *preview);
QW_API QwStatus qw_pdf_edit_scan_apply(
    QwPdfEdit *edit, size_t page_index, QwPdfEditScanApplyInfo *out_info,
    QwPdfEditChange *out_change, QwReport *report);

/*
 * ALG3 expanded-canvas scan variants (same S0 Gray/RGB eligibility/detection
 * gates as preview/apply above).  They keep the full rotated canvas instead
 * of center-cropping it back to the source dimensions:
 *
 * qw_pdf_edit_scan_preview_expanded() returns the complete rotated image in
 * the target layout (Gray: width*height bytes, RGB: width*height*3 bytes).
 * `width`/`height` are the expanded rotated
 * dimensions (equal to source dimensions when the correction angle is zero),
 * `source_width`/`source_height` still describe the original draw,
 * `crop_x`/`crop_y` are 0, and `reason` is "scan.preview_expanded_ready".
 * The rotation is ImgProc qwimg_scan_rotate_u8 (per channel for RGB) with
 * the same bilinear/fill 255/CONTINUOUS settings as the cropped preview;
 * `pixels_size` is width*height*components; nothing is mutated.
 *
 * qw_pdf_edit_scan_apply_expanded() commits the expanded pixels through
 * qw_pdf_edit_replace_draw_gray8_alpha_resized() (DeviceGray, event 11) or
 * qw_pdf_edit_replace_draw_image8() lossless RGB (event 13), both with the
 * R2 draw-local centered scale wrapper.  The new image therefore keeps the original
 * page-space pixel scale and placement center and is not scaled or cropped
 * by the writer; /MediaBox, /CropBox, /Rotate, /UserUnit and other
 * content/draws/pages are unchanged, so rendering still clips to the page
 * frame when the expanded placement is larger than that frame (an
 * explicit page-box expansion is a separate contract and is not done here).
 * `out_info->width`/`height` and the journal event 11/13 width/height are the
 * expanded dimensions; the resized event-11 / event-13 replay paths and the
 * same failure/zero-output/atomicity rules apply, and older same-size-only
 * readers fail closed on replay.  Pages with mixed text/vector content are
 * still rejected by eligibility and never flattened.
 */
QW_API QwStatus qw_pdf_edit_scan_preview_expanded(
    QwPdfEdit *edit, size_t page_index, QwPdfEditScanPreview *out,
    QwReport *report);
QW_API QwStatus qw_pdf_edit_scan_apply_expanded(
    QwPdfEdit *edit, size_t page_index, QwPdfEditScanApplyInfo *out_info,
    QwPdfEditChange *out_change, QwReport *report);

/*
 * ALG3 page-box reframe for the expanded-canvas scan contract.
 *
 * qw_pdf_edit_scan_reframe_expanded() expands the page /MediaBox (and an
 * explicit /CropBox) so that the complete placed rectangle of the single
 * eligible direct image draw fits the page frame.  It is the companion of
 * qw_pdf_edit_scan_apply_expanded(): after the expanded rotated canvas has
 * been placed through the R2 draw-local centred scale wrapper, the placed
 * rectangle is the image unit square [0,1]x[0,1] transformed by the full CTM
 * at the draw (q/Q/cm state in the current page content, including the R2
 * wrapper and user transforms) in default user space.  /Rotate and /UserUnit
 * are not changed; a viewer rotates the boxes with the page, so the placed
 * rectangle is independent of /Rotate and /UserUnit.  The page is never
 * flattened, rasterized or re-encoded: the same scan-eligibility gate as
 * preview/apply applies (IMAGE_ONLY page, covering real image, no visible
 * text, no annotations, exactly one editable direct draw) and only a COW
 * clone of the page dictionary with explicit box arrays is committed.
 * The function is pure geometry and is available in SCAN OFF builds too.
 *
 * Effective MediaBox/CropBox are resolved through the page-tree /Parent
 * chain (inherited values are included); a missing /CropBox defaults to the
 * effective MediaBox.  If the placed rectangle is already inside both boxes,
 * nothing changes: no history revision and no journal event are added and
 * `reason` is "scan.reframe_unchanged".  Otherwise exactly one history
 * revision is committed (journal event 12: page index, flags, new
 * MediaBox/CropBox; see the project wire format below) so undo/redo and
 * project save/open replay reproduce it.  /MediaBox is written when it grows;
 * when the page carries an effective /CropBox (explicit or inherited) it is
 * materialised explicitly on the cloned page dictionary with its (possibly
 * grown) values whenever a change is committed, so the written page keeps it
 * (`crop_written`=1); a page without a CropBox keeps the implicit default
 * (CropBox = MediaBox) and `crop_written`=0.  Older readers reject event 12
 * as an unknown event type (fail closed).
 *
 * On QW_STATUS_OK every field is filled: `placed_*` is the image unit-square
 * rectangle, `media_box`/`crop_box` are the effective boxes before the call,
 * `new_media_box`/`new_crop_box` the effective boxes after it,
 * `media_expanded`/`crop_expanded` say whether each effective box grew and
 * `reason` is "scan.reframe_unchanged" or "scan.reframe_ready".  On any error
 * the editor, history, page boxes and an existing output are left unchanged
 * (when out_info is non-NULL it is zeroed).  Errors: pdf/edit_invalid_argument
 * (NULL edit/out_info, bad struct_size, detached cycle-free page tree
 * overflow), pdf/scan_not_eligible (eligibility gate), pdf/edit_not_found,
 * pdf/scan_page_box_unsupported (malformed MediaBox/CropBox),
 * pdf/edit_content_unsupported or pdf/edit_decode_failed (CTM scan),
 * pdf/edit_rotate_unsupported-style content rejection from the CTM scanner,
 * pdf/scan_ctm_invalid (non-finite CTM result), internal/out_of_memory.
 */
typedef struct QwPdfEditScanReframeInfo {
    size_t struct_size;              /* input: 0 or sizeof(this struct) */
    double placed_x0;                /* image unit square in user space */
    double placed_y0;
    double placed_x1;
    double placed_y1;
    double media_box[4];             /* effective before: x0 y0 x1 y1 */
    double crop_box[4];              /* effective before (== media if absent) */
    double new_media_box[4];         /* effective after */
    double new_crop_box[4];          /* effective after */
    int media_expanded;              /* 1 when the effective MediaBox grew */
    int crop_expanded;               /* 1 when an explicit CropBox grew */
    int crop_written;                /* 1 when /CropBox was written */
    const char *reason;              /* "scan.reframe_ready"/"scan.reframe_unchanged" */
} QwPdfEditScanReframeInfo;

QW_API QwStatus qw_pdf_edit_scan_reframe_expanded(
    QwPdfEdit *edit, size_t page_index,
    QwPdfEditScanReframeInfo *out_info, QwReport *report);

/*
 * ALG3 capture correction (requires QUIREWISE_PDF_BUILD_SCAN=ON; otherwise
 * all entry points return QW_STATUS_ERR_UNSUPPORTED / "pdf/scan_not_built"
 * with zeroed outputs).  Every operation works only on the single editable
 * 8-bit DeviceGray or DeviceRGB draw of an eligible IMAGE_ONLY page (same
 * eligibility gate as scan preview/apply); pages with vector text,
 * annotations or multiple draws are refused with pdf/scan_not_eligible and
 * are never flattened.  Vision only estimates; ImgProc performs the pixel
 * mapping; apply commits one lossless replacement (Gray event 11, RGB image8
 * event 13) with the R2 centred scale wrapper when dimensions change, so
 * undo/redo and project replay reproduce it.  No operation changes the
 * original on failure; previews never mutate.  RGB is processed per channel
 * (luminance proxy for Vision, interleaved output).
 *
 * qw_pdf_edit_scan_detect_quad() runs Vision document-quad detection
 * (qwv_detect_document_quad with default QwvQuadParams).  It returns OK for
 * eligible pages and fills `detected=1` only when state == FOUND; otherwise
 * detection_state is 1 (LOW_CONFIDENCE) or 0 (NONE) and reason is
 * "scan.quad_low_confidence"/"scan.quad_not_detected".  Ineligible pages
 * return OK with eligible=0 and the eligibility reason.  corners[8] are
 * TL,TR,BR,BL x,y in source pixel coordinates; homography[9] maps the
 * canonical rect to the source quad and is only valid when detected=1.
 * Never mutates.
 *
 * qw_pdf_edit_scan_preview_perspective()/apply_perspective() warp the draw
 * with ImgProc qwimg_scan_perspective_u8 (bilinear, CONTINUOUS, fill 255)
 * using that homography into a rect_width x rect_height canvas.  Preview
 * requires state == FOUND and fails with "pdf/scan_quad_low_confidence" or
 * "pdf/scan_quad_not_detected" otherwise; success fills a QwPdfEditScanPreview
 * with width/height = rectified dimensions, rotated_width/height = rectified
 * dimensions, crop_x/crop_y = 0, baseline/correction angles = 0, confidence =
 * quad confidence, ink_pixels = 0, pixels_size = width*height*components and
 * reason "scan.preview_perspective_ready".  Apply commits the rectified
 * raster and fills QwPdfEditScanApplyInfo accordingly.
 *
 * qw_pdf_edit_scan_preview_dewarp()/apply_dewarp() run Vision
 * column-dewarp estimation (qwv_estimate_dewarp, default QwvDewarpParams) on
 * the same Gray/luminance view and, only for state == FOUND, remap columns
 * with ImgProc qwimg_scan_remap_columns_u8 (bilinear, CONTINUOUS, fill 255,
 * same dimensions).  Non-FOUND states fail with
 * "pdf/scan_dewarp_low_confidence"/"pdf/scan_dewarp_not_detected".  Preview
 * fields: width/height = source dimensions, rotated_width/height = source
 * dimensions, crop_x/crop_y = 0, confidence = mean profile quality,
 * baseline/correction = 0, ink_pixels = 12, reason "scan.preview_dewarp_ready";
 * detection_state is the Vision state (2 on success).
 *
 * qw_pdf_edit_scan_preview_crop()/apply_crop() extract the arbitrary
 * rectangle (x,y,width,height) of the source scan raster (bounds checked;
 * zero size is pdf/edit_invalid_argument, out-of-bounds is
 * "pdf/scan_crop_out_of_range"), returning tight top-down samples.  Preview
 * fields: source_width/height = source dimensions, rotated_width/height =
 * source dimensions, crop_x/crop_y = x/y, width/height = rectangle size,
 * detection_state/baseline/correction/confidence/ink_pixels = 0, reason
 * "scan.preview_crop_ready".  Apply commits the cropped raster through the
 * same lossless R2 wrapper as the expanded apply (the new image keeps the
 * original page-space pixel scale and placement centre; page boxes are not
 * changed).
 */
typedef struct QwPdfEditScanQuadInfo {
    size_t struct_size;              /* input: 0 or sizeof(this struct) */
    int eligible;                    /* 1 when the scan eligibility gate passes */
    int detected;                    /* 1 only when Vision state is FOUND */
    uint32_t detection_state;        /* 0 NONE, 1 LOW_CONFIDENCE, 2 FOUND */
    double corners[8];               /* TL,TR,BR,BL x,y in source pixels */
    double homography[9];            /* canonical rect -> source (valid on FOUND) */
    double confidence;
    double line_rms;
    double area_fraction;
    uint32_t source_width;
    uint32_t source_height;
    uint32_t rect_width;
    uint32_t rect_height;
    uint64_t draw_instance_id;
    const char *reason;
} QwPdfEditScanQuadInfo;

QW_API QwStatus qw_pdf_edit_scan_detect_quad(
    QwPdfEdit *edit, size_t page_index, QwPdfEditScanQuadInfo *out,
    QwReport *report);
QW_API QwStatus qw_pdf_edit_scan_preview_perspective(
    QwPdfEdit *edit, size_t page_index, QwPdfEditScanPreview *out,
    QwReport *report);
QW_API QwStatus qw_pdf_edit_scan_apply_perspective(
    QwPdfEdit *edit, size_t page_index, QwPdfEditScanApplyInfo *out_info,
    QwPdfEditChange *out_change, QwReport *report);
QW_API QwStatus qw_pdf_edit_scan_preview_dewarp(
    QwPdfEdit *edit, size_t page_index, QwPdfEditScanPreview *out,
    QwReport *report);
QW_API QwStatus qw_pdf_edit_scan_apply_dewarp(
    QwPdfEdit *edit, size_t page_index, QwPdfEditScanApplyInfo *out_info,
    QwPdfEditChange *out_change, QwReport *report);
QW_API QwStatus qw_pdf_edit_scan_preview_crop(
    QwPdfEdit *edit, size_t page_index, uint32_t x, uint32_t y, uint32_t width,
    uint32_t height, QwPdfEditScanPreview *out, QwReport *report);
QW_API QwStatus qw_pdf_edit_scan_apply_crop(
    QwPdfEdit *edit, size_t page_index, uint32_t x, uint32_t y, uint32_t width,
    uint32_t height, QwPdfEditScanApplyInfo *out_info,
    QwPdfEditChange *out_change, QwReport *report);

/*
 * Deletes exactly one draw's visible painting via equal-length blanking of
 * its `/Name Do` instruction and COW page/resources/content; adds one
 * history revision. Does not decode the image (any enumerated draw may be
 * deleted). `out_change` may be NULL. Failures: pdf/edit_invalid_argument,
 * pdf/edit_not_found, pdf/edit_content_unsupported, pdf/edit_decode_failed,
 * internal/out_of_memory; none change the editor.
 */
QW_API QwStatus qw_pdf_edit_delete_draw(QwPdfEdit *edit,
                                        uint64_t instance_id,
                                        QwPdfEditChange *out_change,
                                        QwReport *report);

/*
 * ALG3: rotates one page clockwise by `degrees` (any multiple of 90;
 * negative values and values >= 360 are normalized modulo 360). The current
 * effective /Rotate, including a page-tree inherited value, is combined with
 * the delta and written as an explicit /Rotate on a copy-on-write clone of
 * that page dictionary. /Contents, /Resources, image streams, page boxes and
 * /UserUnit are shared unchanged, so the page is not rasterized and no image
 * is re-encoded; every other page is untouched. The operation adds one
 * history revision (undo/redo and project save/reopen replay) and preserves
 * draw instance ids and enumeration order.
 * Failures: pdf/edit_invalid_argument (NULL edit, out-of-range page or a
 * degree count that is not a multiple of 90), pdf/edit_rotate_unsupported
 * (existing effective /Rotate is not a multiple of 90),
 * internal/out_of_memory; no failure changes the editor, history or output.
 */
QW_API QwStatus qw_pdf_edit_page_rotate(QwPdfEdit *edit, size_t page_index,
                                        int degrees, QwReport *report);

/*
 * ALG3: rotates one drawn image instance clockwise about its own center by
 * `degrees` (a multiple of 90; negative and >= 360 values are normalized).
 * A copy-on-write clone of the content stream containing the draw wraps its
 * `/Name Do` instruction as `q <rotation> cm /Name Do Q`; the rotation is
 * visually clockwise even when the placement CTM is mirrored. The image
 * XObject, its compressed stream, resources, clipping operators, other draws,
 * page /Rotate and other pages are unchanged (the image is never decoded or
 * re-encoded). One history revision and one project-journal event are added;
 * draw instance ids survive (the stable slot registry migrates to the shifted
 * token offsets as part of each history revision) and undo/redo restore both
 * content and offsets. `out_change` may be NULL; for
 * this operation new_image_object/new_resource_name/new_resources_object/
 * new_xobject_dict_object are zero/empty (none are created) and content_offset
 * is the shifted /Name offset in the new content stream.
 * Failures: pdf/edit_invalid_argument (NULL edit or non-multiple of 90),
 * pdf/edit_not_found, pdf/edit_content_unsupported, pdf/edit_decode_failed,
 * internal/out_of_memory; no failure changes the editor, history or output.
 */
QW_API QwStatus qw_pdf_edit_rotate_draw(QwPdfEdit *edit,
                                        uint64_t instance_id, int degrees,
                                        QwPdfEditChange *out_change,
                                        QwReport *report);

/*
 * Replaces every enumerated direct draw referencing the target draw's image
 * object with ONE new shared opaque RGBA8 image object; atomic over all
 * affected draws/pages and one history revision. `out_info` may be NULL.
 * Failure codes are those of replace_draw_rgba8 (applied to all affected
 * draws) plus pdf/edit_content_unsupported/pdf/edit_decode_failed; no
 * failure changes any page, enumeration or history.
 */
QW_API QwStatus qw_pdf_edit_replace_all_rgba8(
    QwPdfEdit *edit, uint64_t instance_id, const QwPdfEditRgba8 *rgba,
    QwPdfEditReplaceAllInfo *out_info, QwReport *report);

/*
 * Linear undo/redo. On success the previous/next revision state is restored
 * (pages/resources/content, draw enumeration, D2 text semantics) and
 * QW_STATUS_OK is returned. With no earlier/later state they return
 * QW_STATUS_ERR_EMPTY with pdf/edit_history_empty and do not mutate anything.
 * NULL edit -> INVALID_ARGUMENT/pdf/edit_invalid_argument. Allocation failure
 * applying a state returns OUT_OF_MEMORY without changing history or pages.
 */
QW_API QwStatus qw_pdf_edit_undo(QwPdfEdit *edit, QwReport *report);
QW_API QwStatus qw_pdf_edit_redo(QwPdfEdit *edit, QwReport *report);

/* Nonzero when undo/redo is available; NULL edit returns 0. */
QW_API int qw_pdf_edit_can_undo(const QwPdfEdit *edit);
QW_API int qw_pdf_edit_can_redo(const QwPdfEdit *edit);

/* Fills current bounded-history/revision state; NULL args -> INVALID_ARGUMENT. */
QW_API QwStatus qw_pdf_edit_history_info(const QwPdfEdit *edit,
                                         QwPdfEditHistoryInfo *out_info);

/*
 * Sets the maximum number of undoable steps (0 disables undo; hard maximum
 * QW_PDF_EDIT_HISTORY_MAX_LIMIT). Lowering the bound may discard oldest
 * states and/or newest redo states while preserving the current state; a
 * report receives pdf/edit_history_truncated when state is reclaimed.
 * Exceeding the maximum returns RESOURCE_LIMIT/pdf/edit_history_limit and
 * changes nothing. NULL edit -> INVALID_ARGUMENT.
 */
QW_API QwStatus qw_pdf_edit_set_history_limit(QwPdfEdit *edit,
                                              size_t max_steps,
                                              QwReport *report);

/* ========================================================================
 * PDF-D3B: self-contained versioned edit project (base PDF + event journal)
 * ========================================================================
 *
 * A project blob is a deterministic, entirely self-contained snapshot of an
 * editor: the exact base PDF bytes supplied to qw_pdf_edit_open() plus the
 * ordered journal of every successful history-affecting event (write
 * operations, undo/redo and history-limit changes) and the resulting history/
 * revision state. qw_pdf_edit_open_project() opens the base PDF afresh and
 * replays that journal through the same D1/D2/D3A operations, so the restored
 * editor has the exact current pixels/enumeration/sharing/text semantics AND
 * the complete in-memory undo/redo stacks, current cursor, redo branch,
 * history bound, drop/clear counters and monotonically assigned revision ids.
 * It can immediately undo/redo, take a new branch (clearing redo, getting the
 * next revision id), change the limit, save again, or write a PDF.
 *
 * Wire format version 1 (all integers little-endian, no padding):
 *
 *   80-byte header:
 *     offset  size  field
 *     0       8     magic bytes "QWPED3B\0" (QW_PDF_EDIT_PROJECT_MAGIC)
 *     8       4     version (1)
 *     12      4     endian marker 0x01020304
 *     16      4     header size (80)
 *     20      4     flags (0; must be zero)
 *     24      8     total blob size in bytes
 *     32      8     base PDF byte length
 *     40      8     event count
 *     48      8     payload size = total - header (base + journal + footer)
 *     56      4     footer size (64)
 *     60      4     ABI word bits (sizeof(void*) * 8; currently 64)
 *     64      4     CRC-32 (IEEE, polynomial 0xEDB88320) of the whole blob
 *                   with these four CRC bytes treated as zero
 *     68      4     reserved (0)
 *     72      8     reserved2 (0)
 *   80-byte header is followed by:
 *     base_pdf[base_size]        exact bytes; parsed with the caller limits
 *     events[event_count]        each 32-byte event header + optional data:
 *        +0   u32 type (1 grayscale, 2 replace, 3 delete, 4 replace-all,
 *                  5 undo, 6 redo, 7 history-limit, 8 page-rotate,
 *                  9 draw-rotate, 10 replace-alpha with SMask,
 *                  11 replace-gray-alpha with optional SMask,
 *                  12 page-boxes reframe, 13 replace-image8)
 *        +4   u32 width (0 unless replace/replace-all/replace-alpha/
 *                  replace-gray-alpha)
 *        +8   u32 height (0 unless replace/replace-all/replace-alpha/
 *                  replace-gray-alpha)
 *        +12  u32 reserved (0)
 *        +16  u64 draw instance id for draw-edit events, 0-based page index
 *                 for page-rotate, 0 for undo/redo/history-limit/page-boxes
 *        +24  u64 data_size: RGBA byte length for replace/replace-all/
 *                       replace-alpha (must equal width*height*4); for
 *                       replace-gray-alpha width*height gray bytes plus
 *                       optionally width*height alpha bytes (1x or 2x
 *                       width*height); for replace-gray-alpha the stored
 *                       width/height describe the new image and may differ
 *                       from the current draw (R2 resized replay wraps the
 *                       draw with a scale-about-centre placement); for
 *                       replace-image8 2 + width*height*components where the
 *                       first two payload bytes are [components, encoding];
 *                       72 for
 *                       page-boxes (see below); new limit for
 *                       history-limit (<= QW_PDF_EDIT_HISTORY_MAX_LIMIT),
 *                       normalized clockwise degrees (0/90/180/270) for
 *                       page-rotate and draw-rotate, else 0
 *        followed by data_size RGBA or gray (+alpha) bytes for
 *        replace/replace-all/replace-alpha/replace-gray-alpha.
 *        Event 12 carries exactly 72 data bytes: u32 page_index, u32 flags
 *        (bit0 write /MediaBox, bit1 write /CropBox; only values 1..3),
 *        f64 MediaBox[4] and f64 CropBox[4] (little-endian IEEE bit
 *        patterns) that are written verbatim as explicit page dictionary
 *        arrays by one COW page replacement; replay calls the same
 *        page-box helper, producing one history revision exactly like the
 *        live scan reframe operation.
 *        Event 13 carries width*height*components sample bytes prefixed by
 *        two bytes: [0] = components (1 DeviceGray, 3 DeviceRGB), [1] =
 *        encoding (0 lossless unfiltered, 1 DCTEncode JPEG with
 *        allow_lossy=1).  data_size equals 2 + width*height*components and
 *        instance_id is the target draw id; replay calls
 *        qw_pdf_edit_replace_draw_image8() with the stored components,
 *        encoding and samples, so a JPEG event re-encodes deterministically
 *        to the same stream bytes.
 *     footer[64]                 8 u64 fields in order: history_limit,
 *        undo_depth, redo_depth, state_count, revision, next_revision,
 *        dropped_state_count, cleared_redo_count. After replay these must
 *        equal qw_pdf_edit_history_info() exactly (integrity/state check).
 *
 * Bounds: total_size must equal the supplied size and be <=
 * QW_PDF_EDIT_PROJECT_MAX_SIZE; event_count <= QW_PDF_EDIT_PROJECT_MAX_EVENTS;
 * all sizes/counts are checked for overflow and must consume the payload
 * exactly. Magic/version/ABI mismatches, truncation, CRC corruption, tampered
 * lengths or non-canonical event records fail before any editor is returned.
 * Replay uses a private report; on any failure *out_edit is NULL and the
 * caller's blob bytes are never modified. A base PDF or event that the same
 * library cannot replay is rejected as corrupt/invalid event (never silently
 * skipped).
 *
 * Ownership: qw_pdf_edit_save_project() overwrites/clears `out_project` on
 * entry and replaces it with a newly allocated QwBuffer; on success the caller
 * owns it and releases it with qw_buffer_free(); on failure it is empty (data
 * NULL, size 0). save_project is const on the editor and deterministic: saving
 * the same state twice, or saving a reopened project without edits, yields
 * byte-identical blobs. qw_pdf_edit_open_project() copies everything it needs
 * before returning (the caller may free/overwrite the blob immediately), does
 * not modify the input bytes, and on failure leaves *out_edit NULL. `limits`
 * may be NULL for defaults and is passed to the base PDF open. No external
 * paths/files are referenced.
 *
 * Error codes: pdf/edit_invalid_argument (NULL args), pdf/edit_project_bad_magic,
 * pdf/edit_project_unsupported_version, pdf/edit_project_unsupported_abi,
 * pdf/edit_project_truncated (too short / declared sizes exceed available
 * bytes), pdf/edit_project_corrupt (CRC/field/length/footer/state mismatch),
 * pdf/edit_project_limit (RESOURCE_LIMIT for oversized blob/event data/count),
 * pdf/edit_project_invalid_event (journal event cannot be replayed), plus
 * internal/out_of_memory and ordinary PDF-open errors for an unusable base.
 *
 * D3B persists image draw edits, ALG3 page/instance rotation (event types 8
 * and 9), the ALG3 alpha/SMask replacement (event type 10), the
 * Gray/optional-SMask replacement (event type 11, including R2 resized Gray
 * replacements whose stored width/height differ from the draw) and the ALG3
 * page-box reframe (event type 12: explicit MediaBox/CropBox arrays); wire
 * version stays 1 and
 * older readers fail closed on unknown types, with their full history.  The
 * ALG3 embedded-image rewrite (DCT read + lossless/JPEG replacement by
 * qw_pdf_edit_replace_draw_image8, event type 13) uses the same wire
 * version. It
 * does not add text cluster editing or serialize
 * an active sink/source; the base bytes are always the original open input
 * and the journal is the exact successful event sequence (failed operations
 * are not recorded).
 */

#define QW_PDF_EDIT_PROJECT_MAGIC "QWPED3B"
#define QW_PDF_EDIT_PROJECT_VERSION 1u
#define QW_PDF_EDIT_PROJECT_HEADER_SIZE 80u
#define QW_PDF_EDIT_PROJECT_FOOTER_SIZE 64u
#define QW_PDF_EDIT_PROJECT_EVENT_HEADER_SIZE 32u
#define QW_PDF_EDIT_PROJECT_ENDIAN_MARKER 0x01020304u
#define QW_PDF_EDIT_PROJECT_MAX_EVENTS 1000000u
#define QW_PDF_EDIT_PROJECT_MAX_SIZE (1024u * 1024u * 1024u)
#define QW_PDF_EDIT_PROJECT_ERROR_BAD_MAGIC "pdf/edit_project_bad_magic"
#define QW_PDF_EDIT_PROJECT_ERROR_UNSUPPORTED_VERSION \
    "pdf/edit_project_unsupported_version"
#define QW_PDF_EDIT_PROJECT_ERROR_UNSUPPORTED_ABI \
    "pdf/edit_project_unsupported_abi"
#define QW_PDF_EDIT_PROJECT_ERROR_TRUNCATED "pdf/edit_project_truncated"
#define QW_PDF_EDIT_PROJECT_ERROR_CORRUPT "pdf/edit_project_corrupt"
#define QW_PDF_EDIT_PROJECT_ERROR_LIMIT "pdf/edit_project_limit"
#define QW_PDF_EDIT_PROJECT_ERROR_INVALID_EVENT "pdf/edit_project_invalid_event"

/*
 * Serializes the editor's self-contained project blob into `out_project`.
 * Deterministic, const on the editor; ownership/free and format are described
 * above. On failure out_project is cleared and report receives a stable code.
 */
QW_API QwStatus qw_pdf_edit_save_project(const QwPdfEdit *edit,
                                        QwBuffer *out_project,
                                        QwReport *report);

/*
 * Opens a project blob as a fresh editor with full current state AND full
 * in-memory undo/redo/revision history restored by exact journal replay.
 * Input blob is borrowed only for the call and never mutated. On failure
 * *out_edit is NULL. See the format and error-code description above.
 */
QW_API QwStatus qw_pdf_edit_open_project(const uint8_t *data, size_t size,
                                        const QwLimits *limits,
                                        QwReport *report,
                                        QwPdfEdit **out_edit);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_PDF_PDF_EDIT_H */
