/*
 * T06 standard-14 font identification, built-in AFM advance widths and
 * Symbol/ZapfDingbats built-in encoding tables (internal to quirewise-pdf).
 *
 * Data provenance: the 14 standard PDF fonts are defined by PDF 32000 and
 * their AFM advance widths and Symbol/ZapfDingbats built-in encodings are
 * public standard data.  These constants were authored for this package and
 * checked offline against independent readers (Ghostscript 10.07.1 metrics;
 * Unicode vendor Symbol/ZapfDingbats mappings).  Nothing here was copied from
 * a third-party font package or generated table file, and no external tool is
 * needed to build or test the package.  The coverage matrix is kept with the
 * task review material outside the installed package.
 */
#include "pdf_font_standard14.h"

#include <stddef.h>
#include <string.h>

typedef struct QwPdfStd14Meta {
    const char *canonical;
    const char *family;
    unsigned short weight;
    unsigned char italic;
    unsigned char monospace;
    unsigned char serif;
    unsigned char symbolic;
    const char *replacement_builtin;
    const char *host_families[3];
} QwPdfStd14Meta;

/* ASCII 32..126 advance widths in 1/1000 em (Adobe Core 14 AFM). */
static const unsigned short qw_std14_text_widths_0[] = {
    278, 278, 355, 556, 556, 889, 667, 191, 333, 333, 389, 584, 278, 333, 278, 278,
    556, 556, 556, 556, 556, 556, 556, 556, 556, 556, 278, 278, 584, 584, 584, 556,
    1015, 667, 667, 722, 722, 667, 611, 778, 722, 278, 500, 667, 556, 833, 722, 778,
    667, 778, 722, 667, 611, 722, 667, 944, 667, 667, 611, 278, 278, 278, 469, 556,
    333, 556, 556, 500, 556, 556, 278, 556, 556, 222, 222, 500, 222, 833, 556, 556,
    556, 556, 333, 500, 278, 556, 500, 722, 500, 500, 500, 334, 260, 334, 584,
};
static const unsigned short qw_std14_text_widths_1[] = {
    278, 333, 474, 556, 556, 889, 722, 238, 333, 333, 389, 584, 278, 333, 278, 278,
    556, 556, 556, 556, 556, 556, 556, 556, 556, 556, 333, 333, 584, 584, 584, 611,
    975, 722, 722, 722, 722, 667, 611, 778, 722, 278, 556, 722, 611, 833, 722, 778,
    667, 778, 722, 667, 611, 722, 667, 944, 667, 667, 611, 333, 278, 333, 584, 556,
    333, 556, 611, 556, 611, 556, 333, 611, 611, 278, 278, 556, 278, 889, 611, 611,
    611, 611, 389, 556, 333, 611, 556, 778, 556, 556, 500, 389, 280, 389, 584,
};
static const unsigned short qw_std14_text_widths_2[] = {
    278, 278, 355, 556, 556, 889, 667, 191, 333, 333, 389, 584, 278, 333, 278, 278,
    556, 556, 556, 556, 556, 556, 556, 556, 556, 556, 278, 278, 584, 584, 584, 556,
    1015, 667, 667, 722, 722, 667, 611, 778, 722, 278, 500, 667, 556, 833, 722, 778,
    667, 778, 722, 667, 611, 722, 667, 944, 667, 667, 611, 278, 278, 278, 469, 556,
    333, 556, 556, 500, 556, 556, 278, 556, 556, 222, 222, 500, 222, 833, 556, 556,
    556, 556, 333, 500, 278, 556, 500, 722, 500, 500, 500, 334, 260, 334, 584,
};
static const unsigned short qw_std14_text_widths_3[] = {
    278, 333, 474, 556, 556, 889, 722, 238, 333, 333, 389, 584, 278, 333, 278, 278,
    556, 556, 556, 556, 556, 556, 556, 556, 556, 556, 333, 333, 584, 584, 584, 611,
    975, 722, 722, 722, 722, 667, 611, 778, 722, 278, 556, 722, 611, 833, 722, 778,
    667, 778, 722, 667, 611, 722, 667, 944, 667, 667, 611, 333, 278, 333, 584, 556,
    333, 556, 611, 556, 611, 556, 333, 611, 611, 278, 278, 556, 278, 889, 611, 611,
    611, 611, 389, 556, 333, 611, 556, 778, 556, 556, 500, 389, 280, 389, 584,
};
static const unsigned short qw_std14_text_widths_4[] = {
    250, 333, 408, 500, 500, 833, 778, 180, 333, 333, 500, 564, 250, 333, 250, 278,
    500, 500, 500, 500, 500, 500, 500, 500, 500, 500, 278, 278, 564, 564, 564, 444,
    921, 722, 667, 667, 722, 611, 556, 722, 722, 333, 389, 722, 611, 889, 722, 722,
    556, 722, 667, 556, 611, 722, 722, 944, 722, 722, 611, 333, 278, 333, 469, 500,
    333, 444, 500, 444, 500, 444, 333, 500, 500, 278, 278, 500, 278, 778, 500, 500,
    500, 500, 333, 389, 278, 500, 500, 722, 500, 500, 444, 480, 200, 480, 541,
};
static const unsigned short qw_std14_text_widths_5[] = {
    250, 333, 555, 500, 500, 1000, 833, 278, 333, 333, 500, 570, 250, 333, 250, 278,
    500, 500, 500, 500, 500, 500, 500, 500, 500, 500, 333, 333, 570, 570, 570, 500,
    930, 722, 667, 722, 722, 667, 611, 778, 778, 389, 500, 778, 667, 944, 722, 778,
    611, 778, 722, 556, 667, 722, 722, 1000, 722, 722, 667, 333, 278, 333, 581, 500,
    333, 500, 556, 444, 556, 444, 333, 500, 556, 278, 333, 556, 278, 833, 556, 500,
    556, 556, 444, 389, 333, 556, 500, 722, 500, 500, 444, 394, 220, 394, 520,
};
static const unsigned short qw_std14_text_widths_6[] = {
    250, 333, 420, 500, 500, 833, 778, 214, 333, 333, 500, 675, 250, 333, 250, 278,
    500, 500, 500, 500, 500, 500, 500, 500, 500, 500, 333, 333, 675, 675, 675, 500,
    920, 611, 611, 667, 722, 611, 611, 722, 722, 333, 444, 667, 556, 833, 667, 722,
    611, 722, 611, 500, 556, 722, 611, 833, 611, 556, 556, 389, 278, 389, 422, 500,
    333, 500, 500, 444, 500, 444, 278, 500, 500, 278, 278, 444, 278, 722, 500, 500,
    500, 500, 389, 389, 278, 500, 444, 667, 444, 444, 389, 400, 275, 400, 541,
};
static const unsigned short qw_std14_text_widths_7[] = {
    250, 389, 555, 500, 500, 833, 778, 278, 333, 333, 500, 570, 250, 333, 250, 278,
    500, 500, 500, 500, 500, 500, 500, 500, 500, 500, 333, 333, 570, 570, 570, 500,
    832, 667, 667, 667, 722, 667, 667, 722, 778, 389, 500, 667, 611, 889, 722, 722,
    611, 722, 667, 556, 611, 722, 667, 889, 667, 611, 611, 333, 278, 333, 570, 500,
    333, 500, 500, 444, 500, 444, 333, 500, 556, 278, 278, 500, 278, 778, 556, 500,
    500, 500, 389, 389, 278, 556, 444, 667, 500, 444, 389, 348, 220, 348, 570,
};
static const unsigned short qw_std14_text_widths_8[] = {
    600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600,
    600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600,
    600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600,
    600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600,
    600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600,
    600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600,
};
static const unsigned short qw_std14_text_widths_9[] = {
    600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600,
    600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600,
    600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600,
    600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600,
    600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600,
    600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600,
};
static const unsigned short qw_std14_text_widths_10[] = {
    600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600,
    600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600,
    600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600,
    600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600,
    600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600,
    600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600,
};
static const unsigned short qw_std14_text_widths_11[] = {
    600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600,
    600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600,
    600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600,
    600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600,
    600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600,
    600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600, 600,
};
static const unsigned short *const qw_std14_text_widths[12] = {
    qw_std14_text_widths_0,
    qw_std14_text_widths_1,
    qw_std14_text_widths_2,
    qw_std14_text_widths_3,
    qw_std14_text_widths_4,
    qw_std14_text_widths_5,
    qw_std14_text_widths_6,
    qw_std14_text_widths_7,
    qw_std14_text_widths_8,
    qw_std14_text_widths_9,
    qw_std14_text_widths_10,
    qw_std14_text_widths_11
};
/* Symbol built-in encoding, codes 32..255: Unicode scalar (0 = undefined). */
static const uint32_t qw_symbol_unicode[] = {
    0x0020u, 0x0021u, 0x2200u, 0x0023u, 0x2203u, 0x0025u, 0x0026u, 0x220Bu, 0x0028u, 0x0029u, 0x2217u, 0x002Bu,
    0x002Cu, 0x2212u, 0x002Eu, 0x002Fu, 0x0030u, 0x0031u, 0x0032u, 0x0033u, 0x0034u, 0x0035u, 0x0036u, 0x0037u,
    0x0038u, 0x0039u, 0x003Au, 0x003Bu, 0x003Cu, 0x003Du, 0x003Eu, 0x003Fu, 0x2245u, 0x0391u, 0x0392u, 0x03A7u,
    0x0394u, 0x0395u, 0x03A6u, 0x0393u, 0x0397u, 0x0399u, 0x03D1u, 0x039Au, 0x039Bu, 0x039Cu, 0x039Du, 0x039Fu,
    0x03A0u, 0x0398u, 0x03A1u, 0x03A3u, 0x03A4u, 0x03A5u, 0x03C2u, 0x03A9u, 0x039Eu, 0x03A8u, 0x0396u, 0x005Bu,
    0x2234u, 0x005Du, 0x22A5u, 0x005Fu, 0xF8E5u, 0x03B1u, 0x03B2u, 0x03C7u, 0x03B4u, 0x03B5u, 0x03C6u, 0x03B3u,
    0x03B7u, 0x03B9u, 0x03D5u, 0x03BAu, 0x03BBu, 0x00B5u, 0x03BDu, 0x03BFu, 0x03C0u, 0x03B8u, 0x03C1u, 0x03C3u,
    0x03C4u, 0x03C5u, 0x03D6u, 0x03C9u, 0x03BEu, 0x03C8u, 0x03B6u, 0x007Bu, 0x007Cu, 0x007Du, 0x223Cu, 0x0000u,
    0x0080u, 0x0000u, 0x0000u, 0x0000u, 0x0000u, 0x0000u, 0x0000u, 0x0000u, 0x0000u, 0x0000u, 0x0000u, 0x0000u,
    0x0000u, 0x0000u, 0x0000u, 0x0000u, 0x0000u, 0x0000u, 0x0000u, 0x0000u, 0x0000u, 0x0000u, 0x0000u, 0x0000u,
    0x0000u, 0x0000u, 0x0000u, 0x0000u, 0x0000u, 0x0000u, 0x0000u, 0x0000u, 0x20ACu, 0x03D2u, 0x2032u, 0x2264u,
    0x2044u, 0x221Eu, 0x0192u, 0x2663u, 0x2666u, 0x2665u, 0x2660u, 0x2194u, 0x2190u, 0x2191u, 0x2192u, 0x2193u,
    0x00B0u, 0x00B1u, 0x2033u, 0x2265u, 0x00D7u, 0x221Du, 0x2202u, 0x2022u, 0x00F7u, 0x2260u, 0x2261u, 0x2248u,
    0x2026u, 0xF8E6u, 0xF8E7u, 0x21B5u, 0x2135u, 0x2111u, 0x211Cu, 0x2118u, 0x2297u, 0x2295u, 0x2205u, 0x2229u,
    0x222Au, 0x2283u, 0x2287u, 0x2284u, 0x2282u, 0x2286u, 0x2208u, 0x2209u, 0x2220u, 0x2207u, 0xF6DAu, 0xF6D9u,
    0xF6DBu, 0x220Fu, 0x221Au, 0x22C5u, 0x00ACu, 0x2227u, 0x2228u, 0x21D4u, 0x21D0u, 0x21D1u, 0x21D2u, 0x21D3u,
    0x25CAu, 0x2329u, 0xF8E8u, 0xF8E9u, 0xF8EAu, 0x2211u, 0xF8EBu, 0xF8ECu, 0xF8EDu, 0xF8EEu, 0xF8EFu, 0xF8F0u,
    0xF8F1u, 0xF8F2u, 0xF8F3u, 0xF8F4u, 0x0000u, 0x232Au, 0x222Bu, 0x2320u, 0xF8F5u, 0x2321u, 0xF8F6u, 0xF8F7u,
    0xF8F8u, 0xF8F9u, 0xF8FAu, 0xF8FBu, 0xF8FCu, 0xF8FDu, 0xF8FEu, 0x0000u,
};
static const unsigned short qw_symbol_width[] = {
    250, 333, 713, 500, 549, 833, 778, 439, 333, 333, 500, 549, 250, 549, 250, 278,
    500, 500, 500, 500, 500, 500, 500, 500, 500, 500, 278, 278, 549, 549, 549, 444,
    549, 722, 667, 722, 612, 611, 763, 603, 722, 333, 631, 722, 686, 889, 722, 722,
    768, 741, 556, 592, 611, 690, 439, 768, 645, 795, 611, 333, 863, 333, 658, 500,
    500, 631, 549, 549, 494, 439, 521, 411, 603, 329, 603, 549, 549, 576, 521, 549,
    549, 521, 549, 603, 439, 576, 713, 686, 493, 686, 494, 480, 200, 480, 549, 0,
    790, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    750, 620, 247, 549, 167, 713, 500, 753, 753, 753, 753, 1042, 987, 603, 987, 603,
    400, 549, 411, 549, 549, 713, 494, 460, 549, 549, 549, 549, 1000, 603, 1000, 658,
    823, 686, 795, 987, 768, 768, 823, 768, 768, 713, 713, 713, 713, 713, 713, 713,
    768, 713, 790, 790, 890, 823, 549, 250, 713, 603, 603, 1042, 987, 603, 987, 603,
    494, 329, 790, 790, 786, 713, 384, 384, 384, 384, 384, 384, 494, 494, 494, 494,
    0, 329, 274, 686, 686, 686, 384, 384, 384, 384, 384, 384, 494, 494, 494, 0,
};
static const char * qw_symbol_name[] = {
    "space", "exclam", "universal", "numbersign", "existential", "percent",
    "ampersand", "suchthat", "parenleft", "parenright", "asteriskmath", "plus",
    "comma", "minus", "period", "slash", "zero", "one",
    "two", "three", "four", "five", "six", "seven",
    "eight", "nine", "colon", "semicolon", "less", "equal",
    "greater", "question", "congruent", "Alpha", "Beta", "Chi",
    "Delta", "Epsilon", "Phi", "Gamma", "Eta", "Iota",
    "theta1", "Kappa", "Lambda", "Mu", "Nu", "Omicron",
    "Pi", "Theta", "Rho", "Sigma", "Tau", "Upsilon",
    "sigma1", "Omega", "Xi", "Psi", "Zeta", "bracketleft",
    "therefore", "bracketright", "perpendicular", "underscore", "radicalex", "alpha",
    "beta", "chi", "delta", "epsilon", "phi", "gamma",
    "eta", "iota", "phi1", "kappa", "lambda", "mu",
    "nu", "omicron", "pi", "theta", "rho", "sigma",
    "tau", "upsilon", "omega1", "omega", "xi", "psi",
    "zeta", "braceleft", "bar", "braceright", "similar", NULL,
    "apple", NULL, NULL, NULL, NULL, NULL,
    NULL, NULL, NULL, NULL, NULL, NULL,
    NULL, NULL, NULL, NULL, NULL, NULL,
    NULL, NULL, NULL, NULL, NULL, NULL,
    NULL, NULL, NULL, NULL, NULL, NULL,
    NULL, NULL, "Euro", "Upsilon1", "minute", "lessequal",
    "fraction", "infinity", "florin", "club", "diamond", "heart",
    "spade", "arrowboth", "arrowleft", "arrowup", "arrowright", "arrowdown",
    "degree", "plusminus", "second", "greaterequal", "multiply", "proportional",
    "partialdiff", "bullet", "divide", "notequal", "equivalence", "approxequal",
    "ellipsis", "arrowvertex", "arrowhorizex", "carriagereturn", "aleph", "Ifraktur",
    "Rfraktur", "weierstrass", "circlemultiply", "circleplus", "emptyset", "intersection",
    "union", "propersuperset", "reflexsuperset", "notsubset", "propersubset", "reflexsubset",
    "element", "notelement", "angle", "gradient", "registerserif", "copyrightserif",
    "trademarkserif", "product", "radical", "dotmath", "logicalnot", "logicaland",
    "logicalor", "arrowdblboth", "arrowdblleft", "arrowdblup", "arrowdblright", "arrowdbldown",
    "lozenge", "angleleft", "registersans", "copyrightsans", "trademarksans", "summation",
    "parenlefttp", "parenleftex", "parenleftbt", "bracketlefttp", "bracketleftex", "bracketleftbt",
    "bracelefttp", "braceleftmid", "braceleftbt", "braceex", NULL, "angleright",
    "integral", "integraltp", "integralex", "integralbt", "parenrighttp", "parenrightex",
    "parenrightbt", "bracketrighttp", "bracketrightex", "bracketrightbt", "bracerighttp", "bracerightmid",
    "bracerightbt", NULL,
};
/* ZapfDingbats built-in encoding, codes 32..255: Unicode scalar (0 = undefined). */
static const uint32_t qw_zapf_unicode[] = {
    0x0020u, 0x2701u, 0x2702u, 0x2703u, 0x2704u, 0x260Eu, 0x2706u, 0x2707u, 0x2708u, 0x2709u, 0x261Bu, 0x261Eu,
    0x270Cu, 0x270Du, 0x270Eu, 0x270Fu, 0x2710u, 0x2711u, 0x2712u, 0x2713u, 0x2714u, 0x2715u, 0x2716u, 0x2717u,
    0x2718u, 0x2719u, 0x271Au, 0x271Bu, 0x271Cu, 0x271Du, 0x271Eu, 0x271Fu, 0x2720u, 0x2721u, 0x2722u, 0x2723u,
    0x2724u, 0x2725u, 0x2726u, 0x2727u, 0x2605u, 0x2729u, 0x272Au, 0x272Bu, 0x272Cu, 0x272Du, 0x272Eu, 0x272Fu,
    0x2730u, 0x2731u, 0x2732u, 0x2733u, 0x2734u, 0x2735u, 0x2736u, 0x2737u, 0x2738u, 0x2739u, 0x273Au, 0x273Bu,
    0x273Cu, 0x273Du, 0x273Eu, 0x273Fu, 0x2740u, 0x2741u, 0x2742u, 0x2743u, 0x2744u, 0x2745u, 0x2746u, 0x2747u,
    0x2748u, 0x2749u, 0x274Au, 0x274Bu, 0x25CFu, 0x274Du, 0x25A0u, 0x274Fu, 0x2750u, 0x2751u, 0x2752u, 0x25B2u,
    0x25BCu, 0x25C6u, 0x2756u, 0x25D7u, 0x2758u, 0x2759u, 0x275Au, 0x275Bu, 0x275Cu, 0x275Du, 0x275Eu, 0x0000u,
    0xF8D7u, 0xF8D8u, 0xF8D9u, 0xF8DAu, 0xF8DBu, 0xF8DCu, 0xF8DDu, 0xF8DEu, 0xF8DFu, 0xF8E0u, 0xF8E1u, 0xF8E2u,
    0xF8E3u, 0xF8E4u, 0x0000u, 0x0000u, 0x0000u, 0x0000u, 0x0000u, 0x0000u, 0x0000u, 0x0000u, 0x0000u, 0x0000u,
    0x0000u, 0x0000u, 0x0000u, 0x0000u, 0x0000u, 0x0000u, 0x0000u, 0x0000u, 0x0000u, 0x2761u, 0x2762u, 0x2763u,
    0x2764u, 0x2765u, 0x2766u, 0x2767u, 0x2663u, 0x2666u, 0x2665u, 0x2660u, 0x2460u, 0x2461u, 0x2462u, 0x2463u,
    0x2464u, 0x2465u, 0x2466u, 0x2467u, 0x2468u, 0x2469u, 0x2776u, 0x2777u, 0x2778u, 0x2779u, 0x277Au, 0x277Bu,
    0x277Cu, 0x277Du, 0x277Eu, 0x277Fu, 0x2780u, 0x2781u, 0x2782u, 0x2783u, 0x2784u, 0x2785u, 0x2786u, 0x2787u,
    0x2788u, 0x2789u, 0x278Au, 0x278Bu, 0x278Cu, 0x278Du, 0x278Eu, 0x278Fu, 0x2790u, 0x2791u, 0x2792u, 0x2793u,
    0x2794u, 0x2192u, 0x2194u, 0x2195u, 0x2798u, 0x2799u, 0x279Au, 0x279Bu, 0x279Cu, 0x279Du, 0x279Eu, 0x279Fu,
    0x27A0u, 0x27A1u, 0x27A2u, 0x27A3u, 0x27A4u, 0x27A5u, 0x27A6u, 0x27A7u, 0x27A8u, 0x27A9u, 0x27AAu, 0x27ABu,
    0x27ACu, 0x27ADu, 0x27AEu, 0x27AFu, 0x0000u, 0x27B1u, 0x27B2u, 0x27B3u, 0x27B4u, 0x27B5u, 0x27B6u, 0x27B7u,
    0x27B8u, 0x27B9u, 0x27BAu, 0x27BBu, 0x27BCu, 0x27BDu, 0x27BEu, 0x0000u,
};
static const unsigned short qw_zapf_width[] = {
    278, 974, 961, 974, 980, 719, 789, 790, 791, 690, 960, 939, 549, 855, 911, 933,
    911, 945, 974, 755, 846, 762, 761, 571, 677, 763, 760, 759, 754, 494, 552, 537,
    577, 692, 786, 788, 788, 790, 793, 794, 816, 823, 789, 841, 823, 833, 816, 831,
    923, 744, 723, 749, 790, 792, 695, 776, 768, 792, 759, 707, 708, 682, 701, 826,
    815, 789, 789, 707, 687, 696, 689, 786, 787, 713, 791, 785, 791, 873, 761, 762,
    762, 759, 759, 892, 892, 788, 784, 438, 138, 277, 415, 392, 392, 668, 668, 0,
    390, 390, 317, 317, 276, 276, 509, 509, 410, 410, 234, 234, 334, 334, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 732, 544, 544, 910, 667, 760, 760, 776, 595, 694, 626, 788, 788, 788, 788,
    788, 788, 788, 788, 788, 788, 788, 788, 788, 788, 788, 788, 788, 788, 788, 788,
    788, 788, 788, 788, 788, 788, 788, 788, 788, 788, 788, 788, 788, 788, 788, 788,
    788, 788, 788, 788, 894, 838, 1016, 458, 748, 924, 748, 918, 927, 928, 928, 834,
    873, 828, 924, 924, 917, 930, 931, 463, 883, 836, 836, 867, 867, 696, 696, 874,
    0, 874, 760, 946, 771, 865, 771, 888, 967, 888, 831, 873, 927, 970, 918, 0,
};
static const char * qw_zapf_name[] = {
    "space", "a1", "a2", "a202", "a3", "a4",
    "a5", "a119", "a118", "a117", "a11", "a12",
    "a13", "a14", "a15", "a16", "a105", "a17",
    "a18", "a19", "a20", "a21", "a22", "a23",
    "a24", "a25", "a26", "a27", "a28", "a6",
    "a7", "a8", "a9", "a10", "a29", "a30",
    "a31", "a32", "a33", "a34", "a35", "a36",
    "a37", "a38", "a39", "a40", "a41", "a42",
    "a43", "a44", "a45", "a46", "a47", "a48",
    "a49", "a50", "a51", "a52", "a53", "a54",
    "a55", "a56", "a57", "a58", "a59", "a60",
    "a61", "a62", "a63", "a64", "a65", "a66",
    "a67", "a68", "a69", "a70", "a71", "a72",
    "a73", "a74", "a203", "a75", "a204", "a76",
    "a77", "a78", "a79", "a81", "a82", "a83",
    "a84", "a97", "a98", "a99", "a100", NULL,
    "a89", "a90", "a93", "a94", "a91", "a92",
    "a205", "a85", "a206", "a86", "a87", "a88",
    "a95", "a96", NULL, NULL, NULL, NULL,
    NULL, NULL, NULL, NULL, NULL, NULL,
    NULL, NULL, NULL, NULL, NULL, NULL,
    NULL, NULL, NULL, "a101", "a102", "a103",
    "a104", "a106", "a107", "a108", "a112", "a111",
    "a110", "a109", "a120", "a121", "a122", "a123",
    "a124", "a125", "a126", "a127", "a128", "a129",
    "a130", "a131", "a132", "a133", "a134", "a135",
    "a136", "a137", "a138", "a139", "a140", "a141",
    "a142", "a143", "a144", "a145", "a146", "a147",
    "a148", "a149", "a150", "a151", "a152", "a153",
    "a154", "a155", "a156", "a157", "a158", "a159",
    "a160", "a161", "a163", "a164", "a196", "a165",
    "a192", "a166", "a167", "a168", "a169", "a170",
    "a171", "a172", "a173", "a162", "a174", "a175",
    "a176", "a177", "a178", "a179", "a193", "a180",
    "a199", "a181", "a200", "a182", NULL, "a201",
    "a183", "a184", "a197", "a185", "a194", "a198",
    "a186", "a195", "a187", "a188", "a189", "a190",
    "a191", NULL,
};
static const QwPdfStd14Meta qw_std14_meta[QW_PDF_STD14_COUNT] = {
    {NULL, NULL, 0, 0, 0, 0, 0, NULL, {NULL, NULL, NULL}},
    {"Helvetica", "Helvetica", 400, 0, 0, 0, 0, "noto-sans", {"Helvetica", "Arial", NULL}},
    {"Helvetica-Bold", "Helvetica", 700, 0, 0, 0, 0, "noto-sans", {"Helvetica", "Arial", NULL}},
    {"Helvetica-Oblique", "Helvetica", 400, 1, 0, 0, 0, "noto-sans", {"Helvetica", "Arial", NULL}},
    {"Helvetica-BoldOblique", "Helvetica", 700, 1, 0, 0, 0, "noto-sans", {"Helvetica", "Arial", NULL}},
    {"Times-Roman", "Times", 400, 0, 0, 1, 0, "noto-sans", {"Times", "Times New Roman", NULL}},
    {"Times-Bold", "Times", 700, 0, 0, 1, 0, "noto-sans", {"Times", "Times New Roman", NULL}},
    {"Times-Italic", "Times", 400, 1, 0, 1, 0, "noto-sans", {"Times", "Times New Roman", NULL}},
    {"Times-BoldItalic", "Times", 700, 1, 0, 1, 0, "noto-sans", {"Times", "Times New Roman", NULL}},
    {"Courier", "Courier", 400, 0, 1, 0, 0, "noto-sans", {"Courier", "Courier New", NULL}},
    {"Courier-Bold", "Courier", 700, 0, 1, 0, 0, "noto-sans", {"Courier", "Courier New", NULL}},
    {"Courier-Oblique", "Courier", 400, 1, 1, 0, 0, "noto-sans", {"Courier", "Courier New", NULL}},
    {"Courier-BoldOblique", "Courier", 700, 1, 1, 0, 0, "noto-sans", {"Courier", "Courier New", NULL}},
    {"Symbol", "Symbol", 400, 0, 0, 0, 1, "noto-sans", {NULL, NULL, NULL}},
    {"ZapfDingbats", "ZapfDingbats", 400, 0, 0, 0, 1, NULL, {NULL, NULL, NULL}},
};

static void qw_std14_normalize(const char *text, char *out, size_t capacity) {
    size_t used = 0u;
    size_t i;
    if (out == NULL || capacity == 0u) {
        return;
    }
    out[0] = '\0';
    if (text == NULL) {
        return;
    }
    /* PDF subset prefixes ("ABCDEF+") are not part of the font name. */
    {
        const char *plus = strchr(text, '+');
        if (plus != NULL && plus[1] != '\0') {
            text = plus + 1;
        }
    }
    for (i = 0u; text[i] != '\0' && used + 1u < capacity; i++) {
        unsigned char ch = (unsigned char)text[i];
        if (ch >= 'A' && ch <= 'Z') {
            out[used++] = (char)(ch - 'A' + 'a');
        } else if ((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9')) {
            out[used++] = (char)ch;
        }
        /* separators (space, '-', '_', '.', '/') are ignored */
    }
    out[used] = '\0';
}

QwPdfStd14Font qw_pdf_standard14_identify(const char *base_font,
                                          const char *encoding_name) {
    char name[96];
    qw_std14_normalize(base_font, name, sizeof(name));
    if (name[0] != '\0') {
        if (strcmp(name, "helvetica") == 0) return QW_PDF_STD14_HELVETICA;
        if (strcmp(name, "helveticabold") == 0) return QW_PDF_STD14_HELVETICA_BOLD;
        if (strcmp(name, "helveticaoblique") == 0 ||
            strcmp(name, "helveticaitalic") == 0) return QW_PDF_STD14_HELVETICA_OBLIQUE;
        if (strcmp(name, "helveticaboldoblique") == 0 ||
            strcmp(name, "helveticabolditalic") == 0) return QW_PDF_STD14_HELVETICA_BOLD_OBLIQUE;
        if (strcmp(name, "timesroman") == 0 || strcmp(name, "times") == 0) return QW_PDF_STD14_TIMES_ROMAN;
        if (strcmp(name, "timesbold") == 0) return QW_PDF_STD14_TIMES_BOLD;
        if (strcmp(name, "timesitalic") == 0) return QW_PDF_STD14_TIMES_ITALIC;
        if (strcmp(name, "timesbolditalic") == 0) return QW_PDF_STD14_TIMES_BOLD_ITALIC;
        if (strcmp(name, "courier") == 0) return QW_PDF_STD14_COURIER;
        if (strcmp(name, "courierbold") == 0) return QW_PDF_STD14_COURIER_BOLD;
        if (strcmp(name, "courieroblique") == 0 ||
            strcmp(name, "courieritalic") == 0) return QW_PDF_STD14_COURIER_OBLIQUE;
        if (strcmp(name, "courierboldoblique") == 0 ||
            strcmp(name, "courierbolditalic") == 0) return QW_PDF_STD14_COURIER_BOLD_OBLIQUE;
        if (strcmp(name, "symbol") == 0) return QW_PDF_STD14_SYMBOL;
        if (strcmp(name, "zapfdingbats") == 0) return QW_PDF_STD14_ZAPF_DINGBATS;
    }
    qw_std14_normalize(encoding_name, name, sizeof(name));
    if (strcmp(name, "symbol") == 0) return QW_PDF_STD14_SYMBOL;
    if (strcmp(name, "zapfdingbats") == 0) return QW_PDF_STD14_ZAPF_DINGBATS;
    return QW_PDF_STD14_NONE;
}

const char *qw_pdf_standard14_canonical_name(QwPdfStd14Font font) {
    if (font <= QW_PDF_STD14_NONE || font >= QW_PDF_STD14_COUNT) {
        return NULL;
    }
    return qw_std14_meta[font].canonical;
}

const char *qw_pdf_standard14_family(QwPdfStd14Font font) {
    if (font <= QW_PDF_STD14_NONE || font >= QW_PDF_STD14_COUNT) {
        return NULL;
    }
    return qw_std14_meta[font].family;
}

int qw_pdf_standard14_is_symbolic(QwPdfStd14Font font) {
    return font > QW_PDF_STD14_NONE && font < QW_PDF_STD14_COUNT &&
           qw_std14_meta[font].symbolic;
}

int qw_pdf_standard14_is_text(QwPdfStd14Font font) {
    return font > QW_PDF_STD14_NONE && font < QW_PDF_STD14_COUNT &&
           !qw_std14_meta[font].symbolic;
}

int qw_pdf_standard14_weight(QwPdfStd14Font font) {
    if (font <= QW_PDF_STD14_NONE || font >= QW_PDF_STD14_COUNT) {
        return 0;
    }
    return (int)qw_std14_meta[font].weight;
}

int qw_pdf_standard14_italic(QwPdfStd14Font font) {
    if (font <= QW_PDF_STD14_NONE || font >= QW_PDF_STD14_COUNT) {
        return 0;
    }
    return (int)qw_std14_meta[font].italic;
}

int qw_pdf_standard14_monospace(QwPdfStd14Font font) {
    if (font <= QW_PDF_STD14_NONE || font >= QW_PDF_STD14_COUNT) {
        return 0;
    }
    return (int)qw_std14_meta[font].monospace;
}

int qw_pdf_standard14_serif(QwPdfStd14Font font) {
    if (font <= QW_PDF_STD14_NONE || font >= QW_PDF_STD14_COUNT) {
        return 0;
    }
    return (int)qw_std14_meta[font].serif;
}

const char *qw_pdf_standard14_replacement_builtin(QwPdfStd14Font font) {
    if (font <= QW_PDF_STD14_NONE || font >= QW_PDF_STD14_COUNT) {
        return NULL;
    }
    return qw_std14_meta[font].replacement_builtin;
}

const char *qw_pdf_standard14_host_family(QwPdfStd14Font font, size_t index) {
    if (font <= QW_PDF_STD14_NONE || font >= QW_PDF_STD14_COUNT ||
        index >= 3u) {
        return NULL;
    }
    return qw_std14_meta[font].host_families[index];
}

uint16_t qw_pdf_standard14_afm_width(QwPdfStd14Font font, uint32_t code) {
    if (font <= QW_PDF_STD14_NONE || font >= QW_PDF_STD14_COUNT) {
        return 0u;
    }
    if (font <= QW_PDF_STD14_COURIER_BOLD_OBLIQUE) {
        if (code < 32u || code > 126u) {
            return 0u;
        }
        return qw_std14_text_widths[font - 1][code - 32u];
    }
    if (code < 32u || code > 255u) {
        return 0u;
    }
    if (font == QW_PDF_STD14_SYMBOL) {
        return qw_symbol_unicode[code - 32u] != 0u
                   ? qw_symbol_width[code - 32u]
                   : 0u;
    }
    return qw_zapf_unicode[code - 32u] != 0u
               ? qw_zapf_width[code - 32u]
               : 0u;
}

int qw_pdf_standard14_symbol_unicode(QwPdfStd14Font font, uint32_t code,
                                     uint32_t *out_unicode) {
    uint32_t unicode;
    if (font != QW_PDF_STD14_SYMBOL && font != QW_PDF_STD14_ZAPF_DINGBATS) {
        return 0;
    }
    if (code < 32u || code > 255u) {
        return 0;
    }
    unicode = font == QW_PDF_STD14_SYMBOL
                  ? qw_symbol_unicode[code - 32u]
                  : qw_zapf_unicode[code - 32u];
    if (unicode == 0u) {
        return 0;
    }
    if (out_unicode != NULL) {
        *out_unicode = unicode;
    }
    return 1;
}

const char *qw_pdf_standard14_symbol_name(QwPdfStd14Font font, uint32_t code) {
    if (font != QW_PDF_STD14_SYMBOL && font != QW_PDF_STD14_ZAPF_DINGBATS) {
        return NULL;
    }
    if (code < 32u || code > 255u) {
        return NULL;
    }
    return font == QW_PDF_STD14_SYMBOL ? qw_symbol_name[code - 32u]
                                       : qw_zapf_name[code - 32u];
}

