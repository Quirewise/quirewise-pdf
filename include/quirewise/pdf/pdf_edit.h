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
                                  * cloned /XObject dictionary */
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

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_PDF_PDF_EDIT_H */
