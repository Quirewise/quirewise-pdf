#ifndef QUIREWISE_PDF_PDF_H
#define QUIREWISE_PDF_PDF_H

/*
 * Quirewise::Pdf - the PDF provider for the v0.4 contract.
 *
 * Read: PDF (classic xref and xref streams) into the Fixed view: pages with
 * text runs, approximate boxes (font metrics are approximated when widths are
 * absent) and image placeholders; the Flow view is produced by the core layout
 * projection when a writer needs it. Encrypted PDFs are rejected with
 * QW_STATUS_ERR_SECURITY (password support is a later increment).
 *
 * Repair: R1 rebuilds a damaged cross-reference table by scanning objects;
 * R2 salvages pages and text from the objects that can still be parsed.
 * Everything recovered is reported as a repair action; nothing is fabricated.
 *
 * Write: not part of this increment (G3).
 */

#include "quirewise/core/core.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The static provider descriptor. Never NULL. */
QW_API const QwProvider *quirewise_pdf_provider(void);

/* Registers the provider. Idempotent. */
QW_API int quirewise_pdf_register(QwError *error);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_PDF_PDF_H */
