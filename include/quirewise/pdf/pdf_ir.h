#ifndef QUIREWISE_PDF_PDF_IR_H
#define QUIREWISE_PDF_PDF_IR_H

/*
 * Quirewise::PdfIr - optional positioned-page dialect for Quirewise IR.
 *
 * This header is the entire public surface of the optional Quirewise::PdfIr
 * target (built only with QUIREWISE_PDF_BUILD_IR=ON). It depends on the
 * standalone Quirewise::Ir package; no PDF parser/writer native model
 * (QwPdfDocument, QwPdfObj, ...) is exposed here or required by IR headers.
 *
 * Dialect namespace: org.quirewise.pdf, version 1.
 * Canonical host module: "page".
 *
 *   Page (OBJECT)
 *     width, height, title, title_x, title_y, title_size
 *       Length Length String Length Length Length
 *   ListItem (OBJECT)
 *     page(ObjectRef Page), marker(String), text(String), marker_x(Length),
 *     baseline_y(Length), text_x(Length), font_size(Length), order(Int)
 *   ImageResource (RESOURCE)
 *     width(Pixels), height(Pixels), rgba(Bytes)
 *   ImagePlacement (OBJECT)
 *     page(ObjectRef Page), image(ObjectRef ImageResource), x(Length),
 *     y(Length), order(Int)
 *
 * Coordinates are PDF points with the origin at the lower-left corner, x to
 * the right and y upward. `title_x`/`title_y` and `marker_x`/`text_x`/
 * `baseline_y` are left anchors and baselines for horizontal LTR text;
 * `title_size` and `font_size` are point sizes. ImagePlacement x/y is the
 * lower-left corner of the image; one pixel is exactly one point, images are
 * placed 1:1 without scaling or interpolation, and pixel coordinates must be
 * integral. Only fully opaque RGBA8 (A=255) images are accepted. ListItem and
 * ImagePlacement are drawn in ascending `order`; duplicate orders within one
 * kind, an empty or multi-page snapshot, unknown object types, an image larger
 * than or outside the page, a byte length other than width*height*4, text
 * that the embedded fonts cannot represent, and other schema violations are
 * rejected with a concrete diagnostic in `report` and a status other than
 * QW_STATUS_OK. No bytes are written to `sink` for a rejected snapshot.
 *
 * A successful call writes one page containing the title, the list items and
 * the images as real text and image XObjects: title/list characters use the
 * embedded NotoSans (WinAnsi) and NotoSansSC (Identity-H) TrueType subsets,
 * and images are embedded as raw DeviceRGB XObjects with one object per
 * distinct pixel payload. Text is never rasterized.
 *
 * Usage:
 *   #include "quirewise/ir/ir.h"
 *   #include "quirewise/ir/text.h"       // when decoding QWIR text
 *   #include "quirewise/pdf/pdf_ir.h"
 *
 *   QwirContext *context = NULL;
 *   QwirPdfDialectIds ids;
 *   qwir_context_create(NULL, &context);
 *   qwir_pdf_register_dialect(context, &ids);   // before decoding text
 *   // ... build or decode a snapshot whose objects use the registered types ...
 *   QwReport *report = qw_report_create();
 *   QwStatus status = qwir_pdf_write_snapshot(context, snapshot, sink, report);
 *
 * Register the dialect before decoding QWIR text/binary so the codec can
 * resolve org.quirewise.pdf:Page@1 etc. The writer keeps the type ids that were
 * returned for this context; call qwir_pdf_write_snapshot only after a
 * successful registration on the same live context. Registration is idempotent
 * for one context and keeps its ids stable.
 *
 * IR has no context-lifetime hook or type lookup. The process-local
 * registration cache therefore holds up to 128 contexts with LRU recycling,
 * so sequential register/write/release cycles do not exhaust it. Registering a
 * fresh context at a reused address re-probes the type declarations and
 * replaces the stale record. Before writing, the snapshot's object type ids
 * and property shapes are checked against the cached record; a stale or
 * mismatched record is rejected as pdf/ir_not_registered instead of being
 * used to accept an unrelated snapshot. If more than 128 live contexts need
 * to remain tracked at once, re-register or use fewer live contexts. Like the
 * rest of the PDF writer, the dialect cache and writer are not thread-safe
 * across concurrent calls; use one context per thread. `report` may be NULL,
 * but a non-NULL report is required to receive the stable error codes listed
 * below.
 *
 * The target is deliberately opt-in: the default Quirewise::Pdf build (and
 * its ABI/exports) is unchanged, and the QWIR headers never mention PDF types.
 */

#include "quirewise/core/core.h"
#include "quirewise/ir/ir.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Type ids returned by qwir_pdf_register_dialect for one context. */
typedef struct QwirPdfDialectIds {
    QwirTypeId page;            /* org.quirewise.pdf:Page@1 */
    QwirTypeId list_item;       /* org.quirewise.pdf:ListItem@1 */
    QwirTypeId image_resource;  /* org.quirewise.pdf:ImageResource@1 */
    QwirTypeId image_placement; /* org.quirewise.pdf:ImagePlacement@1 */
} QwirPdfDialectIds;

/*
 * Declares the four dialect types on `context` in the namespace
 * org.quirewise.pdf at version 1 and returns their type ids. `out_ids` is
 * zeroed first. `context` and `out_ids` must not be NULL. Calling this more
 * than once for the same context returns the already registered ids.
 *
 * On failure the context diagnostic describes the problem (for example
 * QWIR_E_DUPLICATE if a different definition already occupies one of the
 * names, QWIR_E_NOMEM or QWIR_E_LIMIT if the context or the process-wide
 * dialect registry is exhausted).
 */
QW_API QwirStatus qwir_pdf_register_dialect(QwirContext *context,
                                            QwirPdfDialectIds *out_ids);

/*
 * Validates the snapshot against the org.quirewise.pdf v1 dialect and writes
 * one positioned PDF page to `sink`.
 *
 * The snapshot must contain exactly one Page object; any number of ListItem
 * objects (drawn in ascending order), ImageResource objects and
 * ImagePlacement objects (drawn in ascending order). Unknown object types,
 * wrong required property types/kinds, dangling references, a list item or
 * placement that points at the wrong Page, duplicate list/placement orders,
 * non-finite or out-of-page geometry, non-integral or non-positive pixel
 * dimensions, transparency, byte-length mismatches, multi-page snapshots and
 * unrepresentable text are rejected. The call validates the whole snapshot
 * before writing; a rejected call writes nothing to the sink.
 *
 * A non-OK return sets a stable code/message on `report` when it is non-NULL,
 * for example:
 *   pdf/ir_not_registered          dialect was not registered on this live
 *                                  context, or the cached registration does
 *                                  not match the snapshot's object types/shapes
 *   pdf/ir_invalid_argument        NULL context/snapshot/sink
 *   pdf/ir_snapshot_invalid        qwir_validate failed (malformed snapshot)
 *   pdf/ir_unknown_object          an object has a type outside this dialect
 *   pdf/ir_missing_property        a required property is absent
 *   pdf/ir_property_type           a property has the wrong value kind/type
 *   pdf/ir_page_missing            no Page object
 *   pdf/ir_multiple_pages          more than one Page object
 *   pdf/ir_page_geometry           invalid page width/height or text anchor
 *   pdf/ir_list_item_geometry      invalid list text position/size
 *   pdf/ir_text_unrepresentable    a character has no glyph in the embedded face
 *   pdf/ir_text_out_of_page        text advance leaves the page
 *   pdf/ir_reference_mismatch      page/image reference is the wrong object
 *   pdf/ir_duplicate_order         duplicate list-item or placement order
 *   pdf/ir_image_size              non-positive/overflowing dimensions or
 *                                  rgba length != width*height*4
 *   pdf/ir_image_alignment         placement or image pixels are not integral
 *   pdf/ir_image_alpha             an image pixel is not fully opaque (A=255)
 *   pdf/ir_image_out_of_page       the image rectangle leaves the page
 *   pdf/ir_font_unavailable        the embedded font asset could not be loaded
 *   pdf/ir_write_failed            the sink rejected the finished PDF
 *   internal/out_of_memory         allocation failure
 *
 * Returns QW_STATUS_OK after a successful write. `context` must be the
 * context that owns `snapshot` and on which the dialect is registered.
 */
QW_API QwStatus qwir_pdf_write_snapshot(QwirContext *context,
                                        const QwirSnapshot *snapshot,
                                        QwSink *sink, QwReport *report);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_PDF_PDF_IR_H */
