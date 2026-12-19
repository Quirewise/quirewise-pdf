/* M3 PDF-D3A: replace/delete draw, shared replace-all and bounded history.
 *
 * These tests exercise the D3 write operations on the real M2-generated
 * Chinese title/list page (self-authored M2 FIR artifact) containing two
 * shared image draws, checking D2 text/glyph/cluster/font fidelity through
 * each operation, write/reopen, old ABI3 CLI evidence, failure isolation,
 * stable draw slots and bounded linear undo/redo. The multi-page replace-all
 * test uses the self-authored two-pages-shared fixture; the unsupported-draw
 * test uses the self-authored unsupported-and-nested fixture. No W3C/RFC
 * document is edited or claimed as edited here.
 */

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf.h"
#include "quirewise/pdf/pdf_edit.h"

#ifndef QW_PDF_EDIT_TEXT_FIXTURE_DIR
#  define QW_PDF_EDIT_TEXT_FIXTURE_DIR "tests/fixtures/edit"
#endif
#ifndef QW_PDF_EDIT_TEXT_LAYOUT_DIR
#  define QW_PDF_EDIT_TEXT_LAYOUT_DIR "tests/fixtures/layout"
#endif
#ifndef QW_PDF_EDIT_TEXT_VERTICAL_DIR
#  define QW_PDF_EDIT_TEXT_VERTICAL_DIR "tests/fixtures/vertical"
#endif
#ifndef QW_PDF_EDIT_TEXT_SIMPLE
#  define QW_PDF_EDIT_TEXT_SIMPLE "tests/fixtures/simple-tounicode.pdf"
#endif
#ifndef QW_PDF_EDIT_TEXT_RFC
#  define QW_PDF_EDIT_TEXT_RFC "tests/fixtures/real/pdf/rfc2616.pdf"
#endif

static int failures;

typedef struct QwTestOutput {
    QwBuffer buffer;
    QwSink sink;
} QwTestOutput;

static int output_init(QwTestOutput *output) {
    memset(output, 0, sizeof(*output));
    qw_buffer_init(&output->buffer);
    return qw_sink_memory(&output->buffer, &output->sink) == QW_STATUS_OK;
}

static void output_close(QwTestOutput *output) {
    qw_sink_close(&output->sink);
    memset(&output->sink, 0, sizeof(output->sink));
}

static void output_free(QwTestOutput *output) {
    qw_buffer_free(&output->buffer);
}

static void check(int condition, const char *format, ...) {
    if (!condition) {
        va_list args;
        failures++;
        fprintf(stderr, "pdf_edit_text_test: ");
        va_start(args, format);
        vfprintf(stderr, format, args);
        va_end(args);
        fprintf(stderr, "\n");
    }
}

static int read_file(const char *path, uint8_t **out_data, size_t *out_size) {
    FILE *file;
    long length;
    uint8_t *data;
    *out_data = NULL;
    *out_size = 0u;
    file = fopen(path, "rb");
    if (file == NULL) {
        fprintf(stderr, "pdf_edit_text_test: cannot open %s\n", path);
        return 0;
    }
    if (fseek(file, 0L, SEEK_END) != 0) {
        fclose(file);
        return 0;
    }
    length = ftell(file);
    if (length < 0 || fseek(file, 0L, SEEK_SET) != 0) {
        fclose(file);
        return 0;
    }
    data = (uint8_t *)malloc((size_t)length != 0u ? (size_t)length : 1u);
    if (data == NULL) {
        fclose(file);
        return 0;
    }
    if ((size_t)length != 0u &&
        fread(data, 1u, (size_t)length, file) != (size_t)length) {
        free(data);
        fclose(file);
        return 0;
    }
    fclose(file);
    *out_data = data;
    *out_size = (size_t)length;
    return 1;
}

static QwPdfEdit *open_editor(const uint8_t *data, size_t size,
                              QwReport *report) {
    QwPdfEdit *edit = NULL;
    if (qw_pdf_edit_open(data, size, NULL, report, &edit) != QW_STATUS_OK) {
        return NULL;
    }
    return edit;
}

static QwPdfEditTextSnapshot *get_text(QwPdfEdit *edit, size_t page_index,
                                       QwReport *report) {
    QwPdfEditTextSnapshot *snapshot = NULL;
    if (qw_pdf_edit_text_snapshot(edit, page_index, &snapshot, report) !=
        QW_STATUS_OK) {
        return NULL;
    }
    return snapshot;
}

static QwPdfDocument *raw_open(const uint8_t *data, size_t size,
                               QwArena *arena) {
    QwSource source;
    QwPdfDocument *document = NULL;
    if (qw_source_memory(data, size, &source) != QW_STATUS_OK) {
        return NULL;
    }
    if (qw_pdf_open_ex(&source, NULL, 0, NULL, 0, arena, &document, NULL) !=
        QW_STATUS_OK) {
        qw_source_close(&source);
        return NULL;
    }
    qw_source_close(&source);
    return document;
}

static QwPdfObj *raw_object(QwPdfDocument *document, long long number) {
    QwPdfObj ref;
    if (document == NULL || number <= 0) {
        return NULL;
    }
    memset(&ref, 0, sizeof(ref));
    ref.kind = QW_PDF_REF;
    ref.value.ref.number = number;
    return qw_pdf_resolve(document, &ref);
}

static int raw_stream_bytes(QwPdfDocument *document, long long number,
                            uint8_t **out_data, size_t *out_size) {
    QwPdfObj *object = raw_object(document, number);
    QwBuffer decoded;
    QwError error;
    uint8_t *copy;
    *out_data = NULL;
    *out_size = 0u;
    if (object == NULL || object->kind != QW_PDF_STREAM) {
        return 0;
    }
    qw_buffer_init(&decoded);
    qw_error_clear(&error);
    if (qw_pdf_stream_decode(document, object, &decoded, &error) !=
        QW_STATUS_OK) {
        qw_buffer_free(&decoded);
        return 0;
    }
    copy = (uint8_t *)malloc(decoded.size != 0u ? decoded.size : 1u);
    if (copy == NULL) {
        qw_buffer_free(&decoded);
        return 0;
    }
    if (decoded.size != 0u) {
        memcpy(copy, decoded.data, decoded.size);
    }
    *out_data = copy;
    *out_size = decoded.size;
    qw_buffer_free(&decoded);
    return 1;
}

typedef struct QwTestStreamCacheEntry {
    long long object;
    uint8_t *data;
    size_t size;
} QwTestStreamCacheEntry;

typedef struct QwTestStreamCache {
    QwTestStreamCacheEntry entries[64];
    size_t count;
} QwTestStreamCache;

static int cache_stream(QwPdfDocument *document, QwTestStreamCache *cache,
                        long long object, const uint8_t **out_data,
                        size_t *out_size) {
    size_t index;
    for (index = 0u; index < cache->count; index++) {
        if (cache->entries[index].object == object) {
            *out_data = cache->entries[index].data;
            *out_size = cache->entries[index].size;
            return 1;
        }
    }
    if (cache->count >= 64u) {
        return 0;
    }
    if (!raw_stream_bytes(document, object, &cache->entries[cache->count].data,
                          &cache->entries[cache->count].size)) {
        return 0;
    }
    cache->entries[cache->count].object = object;
    cache->count++;
    *out_data = cache->entries[cache->count - 1u].data;
    *out_size = cache->entries[cache->count - 1u].size;
    return 1;
}

static void cache_free(QwTestStreamCache *cache) {
    size_t index;
    for (index = 0u; index < cache->count; index++) {
        free(cache->entries[index].data);
    }
    memset(cache, 0, sizeof(*cache));
}

static int report_has_error(const QwReport *report, const char *code) {
    const QwError *error = qw_report_error(report);
    return error != NULL && error->status != QW_STATUS_OK &&
           error->code[0] != '\0' && strcmp(error->code, code) == 0 &&
           error->message[0] != '\0';
}

static int report_has_warning(const QwReport *report, const char *code) {
    size_t index;
    if (report == NULL) {
        return 0;
    }
    for (index = 0u; index < qw_report_warning_count(report); index++) {
        const QwWarning *warning = qw_report_warning(report, index);
        if (warning != NULL && warning->code != NULL &&
            strcmp(warning->code, code) == 0 && warning->message != NULL &&
            warning->message[0] != '\0') {
            return 1;
        }
    }
    return 0;
}

static int bytes_contain(const uint8_t *data, size_t size,
                         const char *needle) {
    size_t needle_size = strlen(needle);
    size_t index;
    if (needle_size == 0u || size < needle_size) {
        return 0;
    }
    for (index = 0u; index + needle_size <= size; index++) {
        if (memcmp(data + index, needle, needle_size) == 0) {
            return 1;
        }
    }
    return 0;
}

static int snapshot_has_warning(const QwPdfEditTextSnapshot *snapshot,
                                const char *code) {
    size_t count = qw_pdf_edit_text_warning_count(snapshot);
    size_t index;
    for (index = 0u; index < count; index++) {
        QwPdfEditTextWarning warning;
        if (qw_pdf_edit_text_warning(snapshot, index, &warning) ==
                QW_STATUS_OK &&
            warning.code != NULL && strcmp(warning.code, code) == 0 &&
            warning.message != NULL && warning.message[0] != '\0') {
            return 1;
        }
    }
    return 0;
}

static int is_hex_digit(uint8_t c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
           (c >= 'A' && c <= 'F');
}

static uint8_t hex_value(uint8_t c) {
    if (c >= '0' && c <= '9') return (uint8_t)(c - '0');
    if (c >= 'a' && c <= 'f') return (uint8_t)(c - 'a' + 10);
    return (uint8_t)(c - 'A' + 10);
}

/* Decode a PDF literal-string escape sequence spanning one source. The
 * layout model stores the raw bytes covering the code in `span` (backslash
 * included for escaped literals); RFC 2616 contains "\\223" octal bytes and
 * "\\(" / "\\)" escapes. Returns 1 when the slice is a complete escape
 * sequence that decodes to out[0..*out_size). */
static int decode_literal_escape(const uint8_t *raw, size_t raw_size,
                                 uint8_t *out, size_t *out_size) {
    size_t index = 0u;
    size_t used = 0u;
    int saw_escape = 0;
    while (index < raw_size) {
        uint8_t c = raw[index++];
        if (c != '\\') {
            if (used >= 4u) return 0;
            out[used++] = c;
            continue;
        }
        saw_escape = 1;
        if (index >= raw_size) {
            return 0;
        }
        c = raw[index++];
        if (c >= '0' && c <= '7') {
            unsigned value = (unsigned)(c - '0');
            unsigned digits = 1u;
            while (digits < 3u && index < raw_size &&
                   raw[index] >= '0' && raw[index] <= '7') {
                value = (value << 3) | (unsigned)(raw[index] - '0');
                digits++;
                index++;
            }
            if (used >= 4u) return 0;
            out[used++] = (uint8_t)(value & 0xFFu);
        } else if (c == '\r' || c == '\n') {
            if (c == '\r' && index < raw_size && raw[index] == '\n') {
                index++;
            }
        } else {
            uint8_t value;
            switch (c) {
                case 'n': value = '\n'; break;
                case 'r': value = '\r'; break;
                case 't': value = '\t'; break;
                case 'b': value = '\b'; break;
                case 'f': value = '\f'; break;
                case '(': value = '('; break;
                case ')': value = ')'; break;
                case '\\': value = '\\'; break;
                default: value = c; break;
            }
            if (used >= 4u) return 0;
            out[used++] = value;
        }
    }
    if (!saw_escape) {
        return 0;
    }
    *out_size = used;
    return 1;
}

static int whitespace_cp(uint32_t cp) {
    return cp == 0x20u || cp == 0x09u || cp == 0x0au || cp == 0x0du ||
           cp == 0x0cu;
}

static void append_utf8(char *out, size_t capacity, size_t *used,
                        uint32_t cp) {
    if (cp < 0x80u) {
        if (*used + 1u < capacity) out[(*used)++] = (char)cp;
    } else if (cp < 0x800u) {
        if (*used + 2u < capacity) {
            out[(*used)++] = (char)(0xC0u | (cp >> 6));
            out[(*used)++] = (char)(0x80u | (cp & 0x3Fu));
        }
    } else if (cp < 0x10000u) {
        if (*used + 3u < capacity) {
            out[(*used)++] = (char)(0xE0u | (cp >> 12));
            out[(*used)++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
            out[(*used)++] = (char)(0x80u | (cp & 0x3Fu));
        }
    } else {
        if (*used + 4u < capacity) {
            out[(*used)++] = (char)(0xF0u | (cp >> 18));
            out[(*used)++] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
            out[(*used)++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
            out[(*used)++] = (char)(0x80u | (cp & 0x3Fu));
        }
    }
}

/* Logical (reading) order text from cluster unicode; optional whitespace
 * removal. Returns 1 on success. */
static int layout_logical_text(const QwPdfLayoutSnapshot *layout, char *out,
                               size_t capacity, int skip_whitespace) {
    QwPdfLayoutInfo info;
    uint32_t index;
    size_t used = 0u;
    if (layout == NULL || out == NULL || capacity == 0u) {
        return 0;
    }
    memset(&info, 0, sizeof(info));
    info.struct_size = sizeof(info);
    if (qw_pdf_layout_snapshot_info(layout, &info) != QW_STATUS_OK) {
        return 0;
    }
    for (index = 0u; index < info.cluster_count; index++) {
        uint32_t cid = qw_pdf_layout_cluster_for_logical(layout, index);
        const QwPdfLayoutCluster *cluster =
            qw_pdf_layout_cluster(layout, cid);
        const uint32_t *unicode;
        uint32_t u;
        if (cluster == NULL) {
            return 0;
        }
        unicode = qw_pdf_layout_unicode(layout, cluster->unicode_offset,
                                        cluster->unicode_count);
        for (u = 0u; u < cluster->unicode_count; u++) {
            uint32_t cp = unicode != NULL ? unicode[u] : 0u;
            if (skip_whitespace && whitespace_cp(cp)) {
                continue;
            }
            append_utf8(out, capacity, &used, cp);
        }
    }
    out[used] = '\0';
    return 1;
}

/*
 * Full structural/source checks for one text snapshot:
 * - validate() succeeds; info counts match; Unicode pool bounds;
 * - scope source bytes equal layout content slices; source code bytes equal
 *   their raw bytes directly (literal) or their hex decoding (hex strings);
 * - source->glyph and glyph->source ranges are mutual, every range lies inside
 *   its cluster, clusters partition sources and glyphs and logical/paint orders
 *   are complete permutations;
 * - each source offset maps to a native stream and (when native_doc is given)
 *   the raw span equals the bytes at that in-stream offset of the decoded
 *   PDF-native stream. For Form scopes the mapped object is the Form stream.
 */
static int check_layout_integrity(const QwPdfEditTextSnapshot *snapshot,
                                  QwPdfDocument *native_doc,
                                  const char *label) {
    const QwPdfLayoutSnapshot *layout =
        qw_pdf_edit_text_snapshot_layout(snapshot);
    QwPdfLayoutInfo info;
    QwPdfEditTextInfo einfo;
    QwPdfLayoutInfo linfo;
    uint8_t *source_seen = NULL;
    uint8_t *glyph_seen = NULL;
    uint8_t *logical_seen = NULL;
    uint8_t *paint_seen = NULL;
    uint32_t *source_cluster = NULL;
    QwTestStreamCache cache;
    QwError validate_error;
    uint32_t i;
    int ok = 1;
    const uint32_t *pool = NULL;
    uint32_t pool_count = 0u;

    memset(&cache, 0, sizeof(cache));
    if (layout == NULL) {
        check(0, "%s: layout snapshot is NULL", label);
        return 0;
    }
    if (qw_pdf_edit_text_snapshot_info(snapshot, &einfo) != QW_STATUS_OK) {
        check(0, "%s: snapshot info failed", label);
        return 0;
    }
    if (qw_pdf_layout_snapshot_info(layout, &linfo) != QW_STATUS_OK) {
        check(0, "%s: layout info failed", label);
        return 0;
    }
    qw_error_clear(&validate_error);
    if (qw_pdf_layout_snapshot_validate(layout, &validate_error) !=
        QW_STATUS_OK) {
        check(0, "%s: layout snapshot_validate failed (%s)", label,
              validate_error.message[0] != '\0' ? validate_error.message
                                                : "no message");
        return 0;
    }
    check(linfo.scope_count == einfo.scope_count &&
              linfo.font_count == einfo.font_count &&
              linfo.source_count == einfo.source_count &&
              linfo.glyph_count == einfo.glyph_count &&
              linfo.cluster_count == einfo.cluster_count &&
              linfo.unicode_count == einfo.unicode_count,
          "%s: snapshot and layout counts agree", label);
    pool = qw_pdf_layout_unicode_pool(layout, &pool_count);
    check(pool_count == linfo.unicode_count,
          "%s: unicode pool count matches info", label);
    if (linfo.source_count == 0u) {
        return 1;
    }
    source_seen = (uint8_t *)calloc(linfo.source_count, 1u);
    glyph_seen = (uint8_t *)calloc(linfo.glyph_count, 1u);
    logical_seen = (uint8_t *)calloc(linfo.cluster_count, 1u);
    paint_seen = (uint8_t *)calloc(linfo.cluster_count, 1u);
    source_cluster = (uint32_t *)calloc(linfo.source_count,
                                         sizeof(uint32_t));
    if (source_seen == NULL || glyph_seen == NULL || logical_seen == NULL ||
        paint_seen == NULL || source_cluster == NULL) {
        check(0, "%s: allocation for integrity arrays failed", label);
        ok = 0;
    }

    /* Every source: raw span/content, code bytes, cluster permission. */
    for (i = 0u; ok && i < linfo.source_count; i++) {
        const QwPdfLayoutSourceChar *source =
            qw_pdf_layout_source(layout, i);
        const QwPdfLayoutScope *scope;
        const uint8_t *content = NULL;
        size_t content_size = 0u;
        const uint8_t *raw = NULL;
        size_t raw_size = 0u;
        QwPdfEditTextLocation location;
        QwStatus status;
        if (source == NULL || source->id != i || source->scope >= linfo.scope_count ||
            source->cluster >= linfo.cluster_count) {
            check(0, "%s: source %u has invalid ids/ranges", label, i);
            ok = 0;
            break;
        }
        scope = qw_pdf_layout_scope(layout, source->scope);
        content = qw_pdf_layout_scope_content(layout, source->scope,
                                              &content_size);
        raw = qw_pdf_layout_source_bytes(layout, i, &raw_size);
        if (scope == NULL || content == NULL ||
            source->offset > content_size ||
            source->span == 0u ||
            source->span > content_size - (size_t)source->offset ||
            raw == NULL || raw_size != source->span ||
            memcmp(raw, content + source->offset, source->span) != 0) {
            check(0, "%s: source %u raw bytes do not match its scope content "
                     "slice", label, i);
            ok = 0;
            break;
        }
        if (source->byte_length == 0u || source->byte_length > 4u) {
            check(0, "%s: source %u has invalid code byte length", label, i);
            ok = 0;
            break;
        }
        {
            int code_ok = 0;
            if (source->span == source->byte_length &&
                memcmp(raw, source->code_bytes, source->span) == 0) {
                code_ok = 1; /* literal bytes are the code bytes */
            } else {
                /* Hex strings: raw span is twice the decoded code length. */
                if (source->span == (uint32_t)source->byte_length * 2u) {
                    uint8_t decoded[4];
                    uint32_t k;
                    int all_hex = 1;
                    for (k = 0u; k < source->byte_length; k++) {
                        if (!is_hex_digit(raw[k * 2u]) ||
                            !is_hex_digit(raw[k * 2u + 1u])) {
                            all_hex = 0;
                            break;
                        }
                        decoded[k] =
                            (uint8_t)((hex_value(raw[k * 2u]) << 4) |
                                      hex_value(raw[k * 2u + 1u]));
                    }
                    if (all_hex &&
                        memcmp(decoded, source->code_bytes,
                               source->byte_length) == 0) {
                        code_ok = 1;
                    }
                }
                /* Escaped literal bytes: \ddd octal, \( \) \\, \n etc. */
                if (!code_ok) {
                    uint8_t decoded[4];
                    size_t decoded_size = 0u;
                    if (decode_literal_escape(raw, source->span, decoded,
                                              &decoded_size) &&
                        decoded_size == (size_t)source->byte_length &&
                        memcmp(decoded, source->code_bytes,
                               source->byte_length) == 0) {
                        code_ok = 1;
                    }
                }
            }
            check(code_ok,
                  "%s: source %u code_bytes match its literal/hex/escaped "
                  "source bytes (span %u, code length %u)", label, i,
                  source->span, (unsigned)source->byte_length);
        }
        status = qw_pdf_edit_text_locate(snapshot, source->scope,
                                         (size_t)source->offset, &location,
                                         NULL);
        if (status != QW_STATUS_OK || !location.is_data || location.in_separator ||
            location.at_content_end) {
            check(0, "%s: source %u offset is not mapped to a native stream "
                     "data byte", label, i);
            ok = 0;
            break;
        }
        check(location.scope_index == source->scope,
              "%s: source %u location reports the same scope", label, i);
        check(location.stream_offset <= location.stream_size &&
                  source->span <= location.stream_size - location.stream_offset,
              "%s: source %u span fits the mapped native stream", label, i);
        if (native_doc != NULL) {
            const uint8_t *stream_data = NULL;
            size_t stream_size = 0u;
            if (!cache_stream(native_doc, &cache, location.stream_object,
                              &stream_data, &stream_size) ||
                stream_size != location.stream_size ||
                location.stream_offset + source->span > stream_size ||
                memcmp(stream_data + location.stream_offset, raw,
                       source->span) != 0) {
                check(0, "%s: source %u raw bytes do not equal native stream "
                         "object %lld at offset %zu", label, i,
                      location.stream_object, location.stream_offset);
                ok = 0;
                break;
            }
        }
        source_cluster[i] = source->cluster;
    }

    /* Clusters partition sources/glyphs; logical/paint orders are bijections. */
    for (i = 0u; ok && i < linfo.cluster_count; i++) {
        const QwPdfLayoutCluster *cluster =
            qw_pdf_layout_cluster(layout, i);
        uint32_t s;
        uint32_t g;
        uint32_t order_cluster;
        if (cluster == NULL || cluster->id != i ||
            cluster->logical_index >= linfo.cluster_count ||
            cluster->paint_index >= linfo.cluster_count ||
            logical_seen[cluster->logical_index] ||
            paint_seen[cluster->paint_index] ||
            cluster->source_first > linfo.source_count ||
            cluster->source_count > linfo.source_count - cluster->source_first ||
            cluster->glyph_first > linfo.glyph_count ||
            cluster->glyph_count > linfo.glyph_count - cluster->glyph_first) {
            check(0, "%s: cluster %u has invalid ids/order/ranges", label, i);
            ok = 0;
            break;
        }
        logical_seen[cluster->logical_index] = 1u;
        paint_seen[cluster->paint_index] = 1u;
        order_cluster =
            qw_pdf_layout_cluster_for_logical(layout, cluster->logical_index);
        if (order_cluster != i ||
            qw_pdf_layout_cluster_for_paint(layout, cluster->paint_index) !=
                i) {
            check(0, "%s: cluster %u logical/paint order tables mismatch",
                  label, i);
            ok = 0;
            break;
        }
        for (s = cluster->source_first;
             ok && s < cluster->source_first + cluster->source_count; s++) {
            const QwPdfLayoutSourceChar *source =
                qw_pdf_layout_source(layout, s);
            if (source == NULL || source_seen[s] ||
                source->cluster != i) {
                check(0, "%s: source %u does not belong uniquely to cluster %u",
                      label, s, i);
                ok = 0;
                break;
            }
            source_seen[s] = 1u;
            if (source->glyph_count > 0u &&
                (source->glyph_first < cluster->glyph_first ||
                 source->glyph_count >
                     cluster->glyph_first + cluster->glyph_count -
                         source->glyph_first)) {
                check(0, "%s: source %u glyph range leaves cluster %u", label,
                      s, i);
                ok = 0;
                break;
            }
        }
        for (g = cluster->glyph_first;
             ok && g < cluster->glyph_first + cluster->glyph_count; g++) {
            const QwPdfLayoutGlyph *glyph =
                qw_pdf_layout_glyph(layout, g);
            if (glyph == NULL || glyph_seen[g] || glyph->cluster != i ||
                glyph->id != g || glyph->paint_index != g ||
                glyph->logical_index != cluster->logical_index) {
                check(0, "%s: glyph %u does not belong uniquely to cluster %u",
                      label, g, i);
                ok = 0;
                break;
            }
            glyph_seen[g] = 1u;
            if (glyph->source_count > 0u &&
                (glyph->source_first < cluster->source_first ||
                 glyph->source_count >
                     cluster->source_first + cluster->source_count -
                         glyph->source_first)) {
                check(0, "%s: glyph %u source range leaves cluster %u", label,
                      g, i);
                ok = 0;
                break;
            }
        }
    }
    if (ok) {
        for (i = 0u; i < linfo.source_count; i++) {
            check(source_seen[i] == 1u,
                  "%s: source %u is covered by exactly one cluster", label, i);
            if (source_seen[i] != 1u) ok = 0;
        }
        for (i = 0u; i < linfo.glyph_count; i++) {
            check(glyph_seen[i] == 1u,
                  "%s: glyph %u is covered by exactly one cluster", label, i);
            if (glyph_seen[i] != 1u) ok = 0;
        }
        for (i = 0u; i < linfo.cluster_count; i++) {
            check(logical_seen[i] == 1u && paint_seen[i] == 1u,
                  "%s: cluster order %u is a complete permutation", label, i);
            if (logical_seen[i] != 1u || paint_seen[i] != 1u) ok = 0;
        }
    }

    /* source -> glyph and glyph -> source mutual mapping. */
    for (i = 0u; ok && i < linfo.source_count; i++) {
        const QwPdfLayoutSourceChar *source =
            qw_pdf_layout_source(layout, i);
        uint32_t g;
        for (g = source->glyph_first; g < source->glyph_first + source->glyph_count;
             g++) {
            const QwPdfLayoutGlyph *glyph = qw_pdf_layout_glyph(layout, g);
            if (glyph == NULL || glyph->cluster != source->cluster ||
                source->id < glyph->source_first ||
                source->id >= glyph->source_first + glyph->source_count) {
                check(0, "%s: source %u -> glyph %u mapping is not mutual",
                      label, i, g);
                ok = 0;
                break;
            }
        }
    }
    for (i = 0u; ok && i < linfo.glyph_count; i++) {
        const QwPdfLayoutGlyph *glyph = qw_pdf_layout_glyph(layout, i);
        uint32_t s;
        for (s = glyph->source_first; s < glyph->source_first + glyph->source_count;
             s++) {
            const QwPdfLayoutSourceChar *source =
                qw_pdf_layout_source(layout, s);
            if (source == NULL || source->cluster != glyph->cluster ||
                glyph->id < source->glyph_first ||
                glyph->id >= source->glyph_first + source->glyph_count) {
                check(0, "%s: glyph %u -> source %u mapping is not mutual",
                      label, i, s);
                ok = 0;
                break;
            }
        }
    }

    /* Unicode ranges: every record's range is inside the snapshot pool. */
    for (i = 0u; ok && i < linfo.cluster_count; i++) {
        const QwPdfLayoutCluster *cluster =
            qw_pdf_layout_cluster(layout, i);
        if (cluster != NULL && cluster->unicode_count > 0u &&
            (cluster->unicode_offset > pool_count ||
             cluster->unicode_count > pool_count - cluster->unicode_offset ||
             qw_pdf_layout_unicode(layout, cluster->unicode_offset,
                                   cluster->unicode_count) == NULL)) {
            check(0, "%s: cluster %u unicode range is outside the pool", label,
                  i);
            ok = 0;
        }
    }
    cache_free(&cache);
    free(source_seen);
    free(glyph_seen);
    free(logical_seen);
    free(paint_seen);
    free(source_cluster);
    return ok;
}

/* Text records (scopes, fonts, sources, glyphs, clusters, unicode, raw source
 * spans) are byte-for-byte identical between two extractions. */
static int check_layout_text_records_equal(const QwPdfLayoutSnapshot *before,
                                           const QwPdfLayoutSnapshot *after,
                                           const char *label) {
    QwPdfLayoutInfo a;
    QwPdfLayoutInfo b;
    const uint32_t *ua;
    const uint32_t *ub;
    uint32_t count_a = 0u;
    uint32_t count_b = 0u;
    uint32_t i;
    int ok = 1;
    if (before == NULL || after == NULL) {
        check(0, "%s: cannot compare NULL layouts", label);
        return 0;
    }
    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    a.struct_size = sizeof(a);
    b.struct_size = sizeof(b);
    if (qw_pdf_layout_snapshot_info(before, &a) != QW_STATUS_OK ||
        qw_pdf_layout_snapshot_info(after, &b) != QW_STATUS_OK ||
        a.scope_count != b.scope_count || a.font_count != b.font_count ||
        a.source_count != b.source_count || a.glyph_count != b.glyph_count ||
        a.cluster_count != b.cluster_count || a.unicode_count != b.unicode_count) {
        check(0, "%s: layout counts changed across D1 image edit", label);
        return 0;
    }
    for (i = 0u; i < a.scope_count; i++) {
        if (memcmp(qw_pdf_layout_scope(before, i),
                   qw_pdf_layout_scope(after, i),
                   sizeof(QwPdfLayoutScope)) != 0) {
            check(0, "%s: scope %u layout record changed", label, i);
            ok = 0;
        }
    }
    for (i = 0u; i < a.font_count; i++) {
        if (memcmp(qw_pdf_layout_font(before, i),
                   qw_pdf_layout_font(after, i),
                   sizeof(QwPdfLayoutFont)) != 0) {
            check(0, "%s: font %u layout record changed", label, i);
            ok = 0;
        }
    }
    for (i = 0u; i < a.source_count; i++) {
        size_t sa = 0u, sb = 0u;
        const uint8_t *ra = qw_pdf_layout_source_bytes(before, i, &sa);
        const uint8_t *rb = qw_pdf_layout_source_bytes(after, i, &sb);
        if (memcmp(qw_pdf_layout_source(before, i),
                   qw_pdf_layout_source(after, i),
                   sizeof(QwPdfLayoutSourceChar)) != 0 ||
            sa != sb || (sa > 0u && (ra == NULL || rb == NULL ||
                                     memcmp(ra, rb, sa) != 0))) {
            check(0, "%s: source %u record/bytes changed", label, i);
            ok = 0;
        }
    }
    for (i = 0u; i < a.glyph_count; i++) {
        if (memcmp(qw_pdf_layout_glyph(before, i),
                   qw_pdf_layout_glyph(after, i),
                   sizeof(QwPdfLayoutGlyph)) != 0) {
            check(0, "%s: glyph %u record/geometry changed", label, i);
            ok = 0;
        }
    }
    for (i = 0u; i < a.cluster_count; i++) {
        if (memcmp(qw_pdf_layout_cluster(before, i),
                   qw_pdf_layout_cluster(after, i),
                   sizeof(QwPdfLayoutCluster)) != 0) {
            check(0, "%s: cluster %u record/order/geometry changed", label, i);
            ok = 0;
        }
    }
    ua = qw_pdf_layout_unicode_pool(before, &count_a);
    ub = qw_pdf_layout_unicode_pool(after, &count_b);
    if (count_a != count_b ||
        (count_a > 0u &&
         (ua == NULL || ub == NULL ||
          memcmp(ua, ub, (size_t)count_a * sizeof(uint32_t)) != 0))) {
        check(0, "%s: unicode pool changed", label);
        ok = 0;
    }
    return ok;
}

/* Font chain objects and base names stay the same objects after a D1 edit.
 * Resource dictionary object identity may legitimately change when D1 clones
 * page-local resources; that is not compared here. */
static int check_font_chain_unchanged(const QwPdfEditTextSnapshot *before,
                                      const QwPdfEditTextSnapshot *after,
                                      uint32_t font_count,
                                      const char *label) {
    uint32_t i;
    int ok = 1;
    for (i = 0u; i < font_count; i++) {
        QwPdfEditTextFontMap a;
        QwPdfEditTextFontMap b;
        memset(&a, 0, sizeof(a));
        memset(&b, 0, sizeof(b));
        if (qw_pdf_edit_text_font_map(before, i, &a) != QW_STATUS_OK ||
            qw_pdf_edit_text_font_map(after, i, &b) != QW_STATUS_OK) {
            check(0, "%s: font %u map unavailable", label, i);
            ok = 0;
            continue;
        }
        if (a.resolved != b.resolved || a.scope_index != b.scope_index ||
            a.font_dict_object != b.font_dict_object ||
            a.descendant_object != b.descendant_object ||
            a.tounicode_object != b.tounicode_object ||
            a.font_descriptor_object != b.font_descriptor_object ||
            a.font_descriptor_on_descendant !=
                b.font_descriptor_on_descendant ||
            a.font_file_object != b.font_file_object ||
            a.font_file_kind != b.font_file_kind ||
            (a.font_dict_base_font != NULL) !=
                (b.font_dict_base_font != NULL) ||
            (a.font_dict_base_font != NULL &&
             strcmp(a.font_dict_base_font, b.font_dict_base_font) != 0) ||
            (a.descendant_base_font != NULL) !=
                (b.descendant_base_font != NULL) ||
            (a.descendant_base_font != NULL &&
             strcmp(a.descendant_base_font, b.descendant_base_font) != 0) ||
            (a.font_file_key != NULL) != (b.font_file_key != NULL) ||
            (a.font_file_key != NULL &&
             strcmp(a.font_file_key, b.font_file_key) != 0) ||
            (a.font_file_reason != NULL) != (b.font_file_reason != NULL) ||
            (a.font_file_reason != NULL &&
             strcmp(a.font_file_reason, b.font_file_reason) != 0) ||
            (a.unresolved_reason != NULL) !=
                (b.unresolved_reason != NULL) ||
            (a.unresolved_reason != NULL &&
             strcmp(a.unresolved_reason, b.unresolved_reason) != 0)) {
            check(0, "%s: font %u source chain changed across D1 edit", label,
                  i);
            ok = 0;
        }
    }
    return ok;
}


/* --------------------------------------------------------------- D3 tests --- */

static const char *D3_M2_TEXT =
    "Quirewise M2 \xE4\xB8\xAD\xE6\x96\x87\xE6\xA0\x87\xE9\xA2\x98"
    "\xE2\x80\xA2\xE7\xAC\xAC\xE4\xB8\x80\xE9\xA1\xB9"
    "\xE2\x80\xA2\xE7\xAC\xAC\xE4\xBA\x8C\xE9\xA1\xB9";

static int write_editor(QwPdfEdit *edit, QwTestOutput *out, QwReport *report) {
    memset(out, 0, sizeof(*out));
    if (!output_init(out)) {
        return 0;
    }
    if (qw_pdf_edit_write(edit, &out->sink, report) != QW_STATUS_OK) {
        output_close(out);
        return 0;
    }
    output_close(out);
    return 1;
}

static int snapshot_scope_bytes(const QwPdfEditTextSnapshot *snapshot,
                                const uint8_t **out_data, size_t *out_size) {
    const QwPdfLayoutSnapshot *layout =
        qw_pdf_edit_text_snapshot_layout(snapshot);
    *out_data = NULL;
    *out_size = 0u;
    if (layout == NULL) {
        return 0;
    }
    *out_data = qw_pdf_layout_scope_content(layout, 0u, out_size);
    return *out_data != NULL;
}

static int check_m2_snapshot(const QwPdfEditTextSnapshot *snapshot,
                             const char *label) {
    QwPdfEditTextInfo info;
    const QwPdfLayoutSnapshot *layout;
    char text[512];
    int ok = 1;
    memset(&info, 0, sizeof(info));
    if (snapshot == NULL ||
        qw_pdf_edit_text_snapshot_info(snapshot, &info) != QW_STATUS_OK) {
        check(0, "%s: M2 snapshot info available", label);
        return 0;
    }
    layout = qw_pdf_edit_text_snapshot_layout(snapshot);
    if (info.status != QW_PDF_EDIT_TEXT_STATUS_OK || info.flags != 0u ||
        info.scope_count != 1u || info.font_count != 2u ||
        info.source_count != 25u || info.glyph_count != 23u ||
        info.cluster_count != 25u || info.unicode_count != 73u ||
        info.warning_count != 0u) {
        check(0, "%s: M2 snapshot counts/flags match the fixture", label);
        ok = 0;
    }
    if (layout == NULL || qw_pdf_layout_snapshot_validate(layout, NULL) !=
                              QW_STATUS_OK) {
        check(0, "%s: M2 layout snapshot validates", label);
        ok = 0;
    }
    if (!layout_logical_text(layout, text, sizeof(text), 0) ||
        strcmp(text, D3_M2_TEXT) != 0) {
        check(0, "%s: M2 logical text preserved", label);
        ok = 0;
    }
    return ok;
}

static int check_m2_text_unchanged(const QwPdfEditTextSnapshot *before,
                                   const QwPdfEditTextSnapshot *after,
                                   const char *label) {
    const QwPdfLayoutSnapshot *a = qw_pdf_edit_text_snapshot_layout(before);
    const QwPdfLayoutSnapshot *b = qw_pdf_edit_text_snapshot_layout(after);
    return check_m2_snapshot(after, label) &&
           check_layout_text_records_equal(a, b, label) &&
           check_font_chain_unchanged(before, after, 2u, label);
}

static int raw_count_image_xobjects(QwPdfDocument *document) {
    size_t count = 0u;
    size_t number;
    size_t limit = document->xref_capacity;
    if (document->max_object_seen + 1u > limit) {
        limit = document->max_object_seen + 1u;
    }
    for (number = 1u; number < limit; number++) {
        QwPdfObj ref;
        QwPdfObj *object;
        const char *subtype;
        memset(&ref, 0, sizeof(ref));
        ref.kind = QW_PDF_REF;
        ref.value.ref.number = (long long)number;
        object = qw_pdf_resolve(document, &ref);
        if (object == NULL || object->kind != QW_PDF_STREAM) {
            continue;
        }
        subtype = qw_pdf_obj_name(
            document, qw_pdf_stream_dict_get(document, object, "Subtype"));
        if (subtype != NULL && strcmp(subtype, "Image") == 0) {
            count++;
        }
    }
    return count;
}

static int raw_page_image(QwPdfDocument *document, size_t page_index,
                          const char *name, uint8_t **out_data,
                          size_t *out_size) {
    const QwPdfPage *page = qw_pdf_page(document, page_index);
    QwPdfObj *resources;
    QwPdfObj *xobjects;
    QwPdfObj *image;
    QwBuffer decoded;
    QwError error;
    uint8_t *copy;
    *out_data = NULL;
    *out_size = 0u;
    if (page == NULL) {
        return 0;
    }
    resources = qw_pdf_resolve(document, page->resources);
    xobjects = qw_pdf_dict_get(document, resources, "XObject");
    image = qw_pdf_dict_get(document, xobjects, name);
    if (image == NULL || image->kind != QW_PDF_STREAM) {
        return 0;
    }
    qw_buffer_init(&decoded);
    qw_error_clear(&error);
    if (qw_pdf_stream_decode(document, image, &decoded, &error) !=
        QW_STATUS_OK) {
        qw_buffer_free(&decoded);
        return 0;
    }
    copy = (uint8_t *)malloc(decoded.size != 0u ? decoded.size : 1u);
    if (copy == NULL) {
        qw_buffer_free(&decoded);
        return 0;
    }
    if (decoded.size != 0u) {
        memcpy(copy, decoded.data, decoded.size);
    }
    *out_data = copy;
    *out_size = decoded.size;
    qw_buffer_free(&decoded);
    return 1;
}

static uint8_t *raw_page_content_copy(QwPdfDocument *document,
                                      size_t page_index, size_t *out_size) {
    const QwPdfPage *page = qw_pdf_page(document, page_index);
    uint8_t *copy;
    *out_size = 0u;
    if (page == NULL) {
        return NULL;
    }
    copy = (uint8_t *)malloc(page->content.size != 0u ? page->content.size
                                                      : 1u);
    if (copy == NULL) {
        return NULL;
    }
    if (page->content.size != 0u) {
        memcpy(copy, page->content.data, page->content.size);
    }
    *out_size = page->content.size;
    return copy;
}

static void fill_rgba_solid(uint8_t *rgba, uint32_t width, uint32_t height,
                            uint8_t r, uint8_t g, uint8_t b) {
    size_t count = (size_t)width * (size_t)height;
    size_t i;
    for (i = 0u; i < count; i++) {
        rgba[i * 4u + 0u] = r;
        rgba[i * 4u + 1u] = g;
        rgba[i * 4u + 2u] = b;
        rgba[i * 4u + 3u] = 255u;
    }
}

static void fill_rgba_pattern(uint8_t *rgba, uint32_t width, uint32_t height) {
    uint32_t x, y;
    for (y = 0u; y < height; y++) {
        for (x = 0u; x < width; x++) {
            size_t i = (size_t)y * (size_t)width + (size_t)x;
            rgba[i * 4u + 0u] = (uint8_t)(x * 16u);
            rgba[i * 4u + 1u] = (uint8_t)(y * 16u);
            rgba[i * 4u + 2u] = (uint8_t)((x + y) * 8u);
            rgba[i * 4u + 3u] = 255u;
        }
    }
}

static void rgba_to_rgb(const uint8_t *rgba, uint32_t width, uint32_t height,
                        uint8_t *rgb) {
    size_t count = (size_t)width * (size_t)height;
    size_t i;
    for (i = 0u; i < count; i++) {
        rgb[i * 3u + 0u] = rgba[i * 4u + 0u];
        rgb[i * 3u + 1u] = rgba[i * 4u + 1u];
        rgb[i * 3u + 2u] = rgba[i * 4u + 2u];
    }
}

static int read_draw_pixels(QwPdfEdit *edit, uint64_t id,
                            const uint8_t **out_pixels, size_t *out_size,
                            const char *label) {
    QwReport *report = qw_report_create();
    int ok = qw_pdf_edit_read_pixels(edit, id, out_pixels, out_size, report) ==
                 QW_STATUS_OK &&
             !qw_report_failed(report);
    check(ok, "%s: draw pixels readable", label);
    qw_report_destroy(report);
    return ok;
}

static int check_draw_rgb(QwPdfEdit *edit, uint64_t id, const uint8_t *expected,
                          size_t expected_size, uint32_t width, uint32_t height,
                          const char *label) {
    const uint8_t *pixels = NULL;
    size_t size = 0u;
    int ok = read_draw_pixels(edit, id, &pixels, &size, label) &&
             size == expected_size && pixels != NULL &&
             memcmp(pixels, expected, expected_size) == 0;
    check(ok, "%s: draw pixels are %ux%u and match expected RGB bytes (%zu)",
          label, width, height, expected_size);
    return ok;
}

static int raw_buffer_open(const QwTestOutput *out, QwArena **out_arena,
                           QwPdfDocument **out_doc, const char *label) {
    *out_arena = qw_arena_create(131072);
    *out_doc = *out_arena != NULL
                   ? raw_open(out->buffer.data, out->buffer.size, *out_arena)
                   : NULL;
    check(*out_doc != NULL, "%s: raw parser opens output", label);
    return *out_doc != NULL;
}

static void close_raw_buffer(QwArena *arena, QwPdfDocument *doc) {
    if (doc != NULL) {
        qw_pdf_close(doc);
    }
    if (arena != NULL) {
        qw_arena_destroy(arena);
    }
}

/* Replace one M2 image draw with a caller-owned RGBA8 pattern. */
static void test_replace_single_draw(void) {
    const char *label = "d3-replace-one";
    uint8_t *input = NULL;
    size_t input_size = 0u;
    QwArena *orig_arena = NULL;
    QwPdfDocument *orig_doc = NULL;
    QwReport *report;
    QwPdfEdit *edit;
    QwPdfEditDraw before_draws[2];
    QwPdfEditDraw draw;
    QwPdfEditTextSnapshot *before = NULL;
    QwPdfEditTextSnapshot *after = NULL;
    QwPdfEditChange change;
    QwPdfEditHistoryInfo history;
    uint8_t rgba[16 * 16 * 4];
    uint8_t rgb[16 * 16 * 3];
    const uint8_t *old_content = NULL;
    size_t old_size = 0u;
    const uint8_t *new_content = NULL;
    size_t new_size = 0u;
    uint8_t *expected = NULL;
    size_t token_size;
    QwTestOutput output;
    QwTestOutput baseline;
    int have_output = 0;
    int have_baseline = 0;

    memset(&output, 0, sizeof(output));
    memset(&baseline, 0, sizeof(baseline));
    check(read_file(QW_PDF_EDIT_TEXT_FIXTURE_DIR "/m2-chinese-list.pdf",
                    &input, &input_size),
          "%s: read M2 fixture", label);
    if (input == NULL) return;
    orig_arena = qw_arena_create(65536);
    orig_doc = raw_open(input, input_size, orig_arena);
    check(orig_doc != NULL, "%s: raw parser opens original", label);
    report = qw_report_create();
    edit = open_editor(input, input_size, report);
    check(edit != NULL && !qw_report_failed(report),
          "%s: editor opens M2", label);
    qw_report_destroy(report);
    if (edit == NULL) {
        free(input);
        close_raw_buffer(orig_arena, orig_doc);
        return;
    }
    check(qw_pdf_edit_draw_count(edit) == 2u &&
              qw_pdf_edit_page_draw_count(edit, 0u) == 2u,
          "%s: M2 has two image draws beside text", label);
    check(qw_pdf_edit_draw_at(edit, 0u, &before_draws[0]) == QW_STATUS_OK &&
              qw_pdf_edit_draw_at(edit, 1u, &before_draws[1]) == QW_STATUS_OK,
          "%s: read baseline draws", label);
    check(before_draws[0].image_object > 0 &&
              before_draws[0].image_object == before_draws[1].image_object &&
              before_draws[0].shared_draw_count == 2u &&
              before_draws[0].shared_page_count == 1u &&
              before_draws[0].resource_name != NULL &&
              strcmp(before_draws[0].resource_name, "Im1") == 0,
          "%s: two baseline draws share one /Im1 image object", label);

    report = qw_report_create();
    before = get_text(edit, 0u, report);
    check(before != NULL && check_m2_snapshot(before, label) &&
              check_layout_integrity(before, orig_doc, label),
          "%s: baseline M2 D2 snapshot/mapping integrity", label);
    qw_report_destroy(report);
    if (before == NULL) {
        free(input);
        close_raw_buffer(orig_arena, orig_doc);
        qw_pdf_edit_close(edit);
        return;
    }
    check(snapshot_scope_bytes(before, &old_content, &old_size) &&
              old_size == 388u,
          "%s: baseline decoded content has 388 bytes", label);
    if (old_content != NULL) {
        expected = (uint8_t *)malloc(old_size);
        check(expected != NULL &&
                  memcpy(expected, old_content, old_size) != NULL,
              "%s: retain baseline content copy", label);
    }
    report = qw_report_create();
    have_baseline = write_editor(edit, &baseline, report);
    check(have_baseline && !qw_report_failed(report) &&
              baseline.buffer.size > 0u,
          "%s: baseline write succeeds", label);
    qw_report_destroy(report);

    memset(&history, 0, sizeof(history));
    check(qw_pdf_edit_history_info(edit, &history) == QW_STATUS_OK &&
              history.revision == 0u && history.next_revision == 1u &&
              history.undo_depth == 0u && history.redo_depth == 0u &&
              history.state_count == 1u &&
              history.history_limit == QW_PDF_EDIT_HISTORY_DEFAULT_LIMIT &&
              !qw_pdf_edit_can_undo(edit) && !qw_pdf_edit_can_redo(edit),
          "%s: initial revision 0 has empty bounded history", label);
    report = qw_report_create();
    check(qw_pdf_edit_undo(edit, report) == QW_STATUS_ERR_EMPTY &&
              report_has_error(report, "pdf/edit_history_empty"),
          "%s: undo at initial revision reports stable empty-history error",
          label);
    qw_report_destroy(report);
    report = qw_report_create();
    check(qw_pdf_edit_redo(edit, report) == QW_STATUS_ERR_EMPTY &&
              report_has_error(report, "pdf/edit_history_empty"),
          "%s: redo at initial revision reports stable empty-history error",
          label);
    qw_report_destroy(report);

    fill_rgba_pattern(rgba, 16u, 16u);
    rgba_to_rgb(rgba, 16u, 16u, rgb);
    {
        QwPdfEditRgba8 block;
        memset(&block, 0, sizeof(block));
        block.width = 16u;
        block.height = 16u;
        block.pixels = rgba;
        block.size = sizeof(rgba);
        report = qw_report_create();
        memset(&change, 0, sizeof(change));
        check(qw_pdf_edit_replace_draw_rgba8(edit, before_draws[1].instance_id,
                                              &block, &change, report) ==
                  QW_STATUS_OK && !qw_report_failed(report),
              "%s: replace one M2 draw with opaque RGBA8 succeeds", label);
        qw_report_destroy(report);
    }
    check(change.instance_id == before_draws[1].instance_id &&
              change.new_image_object > 0 &&
              change.new_page_object > 0 && change.new_content_object > 0 &&
              change.new_resources_object > 0 &&
              change.new_xobject_dict_object > 0 &&
              change.new_contents_object == change.new_content_object &&
              change.content_offset == before_draws[1].content_offset &&
              strlen(change.new_resource_name) ==
                  strlen(before_draws[1].resource_name) &&
              strcmp(change.new_resource_name, before_draws[1].resource_name) !=
                  0,
          "%s: replace reports fresh same-length COW objects", label);
    check(qw_pdf_edit_history_info(edit, &history) == QW_STATUS_OK &&
              history.revision == 1u && history.next_revision == 2u &&
              history.undo_depth == 1u && history.redo_depth == 0u &&
              history.state_count == 2u && qw_pdf_edit_can_undo(edit) &&
              !qw_pdf_edit_can_redo(edit),
          "%s: successful replace adds revision 1 and one undo step", label);

    check(qw_pdf_edit_draw_count(edit) == 2u &&
              qw_pdf_edit_find_draw(edit, before_draws[0].instance_id, &draw) ==
                  QW_STATUS_OK &&
              draw.image_object == before_draws[0].image_object &&
              strcmp(draw.resource_name, before_draws[0].resource_name) == 0 &&
              draw.shared_draw_count == 1u,
          "%s: unselected draw keeps its image object/name/id", label);
    check(qw_pdf_edit_find_draw(edit, before_draws[1].instance_id, &draw) ==
                  QW_STATUS_OK &&
              draw.image_object == change.new_image_object &&
              draw.resource_name != NULL &&
              strcmp(draw.resource_name, change.new_resource_name) == 0 &&
              strcmp(draw.resource_name, before_draws[1].resource_name) != 0 &&
              draw.draw_index == before_draws[1].draw_index &&
              draw.shared_draw_count == 1u && draw.components == 3 &&
              draw.width == 16u && draw.height == 16u,
          "%s: selected draw is rebound to the new RGB image, id unchanged",
          label);
    {
        uint8_t old_red[16 * 16 * 3];
        size_t i;
        for (i = 0u; i < 16u * 16u; i++) {
            old_red[i * 3u + 0u] = 255u;
            old_red[i * 3u + 1u] = 0u;
            old_red[i * 3u + 2u] = 0u;
        }
        check_draw_rgb(edit, before_draws[0].instance_id, old_red,
                       sizeof(old_red), 16u, 16u, label);
        check_draw_rgb(edit, before_draws[1].instance_id, rgb, sizeof(rgb),
                       16u, 16u, label);
    }
    report = qw_report_create();
    after = get_text(edit, 416u, report); /* deliberately wrong page: fails */
    check(after == NULL && report_has_error(report, "pdf/edit_page_out_of_range"),
          "%s: bad page snapshot still fails cleanly after edit", label);
    qw_report_destroy(report);
    report = qw_report_create();
    after = get_text(edit, 0u, report);
    check(after != NULL && !qw_report_failed(report) &&
              check_m2_text_unchanged(before, after, label) &&
              check_layout_integrity(after, NULL, label),
          "%s: replace preserves all D2 text/glyph/cluster/font records", label);
    qw_report_destroy(report);
    check(snapshot_scope_bytes(after, &new_content, &new_size) &&
              new_size == old_size && old_content != NULL &&
              expected != NULL,
          "%s: edited content keeps the same decoded length", label);
    if (new_content != NULL && old_content != NULL && expected != NULL &&
        new_size == old_size) {
        token_size = strlen(before_draws[1].resource_name) + 1u;
        check(before_draws[1].content_offset + token_size <= old_size &&
                  memcmp(old_content + before_draws[1].content_offset, "/", 1u) ==
                      0 &&
                  memcmp(old_content + before_draws[1].content_offset + 1u,
                         before_draws[1].resource_name,
                         strlen(before_draws[1].resource_name)) == 0,
              "%s: baseline offset points at the /Im1 token", label);
        memcpy(expected, old_content, old_size);
        expected[change.content_offset] = '/';
        memcpy(expected + change.content_offset + 1u,
               change.new_resource_name, strlen(change.new_resource_name));
        check(memcmp(new_content, expected, new_size) == 0,
              "%s: content changes ONLY at the target image token", label);
        check(memcmp(new_content, old_content,
                     (size_t)before_draws[1].content_offset) == 0 &&
                  memcmp(new_content + change.content_offset + token_size,
                         old_content + change.content_offset + token_size,
                         old_size - change.content_offset - token_size) == 0,
              "%s: all text operators/strings/font selections/coordinates are "
              "byte-identical around the image token", label);
        check(bytes_contain(new_content, new_size,
                            "BT /F9 20.00 Tf 72.00 770.00 Td ") &&
                  bytes_contain(new_content, new_size,
                                "<00010002000300040005") &&
                  bytes_contain(new_content, new_size,
                                "BT /F8 11.00 Tf 72.00 720.00 Td ") &&
                  memcmp(old_content, new_content,
                         (size_t)before_draws[1].content_offset) == 0,
              "%s: M2 title/list text instruction bytes remain intact", label);
    }
    check(qw_pdf_layout_snapshot_validate(
              qw_pdf_edit_text_snapshot_layout(before), NULL) == QW_STATUS_OK &&
              snapshot_scope_bytes(before, &old_content, &old_size) &&
              old_size == 388u,
          "%s: pre-edit snapshot stays valid/unchanged after replacement",
          label);

    check(have_baseline, "%s: baseline output captured before editing", label);
    report = qw_report_create();
    have_output = write_editor(edit, &output, report);
    check(have_output && !qw_report_failed(report) &&
              output.buffer.size > 0u,
          "%s: replaced document writes", label);
    qw_report_destroy(report);
    if (have_output) {
        QwArena *out_arena = NULL;
        QwPdfDocument *out_doc = NULL;
        if (raw_buffer_open(&output, &out_arena, &out_doc, label)) {
            uint8_t *old_image = NULL;
            uint8_t *new_image = NULL;
            size_t old_image_size = 0u;
            size_t new_image_size = 0u;
            check(raw_count_image_xobjects(out_doc) == 2u,
                  "%s: output keeps old image + one new image object", label);
            check(raw_page_image(out_doc, 0u, "Im1", &old_image,
                                 &old_image_size) &&
                      old_image_size == 768u && old_image != NULL &&
                      old_image[0] == 255u && old_image[1] == 0u &&
                      old_image[2] == 0u,
                  "%s: old image resource remains red in written PDF", label);
            check(raw_page_image(out_doc, 0u, change.new_resource_name,
                                 &new_image, &new_image_size) &&
                      new_image_size == sizeof(rgb) && new_image != NULL &&
                      memcmp(new_image, rgb, sizeof(rgb)) == 0,
                  "%s: written new resource holds the exact RGB pattern",
                  label);
            free(old_image);
            free(new_image);
            close_raw_buffer(out_arena, out_doc);
        }
    }
    {
        QwReport *rr = qw_report_create();
        QwPdfEdit *reopened = open_editor(output.buffer.data,
                                           output.buffer.size, rr);
        check(reopened != NULL && !qw_report_failed(rr),
              "%s: written replace output reopens", label);
        qw_report_destroy(rr);
        if (reopened != NULL) {
            QwPdfEditTextSnapshot *rsnap = NULL;
            QwReport *sr = qw_report_create();
            QwPdfEditDraw rd0;
            QwPdfEditDraw rd;
            QwPdfEditHistoryInfo rh;
            rsnap = get_text(reopened, 0u, sr);
            check(rsnap != NULL && check_m2_snapshot(rsnap, label) &&
                      check_layout_text_records_equal(
                          qw_pdf_edit_text_snapshot_layout(before),
                          qw_pdf_edit_text_snapshot_layout(rsnap), label),
                  "%s: reopened D2 text records match baseline", label);
            qw_report_destroy(sr);
            check(qw_pdf_edit_draw_count(reopened) == 2u &&
                      qw_pdf_edit_draw_at(reopened, 0u, &rd0) ==
                          QW_STATUS_OK &&
                      rd0.resource_name != NULL &&
                      strcmp(rd0.resource_name, "Im1") == 0,
                  "%s: reopened first draw still uses old image", label);
            check(qw_pdf_edit_draw_at(reopened, 1u, &rd) == QW_STATUS_OK &&
                      rd.image_object != rd0.image_object &&
                      rd.resource_name != NULL &&
                      strcmp(rd.resource_name, change.new_resource_name) == 0,
                  "%s: reopened second draw uses the new image", label);
            check_draw_rgb(reopened, rd.instance_id, rgb, sizeof(rgb), 16u,
                           16u, label);
            check(qw_pdf_edit_history_info(reopened, &rh) == QW_STATUS_OK &&
                      rh.revision == 0u && rh.undo_depth == 0u &&
                      rh.redo_depth == 0u && !qw_pdf_edit_can_undo(reopened) &&
                      !qw_pdf_edit_can_redo(reopened),
                  "%s: history is session-only and restarts at revision 0 on "
                  "reopen (documented persistence gap)", label);
            {
                const uint8_t *rc = NULL;
                size_t rs = 0u;
                check(snapshot_scope_bytes(rsnap, &rc, &rs) && rc != NULL &&
                          expected != NULL && rs == old_size &&
                          memcmp(rc, expected, rs) == 0,
                      "%s: reopened decoded content equals expected token-only "
                      "edit", label);
            }
            qw_pdf_edit_text_snapshot_release(rsnap);
            qw_pdf_edit_close(reopened);
        }
    }
    (void)label;
    free(input);
    free(expected);
    if (have_output) qw_buffer_free(&output.buffer);
    if (have_baseline) qw_buffer_free(&baseline.buffer);
    qw_pdf_edit_text_snapshot_release(before);
    qw_pdf_edit_text_snapshot_release(after);
    qw_pdf_edit_close(edit);
    close_raw_buffer(orig_arena, orig_doc);
}

/* Delete one of the two shared-image draws; the sibling and all text stay. */
static void test_delete_draw(void) {
    const char *label = "d3-delete-one";
    uint8_t *input = NULL;
    size_t input_size = 0u;
    QwArena *orig_arena = NULL;
    QwPdfDocument *orig_doc = NULL;
    QwReport *report;
    QwPdfEdit *edit;
    QwPdfEditDraw before_draws[2];
    QwPdfEditDraw draw;
    QwPdfEditTextSnapshot *before = NULL;
    QwPdfEditTextSnapshot *after = NULL;
    QwPdfEditChange change;
    QwPdfEditHistoryInfo history;
    const uint8_t *old_content = NULL;
    size_t old_size = 0u;
    const uint8_t *new_content = NULL;
    size_t new_size = 0u;
    uint8_t *expected = NULL;
    QwTestOutput output;
    int have_output = 0;

    memset(&output, 0, sizeof(output));
    check(read_file(QW_PDF_EDIT_TEXT_FIXTURE_DIR "/m2-chinese-list.pdf",
                    &input, &input_size),
          "%s: read M2 fixture", label);
    if (input == NULL) return;
    orig_arena = qw_arena_create(65536);
    orig_doc = raw_open(input, input_size, orig_arena);
    report = qw_report_create();
    edit = open_editor(input, input_size, report);
    check(edit != NULL && !qw_report_failed(report),
          "%s: editor opens M2", label);
    qw_report_destroy(report);
    if (edit == NULL) {
        free(input);
        close_raw_buffer(orig_arena, orig_doc);
        return;
    }
    check(qw_pdf_edit_draw_at(edit, 0u, &before_draws[0]) == QW_STATUS_OK &&
              qw_pdf_edit_draw_at(edit, 1u, &before_draws[1]) == QW_STATUS_OK,
          "%s: read baseline draws", label);
    report = qw_report_create();
    before = get_text(edit, 0u, report);
    check(before != NULL && check_m2_snapshot(before, label) &&
              check_layout_integrity(before, orig_doc, label),
          "%s: baseline M2 snapshot/integrity", label);
    qw_report_destroy(report);
    if (before == NULL) {
        free(input);
        close_raw_buffer(orig_arena, orig_doc);
        qw_pdf_edit_close(edit);
        return;
    }
    check(snapshot_scope_bytes(before, &old_content, &old_size) &&
              old_content != NULL && old_size == 388u,
          "%s: baseline content available", label);
    expected = (uint8_t *)malloc(old_size);
    check(expected != NULL && memcpy(expected, old_content, old_size) != NULL,
          "%s: copy baseline content", label);

    memset(&change, 0, sizeof(change));
    report = qw_report_create();
    check(qw_pdf_edit_delete_draw(edit, before_draws[0].instance_id, &change,
                                  report) == QW_STATUS_OK &&
              !qw_report_failed(report),
          "%s: delete first shared-image draw succeeds", label);
    qw_report_destroy(report);
    check(change.instance_id == before_draws[0].instance_id &&
              change.new_image_object == 0 && change.new_resource_name[0] == '\0' &&
              change.new_page_object > 0 && change.new_content_object > 0 &&
              change.new_resources_object > 0 &&
              change.new_xobject_dict_object > 0 &&
              change.new_contents_object == change.new_content_object &&
              change.content_offset == before_draws[0].content_offset,
          "%s: delete reports cloned page/resources/content without a new image",
          label);
    check(qw_pdf_edit_history_info(edit, &history) == QW_STATUS_OK &&
              history.revision == 1u && history.next_revision == 2u &&
              history.undo_depth == 1u && history.redo_depth == 0u &&
              qw_pdf_edit_can_undo(edit) && !qw_pdf_edit_can_redo(edit),
          "%s: delete adds one revision", label);
    check(qw_pdf_edit_draw_count(edit) == 1u &&
              qw_pdf_edit_page_draw_count(edit, 0u) == 1u &&
              qw_pdf_edit_draw_at(edit, 0u, &draw) == QW_STATUS_OK &&
              draw.instance_id == before_draws[1].instance_id &&
              draw.draw_index == before_draws[1].draw_index &&
              draw.image_object == before_draws[1].image_object &&
              draw.resource_name != NULL &&
              strcmp(draw.resource_name, "Im1") == 0 &&
              draw.shared_draw_count == 1u && draw.shared_page_count == 1u,
          "%s: surviving shared sibling keeps id/slot/image/name; deleted slot "
          "is absent", label);
    check(qw_pdf_edit_find_draw(edit, before_draws[0].instance_id, &draw) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "%s: deleted id is not found in enumeration", label);
    {
        uint8_t red[16 * 16 * 3];
        size_t i;
        for (i = 0u; i < 16u * 16u; i++) {
            red[i * 3u + 0u] = 255u;
            red[i * 3u + 1u] = 0u;
            red[i * 3u + 2u] = 0u;
        }
        check_draw_rgb(edit, before_draws[1].instance_id, red, sizeof(red), 16u,
                       16u, label);
    }
    report = qw_report_create();
    after = get_text(edit, 0u, report);
    check(after != NULL && !qw_report_failed(report) &&
              check_m2_text_unchanged(before, after, label) &&
              check_layout_integrity(after, NULL, label),
          "%s: delete preserves all D2 text/glyph/cluster/font records", label);
    qw_report_destroy(report);
    check(snapshot_scope_bytes(after, &new_content, &new_size) &&
              new_content != NULL && new_size == old_size,
          "%s: delete keeps the decoded content length", label);
    if (new_content != NULL && expected != NULL) {
        size_t erase_start = before_draws[0].content_offset;
        size_t erase_end = before_draws[0].operator_offset + 2u;
        size_t i;
        memcpy(expected, old_content, old_size);
        for (i = erase_start; i < erase_end; i++) {
            expected[i] = 0x20u;
        }
        check(memcmp(new_content, expected, new_size) == 0,
              "%s: only the target /Im1 Do region is equal-length spaces", label);
        check(memcmp(new_content, old_content, erase_start) == 0 &&
                  memcmp(new_content + erase_end, old_content + erase_end,
                         old_size - erase_end) == 0,
              "%s: text/graphics bytes before and after the neutralized target "
              "are byte-identical", label);
        check(bytes_contain(new_content, new_size, "/Im1 Do") &&
                  bytes_contain(new_content, new_size,
                                "<00010002000300040005") &&
                  bytes_contain(new_content, new_size,
                                "BT /F9 20.00 Tf 72.00 770.00 Td "),
              "%s: sibling /Im1 Do and text instructions survive", label);
    }
    check(qw_pdf_layout_snapshot_validate(
              qw_pdf_edit_text_snapshot_layout(before), NULL) == QW_STATUS_OK,
          "%s: pre-delete snapshot stays valid/readable", label);

    report = qw_report_create();
    have_output = write_editor(edit, &output, report);
    check(have_output && !qw_report_failed(report) &&
              output.buffer.size > 0u,
          "%s: deleted document writes", label);
    qw_report_destroy(report);
    if (have_output) {
        QwArena *out_arena = NULL;
        QwPdfDocument *out_doc = NULL;
        if (raw_buffer_open(&output, &out_arena, &out_doc, label)) {
            uint8_t *old_image = NULL;
            uint8_t *content = NULL;
            size_t old_image_size = 0u;
            size_t content_size = 0u;
            check(raw_count_image_xobjects(out_doc) == 1u,
                  "%s: written delete output keeps only the old shared image "
                  "object", label);
            check(raw_page_image(out_doc, 0u, "Im1", &old_image,
                                 &old_image_size) &&
                      old_image_size == 768u && old_image != NULL &&
                      old_image[0] == 255u && old_image[1] == 0u &&
                      old_image[2] == 0u,
                  "%s: surviving draw's image is still red", label);
            free(old_image);
            content = raw_page_content_copy(out_doc, 0u, &content_size);
            check(content != NULL && content_size == old_size &&
                      expected != NULL &&
                      memcmp(content, expected, content_size) == 0,
                  "%s: written content stream has only the neutralized target",
                  label);
            free(content);
            close_raw_buffer(out_arena, out_doc);
        }
    }
    {
        QwReport *rr = qw_report_create();
        QwPdfEdit *reopened = open_editor(output.buffer.data,
                                           output.buffer.size, rr);
        check(reopened != NULL && !qw_report_failed(rr),
              "%s: written delete output reopens", label);
        qw_report_destroy(rr);
        if (reopened != NULL) {
            QwPdfEditDraw rd;
            QwPdfEditTextSnapshot *rsnap = NULL;
            QwReport *sr = qw_report_create();
            check(qw_pdf_edit_draw_count(reopened) == 1u &&
                      qw_pdf_edit_page_draw_count(reopened, 0u) == 1u &&
                      qw_pdf_edit_draw_at(reopened, 0u, &rd) ==
                          QW_STATUS_OK &&
                      rd.resource_name != NULL &&
                      strcmp(rd.resource_name, "Im1") == 0 &&
                      rd.shared_draw_count == 1u,
                  "%s: reopened enumeration has only the surviving sibling",
                  label);
            rsnap = get_text(reopened, 0u, sr);
            check(rsnap != NULL && check_m2_snapshot(rsnap, label) &&
                      check_layout_text_records_equal(
                          qw_pdf_edit_text_snapshot_layout(before),
                          qw_pdf_edit_text_snapshot_layout(rsnap), label),
                  "%s: reopened D2 text records equal baseline", label);
            qw_report_destroy(sr);
            qw_pdf_edit_text_snapshot_release(rsnap);
            qw_pdf_edit_close(reopened);
        }
    }
    if (have_output) {
        qw_buffer_free(&output.buffer);
    }
    free(input);
    free(expected);
    qw_pdf_edit_text_snapshot_release(before);
    qw_pdf_edit_text_snapshot_release(after);
    qw_pdf_edit_close(edit);
    close_raw_buffer(orig_arena, orig_doc);
}

/* Replace ALL M2 references to the shared image with one new shared image. */
static void test_replace_all_shared(void) {
    const char *label = "d3-replace-all";
    uint8_t *input = NULL;
    size_t input_size = 0u;
    QwArena *orig_arena = NULL;
    QwPdfDocument *orig_doc = NULL;
    QwReport *report;
    QwPdfEdit *edit;
    QwPdfEditDraw before_draws[2];
    QwPdfEditDraw draw;
    QwPdfEditTextSnapshot *before = NULL;
    QwPdfEditTextSnapshot *after = NULL;
    QwPdfEditReplaceAllInfo info;
    QwPdfEditHistoryInfo history;
    uint8_t rgba[16 * 16 * 4];
    uint8_t rgb[16 * 16 * 3];
    const uint8_t *old_content = NULL;
    size_t old_size = 0u;
    const uint8_t *new_content = NULL;
    size_t new_size = 0u;
    uint8_t *expected = NULL;
    QwTestOutput output;
    int have_output = 0;

    memset(&output, 0, sizeof(output));
    check(read_file(QW_PDF_EDIT_TEXT_FIXTURE_DIR "/m2-chinese-list.pdf",
                    &input, &input_size),
          "%s: read M2 fixture", label);
    if (input == NULL) return;
    orig_arena = qw_arena_create(65536);
    orig_doc = raw_open(input, input_size, orig_arena);
    report = qw_report_create();
    edit = open_editor(input, input_size, report);
    check(edit != NULL && !qw_report_failed(report),
          "%s: editor opens M2", label);
    qw_report_destroy(report);
    if (edit == NULL) {
        free(input);
        close_raw_buffer(orig_arena, orig_doc);
        return;
    }
    check(qw_pdf_edit_draw_at(edit, 0u, &before_draws[0]) == QW_STATUS_OK &&
              qw_pdf_edit_draw_at(edit, 1u, &before_draws[1]) == QW_STATUS_OK &&
              before_draws[0].image_object == before_draws[1].image_object &&
              before_draws[0].shared_draw_count == 2u,
          "%s: both M2 draws share one baseline image", label);
    report = qw_report_create();
    before = get_text(edit, 0u, report);
    check(before != NULL && check_m2_snapshot(before, label) &&
              check_layout_integrity(before, orig_doc, label),
          "%s: baseline M2 snapshot/integrity", label);
    qw_report_destroy(report);
    if (before == NULL) {
        free(input);
        close_raw_buffer(orig_arena, orig_doc);
        qw_pdf_edit_close(edit);
        return;
    }
    check(snapshot_scope_bytes(before, &old_content, &old_size) &&
              old_content != NULL && old_size == 388u,
          "%s: baseline content available", label);
    expected = (uint8_t *)malloc(old_size);
    check(expected != NULL && memcpy(expected, old_content, old_size) != NULL,
          "%s: copy baseline content", label);

    fill_rgba_pattern(rgba, 16u, 16u);
    rgba_to_rgb(rgba, 16u, 16u, rgb);
    {
        QwPdfEditRgba8 block;
        memset(&block, 0, sizeof(block));
        block.width = 16u;
        block.height = 16u;
        block.pixels = rgba;
        block.size = sizeof(rgba);
        memset(&info, 0, sizeof(info));
        report = qw_report_create();
        check(qw_pdf_edit_replace_all_rgba8(edit, before_draws[0].instance_id,
                                             &block, &info, report) ==
                  QW_STATUS_OK && !qw_report_failed(report),
              "%s: replace-all with opaque RGBA8 succeeds", label);
        qw_report_destroy(report);
    }
    check(info.instance_id == before_draws[0].instance_id &&
              info.old_image_object == before_draws[0].image_object &&
              info.new_image_object > 0 &&
              info.new_image_object != info.old_image_object &&
              info.affected_draw_count == 2u &&
              info.affected_page_count == 1u && info.revision == 1u,
          "%s: replace-all reports one shared new image for 2 draws/1 page",
          label);
    check(qw_pdf_edit_history_info(edit, &history) == QW_STATUS_OK &&
              history.revision == 1u && history.next_revision == 2u &&
              history.undo_depth == 1u && history.redo_depth == 0u,
          "%s: replace-all is exactly one history revision", label);
    check(qw_pdf_edit_draw_count(edit) == 2u &&
              qw_pdf_edit_find_draw(edit, before_draws[0].instance_id, &draw) ==
                  QW_STATUS_OK &&
              qw_pdf_edit_find_draw(edit, before_draws[1].instance_id, &draw) ==
                  QW_STATUS_OK,
          "%s: both draw ids survive replace-all", label);
    {
        QwPdfEditDraw a;
        QwPdfEditDraw b;
        check(qw_pdf_edit_find_draw(edit, before_draws[0].instance_id, &a) ==
                      QW_STATUS_OK &&
                  qw_pdf_edit_find_draw(edit, before_draws[1].instance_id,
                                        &b) == QW_STATUS_OK,
              "%s: read both rebound draws", label);
        check(a.image_object == info.new_image_object &&
                  b.image_object == info.new_image_object &&
                  a.image_object == b.image_object &&
                  a.resource_name != NULL && b.resource_name != NULL &&
                  strcmp(a.resource_name, b.resource_name) == 0 &&
                  strcmp(a.resource_name, "Im1") != 0 &&
                  strlen(a.resource_name) == 3u &&
                  a.draw_index == before_draws[0].draw_index &&
                  b.draw_index == before_draws[1].draw_index &&
                  a.shared_draw_count == 2u &&
                  b.shared_draw_count == 2u &&
                  a.shared_page_count == 1u && b.shared_page_count == 1u &&
                  a.components == 3 && b.components == 3,
              "%s: all affected draws share ONE new image object and fresh "
              "same-length resource name", label);
        check_draw_rgb(edit, a.instance_id, rgb, sizeof(rgb), 16u, 16u, label);
        check_draw_rgb(edit, b.instance_id, rgb, sizeof(rgb), 16u, 16u, label);
    }
    report = qw_report_create();
    after = get_text(edit, 0u, report);
    check(after != NULL && !qw_report_failed(report) &&
              check_m2_text_unchanged(before, after, label) &&
              check_layout_integrity(after, NULL, label),
          "%s: replace-all preserves all D2 text/glyph/cluster/font records",
          label);
    qw_report_destroy(report);
    check(snapshot_scope_bytes(after, &new_content, &new_size) &&
              new_content != NULL && expected != NULL && new_size == old_size,
          "%s: replace-all keeps decoded content length", label);
    if (new_content != NULL && expected != NULL) {
        QwPdfEditDraw after_draws[2];
        size_t i;
        check(qw_pdf_edit_draw_at(edit, 0u, &after_draws[0]) ==
                      QW_STATUS_OK &&
                  qw_pdf_edit_draw_at(edit, 1u, &after_draws[1]) ==
                      QW_STATUS_OK,
              "%s: read rebound draw records for content expectation", label);
        memcpy(expected, old_content, old_size);
        for (i = 0u; i < 2u; i++) {
            size_t old_token = strlen(before_draws[i].resource_name) + 1u;
            check(after_draws[i].content_offset ==
                      before_draws[i].content_offset &&
                      strlen(after_draws[i].resource_name) + 1u == old_token,
                  "%s: affected draw %zu token stays same length/offset", label,
                  i);
            expected[after_draws[i].content_offset] = '/';
            memcpy(expected + after_draws[i].content_offset + 1u,
                   after_draws[i].resource_name,
                   strlen(after_draws[i].resource_name));
        }
        check(memcmp(new_content, expected, new_size) == 0,
              "%s: both image tokens changed to the shared fresh name; no other "
              "byte changed", label);
        check(bytes_contain(new_content, new_size,
                            "BT /F9 20.00 Tf 72.00 770.00 Td ") &&
                  bytes_contain(new_content, new_size,
                                "<00010002000300040005") &&
                  bytes_contain(new_content, new_size,
                                "BT /F8 11.00 Tf 72.00 720.00 Td "),
              "%s: text instruction bytes unchanged by replace-all", label);
    }
    check(qw_pdf_layout_snapshot_validate(
              qw_pdf_edit_text_snapshot_layout(before), NULL) == QW_STATUS_OK,
          "%s: baseline snapshot remains valid after replace-all", label);

    report = qw_report_create();
    have_output = write_editor(edit, &output, report);
    check(have_output && !qw_report_failed(report) &&
              output.buffer.size > 0u,
          "%s: replace-all document writes", label);
    qw_report_destroy(report);
    if (have_output) {
        QwArena *out_arena = NULL;
        QwPdfDocument *out_doc = NULL;
        if (raw_buffer_open(&output, &out_arena, &out_doc, label)) {
            uint8_t *old_image = NULL;
            uint8_t *new_image = NULL;
            uint8_t *content = NULL;
            size_t old_image_size = 0u;
            size_t new_image_size = 0u;
            size_t content_size = 0u;
            const char *fresh_name = NULL;
            check(qw_pdf_edit_draw_at(edit, 0u, &draw) == QW_STATUS_OK,
                  "%s: read fresh name for raw check", label);
            fresh_name = draw.resource_name;
            check(raw_count_image_xobjects(out_doc) == 2u,
                  "%s: output keeps the old image object plus exactly one new "
                  "image object", label);
            check(raw_page_image(out_doc, 0u, "Im1", &old_image,
                                 &old_image_size) &&
                      old_image_size == 768u && old_image != NULL &&
                      old_image[0] == 255u && old_image[1] == 0u &&
                      old_image[2] == 0u,
                  "%s: old image object/bytes are preserved in output", label);
            check(fresh_name != NULL &&
                      raw_page_image(out_doc, 0u, fresh_name, &new_image,
                                     &new_image_size) &&
                      new_image_size == sizeof(rgb) && new_image != NULL &&
                      memcmp(new_image, rgb, sizeof(rgb)) == 0,
                  "%s: the single fresh resource holds the shared new pixels",
                  label);
            free(old_image);
            free(new_image);
            content = raw_page_content_copy(out_doc, 0u, &content_size);
            check(content != NULL && content_size == old_size &&
                      expected != NULL &&
                      memcmp(content, expected, content_size) == 0,
                  "%s: output content has both tokens rebound and no other "
                  "change", label);
            free(content);
            close_raw_buffer(out_arena, out_doc);
        }
    }
    {
        QwReport *rr = qw_report_create();
        QwPdfEdit *reopened = open_editor(output.buffer.data,
                                           output.buffer.size, rr);
        check(reopened != NULL && !qw_report_failed(rr),
              "%s: written replace-all output reopens", label);
        qw_report_destroy(rr);
        if (reopened != NULL) {
            QwPdfEditTextSnapshot *rsnap = NULL;
            QwReport *sr = qw_report_create();
            QwPdfEditDraw a;
            QwPdfEditDraw b;
            QwPdfEditHistoryInfo rh;
            rsnap = get_text(reopened, 0u, sr);
            check(rsnap != NULL && check_m2_snapshot(rsnap, label) &&
                      check_layout_text_records_equal(
                          qw_pdf_edit_text_snapshot_layout(before),
                          qw_pdf_edit_text_snapshot_layout(rsnap), label),
                  "%s: reopened D2 text records equal baseline", label);
            qw_report_destroy(sr);
            check(qw_pdf_edit_draw_at(reopened, 0u, &a) == QW_STATUS_OK &&
                      qw_pdf_edit_draw_at(reopened, 1u, &b) == QW_STATUS_OK &&
                      a.image_object == b.image_object &&
                      a.resource_name != NULL && b.resource_name != NULL &&
                      strcmp(a.resource_name, b.resource_name) == 0 &&
                      a.shared_draw_count == 2u &&
                      b.shared_draw_count == 2u,
                  "%s: reopened draws still share the one new image", label);
            check_draw_rgb(reopened, a.instance_id, rgb, sizeof(rgb), 16u, 16u,
                           label);
            check_draw_rgb(reopened, b.instance_id, rgb, sizeof(rgb), 16u, 16u,
                           label);
            check(qw_pdf_edit_history_info(reopened, &rh) == QW_STATUS_OK &&
                      rh.revision == 0u && rh.undo_depth == 0u &&
                      rh.redo_depth == 0u,
                  "%s: reopened replace-all history restarts at revision 0", label);
            qw_pdf_edit_text_snapshot_release(rsnap);
            qw_pdf_edit_close(reopened);
        }
    }
    if (have_output) qw_buffer_free(&output.buffer);
    free(input);
    free(expected);
    qw_pdf_edit_text_snapshot_release(before);
    qw_pdf_edit_text_snapshot_release(after);
    qw_pdf_edit_close(edit);
    close_raw_buffer(orig_arena, orig_doc);
}

/* Page 0/1 of the self-authored two-pages-shared fixture share one /Contents
 * object, resources dict and image; replace-all must atomically rebind all 4
 * draws across both pages to ONE new shared object, and undo/redo must restore
 * the shared original object identity/output. */
static void test_replace_all_multipage(void) {
    const char *label = "d3-replace-all-multipage";
    uint8_t *input = NULL;
    size_t input_size = 0u;
    QwReport *report;
    QwPdfEdit *edit;
    QwPdfEditDraw baseline_draws[8];
    QwPdfEditDraw draw;
    QwPdfEditReplaceAllInfo info;
    QwPdfEditHistoryInfo history;
    uint8_t rgba[16 * 16 * 4];
    uint8_t rgb[16 * 16 * 3];
    uint8_t *old_image_bytes = NULL;
    size_t old_image_size = 0u;
    QwTestOutput baseline;
    QwTestOutput edited;
    QwTestOutput after_undo;
    QwTestOutput after_redo;
    int have_baseline = 0, have_edited = 0, have_undo = 0, have_redo = 0;
    size_t baseline_count;

    memset(&baseline, 0, sizeof(baseline));
    memset(&edited, 0, sizeof(edited));
    memset(&after_undo, 0, sizeof(after_undo));
    memset(&after_redo, 0, sizeof(after_redo));
    check(read_file(QW_PDF_EDIT_TEXT_FIXTURE_DIR "/two-pages-shared.pdf",
                    &input, &input_size),
          "%s: read self-authored two-pages-shared fixture", label);
    if (input == NULL) return;
    report = qw_report_create();
    edit = open_editor(input, input_size, report);
    check(edit != NULL && !qw_report_failed(report),
          "%s: editor opens shared multi-page fixture", label);
    qw_report_destroy(report);
    if (edit == NULL) {
        free(input);
        return;
    }
    baseline_count = qw_pdf_edit_draw_count(edit);
    check(qw_pdf_edit_page_count(edit) == 2u && baseline_count == 4u,
          "%s: two pages with four direct draws", label);
    if (baseline_count > 8u) baseline_count = 8u;
    {
        size_t i;
        for (i = 0u; i < baseline_count; i++) {
            check(qw_pdf_edit_draw_at(edit, i, &baseline_draws[i]) ==
                          QW_STATUS_OK &&
                      baseline_draws[i].image_object ==
                          baseline_draws[0].image_object,
                  "%s: draw %zu shares the same baseline image object", label,
                  i);
        }
    }
    check(baseline_draws[0].image_object > 0 &&
              baseline_draws[0].shared_draw_count == 4u &&
              baseline_draws[0].shared_page_count == 2u &&
              baseline_draws[0].width == 16u &&
              baseline_draws[0].height == 16u &&
              baseline_draws[0].resource_name != NULL &&
              strcmp(baseline_draws[0].resource_name, "Im0") == 0,
          "%s: baseline image is shared by 4 draws on 2 pages", label);
    report = qw_report_create();
    have_baseline = write_editor(edit, &baseline, report);
    check(have_baseline && !qw_report_failed(report),
          "%s: baseline unedited output captured", label);
    qw_report_destroy(report);
    if (have_baseline) {
        QwArena *arena = NULL;
        QwPdfDocument *doc = NULL;
        if (raw_buffer_open(&baseline, &arena, &doc, label)) {
            check(raw_count_image_xobjects(doc) == 1u &&
                      raw_page_image(doc, 0u, "Im0", &old_image_bytes,
                                     &old_image_size) &&
                      old_image_bytes != NULL && old_image_size > 0u,
                  "%s: baseline raw output has the shared old image", label);
            close_raw_buffer(arena, doc);
        }
    }

    fill_rgba_solid(rgba, 16u, 16u, 12u, 34u, 56u);
    rgba_to_rgb(rgba, 16u, 16u, rgb);
    {
        QwPdfEditRgba8 block;
        memset(&block, 0, sizeof(block));
        block.width = 16u;
        block.height = 16u;
        block.pixels = rgba;
        block.size = sizeof(rgba);
        memset(&info, 0, sizeof(info));
        report = qw_report_create();
        check(qw_pdf_edit_replace_all_rgba8(edit, baseline_draws[3].instance_id,
                                             &block, &info, report) ==
                  QW_STATUS_OK && !qw_report_failed(report),
              "%s: replace-all from the last page's draw succeeds", label);
        qw_report_destroy(report);
    }
    check(info.old_image_object == baseline_draws[0].image_object &&
              info.new_image_object > 0 &&
              info.new_image_object != info.old_image_object &&
              info.affected_draw_count == 4u &&
              info.affected_page_count == 2u && info.revision == 1u,
          "%s: replace-all atomically affects all 4 draws over 2 pages", label);
    check(qw_pdf_edit_history_info(edit, &history) == QW_STATUS_OK &&
              history.revision == 1u && history.next_revision == 2u &&
              history.undo_depth == 1u && history.redo_depth == 0u,
          "%s: multipage replace-all is one history revision", label);
    {
        size_t i;
        for (i = 0u; i < 4u; i++) {
            check(qw_pdf_edit_draw_at(edit, i, &draw) == QW_STATUS_OK &&
                      draw.image_object == info.new_image_object &&
                      draw.shared_draw_count == 4u &&
                      draw.shared_page_count == 2u &&
                      draw.draw_index == baseline_draws[i].draw_index &&
                      draw.instance_id == baseline_draws[i].instance_id,
                  "%s: draw %zu rebound to the one shared new image", label, i);
            check_draw_rgb(edit, draw.instance_id, rgb, sizeof(rgb), 16u, 16u,
                           label);
        }
    }
    report = qw_report_create();
    have_edited = write_editor(edit, &edited, report);
    check(have_edited && !qw_report_failed(report),
          "%s: multipage replace-all output writes", label);
    qw_report_destroy(report);
    if (have_edited) {
        QwArena *arena = NULL;
        QwPdfDocument *doc = NULL;
        if (raw_buffer_open(&edited, &arena, &doc, label)) {
            uint8_t *old_out = NULL;
            uint8_t *new_out = NULL;
            size_t old_out_size = 0u;
            size_t new_out_size = 0u;
            const char *fresh_name = NULL;
            check(qw_pdf_edit_draw_at(edit, 0u, &draw) == QW_STATUS_OK,
                  "%s: read fresh replace-all name", label);
            fresh_name = draw.resource_name;
            check(raw_count_image_xobjects(doc) == 2u,
                  "%s: multipage output has old image + one new shared image",
                  label);
            check(raw_page_image(doc, 0u, "Im0", &old_out, &old_out_size) &&
                      old_out != NULL && old_out_size == old_image_size &&
                      old_image_bytes != NULL &&
                      memcmp(old_out, old_image_bytes, old_out_size) == 0,
                  "%s: old image bytes remain in multipage output", label);
            check(fresh_name != NULL &&
                      raw_page_image(doc, 0u, fresh_name, &new_out,
                                     &new_out_size) &&
                      new_out != NULL && new_out_size == sizeof(rgb) &&
                      memcmp(new_out, rgb, sizeof(rgb)) == 0,
                  "%s: one fresh shared resource holds the new pixels", label);
            free(old_out);
            free(new_out);
            close_raw_buffer(arena, doc);
        }
    }
    report = qw_report_create();
    check(qw_pdf_edit_undo(edit, report) == QW_STATUS_OK &&
              !qw_report_failed(report),
          "%s: undo multipage replace-all succeeds", label);
    qw_report_destroy(report);
    check(qw_pdf_edit_history_info(edit, &history) == QW_STATUS_OK &&
              history.revision == 0u && history.next_revision == 2u &&
              history.undo_depth == 0u && history.redo_depth == 1u,
          "%s: undo restores revision 0 with redo available", label);
    {
        size_t i;
        for (i = 0u; i < 4u; i++) {
            check(qw_pdf_edit_draw_at(edit, i, &draw) == QW_STATUS_OK &&
                      draw.image_object == baseline_draws[0].image_object &&
                      draw.shared_draw_count == 4u &&
                      draw.shared_page_count == 2u &&
                      draw.instance_id == baseline_draws[i].instance_id,
                  "%s: undo restores shared old image on draw %zu", label, i);
        }
    }
    report = qw_report_create();
    have_undo = write_editor(edit, &after_undo, report);
    check(have_undo && !qw_report_failed(report),
          "%s: output after undo writes", label);
    qw_report_destroy(report);
    if (have_baseline && have_undo) {
        check(baseline.buffer.size == after_undo.buffer.size &&
                  memcmp(baseline.buffer.data, after_undo.buffer.data,
                         baseline.buffer.size) == 0,
              "%s: output after undo is byte-identical to the baseline output",
              label);
    }
    report = qw_report_create();
    check(qw_pdf_edit_redo(edit, report) == QW_STATUS_OK &&
              !qw_report_failed(report),
          "%s: redo multipage replace-all succeeds", label);
    qw_report_destroy(report);
    check(qw_pdf_edit_history_info(edit, &history) == QW_STATUS_OK &&
              history.revision == 1u && history.next_revision == 2u &&
              history.undo_depth == 1u && history.redo_depth == 0u,
          "%s: redo returns to revision 1", label);
    {
        size_t i;
        for (i = 0u; i < 4u; i++) {
            check(qw_pdf_edit_draw_at(edit, i, &draw) == QW_STATUS_OK &&
                      draw.image_object == info.new_image_object &&
                      draw.shared_draw_count == 4u &&
                      draw.shared_page_count == 2u,
                  "%s: redo restores new shared image on draw %zu", label, i);
            check_draw_rgb(edit, draw.instance_id, rgb, sizeof(rgb), 16u, 16u,
                           label);
        }
    }
    report = qw_report_create();
    have_redo = write_editor(edit, &after_redo, report);
    check(have_redo && !qw_report_failed(report),
          "%s: output after redo writes", label);
    qw_report_destroy(report);
    if (have_edited && have_redo) {
        check(edited.buffer.size == after_redo.buffer.size &&
                  memcmp(edited.buffer.data, after_redo.buffer.data,
                         edited.buffer.size) == 0,
              "%s: output after redo is byte-identical to the edited output",
              label);
    }
    free(old_image_bytes);
    if (have_baseline) qw_buffer_free(&baseline.buffer);
    if (have_edited) qw_buffer_free(&edited.buffer);
    if (have_undo) qw_buffer_free(&after_undo.buffer);
    if (have_redo) qw_buffer_free(&after_redo.buffer);
    free(input);
    qw_pdf_edit_close(edit);
}

static int replace_m2_solid_report(QwPdfEdit *edit, uint64_t id, uint8_t r,
                                   uint8_t g, uint8_t b, QwReport *report,
                                   const char *label) {
    uint8_t rgba[16 * 16 * 4];
    QwPdfEditRgba8 block;
    int ok;
    fill_rgba_solid(rgba, 16u, 16u, r, g, b);
    memset(&block, 0, sizeof(block));
    block.width = 16u;
    block.height = 16u;
    block.pixels = rgba;
    block.size = sizeof(rgba);
    ok = qw_pdf_edit_replace_draw_rgba8(edit, id, &block, NULL, report) ==
             QW_STATUS_OK &&
         !qw_report_failed(report);
    check(ok, "%s: solid RGB(%u,%u,%u) replace succeeds", label, (unsigned)r,
          (unsigned)g, (unsigned)b);
    return ok;
}

static int replace_m2_solid(QwPdfEdit *edit, uint64_t id, uint8_t r, uint8_t g,
                            uint8_t b, const char *label) {
    QwReport *report = qw_report_create();
    int ok = replace_m2_solid_report(edit, id, r, g, b, report, label);
    qw_report_destroy(report);
    return ok;
}

static void test_history_and_undo_redo(void) {
    const char *label = "d3-history-undo-redo";
    uint8_t *input = NULL;
    size_t input_size = 0u;
    QwReport *report;
    QwPdfEdit *edit;
    QwPdfEditDraw before_draws[2];
    QwPdfEditDraw draw;
    QwPdfEditTextSnapshot *baseline_snap = NULL;
    QwPdfEditTextSnapshot *snap_a = NULL;
    QwPdfEditTextSnapshot *snap_after_undo = NULL;
    QwPdfEditTextSnapshot *snap_after_redo = NULL;
    QwPdfEditTextSnapshot *snap_b = NULL;
    QwPdfEditHistoryInfo history;
    QwTestOutput baseline;
    QwTestOutput out_a;
    QwTestOutput out_undo;
    QwTestOutput out_redo;
    int have_baseline = 0, have_a = 0, have_undo = 0, have_redo = 0;
    uint8_t color_a[16 * 16 * 3];
    uint8_t color_b[16 * 16 * 3];
    uint8_t red[16 * 16 * 3];
    uint8_t rgba[16 * 16 * 4];
    QwPdfEditRgba8 block;
    size_t i;

    memset(&baseline, 0, sizeof(baseline));
    memset(&out_a, 0, sizeof(out_a));
    memset(&out_undo, 0, sizeof(out_undo));
    memset(&out_redo, 0, sizeof(out_redo));
    for (i = 0u; i < 16u * 16u; i++) {
        color_a[i * 3u + 0u] = 200u;
        color_a[i * 3u + 1u] = 10u;
        color_a[i * 3u + 2u] = 20u;
        color_b[i * 3u + 0u] = 30u;
        color_b[i * 3u + 1u] = 200u;
        color_b[i * 3u + 2u] = 60u;
        red[i * 3u + 0u] = 255u;
        red[i * 3u + 1u] = 0u;
        red[i * 3u + 2u] = 0u;
    }
    check(read_file(QW_PDF_EDIT_TEXT_FIXTURE_DIR "/m2-chinese-list.pdf",
                    &input, &input_size),
          "%s: read M2 fixture", label);
    if (input == NULL) return;
    report = qw_report_create();
    edit = open_editor(input, input_size, report);
    check(edit != NULL && !qw_report_failed(report),
          "%s: editor opens M2", label);
    qw_report_destroy(report);
    if (edit == NULL) {
        free(input);
        return;
    }
    check(qw_pdf_edit_draw_at(edit, 0u, &before_draws[0]) == QW_STATUS_OK &&
              qw_pdf_edit_draw_at(edit, 1u, &before_draws[1]) == QW_STATUS_OK,
          "%s: read baseline draws", label);
    report = qw_report_create();
    baseline_snap = get_text(edit, 0u, report);
    check(baseline_snap != NULL && check_m2_snapshot(baseline_snap, label),
          "%s: baseline snapshot", label);
    qw_report_destroy(report);
    report = qw_report_create();
    have_baseline = write_editor(edit, &baseline, report);
    check(have_baseline && !qw_report_failed(report),
          "%s: baseline output captured", label);
    qw_report_destroy(report);
    check(qw_pdf_edit_history_info(edit, &history) == QW_STATUS_OK &&
              history.revision == 0u && history.next_revision == 1u &&
              history.undo_depth == 0u && history.redo_depth == 0u,
          "%s: initial revision 0", label);
    report = qw_report_create();
    check(qw_pdf_edit_undo(edit, report) == QW_STATUS_ERR_EMPTY &&
              report_has_error(report, "pdf/edit_history_empty"),
          "%s: empty undo has stable status/code", label);
    qw_report_destroy(report);
    report = qw_report_create();
    check(qw_pdf_edit_redo(edit, report) == QW_STATUS_ERR_EMPTY &&
              report_has_error(report, "pdf/edit_history_empty"),
          "%s: empty redo has stable status/code", label);
    qw_report_destroy(report);

    /* Edit A: replace draw 1 with color A. */
    check(replace_m2_solid(edit, before_draws[1].instance_id, 200u, 10u, 20u,
                           label),
          "%s: edit A", label);
    check(qw_pdf_edit_history_info(edit, &history) == QW_STATUS_OK &&
              history.revision == 1u && history.next_revision == 2u &&
              history.undo_depth == 1u && history.redo_depth == 0u,
          "%s: edit A creates revision 1", label);
    check_draw_rgb(edit, before_draws[1].instance_id, color_a, sizeof(color_a),
                   16u, 16u, label);
    check_draw_rgb(edit, before_draws[0].instance_id, red, sizeof(red), 16u,
                   16u, label);
    report = qw_report_create();
    snap_a = get_text(edit, 0u, report);
    check(snap_a != NULL && check_m2_snapshot(snap_a, label) &&
              check_layout_text_records_equal(
                  qw_pdf_edit_text_snapshot_layout(baseline_snap),
                  qw_pdf_edit_text_snapshot_layout(snap_a), label),
          "%s: edit A keeps D2 text records", label);
    qw_report_destroy(report);
    report = qw_report_create();
    have_a = write_editor(edit, &out_a, report);
    check(have_a && !qw_report_failed(report),
          "%s: edit A output captured", label);
    qw_report_destroy(report);

    /* Undo returns to revision 0 semantics and baseline output bytes. */
    report = qw_report_create();
    check(qw_pdf_edit_undo(edit, report) == QW_STATUS_OK &&
              !qw_report_failed(report),
          "%s: undo A succeeds", label);
    qw_report_destroy(report);
    check(qw_pdf_edit_history_info(edit, &history) == QW_STATUS_OK &&
              history.revision == 0u && history.next_revision == 2u &&
              history.undo_depth == 0u && history.redo_depth == 1u &&
              !qw_pdf_edit_can_undo(edit) && qw_pdf_edit_can_redo(edit),
          "%s: undo moves to revision 0 and exposes redo", label);
    check_draw_rgb(edit, before_draws[1].instance_id, red, sizeof(red), 16u,
                   16u, label);
    check(qw_pdf_edit_find_draw(edit, before_draws[1].instance_id, &draw) ==
              QW_STATUS_OK &&
              draw.image_object == before_draws[0].image_object &&
              draw.shared_draw_count == 2u,
          "%s: undo restores shared old image identity", label);
    report = qw_report_create();
    snap_after_undo = get_text(edit, 0u, report);
    check(snap_after_undo != NULL && check_m2_snapshot(snap_after_undo, label) &&
              check_layout_text_records_equal(
                  qw_pdf_edit_text_snapshot_layout(baseline_snap),
                  qw_pdf_edit_text_snapshot_layout(snap_after_undo), label),
          "%s: undo restores D2 text records", label);
    qw_report_destroy(report);
    check(check_m2_snapshot(snap_a, label) &&
              qw_pdf_layout_snapshot_validate(
                  qw_pdf_edit_text_snapshot_layout(baseline_snap), NULL) ==
                  QW_STATUS_OK,
          "%s: snapshots retained before/after undo stay readable", label);
    report = qw_report_create();
    have_undo = write_editor(edit, &out_undo, report);
    check(have_undo && !qw_report_failed(report),
          "%s: undo output writes", label);
    qw_report_destroy(report);
    if (have_baseline && have_undo) {
        check(baseline.buffer.size == out_undo.buffer.size &&
                  memcmp(baseline.buffer.data, out_undo.buffer.data,
                         baseline.buffer.size) == 0,
              "%s: undo output equals the original baseline output byte-for-byte",
              label);
    }

    /* Redo restores A and its exact output bytes. */
    report = qw_report_create();
    check(qw_pdf_edit_redo(edit, report) == QW_STATUS_OK &&
              !qw_report_failed(report),
          "%s: redo A succeeds", label);
    qw_report_destroy(report);
    check(qw_pdf_edit_history_info(edit, &history) == QW_STATUS_OK &&
              history.revision == 1u && history.next_revision == 2u &&
              history.undo_depth == 1u && history.redo_depth == 0u,
          "%s: redo returns to revision 1", label);
    check_draw_rgb(edit, before_draws[1].instance_id, color_a, sizeof(color_a),
                   16u, 16u, label);
    report = qw_report_create();
    snap_after_redo = get_text(edit, 0u, report);
    check(snap_after_redo != NULL && check_m2_snapshot(snap_after_redo, label) &&
              check_layout_text_records_equal(
                  qw_pdf_edit_text_snapshot_layout(baseline_snap),
                  qw_pdf_edit_text_snapshot_layout(snap_after_redo), label),
          "%s: redo restores D2 text records", label);
    qw_report_destroy(report);
    report = qw_report_create();
    have_redo = write_editor(edit, &out_redo, report);
    check(have_redo && !qw_report_failed(report),
          "%s: redo output writes", label);
    qw_report_destroy(report);
    if (have_a && have_redo) {
        check(out_a.buffer.size == out_redo.buffer.size &&
                  memcmp(out_a.buffer.data, out_redo.buffer.data,
                         out_a.buffer.size) == 0,
              "%s: redo output equals edit-A output byte-for-byte", label);
    }

    /* Undo, fail an edit (must not clear redo), then a successful new edit
     * branches: redo is cleared and the new revision id increases. */
    report = qw_report_create();
    check(qw_pdf_edit_undo(edit, report) == QW_STATUS_OK,
          "%s: second undo to revision 0 succeeds", label);
    qw_report_destroy(report);
    fill_rgba_solid(rgba, 16u, 16u, 1u, 2u, 3u);
    rgba[5 * 4 + 3] = 254u;
    memset(&block, 0, sizeof(block));
    block.width = 16u;
    block.height = 16u;
    block.pixels = rgba;
    block.size = sizeof(rgba);
    report = qw_report_create();
    check(qw_pdf_edit_replace_draw_rgba8(edit, before_draws[1].instance_id,
                                          &block, NULL, report) ==
                  QW_STATUS_ERR_UNSUPPORTED &&
              report_has_error(report, "pdf/edit_alpha_not_opaque"),
          "%s: failed edit A->B step rejects non-opaque alpha", label);
    qw_report_destroy(report);
    check(qw_pdf_edit_history_info(edit, &history) == QW_STATUS_OK &&
              history.revision == 0u && history.next_revision == 2u &&
              history.undo_depth == 0u && history.redo_depth == 1u &&
              qw_pdf_edit_can_redo(edit),
          "%s: failed edit does not advance history or clear redo", label);
    check(replace_m2_solid(edit, before_draws[0].instance_id, 30u, 200u, 60u,
                           label),
          "%s: edit B branches from revision 0", label);
    check(qw_pdf_edit_history_info(edit, &history) == QW_STATUS_OK &&
              history.revision == 2u && history.next_revision == 3u &&
              history.undo_depth == 1u && history.redo_depth == 0u &&
              history.state_count == 2u && history.cleared_redo_count >= 1u &&
              !qw_pdf_edit_can_redo(edit),
          "%s: new edit after undo clears redo and gets monotonic revision 2",
          label);
    check_draw_rgb(edit, before_draws[0].instance_id, color_b, sizeof(color_b),
                   16u, 16u, label);
    check_draw_rgb(edit, before_draws[1].instance_id, red, sizeof(red), 16u,
                   16u, label);
    report = qw_report_create();
    check(qw_pdf_edit_redo(edit, report) == QW_STATUS_ERR_EMPTY &&
              report_has_error(report, "pdf/edit_history_empty") &&
              qw_pdf_edit_history_info(edit, &history) == QW_STATUS_OK &&
              history.revision == 2u,
          "%s: redo on cleared branch returns stable empty-history error and "
          "does not change revision", label);
    qw_report_destroy(report);
    report = qw_report_create();
    snap_b = get_text(edit, 0u, report);
    check(snap_b != NULL && check_m2_snapshot(snap_b, label) &&
              check_layout_text_records_equal(
                  qw_pdf_edit_text_snapshot_layout(baseline_snap),
                  qw_pdf_edit_text_snapshot_layout(snap_b), label),
          "%s: edit B keeps D2 text records", label);
    qw_report_destroy(report);
    check(check_m2_snapshot(snap_a, label) &&
              check_m2_snapshot(baseline_snap, label) &&
              check_m2_snapshot(snap_after_undo, label),
          "%s: all previously returned snapshots remain readable after branch",
          label);

    if (have_baseline) qw_buffer_free(&baseline.buffer);
    if (have_a) qw_buffer_free(&out_a.buffer);
    if (have_undo) qw_buffer_free(&out_undo.buffer);
    if (have_redo) qw_buffer_free(&out_redo.buffer);
    free(input);
    qw_pdf_edit_text_snapshot_release(baseline_snap);
    qw_pdf_edit_text_snapshot_release(snap_a);
    qw_pdf_edit_text_snapshot_release(snap_after_undo);
    qw_pdf_edit_text_snapshot_release(snap_after_redo);
    qw_pdf_edit_text_snapshot_release(snap_b);
    qw_pdf_edit_close(edit);
}

static void test_history_bound(void) {
    const char *label = "d3-history-bound";
    uint8_t *input = NULL;
    size_t input_size = 0u;
    QwReport *report;
    QwPdfEdit *edit;
    QwPdfEditDraw before_draws[2];
    QwPdfEditHistoryInfo history;
    uint8_t yellow[16 * 16 * 3];
    uint8_t cyan[16 * 16 * 3];
    uint8_t magenta[16 * 16 * 3];
    size_t i;

    for (i = 0u; i < 16u * 16u; i++) {
        yellow[i * 3u + 0u] = 255u; yellow[i * 3u + 1u] = 255u; yellow[i * 3u + 2u] = 0u;
        cyan[i * 3u + 0u] = 0u; cyan[i * 3u + 1u] = 255u; cyan[i * 3u + 2u] = 255u;
        magenta[i * 3u + 0u] = 255u; magenta[i * 3u + 1u] = 0u; magenta[i * 3u + 2u] = 255u;
    }
    check(read_file(QW_PDF_EDIT_TEXT_FIXTURE_DIR "/m2-chinese-list.pdf",
                    &input, &input_size),
          "%s: read M2 fixture", label);
    if (input == NULL) return;
    report = qw_report_create();
    edit = open_editor(input, input_size, report);
    check(edit != NULL && !qw_report_failed(report),
          "%s: editor opens M2", label);
    qw_report_destroy(report);
    if (edit == NULL) {
        free(input);
        return;
    }
    check(qw_pdf_edit_draw_at(edit, 0u, &before_draws[0]) == QW_STATUS_OK &&
              qw_pdf_edit_draw_at(edit, 1u, &before_draws[1]) == QW_STATUS_OK,
          "%s: read baseline draws", label);
    report = qw_report_create();
    check(qw_pdf_edit_set_history_limit(edit, 2u, report) == QW_STATUS_OK &&
              !qw_report_failed(report),
          "%s: configure history bound to 2 steps", label);
    qw_report_destroy(report);
    check(qw_pdf_edit_history_info(edit, &history) == QW_STATUS_OK &&
              history.history_limit == 2u && history.state_count == 1u &&
              history.undo_depth == 0u && history.redo_depth == 0u,
          "%s: configured bound visible in history info", label);
    report = qw_report_create();
    check(qw_pdf_edit_set_history_limit(edit,
                                         QW_PDF_EDIT_HISTORY_MAX_LIMIT + 1u,
                                         report) ==
                  QW_STATUS_ERR_RESOURCE_LIMIT &&
              report_has_error(report, "pdf/edit_history_limit"),
          "%s: history limit above hard maximum is rejected", label);
    qw_report_destroy(report);
    check(qw_pdf_edit_history_info(edit, &history) == QW_STATUS_OK &&
              history.history_limit == 2u && history.state_count == 1u,
          "%s: rejected set_history_limit changes nothing", label);

    check(replace_m2_solid(edit, before_draws[1].instance_id, 255u, 255u, 0u,
                           label),
          "%s: history-bound color 1 (yellow)", label);
    check(qw_pdf_edit_history_info(edit, &history) == QW_STATUS_OK &&
              history.revision == 1u && history.undo_depth == 1u &&
              history.state_count == 2u && history.dropped_state_count == 0u,
          "%s: after edit 1: two states, no drop", label);
    check(replace_m2_solid(edit, before_draws[1].instance_id, 0u, 255u, 255u,
                           label),
          "%s: history-bound color 2 (cyan)", label);
    check(qw_pdf_edit_history_info(edit, &history) == QW_STATUS_OK &&
              history.revision == 2u && history.undo_depth == 2u &&
              history.state_count == 3u && history.dropped_state_count == 0u,
          "%s: after edit 2: three states, at the bound", label);
    report = qw_report_create();
    check(replace_m2_solid_report(edit, before_draws[1].instance_id, 255u, 0u,
                                  255u, report, label) &&
              report_has_warning(report, "pdf/edit_history_truncated"),
          "%s: edit 3 at the bound still succeeds and warns history truncated",
          label);
    qw_report_destroy(report);
    check(qw_pdf_edit_history_info(edit, &history) == QW_STATUS_OK &&
              history.revision == 3u && history.next_revision == 4u &&
              history.undo_depth == 2u && history.redo_depth == 0u &&
              history.state_count == 3u &&
              history.dropped_state_count == 1u,
          "%s: after edit 3: oldest state reclaimed, bound holds", label);
    check_draw_rgb(edit, before_draws[1].instance_id, magenta, sizeof(magenta),
                   16u, 16u, label);
    report = qw_report_create();
    check(qw_pdf_edit_undo(edit, report) == QW_STATUS_OK &&
              !qw_report_failed(report),
          "%s: undo from bounded history (1)", label);
    qw_report_destroy(report);
    check(qw_pdf_edit_history_info(edit, &history) == QW_STATUS_OK &&
              history.revision == 2u && history.undo_depth == 1u &&
              history.redo_depth == 1u,
          "%s: first undo reaches revision 2", label);
    check_draw_rgb(edit, before_draws[1].instance_id, cyan, sizeof(cyan), 16u,
                   16u, label);
    report = qw_report_create();
    check(qw_pdf_edit_undo(edit, report) == QW_STATUS_OK &&
              !qw_report_failed(report),
          "%s: undo from bounded history (2)", label);
    qw_report_destroy(report);
    check(qw_pdf_edit_history_info(edit, &history) == QW_STATUS_OK &&
              history.revision == 1u && history.undo_depth == 0u &&
              history.redo_depth == 2u && !qw_pdf_edit_can_undo(edit),
          "%s: second undo reaches revision 1; dropped baseline is unreachable",
          label);
    check_draw_rgb(edit, before_draws[1].instance_id, yellow, sizeof(yellow),
                   16u, 16u, label);
    report = qw_report_create();
    check(qw_pdf_edit_undo(edit, report) == QW_STATUS_ERR_EMPTY &&
              report_has_error(report, "pdf/edit_history_empty"),
          "%s: third undo is empty because baseline was reclaimed", label);
    qw_report_destroy(report);
    check_draw_rgb(edit, before_draws[1].instance_id, yellow, sizeof(yellow),
                   16u, 16u, label);
    report = qw_report_create();
    check(qw_pdf_edit_redo(edit, report) == QW_STATUS_OK,
          "%s: redo bounded history (1)", label);
    qw_report_destroy(report);
    check_draw_rgb(edit, before_draws[1].instance_id, cyan, sizeof(cyan), 16u,
                   16u, label);
    report = qw_report_create();
    check(qw_pdf_edit_redo(edit, report) == QW_STATUS_OK,
          "%s: redo bounded history (2)", label);
    qw_report_destroy(report);
    check_draw_rgb(edit, before_draws[1].instance_id, magenta, sizeof(magenta),
                   16u, 16u, label);
    report = qw_report_create();
    check(qw_pdf_edit_redo(edit, report) == QW_STATUS_ERR_EMPTY &&
              report_has_error(report, "pdf/edit_history_empty"),
          "%s: redo beyond newest revision is empty", label);
    qw_report_destroy(report);

    /* Lowering the bound at runtime trims old states without failing. */
    report = qw_report_create();
    check(qw_pdf_edit_set_history_limit(edit, 1u, report) == QW_STATUS_OK &&
              report_has_warning(report, "pdf/edit_history_truncated"),
          "%s: lowering history bound trims states and warns", label);
    qw_report_destroy(report);
    check(qw_pdf_edit_history_info(edit, &history) == QW_STATUS_OK &&
              history.history_limit == 1u && history.state_count <= 2u &&
              history.undo_depth <= 1u && history.redo_depth <= 1u &&
              history.revision == 3u,
          "%s: lowered bound keeps current revision and bounded state count",
          label);
    check_draw_rgb(edit, before_draws[1].instance_id, magenta, sizeof(magenta),
                   16u, 16u, label);
    free(input);
    qw_pdf_edit_close(edit);
}

static void test_failures_and_isolation(void) {
    const char *label = "d3-failures";
    uint8_t *input = NULL;
    size_t input_size = 0u;
    QwReport *report;
    QwPdfEdit *edit;
    QwPdfEditDraw before_draws[2];
    QwPdfEditTextSnapshot *before = NULL;
    QwPdfEditTextSnapshot *after = NULL;
    QwPdfEditHistoryInfo history;
    const uint8_t *base_content = NULL;
    size_t base_content_size = 0u;
    uint8_t rgba[16 * 16 * 4];
    QwPdfEditRgba8 block;
    QwTestOutput baseline;
    QwTestOutput after_failures;
    int have_baseline = 0, have_after = 0;

    memset(&baseline, 0, sizeof(baseline));
    memset(&after_failures, 0, sizeof(after_failures));
    check(read_file(QW_PDF_EDIT_TEXT_FIXTURE_DIR "/m2-chinese-list.pdf",
                    &input, &input_size),
          "%s: read M2 fixture", label);
    if (input == NULL) return;
    report = qw_report_create();
    edit = open_editor(input, input_size, report);
    check(edit != NULL && !qw_report_failed(report),
          "%s: editor opens M2", label);
    qw_report_destroy(report);
    if (edit == NULL) {
        free(input);
        return;
    }
    check(qw_pdf_edit_draw_at(edit, 0u, &before_draws[0]) == QW_STATUS_OK &&
              qw_pdf_edit_draw_at(edit, 1u, &before_draws[1]) == QW_STATUS_OK,
          "%s: baseline draws", label);
    report = qw_report_create();
    before = get_text(edit, 0u, report);
    check(before != NULL && check_m2_snapshot(before, label),
          "%s: baseline snapshot", label);
    qw_report_destroy(report);
    check(snapshot_scope_bytes(before, &base_content, &base_content_size),
          "%s: baseline content available", label);
    report = qw_report_create();
    have_baseline = write_editor(edit, &baseline, report);
    check(have_baseline && !qw_report_failed(report),
          "%s: baseline output captured", label);
    qw_report_destroy(report);
    fill_rgba_solid(rgba, 16u, 16u, 4u, 5u, 6u);
    memset(&block, 0, sizeof(block));
    block.width = 16u;
    block.height = 16u;
    block.pixels = rgba;
    block.size = sizeof(rgba);

    report = qw_report_create();
    check(qw_pdf_edit_replace_draw_rgba8(edit, 999999u, &block, NULL,
                                          report) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT &&
              report_has_error(report, "pdf/edit_not_found"),
          "%s: replace invalid id reports not_found", label);
    qw_report_destroy(report);
    rgba[7 * 4 + 3] = 254u;
    report = qw_report_create();
    check(qw_pdf_edit_replace_draw_rgba8(edit, before_draws[1].instance_id,
                                          &block, NULL, report) ==
                  QW_STATUS_ERR_UNSUPPORTED &&
              report_has_error(report, "pdf/edit_alpha_not_opaque"),
          "%s: non-opaque alpha is explicitly rejected", label);
    qw_report_destroy(report);
    rgba[7 * 4 + 3] = 255u;
    {
        QwPdfEditRgba8 wrong = block;
        wrong.width = 8u;
        wrong.height = 8u;
        wrong.size = 8u * 8u * 4u;
        report = qw_report_create();
        check(qw_pdf_edit_replace_draw_rgba8(edit, before_draws[1].instance_id,
                                              &wrong, NULL, report) ==
                      QW_STATUS_ERR_INVALID_ARGUMENT &&
                  report_has_error(report, "pdf/edit_size_mismatch"),
              "%s: different RGBA dimensions rejected", label);
        qw_report_destroy(report);
        wrong = block;
        wrong.size = sizeof(rgba) - 1u;
        report = qw_report_create();
        check(qw_pdf_edit_replace_draw_rgba8(edit, before_draws[1].instance_id,
                                              &wrong, NULL, report) ==
                      QW_STATUS_ERR_INVALID_ARGUMENT &&
                  report_has_error(report, "pdf/edit_size_mismatch"),
              "%s: RGBA byte length mismatch rejected", label);
        qw_report_destroy(report);
        wrong.width = 0xffffffffu;
        wrong.height = 0xffffffffu;
        wrong.size = 4u;
        report = qw_report_create();
        check(qw_pdf_edit_replace_draw_rgba8(edit, before_draws[1].instance_id,
                                              &wrong, NULL, report) ==
                      QW_STATUS_ERR_RESOURCE_LIMIT &&
                  report_has_error(report, "pdf/edit_rgba_overflow"),
              "%s: width*height*4 overflow rejected", label);
        qw_report_destroy(report);
    }
    report = qw_report_create();
    check(qw_pdf_edit_replace_all_rgba8(edit, 999999u, &block, NULL,
                                         report) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT &&
              report_has_error(report, "pdf/edit_not_found"),
          "%s: replace-all invalid target id rejected", label);
    qw_report_destroy(report);
    rgba[3 * 4 + 3] = 0u;
    report = qw_report_create();
    check(qw_pdf_edit_replace_all_rgba8(edit, before_draws[0].instance_id,
                                         &block, NULL, report) ==
                  QW_STATUS_ERR_UNSUPPORTED &&
              report_has_error(report, "pdf/edit_alpha_not_opaque"),
          "%s: replace-all rejects transparent alpha before mutation", label);
    qw_report_destroy(report);
    rgba[3 * 4 + 3] = 255u;
    {
        QwPdfEditRgba8 wrong = block;
        wrong.width = 8u;
        wrong.height = 8u;
        wrong.size = 8u * 8u * 4u;
        report = qw_report_create();
        check(qw_pdf_edit_replace_all_rgba8(edit, before_draws[0].instance_id,
                                             &wrong, NULL, report) ==
                      QW_STATUS_ERR_INVALID_ARGUMENT &&
                  report_has_error(report, "pdf/edit_size_mismatch"),
              "%s: replace-all dimension mismatch rejected", label);
        qw_report_destroy(report);
        wrong.width = 0xffffffffu;
        wrong.height = 0xffffffffu;
        wrong.size = 4u;
        report = qw_report_create();
        check(qw_pdf_edit_replace_all_rgba8(edit, before_draws[0].instance_id,
                                             &wrong, NULL, report) ==
                      QW_STATUS_ERR_RESOURCE_LIMIT &&
                  report_has_error(report, "pdf/edit_rgba_overflow"),
              "%s: replace-all overflow rejected", label);
        qw_report_destroy(report);
    }
    report = qw_report_create();
    check(qw_pdf_edit_delete_draw(edit, 999999u, NULL, report) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT &&
              report_has_error(report, "pdf/edit_not_found"),
          "%s: delete invalid id rejected", label);
    qw_report_destroy(report);
    report = qw_report_create();
    check(qw_pdf_edit_replace_draw_rgba8(NULL, before_draws[0].instance_id,
                                          &block, NULL, report) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT &&
              report_has_error(report, "pdf/edit_invalid_argument"),
          "%s: NULL editor rejected", label);
    qw_report_destroy(report);
    report = qw_report_create();
    check(qw_pdf_edit_delete_draw(NULL, before_draws[0].instance_id, NULL,
                                  report) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT &&
              report_has_error(report, "pdf/edit_invalid_argument"),
          "%s: NULL editor delete rejected", label);
    qw_report_destroy(report);
    report = qw_report_create();
    check(qw_pdf_edit_write(edit, NULL, report) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT &&
              report_has_error(report, "pdf/edit_invalid_argument"),
          "%s: write to NULL sink fails cleanly", label);
    qw_report_destroy(report);

    check(qw_pdf_edit_history_info(edit, &history) == QW_STATUS_OK &&
              history.revision == 0u && history.next_revision == 1u &&
              history.undo_depth == 0u && history.redo_depth == 0u &&
              history.state_count == 1u && history.dropped_state_count == 0u &&
              history.cleared_redo_count == 0u && !qw_pdf_edit_can_undo(edit) &&
              !qw_pdf_edit_can_redo(edit),
          "%s: every failed operation leaves revision/history untouched", label);
    check(qw_pdf_edit_draw_count(edit) == 2u &&
              qw_pdf_edit_find_draw(edit, before_draws[0].instance_id, &before_draws[0]) ==
                  QW_STATUS_OK,
          "%s: failed operations do not change draw enumeration", label);
    report = qw_report_create();
    after = get_text(edit, 0u, report);
    check(after != NULL && check_m2_text_unchanged(before, after, label),
          "%s: failed operations leave D2 text records intact", label);
    qw_report_destroy(report);
    {
        const uint8_t *content = NULL;
        size_t content_size = 0u;
        check(snapshot_scope_bytes(after, &content, &content_size) &&
                  content != NULL && content_size == base_content_size &&
                  base_content != NULL &&
                  memcmp(content, base_content, content_size) == 0,
              "%s: failed operations leave page content identical", label);
    }
    report = qw_report_create();
    have_after = write_editor(edit, &after_failures, report);
    check(have_after && !qw_report_failed(report),
          "%s: write after failed operations succeeds", label);
    qw_report_destroy(report);
    if (have_baseline && have_after) {
        check(baseline.buffer.size == after_failures.buffer.size &&
                  memcmp(baseline.buffer.data, after_failures.buffer.data,
                         baseline.buffer.size) == 0,
              "%s: failed operations leave written bytes identical to baseline",
              label);
    }
    check(replace_m2_solid(edit, before_draws[1].instance_id, 7u, 8u, 9u,
                           label),
          "%s: a valid edit still works after all failures", label);
    check(qw_pdf_edit_history_info(edit, &history) == QW_STATUS_OK &&
              history.revision == 1u && history.undo_depth == 1u,
          "%s: first successful edit after failures is revision 1", label);
    report = qw_report_create();
    check(qw_pdf_edit_undo(edit, report) == QW_STATUS_OK,
          "%s: undo after recovery edit succeeds", label);
    qw_report_destroy(report);
    check(qw_pdf_edit_history_info(edit, &history) == QW_STATUS_OK &&
              history.revision == 0u && history.redo_depth == 1u,
          "%s: recovery undo returns to baseline revision", label);

    if (have_baseline) qw_buffer_free(&baseline.buffer);
    if (have_after) qw_buffer_free(&after_failures.buffer);
    free(input);
    qw_pdf_edit_text_snapshot_release(before);
    qw_pdf_edit_text_snapshot_release(after);
    qw_pdf_edit_close(edit);
}

static void test_unsupported_contracts(void) {
    const char *label = "d3-unsupported";
    uint8_t *input = NULL;
    size_t input_size = 0u;
    QwReport *report;
    QwPdfEdit *edit;
    QwPdfEditDraw draws[8];
    QwPdfEditDraw unsupported;
    QwPdfEditHistoryInfo history;
    int have_unsupported = 0;
    size_t count;
    size_t i;

    check(read_file(QW_PDF_EDIT_TEXT_FIXTURE_DIR "/unsupported-and-nested.pdf",
                    &input, &input_size),
          "%s: read self-authored unsupported fixture", label);
    if (input == NULL) return;
    report = qw_report_create();
    edit = open_editor(input, input_size, report);
    check(edit != NULL && !qw_report_failed(report),
          "%s: editor opens unsupported fixture", label);
    qw_report_destroy(report);
    if (edit == NULL) {
        free(input);
        return;
    }
    count = qw_pdf_edit_draw_count(edit);
    check(count >= 2u && count <= 8u, "%s: fixture has enumerable draws", label);
    if (count > 8u) count = 8u;
    memset(&unsupported, 0, sizeof(unsupported));
    for (i = 0u; i < count; i++) {
        check(qw_pdf_edit_draw_at(edit, i, &draws[i]) == QW_STATUS_OK,
              "%s: read fixture draw %zu", label, i);
        if (!have_unsupported && !draws[i].editable) {
            unsupported = draws[i];
            have_unsupported = 1;
        }
    }
    check(have_unsupported && unsupported.unsupported_reason != NULL &&
              unsupported.unsupported_reason[0] != '\0',
          "%s: fixture contains an unsupported draw with a reason", label);
    if (have_unsupported) {
        size_t pixels = (size_t)unsupported.width * (size_t)unsupported.height;
        uint8_t *rgba = (uint8_t *)calloc(pixels != 0u ? pixels * 4u : 4u, 1u);
        QwPdfEditRgba8 block;
        check(rgba != NULL, "%s: allocate opaque RGBA for unsupported size",
              label);
        for (i = 0u; i < pixels; i++) {
            rgba[i * 4u + 3u] = 255u;
        }
        memset(&block, 0, sizeof(block));
        block.width = unsupported.width;
        block.height = unsupported.height;
        block.pixels = rgba;
        block.size = pixels * 4u;
        report = qw_report_create();
        check(qw_pdf_edit_replace_draw_rgba8(edit, unsupported.instance_id,
                                              &block, NULL, report) ==
                      QW_STATUS_ERR_UNSUPPORTED &&
                  report_has_error(report, "pdf/edit_image_unsupported"),
              "%s: replace of unsupported image rejected with image_unsupported",
              label);
        qw_report_destroy(report);
        report = qw_report_create();
        check(qw_pdf_edit_replace_all_rgba8(edit, unsupported.instance_id,
                                             &block, NULL, report) ==
                      QW_STATUS_ERR_UNSUPPORTED &&
                  report_has_error(report, "pdf/edit_image_unsupported"),
              "%s: replace-all of unsupported image rejected atomically", label);
        qw_report_destroy(report);
        check(qw_pdf_edit_history_info(edit, &history) == QW_STATUS_OK &&
                  history.revision == 0u && history.undo_depth == 0u &&
                  qw_pdf_edit_draw_count(edit) == count,
              "%s: unsupported replace failures change nothing", label);
        report = qw_report_create();
        check(qw_pdf_edit_delete_draw(edit, unsupported.instance_id, NULL,
                                      report) == QW_STATUS_OK &&
                  !qw_report_failed(report),
              "%s: deleting an unsupported image is allowed (no image decode)",
              label);
        qw_report_destroy(report);
        check(qw_pdf_edit_draw_count(edit) + 1u == count &&
                  qw_pdf_edit_history_info(edit, &history) == QW_STATUS_OK &&
                  history.revision == 1u && history.undo_depth == 1u,
              "%s: delete removes only the unsupported draw and adds one revision",
              label);
        report = qw_report_create();
        check(qw_pdf_edit_undo(edit, report) == QW_STATUS_OK,
              "%s: undo restores the deleted unsupported draw", label);
        qw_report_destroy(report);
        check(qw_pdf_edit_draw_count(edit) == count,
              "%s: restored draw count matches baseline", label);
        free(rgba);
    }
    free(input);
    qw_pdf_edit_close(edit);
}

/* Extra shape coverage: replacing a DeviceGray original converts it to the
 * promised DeviceRGB new image (undo restores the gray state), and deleting a
 * draw on a /Contents array clones only the affected stream/array. These use
 * existing self-authored D1 fixtures. */
static void test_extra_shapes(void) {
    const char *label = "d3-extra-shapes";
    uint8_t *input = NULL;
    size_t input_size = 0u;
    QwReport *report;
    QwPdfEdit *edit;

    check(read_file(QW_PDF_EDIT_TEXT_FIXTURE_DIR "/rgb-and-gray.pdf",
                    &input, &input_size),
          "%s: read rgb-and-gray fixture", label);
    if (input == NULL) return;
    report = qw_report_create();
    edit = open_editor(input, input_size, report);
    qw_report_destroy(report);
    check(edit != NULL, "%s: editor opens rgb-and-gray", label);
    if (edit != NULL) {
        QwPdfEditDraw d0, d1;
        QwPdfEditDraw gray;
        uint64_t gray_id;
        uint64_t other_id;
        const uint8_t *p = NULL;
        size_t psize = 0u;
        uint8_t *old_gray = NULL;
        size_t old_gray_size = 0u;
        uint8_t *old_other = NULL;
        size_t old_other_size = 0u;
        uint8_t *rgba = NULL;
        uint8_t *expected = NULL;
        size_t pixels;
        size_t i;
        QwPdfEditRgba8 block;
        QwPdfEditHistoryInfo history;
        check(qw_pdf_edit_draw_at(edit, 0u, &d0) == QW_STATUS_OK &&
                  qw_pdf_edit_draw_at(edit, 1u, &d1) == QW_STATUS_OK,
              "%s: read rgb-and-gray draws", label);
        if (d1.components == 1) {
            gray = d1;
            gray_id = d1.instance_id;
            other_id = d0.instance_id;
        } else {
            gray = d0;
            gray_id = d0.instance_id;
            other_id = d1.instance_id;
        }
        check(gray.components == 1 && gray.editable,
              "%s: one draw is editable DeviceGray", label);
        check(read_draw_pixels(edit, gray_id, &p, &psize,
                               "d3-extra-shapes-gray-before") &&
                  p != NULL && psize > 0u,
              "%s: read old gray pixels", label);
        old_gray_size = psize;
        old_gray = (uint8_t *)malloc(psize);
        check(old_gray != NULL && memcpy(old_gray, p, psize) != NULL,
              "%s: keep old gray pixels", label);
        check(read_draw_pixels(edit, other_id, &p, &psize,
                               "d3-extra-shapes-other-before") &&
                  p != NULL && psize > 0u,
              "%s: read other RGB pixels", label);
        old_other_size = psize;
        old_other = (uint8_t *)malloc(psize);
        check(old_other != NULL && memcpy(old_other, p, psize) != NULL,
              "%s: keep other RGB pixels", label);
        pixels = (size_t)gray.width * (size_t)gray.height;
        rgba = (uint8_t *)malloc(pixels * 4u);
        expected = (uint8_t *)malloc(pixels * 3u);
        check(rgba != NULL && expected != NULL,
              "%s: allocate replacement for gray draw", label);
        for (i = 0u; i < pixels; i++) {
            rgba[i * 4u + 0u] = 9u;
            rgba[i * 4u + 1u] = 8u;
            rgba[i * 4u + 2u] = 7u;
            rgba[i * 4u + 3u] = 255u;
            expected[i * 3u + 0u] = 9u;
            expected[i * 3u + 1u] = 8u;
            expected[i * 3u + 2u] = 7u;
        }
        memset(&block, 0, sizeof(block));
        block.width = gray.width;
        block.height = gray.height;
        block.pixels = rgba;
        block.size = pixels * 4u;
        report = qw_report_create();
        check(qw_pdf_edit_replace_draw_rgba8(edit, gray_id, &block, NULL,
                                              report) == QW_STATUS_OK &&
                  !qw_report_failed(report),
              "%s: replace gray original with opaque RGBA8 succeeds", label);
        qw_report_destroy(report);
        check(qw_pdf_edit_find_draw(edit, gray_id, &gray) == QW_STATUS_OK &&
                  gray.components == 3 && gray.editable &&
                  gray.width == block.width && gray.height == block.height,
              "%s: replaced gray draw is now an RGB image", label);
        {
            const uint8_t *pix = NULL;
            size_t sz = 0u;
            check(read_draw_pixels(edit, gray_id, &pix, &sz,
                                   "d3-extra-shapes-gray-after") &&
                      pix != NULL && sz == pixels * 3u &&
                      memcmp(pix, expected, sz) == 0,
                  "%s: replaced gray draw holds the exact RGB samples", label);
            check(read_draw_pixels(edit, other_id, &pix, &sz,
                                   "d3-extra-shapes-other-after") &&
                      pix != NULL && sz == old_other_size &&
                      memcmp(pix, old_other, sz) == 0,
                  "%s: unselected RGB draw is unchanged", label);
        }
        report = qw_report_create();
        check(qw_pdf_edit_undo(edit, report) == QW_STATUS_OK,
              "%s: undo gray replacement", label);
        qw_report_destroy(report);
        check(qw_pdf_edit_find_draw(edit, gray_id, &gray) == QW_STATUS_OK &&
                  gray.components == 1,
              "%s: undo restores the DeviceGray draw", label);
        {
            const uint8_t *pix = NULL;
            size_t sz = 0u;
            check(read_draw_pixels(edit, gray_id, &pix, &sz,
                                   "d3-extra-shapes-gray-undo") &&
                      pix != NULL && sz == old_gray_size &&
                      memcmp(pix, old_gray, sz) == 0,
                  "%s: undo restores the original gray samples", label);
        }
        check(qw_pdf_edit_history_info(edit, &history) == QW_STATUS_OK &&
                  history.revision == 0u && history.redo_depth == 1u,
              "%s: gray replace undo at revision 0", label);
        free(rgba);
        free(expected);
        free(old_gray);
        free(old_other);
        qw_pdf_edit_close(edit);
    }
    free(input);
    input = NULL;
    input_size = 0u;

    check(read_file(QW_PDF_EDIT_TEXT_FIXTURE_DIR "/array-contents.pdf",
                    &input, &input_size),
          "%s: read array-contents fixture", label);
    if (input == NULL) return;
    report = qw_report_create();
    edit = open_editor(input, input_size, report);
    qw_report_destroy(report);
    check(edit != NULL, "%s: editor opens array-contents", label);
    if (edit != NULL) {
        QwPdfEditDraw draws[4];
        size_t count = qw_pdf_edit_draw_count(edit);
        size_t i;
        QwTestOutput baseline;
        QwTestOutput after_delete;
        QwTestOutput after_undo;
        int have_baseline = 0, have_delete = 0, have_undo = 0;
        memset(&baseline, 0, sizeof(baseline));
        memset(&after_delete, 0, sizeof(after_delete));
        memset(&after_undo, 0, sizeof(after_undo));
        check(count >= 1u && count <= 4u,
              "%s: array-contents has enumerable draws", label);
        if (count > 4u) count = 4u;
        for (i = 0u; i < count; i++) {
            check(qw_pdf_edit_draw_at(edit, i, &draws[i]) == QW_STATUS_OK,
                  "%s: read array draw %zu", label, i);
        }
        check(count >= 2u && draws[0].content_index != draws[1].content_index,
              "%s: fixture draws live in different array streams", label);
        report = qw_report_create();
        have_baseline = write_editor(edit, &baseline, report);
        check(have_baseline && !qw_report_failed(report),
              "%s: baseline array output captured", label);
        qw_report_destroy(report);
        report = qw_report_create();
        check(qw_pdf_edit_delete_draw(edit, draws[0].instance_id, NULL,
                                      report) == QW_STATUS_OK &&
                  !qw_report_failed(report),
              "%s: delete draw in /Contents array succeeds", label);
        qw_report_destroy(report);
        check(qw_pdf_edit_draw_count(edit) + 1u == count &&
                  qw_pdf_edit_find_draw(edit, draws[1].instance_id, &draws[2]) ==
                      QW_STATUS_OK &&
                  draws[2].content_index == draws[1].content_index,
              "%s: array delete removes only the target draw", label);
        report = qw_report_create();
        have_delete = write_editor(edit, &after_delete, report);
        check(have_delete && !qw_report_failed(report),
              "%s: array delete output writes", label);
        qw_report_destroy(report);
        report = qw_report_create();
        check(qw_pdf_edit_undo(edit, report) == QW_STATUS_OK,
              "%s: array delete undo succeeds", label);
        qw_report_destroy(report);
        check(qw_pdf_edit_draw_count(edit) == count &&
                  qw_pdf_edit_find_draw(edit, draws[0].instance_id, &draws[3]) ==
                      QW_STATUS_OK,
              "%s: array undo restores the deleted draw/id", label);
        report = qw_report_create();
        have_undo = write_editor(edit, &after_undo, report);
        check(have_undo && !qw_report_failed(report),
              "%s: array undo output writes", label);
        qw_report_destroy(report);
        if (have_baseline && have_undo) {
            check(baseline.buffer.size == after_undo.buffer.size &&
                      memcmp(baseline.buffer.data, after_undo.buffer.data,
                             baseline.buffer.size) == 0,
                  "%s: array undo output equals baseline byte-for-byte", label);
        }
        if (have_delete) {
            QwReport *rr = qw_report_create();
            QwPdfEdit *reopened = open_editor(after_delete.buffer.data,
                                               after_delete.buffer.size, rr);
            check(reopened != NULL && !qw_report_failed(rr) &&
                      qw_pdf_edit_draw_count(reopened) + 1u == count,
                  "%s: array delete output reopens with one fewer draw", label);
            qw_report_destroy(rr);
            if (reopened != NULL) qw_pdf_edit_close(reopened);
        }
        if (have_baseline) qw_buffer_free(&baseline.buffer);
        if (have_delete) qw_buffer_free(&after_delete.buffer);
        if (have_undo) qw_buffer_free(&after_undo.buffer);
        qw_pdf_edit_close(edit);
    }
    free(input);
}

static int read_history(QwPdfEdit *edit, QwPdfEditHistoryInfo *info,
                        const char *label) {
    int ok = qw_pdf_edit_history_info(edit, info) == QW_STATUS_OK;
    check(ok, "%s: history_info succeeds", label);
    return ok;
}

static int history_equals(const QwPdfEditHistoryInfo *a,
                          const QwPdfEditHistoryInfo *b, const char *label) {
    int ok = a->history_limit == b->history_limit &&
             a->undo_depth == b->undo_depth &&
             a->redo_depth == b->redo_depth &&
             a->state_count == b->state_count &&
             a->revision == b->revision &&
             a->next_revision == b->next_revision &&
             a->dropped_state_count == b->dropped_state_count &&
             a->cleared_redo_count == b->cleared_redo_count;
    check(ok, "%s: history info matches", label);
    return ok;
}

static int blob_equals(const QwBuffer *a, const QwBuffer *b) {
    return a->size == b->size &&
           (a->size == 0u || memcmp(a->data, b->data, a->size) == 0);
}

/* Review-fix regression (P2): a one-character image resource name (/X Do)
 * followed by text must get a fresh ONE-character name on grayscale,
 * single replace and replace-all. Content bytes/length and every D2 text
 * source offset must stay identical (only the name byte at the affected
 * token changes). When all 62 one-character names are already occupied,
 * grayscale/replace/replace-all must reject before mutation with
 * pdf/edit_resource_name_unavailable and leave output/history/text unchanged;
 * the old fallback to a 7-char ImEditN name silently shifted text offsets. */
static void test_one_char_resource_names(void) {
    const char *label = "d3-one-char-name";
    uint8_t *input = NULL;
    size_t input_size = 0u;
    QwReport *report;
    QwPdfEdit *edit = NULL;
    QwPdfEditTextSnapshot *base_snap = NULL;
    QwPdfEditTextSnapshot *after_snap = NULL;
    QwPdfEditDraw base_draws[2];
    QwPdfEditDraw d0, d1;
    const uint8_t *base_bytes = NULL, *after_bytes = NULL;
    size_t base_size = 0u, after_size = 0u;
    const QwPdfLayoutSnapshot *base_layout, *after_layout;
    char text[128];
    uint8_t rgba[16 * 16 * 4];
    uint8_t expected_rgb[16 * 16 * 3];
    QwPdfEditRgba8 block;
    size_t i;
    int diffs;

    memset(&block, 0, sizeof(block));
    block.width = 16u;
    block.height = 16u;
    block.pixels = rgba;
    block.size = sizeof(rgba);
    fill_rgba_solid(rgba, 16u, 16u, 44u, 55u, 66u);
    rgba_to_rgb(rgba, 16u, 16u, expected_rgb);

    /* -------- grayscale and single replace on /X Do + trailing text -------- */
    for (i = 0u; i < 2u; i++) {
        int do_all = i == 1u;
        const char *phase = do_all ? "replace-all" : "grayscale";
        char phase_label[96];
        snprintf(phase_label, sizeof(phase_label), "%s-%s", label, phase);
        check(read_file(QW_PDF_EDIT_TEXT_FIXTURE_DIR
                        "/one-char-image-name.pdf",
                        &input, &input_size),
              "%s: read self-authored /X Do + text fixture", phase_label);
        if (input == NULL) return;
        report = qw_report_create();
        edit = open_editor(input, input_size, report);
        check(edit != NULL && !qw_report_failed(report),
              "%s: editor opens", phase_label);
        qw_report_destroy(report);
        if (edit == NULL) {
            free(input);
            input = NULL;
            return;
        }
        base_snap = NULL;
        after_snap = NULL;
        memset(&d0, 0, sizeof(d0));
        memset(&d1, 0, sizeof(d1));
        report = qw_report_create();
        base_snap = get_text(edit, 0u, report);
        check(base_snap != NULL && !qw_report_failed(report),
              "%s: baseline text snapshot", phase_label);
        qw_report_destroy(report);
        report = qw_report_create();
        {
            QwPdfDocument *raw = raw_open(input, input_size, NULL);
            check(raw == NULL || check_layout_integrity(base_snap, raw,
                                                        phase_label),
                  "%s: baseline layout/source integrity", phase_label);
            if (raw != NULL) qw_pdf_close(raw);
        }
        qw_report_destroy(report);
        check(qw_pdf_edit_draw_count(edit) == 2u &&
                  qw_pdf_edit_draw_at(edit, 0u, &d0) == QW_STATUS_OK &&
                  qw_pdf_edit_draw_at(edit, 1u, &d1) == QW_STATUS_OK &&
                  d0.resource_name != NULL &&
                  strcmp(d0.resource_name, "X") == 0 &&
                  d1.resource_name != NULL &&
                  strcmp(d1.resource_name, "X") == 0 &&
                  d0.image_object == d1.image_object,
              "%s: baseline has two shared draws named X", phase_label);
        base_draws[0] = d0;
        base_draws[1] = d1;
        check(snapshot_scope_bytes(base_snap, &base_bytes, &base_size),
              "%s: baseline decoded content bytes available", phase_label);
        base_layout = qw_pdf_edit_text_snapshot_layout(base_snap);
        check(base_layout != NULL &&
                  layout_logical_text(base_layout, text, sizeof(text), 0) &&
                  strcmp(text, "After image text") == 0,
              "%s: baseline trailing text is present", phase_label);

        report = qw_report_create();
        if (do_all) {
            QwPdfEditReplaceAllInfo ainfo;
            QwStatus st;
            memset(&ainfo, 0, sizeof(ainfo));
            st = qw_pdf_edit_replace_all_rgba8(edit, d0.instance_id, &block,
                                               &ainfo, report);
            check(st == QW_STATUS_OK && !qw_report_failed(report) &&
                      ainfo.affected_draw_count == 2u &&
                      ainfo.affected_page_count == 1u && ainfo.revision == 1u,
                  "%s: replace-all succeeds for both shared /X draws",
                  phase_label);
        } else {
            QwStatus st = qw_pdf_edit_grayscale(edit, d0.instance_id, NULL,
                                                report);
            check(st == QW_STATUS_OK && !qw_report_failed(report),
                  "%s: grayscale succeeds for /X draw", phase_label);
        }
        qw_report_destroy(report);
        {
            QwPdfEditHistoryInfo hi;
            check(qw_pdf_edit_history_info(edit, &hi) == QW_STATUS_OK &&
                      hi.revision == 1u && hi.next_revision == 2u &&
                      hi.undo_depth == 1u && hi.redo_depth == 0u,
                  "%s: one COW revision recorded", phase_label);
        }
        memset(&d0, 0, sizeof(d0));
        memset(&d1, 0, sizeof(d1));
        check(qw_pdf_edit_draw_count(edit) == 2u &&
                  qw_pdf_edit_draw_at(edit, 0u, &d0) == QW_STATUS_OK &&
                  qw_pdf_edit_draw_at(edit, 1u, &d1) == QW_STATUS_OK,
              "%s: both draws remain enumerated", phase_label);
        check(d0.resource_name != NULL && strlen(d0.resource_name) == 1u &&
                  d0.resource_name[0] != 'X' &&
                  d0.instance_id == base_draws[0].instance_id &&
                  d0.content_offset == base_draws[0].content_offset,
              "%s: target draw keeps token offset and gets a 1-char fresh name",
              phase_label);
        if (do_all) {
            check(d1.resource_name != NULL &&
                      strcmp(d0.resource_name, d1.resource_name) == 0 &&
                      d1.instance_id == base_draws[1].instance_id &&
                      d1.content_offset == base_draws[1].content_offset &&
                      d0.image_object == d1.image_object &&
                      d0.image_object != base_draws[0].image_object,
                  "%s: both affected draws share ONE new image and one-char "
                  "fresh name; old image object differs", phase_label);
            check_draw_rgb(edit, d0.instance_id, expected_rgb,
                           sizeof(expected_rgb), 16u, 16u, phase_label);
            check_draw_rgb(edit, d1.instance_id, expected_rgb,
                           sizeof(expected_rgb), 16u, 16u, phase_label);
        } else {
            check(d1.resource_name != NULL &&
                      strcmp(d1.resource_name, "X") == 0 &&
                      d1.image_object == base_draws[1].image_object &&
                      d1.content_offset == base_draws[1].content_offset,
                  "%s: unselected sibling keeps /X resource/image/offset",
                  phase_label);
        }
        report = qw_report_create();
        after_snap = get_text(edit, 0u, report);
        check(after_snap != NULL && !qw_report_failed(report),
              "%s: post-edit text snapshot", phase_label);
        qw_report_destroy(report);
        report = qw_report_create();
        {
            QwPdfDocument *raw = raw_open(input, input_size, NULL);
            check(raw == NULL || check_layout_integrity(after_snap, raw,
                                                        phase_label),
                  "%s: post-edit layout/source/native integrity", phase_label);
            if (raw != NULL) qw_pdf_close(raw);
        }
        qw_report_destroy(report);
        check(after_snap != NULL &&
                  snapshot_scope_bytes(after_snap, &after_bytes, &after_size),
              "%s: post-edit decoded content bytes available", phase_label);
        after_layout = after_snap != NULL
                           ? qw_pdf_edit_text_snapshot_layout(after_snap)
                           : NULL;
        check(base_layout != NULL && after_layout != NULL &&
                  check_layout_text_records_equal(base_layout, after_layout,
                                                  phase_label),
              "%s: ALL D2 text/source offset records unchanged after COW edit",
              phase_label);
        check(after_layout != NULL &&
                  layout_logical_text(after_layout, text, sizeof(text), 0) &&
                  strcmp(text, "After image text") == 0,
              "%s: trailing text remains intact and logically unchanged",
              phase_label);
        check(base_bytes != NULL && after_bytes != NULL &&
                  base_size == after_size,
              "%s: content byte length unchanged (no shifted text offsets)",
              phase_label);
        diffs = 0;
        if (base_bytes != NULL && after_bytes != NULL &&
            base_size == after_size) {
            for (i = 0u; i < base_size; i++) {
                if (base_bytes[i] != after_bytes[i]) {
                    diffs++;
                }
            }
        }
        check(diffs == (do_all ? 2 : 1),
              "%s: only the affected one-char name byte(s) differ in content "
              "(diff bytes=%d, want %d)", phase_label, diffs, do_all ? 2 : 1);
        check(base_bytes != NULL && after_bytes != NULL &&
                  base_draws[0].content_offset + 1u < base_size &&
                  base_bytes[base_draws[0].content_offset] == '/' &&
                  base_bytes[base_draws[0].content_offset + 1u] == 'X' &&
                  after_bytes[base_draws[0].content_offset] == '/' &&
                  after_bytes[base_draws[0].content_offset + 1u] != 'X' &&
                  after_bytes[base_draws[0].content_offset + 2u] == ' ' &&
                  after_bytes[base_draws[0].content_offset + 3u] == 'D' &&
                  after_bytes[base_draws[0].content_offset + 4u] == 'o',
              "%s: /X Do token became /<fresh> Do with identical token length",
              phase_label);
        qw_pdf_edit_text_snapshot_release(base_snap);
        qw_pdf_edit_text_snapshot_release(after_snap);
        base_snap = NULL;
        after_snap = NULL;
        qw_pdf_edit_close(edit);
        edit = NULL;
        free(input);
        input = NULL;
    }

    /* -------- all 62 one-character names occupied: reject before mutation -- */
    {
        const char *ex_label = "d3-one-char-exhausted";
        QwTestOutput base_out, after_out;
        QwPdfEditHistoryInfo before_hist, after_hist;
        const uint8_t *ex_base_bytes = NULL, *ex_after_bytes = NULL;
        size_t ex_base_size = 0u, ex_after_size = 0u;
        QwPdfEditTextSnapshot *ex_snap = NULL;
        const QwPdfLayoutSnapshot *ex_layout = NULL;
        memset(&base_out, 0, sizeof(base_out));
        memset(&after_out, 0, sizeof(after_out));
        check(read_file(QW_PDF_EDIT_TEXT_FIXTURE_DIR
                        "/one-char-image-name-exhausted.pdf",
                        &input, &input_size),
              "%s: read self-authored exhausted one-char fixture", ex_label);
        if (input != NULL) {
            report = qw_report_create();
            edit = open_editor(input, input_size, report);
            check(edit != NULL && !qw_report_failed(report),
                  "%s: editor opens", ex_label);
            qw_report_destroy(report);
            if (edit != NULL) {
                QwPdfEditDraw ex_draws[2];
                memset(ex_draws, 0, sizeof(ex_draws));
                report = qw_report_create();
                ex_snap = get_text(edit, 0u, report);
                check(ex_snap != NULL && !qw_report_failed(report),
                      "%s: baseline snapshot available", ex_label);
                qw_report_destroy(report);
                ex_layout = ex_snap != NULL
                                ? qw_pdf_edit_text_snapshot_layout(ex_snap)
                                : NULL;
                check(snapshot_scope_bytes(ex_snap, &ex_base_bytes,
                                           &ex_base_size),
                      "%s: baseline content bytes available", ex_label);
                check(qw_pdf_edit_draw_count(edit) == 2u &&
                          qw_pdf_edit_draw_at(edit, 0u, &ex_draws[0]) ==
                              QW_STATUS_OK &&
                          qw_pdf_edit_draw_at(edit, 1u, &ex_draws[1]) ==
                              QW_STATUS_OK &&
                          ex_draws[0].resource_name != NULL &&
                          strcmp(ex_draws[0].resource_name, "X") == 0 &&
                          ex_draws[1].resource_name != NULL &&
                          strcmp(ex_draws[1].resource_name, "X") == 0,
                      "%s: baseline has two /X draws", ex_label);
                read_history(edit, &before_hist, ex_label);
                report = qw_report_create();
                check(write_editor(edit, &base_out, report) &&
                          !qw_report_failed(report),
                      "%s: baseline output writes", ex_label);
                qw_report_destroy(report);

                /* grayscale */
                report = qw_report_create();
                {
                    QwStatus st = qw_pdf_edit_grayscale(
                        edit, ex_draws[0].instance_id, NULL, report);
                    check(st == QW_STATUS_ERR_RESOURCE_LIMIT &&
                              report_has_error(report,
                                               QW_PDF_EDIT_RESOURCE_NAME_ERROR),
                          "%s: grayscale rejects exhausted one-char names with "
                          "pdf/edit_resource_name_unavailable", ex_label);
                }
                qw_report_destroy(report);
                /* replace one */
                report = qw_report_create();
                {
                    QwStatus st = qw_pdf_edit_replace_draw_rgba8(
                        edit, ex_draws[1].instance_id, &block, NULL, report);
                    check(st == QW_STATUS_ERR_RESOURCE_LIMIT &&
                              report_has_error(report,
                                               QW_PDF_EDIT_RESOURCE_NAME_ERROR),
                          "%s: replace rejects exhausted one-char names with "
                          "pdf/edit_resource_name_unavailable", ex_label);
                }
                qw_report_destroy(report);
                /* replace-all */
                report = qw_report_create();
                {
                    QwStatus st = qw_pdf_edit_replace_all_rgba8(
                        edit, ex_draws[0].instance_id, &block, NULL, report);
                    check(st == QW_STATUS_ERR_RESOURCE_LIMIT &&
                              report_has_error(report,
                                               QW_PDF_EDIT_RESOURCE_NAME_ERROR),
                          "%s: replace-all rejects exhausted one-char names "
                          "with pdf/edit_resource_name_unavailable", ex_label);
                }
                qw_report_destroy(report);

                read_history(edit, &after_hist, ex_label);
                history_equals(&before_hist, &after_hist,
                               "exhausted-name rejected edits leave history");
                check(qw_pdf_edit_draw_count(edit) == 2u &&
                          qw_pdf_edit_draw_at(edit, 0u, &d0) ==
                              QW_STATUS_OK &&
                          qw_pdf_edit_draw_at(edit, 1u, &d1) ==
                              QW_STATUS_OK &&
                          d0.resource_name != NULL &&
                          strcmp(d0.resource_name, "X") == 0 &&
                          d1.resource_name != NULL &&
                          strcmp(d1.resource_name, "X") == 0 &&
                          d0.image_object == ex_draws[0].image_object &&
                          d1.image_object == ex_draws[1].image_object &&
                          d0.content_offset == ex_draws[0].content_offset &&
                          d1.content_offset == ex_draws[1].content_offset,
                      "%s: rejected edits leave draw names/images/offsets "
                      "unchanged", ex_label);
                report = qw_report_create();
                check(write_editor(edit, &after_out, report) &&
                          !qw_report_failed(report),
                      "%s: post-rejection output writes", ex_label);
                qw_report_destroy(report);
                check(blob_equals(&base_out.buffer, &after_out.buffer),
                      "%s: post-rejection serialized output is byte-identical",
                      ex_label);
                report = qw_report_create();
                after_snap = get_text(edit, 0u, report);
                check(after_snap != NULL && !qw_report_failed(report),
                      "%s: post-rejection snapshot available", ex_label);
                qw_report_destroy(report);
                check(after_snap != NULL && ex_snap != NULL &&
                          check_layout_integrity(after_snap, NULL, ex_label),
                      "%s: post-rejection layout integrity", ex_label);
                check(after_snap != NULL &&
                          snapshot_scope_bytes(after_snap, &ex_after_bytes,
                                               &ex_after_size) &&
                          ex_base_bytes != NULL &&
                          ex_base_size == ex_after_size &&
                          memcmp(ex_base_bytes, ex_after_bytes,
                                 ex_base_size) == 0,
                      "%s: rejected edits leave decoded content bytes untouched",
                      ex_label);
                check(ex_layout != NULL &&
                          after_snap != NULL &&
                          check_layout_text_records_equal(
                              ex_layout,
                              qw_pdf_edit_text_snapshot_layout(after_snap),
                              ex_label),
                      "%s: rejected edits leave all D2 text records/offsets "
                      "unchanged", ex_label);
                check(ex_layout != NULL &&
                          layout_logical_text(ex_layout, text, sizeof(text), 0) &&
                          strcmp(text, "After image text") == 0,
                      "%s: trailing text remains unchanged after rejections",
                      ex_label);

                qw_pdf_edit_text_snapshot_release(ex_snap);
                qw_pdf_edit_text_snapshot_release(after_snap);
                if (base_out.buffer.data != NULL) {
                    qw_buffer_free(&base_out.buffer);
                }
                if (after_out.buffer.data != NULL) {
                    qw_buffer_free(&after_out.buffer);
                }
                qw_pdf_edit_close(edit);
                edit = NULL;
            }
            free(input);
            input = NULL;
        }
    }
}

int main(void) {
    test_replace_single_draw();
    test_delete_draw();
    test_replace_all_shared();
    test_replace_all_multipage();
    test_history_and_undo_redo();
    test_history_bound();
    test_failures_and_isolation();
    test_unsupported_contracts();
    test_extra_shapes();
    test_one_char_resource_names();
    if (failures != 0) {
        fprintf(stderr, "pdf_edit_d3_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("pdf_edit_d3_test: all checks passed\n");
    return 0;
}
