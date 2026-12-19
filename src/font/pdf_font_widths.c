/*
 * T06 advance-width precedence and simple-font /Widths lookup.
 * See pdf_font_widths.h for the contract.
 */
#include "pdf_font_widths.h"

#include <string.h>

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
    double original = 0.0;
    QwPdfFontWidthSource source = QW_PDF_WIDTH_SOURCE_NONE;
    int estimate = 0;

    if (out == NULL) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = sizeof(*out);
    if (input == NULL) {
        return 0;
    }
    out->replacement_advance = input->replacement_known
                                   ? input->replacement_advance
                                   : 0.0;
    if (input->has_pdf_width) {
        original = input->pdf_width;
        source = QW_PDF_WIDTH_SOURCE_PDF;
    } else if (!input->embedded && input->standard14 != QW_PDF_STD14_NONE) {
        uint16_t afm = qw_pdf_standard14_afm_width(input->standard14,
                                                   input->code);
        if (afm != 0u) {
            original = (double)afm;
            source = QW_PDF_WIDTH_SOURCE_STANDARD14_AFM;
        }
    }
    if (source == QW_PDF_WIDTH_SOURCE_NONE && input->replacement_known) {
        original = input->replacement_advance;
        source = QW_PDF_WIDTH_SOURCE_REPLACEMENT;
        estimate = 1;
    }
    if (source == QW_PDF_WIDTH_SOURCE_NONE) {
        original = 500.0;
        source = QW_PDF_WIDTH_SOURCE_DEFAULT;
        estimate = 1;
    }
    out->original_advance = original;
    out->source = source;
    out->width_is_estimate = estimate;
    return 1;
}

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
        return 0; /* /W and /DW are T07's responsibility */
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
