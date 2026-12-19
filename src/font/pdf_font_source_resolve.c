#if defined(_MSC_VER)
#  define _CRT_SECURE_NO_WARNINGS 1
#endif

#include "pdf_font_source_private.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ----------------------------------------------------------- matching --- */

static size_t qw_pdf_fs_request_keys(const QwPdfFontSourceRequest *request,
                                     char keys[2][QW_PDF_FS_KEY_SIZE])
{
    size_t count = 0u;
    if (request->family_name != NULL &&
        qw_pdf_fs_normalize(request->family_name, keys[count],
                            QW_PDF_FS_KEY_SIZE) > 0u) {
        count++;
    }
    if (request->base_name != NULL) {
        const char *base = qw_pdf_fs_strip_subset(request->base_name);
        if (base != NULL && base[0] != '\0' &&
            qw_pdf_fs_normalize(base, keys[count], QW_PDF_FS_KEY_SIZE) > 0u) {
            count++;
        }
    }
    return count;
}

static int qw_pdf_fs_text_matches(const char *candidate,
                                  char keys[2][QW_PDF_FS_KEY_SIZE],
                                  size_t key_count)
{
    char buffer[QW_PDF_FS_KEY_SIZE];
    size_t i;
    if (candidate == NULL || candidate[0] == '\0') {
        return 0;
    }
    if (qw_pdf_fs_normalize(candidate, buffer, sizeof(buffer)) == 0u) {
        return 0;
    }
    for (i = 0u; i < key_count; i++) {
        if (strcmp(buffer, keys[i]) == 0) {
            return 1;
        }
    }
    return 0;
}

static int qw_pdf_fs_composite_matches(const char *family, const char *style,
                                       char keys[2][QW_PDF_FS_KEY_SIZE],
                                       size_t key_count)
{
    char buffer[512];
    if (family == NULL || style == NULL) {
        return 0;
    }
    if (snprintf(buffer, sizeof(buffer), "%s %s", family, style) < 0) {
        return 0;
    }
    return qw_pdf_fs_text_matches(buffer, keys, key_count);
}

static int qw_pdf_fs_face_matches(const QwPdfFontSourceFace *face,
                                  char keys[2][QW_PDF_FS_KEY_SIZE],
                                  size_t key_count)
{
    if (key_count == 0u) {
        return 0;
    }
    if (qw_pdf_fs_text_matches(face->family, keys, key_count) ||
        qw_pdf_fs_text_matches(face->family_legacy, keys, key_count) ||
        qw_pdf_fs_text_matches(face->full_name, keys, key_count) ||
        qw_pdf_fs_text_matches(face->postscript_name, keys, key_count)) {
        return 1;
    }
    if (qw_pdf_fs_composite_matches(face->family, face->subfamily, keys,
                                    key_count) ||
        qw_pdf_fs_composite_matches(face->family_legacy,
                                    face->subfamily_legacy, keys, key_count) ||
        qw_pdf_fs_composite_matches(face->family, face->subfamily_legacy, keys,
                                    key_count) ||
        qw_pdf_fs_composite_matches(face->family_legacy, face->subfamily, keys,
                                    key_count)) {
        return 1;
    }
    return 0;
}

static int qw_pdf_fs_style_score(const QwPdfFontSourceFace *face,
                                 const QwPdfFontSourceRequest *request)
{
    int score = 0;
    if (request->italic < 0) {
        score += face->italic ? 0 : 10;
    } else {
        score += (face->italic != 0) == (request->italic != 0) ? 40 : 0;
    }
    if (request->weight > 0) {
        int difference = (int)face->weight - request->weight;
        if (difference < 0) {
            difference = -difference;
        }
        score += difference >= 100 ? 0 : (100 - difference);
    } else {
        score += (face->weight >= 400u && face->weight <= 500u) ? 10 : 0;
    }
    return score;
}

static size_t qw_pdf_fs_key_of(const QwPdfFontSourceFace *face, int which,
                               char *out, size_t capacity)
{
    const char *text = NULL;
    switch (which) {
    case QW_PDF_FS_KEY_FAMILY:
        text = face->family;
        break;
    case QW_PDF_FS_KEY_FAMILY_LEGACY:
        text = face->family_legacy;
        break;
    case QW_PDF_FS_KEY_SUBFAMILY:
        text = face->subfamily;
        break;
    default:
        text = face->subfamily_legacy;
        break;
    }
    return qw_pdf_fs_normalize(text, out, capacity);
}

static int qw_pdf_fs_same_face_name(const QwPdfFontSourceFace *left,
                                    const QwPdfFontSourceFace *right)
{
    char left_family[QW_PDF_FS_KEY_SIZE];
    char right_family[QW_PDF_FS_KEY_SIZE];
    char left_style[QW_PDF_FS_KEY_SIZE];
    char right_style[QW_PDF_FS_KEY_SIZE];
    size_t left_family_length = qw_pdf_fs_key_of(
        left, QW_PDF_FS_KEY_FAMILY, left_family, sizeof(left_family));
    size_t right_family_length = qw_pdf_fs_key_of(
        right, QW_PDF_FS_KEY_FAMILY, right_family, sizeof(right_family));
    if (left_family_length == 0u ||
        left_family_length != right_family_length ||
        strcmp(left_family, right_family) != 0) {
        return 0;
    }
    (void)qw_pdf_fs_key_of(left, QW_PDF_FS_KEY_SUBFAMILY, left_style,
                           sizeof(left_style));
    (void)qw_pdf_fs_key_of(right, QW_PDF_FS_KEY_SUBFAMILY, right_style,
                           sizeof(right_style));
    return strcmp(left_style, right_style) == 0;
}

static size_t qw_pdf_fs_shadow_count(
    const QwPdfFontSourceProvider *provider,
    const QwPdfFontSourceFace *chosen,
    char keys[2][QW_PDF_FS_KEY_SIZE], size_t key_count)
{
    size_t i;
    size_t matches = 0u;
    for (i = 0u; i < provider->face_count; i++) {
        const QwPdfFontSourceFace *face = provider->faces[i];
        if (face == chosen) {
            continue;
        }
        if (qw_pdf_fs_face_matches(face, keys, key_count) &&
            qw_pdf_fs_same_face_name(face, chosen)) {
            matches++;
        }
    }
    return matches;
}

static int qw_pdf_fs_already_tried(QwPdfFontSourceFace *const *tried,
                                   size_t count,
                                   const QwPdfFontSourceFace *face)
{
    size_t i;
    for (i = 0u; i < count; i++) {
        if (tried[i] == face) {
            return 1;
        }
    }
    return 0;
}

static QwPdfFontSourceFace *qw_pdf_fs_select_by_name(
    QwPdfFontSourceProvider *provider,
    QwPdfFontSourceRequest const *request,
    QwPdfLayoutFontSource origin, char keys[2][QW_PDF_FS_KEY_SIZE],
    size_t key_count, size_t *out_shadowed)
{
    QwPdfFontSourceFace *tried[QW_PDF_FS_MAX_TRIED];
    size_t tried_count = 0u;
    for (;;) {
        QwPdfFontSourceFace *best = NULL;
        int best_score = -1;
        size_t i;
        for (i = 0u; i < provider->face_count; i++) {
            QwPdfFontSourceFace *face = provider->faces[i];
            int score;
            if (face->origin != origin ||
                qw_pdf_fs_already_tried(tried, tried_count, face)) {
                continue;
            }
            if (!qw_pdf_fs_face_matches(face, keys, key_count)) {
                continue;
            }
            score = qw_pdf_fs_style_score(face, request);
            if (score > best_score) {
                best = face;
                best_score = score;
            }
        }
        if (best == NULL) {
            return NULL;
        }
        if (best->loaded) {
            provider->stats.cache_hits++;
        } else if (qw_pdf_fs_load_face_bytes(provider, best)) {
            provider->stats.cache_misses++;
        } else {
            if (tried_count < QW_PDF_FS_MAX_TRIED) {
                tried[tried_count++] = best;
            }
            continue;
        }
        if (out_shadowed != NULL) {
            *out_shadowed =
                qw_pdf_fs_shadow_count(provider, best, keys, key_count);
        }
        return best;
    }
}

static QwPdfFontSourceFace *qw_pdf_fs_select_by_coverage(
    QwPdfFontSourceProvider *provider, const QwPdfFontSourceRequest *request,
    QwPdfLayoutFontSource origin, QwPdfFontCoverage *out_coverage)
{
    QwPdfFontSourceFace *tried[QW_PDF_FS_MAX_TRIED];
    size_t tried_count = 0u;
    for (;;) {
        QwPdfFontSourceFace *best = NULL;
        QwPdfFontCoverage best_coverage;
        uint64_t best_score = 0u;
        size_t i;
        memset(&best_coverage, 0, sizeof(best_coverage));
        for (i = 0u; i < provider->face_count; i++) {
            QwPdfFontSourceFace *face = provider->faces[i];
            QwPdfFontCoverage coverage;
            uint64_t score;
            if (face->origin != origin ||
                qw_pdf_fs_already_tried(tried, tried_count, face)) {
                continue;
            }
            if (request->codepoint_count == 0u) {
                score = 1u;
                memset(&coverage, 0, sizeof(coverage));
            } else {
                if (qw_pdf_font_source_face_coverage(
                        face, request->codepoints, request->codepoint_count,
                        &coverage) != QW_STATUS_OK) {
                    continue;
                }
                score = (uint64_t)coverage.covered +
                        (uint64_t)coverage.unmapped_whitespace;
                if (score == 0u) {
                    continue;
                }
            }
            if (best == NULL || score > best_score) {
                best = face;
                best_score = score;
                best_coverage = coverage;
            }
        }
        if (best == NULL) {
            return NULL;
        }
        if (best->loaded) {
            provider->stats.cache_hits++;
        } else if (qw_pdf_fs_load_face_bytes(provider, best)) {
            provider->stats.cache_misses++;
        } else {
            if (tried_count < QW_PDF_FS_MAX_TRIED) {
                tried[tried_count++] = best;
            }
            continue;
        }
        if (out_coverage != NULL) {
            *out_coverage = best_coverage;
        }
        return best;
    }
}

static void qw_pdf_fs_copy_text(char *destination, size_t capacity,
                                const char *text)
{
    if (capacity == 0u) {
        return;
    }
    if (text == NULL) {
        destination[0] = '\0';
        return;
    }
    (void)snprintf(destination, capacity, "%s", text);
}

static void qw_pdf_fs_fill_resolution(QwPdfFontSourceResolution *resolution,
                                      QwPdfFontSourceFace *face,
                                      QwPdfFontMatchKind match,
                                      const QwPdfFontSourceRequest *request,
                                      int fallback, int substituted,
                                      size_t shadowed)
{
    QwPdfFontCoverage coverage;
    memset(&coverage, 0, sizeof(coverage));
    (void)qw_pdf_font_source_face_coverage(
        face, request->codepoints, request->codepoint_count, &coverage);
    resolution->source = face->origin;
    resolution->match = match;
    resolution->face = face;
    resolution->used_embedded =
        face->origin == QW_PDF_LAYOUT_FONT_SOURCE_EMBEDDED ? 1 : 0;
    resolution->fallback = fallback;
    resolution->substituted = substituted;
    resolution->shadowed = shadowed;
    resolution->coverage = coverage;
    resolution->coverage.struct_size = sizeof(resolution->coverage);
    qw_pdf_fs_copy_text(resolution->chosen_family,
                        sizeof(resolution->chosen_family), face->family);
    qw_pdf_fs_copy_text(resolution->chosen_subfamily,
                        sizeof(resolution->chosen_subfamily), face->subfamily);
    qw_pdf_fs_copy_text(resolution->chosen_path,
                        sizeof(resolution->chosen_path), face->path);
}

static int qw_pdf_fs_try_embedded(QwPdfFontSourceProvider *provider,
                                  const QwPdfFontSourceRequest *request,
                                  QwPdfFontSourceResolution *resolution,
                                  QwError *error)
{
    char hex[65];
    QwPdfFontSourceFace *face = NULL;
    size_t i;
    QwPdfFontCoverage coverage;
    const uint8_t *data = request->embedded_data;
    size_t size = request->embedded_size;
    if (qw_pdf_fs_hex_sha256(data, size, hex) == 0u) {
        qw_pdf_fs_diag(provider, QW_PDF_FONT_SEVERITY_WARNING,
                       "pdf/font/embedded_corrupt",
                       "embedded font program could not be hashed", NULL);
        return 0;
    }
    for (i = 0u; i < provider->embedded_count; i++) {
        if (provider->embedded[i]->sha256 != NULL &&
            strcmp(provider->embedded[i]->sha256, hex) == 0) {
            face = provider->embedded[i];
            provider->stats.cache_hits++;
            break;
        }
    }
    if (face == NULL) {
        QwPdfFontParsedFace *parsed = NULL;
        size_t parsed_count = 0u;
        const char *code = NULL;
        const char *message = NULL;
        QwStatus status;
        uint8_t *copy;
        if (provider->embedded_count >= QW_PDF_FS_MAX_EMBEDDED) {
            qw_pdf_fs_diag(provider, QW_PDF_FONT_SEVERITY_WARNING,
                           "pdf/font/limit",
                           "embedded font cache budget reached", NULL);
            return 0;
        }
        if (size > provider->max_font_bytes) {
            qw_pdf_fs_diag(provider, QW_PDF_FONT_SEVERITY_WARNING,
                           "pdf/font/too_large",
                           "embedded font program is larger than the "
                           "configured limit",
                           NULL);
            return 0;
        }
        status = qw_pdf_font_parse_program(data, size, 1u, &parsed,
                                           &parsed_count, &code, &message);
        if (status == QW_STATUS_ERR_OUT_OF_MEMORY) {
            qw_pdf_fs_set_error(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                "pdf/font/out_of_memory",
                                "out of memory while parsing an embedded font");
            return -1;
        }
        if (status != QW_STATUS_OK || parsed_count == 0u) {
            int not_font = code != NULL && strcmp(code, "pdf/font/not_font") == 0;
            qw_pdf_fs_diag(provider, QW_PDF_FONT_SEVERITY_WARNING,
                           not_font ? "pdf/font/embedded_not_font"
                                    : "pdf/font/embedded_corrupt",
                           message != NULL ? message
                                           : "embedded font program is invalid",
                           NULL);
            qw_pdf_font_parsed_faces_free(parsed, parsed_count);
            return 0;
        }
        copy = (uint8_t *)malloc(size);
        if (copy == NULL) {
            qw_pdf_font_parsed_faces_free(parsed, parsed_count);
            qw_pdf_fs_set_error(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                "pdf/font/out_of_memory",
                                "out of memory while copying an embedded font");
            return -1;
        }
        memcpy(copy, data, size);
        face = qw_pdf_fs_face_from_parsed(
            &parsed[0], QW_PDF_LAYOUT_FONT_SOURCE_EMBEDDED, NULL, NULL, copy,
            size, 1, hex);
        free(parsed);
        if (face == NULL) {
            qw_pdf_fs_set_error(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                "pdf/font/out_of_memory",
                                "out of memory while indexing an embedded font");
            return -1;
        }
        face->owner = provider;
        if (face->family == NULL) {
            const char *fallback = request->base_name != NULL
                                       ? qw_pdf_fs_strip_subset(request->base_name)
                                       : request->family_name;
            if (fallback != NULL && fallback[0] != '\0') {
                face->family = qw_pdf_fs_dup(fallback);
            }
        }
        if (!qw_pdf_fs_push_face(&provider->embedded,
                                 &provider->embedded_count,
                                 &provider->embedded_capacity, face)) {
            qw_pdf_fs_face_free(face);
            qw_pdf_fs_set_error(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                "pdf/font/out_of_memory",
                                "out of memory while caching an embedded font");
            return -1;
        }
        provider->stats.bytes_loaded += size;
        provider->stats.cache_misses++;
    }
    (void)qw_pdf_font_source_face_coverage(
        face, request->codepoints, request->codepoint_count, &coverage);
    if (coverage.unknown == 0u && request->codepoint_count > 0u &&
        coverage.covered == 0u && coverage.unmapped_whitespace == 0u) {
        qw_pdf_fs_diagf(provider, QW_PDF_FONT_SEVERITY_INFO,
                        "pdf/font/embedded_no_coverage", NULL,
                        "embedded %s maps none of the %lu requested "
                        "character(s); trying the next font source",
                        face->family != NULL ? face->family : "font program",
                        (unsigned long)request->codepoint_count);
        return 0;
    }
    qw_pdf_fs_fill_resolution(resolution, face, QW_PDF_FONT_MATCH_EMBEDDED,
                              request, 0, 0, 0u);
    return 1;
}

QwStatus qw_pdf_font_source_resolve(QwPdfFontSourceProvider *provider,
                                    const QwPdfFontSourceRequest *request,
                                    QwPdfFontSourceResolution *out_resolution,
                                    QwError *error)
{
    char keys[2][QW_PDF_FS_KEY_SIZE];
    size_t key_count;
    size_t shadowed = 0u;
    QwPdfFontSourceFace *face = NULL;
    QwStatus status;
    QwPdfFontCoverage coverage;
    static const QwPdfLayoutFontSource tiers[3] = {
        QW_PDF_LAYOUT_FONT_SOURCE_USER_DIRECTORY,
        QW_PDF_LAYOUT_FONT_SOURCE_SYSTEM,
        QW_PDF_LAYOUT_FONT_SOURCE_BUILTIN
    };
    size_t tier;
    int embedded_result;
    if (error != NULL) {
        qw_error_clear(error);
    }
    if (provider == NULL || request == NULL || out_resolution == NULL) {
        qw_pdf_fs_set_error(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                            "pdf/font/invalid_argument",
                            "provider, request and resolution must not be NULL");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    memset(out_resolution, 0, sizeof(*out_resolution));
    out_resolution->struct_size = sizeof(*out_resolution);
    out_resolution->coverage.struct_size = sizeof(out_resolution->coverage);
    out_resolution->source = QW_PDF_LAYOUT_FONT_SOURCE_UNRESOLVED;
    if ((request->struct_size != 0u &&
         request->struct_size != sizeof(*request)) ||
        (request->weight != 0 && (request->weight < 1 || request->weight > 1000)) ||
        request->italic < -1 || request->italic > 1 ||
        (request->embedded_data == NULL && request->embedded_size != 0u) ||
        (request->embedded_data != NULL && request->embedded_size == 0u) ||
        (request->codepoint_count > 0u && request->codepoints == NULL) ||
        (request->flags & ~QW_PDF_FONT_REQUEST_ALLOW_FALLBACK) != 0u) {
        qw_pdf_fs_set_error(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                            "pdf/font/invalid_argument",
                            "font request is malformed");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (request->codepoint_count > 1048576u) {
        qw_pdf_fs_set_error(error, QW_STATUS_ERR_RESOURCE_LIMIT,
                            "pdf/font/limit",
                            "font request has too many code points");
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    provider->stats.resolve_calls++;
    if (request->embedded_data != NULL) {
        embedded_result = qw_pdf_fs_try_embedded(provider, request,
                                                 out_resolution, error);
        if (embedded_result < 0) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        if (embedded_result > 0) {
            if (out_resolution->coverage.missing > 0u) {
                qw_pdf_fs_diagf(provider, QW_PDF_FONT_SEVERITY_WARNING,
                                "pdf/font/glyph_missing",
                                out_resolution->chosen_path[0] != '\0'
                                    ? out_resolution->chosen_path
                                    : NULL,
                                "%lu requested character(s) are not mapped by "
                                "the embedded font",
                                (unsigned long)out_resolution->coverage.missing);
            }
            return QW_STATUS_OK;
        }
    }
    status = qw_pdf_fs_ensure_catalog(provider, error);
    if (status != QW_STATUS_OK) {
        return status;
    }
    key_count = qw_pdf_fs_request_keys(request, keys);
    if (key_count > 0u) {
        for (tier = 0u; tier < 3u; tier++) {
            face = qw_pdf_fs_select_by_name(provider, request, tiers[tier],
                                            keys, key_count, &shadowed);
            if (face != NULL) {
                if (shadowed > 0u) {
                    qw_pdf_fs_diagf(
                        provider, QW_PDF_FONT_SEVERITY_INFO,
                        "pdf/font/conflict",
                        face->path != NULL ? face->path : NULL,
                        "%lu same-name candidate(s) shadowed by source order; "
                        "selected %s",
                        (unsigned long)shadowed,
                        face->family != NULL ? face->family : "unnamed face");
                }
                qw_pdf_fs_fill_resolution(out_resolution, face,
                                          QW_PDF_FONT_MATCH_NAME, request, 0, 0,
                                          shadowed);
                if (out_resolution->coverage.missing > 0u) {
                    qw_pdf_fs_diagf(
                        provider, QW_PDF_FONT_SEVERITY_WARNING,
                        "pdf/font/glyph_missing",
                        face->path != NULL ? face->path : NULL,
                        "%lu requested character(s) are not mapped by %s",
                        (unsigned long)out_resolution->coverage.missing,
                        face->family != NULL ? face->family : "the selected face");
                }
                return QW_STATUS_OK;
            }
        }
    }
    if ((request->flags & QW_PDF_FONT_REQUEST_ALLOW_FALLBACK) != 0u) {
        for (tier = 0u; tier < 3u; tier++) {
            memset(&coverage, 0, sizeof(coverage));
            face = qw_pdf_fs_select_by_coverage(provider, request, tiers[tier],
                                                &coverage);
            if (face != NULL) {
                int substituted = key_count > 0u ? 1 : 0;
                qw_pdf_fs_fill_resolution(out_resolution, face,
                                          QW_PDF_FONT_MATCH_COVERAGE, request,
                                          1, substituted, 0u);
                qw_pdf_fs_diagf(
                    provider, QW_PDF_FONT_SEVERITY_INFO, "pdf/font/fallback",
                    face->path != NULL ? face->path : NULL,
                    "coverage fallback selected %s%s",
                    face->family != NULL ? face->family : "an unnamed face",
                    substituted ? " for the requested face" : "");
                if (out_resolution->coverage.missing > 0u) {
                    qw_pdf_fs_diagf(
                        provider, QW_PDF_FONT_SEVERITY_WARNING,
                        "pdf/font/glyph_missing",
                        face->path != NULL ? face->path : NULL,
                        "%lu requested character(s) are not mapped by %s",
                        (unsigned long)out_resolution->coverage.missing,
                        face->family != NULL ? face->family : "the selected face");
                }
                return QW_STATUS_OK;
            }
        }
    }
    {
        const char *requested = request->family_name != NULL
                                    ? request->family_name
                                    : request->base_name;
        if (provider->face_count == 0u) {
            qw_pdf_fs_diag(provider, QW_PDF_FONT_SEVERITY_WARNING,
                           "pdf/font/no_resources",
                           "no candidate font face is available", NULL);
        } else if (key_count > 0u || request->codepoint_count > 0u) {
            qw_pdf_fs_diagf(provider, QW_PDF_FONT_SEVERITY_WARNING,
                            "pdf/font/no_match", NULL,
                            "no font face matched %s%s",
                            requested != NULL ? requested : "the request",
                            (request->flags &
                             QW_PDF_FONT_REQUEST_ALLOW_FALLBACK) != 0u
                                ? " and no fallback face covered the request"
                                : "");
        } else {
            qw_pdf_fs_diag(provider, QW_PDF_FONT_SEVERITY_WARNING,
                           "pdf/font/no_match",
                           "no font face matched the request", NULL);
        }
        qw_pdf_fs_set_error(error, QW_STATUS_ERR_UNSUPPORTED,
                            "pdf/font/not_found",
                            "no font face could be resolved for the request");
    }
    return QW_STATUS_ERR_UNSUPPORTED;
}

QwPdfLayoutFontSource qw_pdf_font_source_layout_source(
    const QwPdfFontSourceResolution *resolution)
{
    if (resolution == NULL ||
        resolution->source == QW_PDF_LAYOUT_FONT_SOURCE_UNRESOLVED) {
        return QW_PDF_LAYOUT_FONT_SOURCE_UNRESOLVED;
    }
    if (resolution->substituted != 0) {
        return QW_PDF_LAYOUT_FONT_SOURCE_SUBSTITUTE;
    }
    return resolution->source;
}

