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
#include "quirewise/pdf/pdf_model.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The static provider descriptor. Never NULL. */
QW_API const QwProvider *quirewise_pdf_provider(void);

/* Registers the provider. Idempotent. */
QW_API QwStatus quirewise_pdf_register(QwError *error);

/* --------------------------------------------------- composition (v0.8) --- */

/*
 * Object-level PDF composition. Unlike convert --to pdf, which re-lays-out a
 * Flow view, merge and split copy the source page objects, their resources,
 * content streams and annotations into a new file: text stays selectable and
 * layout is preserved byte for byte inside each page.
 *
 * Sources must not be encrypted. Outlines, AcroForm fields and tagged
 * structure are not carried over (a report warning names each dropped
 * feature); everything reachable from a page is copied. Output is
 * deterministic: object numbers follow page order and no timestamp, random
 * value or file id is written.
 */

typedef struct QwPdfComposeOptions {
    size_t struct_size; /* sizeof(QwPdfComposeOptions) */
    QwLimits limits;    /* zero fields take the frozen defaults */
} QwPdfComposeOptions;

QW_API void qw_pdf_compose_options_init(QwPdfComposeOptions *options);

/*
 * Concatenates the pages of `count` PDF files in order. At least one path is
 * required. Returns QW_STATUS_OK and writes a PDF into `sink`.
 */
QW_API QwStatus qw_pdf_merge(const char *const *utf8_paths, size_t count,
                        const QwPdfComposeOptions *options, QwSink *sink,
                        QwReport *report);

/*
 * Writes the pages first_page..last_page (1-based, inclusive) of one PDF.
 * first_page == 0 and last_page == 0 select every page. Returns
 * QW_STATUS_OK and writes a PDF into `sink`.
 */
QW_API QwStatus qw_pdf_split(const char *utf8_path, size_t first_page,
                        size_t last_page, const QwPdfComposeOptions *options,
                        QwSink *sink, QwReport *report);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_PDF_PDF_H */
