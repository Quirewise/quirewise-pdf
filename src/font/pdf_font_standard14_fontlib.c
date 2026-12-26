/*
 * Adapter: standard-14 font metadata through standalone Quirewise::Font.
 * Built only with QUIREWISE_PDF_USE_FONT=ON (default OFF keeps
 * pdf_font_standard14.c). Enum values are identical public ABI values.
 */
#include "pdf_font_standard14.h"

#include "quirewise/font/font.h"

QwPdfStd14Font qw_pdf_standard14_identify(const char *base_font,
                                          const char *encoding_name) {
    return (QwPdfStd14Font)qwf_std14_identify(base_font, encoding_name);
}

const char *qw_pdf_standard14_canonical_name(QwPdfStd14Font font) {
    return qwf_std14_canonical_name((QwfStd14Font)font);
}

const char *qw_pdf_standard14_family(QwPdfStd14Font font) {
    return qwf_std14_family((QwfStd14Font)font);
}

int qw_pdf_standard14_is_symbolic(QwPdfStd14Font font) {
    return qwf_std14_is_symbolic((QwfStd14Font)font);
}

int qw_pdf_standard14_is_text(QwPdfStd14Font font) {
    return qwf_std14_is_text((QwfStd14Font)font);
}

int qw_pdf_standard14_weight(QwPdfStd14Font font) {
    return qwf_std14_weight((QwfStd14Font)font);
}

int qw_pdf_standard14_italic(QwPdfStd14Font font) {
    return qwf_std14_italic((QwfStd14Font)font);
}

int qw_pdf_standard14_monospace(QwPdfStd14Font font) {
    return qwf_std14_monospace((QwfStd14Font)font);
}

int qw_pdf_standard14_serif(QwPdfStd14Font font) {
    return qwf_std14_serif((QwfStd14Font)font);
}

const char *qw_pdf_standard14_replacement_builtin(QwPdfStd14Font font) {
    return qwf_std14_replacement_builtin((QwfStd14Font)font);
}

const char *qw_pdf_standard14_host_family(QwPdfStd14Font font, size_t index) {
    return qwf_std14_host_family((QwfStd14Font)font, index);
}

uint16_t qw_pdf_standard14_afm_width(QwPdfStd14Font font, uint32_t code) {
    return qwf_std14_afm_width((QwfStd14Font)font, code);
}

int qw_pdf_standard14_symbol_unicode(QwPdfStd14Font font, uint32_t code,
                                     uint32_t *out_unicode) {
    return qwf_std14_symbol_unicode((QwfStd14Font)font, code, out_unicode);
}

const char *qw_pdf_standard14_symbol_name(QwPdfStd14Font font, uint32_t code) {
    return qwf_std14_symbol_name((QwfStd14Font)font, code);
}
