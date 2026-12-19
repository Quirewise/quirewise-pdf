#ifndef QW_PDF_EDIT_PRIVATE_H
#define QW_PDF_EDIT_PRIVATE_H

/* Package-private bridge between pdf_edit.c (D1) and pdf_edit_text.c (D2). */

#include "quirewise/pdf/pdf.h"
#include "quirewise/pdf/pdf_edit.h"
#include "quirewise/pdf/internal/pdf_internal.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Borrowed document of an open editor; NULL for NULL. */
QwPdfDocument *qw_pe_edit_document(const QwPdfEdit *edit);

#ifdef __cplusplus
}
#endif

#endif /* QW_PDF_EDIT_PRIVATE_H */
