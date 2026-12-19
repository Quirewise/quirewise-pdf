/*
 * T06 standard-14 / CJK font selection and fallback.
 * See pdf_font_select.h for the contract.
 */
#include "pdf_font_select.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pdf_font_facebuf.h"
#include "pdf_font_program.h"
#include "pdf_font_selftype.h"

/* Route groups: one cached primary face per script group. */
enum {
    SEL_ROUTE_LATIN = 0,
    SEL_ROUTE_CJK = 1,
    SEL_ROUTE_HANGUL = 2,
    SEL_ROUTE_OTHER = 3,
    SEL_ROUTE_COUNT = 4
};

typedef struct SelRouteCache {
    int resolved;
    QwPdfFontSourceFace *face;
    QwPdfLayoutFontSource origin;
    int fallback;
    int style_substituted;
} SelRouteCache;

typedef struct SelGapEntry {
    uint32_t codepoint;
    QwPdfFontSourceFace *face;
    uint32_t gid;
    QwPdfLayoutFontSource origin;
    int tried;
} SelGapEntry;

struct QwPdfFontSelection {
    QwPdfDocument *document;
    QwPdfObj *font_dict;
    QwPdfFontMapping *mapping;
    QwPdfFontSourceProvider *provider;
    QwReport *report;
    QwPdfMappingFontInfo info;
    QwPdfStd14Font std14;
    int symbol_font;
    int prefer_host_style;
    int host_faces_indexed;
    int embedded_program;
    QwPdfFontSourceFace *embedded_face;
    int system_disabled;
    int deterministic;
    SelRouteCache routes[SEL_ROUTE_COUNT];
    SelGapEntry *gaps;
    size_t gap_count;
    size_t gap_capacity;
    QwPdfFontSelDiag *diags;
    size_t diag_count;
    size_t diag_capacity;
    size_t provider_diag_seen;
    int warned_substitute;
    int warned_style;
    char *base_name;
    char *resource_name;
};

static void sel_set_error(QwError *error, QwStatus status, const char *code,
                          const char *message) {
    if (error != NULL) {
        qw_error_set(error, status, code, message);
    }
}

static char *sel_strdup(const char *text) {
    size_t length;
    char *copy;
    if (text == NULL) {
        text = "";
    }
    length = strlen(text);
    copy = (char *)malloc(length + 1u);
    if (copy != NULL) {
        memcpy(copy, text, length + 1u);
    }
    return copy;
}

static void sel_copy_name(char *out, size_t capacity, const char *text) {
    size_t used = 0u;
    if (out == NULL || capacity == 0u) {
        return;
    }
    if (text != NULL) {
        while (text[used] != '\0' && used + 1u < capacity) {
            out[used] = text[used];
            used++;
        }
    }
    out[used] = '\0';
}

static int sel_add_diag(QwPdfFontSelection *sel, int severity,
                        const char *code, uint32_t codepoint,
                        const char *format, ...) {
    char buffer[192];
    va_list args;
    QwPdfFontSelDiag *diag;
    char *message;
    if (sel == NULL) {
        return 0;
    }
    buffer[0] = '\0';
    if (format != NULL) {
        va_start(args, format);
        (void)vsnprintf(buffer, sizeof(buffer), format, args);
        va_end(args);
    }
    if (sel->diag_count == sel->diag_capacity) {
        size_t capacity = sel->diag_capacity == 0u ? 8u : sel->diag_capacity * 2u;
        QwPdfFontSelDiag *grown = (QwPdfFontSelDiag *)realloc(
            sel->diags, capacity * sizeof(QwPdfFontSelDiag));
        if (grown == NULL) {
            return 0;
        }
        sel->diags = grown;
        sel->diag_capacity = capacity;
    }
    message = sel_strdup(buffer);
    if (message == NULL) {
        return 0;
    }
    diag = &sel->diags[sel->diag_count++];
    diag->severity = severity;
    diag->code = code;
    diag->codepoint = codepoint;
    diag->message = message;
    return 1;
}

static void sel_report_warning(QwPdfFontSelection *sel, const char *code,
                               uint32_t codepoint, const char *format, ...) {
    char message[192];
    va_list args;
    char location[160];
    size_t used;
    if (sel == NULL || sel->report == NULL) {
        return;
    }
    message[0] = '\0';
    if (format != NULL) {
        va_start(args, format);
        (void)vsnprintf(message, sizeof(message), format, args);
        va_end(args);
    }
    location[0] = '\0';
    used = 0u;
    if (sel->base_name != NULL && sel->base_name[0] != '\0') {
        (void)snprintf(location, sizeof(location), "%s", sel->base_name);
        used = strlen(location);
    }
    if (codepoint != 0u && used + 8u < sizeof(location)) {
        (void)snprintf(location + used, sizeof(location) - used, " U+%04X",
                       (unsigned)codepoint);
    }
    (void)qw_report_add_warning(sel->report, code, message, location);
}

static void sel_note_provider_diags(QwPdfFontSelection *sel) {
    size_t count;
    size_t index;
    if (sel == NULL || sel->provider == NULL) {
        return;
    }
    count = qw_pdf_font_source_diagnostic_count(sel->provider);
    for (index = sel->provider_diag_seen; index < count; index++) {
        const QwPdfFontDiagnostic *diag =
            qw_pdf_font_source_diagnostic(sel->provider, index);
        if (diag == NULL || diag->code == NULL) {
            continue;
        }
        if (strcmp(diag->code, "pdf/font/conflict") == 0) {
            (void)sel_add_diag(sel, QW_PDF_FONT_SEVERITY_INFO,
                               "pdf/select/conflict", 0u,
                               "same-name font conflict: %s",
                               diag->message != NULL ? diag->message : "shadowed");
        } else if (strcmp(diag->code, "pdf/font/system_disabled") == 0) {
            sel->system_disabled = 1;
            (void)sel_add_diag(sel, QW_PDF_FONT_SEVERITY_INFO,
                               "pdf/select/system_disabled", 0u,
                               "system font source is disabled");
        } else if (strcmp(diag->code, "pdf/font/deterministic") == 0) {
            sel->deterministic = 1;
            (void)sel_add_diag(sel, QW_PDF_FONT_SEVERITY_INFO,
                               "pdf/select/deterministic", 0u,
                               "deterministic mode uses only document and built-in fonts");
        }
    }
    sel->provider_diag_seen = count;
}

static void sel_encoding_name(QwPdfDocument *document, QwPdfObj *font_dict,
                              char *out, size_t capacity) {
    QwPdfObj *encoding;
    QwPdfObj *base;
    const char *name = NULL;
    out[0] = '\0';
    if (document == NULL || font_dict == NULL) {
        return;
    }
    encoding = qw_pdf_dict_get(document, font_dict, "Encoding");
    if (encoding == NULL) {
        return;
    }
    if (encoding->kind == QW_PDF_NAME) {
        name = qw_pdf_obj_name(document, encoding);
    } else if (encoding->kind == QW_PDF_DICT) {
        base = qw_pdf_dict_get(document, encoding, "BaseEncoding");
        if (base != NULL && base->kind == QW_PDF_NAME) {
            name = qw_pdf_obj_name(document, base);
        }
    }
    sel_copy_name(out, capacity, name);
}

static QwPdfFontSelScript sel_script(uint32_t cp) {
    if (cp == 0x20u || cp == 0xA0u || cp == 0x1680u ||
        (cp >= 0x2000u && cp <= 0x200Au) || cp == 0x2028u || cp == 0x2029u ||
        cp == 0x202Fu || cp == 0x205Fu || cp == 0x3000u) {
        return QW_PDF_FONT_SCRIPT_COMMON;
    }
    if ((cp >= 0x41u && cp <= 0x5Au) || (cp >= 0x61u && cp <= 0x7Au) ||
        (cp >= 0x00C0u && cp <= 0x02FFu) || (cp >= 0x1E00u && cp <= 0x1EFFu) ||
        (cp >= 0x2000u && cp <= 0x206Fu) || (cp >= 0x20A0u && cp <= 0x20CFu) ||
        (cp >= 0x2100u && cp <= 0x214Fu)) {
        return QW_PDF_FONT_SCRIPT_LATIN;
    }
    if (cp >= 0x0370u && cp <= 0x03FFu) {
        return QW_PDF_FONT_SCRIPT_GREEK;
    }
    if (cp >= 0x0400u && cp <= 0x052Fu) {
        return QW_PDF_FONT_SCRIPT_CYRILLIC;
    }
    if ((cp >= 0x3040u && cp <= 0x309Fu) || (cp >= 0x30A0u && cp <= 0x30FFu) ||
        (cp >= 0x31F0u && cp <= 0x31FFu) || (cp >= 0xFF66u && cp <= 0xFF9Fu)) {
        return QW_PDF_FONT_SCRIPT_KANA;
    }
    if ((cp >= 0x3100u && cp <= 0x312Fu) || (cp >= 0x31A0u && cp <= 0x31BFu)) {
        return QW_PDF_FONT_SCRIPT_BOPOMOFO;
    }
    if ((cp >= 0xAC00u && cp <= 0xD7AFu) || (cp >= 0x1100u && cp <= 0x11FFu) ||
        (cp >= 0x3130u && cp <= 0x318Fu) || (cp >= 0xA960u && cp <= 0xA97Fu) ||
        (cp >= 0xD7B0u && cp <= 0xD7FFu)) {
        return QW_PDF_FONT_SCRIPT_HANGUL;
    }
    if ((cp >= 0x3000u && cp <= 0x303Fu) || (cp >= 0xFE30u && cp <= 0xFE4Fu) ||
        (cp >= 0xFF00u && cp <= 0xFFEFu)) {
        return QW_PDF_FONT_SCRIPT_CJK_PUNCT;
    }
    if ((cp >= 0x3400u && cp <= 0x4DBFu) || (cp >= 0x4E00u && cp <= 0x9FFFu) ||
        (cp >= 0xF900u && cp <= 0xFAFFu) || (cp >= 0x20000u && cp <= 0x2FA1Fu) ||
        (cp >= 0x2E80u && cp <= 0x2EFFu) || (cp >= 0x2F00u && cp <= 0x2FDFu)) {
        return QW_PDF_FONT_SCRIPT_HAN;
    }
    if ((cp >= 0x2190u && cp <= 0x2BFFu) || (cp >= 0x2600u && cp <= 0x27BFu) ||
        (cp >= 0x1F000u && cp <= 0x1FAFFu) || (cp >= 0x2300u && cp <= 0x23FFu)) {
        return QW_PDF_FONT_SCRIPT_SYMBOL;
    }
    return QW_PDF_FONT_SCRIPT_OTHER;
}

static int sel_route_for_script(QwPdfFontSelScript script) {
    switch (script) {
    case QW_PDF_FONT_SCRIPT_HAN:
    case QW_PDF_FONT_SCRIPT_KANA:
    case QW_PDF_FONT_SCRIPT_BOPOMOFO:
    case QW_PDF_FONT_SCRIPT_CJK_PUNCT:
        return SEL_ROUTE_CJK;
    case QW_PDF_FONT_SCRIPT_HANGUL:
        return SEL_ROUTE_HANGUL;
    case QW_PDF_FONT_SCRIPT_LATIN:
    case QW_PDF_FONT_SCRIPT_GREEK:
    case QW_PDF_FONT_SCRIPT_CYRILLIC:
    case QW_PDF_FONT_SCRIPT_COMMON:
        return SEL_ROUTE_LATIN;
    default:
        return SEL_ROUTE_OTHER;
    }
}

static int sel_route_targets(int route, const char *targets[2]) {
    if (route == SEL_ROUTE_LATIN) {
        targets[0] = "Noto Sans";
        return 1;
    }
    if (route == SEL_ROUTE_CJK) {
        targets[0] = "Noto Sans SC";
        return 1;
    }
    if (route == SEL_ROUTE_OTHER) {
        targets[0] = "Noto Sans";
        targets[1] = "Noto Sans SC";
        return 2;
    }
    return 0;
}

static void sel_requested_style(const QwPdfFontSelection *sel, int *weight,
                                int *italic) {
    if (sel->std14 != QW_PDF_STD14_NONE && qw_pdf_standard14_is_text(sel->std14)) {
        *weight = qw_pdf_standard14_weight(sel->std14);
        *italic = qw_pdf_standard14_italic(sel->std14);
    } else {
        *weight = 0;
        *italic = -1;
    }
}

static int sel_face_style_substituted(const QwPdfFontSelection *sel,
                                      const QwPdfFontSourceFace *face,
                                      int weight, int italic) {
    if (face == NULL || sel->std14 == QW_PDF_STD14_NONE ||
        !qw_pdf_standard14_is_text(sel->std14)) {
        return 0;
    }
    if (weight >= 600 && face->weight < 600) {
        return 1;
    }
    if (italic == 1 && !face->italic) {
        return 1;
    }
    if (italic == 0 && face->italic) {
        return 1;
    }
    if (qw_pdf_standard14_monospace(sel->std14) && !face->monospace) {
        return 1;
    }
    if (qw_pdf_standard14_serif(sel->std14) &&
        face->origin == QW_PDF_LAYOUT_FONT_SOURCE_BUILTIN) {
        return 1;
    }
    return 0;
}

static int sel_provider_resolve(QwPdfFontSelection *sel,
                                const char *family_name, const char *base_name,
                                int weight, int italic, unsigned flags,
                                const uint32_t *codepoints, size_t count,
                                const uint8_t *embedded_data,
                                size_t embedded_size,
                                QwPdfFontSourceResolution *resolution) {
    QwPdfFontSourceRequest request;
    QwError error;
    QwStatus status;
    memset(resolution, 0, sizeof(*resolution));
    resolution->struct_size = sizeof(*resolution);
    qw_pdf_font_source_request_init(&request);
    request.family_name = family_name;
    request.base_name = base_name;
    request.weight = weight;
    request.italic = italic;
    request.flags = flags;
    request.embedded_data = embedded_data;
    request.embedded_size = embedded_size;
    request.codepoints = codepoints;
    request.codepoint_count = count;
    qw_error_clear(&error);
    status = qw_pdf_font_source_resolve(sel->provider, &request, resolution,
                                        &error);
    sel_note_provider_diags(sel);
    if (status != QW_STATUS_OK || resolution->face == NULL) {
        return 0;
    }
    return 1;
}

static int sel_face_gid(const QwPdfFontSourceFace *face, uint32_t cp,
                        uint32_t *out_gid);

static void sel_route_face(QwPdfFontSelection *sel, int route, uint32_t seed,
                           SelRouteCache **out) {
    SelRouteCache *cache = &sel->routes[route];
    const char *targets[2];
    int target_count;
    int weight;
    int italic;
    QwPdfFontSourceResolution resolution;
    size_t family_index;

    *out = cache;
    if (cache->resolved) {
        return;
    }
    cache->face = NULL;
    cache->origin = QW_PDF_LAYOUT_FONT_SOURCE_UNRESOLVED;
    cache->fallback = 0;
    cache->style_substituted = 0;
    sel_requested_style(sel, &weight, &italic);

    /* 1. standard-14 description/style: configured user/system faces first
     *    (when the provider actually indexed any), exact family before the
     *    metric-compatible alias.  Deterministic/offline providers have no
     *    indexed faces so this branch is skipped without probing. */
    if (sel->std14 != QW_PDF_STD14_NONE &&
        qw_pdf_standard14_is_text(sel->std14) && route == SEL_ROUTE_LATIN &&
        sel->prefer_host_style && sel->host_faces_indexed) {
        for (family_index = 0u;; family_index++) {
            const char *family = qw_pdf_standard14_host_family(sel->std14,
                                                               family_index);
            if (family == NULL) {
                break;
            }
            if (sel_provider_resolve(sel, family, NULL, weight, italic, 0u,
                                     &seed, 1u, NULL, 0u, &resolution) &&
                resolution.match == QW_PDF_FONT_MATCH_NAME) {
                cache->resolved = 1;
                cache->face = resolution.face;
                cache->origin = resolution.source;
                cache->style_substituted =
                    sel_face_style_substituted(sel, resolution.face, weight,
                                               italic);
                return;
            }
        }
    }

    /* 2. non-standard fonts: try the PDF's own /BaseFont name against
     *    configured user/system faces before falling back by script. */
    if (sel->std14 == QW_PDF_STD14_NONE && route != SEL_ROUTE_HANGUL &&
        sel->host_faces_indexed && sel->base_name != NULL &&
        sel->base_name[0] != '\0') {
        if (sel_provider_resolve(sel, NULL, sel->base_name, 0, -1, 0u, &seed,
                                 1u, NULL, 0u, &resolution) &&
            resolution.match == QW_PDF_FONT_MATCH_NAME) {
            cache->resolved = 1;
            cache->face = resolution.face;
            cache->origin = resolution.source;
            cache->style_substituted = 0;
            return;
        }
    }

    /* 3. built-in replacement by script. */
    target_count = sel_route_targets(route, targets);
    for (family_index = 0u; family_index < (size_t)target_count;
         family_index++) {
        if (sel_provider_resolve(sel, targets[family_index], NULL, weight,
                                 italic, 0u, &seed, 1u, NULL, 0u,
                                 &resolution) &&
            resolution.match == QW_PDF_FONT_MATCH_NAME) {
            if (target_count > 1) {
                uint32_t probe_gid = 0u;
                if (!sel_face_gid(resolution.face, seed, &probe_gid)) {
                    continue;
                }
            }
            cache->resolved = 1;
            cache->face = resolution.face;
            cache->origin = resolution.source;
            cache->style_substituted =
                sel_face_style_substituted(sel, resolution.face, weight,
                                           italic);
            return;
        }
    }
}

static int sel_face_gid(const QwPdfFontSourceFace *face, uint32_t cp,
                        uint32_t *out_gid) {
    QwPdfFontGlyphStatus status;
    uint32_t gid = 0u;
    if (face == NULL || !face->coverage_known) {
        return 0;
    }
    status = qw_pdf_font_source_face_glyph_status(face, cp);
    if (status != QW_PDF_FONT_GLYPH_MAPPED &&
        status != QW_PDF_FONT_GLYPH_WHITESPACE_MAPPED) {
        return 0;
    }
    if (!qw_pdf_font_facebuf_cmap_gid(face, cp, &gid) || gid == 0u) {
        return 0;
    }
    *out_gid = gid;
    return 1;
}

static SelGapEntry *sel_gap_slot(QwPdfFontSelection *sel, uint32_t cp) {
    size_t i;
    for (i = 0u; i < sel->gap_count; i++) {
        if (sel->gaps[i].codepoint == cp) {
            return &sel->gaps[i];
        }
    }
    if (sel->gap_count == sel->gap_capacity) {
        size_t capacity = sel->gap_capacity == 0u ? 8u : sel->gap_capacity * 2u;
        SelGapEntry *grown = (SelGapEntry *)realloc(
            sel->gaps, capacity * sizeof(SelGapEntry));
        if (grown == NULL) {
            return NULL;
        }
        sel->gaps = grown;
        sel->gap_capacity = capacity;
    }
    {
        SelGapEntry *entry = &sel->gaps[sel->gap_count++];
        memset(entry, 0, sizeof(*entry));
        entry->codepoint = cp;
        return entry;
    }
}

/* Per-codepoint coverage fallback through T05 (user dirs, enabled system
 * dirs, then built-in).  The result is cached. */
static int sel_gap_face(QwPdfFontSelection *sel, uint32_t cp,
                        QwPdfFontSourceFace **out_face, uint32_t *out_gid,
                        QwPdfLayoutFontSource *out_origin) {
    SelGapEntry *entry = sel_gap_slot(sel, cp);
    QwPdfFontSourceResolution resolution;
    uint32_t gid = 0u;
    if (entry == NULL) {
        return 0;
    }
    if (entry->tried) {
        if (entry->face == NULL) {
            return 0;
        }
        *out_face = entry->face;
        *out_gid = entry->gid;
        *out_origin = entry->origin;
        return 1;
    }
    entry->tried = 1;
    if (sel_provider_resolve(sel, NULL, NULL, 0, -1,
                             QW_PDF_FONT_REQUEST_ALLOW_FALLBACK, &cp, 1u, NULL,
                             0u, &resolution) &&
        sel_face_gid(resolution.face, cp, &gid)) {
        entry->face = resolution.face;
        entry->gid = gid;
        entry->origin = resolution.source;
        *out_face = entry->face;
        *out_gid = gid;
        *out_origin = entry->origin;
        return 1;
    }
    return 0;
}

static void sel_fill_width(QwPdfFontSelection *sel,
                           const QwPdfMappedCode *code,
                           const QwPdfFontSourceFace *face, uint32_t gid,
                           int from_self, QwPdfFontWidth *out_width) {
    QwPdfFontWidthInput input;
    double pdf_width = 0.0;
    double replacement = 0.0;
    qw_pdf_font_width_input_init(&input);
    input.standard14 = sel->std14;
    input.code = code != NULL ? code->code : 0u;
    input.embedded = sel->info.embedding == QW_PDF_LAYOUT_FONT_EMBEDDING_EMBEDDED ||
                     sel->info.embedding == QW_PDF_LAYOUT_FONT_EMBEDDING_PARTIAL ||
                     sel->embedded_face != NULL || sel->embedded_program;
    if (sel->document != NULL && sel->font_dict != NULL && code != NULL &&
        qw_pdf_font_width_from_dict(sel->document, sel->font_dict, code->code,
                                    &pdf_width)) {
        input.has_pdf_width = 1;
        input.pdf_width = pdf_width;
    }
    if (from_self && sel->std14 != QW_PDF_STD14_NONE && code != NULL) {
        replacement = (double)qw_pdf_standard14_afm_width(sel->std14,
                                                          code->code);
        if (replacement > 0.0) {
            input.replacement_known = 1;
            input.replacement_advance = replacement;
        }
    } else if (face != NULL && gid != 0u &&
               qw_pdf_font_facebuf_advance_1000(face, gid, &replacement)) {
        input.replacement_known = 1;
        input.replacement_advance = replacement;
    }
    (void)qw_pdf_font_width_resolve(&input, out_width);
}

static void sel_result_common(QwPdfFontSelection *sel,
                              const QwPdfMappedCode *code,
                              QwPdfFontSelectionResult *out) {
    memset(out, 0, sizeof(*out));
    out->struct_size = sizeof(*out);
    out->standard14 = sel->std14;
    out->diagnostic = "pdf/select/none";
    out->glyph_name = code != NULL && code->glyph_name_present
                          ? code->glyph_name
                          : NULL;
    out->script = QW_PDF_FONT_SCRIPT_COMMON;
}

static const char *sel_origin_token(QwPdfLayoutFontSource origin) {
    switch (origin) {
    case QW_PDF_LAYOUT_FONT_SOURCE_EMBEDDED:
        return "pdf/select/mapped_embedded";
    case QW_PDF_LAYOUT_FONT_SOURCE_USER_DIRECTORY:
        return "pdf/select/mapped_user";
    case QW_PDF_LAYOUT_FONT_SOURCE_SYSTEM:
        return "pdf/select/mapped_system";
    case QW_PDF_LAYOUT_FONT_SOURCE_BUILTIN:
        return "pdf/select/mapped_builtin";
    default:
        return "pdf/select/mapped_substitute";
    }
}

static QwPdfFontSelStatus sel_status_for_origin(QwPdfLayoutFontSource origin) {
    switch (origin) {
    case QW_PDF_LAYOUT_FONT_SOURCE_USER_DIRECTORY:
        return QW_PDF_FONT_SEL_MAPPED_USER;
    case QW_PDF_LAYOUT_FONT_SOURCE_SYSTEM:
        return QW_PDF_FONT_SEL_MAPPED_SYSTEM;
    case QW_PDF_LAYOUT_FONT_SOURCE_BUILTIN:
        return QW_PDF_FONT_SEL_MAPPED_BUILTIN;
    case QW_PDF_LAYOUT_FONT_SOURCE_EMBEDDED:
        return QW_PDF_FONT_SEL_MAPPED_EMBEDDED;
    default:
        return QW_PDF_FONT_SEL_MISSING_NO_GLYPH;
    }
}

static uint32_t sel_extra_flags(const QwPdfFontSelection *sel) {
    uint32_t flags = 0u;
    if (sel->system_disabled) {
        flags |= QW_PDF_FONT_SEL_FLAG_SYSTEM_DISABLED;
    }
    if (sel->deterministic) {
        flags |= QW_PDF_FONT_SEL_FLAG_DETERMINISTIC;
    }
    return flags;
}

static int sel_try_unicode(QwPdfFontSelection *sel, uint32_t cp,
                           QwPdfFontSourceFace **out_face, uint32_t *out_gid,
                           QwPdfLayoutFontSource *out_origin, int *out_fallback,
                           int *out_style_substituted, int *out_from_gap) {
    QwPdfFontSelScript script = sel_script(cp);
    int route = sel_route_for_script(script);
    SelRouteCache *cache = NULL;
    uint32_t gid = 0u;
    sel_route_face(sel, route, cp, &cache);
    if (cache != NULL && sel_face_gid(cache->face, cp, &gid)) {
        *out_face = cache->face;
        *out_gid = gid;
        *out_origin = cache->origin;
        *out_fallback = cache->fallback;
        *out_style_substituted = cache->style_substituted;
        *out_from_gap = 0;
        return 1;
    }
    if (sel_gap_face(sel, cp, out_face, out_gid, out_origin)) {
        *out_fallback = 1;
        *out_style_substituted = 0;
        *out_from_gap = 1;
        return 1;
    }
    return 0;
}

int qw_pdf_font_selection_select_code(QwPdfFontSelection *sel,
                                      const QwPdfMappedCode *code,
                                      QwPdfFontSelectionResult *out,
                                      QwError *error) {
    uint32_t raw_code;
    int have_raw;
    uint32_t primary_unicode = 0u;
    int have_unicode = 0;
    int symbol_mapped = 0;
    int embedded_gid;
    int all_whitespace = 1;
    size_t scan;
    uint32_t extra_flags;

    if (sel == NULL || code == NULL || out == NULL) {
        sel_set_error(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                      "pdf/select/invalid_argument",
                      "selection, code and result must not be NULL");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    sel_result_common(sel, code, out);
    raw_code = code->code;
    have_raw = code->byte_length == 1u && raw_code <= 255u;
    extra_flags = sel_extra_flags(sel);
    out->flags = extra_flags;
    out->unicode = 0u;
    out->gid = 0u;
    out->origin = QW_PDF_LAYOUT_FONT_SOURCE_UNRESOLVED;

    embedded_gid = code->gid != QW_PDF_LAYOUT_NO_GID && code->gid != 0u &&
                   sel->info.kind != QW_PDF_LAYOUT_FONT_TYPE3 &&
                   (sel->info.has_font_program || sel->embedded_program ||
                    sel->embedded_face != NULL);

    /* 1. Symbol/ZapfDingbats built-in encoding (raw code, never Latin). */
    if (sel->symbol_font && !embedded_gid) {
        uint32_t mapped = 0u;
        const char *name = NULL;
        int table_ok = have_raw &&
                       qw_pdf_standard14_symbol_unicode(sel->std14, raw_code,
                                                        &mapped);
        if (table_ok) {
            name = qw_pdf_standard14_symbol_name(sel->std14, raw_code);
        }
        if (code->unicode_count > 0u &&
            !(code->flags & QW_PDF_LAYOUT_SOURCE_FLAG_UNMAPPED)) {
            primary_unicode = code->unicode[0];
            have_unicode = 1;
            symbol_mapped = table_ok;
            if (name != NULL) {
                out->glyph_name = name;
            }
        } else if (table_ok) {
            primary_unicode = mapped;
            have_unicode = 1;
            symbol_mapped = 1;
            out->glyph_name = name;
        }
        if (!have_unicode) {
            out->status = QW_PDF_FONT_SEL_MISSING_UNMAPPED;
            out->flags |= QW_PDF_FONT_SEL_FLAG_UNMAPPED_SOURCE;
            out->diagnostic = "pdf/select/symbol_unmapped";
            out->script = QW_PDF_FONT_SCRIPT_SYMBOL;
            sel_fill_width(sel, code, NULL, 0u, 0, &out->width);
            (void)sel_add_diag(sel, QW_PDF_FONT_SEVERITY_WARNING,
                               "pdf/select/symbol_unmapped", raw_code,
                               "code 0x%02X has no built-in symbol mapping",
                               (unsigned)raw_code);
            sel_report_warning(sel, "pdf/select/symbol_unmapped", raw_code,
                               "code 0x%02X has no symbol mapping",
                               (unsigned)raw_code);
            return QW_STATUS_OK;
        }
        out->unicode = primary_unicode;
        if (symbol_mapped) {
            out->flags |= QW_PDF_FONT_SEL_FLAG_SYMBOL_MAPPED;
        }
    } else if (!sel->symbol_font && code->unicode_count > 0u &&
               !(code->flags & QW_PDF_LAYOUT_SOURCE_FLAG_UNMAPPED)) {
        primary_unicode = code->unicode[0];
        have_unicode = 1;
    }
    if (code->unicode_count > 1u) {
        out->flags |= QW_PDF_FONT_SEL_FLAG_MULTI_SCALAR;
    }
    if (have_unicode && code->unicode_count > 0u) {
        out->unicode = primary_unicode;
        out->script = sel_script(primary_unicode);
        for (scan = 0u; scan < code->unicode_count; scan++) {
            if (!qw_pdf_font_source_is_whitespace(code->unicode[scan])) {
                all_whitespace = 0;
                break;
            }
        }
    } else if (have_unicode) {
        /* Symbol/ZapfDingbats code mapped through its built-in encoding. */
        out->unicode = primary_unicode;
        out->script = sel_script(primary_unicode);
        all_whitespace = qw_pdf_font_source_is_whitespace(primary_unicode);
    } else {
        all_whitespace = 0;
    }
    if (have_unicode && all_whitespace) {
        out->is_whitespace = 1;
    }

    /* 2. Embedded program: T04 GID from the document's own font program. */
    if (embedded_gid) {
        out->status = QW_PDF_FONT_SEL_MAPPED_EMBEDDED;
        out->origin = QW_PDF_LAYOUT_FONT_SOURCE_EMBEDDED;
        out->face = sel->embedded_face;
        out->gid = code->gid;
        out->face_family =
            sel->embedded_face != NULL ? sel->embedded_face->family
                                       : "embedded";
        out->script = have_unicode && !all_whitespace
                          ? sel_script(primary_unicode)
                          : QW_PDF_FONT_SCRIPT_COMMON;
        out->diagnostic = "pdf/select/mapped_embedded";
        if (!have_unicode) {
            out->flags |= QW_PDF_FONT_SEL_FLAG_UNMAPPED_SOURCE;
        }
        if (all_whitespace) {
            out->is_whitespace = 1;
        }
        if (sel->info.embedding == QW_PDF_LAYOUT_FONT_EMBEDDING_PARTIAL) {
            out->flags |= QW_PDF_FONT_SEL_FLAG_EMBEDDED_PARTIAL;
        }
        sel_fill_width(sel, code, out->face, out->gid, 0, &out->width);
        (void)sel_add_diag(sel, QW_PDF_FONT_SEVERITY_INFO,
                           "pdf/select/mapped_embedded",
                           have_unicode ? primary_unicode : 0u,
                           "embedded program GID %u%s",
                           (unsigned)out->gid,
                           sel->embedded_face == NULL ? " (face bytes unavailable)"
                                                      : "");
        return QW_STATUS_OK;
    }

    /* 3. Type3: glyph name selects a CharProcs entry; no GID. */
    if (sel->info.kind == QW_PDF_LAYOUT_FONT_TYPE3) {
        out->status = QW_PDF_FONT_SEL_TYPE3_GLYPH;
        out->origin = QW_PDF_LAYOUT_FONT_SOURCE_EMBEDDED;
        out->script = have_unicode ? sel_script(primary_unicode)
                                   : QW_PDF_FONT_SCRIPT_COMMON;
        out->diagnostic = "pdf/select/type3_glyph";
        if (!have_unicode) {
            out->flags |= QW_PDF_FONT_SEL_FLAG_UNMAPPED_SOURCE;
        }
        sel_fill_width(sel, code, NULL, 0u, 0, &out->width);
        (void)sel_add_diag(sel, QW_PDF_FONT_SEVERITY_INFO,
                           "pdf/select/type3_glyph",
                           have_unicode ? primary_unicode : 0u,
                           "Type3 CharProcs glyph '%s'",
                           out->glyph_name != NULL ? out->glyph_name
                                                   : "(unnamed)");
        return QW_STATUS_OK;
    }

    /* 4. Real whitespace: mapped/unmapped blank, never a missing glyph. */
    if (all_whitespace) {
        QwPdfFontSourceFace *face = NULL;
        uint32_t gid = 0u;
        QwPdfLayoutFontSource origin = QW_PDF_LAYOUT_FONT_SOURCE_UNRESOLVED;
        int fallback = 0;
        int style_sub = 0;
        int from_gap = 0;
        QwPdfFontGlyphStatus ws_status = QW_PDF_FONT_GLYPH_WHITESPACE_UNMAPPED;
        (void)sel_try_unicode(sel, primary_unicode, &face, &gid, &origin,
                              &fallback, &style_sub, &from_gap);
        (void)fallback;
        (void)style_sub;
        (void)from_gap;
        if (face != NULL) {
            ws_status = qw_pdf_font_source_face_glyph_status(face,
                                                             primary_unicode);
        }
        out->status = ws_status == QW_PDF_FONT_GLYPH_WHITESPACE_MAPPED
                          ? QW_PDF_FONT_SEL_WHITESPACE_MAPPED
                          : QW_PDF_FONT_SEL_WHITESPACE_UNMAPPED;
        out->is_whitespace = 1;
        out->face = face;
        out->origin = face != NULL ? origin : QW_PDF_LAYOUT_FONT_SOURCE_UNRESOLVED;
        out->gid = 0u;
        out->script = sel_script(primary_unicode);
        out->diagnostic = "pdf/select/whitespace";
        sel_fill_width(sel, code, NULL, 0u, 0, &out->width);
        (void)sel_add_diag(sel, QW_PDF_FONT_SEVERITY_INFO,
                           "pdf/select/whitespace", primary_unicode,
                           "real whitespace U+%04X (%s)",
                           (unsigned)primary_unicode,
                           out->status == QW_PDF_FONT_SEL_WHITESPACE_MAPPED
                               ? "blank glyph in face"
                               : "no glyph required");
        return QW_STATUS_OK;
    }

    /* 5. Symbol/ZapfDingbats with a known Unicode mapping: self-authored
     *    glyph first (deterministic), then a Unicode-covered face. */
    if (sel->symbol_font && have_unicode) {
        QwPdfSelftypeGlyph self_glyph;
        if (have_raw &&
            qw_pdf_selftype_lookup(sel->std14, raw_code, &self_glyph)) {
            out->status = QW_PDF_FONT_SEL_MAPPED_SELFTYPE;
            out->origin = QW_PDF_LAYOUT_FONT_SOURCE_BUILTIN;
            out->self_font = sel->std14;
            out->symbol_code = raw_code;
            out->from_self_glyph = 1;
            out->substituted = 1;
            out->fallback = 1;
            out->face_family = sel->std14 == QW_PDF_STD14_SYMBOL
                                   ? "self:Symbol"
                                   : "self:ZapfDingbats";
            out->flags |= QW_PDF_FONT_SEL_FLAG_SYMBOL_MAPPED |
                          QW_PDF_FONT_SEL_FLAG_SYMBOL_SELF |
                          QW_PDF_FONT_SEL_FLAG_SUBSTITUTED |
                          QW_PDF_FONT_SEL_FLAG_FALLBACK;
            out->script = QW_PDF_FONT_SCRIPT_SYMBOL;
            out->diagnostic = "pdf/select/self_glyph";
            sel_fill_width(sel, code, NULL, 0u, 1, &out->width);
            (void)sel_add_diag(
                sel, QW_PDF_FONT_SEVERITY_INFO, "pdf/select/self_glyph",
                primary_unicode,
                "self-authored %s glyph for code 0x%02X (U+%04X)",
                sel->std14 == QW_PDF_STD14_SYMBOL ? "Symbol" : "ZapfDingbats",
                (unsigned)raw_code, (unsigned)primary_unicode);
            if (!sel->warned_substitute) {
                sel->warned_substitute = 1;
                sel_report_warning(sel, "pdf/select/substituted",
                                   have_raw ? raw_code : 0u,
                                   "no embedded standard-14 program; using "
                                   "self-authored symbol glyphs");
            }
            return QW_STATUS_OK;
        }
    }

    /* 6. Unicode path: primary face by script, then coverage fallback. */
    if (have_unicode) {
        uint32_t chosen_unicode = primary_unicode;
        uint32_t gid = 0u;
        QwPdfFontSourceFace *face = NULL;
        QwPdfLayoutFontSource origin = QW_PDF_LAYOUT_FONT_SOURCE_UNRESOLVED;
        int fallback = 0;
        int style_sub = 0;
        int from_gap = 0;
        int found = 0;
        size_t scalar_index;
        size_t scalar_count = code->unicode_count > 0u ? code->unicode_count
                                                       : 1u;
        for (scalar_index = 0u; scalar_index < scalar_count;
             scalar_index++) {
            uint32_t cp = code->unicode_count > 0u
                              ? code->unicode[scalar_index]
                              : primary_unicode;
            if (qw_pdf_font_source_is_whitespace(cp)) {
                continue;
            }
            if (sel_try_unicode(sel, cp, &face, &gid, &origin, &fallback,
                                &style_sub, &from_gap)) {
                chosen_unicode = cp;
                found = 1;
                break;
            }
        }
        out->unicode = chosen_unicode;
        out->script = sel_script(chosen_unicode);
        if (found) {
            uint32_t flags = extra_flags | QW_PDF_FONT_SEL_FLAG_SUBSTITUTED;
            out->status = sel_status_for_origin(origin);
            out->origin = origin;
            out->face = face;
            out->gid = gid;
            out->face_family = face != NULL ? face->family : NULL;
            out->substituted = 1;
            out->fallback = fallback || from_gap;
            out->style_substituted = style_sub;
            if (from_gap) {
                flags |= QW_PDF_FONT_SEL_FLAG_FALLBACK |
                         QW_PDF_FONT_SEL_FLAG_COVERAGE_FALLBACK;
            }
            if (sel->info.embedding == QW_PDF_LAYOUT_FONT_EMBEDDING_EMBEDDED ||
                sel->info.embedding == QW_PDF_LAYOUT_FONT_EMBEDDING_PARTIAL) {
                flags |= QW_PDF_FONT_SEL_FLAG_EMBEDDED_PARTIAL |
                         QW_PDF_FONT_SEL_FLAG_FALLBACK;
            }
            if (style_sub) {
                flags |= QW_PDF_FONT_SEL_FLAG_STYLE_SUBSTITUTED;
            }
            if (sel->symbol_font && symbol_mapped) {
                flags |= QW_PDF_FONT_SEL_FLAG_SYMBOL_MAPPED;
            }
            out->flags = flags;
            if (from_gap) {
                out->diagnostic = "pdf/select/fallback_face";
            } else if (sel->symbol_font) {
                out->diagnostic = "pdf/select/symbol_unicode_substitute";
            } else {
                out->diagnostic = sel_origin_token(origin);
            }
            sel_fill_width(sel, code, face, gid, 0, &out->width);
            (void)sel_add_diag(
                sel, QW_PDF_FONT_SEVERITY_INFO, out->diagnostic, chosen_unicode,
                "U+%04X -> %s GID %u (%s%s%s)", (unsigned)chosen_unicode,
                face != NULL && face->family != NULL ? face->family : "face",
                (unsigned)gid, out->diagnostic,
                style_sub ? ", style substituted" : "",
                from_gap ? ", coverage fallback" : "");
            if (style_sub && !sel->warned_style) {
                sel->warned_style = 1;
                (void)sel_add_diag(sel, QW_PDF_FONT_SEVERITY_WARNING,
                                   "pdf/select/style_substituted", 0u,
                                   "requested %s style is not available in "
                                   "the selected face",
                                   qw_pdf_standard14_canonical_name(sel->std14) !=
                                           NULL
                                       ? qw_pdf_standard14_canonical_name(
                                             sel->std14)
                                       : "font");
                sel_report_warning(
                    sel, "pdf/select/style_substituted", 0u,
                    "requested %s style is not available; using %s",
                    qw_pdf_standard14_canonical_name(sel->std14) != NULL
                        ? qw_pdf_standard14_canonical_name(sel->std14)
                        : "font",
                    face != NULL && face->family != NULL ? face->family
                                                         : "substitute face");
            }
            if (!sel->warned_substitute &&
                origin != QW_PDF_LAYOUT_FONT_SOURCE_EMBEDDED) {
                sel->warned_substitute = 1;
                sel_report_warning(
                    sel, "pdf/select/substituted", 0u,
                    "using %s from %s as substitute for %s",
                    face != NULL && face->family != NULL ? face->family
                                                         : "face",
                    origin == QW_PDF_LAYOUT_FONT_SOURCE_USER_DIRECTORY
                        ? "user directory"
                        : origin == QW_PDF_LAYOUT_FONT_SOURCE_SYSTEM
                              ? "system fonts"
                              : "built-in assets",
                    sel->base_name != NULL && sel->base_name[0] != '\0'
                        ? sel->base_name
                        : "the PDF font");
            }
            return QW_STATUS_OK;
        }
        /* No scalar resolved: genuine missing glyph. */
        out->status = QW_PDF_FONT_SEL_MISSING_NO_GLYPH;
        out->unicode = chosen_unicode;
        out->script = sel_script(chosen_unicode);
        out->flags = extra_flags | QW_PDF_FONT_SEL_FLAG_NO_FALLBACK_FACE;
        if (sel->info.embedding == QW_PDF_LAYOUT_FONT_EMBEDDING_EMBEDDED ||
            sel->info.embedding == QW_PDF_LAYOUT_FONT_EMBEDDING_PARTIAL) {
            out->flags |= QW_PDF_FONT_SEL_FLAG_EMBEDDED_PARTIAL;
        }
        if (sel->symbol_font && symbol_mapped) {
            out->flags |= QW_PDF_FONT_SEL_FLAG_SYMBOL_MAPPED;
        }
        out->diagnostic = "pdf/select/missing_no_glyph";
        sel_fill_width(sel, code, NULL, 0u, 0, &out->width);
        {
            const char *reason = "no fallback source";
            if (sel->deterministic) {
                reason = "deterministic mode";
            } else if (sel->system_disabled) {
                reason = "system fonts disabled";
            }
            (void)sel_add_diag(
                sel, QW_PDF_FONT_SEVERITY_WARNING,
                "pdf/select/missing_no_glyph", chosen_unicode,
                "U+%04X has no available glyph (%s)", (unsigned)chosen_unicode,
                reason);
            (void)sel_add_diag(sel, QW_PDF_FONT_SEVERITY_WARNING,
                               "pdf/select/fallback_unavailable",
                               chosen_unicode,
                               "no configured user/system/built-in face covers "
                               "U+%04X",
                               (unsigned)chosen_unicode);
            sel_report_warning(
                sel, "pdf/select/missing_no_glyph", chosen_unicode,
                "U+%04X has no available glyph (%s)", (unsigned)chosen_unicode,
                reason);
        }
        return QW_STATUS_OK;
    }

    /* 7. No Unicode mapping and no embedded/Type3 glyph. */
    if ((sel->info.embedding == QW_PDF_LAYOUT_FONT_EMBEDDING_EMBEDDED ||
         sel->info.embedding == QW_PDF_LAYOUT_FONT_EMBEDDING_PARTIAL) &&
        sel->embedded_face != NULL && !sel->embedded_face->coverage_known) {
        out->status = QW_PDF_FONT_SEL_UNKNOWN_OPAQUE;
        out->origin = QW_PDF_LAYOUT_FONT_SOURCE_EMBEDDED;
        out->face = sel->embedded_face;
        out->face_family = sel->embedded_face->family;
        out->flags = extra_flags | QW_PDF_FONT_SEL_FLAG_UNMAPPED_SOURCE;
        out->diagnostic = "pdf/select/unknown_opaque";
        sel_fill_width(sel, code, sel->embedded_face, 0u, 0, &out->width);
        (void)sel_add_diag(
            sel, QW_PDF_FONT_SEVERITY_INFO, "pdf/select/unknown_opaque", 0u,
            "opaque embedded program: source is unmapped but not declared "
            "missing");
        return QW_STATUS_OK;
    }
    out->status = QW_PDF_FONT_SEL_MISSING_UNMAPPED;
    out->flags = extra_flags | QW_PDF_FONT_SEL_FLAG_UNMAPPED_SOURCE;
    out->diagnostic = "pdf/select/missing_unmapped";
    out->script = sel->symbol_font ? QW_PDF_FONT_SCRIPT_SYMBOL
                                   : QW_PDF_FONT_SCRIPT_COMMON;
    if (sel->info.embedding == QW_PDF_LAYOUT_FONT_EMBEDDING_EMBEDDED ||
        sel->info.embedding == QW_PDF_LAYOUT_FONT_EMBEDDING_PARTIAL) {
        out->flags |= QW_PDF_FONT_SEL_FLAG_EMBEDDED_PARTIAL;
    }
    sel_fill_width(sel, code, NULL, 0u, 0, &out->width);
    (void)sel_add_diag(sel, QW_PDF_FONT_SEVERITY_WARNING,
                       "pdf/select/missing_unmapped", raw_code,
                       "code 0x%X has no Unicode, symbol or Type3 mapping",
                       (unsigned)code->code);
    sel_report_warning(sel, "pdf/select/missing_unmapped", raw_code,
                       "code 0x%X has no Unicode, symbol or Type3 mapping",
                       (unsigned)code->code);
    return QW_STATUS_OK;
}

void qw_pdf_font_selection_options_init(QwPdfFontSelectionOptions *options) {
    if (options == NULL) {
        return;
    }
    memset(options, 0, sizeof(*options));
    options->struct_size = sizeof(*options);
    options->prefer_host_style = 1;
}

int qw_pdf_font_selection_create(
    QwPdfDocument *document, QwPdfObj *resources, QwPdfObj *font_dict,
    QwPdfFontMapping *mapping, QwPdfFontSourceProvider *provider,
    const QwPdfFontSelectionOptions *options, QwReport *report,
    QwPdfFontSelection **out_selection, QwError *error) {
    QwPdfFontSelection *sel;
    QwPdfMappingFontInfo info;
    char encoding_name[64];
    QwPdfFontSourceStats stats;
    QwStatus status;
    QwError local_error;

    (void)resources;
    if (out_selection != NULL) {
        *out_selection = NULL;
    }
    if (document == NULL || font_dict == NULL || mapping == NULL ||
        provider == NULL || out_selection == NULL) {
        sel_set_error(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                      "pdf/select/invalid_argument",
                      "document, font, mapping, provider and output are required");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (options != NULL && options->struct_size != 0u &&
        options->struct_size != sizeof(*options)) {
        sel_set_error(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                      "pdf/select/invalid_argument",
                      "selection options have an unknown size");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    memset(&info, 0, sizeof(info));
    qw_pdf_font_mapping_info(mapping, &info);
    sel = (QwPdfFontSelection *)calloc(1u, sizeof(*sel));
    if (sel == NULL) {
        sel_set_error(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                      "pdf/select/out_of_memory", "cannot allocate selection");
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    sel->document = document;
    sel->font_dict = font_dict;
    sel->mapping = mapping;
    sel->provider = provider;
    sel->report = report;
    sel->info = info;
    sel->prefer_host_style = options != NULL ? options->prefer_host_style : 1;
    sel->base_name = sel_strdup(info.base_name);
    sel->resource_name = sel_strdup(info.resource_name);
    if (sel->base_name == NULL || sel->resource_name == NULL) {
        qw_pdf_font_selection_destroy(&sel);
        sel_set_error(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                      "pdf/select/out_of_memory", "cannot copy font names");
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    sel->info.base_name = sel->base_name;
    sel->info.resource_name = sel->resource_name;

    sel_encoding_name(document, font_dict, encoding_name,
                      sizeof(encoding_name));
    sel->std14 = qw_pdf_standard14_identify(sel->base_name, encoding_name);
    sel->symbol_font = qw_pdf_standard14_is_symbolic(sel->std14);
    if (sel->std14 != QW_PDF_STD14_NONE) {
        (void)sel_add_diag(sel, QW_PDF_FONT_SEVERITY_INFO,
                           "pdf/select/identified", 0u, "standard 14 font: %s",
                           qw_pdf_standard14_canonical_name(sel->std14));
    }

    qw_error_clear(&local_error);
    status = qw_pdf_font_source_prepare(provider, &local_error);
    if (status != QW_STATUS_OK) {
        if (error != NULL) {
            *error = local_error;
        }
        qw_pdf_font_selection_destroy(&sel);
        return status;
    }
    sel_note_provider_diags(sel);
    memset(&stats, 0, sizeof(stats));
    if (qw_pdf_font_source_stats(provider, &stats) == QW_STATUS_OK) {
        sel->host_faces_indexed = stats.faces_indexed > 0u ? 1 : 0;
    }

    /* Resolve the document's embedded program once so T04 GIDs can be paired
     * with T05 face bytes (T05 copies the program into its own cache). */
    if (info.has_font_program ||
        info.embedding == QW_PDF_LAYOUT_FONT_EMBEDDING_EMBEDDED ||
        info.embedding == QW_PDF_LAYOUT_FONT_EMBEDDING_PARTIAL) {
        QwArena *arena = qw_arena_create(262144u);
        QwPdfProgram program;
        QwError program_error;
        if (arena == NULL) {
            qw_pdf_font_selection_destroy(&sel);
            sel_set_error(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "pdf/select/out_of_memory",
                          "cannot allocate embedded program scratch");
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        qw_error_clear(&program_error);
        memset(&program, 0, sizeof(program));
        status = qw_pdf_font_program_load(document, font_dict, arena,
                                          &program, &program_error);
        if (status == QW_STATUS_ERR_OUT_OF_MEMORY) {
            qw_arena_destroy(arena);
            qw_pdf_font_selection_destroy(&sel);
            if (error != NULL) {
                *error = program_error;
            }
            return status;
        }
        if (status == QW_STATUS_OK && program.data != NULL &&
            program.size > 0u && program.kind != QW_PDF_PROGRAM_UNUSABLE) {
            QwPdfFontSourceResolution resolution;
            if (sel_provider_resolve(sel, NULL, NULL, 0, -1, 0u, NULL, 0u,
                                     program.data, program.size,
                                     &resolution) &&
                resolution.match == QW_PDF_FONT_MATCH_EMBEDDED) {
                sel->embedded_program = 1;
                sel->embedded_face = resolution.face;
                (void)sel_add_diag(
                    sel, QW_PDF_FONT_SEVERITY_INFO,
                    "pdf/select/embedded_used", 0u,
                    "document font program resolved (embedded%s)",
                    sel->embedded_face == NULL ? ", no face record" : "");
            }
        }
        qw_arena_destroy(arena);
    }

    *out_selection = sel;
    qw_error_clear(error);
    return QW_STATUS_OK;
}

void qw_pdf_font_selection_destroy(QwPdfFontSelection **selection) {
    QwPdfFontSelection *sel;
    size_t i;
    if (selection == NULL || *selection == NULL) {
        return;
    }
    sel = *selection;
    for (i = 0u; i < sel->diag_count; i++) {
        free((void *)sel->diags[i].message);
    }
    free(sel->diags);
    free(sel->gaps);
    free(sel->base_name);
    free(sel->resource_name);
    free(sel);
    *selection = NULL;
}

void qw_pdf_font_selection_info(const QwPdfFontSelection *selection,
                                QwPdfFontSelectionInfo *out_info) {
    if (out_info == NULL) {
        return;
    }
    memset(out_info, 0, sizeof(*out_info));
    out_info->struct_size = sizeof(*out_info);
    if (selection == NULL) {
        return;
    }
    out_info->standard14 = selection->std14;
    out_info->symbol_font = selection->symbol_font;
    out_info->has_embedded_program = selection->embedded_program;
    out_info->embedded_face_resolved = selection->embedded_face != NULL;
    out_info->host_faces_indexed = selection->host_faces_indexed;
    out_info->system_disabled = selection->system_disabled;
    out_info->deterministic = selection->deterministic;
    out_info->base_name = selection->base_name;
    out_info->resource_name = selection->resource_name;
    out_info->mapping = selection->info;
}

QwPdfStd14Font qw_pdf_font_selection_standard14(
    const QwPdfFontSelection *selection) {
    return selection != NULL ? selection->std14 : QW_PDF_STD14_NONE;
}

size_t qw_pdf_font_selection_diagnostic_count(
    const QwPdfFontSelection *selection) {
    return selection != NULL ? selection->diag_count : 0u;
}

const QwPdfFontSelDiag *qw_pdf_font_selection_diagnostic(
    const QwPdfFontSelection *selection, size_t index) {
    if (selection == NULL || index >= selection->diag_count) {
        return NULL;
    }
    return &selection->diags[index];
}

int qw_pdf_font_selection_ttf_outline(const QwPdfFontSelectionResult *result,
                                      QwPdfGlyphOutline *outline,
                                      QwError *error) {
    if (result == NULL || outline == NULL) {
        sel_set_error(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                      "pdf/select/invalid_argument",
                      "result and outline must not be NULL");
        return 0;
    }
    memset(outline, 0, sizeof(*outline));
    if (result->face == NULL || result->gid == 0u) {
        sel_set_error(error, QW_STATUS_ERR_UNSUPPORTED,
                      "pdf/select/outline_unavailable",
                      "selected glyph has no face GID (self, Type3 or missing)");
        return 0;
    }
    if (!qw_pdf_font_facebuf_ttf_outline(result->face, result->gid, outline)) {
        sel_set_error(error, QW_STATUS_ERR_UNSUPPORTED,
                      "pdf/select/outline_unsupported",
                      "face outline is TTC/OpenType/CFF or unreadable; use the "
                      "existing CFF/Type1/TTC readers with face bytes");
        return 0;
    }
    return 1;
}

int qw_pdf_font_selection_self_outline(const QwPdfFontSelectionResult *result,
                                       QwPdfSelftypeGlyph *outline) {
    if (result == NULL || outline == NULL) {
        return 0;
    }
    if (result->status != QW_PDF_FONT_SEL_MAPPED_SELFTYPE ||
        !result->from_self_glyph) {
        return 0;
    }
    return qw_pdf_selftype_lookup(result->self_font, result->symbol_code,
                                  outline);
}

const char *qw_pdf_font_sel_status_token(QwPdfFontSelStatus status) {
    switch (status) {
    case QW_PDF_FONT_SEL_MAPPED_EMBEDDED:
        return "mapped_embedded";
    case QW_PDF_FONT_SEL_MAPPED_BUILTIN:
        return "mapped_builtin";
    case QW_PDF_FONT_SEL_MAPPED_USER:
        return "mapped_user";
    case QW_PDF_FONT_SEL_MAPPED_SYSTEM:
        return "mapped_system";
    case QW_PDF_FONT_SEL_MAPPED_SELFTYPE:
        return "mapped_selftype";
    case QW_PDF_FONT_SEL_WHITESPACE_MAPPED:
        return "whitespace_mapped";
    case QW_PDF_FONT_SEL_WHITESPACE_UNMAPPED:
        return "whitespace_unmapped";
    case QW_PDF_FONT_SEL_MISSING_UNMAPPED:
        return "missing_unmapped";
    case QW_PDF_FONT_SEL_MISSING_NO_GLYPH:
        return "missing_no_glyph";
    case QW_PDF_FONT_SEL_TYPE3_GLYPH:
        return "type3_glyph";
    case QW_PDF_FONT_SEL_UNKNOWN_OPAQUE:
        return "unknown_opaque";
    default:
        return "none";
    }
}

const char *qw_pdf_font_sel_script_token(QwPdfFontSelScript script) {
    switch (script) {
    case QW_PDF_FONT_SCRIPT_LATIN:
        return "latin";
    case QW_PDF_FONT_SCRIPT_GREEK:
        return "greek";
    case QW_PDF_FONT_SCRIPT_CYRILLIC:
        return "cyrillic";
    case QW_PDF_FONT_SCRIPT_HAN:
        return "han";
    case QW_PDF_FONT_SCRIPT_KANA:
        return "kana";
    case QW_PDF_FONT_SCRIPT_BOPOMOFO:
        return "bopomofo";
    case QW_PDF_FONT_SCRIPT_HANGUL:
        return "hangul";
    case QW_PDF_FONT_SCRIPT_CJK_PUNCT:
        return "cjk_punct";
    case QW_PDF_FONT_SCRIPT_SYMBOL:
        return "symbol";
    case QW_PDF_FONT_SCRIPT_OTHER:
        return "other";
    default:
        return "common";
    }
}
