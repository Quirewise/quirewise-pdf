/* M3 PDF-D3B: self-contained versioned edit projects (base PDF + event journal).
 *
 * Round-trips initial/base/grayscale/replace/delete/replace-all states, undo
 * and redo branches, bounded/truncated history, history-limit lowering,
 * new-edit-after-undo revision/clearing semantics, D2 text/font/map fidelity,
 * deterministic/resave bytes, self-contained blobs after source release,
 * and malformed/truncated/tampered/oversized/limit/NULL failures with no
 * output editor and no source mutation. Reuses only the self-authored M2 M3
 * fixture (and the D2/D3 helper header checks); W3C/RFC are not edited here.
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

/* ------------------------------------------------------------ D3B helpers --- */

static uint32_t t_read_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t t_read_u64(const uint8_t *p) {
    return (uint64_t)t_read_u32(p) |
           ((uint64_t)t_read_u32(p + 4) << 32);
}

static void t_write_u32(uint8_t *p, uint32_t value) {
    p[0] = (uint8_t)(value & 0xffu);
    p[1] = (uint8_t)((value >> 8) & 0xffu);
    p[2] = (uint8_t)((value >> 16) & 0xffu);
    p[3] = (uint8_t)((value >> 24) & 0xffu);
}

static uint32_t t_crc32_update(uint32_t crc, const uint8_t *data,
                               size_t size) {
    size_t i;
    for (i = 0u; i < size; i++) {
        unsigned bit;
        crc ^= data[i];
        for (bit = 0u; bit < 8u; bit++) {
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
        }
    }
    return crc;
}

static uint32_t t_project_crc(const uint8_t *data, size_t size) {
    static const uint8_t zeros[4] = {0u, 0u, 0u, 0u};
    uint32_t crc = 0xffffffffu;
    crc = t_crc32_update(crc, data, 64u);
    crc = t_crc32_update(crc, zeros, sizeof(zeros));
    crc = t_crc32_update(crc, data + 68u, size - 68u);
    return ~crc;
}

static void t_recompute_crc(QwBuffer *blob) {
    t_write_u32(blob->data + 64u, t_project_crc(blob->data, blob->size));
}

static int blob_copy(const QwBuffer *src, QwBuffer *out) {
    memset(out, 0, sizeof(*out));
    qw_buffer_init(out);
    if (src->size != 0u &&
        qw_buffer_append(out, src->data, src->size) != QW_STATUS_OK) {
        qw_buffer_free(out);
        return 0;
    }
    return 1;
}

static int blob_equals(const QwBuffer *a, const QwBuffer *b) {
    return a->size == b->size &&
           (a->size == 0u || memcmp(a->data, b->data, a->size) == 0);
}

static int save_project_checked(QwPdfEdit *edit, QwBuffer *out,
                                const char *label) {
    QwReport *report = qw_report_create();
    QwStatus status;
    memset(out, 0, sizeof(*out));
    status = qw_pdf_edit_save_project(edit, out, report);
    check(status == QW_STATUS_OK && !qw_report_failed(report) &&
              out->data != NULL && out->size >= 80u,
          "%s: save_project succeeds with a non-empty blob", label);
    if (status != QW_STATUS_OK) {
        if (report_has_error(report, "internal/out_of_memory")) {
            check(0, "%s: save_project failed with OOM", label);
        }
        if (out->data != NULL) {
            qw_buffer_free(out);
            memset(out, 0, sizeof(*out));
        }
    }
    qw_report_destroy(report);
    return status == QW_STATUS_OK && out->data != NULL;
}

static void check_project_header(const QwBuffer *blob, size_t base_size,
                                 uint64_t event_count, const char *label) {
    check(blob != NULL && blob->data != NULL && blob->size >= 80u &&
              memcmp(blob->data, QW_PDF_EDIT_PROJECT_MAGIC, 8u) == 0,
          "%s: project magic is QWPED3B", label);
    check(blob != NULL && blob->data != NULL && blob->size >= 80u &&
              t_read_u32(blob->data + 8u) == QW_PDF_EDIT_PROJECT_VERSION &&
              t_read_u32(blob->data + 12u) ==
                  QW_PDF_EDIT_PROJECT_ENDIAN_MARKER &&
              t_read_u32(blob->data + 16u) ==
                  QW_PDF_EDIT_PROJECT_HEADER_SIZE &&
              t_read_u32(blob->data + 20u) == 0u,
          "%s: project header version/endian/size/flags fields", label);
    check(blob != NULL && blob->data != NULL && blob->size >= 80u &&
              t_read_u64(blob->data + 24u) == (uint64_t)blob->size &&
              t_read_u64(blob->data + 32u) == (uint64_t)base_size &&
              t_read_u64(blob->data + 40u) == event_count &&
              t_read_u64(blob->data + 48u) ==
                  (uint64_t)(blob->size - 80u) &&
              t_read_u32(blob->data + 56u) ==
                  QW_PDF_EDIT_PROJECT_FOOTER_SIZE &&
              t_read_u32(blob->data + 60u) ==
                  (uint32_t)(sizeof(void *) * 8u) &&
              t_read_u32(blob->data + 68u) == 0u &&
              t_read_u64(blob->data + 72u) == 0u,
          "%s: project header sizes/counts/ABI/reserved fields", label);
    check(blob != NULL && blob->data != NULL && blob->size >= 80u &&
              t_read_u32(blob->data + 64u) ==
                  t_project_crc(blob->data, blob->size),
          "%s: project header CRC matches", label);
}

static int read_history(QwPdfEdit *edit, QwPdfEditHistoryInfo *info,
                        const char *label) {
    int ok = qw_pdf_edit_history_info(edit, info) == QW_STATUS_OK;
    check(ok, "%s: history_info succeeds", label);
    return ok;
}

static int history_equals(const QwPdfEditHistoryInfo *a,
                          const QwPdfEditHistoryInfo *b,
                          const char *label) {
    int ok = a->history_limit == b->history_limit &&
             a->undo_depth == b->undo_depth &&
             a->redo_depth == b->redo_depth &&
             a->state_count == b->state_count &&
             a->revision == b->revision &&
             a->next_revision == b->next_revision &&
             a->dropped_state_count == b->dropped_state_count &&
             a->cleared_redo_count == b->cleared_redo_count;
    check(ok, "%s: history info matches (limit=%zu undo=%zu redo=%zu "
              "states=%zu rev=%llu next=%llu drop=%zu clear=%zu)",
          label, b->history_limit, b->undo_depth, b->redo_depth,
          b->state_count, (unsigned long long)b->revision,
          (unsigned long long)b->next_revision, b->dropped_state_count,
          b->cleared_redo_count);
    return ok;
}

static int str_equal_optional(const char *a, const char *b) {
    if (a == NULL || b == NULL) {
        return a == b;
    }
    return strcmp(a, b) == 0;
}

/* Compare the D2 native scope/font maps of two snapshots for exact equality
 * (project replay must recreate the same native object graph, not just text). */
static int check_m2_maps_equal(const QwPdfEditTextSnapshot *a,
                              const QwPdfEditTextSnapshot *b,
                              const char *label) {
    QwPdfEditTextScopeMap sa, sb;
    QwPdfEditTextFontMap fa, fb;
    uint32_t i;
    int ok = 1;
    memset(&sa, 0, sizeof(sa)); memset(&sb, 0, sizeof(sb));
    if (qw_pdf_edit_text_scope_map(a, 0u, &sa) != QW_STATUS_OK ||
        qw_pdf_edit_text_scope_map(b, 0u, &sb) != QW_STATUS_OK) {
        check(0, "%s: M2 root scope maps available", label);
        return 0;
    }
    if (sa.kind != sb.kind || sa.parent_scope != sb.parent_scope ||
        sa.depth != sb.depth || sa.page_index != sb.page_index ||
        sa.page_object != sb.page_object ||
        sa.contents_object != sb.contents_object ||
        sa.contents_is_array != sb.contents_is_array ||
        sa.content_stream_count != sb.content_stream_count ||
        sa.form_object != sb.form_object ||
        sa.form_generation != sb.form_generation ||
        !str_equal_optional(sa.form_name, sb.form_name) ||
        sa.form_matrix_present != sb.form_matrix_present ||
        sa.form_matrix_direct != sb.form_matrix_direct ||
        sa.form_matrix_object != sb.form_matrix_object ||
        memcmp(&sa.form_matrix, &sb.form_matrix, sizeof(sa.form_matrix)) != 0 ||
        sa.resources_object != sb.resources_object ||
        sa.resources_direct != sb.resources_direct ||
        sa.resources_inherited != sb.resources_inherited ||
        sa.resources_known != sb.resources_known ||
        sa.content_mapped != sb.content_mapped ||
        !str_equal_optional(sa.content_reason, sb.content_reason) ||
        !str_equal_optional(sa.resources_reason, sb.resources_reason) ||
        !str_equal_optional(sa.form_reason, sb.form_reason)) {
        check(0, "%s: M2 root scope map equality (page=%lld/%lld "
                  "contents=%lld/%lld resources=%lld/%lld)", label,
              sa.page_object, sb.page_object, sa.contents_object,
              sb.contents_object, sa.resources_object, sb.resources_object);
        ok = 0;
    }
    for (i = 0u; i < 2u; i++) {
        memset(&fa, 0, sizeof(fa)); memset(&fb, 0, sizeof(fb));
        if (qw_pdf_edit_text_font_map(a, i, &fa) != QW_STATUS_OK ||
            qw_pdf_edit_text_font_map(b, i, &fb) != QW_STATUS_OK) {
            check(0, "%s: M2 font %u maps available", label, i);
            ok = 0;
            continue;
        }
        if (fa.resolved != fb.resolved ||
            fa.scope_index != fb.scope_index ||
            fa.resources_object != fb.resources_object ||
            fa.resources_direct != fb.resources_direct ||
            fa.resources_inherited != fb.resources_inherited ||
            fa.font_dict_object != fb.font_dict_object ||
            fa.descendant_object != fb.descendant_object ||
            !str_equal_optional(fa.font_dict_base_font,
                                fb.font_dict_base_font) ||
            !str_equal_optional(fa.descendant_base_font,
                                fb.descendant_base_font) ||
            fa.tounicode_object != fb.tounicode_object ||
            fa.font_descriptor_object != fb.font_descriptor_object ||
            fa.font_descriptor_on_descendant !=
                fb.font_descriptor_on_descendant ||
            fa.font_file_object != fb.font_file_object ||
            fa.font_file_kind != fb.font_file_kind ||
            !str_equal_optional(fa.font_file_key, fb.font_file_key) ||
            !str_equal_optional(fa.font_file_reason, fb.font_file_reason) ||
            !str_equal_optional(fa.unresolved_reason, fb.unresolved_reason)) {
            check(0, "%s: M2 font %u map equality (dict=%lld/%lld "
                      "file=%lld/%lld)", label, i, fa.font_dict_object,
                  fb.font_dict_object, fa.font_file_object,
                  fb.font_file_object);
            ok = 0;
        }
    }
    return ok;
}

static int check_m2_state_equal(const QwPdfEditTextSnapshot *expected,
                                const QwPdfEditTextSnapshot *actual,
                                const char *label) {
    const uint8_t *ea = NULL, *eb = NULL;
    size_t sa = 0u, sb = 0u;
    int ok = check_m2_text_unchanged(expected, actual, label) &&
             check_m2_maps_equal(expected, actual, label) &&
             check_layout_integrity(actual, NULL, label);
    if (snapshot_scope_bytes(expected, &ea, &sa) &&
        snapshot_scope_bytes(actual, &eb, &sb)) {
        check(sa == sb && ea != NULL && eb != NULL &&
                  memcmp(ea, eb, sa) == 0,
              "%s: M2 decoded scope content bytes equal", label);
        ok = ok && sa == sb;
    } else {
        check(0, "%s: M2 scope content bytes available", label);
        ok = 0;
    }
    return ok;
}

static QwPdfEditTextSnapshot *snapshot_m2(QwPdfEdit *edit, const char *label) {
    QwReport *report = qw_report_create();
    QwPdfEditTextSnapshot *snap = get_text(edit, 0u, report);
    check(snap != NULL && !qw_report_failed(report) &&
              check_m2_snapshot(snap, label),
          "%s: M2 snapshot available/valid", label);
    qw_report_destroy(report);
    return snap;
}

static int report_has_error_present(const QwReport *report) {
    const QwError *error = qw_report_error(report);
    return error != NULL && error->status != QW_STATUS_OK &&
           error->code[0] != '\0' && error->message[0] != '\0';
}

static void check_open_project_rejected(const QwBuffer *blob, size_t size,
                                        const QwLimits *limits,
                                        QwStatus expected_status,
                                        const char *expected_code,
                                        const char *label) {
    QwReport *report = qw_report_create();
    QwPdfEdit *out = (QwPdfEdit *)(uintptr_t)1;
    QwStatus got = qw_pdf_edit_open_project(blob->data, size, limits, report,
                                            &out);
    int ok = got != QW_STATUS_OK && out == NULL &&
             report_has_error_present(report);
    check(ok, "%s: open_project rejects cleanly with out_edit NULL", label);
    if (expected_status != QW_STATUS_OK) {
        check(got == expected_status, "%s: rejection status matches expected "
              "(got %d, want %d)", label, (int)got, (int)expected_status);
    }
    if (expected_code != NULL) {
        check(report_has_error(report, expected_code),
              "%s: rejection code is %s", label, expected_code);
    }
    qw_report_destroy(report);
}

static void test_project_initial(void) {
    const char *label = "d3b-initial";
    uint8_t *input = NULL;
    size_t input_size = 0u;
    QwReport *report;
    QwPdfEdit *edit = NULL;
    QwPdfEditTextSnapshot *snap = NULL;
    QwPdfEditTextSnapshot *reopened_snap = NULL;
    QwPdfEditHistoryInfo before_hist;
    QwPdfEditHistoryInfo after_hist;
    QwTestOutput baseline;
    QwTestOutput reopened_out;
    QwBuffer blob;
    QwBuffer blob2;
    QwBuffer reopened_blob;
    int have_base = 0, have_reopened = 0;
    QwPdfEditDraw rd0, rd1;

    memset(&baseline, 0, sizeof(baseline));
    memset(&reopened_out, 0, sizeof(reopened_out));
    memset(&blob, 0, sizeof(blob));
    memset(&blob2, 0, sizeof(blob2));
    memset(&reopened_blob, 0, sizeof(reopened_blob));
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
    snap = snapshot_m2(edit, label);
    read_history(edit, &before_hist, label);
    report = qw_report_create();
    have_base = write_editor(edit, &baseline, report);
    check(have_base && !qw_report_failed(report) && baseline.buffer.size > 0u,
          "%s: baseline write succeeds", label);
    qw_report_destroy(report);

    check(save_project_checked(edit, &blob, label),
          "%s: save initial (base only) project", label);
    check(blob.size > 80u && blob.size >= 80u + input_size + 64u,
          "%s: initial project contains base PDF + footer", label);
    check_project_header(&blob, input_size, 0u, label);
    check(save_project_checked(edit, &blob2, label) &&
              blob_equals(&blob, &blob2),
          "%s: saving the same initial state twice is byte-deterministic", label);
    if (blob2.data != NULL) qw_buffer_free(&blob2);
    /* Close the original editor and release/reuse the input buffer before
     * opening the project: only the blob may be needed. */
    qw_pdf_edit_close(edit);
    edit = NULL;
    memset(input, 0, input_size);
    free(input);
    input = NULL;
    report = qw_report_create();
    {
        QwPdfEdit *reopened = NULL;
        QwStatus st = qw_pdf_edit_open_project(blob.data, blob.size, NULL,
                                                report, &reopened);
        check(st == QW_STATUS_OK && reopened != NULL &&
                  !qw_report_failed(report),
              "%s: save/open initial project succeeds after input/editor freed",
              label);
        qw_report_destroy(report);
        report = NULL;
        if (reopened != NULL) {
            QwPdfEditHistoryInfo rh;
            QwPdfEditTextSnapshot *rsnap = NULL;
            read_history(reopened, &rh, label);
            history_equals(&before_hist, &rh, label);
            check(qw_pdf_edit_draw_count(reopened) == 2u &&
                      qw_pdf_edit_draw_at(reopened, 0u, &rd0) ==
                          QW_STATUS_OK &&
                      qw_pdf_edit_draw_at(reopened, 1u, &rd1) ==
                          QW_STATUS_OK,
                  "%s: reopened initial project has both baseline draws", label);
            rsnap = snapshot_m2(reopened, label);
            check(snap != NULL && rsnap != NULL &&
                      check_m2_state_equal(snap, rsnap, label),
                  "%s: reopened initial text/maps equal baseline", label);
            report = qw_report_create();
            have_reopened = write_editor(reopened, &reopened_out, report);
            check(have_reopened && !qw_report_failed(report),
                  "%s: reopened initial editor writes", label);
            qw_report_destroy(report);
            report = NULL;
            if (have_base && have_reopened) {
                check(blob_equals(&baseline.buffer, &reopened_out.buffer),
                      "%s: reopened initial output equals baseline byte-for-byte",
                      label);
            }
            check(save_project_checked(reopened, &reopened_blob, label) &&
                      blob_equals(&blob, &reopened_blob),
                  "%s: save immediately after opening is byte-deterministic",
                  label);
            qw_pdf_edit_text_snapshot_release(rsnap);
            qw_pdf_edit_close(reopened);
        }
    }
    if (blob.data != NULL) qw_buffer_free(&blob);
    if (reopened_blob.data != NULL) qw_buffer_free(&reopened_blob);
    if (have_reopened && reopened_out.buffer.data != NULL) {
        qw_buffer_free(&reopened_out.buffer);
    }
    if (have_base && baseline.buffer.data != NULL) {
        qw_buffer_free(&baseline.buffer);
    }
    qw_pdf_edit_text_snapshot_release(snap);
    if (report != NULL) qw_report_destroy(report);
}
static int project_replace_solid(QwPdfEdit *edit, uint64_t id, uint8_t r,
                                 uint8_t g, uint8_t b, const char *label) {
    uint8_t rgba[16 * 16 * 4];
    QwReport *report = qw_report_create();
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
    qw_report_destroy(report);
    return ok;
}

/* ---------------------------------------------------------- D3B failures --- */

static void test_project_failures(void) {
    const char *label = "d3b-failures";
    uint8_t *input = NULL;
    size_t input_size = 0u;
    QwReport *report;
    QwPdfEdit *edit = NULL;
    QwPdfEditTextSnapshot *snap = NULL;
    QwPdfEditHistoryInfo before_hist;
    QwPdfEditHistoryInfo after_hist;
    QwBuffer blob;
    QwBuffer orig;
    QwBuffer m;
    QwPdfEditDraw draws[2];
    uint8_t rgba[16 * 16 * 4];
    QwPdfEditRgba8 block;
    size_t event_start;
    size_t footer_start;
    size_t cut_sizes[16];
    size_t cut_count = 0u;
    size_t i;
    uint64_t old_value;

    memset(&blob, 0, sizeof(blob));
    memset(&orig, 0, sizeof(orig));
    memset(&m, 0, sizeof(m));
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
    check(qw_pdf_edit_draw_at(edit, 0u, &draws[0]) == QW_STATUS_OK &&
              qw_pdf_edit_draw_at(edit, 1u, &draws[1]) == QW_STATUS_OK,
          "%s: baseline draws", label);
    snap = snapshot_m2(edit, label);
    fill_rgba_solid(rgba, 16u, 16u, 10u, 20u, 30u);
    memset(&block, 0, sizeof(block));
    block.width = 16u;
    block.height = 16u;
    block.pixels = rgba;
    block.size = sizeof(rgba);
    report = qw_report_create();
    check(qw_pdf_edit_replace_draw_rgba8(edit, draws[1].instance_id, &block,
                                         NULL, report) == QW_STATUS_OK &&
              !qw_report_failed(report),
          "%s: journal-producing replace succeeds", label);
    qw_report_destroy(report);
    report = qw_report_create();
    check(qw_pdf_edit_undo(edit, report) == QW_STATUS_OK,
          "%s: journal-producing undo succeeds", label);
    qw_report_destroy(report);
    report = qw_report_create();
    check(qw_pdf_edit_set_history_limit(edit, 4u, report) == QW_STATUS_OK &&
              !qw_report_failed(report),
          "%s: journal-producing history-limit change succeeds", label);
    qw_report_destroy(report);
    read_history(edit, &before_hist, label);
    check(save_project_checked(edit, &blob, label),
          "%s: save project with replace+undo+limit journal", label);
    check(blob.size > 80u + input_size + 64u,
          "%s: project includes base, events and footer", label);
    check_project_header(&blob, input_size, 3u, label);
    check(blob_copy(&blob, &orig) && blob_equals(&blob, &orig),
          "%s: preserve original project bytes for immutability checks", label);
    event_start = 80u + input_size;
    footer_start = blob.size - 64u;
    check(event_start + 32u + sizeof(rgba) + 32u + 32u <= footer_start,
          "%s: journal layout matches replace+undo+history-limit events",
          label);

    /* Magic/version/endian/ABI/header-field validation. */
    check(blob_copy(&blob, &m), "%s: copy for bad magic", label);
    m.data[0] ^= 0x01u;
    check_open_project_rejected(&m, m.size, NULL, QW_STATUS_ERR_FORMAT,
                                QW_PDF_EDIT_PROJECT_ERROR_BAD_MAGIC,
                                "bad-magic");
    if (m.data != NULL) qw_buffer_free(&m);
    check(blob_copy(&blob, &m), "%s: copy for bad version", label);
    t_write_u32(m.data + 8u, QW_PDF_EDIT_PROJECT_VERSION + 1u);
    check_open_project_rejected(&m, m.size, NULL,
                                QW_STATUS_ERR_UNSUPPORTED,
                                QW_PDF_EDIT_PROJECT_ERROR_UNSUPPORTED_VERSION,
                                "bad-version");
    if (m.data != NULL) qw_buffer_free(&m);
    check(blob_copy(&blob, &m), "%s: copy for endian mismatch", label);
    t_write_u32(m.data + 12u, 0x04030201u);
    check_open_project_rejected(&m, m.size, NULL,
                                QW_STATUS_ERR_UNSUPPORTED,
                                QW_PDF_EDIT_PROJECT_ERROR_UNSUPPORTED_ABI,
                                "bad-endian");
    if (m.data != NULL) qw_buffer_free(&m);
    check(blob_copy(&blob, &m), "%s: copy for ABI mismatch", label);
    t_write_u32(m.data + 60u, 32u);
    check_open_project_rejected(&m, m.size, NULL,
                                QW_STATUS_ERR_UNSUPPORTED,
                                QW_PDF_EDIT_PROJECT_ERROR_UNSUPPORTED_ABI,
                                "bad-abi");
    if (m.data != NULL) qw_buffer_free(&m);
    check(blob_copy(&blob, &m), "%s: copy for header flags", label);
    t_write_u32(m.data + 20u, 1u);
    t_recompute_crc(&m);
    check_open_project_rejected(&m, m.size, NULL, QW_STATUS_ERR_FORMAT,
                                QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                                "header-flags");
    if (m.data != NULL) qw_buffer_free(&m);
    check(blob_copy(&blob, &m), "%s: copy for header size", label);
    t_write_u32(m.data + 16u, 64u);
    t_recompute_crc(&m);
    check_open_project_rejected(&m, m.size, NULL, QW_STATUS_ERR_FORMAT,
                                QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                                "header-size");
    if (m.data != NULL) qw_buffer_free(&m);
    check(blob_copy(&blob, &m), "%s: copy for footer size", label);
    t_write_u32(m.data + 56u, 72u);
    t_recompute_crc(&m);
    check_open_project_rejected(&m, m.size, NULL, QW_STATUS_ERR_FORMAT,
                                QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                                "footer-size");
    if (m.data != NULL) qw_buffer_free(&m);

    /* CRC corruption without a recomputed CRC. */
    check(blob_copy(&blob, &m), "%s: copy for CRC tamper", label);
    m.data[80u + 10u] ^= 0x01u;
    check_open_project_rejected(&m, m.size, NULL, QW_STATUS_ERR_FORMAT,
                                QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                                "crc-tamper");
    if (m.data != NULL) qw_buffer_free(&m);

    /* Length tampering with a recomputed CRC (structural checks). */
    check(blob_copy(&blob, &m), "%s: copy for total-size too large", label);
    t_write_u32(m.data + 24u,
                (uint32_t)((uint64_t)m.size + 10u));
    t_recompute_crc(&m);
    check_open_project_rejected(&m, m.size, NULL, QW_STATUS_ERR_FORMAT,
                                QW_PDF_EDIT_PROJECT_ERROR_TRUNCATED,
                                "total-size-too-large");
    if (m.data != NULL) qw_buffer_free(&m);
    check(blob_copy(&blob, &m), "%s: copy for total-size too small", label);
    t_write_u32(m.data + 24u,
                (uint32_t)((uint64_t)m.size - 10u));
    t_write_u32(m.data + 28u, 0u);
    t_recompute_crc(&m);
    check_open_project_rejected(&m, m.size, NULL, QW_STATUS_ERR_FORMAT,
                                QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                                "total-size-too-small");
    if (m.data != NULL) qw_buffer_free(&m);
    check(blob_copy(&blob, &m), "%s: copy for payload-size tamper", label);
    old_value = t_read_u64(m.data + 48u);
    t_write_u32(m.data + 48u, (uint32_t)(old_value + 1u));
    t_write_u32(m.data + 52u, 0u);
    t_recompute_crc(&m);
    check_open_project_rejected(&m, m.size, NULL, QW_STATUS_ERR_FORMAT,
                                QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                                "payload-size-tamper");
    if (m.data != NULL) qw_buffer_free(&m);
    check(blob_copy(&blob, &m), "%s: copy for base-size tamper", label);
    old_value = t_read_u64(m.data + 32u);
    t_write_u32(m.data + 32u, (uint32_t)(old_value + 8u));
    t_write_u32(m.data + 36u, 0u);
    t_recompute_crc(&m);
    check_open_project_rejected(&m, m.size, NULL,
                                QW_STATUS_ERR_FORMAT, NULL,
                                "base-size-tamper");
    if (m.data != NULL) qw_buffer_free(&m);
    check(blob_copy(&blob, &m), "%s: copy for event-count limit", label);
    t_write_u32(m.data + 40u, QW_PDF_EDIT_PROJECT_MAX_EVENTS + 1u);
    t_write_u32(m.data + 44u, 0u);
    t_recompute_crc(&m);
    check_open_project_rejected(&m, m.size, NULL,
                                QW_STATUS_ERR_RESOURCE_LIMIT,
                                QW_PDF_EDIT_PROJECT_ERROR_LIMIT,
                                "event-count-limit");
    if (m.data != NULL) qw_buffer_free(&m);
    check(blob_copy(&blob, &m), "%s: copy for extra counted event", label);
    t_write_u32(m.data + 40u, 4u);
    t_recompute_crc(&m);
    check_open_project_rejected(&m, m.size, NULL, QW_STATUS_ERR_FORMAT,
                                QW_PDF_EDIT_PROJECT_ERROR_TRUNCATED,
                                "extra-event-count");
    if (m.data != NULL) qw_buffer_free(&m);
    check(blob_copy(&blob, &m), "%s: copy for trailing bytes", label);
    {
        uint8_t extra = 0x5au;
        check(qw_buffer_append(&m, &extra, 1u) == QW_STATUS_OK,
              "%s: append trailing byte", label);
        check_open_project_rejected(&m, m.size, NULL, QW_STATUS_ERR_FORMAT,
                                    QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                                    "trailing-bytes");
    }
    if (m.data != NULL) qw_buffer_free(&m);

    /* Event record tampering (with recomputed CRC). */
    check(blob_copy(&blob, &m), "%s: copy for unknown event type", label);
    t_write_u32(m.data + event_start + 0u, 99u);
    t_recompute_crc(&m);
    check_open_project_rejected(&m, m.size, NULL, QW_STATUS_ERR_FORMAT,
                                QW_PDF_EDIT_PROJECT_ERROR_INVALID_EVENT,
                                "unknown-event-type");
    if (m.data != NULL) qw_buffer_free(&m);
    check(blob_copy(&blob, &m), "%s: copy for event reserved field", label);
    t_write_u32(m.data + event_start + 12u, 1u);
    t_recompute_crc(&m);
    check_open_project_rejected(&m, m.size, NULL, QW_STATUS_ERR_FORMAT,
                                QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                                "event-reserved");
    if (m.data != NULL) qw_buffer_free(&m);
    check(blob_copy(&blob, &m), "%s: copy for event data length", label);
    old_value = t_read_u64(m.data + event_start + 24u);
    t_write_u32(m.data + event_start + 24u, (uint32_t)(old_value + 1u));
    t_write_u32(m.data + event_start + 28u, 0u);
    t_recompute_crc(&m);
    check_open_project_rejected(&m, m.size, NULL, QW_STATUS_ERR_FORMAT,
                                QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                                "event-data-length");
    if (m.data != NULL) qw_buffer_free(&m);
    check(blob_copy(&blob, &m), "%s: copy for footer revision tamper", label);
    old_value = t_read_u64(m.data + footer_start + 32u);
    t_write_u32(m.data + footer_start + 32u,
                (uint32_t)(old_value + 1u));
    t_write_u32(m.data + footer_start + 36u, 0u);
    t_recompute_crc(&m);
    check_open_project_rejected(&m, m.size, NULL, QW_STATUS_ERR_FORMAT,
                                QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                                "footer-state-mismatch");
    if (m.data != NULL) qw_buffer_free(&m);
    check(blob_copy(&blob, &m), "%s: copy for corrupt base PDF", label);
    memcpy(m.data + 80u, "notpdf!!", 8u);
    t_recompute_crc(&m);
    check_open_project_rejected(&m, m.size, NULL, QW_STATUS_OK, NULL,
                                "corrupt-base-with-valid-crc");
    if (m.data != NULL) qw_buffer_free(&m);

    /* Truncation at many offsets / inside events / footer. */
    cut_sizes[cut_count++] = 0u;
    cut_sizes[cut_count++] = 1u;
    cut_sizes[cut_count++] = 7u;
    cut_sizes[cut_count++] = 8u;
    cut_sizes[cut_count++] = 16u;
    cut_sizes[cut_count++] = 79u;
    cut_sizes[cut_count++] = 80u;
    cut_sizes[cut_count++] = 81u;
    cut_sizes[cut_count++] = 80u + input_size / 2u;
    cut_sizes[cut_count++] = event_start + 5u;
    cut_sizes[cut_count++] = event_start + 31u;
    cut_sizes[cut_count++] = event_start + 33u;
    cut_sizes[cut_count++] = blob.size / 2u;
    cut_sizes[cut_count++] = footer_start + 10u;
    cut_sizes[cut_count++] = footer_start + 63u;
    cut_sizes[cut_count++] = blob.size - 1u;
    for (i = 0u; i < cut_count; i++) {
        char cut_label[64];
        snprintf(cut_label, sizeof(cut_label), "truncated-%zu", cut_sizes[i]);
        check_open_project_rejected(&blob, cut_sizes[i], NULL,
                                    QW_STATUS_OK, NULL, cut_label);
    }

    /* Limits too small for the base PDF: clean rejection, no output editor. */
    {
        QwLimits limits;
        qw_limits_init(&limits);
        limits.max_bytes = 32u;
        check_open_project_rejected(&blob, blob.size, &limits,
                                    QW_STATUS_OK, NULL, "tiny-limits");
    }

    /* NULL/invalid argument matrix + out_project clearing. */
    {
        QwBuffer cleared;
        QwReport *ar = qw_report_create();
        memset(&cleared, 0xa5, sizeof(cleared));
        check(qw_pdf_edit_save_project(NULL, &cleared, ar) ==
                      QW_STATUS_ERR_INVALID_ARGUMENT &&
                  cleared.data == NULL && cleared.size == 0u &&
                  cleared.capacity == 0u &&
                  report_has_error(ar, "pdf/edit_invalid_argument"),
              "%s: save_project(NULL edit) rejects and zeroes the output buffer",
              label);
        qw_report_destroy(ar);
        ar = qw_report_create();
        check(qw_pdf_edit_save_project(edit, NULL, ar) ==
                      QW_STATUS_ERR_INVALID_ARGUMENT &&
                  report_has_error(ar, "pdf/edit_invalid_argument"),
              "%s: save_project(edit,NULL output) rejects", label);
        qw_report_destroy(ar);
        ar = qw_report_create();
        {
            QwPdfEdit *bad = (QwPdfEdit *)(uintptr_t)1;
            check(qw_pdf_edit_open_project(NULL, 0u, NULL, ar, &bad) ==
                          QW_STATUS_ERR_INVALID_ARGUMENT &&
                      bad == NULL &&
                      report_has_error(ar, "pdf/edit_invalid_argument"),
                  "%s: open_project(NULL data) rejects and clears out_edit",
                  label);
        }
        qw_report_destroy(ar);
        ar = qw_report_create();
        check(qw_pdf_edit_open_project(blob.data, blob.size, NULL, ar, NULL) ==
                      QW_STATUS_ERR_INVALID_ARGUMENT &&
                  report_has_error(ar, "pdf/edit_invalid_argument"),
              "%s: open_project(NULL out_edit) rejects", label);
        qw_report_destroy(ar);
        ar = qw_report_create();
        {
            QwPdfEdit *bad = (QwPdfEdit *)(uintptr_t)1;
            check(qw_pdf_edit_open_project(NULL, blob.size, NULL, ar, &bad) ==
                          QW_STATUS_ERR_INVALID_ARGUMENT &&
                      bad == NULL,
                  "%s: open_project(NULL data, nonzero size) rejects", label);
        }
        qw_report_destroy(ar);
        ar = qw_report_create();
        {
            QwPdfEdit *bad = (QwPdfEdit *)(uintptr_t)1;
            check(qw_pdf_edit_open_project(blob.data, 0u, NULL, ar, &bad) ==
                          QW_STATUS_ERR_INVALID_ARGUMENT &&
                      bad == NULL,
                  "%s: open_project(nonzero data, zero size) rejects", label);
        }
        qw_report_destroy(ar);
    }

    /* Source blob bytes were never mutated, and failed saves/failed opens
     * did not change the editor or its deterministic save output. */
    check(blob_equals(&blob, &orig),
          "%s: failed open attempts never mutate the source blob", label);
    read_history(edit, &after_hist, label);
    history_equals(&before_hist, &after_hist,
                   "editor history unchanged after failed operations");
    check(save_project_checked(edit, &m, "post-failure-save") &&
              blob_equals(&blob, &m),
          "%s: failed saves/opens leave deterministic project output unchanged",
          label);
    if (m.data != NULL) qw_buffer_free(&m);
    if (blob.data != NULL) qw_buffer_free(&blob);
    if (orig.data != NULL) qw_buffer_free(&orig);
    free(input);
    qw_pdf_edit_text_snapshot_release(snap);
    qw_pdf_edit_close(edit);
}

/* --------------------------------------------- D3B history limit/cursor --- */

static void test_project_history_limit_and_redo(void) {
    const char *label = "d3b-limit-redo";
    uint8_t *input = NULL;
    size_t input_size = 0u;
    QwReport *report;
    QwPdfEdit *edit = NULL;
    QwPdfEdit *reopened = NULL;
    QwPdfEdit *reopened2 = NULL;
    QwPdfEditDraw draws[2];
    QwPdfEditHistoryInfo h_orig;
    QwPdfEditHistoryInfo h_limit2;
    QwPdfEditHistoryInfo h_lower;
    QwPdfEditHistoryInfo h_saved;
    QwPdfEditHistoryInfo h_reopen;
    QwPdfEditTextSnapshot *baseline_snap = NULL;
    QwPdfEditTextSnapshot *tmp_snap = NULL;
    QwTestOutput out_rev3;
    QwTestOutput out_rev2;
    QwTestOutput out_rev1;
    QwTestOutput out_tmp;
    QwBuffer blob_limit2;
    QwBuffer blob_limit1;
    QwBuffer resave;
    int have_rev3 = 0, have_rev2 = 0, have_rev1 = 0;

    memset(&out_rev3, 0, sizeof(out_rev3));
    memset(&out_rev2, 0, sizeof(out_rev2));
    memset(&out_rev1, 0, sizeof(out_rev1));
    memset(&out_tmp, 0, sizeof(out_tmp));
    memset(&blob_limit2, 0, sizeof(blob_limit2));
    memset(&blob_limit1, 0, sizeof(blob_limit1));
    memset(&resave, 0, sizeof(resave));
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
    baseline_snap = snapshot_m2(edit, label);
    check(qw_pdf_edit_draw_at(edit, 0u, &draws[0]) == QW_STATUS_OK &&
              qw_pdf_edit_draw_at(edit, 1u, &draws[1]) == QW_STATUS_OK,
          "%s: baseline draws", label);
    report = qw_report_create();
    check(qw_pdf_edit_set_history_limit(edit, 2u, report) == QW_STATUS_OK,
          "%s: set history limit 2", label);
    qw_report_destroy(report);
    check(project_replace_solid(edit, draws[1].instance_id, 255u, 255u, 0u,
                                label),
          "%s: limit color 1 yellow", label);
    check(project_replace_solid(edit, draws[1].instance_id, 0u, 255u, 255u,
                                label),
          "%s: limit color 2 cyan", label);
    report = qw_report_create();
    {
        uint8_t rgba[16 * 16 * 4];
        QwPdfEditRgba8 block;
        QwStatus st;
        fill_rgba_solid(rgba, 16u, 16u, 255u, 0u, 255u);
        memset(&block, 0, sizeof(block));
        block.width = 16u;
        block.height = 16u;
        block.pixels = rgba;
        block.size = sizeof(rgba);
        st = qw_pdf_edit_replace_draw_rgba8(edit, draws[1].instance_id,
                                             &block, NULL, report);
        check(st == QW_STATUS_OK &&
                  report_has_warning(report, "pdf/edit_history_truncated"),
              "%s: edit 3 reaches bound and reports truncation", label);
    }
    qw_report_destroy(report);
    read_history(edit, &h_orig, label);
    check(h_orig.history_limit == 2u && h_orig.revision == 3u &&
              h_orig.next_revision == 4u && h_orig.undo_depth == 2u &&
              h_orig.redo_depth == 0u && h_orig.state_count == 3u &&
              h_orig.dropped_state_count == 1u &&
              h_orig.cleared_redo_count == 0u,
          "%s: bounded history state after 3 edits", label);
    report = qw_report_create();
    have_rev3 = write_editor(edit, &out_rev3, report);
    check(have_rev3 && !qw_report_failed(report),
          "%s: capture revision 3 output", label);
    qw_report_destroy(report);
    check(save_project_checked(edit, &blob_limit2, label),
          "%s: save project with limit 2 and dropped baseline", label);
    check_project_header(&blob_limit2, input_size, 4u, label);

    /* Capture original outputs after undo twice / redo twice. */
    report = qw_report_create();
    check(qw_pdf_edit_undo(edit, report) == QW_STATUS_OK,
          "%s: original undo to revision 2", label);
    qw_report_destroy(report);
    read_history(edit, &h_limit2, label);
    check(h_limit2.revision == 2u && h_limit2.undo_depth == 1u &&
              h_limit2.redo_depth == 1u && h_limit2.dropped_state_count == 1u,
          "%s: original undo reaches revision 2", label);
    report = qw_report_create();
    have_rev2 = write_editor(edit, &out_rev2, report);
    check(have_rev2 && !qw_report_failed(report),
          "%s: capture revision 2 output", label);
    qw_report_destroy(report);
    report = qw_report_create();
    check(qw_pdf_edit_undo(edit, report) == QW_STATUS_OK,
          "%s: original undo to revision 1", label);
    qw_report_destroy(report);
    read_history(edit, &h_lower, label);
    check(h_lower.revision == 1u && h_lower.undo_depth == 0u &&
              h_lower.redo_depth == 2u && h_lower.dropped_state_count == 1u,
          "%s: original undo reaches revision 1; dropped baseline unreachable",
          label);
    report = qw_report_create();
    have_rev1 = write_editor(edit, &out_rev1, report);
    check(have_rev1 && !qw_report_failed(report),
          "%s: capture revision 1 output", label);
    qw_report_destroy(report);
    report = qw_report_create();
    check(qw_pdf_edit_undo(edit, report) == QW_STATUS_ERR_EMPTY &&
              report_has_error(report, "pdf/edit_history_empty"),
          "%s: original third undo empty because baseline was dropped", label);
    qw_report_destroy(report);
    report = qw_report_create();
    check(qw_pdf_edit_redo(edit, report) == QW_STATUS_OK,
          "%s: original redo to revision 2", label);
    qw_report_destroy(report);
    report = qw_report_create();
    check(qw_pdf_edit_redo(edit, report) == QW_STATUS_OK,
          "%s: original redo to revision 3", label);
    qw_report_destroy(report);
    read_history(edit, &h_orig, label);

    /* Reopen limit-2 project and match history/outputs through undo/redo. */
    report = qw_report_create();
    check(qw_pdf_edit_open_project(blob_limit2.data, blob_limit2.size, NULL,
                                   report, &reopened) == QW_STATUS_OK &&
              reopened != NULL && !qw_report_failed(report),
          "%s: reopen limit-2 project", label);
    qw_report_destroy(report);
    if (reopened != NULL) {
        read_history(reopened, &h_reopen, label);
        history_equals(&h_orig, &h_reopen, "limit-2 reopened history");
        check(save_project_checked(reopened, &resave, label) &&
                  blob_equals(&blob_limit2, &resave),
              "%s: limit-2 project resave is byte-identical", label);
        if (resave.data != NULL) qw_buffer_free(&resave);
        report = qw_report_create();
        have_rev3 = write_editor(reopened, &out_tmp, report);
        check(have_rev3 && !qw_report_failed(report),
              "%s: reopened limit-2 writes current revision", label);
        qw_report_destroy(report);
        check(blob_equals(&out_rev3.buffer, &out_tmp.buffer),
              "%s: reopened limit-2 current output equals original revision 3",
              label);
        if (out_tmp.buffer.data != NULL) qw_buffer_free(&out_tmp.buffer);
        memset(&out_tmp, 0, sizeof(out_tmp));

        report = qw_report_create();
        check(qw_pdf_edit_undo(reopened, report) == QW_STATUS_OK,
              "%s: reopened undo to revision 2", label);
        qw_report_destroy(report);
        read_history(reopened, &h_reopen, label);
        check(h_reopen.revision == 2u && h_reopen.undo_depth == 1u &&
                  h_reopen.redo_depth == 1u,
              "%s: reopened first undo reaches revision 2", label);
        report = qw_report_create();
        check(write_editor(reopened, &out_tmp, report) &&
                  !qw_report_failed(report),
              "%s: reopened undo output writes", label);
        qw_report_destroy(report);
        check(blob_equals(&out_rev2.buffer, &out_tmp.buffer),
              "%s: reopened undo revision 2 output byte-identical", label);
        if (out_tmp.buffer.data != NULL) qw_buffer_free(&out_tmp.buffer);
        memset(&out_tmp, 0, sizeof(out_tmp));
        report = qw_report_create();
        check(qw_pdf_edit_undo(reopened, report) == QW_STATUS_OK,
              "%s: reopened undo to revision 1", label);
        qw_report_destroy(report);
        report = qw_report_create();
        check(write_editor(reopened, &out_tmp, report) &&
                  !qw_report_failed(report),
              "%s: reopened revision 1 output writes", label);
        qw_report_destroy(report);
        check(blob_equals(&out_rev1.buffer, &out_tmp.buffer),
              "%s: reopened undo revision 1 output byte-identical", label);
        if (out_tmp.buffer.data != NULL) qw_buffer_free(&out_tmp.buffer);
        memset(&out_tmp, 0, sizeof(out_tmp));
        report = qw_report_create();
        check(qw_pdf_edit_undo(reopened, report) == QW_STATUS_ERR_EMPTY &&
                  report_has_error(report, "pdf/edit_history_empty"),
              "%s: reopened third undo empty (same dropped baseline)", label);
        qw_report_destroy(report);
        report = qw_report_create();
        check(qw_pdf_edit_redo(reopened, report) == QW_STATUS_OK,
              "%s: reopened redo to revision 2", label);
        qw_report_destroy(report);
        report = qw_report_create();
        check(qw_pdf_edit_redo(reopened, report) == QW_STATUS_OK,
              "%s: reopened redo to revision 3", label);
        qw_report_destroy(report);
        read_history(reopened, &h_reopen, label);
        history_equals(&h_orig, &h_reopen, "limit-2 reopened after redo");

        /* Lower the bound at runtime, undo one step (redo available), then
         * save that cursor/branch and reopen. */
        report = qw_report_create();
        check(qw_pdf_edit_set_history_limit(reopened, 1u, report) ==
                  QW_STATUS_OK &&
                  report_has_warning(report, "pdf/edit_history_truncated"),
              "%s: lower reopened limit 2 -> 1 trims oldest state", label);
        qw_report_destroy(report);
        read_history(reopened, &h_saved, label);
        check(h_saved.history_limit == 1u && h_saved.state_count == 2u &&
                  h_saved.revision == 3u && h_saved.undo_depth == 1u &&
                  h_saved.redo_depth == 0u && h_saved.dropped_state_count == 2u,
              "%s: lowered bound retains [rev2, rev3] at rev3", label);
        report = qw_report_create();
        check(qw_pdf_edit_undo(reopened, report) == QW_STATUS_OK,
              "%s: undo after lowering limit reaches revision 2", label);
        qw_report_destroy(report);
        read_history(reopened, &h_saved, label);
        check(h_saved.history_limit == 1u && h_saved.revision == 2u &&
                  h_saved.undo_depth == 0u && h_saved.redo_depth == 1u &&
                  h_saved.state_count == 2u && h_saved.next_revision == 4u &&
                  h_saved.dropped_state_count == 2u,
              "%s: saved cursor is rev2 with one redo and limit 1", label);
        check(save_project_checked(reopened, &blob_limit1, label),
              "%s: save lowered-limit project after undo (redo branch)", label);
        check_project_header(&blob_limit1, input_size, 10u, label);
        qw_pdf_edit_close(reopened);
        reopened = NULL;
    }

    if (blob_limit1.data != NULL) {
        report = qw_report_create();
        check(qw_pdf_edit_open_project(blob_limit1.data, blob_limit1.size,
                                       NULL, report, &reopened2) ==
                  QW_STATUS_OK && reopened2 != NULL &&
                  !qw_report_failed(report),
              "%s: reopen lowered-limit project with redo cursor", label);
        qw_report_destroy(report);
        if (reopened2 != NULL) {
            read_history(reopened2, &h_reopen, label);
            history_equals(&h_saved, &h_reopen,
                           "lowered-limit reopened cursor/history");
            report = qw_report_create();
            check(write_editor(reopened2, &out_tmp, report) &&
                      !qw_report_failed(report),
                  "%s: lowered-limit reopened current output writes", label);
            qw_report_destroy(report);
            check(blob_equals(&out_rev2.buffer, &out_tmp.buffer),
                  "%s: lowered-limit reopened rev2 output byte-identical",
                  label);
            if (out_tmp.buffer.data != NULL) qw_buffer_free(&out_tmp.buffer);
            memset(&out_tmp, 0, sizeof(out_tmp));
            report = qw_report_create();
            check(qw_pdf_edit_undo(reopened2, report) == QW_STATUS_ERR_EMPTY &&
                      report_has_error(report, "pdf/edit_history_empty"),
                  "%s: reopened lowered-limit undo unavailable at cursor", label);
            qw_report_destroy(report);
            report = qw_report_create();
            check(qw_pdf_edit_redo(reopened2, report) == QW_STATUS_OK,
                  "%s: reopened lowered-limit redo to rev3", label);
            qw_report_destroy(report);
            report = qw_report_create();
            check(write_editor(reopened2, &out_tmp, report) &&
                      !qw_report_failed(report),
                  "%s: lowered-limit reopened redo output writes", label);
            qw_report_destroy(report);
            check(blob_equals(&out_rev3.buffer, &out_tmp.buffer),
                  "%s: lowered-limit reopened redo rev3 output byte-identical",
                  label);
            if (out_tmp.buffer.data != NULL) qw_buffer_free(&out_tmp.buffer);
            memset(&out_tmp, 0, sizeof(out_tmp));
            report = qw_report_create();
            check(qw_pdf_edit_redo(reopened2, report) ==
                      QW_STATUS_ERR_EMPTY &&
                      report_has_error(report, "pdf/edit_history_empty"),
                  "%s: reopened lowered-limit redo empty at rev3", label);
            qw_report_destroy(report);
            report = qw_report_create();
            tmp_snap = get_text(reopened2, 0u, report);
            check(tmp_snap != NULL && baseline_snap != NULL &&
                      check_m2_text_unchanged(baseline_snap, tmp_snap,
                                              "lowered-limit reopened text") &&
                      check_m2_snapshot(tmp_snap,
                                        "lowered-limit reopened snapshot"),
                  "%s: lowered-limit reopened text records equal baseline",
                  label);
            qw_report_destroy(report);
            qw_pdf_edit_text_snapshot_release(tmp_snap);
            qw_pdf_edit_close(reopened2);
        }
    }
    if (resave.data != NULL) qw_buffer_free(&resave);
    if (blob_limit2.data != NULL) qw_buffer_free(&blob_limit2);
    if (blob_limit1.data != NULL) qw_buffer_free(&blob_limit1);
    if (out_rev3.buffer.data != NULL) qw_buffer_free(&out_rev3.buffer);
    if (out_rev2.buffer.data != NULL) qw_buffer_free(&out_rev2.buffer);
    if (out_rev1.buffer.data != NULL) qw_buffer_free(&out_rev1.buffer);
    if (out_tmp.buffer.data != NULL) qw_buffer_free(&out_tmp.buffer);
    free(input);
    qw_pdf_edit_text_snapshot_release(baseline_snap);
    qw_pdf_edit_close(edit);
}
/* ----------------------------------- D3B operations + full history/branch --- */

static int capture_output(QwPdfEdit *edit, QwTestOutput *out,
                          const char *label) {
    QwReport *report = qw_report_create();
    int ok;
    memset(out, 0, sizeof(*out));
    ok = write_editor(edit, out, report);
    check(ok && !qw_report_failed(report),
          "%s: editor output write succeeds", label);
    qw_report_destroy(report);
    if (!ok && out->buffer.data != NULL) {
        qw_buffer_free(&out->buffer);
    }
    return ok;
}

static void test_project_operations_and_branch(void) {
    const char *label = "d3b-ops-history";
    uint8_t *input = NULL;
    size_t input_size = 0u;
    QwReport *report;
    QwPdfEdit *edit = NULL;
    QwPdfEdit *reopened = NULL;
    QwPdfEdit *branch_editor = NULL;
    QwPdfEditDraw draws[2];
    QwPdfEditDraw draw;
    QwPdfEditTextSnapshot *snaps[5];
    QwTestOutput outs[5];
    QwTestOutput temp_out;
    QwTestOutput branch_out;
    QwPdfEditHistoryInfo hists[5];
    QwPdfEditHistoryInfo h_branch;
    QwPdfEditHistoryInfo h_before_branch;
    QwPdfEditHistoryInfo h_from_branch;
    QwPdfEditTextSnapshot *snap_final = NULL;
    QwPdfEditTextSnapshot *snap_temp = NULL;
    QwPdfEditTextSnapshot *branch_snap = NULL;
    QwBuffer blob_ops;
    QwBuffer blob_ref;
    QwBuffer blob_branch;
    QwBuffer blob_branch_ref;
    QwBuffer resave;
    QwBuffer resave2;
    uint8_t rgba[16 * 16 * 4];
    uint8_t color_b[16 * 16 * 3];
    uint8_t color_d[16 * 16 * 3];
    QwPdfEditRgba8 block;
    size_t i;
    int ok;
    int have_ops_blob = 0, have_branch_blob = 0;

    memset(snaps, 0, sizeof(snaps));
    memset(outs, 0, sizeof(outs));
    memset(&temp_out, 0, sizeof(temp_out));
    memset(&branch_out, 0, sizeof(branch_out));
    memset(&blob_ops, 0, sizeof(blob_ops));
    memset(&blob_ref, 0, sizeof(blob_ref));
    memset(&blob_branch, 0, sizeof(blob_branch));
    memset(&blob_branch_ref, 0, sizeof(blob_branch_ref));
    memset(&resave, 0, sizeof(resave));
    memset(&resave2, 0, sizeof(resave2));
    for (i = 0u; i < 16u * 16u; i++) {
        color_b[i * 3u + 0u] = 11u; color_b[i * 3u + 1u] = 22u; color_b[i * 3u + 2u] = 33u;
        color_d[i * 3u + 0u] = 77u; color_d[i * 3u + 1u] = 88u; color_d[i * 3u + 2u] = 99u;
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
    check(qw_pdf_edit_draw_at(edit, 0u, &draws[0]) == QW_STATUS_OK &&
              qw_pdf_edit_draw_at(edit, 1u, &draws[1]) == QW_STATUS_OK,
          "%s: baseline M2 draws", label);
    snaps[0] = snapshot_m2(edit, "ops-baseline");
    check(capture_output(edit, &outs[0], "ops-baseline"), "%s: baseline output",
          label);
    read_history(edit, &hists[0], "ops-baseline");
    check(hists[0].revision == 0u && hists[0].next_revision == 1u &&
              hists[0].undo_depth == 0u && hists[0].redo_depth == 0u &&
              hists[0].state_count == 1u,
          "%s: baseline history state", label);

    /* rev1: replace-all shared image with a patterned RGB image. */
    fill_rgba_pattern(rgba, 16u, 16u);
    memset(&block, 0, sizeof(block));
    block.width = 16u; block.height = 16u;
    block.pixels = rgba; block.size = sizeof(rgba);
    report = qw_report_create();
    {
        QwPdfEditReplaceAllInfo info;
        memset(&info, 0, sizeof(info));
        check(qw_pdf_edit_replace_all_rgba8(edit, draws[0].instance_id, &block,
                                             &info, report) == QW_STATUS_OK &&
                  !qw_report_failed(report) &&
                  info.affected_draw_count == 2u &&
                  info.affected_page_count == 1u && info.revision == 1u,
              "%s: rev1 replace-all affects both shared draws", label);
    }
    qw_report_destroy(report);
    read_history(edit, &hists[1], "ops-rev1");
    check(hists[1].revision == 1u && hists[1].next_revision == 2u &&
              hists[1].undo_depth == 1u && hists[1].redo_depth == 0u,
          "%s: rev1 history state", label);
    snaps[1] = snapshot_m2(edit, "ops-rev1");
    check(check_m2_text_unchanged(snaps[0], snaps[1], "ops-rev1-text"),
          "%s: rev1 text records unchanged", label);
    check(capture_output(edit, &outs[1], "ops-rev1"), "%s: rev1 output",
          label);

    /* rev2: replace draw 1 with solid RGB(11,22,33). */
    check(project_replace_solid(edit, draws[1].instance_id, 11u, 22u, 33u,
                                "ops-rev2"),
          "%s: rev2 replace draw1", label);
    read_history(edit, &hists[2], "ops-rev2");
    check(hists[2].revision == 2u && hists[2].next_revision == 3u &&
              hists[2].undo_depth == 2u && hists[2].redo_depth == 0u,
          "%s: rev2 history state", label);
    snaps[2] = snapshot_m2(edit, "ops-rev2");
    check(check_m2_text_unchanged(snaps[0], snaps[2], "ops-rev2-text"),
          "%s: rev2 text records unchanged", label);
    check(capture_output(edit, &outs[2], "ops-rev2"), "%s: rev2 output",
          label);

    /* rev3: grayscale draw 0 (currently the patterned shared image). */
    report = qw_report_create();
    ok = qw_pdf_edit_grayscale(edit, draws[0].instance_id, NULL, report) ==
             QW_STATUS_OK &&
         !qw_report_failed(report);
    check(ok, "%s: rev3 grayscale draw0 succeeds", label);
    qw_report_destroy(report);
    read_history(edit, &hists[3], "ops-rev3");
    check(hists[3].revision == 3u && hists[3].next_revision == 4u &&
              hists[3].undo_depth == 3u && hists[3].redo_depth == 0u,
          "%s: rev3 history state", label);
    snaps[3] = snapshot_m2(edit, "ops-rev3");
    check(check_m2_text_unchanged(snaps[0], snaps[3], "ops-rev3-text"),
          "%s: rev3 text records unchanged", label);
    check(capture_output(edit, &outs[3], "ops-rev3"), "%s: rev3 output",
          label);

    /* rev4: delete draw 0; surviving sibling keeps id/slot and draw1 pixels. */
    report = qw_report_create();
    ok = qw_pdf_edit_delete_draw(edit, draws[0].instance_id, NULL, report) ==
             QW_STATUS_OK &&
         !qw_report_failed(report);
    check(ok, "%s: rev4 delete draw0 succeeds", label);
    qw_report_destroy(report);
    read_history(edit, &hists[4], "ops-rev4");
    check(hists[4].revision == 4u && hists[4].next_revision == 5u &&
              hists[4].undo_depth == 4u && hists[4].redo_depth == 0u &&
              hists[4].state_count == 5u && hists[4].dropped_state_count == 0u &&
              hists[4].cleared_redo_count == 0u,
          "%s: rev4 history state after replace-all/replace/gray/delete", label);
    check(qw_pdf_edit_draw_count(edit) == 1u &&
              qw_pdf_edit_draw_at(edit, 0u, &draw) == QW_STATUS_OK &&
              draw.instance_id == draws[1].instance_id &&
              draw.draw_index == draws[1].draw_index,
          "%s: rev4 has only surviving sibling with stable id", label);
    check_draw_rgb(edit, draw.instance_id, color_b, sizeof(color_b), 16u, 16u,
                   label);
    snap_final = snapshot_m2(edit, "ops-final");
    snaps[4] = snap_final;
    snap_final = NULL;
    check(check_m2_text_unchanged(snaps[0], snaps[4], "ops-final-text"),
          "%s: final state keeps baseline D2 text records", label);
    check(capture_output(edit, &outs[4], "ops-final"), "%s: final output",
          label);

    check(save_project_checked(edit, &blob_ops, label),
          "%s: save project after all write operations", label);
    have_ops_blob = 1;
    check_project_header(&blob_ops, input_size, 4u, label);
    check(blob_copy(&blob_ops, &blob_ref), "%s: keep copy of ops project blob",
          label);

    /* Capture every original editor state/output/snapshot via undo/redo. */
    for (i = 4u; i > 0u; i--) {
        size_t target = i - 1u;
        report = qw_report_create();
        ok = qw_pdf_edit_undo(edit, report) == QW_STATUS_OK &&
             !qw_report_failed(report);
        check(ok, "%s: original undo to revision %zu", label, target);
        qw_report_destroy(report);
        read_history(edit, &hists[target], "ops-original-undo-history");
        check(hists[target].revision == (uint64_t)target &&
                  hists[target].next_revision == 5u &&
                  hists[target].undo_depth == target &&
                  hists[target].redo_depth == 4u - target &&
                  hists[target].state_count == 5u,
              "%s: original state at revision %zu has expected history", label,
              target);
        if (target != 0u) {
            /* The revision snapshots captured while applying the operations
             * are replaced by the state captured through undo; release the
             * earlier snapshot first (its layout snapshot owns buffers). */
            if (snaps[target] != NULL) {
                qw_pdf_edit_text_snapshot_release(snaps[target]);
            }
            snaps[target] = snapshot_m2(edit, "ops-original-state");
        } else {
            QwPdfEditTextSnapshot *s0 = snapshot_m2(edit, "ops-original-rev0");
            check(s0 != NULL && snaps[0] != NULL &&
                      check_m2_state_equal(snaps[0], s0,
                                           "ops-original-rev0-state"),
                  "%s: original undo to revision 0 restores baseline state",
                  label);
            qw_pdf_edit_text_snapshot_release(s0);
        }
        check(capture_output(edit, &temp_out, "ops-original-undo-output"),
              "%s: capture original undo output rev %zu", label, target);
        if (target != 0u) {
            /* Revision outputs captured while applying the operations are
             * replaced by the bytes written after undo; free the earlier
             * sink buffer instead of overwriting its only pointer. */
            if (outs[target].buffer.data != NULL) {
                qw_buffer_free(&outs[target].buffer);
                memset(&outs[target], 0, sizeof(outs[target]));
            }
            outs[target] = temp_out;
            memset(&temp_out, 0, sizeof(temp_out));
        } else {
            check(blob_equals(&outs[0].buffer, &temp_out.buffer),
                  "%s: original undo to rev0 output equals baseline", label);
            qw_buffer_free(&temp_out.buffer);
            memset(&temp_out, 0, sizeof(temp_out));
        }
    }
    report = qw_report_create();
    check(qw_pdf_edit_undo(edit, report) == QW_STATUS_ERR_EMPTY &&
              report_has_error(report, "pdf/edit_history_empty"),
          "%s: original undo empty at revision 0", label);
    qw_report_destroy(report);
    for (i = 1u; i <= 4u; i++) {
        QwPdfEditHistoryInfo hi;
        report = qw_report_create();
        ok = qw_pdf_edit_redo(edit, report) == QW_STATUS_OK &&
             !qw_report_failed(report);
        check(ok, "%s: original redo to revision %zu", label, i);
        qw_report_destroy(report);
        read_history(edit, &hi, "ops-original-redo-history");
        history_equals(&hists[i], &hi, "original redo history matches state");
        check(capture_output(edit, &temp_out, "ops-original-redo-output"),
              "%s: capture original redo output rev %zu", label, i);
        check(blob_equals(&outs[i].buffer, &temp_out.buffer),
              "%s: original redo output rev %zu repeats earlier state", label, i);
        qw_buffer_free(&temp_out.buffer);
        memset(&temp_out, 0, sizeof(temp_out));
    }
    report = qw_report_create();
    check(qw_pdf_edit_redo(edit, report) == QW_STATUS_ERR_EMPTY &&
              report_has_error(report, "pdf/edit_history_empty"),
          "%s: original redo empty at top revision", label);
    qw_report_destroy(report);
    read_history(edit, &hists[4], "ops-final-history");

    /* Close original + free input; reopen project and overwrite/free blob. */
    qw_pdf_edit_close(edit);
    edit = NULL;
    memset(input, 0, input_size);
    free(input);
    input = NULL;
    report = qw_report_create();
    ok = qw_pdf_edit_open_project(blob_ops.data, blob_ops.size, NULL, report,
                                  &reopened) == QW_STATUS_OK &&
         reopened != NULL && !qw_report_failed(report);
    check(ok, "%s: reopen project after original editor/input freed", label);
    qw_report_destroy(report);
    if (ok && reopened != NULL) {
        /* The editor must no longer depend on the caller's blob buffer. */
        memset(blob_ops.data, 0xa5, blob_ops.size);
        qw_buffer_free(&blob_ops);
        memset(&blob_ops, 0, sizeof(blob_ops));
        {
            QwPdfEditHistoryInfo rh;
            QwPdfEditTextSnapshot *rsnap = NULL;
            QwPdfEditDraw rd;
            read_history(reopened, &rh, "ops-reopen");
            history_equals(&hists[4], &rh, "ops reopened final history");
            check(qw_pdf_edit_draw_count(reopened) == 1u &&
                      qw_pdf_edit_draw_at(reopened, 0u, &rd) == QW_STATUS_OK &&
                      rd.instance_id == draws[1].instance_id &&
                      rd.draw_index == draws[1].draw_index,
                  "%s: reopened final draw enumeration/id matches original",
                  label);
            check_draw_rgb(reopened, rd.instance_id, color_b, sizeof(color_b),
                           16u, 16u, label);
            rsnap = snapshot_m2(reopened, "ops-reopen");
            check(rsnap != NULL && snaps[4] != NULL &&
                      check_m2_state_equal(snaps[4], rsnap,
                                           "ops-reopen-final-state"),
                  "%s: reopened final text/font maps equal original final state",
                  label);
            check(capture_output(reopened, &temp_out, "ops-reopen-output"),
                  "%s: reopened final output writes", label);
            check(blob_equals(&outs[4].buffer, &temp_out.buffer),
                  "%s: reopened final output equals original final output",
                  label);
            qw_buffer_free(&temp_out.buffer);
            memset(&temp_out, 0, sizeof(temp_out));
            check(save_project_checked(reopened, &resave, "ops-reopen-resave") &&
                      blob_equals(&blob_ref, &resave),
                  "%s: saving immediately after reopen is byte-identical to "
                  "the saved project", label);
            if (resave.data != NULL) qw_buffer_free(&resave);
            qw_pdf_edit_text_snapshot_release(rsnap);
        }

        /* Reopened undo all the way, comparing each state/output to original. */
        for (i = 4u; i > 0u; i--) {
            size_t target = i - 1u;
            QwPdfEditHistoryInfo rh;
            report = qw_report_create();
            ok = qw_pdf_edit_undo(reopened, report) == QW_STATUS_OK &&
                 !qw_report_failed(report);
            check(ok, "%s: reopened undo to revision %zu", label, target);
            qw_report_destroy(report);
            read_history(reopened, &rh, "ops-reopen-undo-history");
            history_equals(&hists[target], &rh,
                           "reopened undo history matches original state");
            snap_temp = snapshot_m2(reopened, "ops-reopen-undo");
            check(snap_temp != NULL && snaps[target] != NULL &&
                      check_m2_state_equal(snaps[target], snap_temp,
                                           "ops-reopen-undo-state"),
                  "%s: reopened undo rev %zu text/font maps equal original",
                  label, target);
            qw_pdf_edit_text_snapshot_release(snap_temp);
            snap_temp = NULL;
            check(capture_output(reopened, &temp_out, "ops-reopen-undo-out"),
                  "%s: reopened undo rev %zu writes", label, target);
            check(blob_equals(&outs[target].buffer, &temp_out.buffer),
                  "%s: reopened undo rev %zu output byte-identical", label,
                  target);
            qw_buffer_free(&temp_out.buffer);
            memset(&temp_out, 0, sizeof(temp_out));
        }
        report = qw_report_create();
        check(qw_pdf_edit_undo(reopened, report) == QW_STATUS_ERR_EMPTY &&
                  report_has_error(report, "pdf/edit_history_empty"),
              "%s: reopened undo empty at rev0", label);
        qw_report_destroy(report);
        {
            QwPdfEditHistoryInfo rh;
            read_history(reopened, &rh, "ops-reopen-bottom");
            history_equals(&hists[0], &rh, "reopened bottom history");
        }
        for (i = 1u; i <= 4u; i++) {
            QwPdfEditHistoryInfo rh;
            report = qw_report_create();
            ok = qw_pdf_edit_redo(reopened, report) == QW_STATUS_OK &&
                 !qw_report_failed(report);
            check(ok, "%s: reopened redo to revision %zu", label, i);
            qw_report_destroy(report);
            read_history(reopened, &rh, "ops-reopen-redo-history");
            history_equals(&hists[i], &rh,
                           "reopened redo history matches original state");
            snap_temp = snapshot_m2(reopened, "ops-reopen-redo");
            check(snap_temp != NULL && snaps[i] != NULL &&
                      check_m2_state_equal(snaps[i], snap_temp,
                                           "ops-reopen-redo-state"),
                  "%s: reopened redo rev %zu text/font maps equal original",
                  label, i);
            qw_pdf_edit_text_snapshot_release(snap_temp);
            snap_temp = NULL;
            check(capture_output(reopened, &temp_out, "ops-reopen-redo-out"),
                  "%s: reopened redo rev %zu writes", label, i);
            check(blob_equals(&outs[i].buffer, &temp_out.buffer),
                  "%s: reopened redo rev %zu output byte-identical", label, i);
            qw_buffer_free(&temp_out.buffer);
            memset(&temp_out, 0, sizeof(temp_out));
        }
        report = qw_report_create();
        check(qw_pdf_edit_redo(reopened, report) == QW_STATUS_ERR_EMPTY &&
                  report_has_error(report, "pdf/edit_history_empty"),
              "%s: reopened redo empty at rev4", label);
        qw_report_destroy(report);

        /* Branch from revision 2 on the reopened editor: redo states are
         * discarded, the new edit gets the next monotonic revision id, and
         * the resulting branch project round-trips. */
        report = qw_report_create();
        check(qw_pdf_edit_undo(reopened, report) == QW_STATUS_OK,
              "%s: branch undo 1 (rev3)", label);
        qw_report_destroy(report);
        report = qw_report_create();
        check(qw_pdf_edit_undo(reopened, report) == QW_STATUS_OK,
              "%s: branch undo 2 (rev2)", label);
        qw_report_destroy(report);
        read_history(reopened, &h_before_branch, "ops-before-branch");
        check(h_before_branch.revision == 2u && h_before_branch.undo_depth == 2u &&
                  h_before_branch.redo_depth == 2u &&
                  h_before_branch.state_count == 5u &&
                  h_before_branch.next_revision == 5u,
              "%s: reopened at rev2 with two redo states before branch", label);
        {
            QwTestOutput pre_branch;
            memset(&pre_branch, 0, sizeof(pre_branch));
            check(capture_output(reopened, &pre_branch, "ops-pre-branch-out"),
                  "%s: branch pre-state output writes", label);
            check(blob_equals(&outs[2].buffer, &pre_branch.buffer),
                  "%s: reopened rev2 pre-branch output equals original rev2",
                  label);
            qw_buffer_free(&pre_branch.buffer);
        }
        report = qw_report_create();
        {
            QwPdfEditRgba8 dblock;
            memset(&dblock, 0, sizeof(dblock));
            fill_rgba_solid(rgba, 16u, 16u, 77u, 88u, 99u);
            dblock.width = 16u; dblock.height = 16u;
            dblock.pixels = rgba; dblock.size = sizeof(rgba);
            check(qw_pdf_edit_replace_draw_rgba8(
                      reopened, draws[1].instance_id, &dblock, NULL, report) ==
                      QW_STATUS_OK && !qw_report_failed(report),
                  "%s: new branch edit after reopen succeeds", label);
        }
        qw_report_destroy(report);
        read_history(reopened, &h_branch, "ops-branch-history");
        check(h_branch.revision == 5u && h_branch.next_revision == 6u &&
                  h_branch.undo_depth == 3u && h_branch.redo_depth == 0u &&
                  h_branch.state_count == 4u &&
                  h_branch.cleared_redo_count == 2u &&
                  h_branch.dropped_state_count == 0u,
              "%s: new edit after undo clears 2 redo states and gets revision 5",
              label);
        check(!qw_pdf_edit_can_redo(reopened),
              "%s: cleared redo branch is not available", label);
        report = qw_report_create();
        check(qw_pdf_edit_redo(reopened, report) == QW_STATUS_ERR_EMPTY &&
                  report_has_error(report, "pdf/edit_history_empty") &&
                  qw_pdf_edit_history_info(reopened, &h_from_branch) ==
                      QW_STATUS_OK &&
                  h_from_branch.revision == 5u,
              "%s: redo on cleared branch returns stable empty error", label);
        qw_report_destroy(report);
        check(qw_pdf_edit_draw_count(reopened) == 2u &&
                  qw_pdf_edit_find_draw(reopened, draws[1].instance_id, &draw) ==
                      QW_STATUS_OK &&
                  draw.components == 3,
              "%s: branch state has both draws restored from rev2", label);
        check_draw_rgb(reopened, draws[1].instance_id, color_d,
                       sizeof(color_d), 16u, 16u, label);
        branch_snap = snapshot_m2(reopened, "ops-branch");
        check(branch_snap != NULL &&
                  check_m2_text_unchanged(snaps[0], branch_snap,
                                          "ops-branch-text"),
              "%s: branch state keeps baseline D2 text records", label);
        check(capture_output(reopened, &branch_out, "ops-branch-out"),
              "%s: branch state output writes", label);
        check(save_project_checked(reopened, &blob_branch, label),
              "%s: save project with new edit after reopen/undo", label);
        have_branch_blob = 1;
        check_project_header(&blob_branch, input_size, 15u, label);
        check(blob_copy(&blob_branch, &blob_branch_ref),
              "%s: keep branch blob reference", label);
        qw_pdf_edit_close(reopened);
        reopened = NULL;
    }

    if (have_branch_blob) {
        report = qw_report_create();
        ok = qw_pdf_edit_open_project(blob_branch.data, blob_branch.size, NULL,
                                      report, &branch_editor) == QW_STATUS_OK &&
             branch_editor != NULL && !qw_report_failed(report);
        check(ok, "%s: reopen branch project", label);
        qw_report_destroy(report);
        if (ok && branch_editor != NULL) {
            QwPdfEditHistoryInfo bh;
            QwPdfEditDraw bd;
            QwPdfEditTextSnapshot *bsnap;
            read_history(branch_editor, &bh, "ops-branch-reopen");
            history_equals(&h_branch, &bh, "branch project history restored");
            check(qw_pdf_edit_draw_count(branch_editor) == 2u &&
                      qw_pdf_edit_find_draw(branch_editor,
                                            draws[1].instance_id, &bd) ==
                          QW_STATUS_OK,
                  "%s: branch project restores both draws", label);
            check_draw_rgb(branch_editor, draws[1].instance_id, color_d,
                           sizeof(color_d), 16u, 16u, label);
            bsnap = snapshot_m2(branch_editor, "ops-branch-reopen");
            check(bsnap != NULL && branch_snap != NULL &&
                      check_m2_state_equal(branch_snap, bsnap,
                                           "ops-branch-reopen-state"),
                  "%s: branch project text/font maps equal branch state", label);
            check(capture_output(branch_editor, &temp_out,
                                 "ops-branch-reopen-out"),
                  "%s: branch project output writes", label);
            check(blob_equals(&branch_out.buffer, &temp_out.buffer),
                  "%s: branch project output equals original branch output",
                  label);
            qw_buffer_free(&temp_out.buffer);
            memset(&temp_out, 0, sizeof(temp_out));
            check(save_project_checked(branch_editor, &resave2,
                                       "ops-branch-resave") &&
                      blob_equals(&blob_branch_ref, &resave2),
                  "%s: branch project resave is byte-identical", label);
            if (resave2.data != NULL) qw_buffer_free(&resave2);
            report = qw_report_create();
            check(qw_pdf_edit_undo(branch_editor, report) == QW_STATUS_OK,
                  "%s: branch project undo to rev2", label);
            qw_report_destroy(report);
            read_history(branch_editor, &bh, "ops-branch-undo");
            check(bh.revision == 2u && bh.next_revision == 6u &&
                      bh.undo_depth == 2u && bh.redo_depth == 1u &&
                      bh.state_count == 4u && bh.cleared_redo_count == 2u,
                  "%s: branch project undo rev2 keeps cleared-redo count and "
                  "next revision", label);
            check(capture_output(branch_editor, &temp_out,
                                 "ops-branch-undo-out"),
                  "%s: branch project undo output writes", label);
            check(blob_equals(&outs[2].buffer, &temp_out.buffer),
                  "%s: branch project undo output equals original rev2", label);
            qw_buffer_free(&temp_out.buffer);
            memset(&temp_out, 0, sizeof(temp_out));
            report = qw_report_create();
            check(qw_pdf_edit_redo(branch_editor, report) == QW_STATUS_OK,
                  "%s: branch project redo to rev5", label);
            qw_report_destroy(report);
            check(capture_output(branch_editor, &temp_out,
                                 "ops-branch-redo-out"),
                  "%s: branch project redo output writes", label);
            check(blob_equals(&branch_out.buffer, &temp_out.buffer),
                  "%s: branch project redo output equals branch output", label);
            qw_buffer_free(&temp_out.buffer);
            memset(&temp_out, 0, sizeof(temp_out));
            report = qw_report_create();
            check(qw_pdf_edit_redo(branch_editor, report) ==
                      QW_STATUS_ERR_EMPTY &&
                      report_has_error(report, "pdf/edit_history_empty"),
                  "%s: branch project redo empty at rev5", label);
            qw_report_destroy(report);
            qw_pdf_edit_text_snapshot_release(bsnap);
            qw_pdf_edit_close(branch_editor);
            branch_editor = NULL;
        }
    }

    /* Cleanup. */
    if (blob_ref.data != NULL) qw_buffer_free(&blob_ref);
    if (blob_branch_ref.data != NULL) qw_buffer_free(&blob_branch_ref);
    if (blob_branch.data != NULL) qw_buffer_free(&blob_branch);
    if (blob_ops.data != NULL) qw_buffer_free(&blob_ops);
    if (resave.data != NULL) qw_buffer_free(&resave);
    if (resave2.data != NULL) qw_buffer_free(&resave2);
    if (temp_out.buffer.data != NULL) qw_buffer_free(&temp_out.buffer);
    if (branch_out.buffer.data != NULL) qw_buffer_free(&branch_out.buffer);
    for (i = 0u; i < 5u; i++) {
        if (outs[i].buffer.data != NULL) qw_buffer_free(&outs[i].buffer);
        if (snaps[i] != NULL) qw_pdf_edit_text_snapshot_release(snaps[i]);
    }
    if (snap_final != NULL) qw_pdf_edit_text_snapshot_release(snap_final);
    if (snap_temp != NULL) qw_pdf_edit_text_snapshot_release(snap_temp);
    if (branch_snap != NULL) qw_pdf_edit_text_snapshot_release(branch_snap);
    if (edit != NULL) qw_pdf_edit_close(edit);
    if (reopened != NULL) qw_pdf_edit_close(reopened);
    if (branch_editor != NULL) qw_pdf_edit_close(branch_editor);
    if (input != NULL) free(input);
}

int main(void) {
    test_project_initial();
    test_project_failures();
    test_project_history_limit_and_redo();
    test_project_operations_and_branch();
    if (failures != 0) {
        fprintf(stderr, "pdf_edit_project_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("pdf_edit_project_test: all checks passed\n");
    return 0;
}
