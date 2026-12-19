#if defined(_MSC_VER)
#  define _CRT_SECURE_NO_WARNINGS 1
#endif

#include "pdf_font_source_private.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/crypto/crypto.h"

/* -------------------------------------------------------------- helpers --- */

char *qw_pdf_fs_dup(const char *text)
{
    size_t length;
    char *copy;
    if (text == NULL) {
        return NULL;
    }
    length = strlen(text);
    copy = (char *)malloc(length + 1u);
    if (copy != NULL) {
        memcpy(copy, text, length + 1u);
    }
    return copy;
}

void qw_pdf_fs_set_error(QwError *error, QwStatus status,
                                const char *code, const char *message)
{
    if (error != NULL) {
        qw_error_set(error, status, code, message);
    }
}

int qw_pdf_fs_grow(void **array, size_t *capacity, size_t needed,
                          size_t element_size)
{
    size_t grown;
    void *next;
    if (needed <= *capacity) {
        return 1;
    }
    grown = *capacity == 0u ? 8u : *capacity;
    while (grown < needed) {
        grown *= 2u;
    }
    next = realloc(*array, grown * element_size);
    if (next == NULL) {
        return 0;
    }
    *array = next;
    *capacity = grown;
    return 1;
}

size_t qw_pdf_fs_normalize(const char *text, char *out, size_t capacity)
{
    size_t used = 0u;
    if (capacity == 0u) {
        return 0u;
    }
    out[0] = '\0';
    if (text == NULL) {
        return 0u;
    }
    while (*text != '\0') {
        unsigned char c = (unsigned char)*text++;
        if (c == ' ' || c == '-' || c == '_' || c == '.' || c == '\t' ||
            c == '\r' || c == '\n') {
            continue;
        }
        if (c >= 'A' && c <= 'Z') {
            c = (unsigned char)(c - 'A' + 'a');
        }
        if (used + 1u >= capacity) {
            break;
        }
        out[used++] = (char)c;
    }
    out[used] = '\0';
    return used;
}

/* PDF subset prefix: six uppercase ASCII letters followed by '+'. */
const char *qw_pdf_fs_strip_subset(const char *name)
{
    unsigned i;
    if (name == NULL) {
        return NULL;
    }
    for (i = 0u; i < 6u; i++) {
        if (name[i] < 'A' || name[i] > 'Z') {
            return name;
        }
    }
    return name[6] == '+' ? name + 7 : name;
}

int qw_pdf_font_source_is_whitespace(uint32_t codepoint)
{
    if (codepoint == 0x09u || codepoint == 0x0Au || codepoint == 0x0Bu ||
        codepoint == 0x0Cu || codepoint == 0x0Du || codepoint == 0x20u ||
        codepoint == 0x85u || codepoint == 0xA0u || codepoint == 0x1680u ||
        (codepoint >= 0x2000u && codepoint <= 0x200Au) ||
        codepoint == 0x2028u || codepoint == 0x2029u ||
        codepoint == 0x202Fu || codepoint == 0x205Fu ||
        codepoint == 0x3000u) {
        return 1;
    }
    return 0;
}

/* --------------------------------------------------------- diagnostics --- */

void qw_pdf_fs_diag(QwPdfFontSourceProvider *provider,
                           QwPdfFontSeverity severity, const char *code,
                           const char *message, const char *path)
{
    QwPdfFontDiagnostic *diag;
    if (provider->diag_count >= QW_PDF_FS_MAX_DIAGNOSTICS) {
        provider->diag_dropped++;
        return;
    }
    if (!qw_pdf_fs_grow((void **)&provider->diagnostics,
                        &provider->diag_capacity, provider->diag_count + 1u,
                        sizeof(*provider->diagnostics))) {
        provider->diag_dropped++;
        return;
    }
    diag = &provider->diagnostics[provider->diag_count];
    diag->severity = severity;
    diag->code = code;
    diag->message = qw_pdf_fs_dup(message != NULL ? message : "");
    diag->path = path != NULL ? qw_pdf_fs_dup(path) : NULL;
    if (diag->message == NULL || (path != NULL && diag->path == NULL)) {
        free((void *)diag->message);
        free((void *)diag->path);
        diag->message = NULL;
        diag->path = NULL;
        provider->diag_dropped++;
        return;
    }
    provider->diag_count++;
}

void qw_pdf_fs_diagf(QwPdfFontSourceProvider *provider,
                            QwPdfFontSeverity severity, const char *code,
                            const char *path, const char *format, ...)
{
    char message[512];
    va_list args;
    va_start(args, format);
    vsnprintf(message, sizeof(message), format, args);
    va_end(args);
    qw_pdf_fs_diag(provider, severity, code, message, path);
}

void qw_pdf_fs_clear_diagnostics(QwPdfFontSourceProvider *provider)
{
    size_t i;
    for (i = 0u; i < provider->diag_count; i++) {
        free((void *)provider->diagnostics[i].message);
        free((void *)provider->diagnostics[i].path);
    }
    free(provider->diagnostics);
    provider->diagnostics = NULL;
    provider->diag_count = 0u;
    provider->diag_capacity = 0u;
    provider->diag_dropped = 0u;
}


/* ---------------------------------------------------------------- faces --- */

void qw_pdf_fs_face_free(QwPdfFontSourceFace *face)
{
    if (face == NULL) {
        return;
    }
    free(face->family);
    free(face->family_legacy);
    free(face->subfamily);
    free(face->subfamily_legacy);
    free(face->full_name);
    free(face->postscript_name);
    free(face->copyright);
    free(face->license);
    free(face->path);
    free(face->sha256);
    free(face->range_first);
    free(face->range_last);
    if (face->bytes_owned) {
        free((void *)face->bytes);
    }
    free(face);
}

/* Moves the parsed strings/ranges into a new face.  Ownership of `bytes`
 * follows `bytes_owned`; on failure the face (and owned bytes) is freed and
 * the parsed fields are still moved out (zeroed) so the caller frees only the
 * parsed array shell. */
QwPdfFontSourceFace *qw_pdf_fs_face_from_parsed(
    QwPdfFontParsedFace *parsed, QwPdfLayoutFontSource origin,
    const char *path, const QwPdfFontBuiltinInfo *builtin, uint8_t *bytes,
    size_t bytes_size, int bytes_owned, const char *sha256)
{
    QwPdfFontSourceFace *face =
        (QwPdfFontSourceFace *)calloc(1u, sizeof(*face));
    if (face == NULL) {
        if (bytes_owned) {
            free(bytes);
        }
        return NULL;
    }
    face->origin = origin;
    face->builtin = builtin;
    face->family = parsed->family;
    face->family_legacy = parsed->family_legacy;
    face->subfamily = parsed->subfamily;
    face->subfamily_legacy = parsed->subfamily_legacy;
    face->full_name = parsed->full_name;
    face->postscript_name = parsed->postscript_name;
    face->copyright = parsed->copyright;
    face->license = parsed->license;
    parsed->family = NULL;
    parsed->family_legacy = NULL;
    parsed->subfamily = NULL;
    parsed->subfamily_legacy = NULL;
    parsed->full_name = NULL;
    parsed->postscript_name = NULL;
    parsed->copyright = NULL;
    parsed->license = NULL;
    face->face_index = parsed->face_index;
    face->weight = parsed->weight;
    face->italic = parsed->italic;
    face->bold = parsed->bold;
    face->monospace = parsed->monospace;
    face->variable = parsed->variable;
    face->symbolic = parsed->symbolic;
    face->units_per_em = parsed->units_per_em;
    face->glyph_count = parsed->glyph_count;
    face->fs_type = parsed->fs_type;
    face->outline = parsed->outline;
    face->coverage_known = parsed->coverage_known;
    face->range_first = parsed->range_first;
    face->range_last = parsed->range_last;
    face->range_count = parsed->range_count;
    face->mapped_count = parsed->mapped_count;
    parsed->range_first = NULL;
    parsed->range_last = NULL;
    parsed->range_count = 0u;
    parsed->mapped_count = 0u;
    face->indexed_size = parsed->source_size;
    face->bytes = bytes;
    face->bytes_size = bytes_size;
    face->bytes_owned = bytes_owned;
    face->loaded = bytes != NULL ? 1 : 0;
    if (path != NULL) {
        face->path = qw_pdf_fs_dup(path);
        if (face->path == NULL) {
            qw_pdf_fs_face_free(face);
            return NULL;
        }
    }
    if (sha256 != NULL) {
        face->sha256 = qw_pdf_fs_dup(sha256);
        if (face->sha256 == NULL) {
            qw_pdf_fs_face_free(face);
            return NULL;
        }
    }
    return face;
}

int qw_pdf_fs_push_face(QwPdfFontSourceFace ***array, size_t *count,
                               size_t *capacity, QwPdfFontSourceFace *face)
{
    if (!qw_pdf_fs_grow((void **)array, capacity, *count + 1u, sizeof(face))) {
        return 0;
    }
    (*array)[(*count)++] = face;
    return 1;
}

static int qw_pdf_fs_range_lookup(const QwPdfFontSourceFace *face,
                                  uint32_t codepoint)
{
    size_t low = 0u;
    size_t high = face->range_count;
    while (low < high) {
        size_t mid = low + (high - low) / 2u;
        if (codepoint < face->range_first[mid]) {
            high = mid;
        } else if (codepoint > face->range_last[mid]) {
            low = mid + 1u;
        } else {
            return 1;
        }
    }
    return 0;
}

QwPdfFontGlyphStatus qw_pdf_font_source_face_glyph_status(
    const QwPdfFontSourceFace *face, uint32_t codepoint)
{
    int whitespace;
    if (face == NULL || !face->coverage_known) {
        return QW_PDF_FONT_GLYPH_UNKNOWN;
    }
    whitespace = qw_pdf_font_source_is_whitespace(codepoint);
    if (qw_pdf_fs_range_lookup(face, codepoint)) {
        return whitespace ? QW_PDF_FONT_GLYPH_WHITESPACE_MAPPED
                          : QW_PDF_FONT_GLYPH_MAPPED;
    }
    return whitespace ? QW_PDF_FONT_GLYPH_WHITESPACE_UNMAPPED
                      : QW_PDF_FONT_GLYPH_MISSING;
}

int qw_pdf_font_source_face_has_codepoint(const QwPdfFontSourceFace *face,
                                          uint32_t codepoint)
{
    QwPdfFontGlyphStatus status =
        qw_pdf_font_source_face_glyph_status(face, codepoint);
    return status == QW_PDF_FONT_GLYPH_MAPPED ||
           status == QW_PDF_FONT_GLYPH_WHITESPACE_MAPPED;
}

uint32_t qw_pdf_font_source_face_mapped_count(const QwPdfFontSourceFace *face)
{
    return face != NULL ? face->mapped_count : 0u;
}

size_t qw_pdf_font_source_face_range_count(const QwPdfFontSourceFace *face)
{
    return face != NULL ? face->range_count : 0u;
}

int qw_pdf_font_source_face_range(const QwPdfFontSourceFace *face,
                                  size_t index, uint32_t *out_first,
                                  uint32_t *out_last)
{
    if (face == NULL || index >= face->range_count) {
        return 0;
    }
    if (out_first != NULL) {
        *out_first = face->range_first[index];
    }
    if (out_last != NULL) {
        *out_last = face->range_last[index];
    }
    return 1;
}

QwStatus qw_pdf_font_source_face_coverage(const QwPdfFontSourceFace *face,
                                          const uint32_t *codepoints,
                                          size_t count,
                                          QwPdfFontCoverage *out)
{
    size_t i;
    if (out == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = sizeof(*out);
    if (count > 0u && codepoints == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (face == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    for (i = 0u; i < count; i++) {
        switch (qw_pdf_font_source_face_glyph_status(face, codepoints[i])) {
        case QW_PDF_FONT_GLYPH_MAPPED:
            out->covered++;
            break;
        case QW_PDF_FONT_GLYPH_WHITESPACE_MAPPED:
            out->covered++;
            out->whitespace++;
            break;
        case QW_PDF_FONT_GLYPH_WHITESPACE_UNMAPPED:
            out->unmapped_whitespace++;
            break;
        case QW_PDF_FONT_GLYPH_MISSING:
            out->missing++;
            break;
        default:
            out->unknown++;
            break;
        }
    }
    return QW_STATUS_OK;
}

size_t qw_pdf_fs_hex_sha256(const uint8_t *data, size_t size,
                                   char out[65])
{
    static const char digits[] = "0123456789abcdef";
    uint8_t digest[32];
    size_t i;
    if (qwcrypto_sha256(data, size, digest) != QW_STATUS_OK) {
        out[0] = '\0';
        return 0u;
    }
    for (i = 0u; i < 32u; i++) {
        out[i * 2u] = digits[digest[i] >> 4];
        out[i * 2u + 1u] = digits[digest[i] & 0x0Fu];
    }
    out[64] = '\0';
    return 64u;
}

int qw_pdf_fs_load_face_bytes(QwPdfFontSourceProvider *provider,
                                     QwPdfFontSourceFace *face)
{
    uint8_t *data;
    size_t size = 0u;
    const char *code = NULL;
    const char *message = NULL;
    if (face == NULL) {
        return 0;
    }
    if (face->loaded) {
        return 1;
    }
    if (face->path == NULL) {
        return 0;
    }
    data = qw_pdf_font_source_read_all(face->path, provider->max_font_bytes,
                                       &size, &code, &message);
    if (data == NULL) {
        qw_pdf_fs_diag(provider, QW_PDF_FONT_SEVERITY_WARNING,
                       code != NULL ? code : "pdf/font/unreadable",
                       message != NULL ? message : "font file cannot be read",
                       face->path);
        return 0;
    }
    if (face->indexed_size != 0u && (uint64_t)size != face->indexed_size) {
        free(data);
        qw_pdf_fs_diag(provider, QW_PDF_FONT_SEVERITY_WARNING,
                       "pdf/font/changed",
                       "font file changed size after it was indexed; call "
                       "qw_pdf_font_source_refresh()",
                       face->path);
        return 0;
    }
    face->bytes = data;
    face->bytes_size = size;
    face->bytes_owned = 1;
    face->loaded = 1;
    provider->stats.bytes_loaded += size;
    return 1;
}

const uint8_t *qw_pdf_font_source_face_bytes(const QwPdfFontSourceFace *face,
                                             size_t *out_size)
{
    QwPdfFontSourceFace *mutable_face = (QwPdfFontSourceFace *)face;
    if (out_size != NULL) {
        *out_size = 0u;
    }
    if (mutable_face == NULL) {
        return NULL;
    }
    if (!mutable_face->loaded && mutable_face->owner != NULL) {
        QwPdfFontSourceProvider *provider =
            (QwPdfFontSourceProvider *)mutable_face->owner;
        if (!qw_pdf_fs_load_face_bytes(provider, mutable_face)) {
            return NULL;
        }
    }
    if (!mutable_face->loaded) {
        return NULL;
    }
    if (out_size != NULL) {
        *out_size = mutable_face->bytes_size;
    }
    return mutable_face->bytes;
}

const char *qw_pdf_font_source_face_sha256(const QwPdfFontSourceFace *face)
{
    QwPdfFontSourceFace *mutable_face = (QwPdfFontSourceFace *)face;
    char hex[65];
    if (mutable_face == NULL) {
        return NULL;
    }
    if (mutable_face->sha256 != NULL) {
        return mutable_face->sha256;
    }
    if (qw_pdf_font_source_face_bytes(face, NULL) == NULL ||
        qw_pdf_fs_hex_sha256(mutable_face->bytes, mutable_face->bytes_size,
                             hex) == 0u) {
        return NULL;
    }
    mutable_face->sha256 = qw_pdf_fs_dup(hex);
    return mutable_face->sha256;
}
