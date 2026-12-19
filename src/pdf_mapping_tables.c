/*
 * T04 hand-written simple-font encoding tables.  The data is the standard
 * PDF 32000-1 Annex D repertoire plus the Adobe Glyph List subset needed to
 * resolve /Differences names; nothing here is generated from an external
 * project or file.
 */

#include "pdf_mapping_tables.h"

#include <string.h>

typedef struct QwPdfAglEntry {
    const char *name;
    uint32_t codepoint;
} QwPdfAglEntry;

/* Adobe Glyph List subset: ASCII, Latin-1, typographic punctuation, the
 * symbols used by WinAnsi/MacRoman/Standard encodings and common CFF names. */
static const QwPdfAglEntry qw_pdf_agl[] = {
    {"A", 0x0041u}, {"B", 0x0042u}, {"C", 0x0043u}, {"D", 0x0044u},
    {"E", 0x0045u}, {"F", 0x0046u}, {"G", 0x0047u}, {"H", 0x0048u},
    {"I", 0x0049u}, {"J", 0x004Au}, {"K", 0x004Bu}, {"L", 0x004Cu},
    {"M", 0x004Du}, {"N", 0x004Eu}, {"O", 0x004Fu}, {"P", 0x0050u},
    {"Q", 0x0051u}, {"R", 0x0052u}, {"S", 0x0053u}, {"T", 0x0054u},
    {"U", 0x0055u}, {"V", 0x0056u}, {"W", 0x0057u}, {"X", 0x0058u},
    {"Y", 0x0059u}, {"Z", 0x005Au},
    {"a", 0x0061u}, {"b", 0x0062u}, {"c", 0x0063u}, {"d", 0x0064u},
    {"e", 0x0065u}, {"f", 0x0066u}, {"g", 0x0067u}, {"h", 0x0068u},
    {"i", 0x0069u}, {"j", 0x006Au}, {"k", 0x006Bu}, {"l", 0x006Cu},
    {"m", 0x006Du}, {"n", 0x006Eu}, {"o", 0x006Fu}, {"p", 0x0070u},
    {"q", 0x0071u}, {"r", 0x0072u}, {"s", 0x0073u}, {"t", 0x0074u},
    {"u", 0x0075u}, {"v", 0x0076u}, {"w", 0x0077u}, {"x", 0x0078u},
    {"y", 0x0079u}, {"z", 0x007Au},
    {"zero", 0x0030u}, {"one", 0x0031u}, {"two", 0x0032u},
    {"three", 0x0033u}, {"four", 0x0034u}, {"five", 0x0035u},
    {"six", 0x0036u}, {"seven", 0x0037u}, {"eight", 0x0038u},
    {"nine", 0x0039u},
    {"space", 0x0020u}, {"exclam", 0x0021u}, {"quotedbl", 0x0022u},
    {"numbersign", 0x0023u}, {"dollar", 0x0024u}, {"percent", 0x0025u},
    {"ampersand", 0x0026u}, {"quotesingle", 0x0027u},
    {"parenleft", 0x0028u}, {"parenright", 0x0029u},
    {"asterisk", 0x002Au}, {"plus", 0x002Bu}, {"comma", 0x002Cu},
    {"hyphen", 0x002Du}, {"period", 0x002Eu}, {"slash", 0x002Fu},
    {"colon", 0x003Au}, {"semicolon", 0x003Bu}, {"less", 0x003Cu},
    {"equal", 0x003Du}, {"greater", 0x003Eu}, {"question", 0x003Fu},
    {"at", 0x0040u}, {"bracketleft", 0x005Bu},
    {"backslash", 0x005Cu}, {"bracketright", 0x005Du},
    {"asciicircum", 0x005Eu}, {"underscore", 0x005Fu}, {"grave", 0x0060u},
    {"braceleft", 0x007Bu}, {"bar", 0x007Cu}, {"braceright", 0x007Du},
    {"asciitilde", 0x007Eu},
    /* Latin-1 accented repertoire. */
    {"Agrave", 0x00C0u}, {"Aacute", 0x00C1u}, {"Acircumflex", 0x00C2u},
    {"Atilde", 0x00C3u}, {"Adieresis", 0x00C4u}, {"Aring", 0x00C5u},
    {"AE", 0x00C6u}, {"Ccedilla", 0x00C7u}, {"Egrave", 0x00C8u},
    {"Eacute", 0x00C9u}, {"Ecircumflex", 0x00CAu}, {"Edieresis", 0x00CBu},
    {"Igrave", 0x00CCu}, {"Iacute", 0x00CDu}, {"Icircumflex", 0x00CEu},
    {"Idieresis", 0x00CFu}, {"Eth", 0x00D0u}, {"Ntilde", 0x00D1u},
    {"Ograve", 0x00D2u}, {"Oacute", 0x00D3u}, {"Ocircumflex", 0x00D4u},
    {"Otilde", 0x00D5u}, {"Odieresis", 0x00D6u}, {"multiply", 0x00D7u},
    {"Oslash", 0x00D8u}, {"Ugrave", 0x00D9u}, {"Uacute", 0x00DAu},
    {"Ucircumflex", 0x00DBu}, {"Udieresis", 0x00DCu},
    {"Yacute", 0x00DDu}, {"Thorn", 0x00DEu}, {"germandbls", 0x00DFu},
    {"agrave", 0x00E0u}, {"aacute", 0x00E1u}, {"acircumflex", 0x00E2u},
    {"atilde", 0x00E3u}, {"adieresis", 0x00E4u}, {"aring", 0x00E5u},
    {"ae", 0x00E6u}, {"ccedilla", 0x00E7u}, {"egrave", 0x00E8u},
    {"eacute", 0x00E9u}, {"ecircumflex", 0x00EAu}, {"edieresis", 0x00EBu},
    {"igrave", 0x00ECu}, {"iacute", 0x00EDu}, {"icircumflex", 0x00EEu},
    {"idieresis", 0x00EFu}, {"eth", 0x00F0u}, {"ntilde", 0x00F1u},
    {"ograve", 0x00F2u}, {"oacute", 0x00F3u}, {"ocircumflex", 0x00F4u},
    {"otilde", 0x00F5u}, {"odieresis", 0x00F6u}, {"divide", 0x00F7u},
    {"oslash", 0x00F8u}, {"ugrave", 0x00F9u}, {"uacute", 0x00FAu},
    {"ucircumflex", 0x00FBu}, {"udieresis", 0x00FCu},
    {"yacute", 0x00FDu}, {"thorn", 0x00FEu}, {"ydieresis", 0x00FFu},
    /* Latin-1 punctuation and symbols. */
    {"nbspace", 0x00A0u}, {"exclamdown", 0x00A1u}, {"cent", 0x00A2u},
    {"sterling", 0x00A3u}, {"currency", 0x00A4u}, {"yen", 0x00A5u},
    {"brokenbar", 0x00A6u}, {"section", 0x00A7u}, {"dieresis", 0x00A8u},
    {"copyright", 0x00A9u}, {"ordfeminine", 0x00AAu},
    {"guillemotleft", 0x00ABu}, {"logicalnot", 0x00ACu},
    {"sfthyphen", 0x00ADu}, {"registered", 0x00AEu}, {"macron", 0x00AFu},
    {"degree", 0x00B0u}, {"plusminus", 0x00B1u},
    {"twosuperior", 0x00B2u}, {"threesuperior", 0x00B3u},
    {"acute", 0x00B4u}, {"mu", 0x00B5u}, {"paragraph", 0x00B6u},
    {"periodcentered", 0x00B7u}, {"cedilla", 0x00B8u},
    {"onesuperior", 0x00B9u}, {"ordmasculine", 0x00BAu},
    {"guillemotright", 0x00BBu}, {"onequarter", 0x00BCu},
    {"onehalf", 0x00BDu}, {"threequarters", 0x00BEu},
    {"questiondown", 0x00BFu},
    /* Typographic and symbol names. */
    {"quoteleft", 0x2018u}, {"quoteright", 0x2019u},
    {"quotedblleft", 0x201Cu}, {"quotedblright", 0x201Du},
    {"quotesinglbase", 0x201Au}, {"quotedblbase", 0x201Eu},
    {"endash", 0x2013u}, {"emdash", 0x2014u}, {"bullet", 0x2022u},
    {"ellipsis", 0x2026u}, {"dagger", 0x2020u}, {"daggerdbl", 0x2021u},
    {"perthousand", 0x2030u}, {"trademark", 0x2122u},
    {"fraction", 0x2044u}, {"florin", 0x0192u}, {"Euro", 0x20ACu},
    {"euro", 0x20ACu}, {"guilsinglleft", 0x2039u},
    {"guilsinglright", 0x203Au}, {"minus", 0x2212u},
    {"circumflex", 0x02C6u}, {"caron", 0x02C7u}, {"breve", 0x02D8u},
    {"dotaccent", 0x02D9u}, {"ring", 0x02DAu}, {"ogonek", 0x02DBu},
    {"tilde", 0x02DCu}, {"hungarumlaut", 0x02DDu},
    {"Lslash", 0x0141u}, {"lslash", 0x0142u}, {"OE", 0x0152u},
    {"oe", 0x0153u}, {"Scaron", 0x0160u}, {"scaron", 0x0161u},
    {"Ydieresis", 0x0178u}, {"Zcaron", 0x017Du}, {"zcaron", 0x017Eu},
    {"dotlessi", 0x0131u}, {"infinity", 0x221Eu},
    {"lessequal", 0x2264u}, {"greaterequal", 0x2265u},
    {"notequal", 0x2260u}, {"partialdiff", 0x2202u},
    {"summation", 0x2211u}, {"product", 0x220Fu}, {"pi", 0x03C0u},
    {"integral", 0x222Bu}, {"Omega", 0x2126u}, {"Omegagreek", 0x03A9u},
    {"radical", 0x221Au}, {"approxequal", 0x2248u}, {"Delta", 0x2206u},
    {"lozenge", 0x25CAu}, {"apple", 0xF8FFu},
    {"fi", 0xFB01u}, {"fl", 0xFB02u}, {"ff", 0xFB00u},
    {"ffi", 0xFB03u}, {"ffl", 0xFB04u}};

/* WinAnsiEncoding 0x80..0x9F (CP1252); zero means undefined. */
static const uint32_t qw_pdf_winansi_high[32] = {
    [0x00] = 0x20ACu, [0x02] = 0x201Au, [0x03] = 0x0192u,
    [0x04] = 0x201Eu, [0x05] = 0x2026u, [0x06] = 0x2020u,
    [0x07] = 0x2021u, [0x08] = 0x02C6u, [0x09] = 0x2030u,
    [0x0A] = 0x0160u, [0x0B] = 0x2039u, [0x0C] = 0x0152u,
    [0x0E] = 0x017Du, [0x11] = 0x2018u, [0x12] = 0x2019u,
    [0x13] = 0x201Cu, [0x14] = 0x201Du, [0x15] = 0x2022u,
    [0x16] = 0x2013u, [0x17] = 0x2014u, [0x18] = 0x02DCu,
    [0x19] = 0x2122u, [0x1A] = 0x0161u, [0x1B] = 0x203Au,
    [0x1C] = 0x0153u, [0x1E] = 0x017Eu, [0x1F] = 0x0178u
};

/* Mac OS Roman 0x80..0xFF; every entry is defined. */
static const uint32_t qw_pdf_macroman_high[128] = {
    0x00C4u, 0x00C5u, 0x00C7u, 0x00C9u, 0x00D1u, 0x00D6u, 0x00DCu, 0x00E1u,
    0x00E0u, 0x00E2u, 0x00E4u, 0x00E3u, 0x00E5u, 0x00E7u, 0x00E9u, 0x00E8u,
    0x00EAu, 0x00EBu, 0x00EDu, 0x00ECu, 0x00EEu, 0x00EFu, 0x00F1u, 0x00F3u,
    0x00F2u, 0x00F4u, 0x00F6u, 0x00F5u, 0x00FAu, 0x00F9u, 0x00FBu, 0x00FCu,
    0x2020u, 0x00B0u, 0x00A2u, 0x00A3u, 0x00A7u, 0x2022u, 0x00B6u, 0x00DFu,
    0x00AEu, 0x00A9u, 0x2122u, 0x00B4u, 0x00A8u, 0x2260u, 0x00C6u, 0x00D8u,
    0x221Eu, 0x00B1u, 0x2264u, 0x2265u, 0x00A5u, 0x00B5u, 0x2202u, 0x2211u,
    0x220Fu, 0x03C0u, 0x222Bu, 0x00AAu, 0x00BAu, 0x03A9u, 0x00E6u, 0x00F8u,
    0x00BFu, 0x00A1u, 0x00ACu, 0x221Au, 0x0192u, 0x2248u, 0x2206u, 0x00ABu,
    0x00BBu, 0x2026u, 0x00A0u, 0x00C0u, 0x00C3u, 0x00D5u, 0x0152u, 0x0153u,
    0x2013u, 0x2014u, 0x201Cu, 0x201Du, 0x2018u, 0x2019u, 0x00F7u, 0x25CAu,
    0x00FFu, 0x0178u, 0x2044u, 0x20ACu, 0x2039u, 0x203Au, 0xFB01u, 0xFB02u,
    0x2021u, 0x00B7u, 0x201Au, 0x201Eu, 0x2030u, 0x00C2u, 0x00CAu, 0x00C1u,
    0x00CBu, 0x00C8u, 0x00CDu, 0x00CEu, 0x00CFu, 0x00CCu, 0x00D3u, 0x00D4u,
    0xF8FFu, 0x00D2u, 0x00DAu, 0x00DBu, 0x00D9u, 0x0131u, 0x02C6u, 0x02DCu,
    0x00AFu, 0x02D8u, 0x02D9u, 0x02DAu, 0x00B8u, 0x02DDu, 0x02DBu, 0x02C7u
};

/* Adobe StandardEncoding 0xA1..0xFB (zero means not encoded). */
static const uint32_t qw_pdf_standard_high[128] = {
    [0x21] = 0x00A1u, [0x22] = 0x00A2u, [0x23] = 0x00A3u, [0x24] = 0x2044u,
    [0x25] = 0x00A5u, [0x26] = 0x0192u, [0x27] = 0x00A7u, [0x28] = 0x00A4u,
    [0x29] = 0x0027u, [0x2A] = 0x201Cu, [0x2B] = 0x00ABu, [0x2C] = 0x2039u,
    [0x2D] = 0x203Au, [0x2E] = 0xFB01u, [0x2F] = 0xFB02u, [0x31] = 0x2013u,
    [0x32] = 0x2020u, [0x33] = 0x2021u, [0x34] = 0x00B7u, [0x36] = 0x00B6u,
    [0x37] = 0x2022u, [0x38] = 0x201Au, [0x39] = 0x201Eu, [0x3A] = 0x201Du,
    [0x3B] = 0x00BBu, [0x3C] = 0x2026u, [0x3D] = 0x2030u, [0x3F] = 0x00BFu,
    [0x41] = 0x0060u, [0x42] = 0x00B4u, [0x43] = 0x02C6u, [0x44] = 0x02DCu,
    [0x45] = 0x00AFu, [0x46] = 0x02D8u, [0x47] = 0x02D9u, [0x48] = 0x00A8u,
    [0x4A] = 0x02DAu, [0x4B] = 0x00B8u, [0x4D] = 0x02DDu, [0x4E] = 0x02DBu,
    [0x4F] = 0x02C7u, [0x50] = 0x2014u, [0x61] = 0x00C6u, [0x63] = 0x00AAu,
    [0x68] = 0x0141u, [0x69] = 0x00D8u, [0x6A] = 0x0152u, [0x6B] = 0x00BAu,
    [0x71] = 0x00E6u, [0x75] = 0x0131u, [0x78] = 0x0142u, [0x79] = 0x00F8u,
    [0x7A] = 0x0153u, [0x7B] = 0x00DFu
};

QwPdfBaseEncoding qw_pdf_base_encoding_from_name(const char *name) {
    if (name == NULL) {
        return QW_PDF_BASE_NONE;
    }
    if (strcmp(name, "WinAnsiEncoding") == 0) {
        return QW_PDF_BASE_WINANSI;
    }
    if (strcmp(name, "MacRomanEncoding") == 0) {
        return QW_PDF_BASE_MACROMAN;
    }
    if (strcmp(name, "StandardEncoding") == 0) {
        return QW_PDF_BASE_STANDARD;
    }
    return QW_PDF_BASE_NONE;
}

const char *qw_pdf_base_encoding_name(QwPdfBaseEncoding encoding) {
    switch (encoding) {
        case QW_PDF_BASE_WINANSI: return "WinAnsiEncoding";
        case QW_PDF_BASE_MACROMAN: return "MacRomanEncoding";
        case QW_PDF_BASE_STANDARD: return "StandardEncoding";
        default: return "none";
    }
}

const char *qw_pdf_agl_name_for_unicode(uint32_t codepoint) {
    size_t index;

    for (index = 0u; index < sizeof(qw_pdf_agl) / sizeof(qw_pdf_agl[0]);
         index++) {
        if (qw_pdf_agl[index].codepoint == codepoint) {
            return qw_pdf_agl[index].name;
        }
    }
    return NULL;
}

static int agl_hex_codepoint(const char *digits, size_t length,
                             uint32_t *out_codepoint) {
    uint32_t value = 0u;
    size_t index;

    if (length < 4u || length > 6u) {
        return 0;
    }
    for (index = 0u; index < length; index++) {
        char character = digits[index];
        uint32_t digit;
        if (character >= '0' && character <= '9') {
            digit = (uint32_t)(character - '0');
        } else if (character >= 'A' && character <= 'F') {
            digit = (uint32_t)(character - 'A' + 10);
        } else if (character >= 'a' && character <= 'f') {
            digit = (uint32_t)(character - 'a' + 10);
        } else {
            return 0;
        }
        value = (value << 4) | digit;
    }
    if (value > 0x10FFFFu || (value >= 0xD800u && value <= 0xDFFFu)) {
        return 0;
    }
    *out_codepoint = value;
    return 1;
}

int qw_pdf_agl_lookup(const char *name, size_t length, uint32_t *out_scalars,
                      uint32_t max_scalars, uint32_t *out_count) {
    size_t index;

    if (name == NULL || out_scalars == NULL || out_count == NULL ||
        max_scalars == 0u) {
        return 0;
    }
    *out_count = 0u;
    for (index = 0u; index < sizeof(qw_pdf_agl) / sizeof(qw_pdf_agl[0]);
         index++) {
        if (strlen(qw_pdf_agl[index].name) == length &&
            memcmp(qw_pdf_agl[index].name, name, length) == 0) {
            out_scalars[0] = qw_pdf_agl[index].codepoint;
            *out_count = 1u;
            return 1;
        }
    }
    if (length == 7u && memcmp(name, "uni", 3u) == 0) {
        uint32_t codepoint;
        if (agl_hex_codepoint(name + 3, 4u, &codepoint)) {
            out_scalars[0] = codepoint;
            *out_count = 1u;
            return 1;
        }
        return 0;
    }
    if (length >= 5u && length <= 7u && name[0] == 'u') {
        uint32_t codepoint;
        if (agl_hex_codepoint(name + 1, length - 1u, &codepoint)) {
            out_scalars[0] = codepoint;
            *out_count = 1u;
            return 1;
        }
    }
    return 0;
}

int qw_pdf_base_lookup(QwPdfBaseEncoding encoding, uint32_t code,
                       uint32_t *out_unicode, const char **out_glyph_name) {
    uint32_t unicode = 0u;
    const char *glyph_name = NULL;

    if (code > 255u) {
        return 0;
    }
    if (encoding == QW_PDF_BASE_WINANSI) {
        if (code >= 0x20u && code <= 0x7Eu) {
            unicode = code;
        } else if (code >= 0x80u && code <= 0x9Fu) {
            unicode = qw_pdf_winansi_high[code - 0x80u];
        } else if (code >= 0xA0u) {
            unicode = code;
        }
        if (unicode == 0u) {
            return 0;
        }
        if (code == 0xA0u) {
            glyph_name = "space";
        } else if (code == 0xADu) {
            glyph_name = "hyphen";
        } else {
            glyph_name = qw_pdf_agl_name_for_unicode(unicode);
        }
    } else if (encoding == QW_PDF_BASE_MACROMAN) {
        if (code >= 0x20u && code <= 0x7Eu) {
            unicode = code;
        } else if (code >= 0x80u) {
            unicode = qw_pdf_macroman_high[code - 0x80u];
        }
        if (unicode == 0u) {
            return 0;
        }
        glyph_name = code == 0xCAu ? "space"
                                   : qw_pdf_agl_name_for_unicode(unicode);
    } else if (encoding == QW_PDF_BASE_STANDARD) {
        if (code >= 0x20u && code <= 0x7Eu) {
            if (code == 0x27u) {
                unicode = 0x2019u;
            } else if (code == 0x60u) {
                unicode = 0x2018u;
            } else {
                unicode = code;
            }
        } else if (code >= 0x80u) {
            unicode = qw_pdf_standard_high[code - 0x80u];
        }
        if (unicode == 0u) {
            return 0;
        }
        glyph_name = qw_pdf_agl_name_for_unicode(unicode);
    } else {
        return 0;
    }
    if (out_unicode != NULL) {
        *out_unicode = unicode;
    }
    if (out_glyph_name != NULL) {
        *out_glyph_name = glyph_name;
    }
    return 1;
}
