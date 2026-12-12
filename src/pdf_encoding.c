/*
 * PDF text encodings.
 *
 * Implements the private contract in pdf_encoding.h:
 *   - the three predefined simple-font encodings plus /Differences;
 *   - PDFDocEncoding (PDF 32000 Annex D.2) and BOM-tagged Unicode strings;
 *   - Adobe glyph name -> Unicode for the Latin/typographic repertoire;
 *   - ToUnicode CMaps (codespace ranges, bfchar and bfrange).
 *
 * Everything that outlives a call is allocated from the caller's arena; the
 * UTF-8 decoders append to a caller owned QwBuffer. Malformed input is either
 * repaired by the fallbacks described below or rejected with a status; it is
 * never allowed to read out of bounds.
 */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "quirewise/pdf/internal/pdf_internal.h"
#include "pdf_encoding.h"

/* A CMap code is at most 4 bytes; destination strings are short UTF-16BE. */
#define QW_PDF_CMAP_MAX_CODE_BYTES 4u
#define QW_PDF_CMAP_MAX_DST_BYTES 64u
/* A single bfrange must stay small enough to be a font mapping, not a dump. */
#define QW_PDF_CMAP_MAX_RANGE_SIZE 65536u
/* Upper bound on stored mappings, so a crafted stream cannot fill the arena. */
#define QW_PDF_CMAP_MAX_MAPPINGS 1048576u

/* --------------------------------------------------------------- UTF-8 --- */

static int qw_pdf_utf8_append(QwBuffer *out, uint32_t codepoint) {
    uint8_t encoded[4];
    size_t length;

    if (codepoint > 0x10FFFFu ||
        (codepoint >= 0xD800u && codepoint <= 0xDFFFu)) {
        codepoint = 0xFFFDu;
    }
    if (codepoint < 0x80u) {
        encoded[0] = (uint8_t)codepoint;
        length = 1u;
    } else if (codepoint < 0x800u) {
        encoded[0] = (uint8_t)(0xC0u | (codepoint >> 6));
        encoded[1] = (uint8_t)(0x80u | (codepoint & 0x3Fu));
        length = 2u;
    } else if (codepoint < 0x10000u) {
        encoded[0] = (uint8_t)(0xE0u | (codepoint >> 12));
        encoded[1] = (uint8_t)(0x80u | ((codepoint >> 6) & 0x3Fu));
        encoded[2] = (uint8_t)(0x80u | (codepoint & 0x3Fu));
        length = 3u;
    } else {
        encoded[0] = (uint8_t)(0xF0u | (codepoint >> 18));
        encoded[1] = (uint8_t)(0x80u | ((codepoint >> 12) & 0x3Fu));
        encoded[2] = (uint8_t)(0x80u | ((codepoint >> 6) & 0x3Fu));
        encoded[3] = (uint8_t)(0x80u | (codepoint & 0x3Fu));
        length = 4u;
    }
    return qw_buffer_append(out, encoded, length);
}

/* Decodes UTF-16BE code units, combining surrogate pairs. Unpaired or
 * truncated units become U+FFFD so callers always get well formed UTF-8. */
static int qw_pdf_utf16be_append(QwBuffer *out, const uint8_t *data,
                                 size_t size) {
    size_t position = 0u;
    int status;

    while (position + 1u < size) {
        uint32_t unit = ((uint32_t)data[position] << 8) | (uint32_t)data[position + 1u];
        position += 2u;
        if (unit >= 0xD800u && unit <= 0xDBFFu) {
            if (position + 1u < size) {
                uint32_t low =
                    ((uint32_t)data[position] << 8) | (uint32_t)data[position + 1u];
                if (low >= 0xDC00u && low <= 0xDFFFu) {
                    position += 2u;
                    unit = 0x10000u + ((unit - 0xD800u) << 10) +
                           (low - 0xDC00u);
                } else {
                    unit = 0xFFFDu;
                }
            } else {
                unit = 0xFFFDu;
            }
        } else if (unit >= 0xDC00u && unit <= 0xDFFFu) {
            unit = 0xFFFDu;
        }
        status = qw_pdf_utf8_append(out, unit);
        if (status != QW_STATUS_OK) {
            return status;
        }
    }
    if (position < size) {
        /* Odd trailing byte: the string is malformed. */
        status = qw_pdf_utf8_append(out, 0xFFFDu);
        if (status != QW_STATUS_OK) {
            return status;
        }
    }
    return QW_STATUS_OK;
}

/* ------------------------------------------------------- glyph names ----- */

typedef struct QwPdfGlyphEntry {
    const char *name;
    uint32_t codepoint;
} QwPdfGlyphEntry;

/* Adobe Glyph List subset: ASCII, Latin-1, typographic punctuation and the
 * symbol names commonly used by PDF font differences arrays. */
static const QwPdfGlyphEntry qw_pdf_glyphs[] = {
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
    /* Additional Latin-1 punctuation and symbols. */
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
    {"lozenge", 0x25CAu},
    {"fi", 0xFB01u}, {"fl", 0xFB02u}, {"ff", 0xFB00u},
    {"ffi", 0xFB03u}, {"ffl", 0xFB04u}};

static int qw_pdf_hex_value(int character) {
    if (character >= '0' && character <= '9') {
        return character - '0';
    }
    if (character >= 'A' && character <= 'F') {
        return character - 'A' + 10;
    }
    if (character >= 'a' && character <= 'f') {
        return character - 'a' + 10;
    }
    return -1;
}

static int qw_pdf_glyph_hex_codepoint(const char *digits, size_t length,
                                      uint32_t *out_codepoint) {
    uint32_t value = 0u;
    size_t index;

    if (length < 1u || length > 6u) {
        return QW_STATUS_ERR_FORMAT;
    }
    for (index = 0u; index < length; index++) {
        int digit = qw_pdf_hex_value((unsigned char)digits[index]);
        if (digit < 0) {
            return QW_STATUS_ERR_FORMAT;
        }
        value = (value << 4) | (uint32_t)digit;
    }
    if (value > 0x10FFFFu || (value >= 0xD800u && value <= 0xDFFFu)) {
        return QW_STATUS_ERR_FORMAT;
    }
    *out_codepoint = value;
    return QW_STATUS_OK;
}

/* Resolves an Adobe glyph name to one Unicode scalar value. Supports the
 * table above plus the "uniXXXX" and "uXXXXXX" conventions. */
static int qw_pdf_glyph_codepoint(const char *name, size_t length,
                                  uint32_t *out_codepoint) {
    size_t index;

    if (name == NULL || out_codepoint == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    for (index = 0u; index < sizeof(qw_pdf_glyphs) / sizeof(qw_pdf_glyphs[0]);
         index++) {
        if (strlen(qw_pdf_glyphs[index].name) == length &&
            memcmp(qw_pdf_glyphs[index].name, name, length) == 0) {
            *out_codepoint = qw_pdf_glyphs[index].codepoint;
            return QW_STATUS_OK;
        }
    }
    if (length == 7u && memcmp(name, "uni", 3u) == 0) {
        return qw_pdf_glyph_hex_codepoint(name + 3, 4u, out_codepoint);
    }
    if (length >= 5u && length <= 7u && name[0] == 'u') {
        return qw_pdf_glyph_hex_codepoint(name + 1, length - 1u, out_codepoint);
    }
    return QW_STATUS_ERR_FORMAT;
}

int qw_pdf_glyph_to_utf8(const char *name, size_t length, QwBuffer *out) {
    uint32_t codepoint;
    int status;

    if (name == NULL || out == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    status = qw_pdf_glyph_codepoint(name, length, &codepoint);
    if (status != QW_STATUS_OK) {
        return status;
    }
    return qw_pdf_utf8_append(out, codepoint);
}

/* --------------------------------------------- simple-font encodings ----- */

struct QwPdfEncoding {
    uint32_t codepoint[256];
};

/* CP1252, i.e. the WinAnsiEncoding 0x80..0x9F range. Zero means "undefined",
 * which falls back to Latin-1 as required for codes without a mapping. */
static const uint32_t qw_pdf_winansi_high[32] = {
    [0x00] = 0x20ACu, /* euro */
    [0x02] = 0x201Au, /* quotesinglbase */
    [0x03] = 0x0192u, /* florin */
    [0x04] = 0x201Eu, /* quotedblbase */
    [0x05] = 0x2026u, /* ellipsis */
    [0x06] = 0x2020u, /* dagger */
    [0x07] = 0x2021u, /* daggerdbl */
    [0x08] = 0x02C6u, /* circumflex */
    [0x09] = 0x2030u, /* perthousand */
    [0x0A] = 0x0160u, /* Scaron */
    [0x0B] = 0x2039u, /* guilsinglleft */
    [0x0C] = 0x0152u, /* OE */
    [0x0E] = 0x017Du, /* Zcaron */
    [0x11] = 0x2018u, /* quoteleft */
    [0x12] = 0x2019u, /* quoteright */
    [0x13] = 0x201Cu, /* quotedblleft */
    [0x14] = 0x201Du, /* quotedblright */
    [0x15] = 0x2022u, /* bullet */
    [0x16] = 0x2013u, /* endash */
    [0x17] = 0x2014u, /* emdash */
    [0x18] = 0x02DCu, /* tilde */
    [0x19] = 0x2122u, /* trademark */
    [0x1A] = 0x0161u, /* scaron */
    [0x1B] = 0x203Au, /* guilsinglright */
    [0x1C] = 0x0153u, /* oe */
    [0x1E] = 0x017Eu, /* zcaron */
    [0x1F] = 0x0178u  /* Ydieresis */
};

/* Mac OS Roman, 0x80..0xFF. */
static const uint32_t qw_pdf_macroman_high[128] = {
    [0x00] = 0x00C4u, [0x01] = 0x00C5u, [0x02] = 0x00C7u, [0x03] = 0x00C9u,
    [0x04] = 0x00D1u, [0x05] = 0x00D6u, [0x06] = 0x00DCu, [0x07] = 0x00E1u,
    [0x08] = 0x00E0u, [0x09] = 0x00E2u, [0x0A] = 0x00E4u, [0x0B] = 0x00E3u,
    [0x0C] = 0x00E5u, [0x0D] = 0x00E7u, [0x0E] = 0x00E9u, [0x0F] = 0x00E8u,
    [0x10] = 0x00EAu, [0x11] = 0x00EBu, [0x12] = 0x00EDu, [0x13] = 0x00ECu,
    [0x14] = 0x00EEu, [0x15] = 0x00EFu, [0x16] = 0x00F1u, [0x17] = 0x00F3u,
    [0x18] = 0x00F2u, [0x19] = 0x00F4u, [0x1A] = 0x00F6u, [0x1B] = 0x00F5u,
    [0x1C] = 0x00FAu, [0x1D] = 0x00F9u, [0x1E] = 0x00FBu, [0x1F] = 0x00FCu,
    [0x20] = 0x2020u, [0x21] = 0x00B0u, [0x22] = 0x00A2u, [0x23] = 0x00A3u,
    [0x24] = 0x00A7u, [0x25] = 0x2022u, [0x26] = 0x00B6u, [0x27] = 0x00DFu,
    [0x28] = 0x00AEu, [0x29] = 0x00A9u, [0x2A] = 0x2122u, [0x2B] = 0x00B4u,
    [0x2C] = 0x00A8u, [0x2D] = 0x2260u, [0x2E] = 0x00C6u, [0x2F] = 0x00D8u,
    [0x30] = 0x221Eu, [0x31] = 0x00B1u, [0x32] = 0x2264u, [0x33] = 0x2265u,
    [0x34] = 0x00A5u, [0x35] = 0x00B5u, [0x36] = 0x2202u, [0x37] = 0x2211u,
    [0x38] = 0x220Fu, [0x39] = 0x03C0u, [0x3A] = 0x222Bu, [0x3B] = 0x00AAu,
    [0x3C] = 0x00BAu, [0x3D] = 0x03A9u, [0x3E] = 0x00E6u, [0x3F] = 0x00F8u,
    [0x40] = 0x00BFu, [0x41] = 0x00A1u, [0x42] = 0x00ACu, [0x43] = 0x221Au,
    [0x44] = 0x0192u, [0x45] = 0x2248u, [0x46] = 0x2206u, [0x47] = 0x00ABu,
    [0x48] = 0x00BBu, [0x49] = 0x2026u, [0x4A] = 0x00A0u, [0x4B] = 0x00C0u,
    [0x4C] = 0x00C3u, [0x4D] = 0x00D5u, [0x4E] = 0x0152u, [0x4F] = 0x0153u,
    [0x50] = 0x2013u, [0x51] = 0x2014u, [0x52] = 0x201Cu, [0x53] = 0x201Du,
    [0x54] = 0x2018u, [0x55] = 0x2019u, [0x56] = 0x00F7u, [0x57] = 0x25CAu,
    [0x58] = 0x00FFu, [0x59] = 0x0178u, [0x5A] = 0x2044u, [0x5B] = 0x20ACu,
    [0x5C] = 0x2039u, [0x5D] = 0x203Au, [0x5E] = 0xFB01u, [0x5F] = 0xFB02u,
    [0x60] = 0x2021u, [0x61] = 0x00B7u, [0x62] = 0x201Au, [0x63] = 0x201Eu,
    [0x64] = 0x2030u, [0x65] = 0x00C2u, [0x66] = 0x00CAu, [0x67] = 0x00C1u,
    [0x68] = 0x00CBu, [0x69] = 0x00C8u, [0x6A] = 0x00CDu, [0x6B] = 0x00CEu,
    [0x6C] = 0x00CFu, [0x6D] = 0x00CCu, [0x6E] = 0x00D3u, [0x6F] = 0x00D4u,
    [0x70] = 0xF8FFu, [0x71] = 0x00D2u, [0x72] = 0x00DAu, [0x73] = 0x00DBu,
    [0x74] = 0x00D9u, [0x75] = 0x0131u, [0x76] = 0x02C6u, [0x77] = 0x02DCu,
    [0x78] = 0x00AFu, [0x79] = 0x02D8u, [0x7A] = 0x02D9u, [0x7B] = 0x02DAu,
    [0x7C] = 0x00B8u, [0x7D] = 0x02DDu, [0x7E] = 0x02DBu, [0x7F] = 0x02C7u
};

/* Adobe StandardEncoding, 0x80..0xFF (zero means "not encoded"). */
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

static void qw_pdf_encoding_fill_base(QwPdfEncoding *encoding,
                                      const char *base_name) {
    size_t index;

    for (index = 0u; index < 256u; index++) {
        encoding->codepoint[index] = (uint32_t)index;
    }
    if (base_name != NULL && strcmp(base_name, "MacRomanEncoding") == 0) {
        for (index = 0u; index < 128u; index++) {
            encoding->codepoint[0x80u + index] = qw_pdf_macroman_high[index];
        }
        return;
    }
    if (base_name != NULL && strcmp(base_name, "StandardEncoding") == 0) {
        encoding->codepoint[0x27u] = 0x2019u; /* quoteright */
        encoding->codepoint[0x60u] = 0x2018u; /* quoteleft */
        for (index = 0u; index < 128u; index++) {
            if (qw_pdf_standard_high[index] != 0u) {
                encoding->codepoint[0x80u + index] =
                    qw_pdf_standard_high[index];
            }
        }
        return;
    }
    /* WinAnsiEncoding is the default, including for unknown names. */
    for (index = 0u; index < 32u; index++) {
        if (qw_pdf_winansi_high[index] != 0u) {
            encoding->codepoint[0x80u + index] = qw_pdf_winansi_high[index];
        }
    }
}

int qw_pdf_encoding_create(QwArena *arena, const char *base_name,
                           int first_code, const char *const *glyph_names,
                           size_t glyph_count, QwPdfEncoding **out) {
    QwPdfEncoding *encoding;
    size_t index;

    if (arena == NULL || out == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (glyph_names == NULL && glyph_count > 0u) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    *out = NULL;
    encoding = (QwPdfEncoding *)qw_arena_zalloc(arena, sizeof(*encoding),
                                                sizeof(void *));
    if (encoding == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    qw_pdf_encoding_fill_base(encoding, base_name);
    for (index = 0u; index < glyph_count; index++) {
        const char *name = glyph_names[index];
        long long code = (long long)first_code + (long long)index;
        uint32_t codepoint;
        size_t length;

        if (name == NULL || code < 0 || code > 255) {
            continue;
        }
        length = strlen(name);
        if (length == 0u) {
            continue;
        }
        /* Names outside the supported glyph list leave the base mapping in
         * place: real documents routinely use subset glyph names such as
         * "g17" and dropping the whole encoding for them would lose text. */
        if (qw_pdf_glyph_codepoint(name, length, &codepoint) == QW_STATUS_OK) {
            encoding->codepoint[(size_t)code] = codepoint;
        }
    }
    *out = encoding;
    return QW_STATUS_OK;
}

int qw_pdf_encoding_decode(const QwPdfEncoding *encoding, const uint8_t *data,
                           size_t size, QwBuffer *out) {
    size_t index;

    if (encoding == NULL || out == NULL || (data == NULL && size > 0u)) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    for (index = 0u; index < size; index++) {
        int status = qw_pdf_utf8_append(out, encoding->codepoint[data[index]]);
        if (status != QW_STATUS_OK) {
            return status;
        }
    }
    return QW_STATUS_OK;
}

/* ------------------------------------------------------- PDFDocEncoding --- */

/* PDF 32000-1 Annex D.2: accents live in 0x18..0x1F, typographic symbols in
 * 0x80..0x9F and the Euro sign replaces NBSP at 0xA0. */
static uint32_t qw_pdf_pdfdoc_codepoint(uint8_t code) {
    static const uint32_t accents[8] = {0x02D8u, 0x02C7u, 0x02C6u, 0x02D9u,
                                        0x02DDu, 0x02DBu, 0x02DAu, 0x02DCu};
    static const uint32_t special[0x21] = {
        [0x00] = 0x2022u, [0x01] = 0x2020u, [0x02] = 0x2021u,
        [0x03] = 0x2026u, [0x04] = 0x2014u, [0x05] = 0x2013u,
        [0x06] = 0x0192u, [0x07] = 0x2044u, [0x08] = 0x2039u,
        [0x09] = 0x203Au, [0x0A] = 0x2212u, [0x0B] = 0x2030u,
        [0x0C] = 0x201Eu, [0x0D] = 0x201Cu, [0x0E] = 0x201Du,
        [0x0F] = 0x2018u, [0x10] = 0x2019u, [0x11] = 0x201Au,
        [0x12] = 0x2122u, [0x13] = 0xFB01u, [0x14] = 0xFB02u,
        [0x15] = 0x0141u, [0x16] = 0x0152u, [0x17] = 0x0160u,
        [0x18] = 0x0178u, [0x19] = 0x017Du, [0x1A] = 0x0131u,
        [0x1B] = 0x0142u, [0x1C] = 0x0153u, [0x1D] = 0x0161u,
        [0x1E] = 0x017Eu, [0x20] = 0x20ACu};

    if (code < 0x18u) {
        return (uint32_t)code;
    }
    if (code < 0x20u) {
        return accents[code - 0x18u];
    }
    if (code < 0x80u) {
        return (uint32_t)code;
    }
    if (code <= 0xA0u) {
        uint32_t mapped = special[code - 0x80u];
        return mapped != 0u ? mapped : (uint32_t)code;
    }
    return (uint32_t)code;
}

int qw_pdf_decode_pdfdoc(const uint8_t *data, size_t size, QwBuffer *out) {
    size_t index;

    if (out == NULL || (data == NULL && size > 0u)) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (size >= 2u && data[0] == 0xFEu && data[1] == 0xFFu) {
        return qw_pdf_utf16be_append(out, data + 2, size - 2u);
    }
    if (size >= 3u && data[0] == 0xEFu && data[1] == 0xBBu &&
        data[2] == 0xBFu) {
        return qw_buffer_append(out, data + 3, size - 3u);
    }
    for (index = 0u; index < size; index++) {
        int status = qw_pdf_utf8_append(out, qw_pdf_pdfdoc_codepoint(data[index]));
        if (status != QW_STATUS_OK) {
            return status;
        }
    }
    return QW_STATUS_OK;
}

/* -------------------------------------------------------------- CMap ----- */

typedef struct QwPdfCMapEntry {
    uint32_t code;
    uint8_t *destination;
    size_t destination_size;
} QwPdfCMapEntry;

typedef struct QwPdfCMapRange {
    uint32_t low;
    uint32_t high;
    uint8_t *destination;
    size_t destination_size;
} QwPdfCMapRange;

struct QwPdfCMap {
    size_t code_length;
    QwPdfCMapEntry *entries;
    size_t entry_count;
    QwPdfCMapRange *ranges;
    size_t range_count;
};

typedef struct QwPdfCMapVector {
    uint8_t *items;
    size_t count;
    size_t capacity;
    size_t item_size;
} QwPdfCMapVector;

static int qw_pdf_cmap_vector_push(QwArena *arena, QwPdfCMapVector *vector,
                                   void **out_item) {
    if (vector->count >= vector->capacity) {
        size_t capacity = vector->capacity == 0u ? 16u : vector->capacity * 2u;
        uint8_t *items;

        if (capacity > QW_PDF_CMAP_MAX_MAPPINGS) {
            return QW_STATUS_ERR_FORMAT;
        }
        items = (uint8_t *)qw_arena_alloc(arena, capacity * vector->item_size,
                                          sizeof(void *));
        if (items == NULL) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        if (vector->items != NULL && vector->count > 0u) {
            memcpy(items, vector->items, vector->count * vector->item_size);
        }
        vector->items = items;
        vector->capacity = capacity;
    }
    *out_item = vector->items + vector->count * vector->item_size;
    memset(*out_item, 0, vector->item_size);
    vector->count++;
    return QW_STATUS_OK;
}

typedef enum QwPdfCMapTokenKind {
    QW_PDF_CMAP_TOKEN_EOF = 0,
    QW_PDF_CMAP_TOKEN_WORD = 1,
    QW_PDF_CMAP_TOKEN_HEX = 2,
    QW_PDF_CMAP_TOKEN_ARRAY_OPEN = 3,
    QW_PDF_CMAP_TOKEN_ARRAY_CLOSE = 4,
    QW_PDF_CMAP_TOKEN_OTHER = 5
} QwPdfCMapTokenKind;

typedef struct QwPdfCMapToken {
    QwPdfCMapTokenKind kind;
    const uint8_t *text; /* WORD contents (not NUL terminated) */
    size_t text_size;
    const uint8_t *hex; /* HEX contents, first byte after '<' */
    size_t hex_span;    /* bytes between '<' and '>' */
    size_t hex_digits;  /* number of valid hexadecimal digits */
} QwPdfCMapToken;

typedef struct QwPdfCMapParser {
    QwArena *arena;
    const uint8_t *data;
    size_t size;
    size_t position;
    QwPdfCMapVector entries;
    QwPdfCMapVector ranges;
    size_t min_code_length; /* 0 until a codespace range is seen */
} QwPdfCMapParser;

static int qw_pdf_cmap_is_space(int character) {
    return character == 0x00 || character == 0x09 || character == 0x0A ||
           character == 0x0C || character == 0x0D || character == 0x20;
}

static int qw_pdf_cmap_is_delimiter(int character) {
    return character == '(' || character == ')' || character == '<' ||
           character == '>' || character == '[' || character == ']' ||
           character == '{' || character == '}' || character == '/' ||
           character == '%';
}

static void qw_pdf_cmap_skip_space(QwPdfCMapParser *parser) {
    for (;;) {
        while (parser->position < parser->size &&
               qw_pdf_cmap_is_space(parser->data[parser->position])) {
            parser->position++;
        }
        if (parser->position < parser->size &&
            parser->data[parser->position] == '%') {
            while (parser->position < parser->size &&
                   parser->data[parser->position] != '\n' &&
                   parser->data[parser->position] != '\r') {
                parser->position++;
            }
            continue;
        }
        return;
    }
}

static void qw_pdf_cmap_skip_literal(QwPdfCMapParser *parser) {
    int depth = 1;

    parser->position++; /* opening parenthesis */
    while (parser->position < parser->size) {
        uint8_t character = parser->data[parser->position++];
        if (character == '\\') {
            if (parser->position < parser->size) {
                parser->position++;
            }
            continue;
        }
        if (character == '(') {
            depth++;
        } else if (character == ')') {
            depth--;
            if (depth == 0) {
                return;
            }
        }
    }
}

static int qw_pdf_cmap_next_token(QwPdfCMapParser *parser,
                                  QwPdfCMapToken *token) {
    memset(token, 0, sizeof(*token));
    qw_pdf_cmap_skip_space(parser);
    if (parser->position >= parser->size) {
        token->kind = QW_PDF_CMAP_TOKEN_EOF;
        return QW_STATUS_OK;
    }
    {
        uint8_t character = parser->data[parser->position];
        if (character == '<') {
            if (parser->position + 1u < parser->size &&
                parser->data[parser->position + 1u] == '<') {
                parser->position += 2u;
                token->kind = QW_PDF_CMAP_TOKEN_OTHER;
                return QW_STATUS_OK;
            }
            {
                size_t start = parser->position + 1u;
                size_t cursor = start;
                size_t digits = 0u;
                while (cursor < parser->size && parser->data[cursor] != '>') {
                    if (qw_pdf_hex_value(parser->data[cursor]) >= 0) {
                        digits++;
                    }
                    cursor++;
                }
                token->kind = QW_PDF_CMAP_TOKEN_HEX;
                token->hex = parser->data + start;
                token->hex_span = cursor - start;
                token->hex_digits = digits;
                parser->position = cursor < parser->size ? cursor + 1u : cursor;
                return QW_STATUS_OK;
            }
        }
        if (character == '>') {
            parser->position++;
            if (parser->position < parser->size &&
                parser->data[parser->position] == '>') {
                parser->position++;
            }
            token->kind = QW_PDF_CMAP_TOKEN_OTHER;
            return QW_STATUS_OK;
        }
        if (character == '(') {
            qw_pdf_cmap_skip_literal(parser);
            token->kind = QW_PDF_CMAP_TOKEN_OTHER;
            return QW_STATUS_OK;
        }
        if (character == '[') {
            parser->position++;
            token->kind = QW_PDF_CMAP_TOKEN_ARRAY_OPEN;
            return QW_STATUS_OK;
        }
        if (character == ']') {
            parser->position++;
            token->kind = QW_PDF_CMAP_TOKEN_ARRAY_CLOSE;
            return QW_STATUS_OK;
        }
        if (character == '{' || character == '}' || character == '/' ||
            character == ')' || character == '%') {
            parser->position++;
            token->kind = QW_PDF_CMAP_TOKEN_OTHER;
            return QW_STATUS_OK;
        }
        {
            size_t start = parser->position;
            while (parser->position < parser->size &&
                   !qw_pdf_cmap_is_space(parser->data[parser->position]) &&
                   !qw_pdf_cmap_is_delimiter(
                       parser->data[parser->position])) {
                parser->position++;
            }
            token->kind = QW_PDF_CMAP_TOKEN_WORD;
            token->text = parser->data + start;
            token->text_size = parser->position - start;
            return QW_STATUS_OK;
        }
    }
}

static int qw_pdf_cmap_word_is(const QwPdfCMapToken *token, const char *word) {
    size_t length = strlen(word);
    return token->kind == QW_PDF_CMAP_TOKEN_WORD && token->text_size == length &&
           memcmp(token->text, word, length) == 0;
}

static size_t qw_pdf_cmap_hex_size(const QwPdfCMapToken *token) {
    return (token->hex_digits + 1u) / 2u;
}

static void qw_pdf_cmap_hex_write(const QwPdfCMapToken *token, uint8_t *out) {
    size_t used = 0u;
    int high = -1;
    size_t index;

    for (index = 0u; index < token->hex_span; index++) {
        int digit = qw_pdf_hex_value(token->hex[index]);
        if (digit < 0) {
            continue;
        }
        if (high < 0) {
            high = digit;
        } else {
            out[used++] = (uint8_t)((high << 4) | digit);
            high = -1;
        }
    }
    if (high >= 0) {
        out[used++] = (uint8_t)(high << 4);
    }
}

static int qw_pdf_cmap_hex_code(const QwPdfCMapToken *token, uint32_t *out_code) {
    uint8_t bytes[QW_PDF_CMAP_MAX_CODE_BYTES];
    size_t size = qw_pdf_cmap_hex_size(token);
    uint32_t value = 0u;
    size_t index;

    if (size == 0u || size > QW_PDF_CMAP_MAX_CODE_BYTES) {
        return QW_STATUS_ERR_FORMAT;
    }
    qw_pdf_cmap_hex_write(token, bytes);
    for (index = 0u; index < size; index++) {
        value = (value << 8) | (uint32_t)bytes[index];
    }
    *out_code = value;
    return QW_STATUS_OK;
}

static int qw_pdf_cmap_hex_destination(QwArena *arena,
                                       const QwPdfCMapToken *token,
                                       uint8_t **out_destination,
                                       size_t *out_size) {
    size_t size = qw_pdf_cmap_hex_size(token);
    uint8_t *destination;

    if (size == 0u || size > QW_PDF_CMAP_MAX_DST_BYTES) {
        return QW_STATUS_ERR_FORMAT;
    }
    destination = (uint8_t *)qw_arena_alloc(arena, size, 1);
    if (destination == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    qw_pdf_cmap_hex_write(token, destination);
    *out_destination = destination;
    *out_size = size;
    return QW_STATUS_OK;
}

static int qw_pdf_cmap_parse_codespace(QwPdfCMapParser *parser) {
    for (;;) {
        QwPdfCMapToken low;
        int status = qw_pdf_cmap_next_token(parser, &low);
        if (status != QW_STATUS_OK) {
            return status;
        }
        if (low.kind == QW_PDF_CMAP_TOKEN_EOF) {
            return QW_STATUS_OK;
        }
        if (qw_pdf_cmap_word_is(&low, "endcodespacerange")) {
            return QW_STATUS_OK;
        }
        if (low.kind != QW_PDF_CMAP_TOKEN_HEX) {
            continue;
        }
        {
            QwPdfCMapToken high;
            status = qw_pdf_cmap_next_token(parser, &high);
            if (status != QW_STATUS_OK) {
                return status;
            }
            if (high.kind == QW_PDF_CMAP_TOKEN_EOF ||
                qw_pdf_cmap_word_is(&high, "endcodespacerange")) {
                return QW_STATUS_OK;
            }
            if (high.kind != QW_PDF_CMAP_TOKEN_HEX) {
                continue;
            }
            {
                /* The decoder uses one code width: the narrowest range. */
                size_t low_size = qw_pdf_cmap_hex_size(&low);
                size_t high_size = qw_pdf_cmap_hex_size(&high);
                size_t length = low_size < high_size ? low_size : high_size;
                if (length >= 1u && length <= QW_PDF_CMAP_MAX_CODE_BYTES &&
                    (parser->min_code_length == 0u ||
                     length < parser->min_code_length)) {
                    parser->min_code_length = length;
                }
            }
        }
    }
}

static int qw_pdf_cmap_parse_bfchar(QwPdfCMapParser *parser) {
    for (;;) {
        QwPdfCMapToken source;
        int status = qw_pdf_cmap_next_token(parser, &source);
        if (status != QW_STATUS_OK) {
            return status;
        }
        if (source.kind == QW_PDF_CMAP_TOKEN_EOF) {
            return QW_STATUS_OK;
        }
        if (qw_pdf_cmap_word_is(&source, "endbfchar")) {
            return QW_STATUS_OK;
        }
        if (source.kind != QW_PDF_CMAP_TOKEN_HEX) {
            continue;
        }
        {
            QwPdfCMapToken destination;
            QwPdfCMapEntry *entry;
            void *slot;
            uint32_t code;
            uint8_t *bytes;
            size_t bytes_size;

            status = qw_pdf_cmap_next_token(parser, &destination);
            if (status != QW_STATUS_OK) {
                return status;
            }
            if (destination.kind == QW_PDF_CMAP_TOKEN_EOF ||
                qw_pdf_cmap_word_is(&destination, "endbfchar")) {
                return QW_STATUS_OK;
            }
            if (destination.kind != QW_PDF_CMAP_TOKEN_HEX) {
                continue;
            }
            status = qw_pdf_cmap_hex_code(&source, &code);
            if (status == QW_STATUS_ERR_FORMAT) {
                continue; /* skip the malformed pair, keep the rest */
            }
            if (status != QW_STATUS_OK) {
                return status;
            }
            status = qw_pdf_cmap_hex_destination(parser->arena, &destination,
                                                 &bytes, &bytes_size);
            if (status == QW_STATUS_ERR_FORMAT) {
                continue;
            }
            if (status != QW_STATUS_OK) {
                return status;
            }
            status = qw_pdf_cmap_vector_push(parser->arena, &parser->entries,
                                             &slot);
            if (status != QW_STATUS_OK) {
                return status;
            }
            entry = (QwPdfCMapEntry *)slot;
            entry->code = code;
            entry->destination = bytes;
            entry->destination_size = bytes_size;
        }
    }
}

static int qw_pdf_cmap_add_range(QwPdfCMapParser *parser,
                                 const QwPdfCMapToken *low,
                                 const QwPdfCMapToken *high,
                                 const QwPdfCMapToken *destination) {
    QwPdfCMapRange *range;
    void *slot;
    uint32_t low_code;
    uint32_t high_code;
    uint64_t span;
    uint8_t *bytes;
    size_t bytes_size;
    int status;

    status = qw_pdf_cmap_hex_code(low, &low_code);
    if (status != QW_STATUS_OK) {
        return status;
    }
    status = qw_pdf_cmap_hex_code(high, &high_code);
    if (status != QW_STATUS_OK) {
        return status;
    }
    if (low_code > high_code) {
        return QW_STATUS_ERR_FORMAT;
    }
    span = (uint64_t)high_code - (uint64_t)low_code + 1u;
    if (span > (uint64_t)QW_PDF_CMAP_MAX_RANGE_SIZE) {
        return QW_STATUS_ERR_FORMAT;
    }
    status = qw_pdf_cmap_hex_destination(parser->arena, destination, &bytes,
                                         &bytes_size);
    if (status != QW_STATUS_OK) {
        return status;
    }
    status = qw_pdf_cmap_vector_push(parser->arena, &parser->ranges, &slot);
    if (status != QW_STATUS_OK) {
        return status;
    }
    range = (QwPdfCMapRange *)slot;
    range->low = low_code;
    range->high = high_code;
    range->destination = bytes;
    range->destination_size = bytes_size;
    return QW_STATUS_OK;
}

static int qw_pdf_cmap_add_range_array(QwPdfCMapParser *parser, uint32_t low,
                                       uint32_t high) {
    uint64_t span = (uint64_t)high - (uint64_t)low + 1u;
    uint64_t mapped = 0u;

    for (;;) {
        QwPdfCMapToken destination;
        int status = qw_pdf_cmap_next_token(parser, &destination);

        if (status != QW_STATUS_OK) {
            return status;
        }
        if (destination.kind == QW_PDF_CMAP_TOKEN_EOF ||
            destination.kind == QW_PDF_CMAP_TOKEN_ARRAY_CLOSE) {
            return QW_STATUS_OK;
        }
        if (destination.kind != QW_PDF_CMAP_TOKEN_HEX) {
            continue;
        }
        if (mapped < span) {
            QwPdfCMapEntry *entry;
            void *slot;
            uint8_t *bytes;
            size_t bytes_size;

            status = qw_pdf_cmap_hex_destination(parser->arena, &destination,
                                                 &bytes, &bytes_size);
            if (status == QW_STATUS_ERR_FORMAT) {
                mapped++;
                continue;
            }
            if (status != QW_STATUS_OK) {
                return status;
            }
            status = qw_pdf_cmap_vector_push(parser->arena, &parser->entries,
                                             &slot);
            if (status != QW_STATUS_OK) {
                return status;
            }
            entry = (QwPdfCMapEntry *)slot;
            entry->code = low + (uint32_t)mapped;
            entry->destination = bytes;
            entry->destination_size = bytes_size;
        }
        mapped++;
    }
}

static int qw_pdf_cmap_parse_bfrange(QwPdfCMapParser *parser) {
    for (;;) {
        QwPdfCMapToken low;
        int status = qw_pdf_cmap_next_token(parser, &low);
        if (status != QW_STATUS_OK) {
            return status;
        }
        if (low.kind == QW_PDF_CMAP_TOKEN_EOF) {
            return QW_STATUS_OK;
        }
        if (qw_pdf_cmap_word_is(&low, "endbfrange")) {
            return QW_STATUS_OK;
        }
        if (low.kind != QW_PDF_CMAP_TOKEN_HEX) {
            continue;
        }
        {
            QwPdfCMapToken high;
            QwPdfCMapToken destination;
            uint32_t low_code;
            uint32_t high_code;

            status = qw_pdf_cmap_next_token(parser, &high);
            if (status != QW_STATUS_OK) {
                return status;
            }
            if (high.kind == QW_PDF_CMAP_TOKEN_EOF ||
                qw_pdf_cmap_word_is(&high, "endbfrange")) {
                return QW_STATUS_OK;
            }
            if (high.kind != QW_PDF_CMAP_TOKEN_HEX) {
                continue;
            }
            status = qw_pdf_cmap_hex_code(&low, &low_code);
            if (status != QW_STATUS_OK) {
                return status;
            }
            status = qw_pdf_cmap_hex_code(&high, &high_code);
            if (status != QW_STATUS_OK) {
                return status;
            }
            if (low_code > high_code) {
                return QW_STATUS_ERR_FORMAT;
            }
            status = qw_pdf_cmap_next_token(parser, &destination);
            if (status != QW_STATUS_OK) {
                return status;
            }
            if (destination.kind == QW_PDF_CMAP_TOKEN_EOF) {
                return QW_STATUS_OK;
            }
            if (destination.kind == QW_PDF_CMAP_TOKEN_HEX) {
                status = qw_pdf_cmap_add_range(parser, &low, &high, &destination);
                if (status != QW_STATUS_OK) {
                    return status;
                }
            } else if (destination.kind == QW_PDF_CMAP_TOKEN_ARRAY_OPEN) {
                uint64_t span = (uint64_t)high_code - (uint64_t)low_code + 1u;
                if (span > (uint64_t)QW_PDF_CMAP_MAX_RANGE_SIZE) {
                    return QW_STATUS_ERR_FORMAT;
                }
                status = qw_pdf_cmap_add_range_array(parser, low_code,
                                                     high_code);
                if (status != QW_STATUS_OK) {
                    return status;
                }
            } else if (qw_pdf_cmap_word_is(&destination, "endbfrange")) {
                return QW_STATUS_OK;
            }
        }
    }
}

int qw_pdf_cmap_parse(QwArena *arena, const uint8_t *data, size_t size,
                      QwPdfCMap **out) {
    QwPdfCMapParser parser;
    QwPdfCMap *cmap;
    int status;

    if (arena == NULL || out == NULL || (data == NULL && size > 0u)) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    *out = NULL;
    cmap = (QwPdfCMap *)qw_arena_zalloc(arena, sizeof(*cmap), sizeof(void *));
    if (cmap == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    memset(&parser, 0, sizeof(parser));
    parser.arena = arena;
    parser.data = data;
    parser.size = size;
    parser.entries.item_size = sizeof(QwPdfCMapEntry);
    parser.ranges.item_size = sizeof(QwPdfCMapRange);

    for (;;) {
        QwPdfCMapToken token;

        status = qw_pdf_cmap_next_token(&parser, &token);
        if (status != QW_STATUS_OK) {
            return status;
        }
        if (token.kind == QW_PDF_CMAP_TOKEN_EOF) {
            break;
        }
        if (qw_pdf_cmap_word_is(&token, "begincodespacerange")) {
            status = qw_pdf_cmap_parse_codespace(&parser);
        } else if (qw_pdf_cmap_word_is(&token, "beginbfchar")) {
            status = qw_pdf_cmap_parse_bfchar(&parser);
        } else if (qw_pdf_cmap_word_is(&token, "beginbfrange")) {
            status = qw_pdf_cmap_parse_bfrange(&parser);
        } else {
            status = QW_STATUS_OK;
        }
        if (status != QW_STATUS_OK) {
            return status;
        }
    }

    cmap->code_length = parser.min_code_length != 0u ? parser.min_code_length : 2u;
    cmap->entries = (QwPdfCMapEntry *)parser.entries.items;
    cmap->entry_count = parser.entries.count;
    cmap->ranges = (QwPdfCMapRange *)parser.ranges.items;
    cmap->range_count = parser.ranges.count;
    *out = cmap;
    return QW_STATUS_OK;
}

size_t qw_pdf_cmap_code_length(const QwPdfCMap *cmap) {
    if (cmap == NULL || cmap->code_length < 1u || cmap->code_length > 4u) {
        return 2u;
    }
    return cmap->code_length;
}

static int qw_pdf_cmap_find(const QwPdfCMap *cmap, uint32_t code,
                            const uint8_t **out_destination,
                            size_t *out_destination_size, uint32_t *out_delta) {
    size_t index;

    for (index = 0u; index < cmap->entry_count; index++) {
        if (cmap->entries[index].code == code) {
            *out_destination = cmap->entries[index].destination;
            *out_destination_size = cmap->entries[index].destination_size;
            *out_delta = 0u;
            return 1;
        }
    }
    for (index = 0u; index < cmap->range_count; index++) {
        const QwPdfCMapRange *range = &cmap->ranges[index];
        if (code >= range->low && code <= range->high) {
            *out_destination = range->destination;
            *out_destination_size = range->destination_size;
            *out_delta = code - range->low;
            return 1;
        }
    }
    return 0;
}

int qw_pdf_cmap_decode(const QwPdfCMap *cmap, const uint8_t *data, size_t size,
                       QwBuffer *out) {
    size_t code_length;
    size_t position = 0u;

    if (cmap == NULL || out == NULL || (data == NULL && size > 0u)) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    code_length = qw_pdf_cmap_code_length(cmap);
    while (position + code_length <= size) {
        uint32_t code = 0u;
        uint32_t delta = 0u;
        const uint8_t *destination = NULL;
        size_t destination_size = 0u;
        size_t index;
        int status;

        for (index = 0u; index < code_length; index++) {
            code = (code << 8) | (uint32_t)data[position + index];
        }
        position += code_length;
        if (!qw_pdf_cmap_find(cmap, code, &destination, &destination_size,
                              &delta)) {
            status = qw_pdf_utf8_append(out, 0xFFFDu);
            if (status != QW_STATUS_OK) {
                return status;
            }
            continue;
        }
        if (destination_size == 0u ||
            destination_size > QW_PDF_CMAP_MAX_DST_BYTES) {
            status = qw_pdf_utf8_append(out, 0xFFFDu);
            if (status != QW_STATUS_OK) {
                return status;
            }
            continue;
        }
        if (delta == 0u) {
            status = qw_pdf_utf16be_append(out, destination, destination_size);
            if (status != QW_STATUS_OK) {
                return status;
            }
        } else {
            /* bfrange step form: increment the last UTF-16 code unit. */
            uint8_t copy[QW_PDF_CMAP_MAX_DST_BYTES];
            size_t copy_size = destination_size;

            memcpy(copy, destination, destination_size);
            if (copy_size >= 2u) {
                size_t last = copy_size - 2u;
                uint32_t unit = ((uint32_t)copy[last] << 8) |
                                (uint32_t)copy[last + 1u];
                unit = (unit + delta) & 0xFFFFu;
                copy[last] = (uint8_t)(unit >> 8);
                copy[last + 1u] = (uint8_t)(unit & 0xFFu);
            }
            status = qw_pdf_utf16be_append(out, copy, copy_size);
            if (status != QW_STATUS_OK) {
                return status;
            }
        }
    }
    /* Odd trailing bytes are ignored: the string ended mid-code. */
    return QW_STATUS_OK;
}

static int qw_pdf_encoding_codepoint(const QwPdfEncoding *encoding,
                                     uint32_t code) {
    if (encoding == NULL || code > 255u) {
        return 0;
    }
    return (int)encoding->codepoint[code];
}

typedef struct QwPdfCmapCacheEntry {
    QwPdfObj *font;
    QwPdfCMap *cmap;
    struct QwPdfCmapCacheEntry *next;
} QwPdfCmapCacheEntry;

static QwPdfCMap *qw_pdf_cached_font_cmap(QwPdfDocument *document,
                                          QwPdfObj *font) {
    QwPdfCmapCacheEntry *entry =
        (QwPdfCmapCacheEntry *)document->cmap_cache;
    while (entry != NULL) {
        if (entry->font == font) {
            return entry->cmap;
        }
        entry = entry->next;
    }
    return NULL;
}

static void qw_pdf_store_font_cmap(QwPdfDocument *document, QwPdfObj *font,
                                   QwPdfCMap *cmap) {
    QwPdfCmapCacheEntry *entry = (QwPdfCmapCacheEntry *)qw_arena_zalloc(
        document->arena, sizeof(*entry), sizeof(void *));
    if (entry == NULL) {
        return;
    }
    entry->font = font;
    entry->cmap = cmap;
    entry->next = (QwPdfCmapCacheEntry *)document->cmap_cache;
    document->cmap_cache = entry;
}

QwStatus qw_pdf_font_code_unicode(QwPdfDocument *document, QwPdfObj *font,
                                  uint32_t code, uint32_t *out_codepoint) {
    QwPdfObj *encoding;
    QwPdfObj *to_unicode;
    const char *base_name = NULL;
    const char *difference_names[256] = {0};
    size_t difference_count = 256u;
    int current_code = 0;
    QwPdfEncoding *simple = NULL;

    if (document == NULL || font == NULL || out_codepoint == NULL ||
        font->kind != QW_PDF_DICT) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    to_unicode = qw_pdf_resolve(
        document, qw_pdf_dict_get(document, font, "ToUnicode"));
    if (to_unicode != NULL && to_unicode->kind == QW_PDF_STREAM) {
        QwPdfCMap *cmap = qw_pdf_cached_font_cmap(document, font);
        if (cmap == NULL) {
            QwBuffer buffer;
            QwError error;
            qw_error_clear(&error);
            qw_buffer_init(&buffer);
            if (qw_pdf_stream_decode(document, to_unicode, &buffer, &error) ==
                QW_STATUS_OK) {
                QwPdfCMap *parsed = NULL;
                if (qw_pdf_cmap_parse(document->arena, buffer.data,
                                      buffer.size, &parsed) == QW_STATUS_OK &&
                    parsed != NULL) {
                    qw_pdf_store_font_cmap(document, font, parsed);
                    cmap = parsed;
                }
            }
            qw_buffer_free(&buffer);
        }
        if (cmap != NULL) {
                uint8_t one = (uint8_t)code;
                QwBuffer text;
                qw_buffer_init(&text);
                if (qw_pdf_cmap_decode(cmap, &one, 1u, &text) ==
                        QW_STATUS_OK &&
                    text.size > 0u) {
                    const uint8_t *u = text.data;
                    uint32_t cp = u[0];
                    if (cp >= 0xC0u && text.size >= 2u) {
                        cp = ((cp & 0x1Fu) << 6) | (u[1] & 0x3Fu);
                        if ((cp & 0x800u) != 0u && text.size >= 3u) {
                            cp = ((cp & 0x3FFu) << 6) | (u[2] & 0x3Fu);
                        }
                    }
                    if (cp != 0xFFFDu) {
                        *out_codepoint = cp;
                        qw_buffer_free(&text);
                        return QW_STATUS_OK;
                    }
                }
                qw_buffer_free(&text);
        }
    }
    encoding = qw_pdf_resolve(document,
                              qw_pdf_dict_get(document, font, "Encoding"));
    if (encoding != NULL && encoding->kind == QW_PDF_DICT) {
        base_name = qw_pdf_obj_name(
            document, qw_pdf_dict_get(document, encoding, "BaseEncoding"));
        {
            QwPdfObj *differences = qw_pdf_resolve(
                document, qw_pdf_dict_get(document, encoding, "Differences"));
            if (differences != NULL && differences->kind == QW_PDF_ARRAY) {
                size_t i;
                for (i = 0u; i < differences->value.array.count; ++i) {
                    QwPdfObj *item = qw_pdf_resolve(
                        document, differences->value.array.items[i]);
                    if (item != NULL && item->kind == QW_PDF_INT) {
                        current_code = (int)item->value.integer;
                    } else if (item != NULL &&
                               (item->kind == QW_PDF_NAME ||
                                item->kind == QW_PDF_STRING)) {
                        if (current_code >= 0 && current_code <= 255) {
                            difference_names[current_code] =
                                item->kind == QW_PDF_NAME
                                    ? item->value.name
                                    : (const char *)item->value.string.data;
                        }
                        ++current_code;
                    }
                }
            }
        }
    } else if (encoding != NULL) {
        base_name = qw_pdf_obj_name(document, encoding);
    }
    if (qw_pdf_encoding_create(document->arena, base_name, 0,
                               difference_names, difference_count,
                               &simple) != QW_STATUS_OK) {
        return QW_STATUS_ERR_UNSUPPORTED;
    }
    {
        int cp = qw_pdf_encoding_codepoint(simple, code);
        if (cp != 0) {
            *out_codepoint = (uint32_t)cp;
            return QW_STATUS_OK;
        }
    }
    *out_codepoint = code;
    return QW_STATUS_OK;
}

int qw_pdf_unicode_to_glyph_name(uint32_t codepoint, char *out,
                                 size_t capacity) {
    size_t i;
    if (out == NULL || capacity < 2u) {
        return 0;
    }
    for (i = 0u; i < sizeof(qw_pdf_glyphs) / sizeof(qw_pdf_glyphs[0]); ++i) {
        if (qw_pdf_glyphs[i].codepoint == codepoint) {
            size_t length = strlen(qw_pdf_glyphs[i].name);
            if (length >= capacity) {
                length = capacity - 1u;
            }
            memcpy(out, qw_pdf_glyphs[i].name, length);
            out[length] = '\0';
            return 1;
        }
    }
    if (codepoint <= 0xFFFFu) {
        static const char hex[] = "0123456789ABCDEF";
        if (capacity < 8u) {
            return 0;
        }
        out[0] = 'u';
        out[1] = 'n';
        out[2] = 'i';
        out[3] = hex[(codepoint >> 12) & 0xFu];
        out[4] = hex[(codepoint >> 8) & 0xFu];
        out[5] = hex[(codepoint >> 4) & 0xFu];
        out[6] = hex[codepoint & 0xFu];
        out[7] = '\0';
        return 1;
    }
    return 0;
}

QwStatus qw_pdf_font_code_glyph_name(QwPdfDocument *document, QwPdfObj *font,
                                     uint32_t code, char *out,
                                     size_t capacity) {
    QwPdfObj *encoding;
    if (document == NULL || font == NULL || out == NULL || capacity < 2u ||
        font->kind != QW_PDF_DICT) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    encoding = qw_pdf_resolve(document,
                              qw_pdf_dict_get(document, font, "Encoding"));
    if (encoding != NULL && encoding->kind == QW_PDF_DICT) {
        QwPdfObj *differences = qw_pdf_resolve(
            document, qw_pdf_dict_get(document, encoding, "Differences"));
        if (differences != NULL && differences->kind == QW_PDF_ARRAY) {
            int current = 0;
            size_t i;
            for (i = 0u; i < differences->value.array.count; ++i) {
                QwPdfObj *item = qw_pdf_resolve(
                    document, differences->value.array.items[i]);
                if (item != NULL && item->kind == QW_PDF_INT) {
                    current = (int)item->value.integer;
                } else if (item != NULL &&
                           (item->kind == QW_PDF_NAME ||
                            item->kind == QW_PDF_STRING)) {
                    if (current == (int)code) {
                        const char *name =
                            item->kind == QW_PDF_NAME
                                ? item->value.name
                                : (const char *)item->value.string.data;
                        size_t length = strlen(name);
                        if (length >= capacity) {
                            length = capacity - 1u;
                        }
                        memcpy(out, name, length);
                        out[length] = '\0';
                        return QW_STATUS_OK;
                    }
                    ++current;
                }
            }
        }
    }
    {
        uint32_t unicode = code;
        if (qw_pdf_font_code_unicode(document, font, code, &unicode) !=
            QW_STATUS_OK) {
            unicode = code;
        }
        if (qw_pdf_unicode_to_glyph_name(unicode, out, capacity)) {
            return QW_STATUS_OK;
        }
    }
    return QW_STATUS_ERR_UNSUPPORTED;
}
