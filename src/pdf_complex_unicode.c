/*
 * T10 self-authored character classification tables for complex text.
 *
 * These tables are written for this project from the Unicode character
 * properties (General_Category M* for combining marks, the bidirectional
 * character types and the script blocks used by PDF text).  They are not
 * copied or generated from any external project, library or font package,
 * and they are intentionally a documented subset: scripts outside the
 * ranges below fall back to "base character / neutral", never to invented
 * text.  Coverage limits are documented.
 */

#ifdef QUIREWISE_PDF_USE_UNICODE

#include "pdf_complex_internal.h"
#include "quirewise/unicode/unicode.h"

_Static_assert((int)QW_COMPLEX_BIDI_L == (int)QWU_BIDI_L, "bidi L mismatch");
_Static_assert((int)QW_COMPLEX_BIDI_R == (int)QWU_BIDI_R, "bidi R mismatch");
_Static_assert((int)QW_COMPLEX_BIDI_EN == (int)QWU_BIDI_EN, "bidi EN mismatch");
_Static_assert((int)QW_COMPLEX_BIDI_AN == (int)QWU_BIDI_AN, "bidi AN mismatch");
_Static_assert((int)QW_COMPLEX_BIDI_WS == (int)QWU_BIDI_WS, "bidi WS mismatch");
_Static_assert((int)QW_COMPLEX_BIDI_ON == (int)QWU_BIDI_ON, "bidi ON mismatch");

int qw_pdf_complex_is_whitespace(uint32_t scalar) {
    return qwu_is_whitespace(scalar);
}

int qw_pdf_complex_is_combining(uint32_t scalar) {
    return qwu_is_combining(scalar);
}

int qw_pdf_complex_is_indic(uint32_t scalar) {
    return qwu_is_indic(scalar);
}

int qw_pdf_complex_is_prebase_matra(uint32_t scalar) {
    return qwu_is_prebase_matra(scalar);
}

int qw_pdf_complex_is_indic_base(uint32_t scalar) {
    return qwu_is_indic_base(scalar);
}

int qw_pdf_complex_bidi_class(uint32_t scalar) {
    return (int)qwu_bidi_class(scalar);
}

int qw_pdf_complex_bidi_bracket(uint32_t scalar, uint32_t *paired_scalar) {
    return (int)qwu_bidi_bracket(scalar, paired_scalar);
}

int qw_pdf_complex_expand_latin_ligature(uint32_t scalar,
                                         const uint32_t **out_scalars,
                                         uint32_t *out_count) {
    return qwu_expand_latin_ligature(scalar, out_scalars, out_count);
}

int qw_pdf_complex_is_latin_ligature_seq(const uint32_t *scalars,
                                         uint32_t count) {
    return qwu_is_latin_ligature_sequence(scalars, count);
}

int qw_pdf_complex_is_arabic_ligature_seq(const uint32_t *scalars,
                                          uint32_t count) {
    return qwu_is_arabic_ligature_sequence(scalars, count);
}

#else

#include "pdf_complex_internal.h"

typedef struct QwComplexRange {
    uint32_t lo;
    uint32_t hi;
} QwComplexRange;

static int complex_in_ranges(const QwComplexRange *ranges, size_t count,
                             uint32_t scalar) {
    size_t lo = 0u;
    size_t hi = count;
    if (count == 0u) {
        return 0;
    }
    /* Ranges are sorted and disjoint; binary search. */
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2u;
        if (scalar < ranges[mid].lo) {
            hi = mid;
        } else if (scalar > ranges[mid].hi) {
            lo = mid + 1u;
        } else {
            return 1;
        }
    }
    return 0;
}

/* Unicode Zs/Zl/Zp plus the PDF white-space controls used by T07. */
static const QwComplexRange k_whitespace[] = {
    {0x0009u, 0x000Du}, {0x0020u, 0x0020u}, {0x0085u, 0x0085u},
    {0x00A0u, 0x00A0u}, {0x1680u, 0x1680u}, {0x2000u, 0x200Au},
    {0x2028u, 0x2029u}, {0x202Fu, 0x202Fu}, {0x205Fu, 0x205Fu},
    {0x3000u, 0x3000u},
};

/*
 * Combining marks (General_Category Mn/Mc/Me) for the scripts covered by
 * T10, plus the variation selectors and ZWJ/ZWNJ joiners.  A leading or
 * trailing mark is kept as its own cluster; a mark directly after a base
 * cluster is folded into it.
 */
static const QwComplexRange k_combining[] = {
    {0x0300u, 0x036Fu}, {0x0483u, 0x0489u}, {0x0591u, 0x05BDu},
    {0x05BFu, 0x05BFu}, {0x05C1u, 0x05C2u}, {0x05C4u, 0x05C5u},
    {0x05C7u, 0x05C7u}, {0x0610u, 0x061Au}, {0x064Bu, 0x065Fu},
    {0x0670u, 0x0670u}, {0x06D6u, 0x06DCu}, {0x06DFu, 0x06E4u},
    {0x06E7u, 0x06E8u}, {0x06EAu, 0x06EDu}, {0x0711u, 0x0711u},
    {0x0730u, 0x074Au}, {0x07A6u, 0x07B0u}, {0x07EBu, 0x07F3u},
    {0x0816u, 0x0819u}, {0x081Bu, 0x0823u}, {0x0825u, 0x0827u},
    {0x0829u, 0x082Du}, {0x0859u, 0x085Bu}, {0x08D3u, 0x08E1u},
    {0x08E3u, 0x0902u}, {0x093Au, 0x093Au}, {0x093Cu, 0x093Cu},
    {0x093Eu, 0x0940u}, {0x0941u, 0x0948u}, {0x094Du, 0x094Du},
    {0x0951u, 0x0957u}, {0x0962u, 0x0963u}, {0x0981u, 0x0981u},
    {0x09BCu, 0x09BCu}, {0x09BEu, 0x09C4u}, {0x09C7u, 0x09C8u},
    {0x09CDu, 0x09CDu}, {0x09E2u, 0x09E3u}, {0x0A01u, 0x0A02u},
    {0x0A3Cu, 0x0A3Cu}, {0x0A3Eu, 0x0A42u}, {0x0A47u, 0x0A48u},
    {0x0A4Bu, 0x0A4Du}, {0x0A51u, 0x0A51u}, {0x0A70u, 0x0A71u},
    {0x0A75u, 0x0A75u}, {0x0A81u, 0x0A82u}, {0x0ABCu, 0x0ABCu},
    {0x0ABEu, 0x0AC5u}, {0x0AC7u, 0x0AC8u}, {0x0ACDu, 0x0ACDu},
    {0x0AE2u, 0x0AE3u}, {0x0B01u, 0x0B01u}, {0x0B3Cu, 0x0B3Cu},
    {0x0B3Eu, 0x0B44u}, {0x0B47u, 0x0B48u}, {0x0B4Du, 0x0B4Du},
    {0x0B55u, 0x0B56u}, {0x0B62u, 0x0B63u}, {0x0B82u, 0x0B82u},
    {0x0BBEu, 0x0BC2u}, {0x0BC6u, 0x0BC8u}, {0x0BCAu, 0x0BCDu},
    {0x0BD7u, 0x0BD7u}, {0x0C00u, 0x0C00u}, {0x0C04u, 0x0C04u},
    {0x0C3Eu, 0x0C40u}, {0x0C46u, 0x0C48u}, {0x0C4Au, 0x0C4Du},
    {0x0C55u, 0x0C56u}, {0x0C62u, 0x0C63u}, {0x0C81u, 0x0C81u},
    {0x0CBCu, 0x0CBCu}, {0x0CBEu, 0x0CC4u}, {0x0CC6u, 0x0CC8u},
    {0x0CCAu, 0x0CCDu}, {0x0CD5u, 0x0CD6u}, {0x0CE2u, 0x0CE3u},
    {0x0D00u, 0x0D01u}, {0x0D3Bu, 0x0D3Cu}, {0x0D3Eu, 0x0D44u},
    {0x0D46u, 0x0D48u}, {0x0D4Au, 0x0D4Du}, {0x0D57u, 0x0D57u},
    {0x0D62u, 0x0D63u}, {0x0D81u, 0x0D81u}, {0x0DCAu, 0x0DCAu},
    {0x0DCFu, 0x0DD4u}, {0x0DD6u, 0x0DD6u}, {0x0DD8u, 0x0DDFu},
    {0x0E31u, 0x0E31u}, {0x0E34u, 0x0E3Au}, {0x0E47u, 0x0E4Eu},
    {0x0EB1u, 0x0EB1u}, {0x0EB4u, 0x0EBCu}, {0x0EC8u, 0x0ECDu},
    {0x0F18u, 0x0F19u}, {0x0F35u, 0x0F35u}, {0x0F37u, 0x0F37u},
    {0x0F39u, 0x0F39u}, {0x0F71u, 0x0F7Eu}, {0x0F80u, 0x0F84u},
    {0x0F86u, 0x0F87u}, {0x0F8Du, 0x0F97u}, {0x0F99u, 0x0FBCu},
    {0x0FC6u, 0x0FC6u}, {0x102Du, 0x1030u}, {0x1032u, 0x1037u},
    {0x1039u, 0x103Au}, {0x103Du, 0x103Eu}, {0x1058u, 0x1059u},
    {0x105Eu, 0x1060u}, {0x1071u, 0x1074u}, {0x1082u, 0x1082u},
    {0x1085u, 0x1086u}, {0x108Du, 0x108Du}, {0x109Du, 0x109Du},
    {0x135Du, 0x135Fu}, {0x1712u, 0x1714u}, {0x1732u, 0x1734u},
    {0x1752u, 0x1753u}, {0x1772u, 0x1773u}, {0x17B4u, 0x17B5u},
    {0x17B7u, 0x17BDu}, {0x17C6u, 0x17C6u}, {0x17C9u, 0x17D3u},
    {0x17DDu, 0x17DDu}, {0x180Bu, 0x180Du}, {0x1885u, 0x1886u},
    {0x18A9u, 0x18A9u}, {0x1920u, 0x1922u}, {0x1927u, 0x1928u},
    {0x1932u, 0x1932u}, {0x1939u, 0x193Bu}, {0x1A17u, 0x1A18u},
    {0x1A1Bu, 0x1A1Bu}, {0x1A56u, 0x1A56u}, {0x1A58u, 0x1A5Eu},
    {0x1A60u, 0x1A60u}, {0x1A62u, 0x1A62u}, {0x1A65u, 0x1A6Cu},
    {0x1A73u, 0x1A7Cu}, {0x1A7Fu, 0x1A7Fu}, {0x1AB0u, 0x1ACEu},
    {0x1B00u, 0x1B03u}, {0x1B34u, 0x1B34u}, {0x1B36u, 0x1B3Au},
    {0x1B3Cu, 0x1B3Cu}, {0x1B42u, 0x1B42u}, {0x1B6Bu, 0x1B73u},
    {0x1B80u, 0x1B81u}, {0x1BA2u, 0x1BA5u}, {0x1BA8u, 0x1BA9u},
    {0x1BABu, 0x1BADu}, {0x1BE6u, 0x1BE6u}, {0x1BE8u, 0x1BE9u},
    {0x1BEDu, 0x1BEDu}, {0x1BEFu, 0x1BF1u}, {0x1C2Cu, 0x1C33u},
    {0x1C36u, 0x1C37u}, {0x1CD0u, 0x1CD2u}, {0x1CD4u, 0x1CE0u},
    {0x1CE2u, 0x1CE8u}, {0x1CEDu, 0x1CEDu}, {0x1CF4u, 0x1CF4u},
    {0x1CF8u, 0x1CF9u}, {0x1DC0u, 0x1DFFu}, {0x200Cu, 0x200Du},
    {0x20D0u, 0x20F0u}, {0x2CEFu, 0x2CF1u}, {0x2D7Fu, 0x2D7Fu},
    {0x2DE0u, 0x2DFFu}, {0x302Au, 0x302Du}, {0x3099u, 0x309Au},
    {0xA66Fu, 0xA672u}, {0xA674u, 0xA67Du}, {0xA69Eu, 0xA69Fu},
    {0xA6F0u, 0xA6F1u}, {0xA802u, 0xA802u}, {0xA806u, 0xA806u},
    {0xA80Bu, 0xA80Bu}, {0xA825u, 0xA826u}, {0xA8C4u, 0xA8C5u},
    {0xA8E0u, 0xA8F1u}, {0xA8FFu, 0xA8FFu}, {0xA926u, 0xA92Du},
    {0xA947u, 0xA951u}, {0xA980u, 0xA982u}, {0xA9B3u, 0xA9B3u},
    {0xA9B6u, 0xA9B9u}, {0xA9BCu, 0xA9BDu}, {0xA9E5u, 0xA9E5u},
    {0xAA29u, 0xAA2Eu}, {0xAA31u, 0xAA32u}, {0xAA35u, 0xAA36u},
    {0xAA43u, 0xAA43u}, {0xAA4Cu, 0xAA4Cu}, {0xAA7Cu, 0xAA7Cu},
    {0xAAB0u, 0xAAB0u}, {0xAAB2u, 0xAAB4u}, {0xAAB7u, 0xAAB8u},
    {0xAABEu, 0xAABFu}, {0xAAC1u, 0xAAC1u}, {0xAAECu, 0xAAEDu},
    {0xAAF6u, 0xAAF6u}, {0xABE5u, 0xABE5u}, {0xABE8u, 0xABE8u},
    {0xABEDu, 0xABEDu}, {0xFB1Eu, 0xFB1Eu}, {0xFE00u, 0xFE0Fu},
    {0xFE20u, 0xFE2Fu}, {0xE0100u, 0xE01EFu},
};

/* Right-to-left strong letters (Hebrew, Arabic, Syriac, Thaana, NKo,
 * Samaritan, Mandaic and the Arabic/Hebrew presentation forms).  Arabic
 * punctuation and digits are classified separately below. */
static const QwComplexRange k_rtl_letters[] = {
    {0x05D0u, 0x05EAu}, {0x05EFu, 0x05F2u}, {0x0620u, 0x063Fu},
    {0x0641u, 0x064Au}, {0x066Eu, 0x066Fu}, {0x0671u, 0x06D3u},
    {0x06D5u, 0x06D5u}, {0x06E5u, 0x06E6u}, {0x06EEu, 0x06EFu},
    {0x06FAu, 0x06FCu}, {0x06FFu, 0x06FFu}, {0x0710u, 0x072Fu},
    {0x074Du, 0x074Fu}, {0x0750u, 0x077Fu}, {0x0780u, 0x07A5u},
    {0x07B1u, 0x07B1u}, {0x07CAu, 0x07EAu}, {0x0800u, 0x0815u},
    {0x0840u, 0x0858u}, {0x08A0u, 0x08B4u}, {0x08B6u, 0x08C7u},
    {0xFB1Du, 0xFB4Fu}, {0xFB50u, 0xFBB1u}, {0xFBD3u, 0xFD3Du},
    {0xFD50u, 0xFD8Fu}, {0xFD92u, 0xFDC7u}, {0xFDF0u, 0xFDFBu},
    {0xFE70u, 0xFE74u}, {0xFE76u, 0xFEFCu},
};

/* Left-to-right strong letters: Latin, Greek, Cyrillic, Armenian, Georgian,
 * CJK, kana, Hangul and the Indic letter ranges used by the reorder rules.
 * Anything not listed is neutral for bidi (ON). */
static const QwComplexRange k_ltr_letters[] = {
    {0x0041u, 0x005Au}, {0x0061u, 0x007Au}, {0x00AAu, 0x00AAu},
    {0x00B5u, 0x00B5u}, {0x00BAu, 0x00BAu}, {0x00C0u, 0x00D6u},
    {0x00D8u, 0x00F6u}, {0x00F8u, 0x02B8u}, {0x0370u, 0x0373u},
    {0x0376u, 0x0377u}, {0x037Bu, 0x037Du}, {0x037Fu, 0x037Fu},
    {0x0386u, 0x0386u}, {0x0388u, 0x03F5u}, {0x03F7u, 0x0481u},
    {0x048Au, 0x052Fu}, {0x0531u, 0x0556u}, {0x0561u, 0x0587u},
    {0x0904u, 0x0939u}, {0x093Du, 0x093Du}, {0x0950u, 0x0950u},
    {0x0958u, 0x0961u}, {0x0972u, 0x0980u}, {0x0985u, 0x09B9u},
    {0x09DCu, 0x09DFu}, {0x09F0u, 0x09F1u}, {0x0A05u, 0x0A0Au},
    {0x0A0Fu, 0x0A10u}, {0x0A13u, 0x0A28u}, {0x0A2Au, 0x0A30u},
    {0x0A32u, 0x0A33u}, {0x0A35u, 0x0A36u}, {0x0A38u, 0x0A39u},
    {0x0A59u, 0x0A5Cu}, {0x0A5Eu, 0x0A5Eu}, {0x0A72u, 0x0A74u},
    {0x0A85u, 0x0AB9u}, {0x0B05u, 0x0B39u}, {0x0B85u, 0x0BB9u},
    {0x0C05u, 0x0C39u}, {0x0C85u, 0x0CB9u}, {0x0D05u, 0x0D3Au},
    {0x0D85u, 0x0DC6u}, {0x10A0u, 0x10C5u}, {0x10D0u, 0x10FAu},
    {0x1E00u, 0x1FFFu}, {0x2C00u, 0x2C7Fu}, {0x3041u, 0x3096u},
    {0x309Du, 0x309Fu}, {0x30A1u, 0x30FAu}, {0x30FCu, 0x30FFu},
    {0x3400u, 0x4DBFu}, {0x4E00u, 0x9FFFu}, {0xAC00u, 0xD7A3u},
    {0xF900u, 0xFAFFu}, {0x20000u, 0x2FA1Fu}, {0xFF21u, 0xFF3Au},
    {0xFF41u, 0xFF5Au}, {0xFF66u, 0xFFDCu},
};

/* Pre-base vowel signs (Mc) that are painted before their base consonant in
 * visual order.  Tamil two-part vowels (U+0BCA..U+0BCC) are deliberately not
 * listed because moving only the pre-base part would need a split that T10
 * does not perform. */
static const uint32_t k_prebase_matras[] = {
    0x093Fu, 0x09BFu, 0x09C7u, 0x09C8u, 0x0A3Fu, 0x0ABFu, 0x0B3Fu,
    0x0B47u, 0x0B48u, 0x0BC6u, 0x0BC7u, 0x0BC8u, 0x0C46u, 0x0C47u,
    0x0C48u, 0x0CC6u, 0x0CC7u, 0x0CC8u, 0x0D46u, 0x0D47u, 0x0D48u,
    0x0DD9u, 0x0DDAu, 0x0DDBu,
};

int qw_pdf_complex_is_whitespace(uint32_t scalar) {
    return complex_in_ranges(k_whitespace,
                             sizeof(k_whitespace) / sizeof(k_whitespace[0]),
                             scalar);
}

int qw_pdf_complex_is_combining(uint32_t scalar) {
    return complex_in_ranges(k_combining,
                             sizeof(k_combining) / sizeof(k_combining[0]),
                             scalar);
}

static int complex_is_rtl_strong(uint32_t scalar) {
    return complex_in_ranges(k_rtl_letters,
                             sizeof(k_rtl_letters) / sizeof(k_rtl_letters[0]),
                             scalar);
}

int qw_pdf_complex_is_indic(uint32_t scalar) {
    return scalar >= 0x0900u && scalar <= 0x0DFFu;
}

int qw_pdf_complex_is_prebase_matra(uint32_t scalar) {
    size_t index;
    for (index = 0u; index < sizeof(k_prebase_matras) / sizeof(k_prebase_matras[0]);
         ++index) {
        if (k_prebase_matras[index] == scalar) {
            return 1;
        }
    }
    return 0;
}

int qw_pdf_complex_is_indic_base(uint32_t scalar) {
    if (!qw_pdf_complex_is_indic(scalar) || qw_pdf_complex_is_combining(scalar) ||
        qw_pdf_complex_is_prebase_matra(scalar)) {
        return 0;
    }
    return complex_in_ranges(k_ltr_letters,
                             sizeof(k_ltr_letters) / sizeof(k_ltr_letters[0]),
                             scalar);
}

int qw_pdf_complex_bidi_class(uint32_t scalar) {
    if (qw_pdf_complex_is_whitespace(scalar)) {
        return QW_COMPLEX_BIDI_WS;
    }
    if (qw_pdf_complex_is_combining(scalar)) {
        /* NSM is folded into its cluster before bidi runs; standalone marks
         * behave as neutral (ON). */
        return QW_COMPLEX_BIDI_ON;
    }
    if (scalar >= 0x0030u && scalar <= 0x0039u) {
        return QW_COMPLEX_BIDI_EN;
    }
    if ((scalar >= 0x0660u && scalar <= 0x0669u) ||
        (scalar >= 0x06F0u && scalar <= 0x06F9u)) {
        return QW_COMPLEX_BIDI_AN;
    }
    if (complex_is_rtl_strong(scalar)) {
        return QW_COMPLEX_BIDI_R;
    }
    if (complex_in_ranges(k_ltr_letters,
                          sizeof(k_ltr_letters) / sizeof(k_ltr_letters[0]),
                          scalar)) {
        return QW_COMPLEX_BIDI_L;
    }
    return QW_COMPLEX_BIDI_ON;
}

/* U+FB00..U+FB06 Latin ligature presentation forms -> base letters. */
static const uint32_t k_lig_ff[] = {0x0066u, 0x0066u};
static const uint32_t k_lig_fi[] = {0x0066u, 0x0069u};
static const uint32_t k_lig_fl[] = {0x0066u, 0x006Cu};
static const uint32_t k_lig_ffi[] = {0x0066u, 0x0066u, 0x0069u};
static const uint32_t k_lig_ffl[] = {0x0066u, 0x0066u, 0x006Cu};
static const uint32_t k_lig_st[] = {0x0073u, 0x0074u};

int qw_pdf_complex_expand_latin_ligature(uint32_t scalar,
                                         const uint32_t **out_scalars,
                                         uint32_t *out_count) {
    switch (scalar) {
    case 0xFB00u:
        *out_scalars = k_lig_ff;
        *out_count = 2u;
        return 1;
    case 0xFB01u:
        *out_scalars = k_lig_fi;
        *out_count = 2u;
        return 1;
    case 0xFB02u:
        *out_scalars = k_lig_fl;
        *out_count = 2u;
        return 1;
    case 0xFB03u:
        *out_scalars = k_lig_ffi;
        *out_count = 3u;
        return 1;
    case 0xFB04u:
        *out_scalars = k_lig_ffl;
        *out_count = 3u;
        return 1;
    case 0xFB05u:
    case 0xFB06u:
        *out_scalars = k_lig_st;
        *out_count = 2u;
        return 1;
    default:
        break;
    }
    *out_scalars = NULL;
    *out_count = 0u;
    return 0;
}

int qw_pdf_complex_is_latin_ligature_seq(const uint32_t *scalars,
                                         uint32_t count) {
    static const uint32_t k_seqs[][3] = {
        {0x0066u, 0x0069u, 0u}, {0x0066u, 0x006Cu, 0u},
        {0x0066u, 0x0066u, 0u}, {0x0066u, 0x0066u, 0x0069u},
        {0x0066u, 0x0066u, 0x006Cu}, {0x0073u, 0x0074u, 0u},
    };
    size_t index;
    if (scalars == NULL || count < 2u || count > 3u) {
        return 0;
    }
    for (index = 0u; index < sizeof(k_seqs) / sizeof(k_seqs[0]); ++index) {
        uint32_t length = k_seqs[index][2] != 0u ? 3u : 2u;
        uint32_t k;
        int match = 1;
        if (length != count) {
            continue;
        }
        for (k = 0u; k < count; ++k) {
            if (scalars[k] != k_seqs[index][k]) {
                match = 0;
                break;
            }
        }
        if (match) {
            return 1;
        }
    }
    return 0;
}

int qw_pdf_complex_is_arabic_ligature_seq(const uint32_t *scalars,
                                          uint32_t count) {
    static const uint32_t k_lam = 0x0644u;
    static const uint32_t k_alefs[] = {0x0627u, 0x0622u, 0x0623u, 0x0625u,
                                       0x0649u};
    size_t index;
    if (scalars == NULL || count != 2u || scalars[0] != k_lam) {
        return 0;
    }
    for (index = 0u; index < sizeof(k_alefs) / sizeof(k_alefs[0]); ++index) {
        if (scalars[1] == k_alefs[index]) {
            return 1;
        }
    }
    return 0;
}

int qw_pdf_complex_bidi_bracket(uint32_t scalar, uint32_t *paired_scalar) {
    uint32_t pair = 0u;
    int kind = 0;
    switch (scalar) {
    case 0x28u: pair = 0x29u; kind = 1; break; /* ( ) */
    case 0x29u: pair = 0x28u; kind = 2; break;
    case 0x5Bu: pair = 0x5Du; kind = 1; break; /* [ ] */
    case 0x5Du: pair = 0x5Bu; kind = 2; break;
    case 0x7Bu: pair = 0x7Du; kind = 1; break; /* { } */
    case 0x7Du: pair = 0x7Bu; kind = 2; break;
    default: break;
    }
    if (paired_scalar != NULL) *paired_scalar = pair;
    return kind;
}

#endif /* QUIREWISE_PDF_USE_UNICODE */
