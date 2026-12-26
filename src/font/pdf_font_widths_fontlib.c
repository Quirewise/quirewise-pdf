/*
 * Adapter: advance-width precedence through standalone Quirewise::Font.
 * PDF /Widths dictionary parsing remains in this package. Built only with
 * QUIREWISE_PDF_USE_FONT=ON (default OFF retains pdf_font_widths.c).
 */
#include "pdf_font_widths.h"

#include <string.h>

#include "quirewise/font/font.h"

_Static_assert(sizeof(QwfWidthInput) == sizeof(QwPdfFontWidthInput),
               "width input layout size mismatch");
_Static_assert(sizeof(QwfWidth) == sizeof(QwPdfFontWidth),
               "width output layout size mismatch");

void qw_pdf_font_width_input_init(QwPdfFontWidthInput *input) {
    if (input == NULL) {
        return;
    }
    memset(input, 0, sizeof(*input));
    input->struct_size = sizeof(*input);
    input->standard14 = QW_PDF_STD14_NONE;
}

int qw_pdf_font_width_resolve(const QwPdfFontWidthInput *input,
                              QwPdfFontWidth *out) {
    QwfWidthInput converted_input;
    QwfWidth converted_out;
    int result;
    if (out == NULL) {
        return 0;
    }
    if (input == NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = sizeof(*out);
        return 0;
    }
    memset(&converted_input, 0, sizeof(converted_input));
    converted_input.struct_size = sizeof(converted_input);
    converted_input.standard14 = (QwfStd14Font)input->standard14;
    converted_input.has_pdf_width = input->has_pdf_width;
    converted_input.pdf_width = input->pdf_width;
    converted_input.code = input->code;
    converted_input.replacement_known = input->replacement_known;
    converted_input.replacement_advance = input->replacement_advance;
    converted_input.embedded = input->embedded;
    result = qwf_width_resolve(&converted_input, &converted_out);
    memset(out, 0, sizeof(*out));
    out->struct_size = sizeof(*out);
    out->original_advance = converted_out.original_advance;
    out->replacement_advance = converted_out.replacement_advance;
    out->source = (QwPdfFontWidthSource)converted_out.source;
    out->width_is_estimate = converted_out.width_is_estimate;
    return result;
}

/* PDF dictionary traversal stays format-specific; not part of Font library. */
int qw_pdf_font_width_from_dict(QwPdfDocument *document, QwPdfObj *font_dict,
                                uint32_t code, double *out_width) {
    QwPdfObj *widths;
    QwPdfObj *subtype;
    const char *subtype_name;
    long long first_char;
    size_t index;
    QwPdfObj *entry;
    if (document == NULL || font_dict == NULL || out_width == NULL ||
        font_dict->kind != QW_PDF_DICT) {
        return 0;
    }
    subtype = qw_pdf_dict_get(document, font_dict, "Subtype");
    subtype_name = subtype != NULL ? qw_pdf_obj_name(document, subtype) : NULL;
    if (subtype_name != NULL && strcmp(subtype_name, "Type0") == 0) {
        return 0;
    }
    widths = qw_pdf_dict_get(document, font_dict, "Widths");
    if (widths == NULL || widths->kind != QW_PDF_ARRAY) {
        return 0;
    }
    first_char = qw_pdf_obj_int(document,
                                qw_pdf_dict_get(document, font_dict,
                                                "FirstChar"),
                                0);
    if (first_char < 0 || code < (uint32_t)first_char) {
        return 0;
    }
    index = (size_t)((long long)code - first_char);
    if (index >= widths->value.array.count) {
        return 0;
    }
    entry = qw_pdf_array_get(document, widths, index);
    if (entry == NULL || (entry->kind != QW_PDF_INT &&
                          entry->kind != QW_PDF_REAL)) {
        return 0;
    }
    *out_width = qw_pdf_obj_number(document, entry, 0.0);
    return 1;
}
