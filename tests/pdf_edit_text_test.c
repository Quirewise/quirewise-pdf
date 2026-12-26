/* M3 PDF-D2: text/glyph/cluster provenance and text fidelity through edits.
 *
 * The layout semantics come from the existing qw_pdf_layout_extract_page()
 * producer; these tests check the PDF-native mapping added by pdf_edit.h and
 * that D1 image COW edits do not change any text record, text byte, font
 * object/program or glyph/cluster geometry.
 *
 * Provenance of fixtures:
 *   m2-chinese-list.pdf  - copied M2 FIR-generated page artifact
 *                          (M2-check/artifacts/page.pdf): Chinese title,
 *                          two list items with bullet markers, WinAnsi
 *                          TrueType + embedded CID TrueType fonts, and two
 *                          /Im1 draws sharing one image XObject. Self-authored
 *                          by the M2 host, not an independent source.
 *   text-array-contents.pdf, text-inherited-resources.pdf - self-authored by
 *                          tests/tools/make_edit_fixtures.py.
 *   layout/t07_form.pdf, t07_missing_font.pdf, t07_empty.pdf - existing
 *                          self-authored layout fixtures.
 *   vertical/t09_vertical_columns.pdf - existing self-authored T09 fixture
 *                          (complex-layout fallback warning).
 *   simple-tounicode.pdf - W3C "Dummy PDF file" historical independent PDF.
 *   real/pdf/rfc2616.pdf - RFC 2616 historical independent PDF (114 pages).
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

/* --------------------------------------------------------------- tests ---- */

static void test_m2_text_and_image_edit(void) {
    static const char *expected_text =
        "Quirewise M2 \xE4\xB8\xAD\xE6\x96\x87\xE6\xA0\x87\xE9\xA2\x98"
        "\xE2\x80\xA2\xE7\xAC\xAC\xE4\xB8\x80\xE9\xA1\xB9"
        "\xE2\x80\xA2\xE7\xAC\xAC\xE4\xBA\x8C\xE9\xA1\xB9";
    static const char *expected_norm =
        "QuirewiseM2\xE4\xB8\xAD\xE6\x96\x87\xE6\xA0\x87\xE9\xA2\x98"
        "\xE2\x80\xA2\xE7\xAC\xAC\xE4\xB8\x80\xE9\xA1\xB9"
        "\xE2\x80\xA2\xE7\xAC\xAC\xE4\xBA\x8C\xE9\xA1\xB9";
    const char *label = "m2-chinese-list";
    uint8_t *input = NULL;
    size_t input_size = 0u;
    uint8_t *input_copy = NULL;
    QwReport *report;
    QwPdfEdit *edit;
    QwPdfEditDraw draws[2];
    QwPdfEditTextSnapshot *before;
    QwPdfEditTextSnapshot *after_edit;
    QwPdfEditTextSnapshot *reopened;
    QwPdfEditTextInfo info;
    QwPdfEditTextScopeMap scope;
    QwPdfEditTextFontMap font;
    QwPdfEditTextFontMap font_after;
    QwPdfEditChange change;
    const QwPdfLayoutSnapshot *blayout;
    const QwPdfLayoutSnapshot *alayout;
    const QwPdfLayoutSnapshot *rlayout;
    const uint8_t *old_content = NULL;
    size_t old_content_size = 0u;
    uint8_t *expected_content = NULL;
    char text[1024];
    char norm[1024];
    QwArena *orig_arena = NULL;
    QwPdfDocument *orig_doc = NULL;
    QwTestOutput output;
    uint32_t before_font_count;
    uint32_t before_scope_count;
    size_t i;

    check(read_file(QW_PDF_EDIT_TEXT_FIXTURE_DIR "/m2-chinese-list.pdf",
                    &input, &input_size),
          "%s: read M2-generated fixture", label);
    if (input == NULL) {
        return;
    }
    input_copy = (uint8_t *)malloc(input_size);
    check(input_copy != NULL && (memcpy(input_copy, input, input_size) != NULL),
          "%s: snapshot input bytes", label);
    orig_arena = qw_arena_create(65536);
    orig_doc = raw_open(input, input_size, orig_arena);
    check(orig_doc != NULL, "%s: raw parser opens original", label);

    report = qw_report_create();
    edit = open_editor(input, input_size, report);
    check(edit != NULL, "%s: editor opens", label);
    qw_report_destroy(report);
    if (edit == NULL) {
        free(input);
        free(input_copy);
        if (orig_doc != NULL) qw_pdf_close(orig_doc);
        qw_arena_destroy(orig_arena);
        return;
    }
    check(qw_pdf_edit_page_count(edit) == 1u &&
              qw_pdf_edit_draw_count(edit) == 2u,
          "%s: two image draws exist beside the text", label);
    check(qw_pdf_edit_draw_at(edit, 0u, &draws[0]) == QW_STATUS_OK &&
              qw_pdf_edit_draw_at(edit, 1u, &draws[1]) == QW_STATUS_OK,
          "%s: read the two image draws", label);
    check(draws[0].image_object > 0 &&
              draws[0].image_object == draws[1].image_object &&
              draws[0].resource_name != NULL &&
              strcmp(draws[0].resource_name, "Im1") == 0 &&
              draws[1].content_offset > 60u,
          "%s: both image draws share one /Im1 object after the text", label);

    report = qw_report_create();
    before = get_text(edit, 0u, report);
    check(before != NULL, "%s: text snapshot before edit", label);
    check(!qw_report_failed(report) && !report_has_warning(report, "pdf/edit_text_empty"),
          "%s: before snapshot has no error/empty warning", label);
    qw_report_destroy(report);
    if (before == NULL) {
        free(input);
        free(input_copy);
        if (orig_doc != NULL) qw_pdf_close(orig_doc);
        qw_arena_destroy(orig_arena);
        qw_pdf_edit_close(edit);
        return;
    }
    memset(&info, 0, sizeof(info));
    check(qw_pdf_edit_text_snapshot_info(before, &info) == QW_STATUS_OK,
          "%s: before info", label);
    check(info.status == QW_PDF_EDIT_TEXT_STATUS_OK && info.flags == 0u &&
              info.page_index == 0u && info.page_object == 3 &&
              info.scope_count == 1u && info.font_count == 2u &&
              info.source_count == 25u && info.glyph_count == 23u &&
              info.cluster_count == 25u && info.unicode_count == 73u &&
              info.warning_count == 0u,
          "%s: before snapshot counts/state match the M2 page", label);
    blayout = qw_pdf_edit_text_snapshot_layout(before);
    check(blayout != NULL &&
              check_layout_integrity(before, orig_doc, label),
          "%s: before layout/source/native mapping integrity", label);
    if (!layout_logical_text(blayout, text, sizeof(text), 0) ||
        !layout_logical_text(blayout, norm, sizeof(norm), 1) ||
        strcmp(text, expected_text) != 0 || strcmp(norm, expected_norm) != 0) {
        check(0, "%s: logical text is '%s' (norm '%s'), expected the M2 title/list",
              label, text, norm);
    }

    /* Root scope provenance: direct resources, single /Contents stream 4. */
    memset(&scope, 0, sizeof(scope));
    check(qw_pdf_edit_text_scope_map(before, 0u, &scope) == QW_STATUS_OK,
          "%s: root scope map", label);
    check(scope.kind == QW_PDF_LAYOUT_SCOPE_PAGE_CONTENT &&
              scope.parent_scope == QW_PDF_LAYOUT_NO_SCOPE &&
              scope.depth == 0u && scope.page_index == 0u &&
              scope.page_object == 3 && scope.contents_object == 4 &&
              !scope.contents_is_array && scope.content_stream_count == 1u &&
              scope.form_object == 0 && scope.form_name == NULL &&
              scope.form_matrix_present == 0 &&
              scope.form_matrix.a == 1.0 && scope.form_matrix.b == 0.0 &&
              scope.form_matrix.c == 0.0 && scope.form_matrix.d == 1.0 &&
              scope.form_matrix.e == 0.0 && scope.form_matrix.f == 0.0 &&
              scope.resources_object == 0 && scope.resources_direct &&
              !scope.resources_inherited && scope.resources_known &&
              scope.content_mapped && scope.content_reason == NULL &&
              scope.resources_reason == NULL && scope.form_reason == NULL,
          "%s: root scope native provenance and direct resources", label);

    /* Layout font 0: embedded CID TrueType (Type0 -> descendant -> descriptor
     * -> FontFile2, ToUnicode) with real object numbers from the fixture. */
    {
        const QwPdfLayoutFont *lf = qw_pdf_layout_font(blayout, 0u);
        check(lf != NULL && lf->kind == QW_PDF_LAYOUT_FONT_TYPE0_CID &&
                  lf->embedding == QW_PDF_LAYOUT_FONT_EMBEDDING_EMBEDDED &&
                  lf->source == QW_PDF_LAYOUT_FONT_SOURCE_EMBEDDED,
              "%s: font 0 layout is embedded Type0 CID", label);
        check(qw_pdf_layout_font_resource_name(blayout, 0u, NULL) != NULL &&
                  strcmp(qw_pdf_layout_font_resource_name(blayout, 0u, NULL),
                         "F9") == 0 &&
                  qw_pdf_layout_font_base_name(blayout, 0u, NULL) != NULL &&
                  strcmp(qw_pdf_layout_font_base_name(blayout, 0u, NULL),
                         "NotoSansSC") == 0,
              "%s: font 0 layout names", label);
    }
    memset(&font, 0, sizeof(font));
    check(qw_pdf_edit_text_font_map(before, 0u, &font) == QW_STATUS_OK &&
              font.resolved && font.unresolved_reason == NULL &&
              font.scope_index == 0u && font.resources_object == 0 &&
              font.resources_direct && !font.resources_inherited,
          "%s: font 0 resolved in root direct resources", label);
    check(font.font_dict_object == 18 &&
              font.font_dict_base_font != NULL &&
              strcmp(font.font_dict_base_font, "NotoSansSC") == 0 &&
              font.descendant_object == 19 &&
              font.descendant_base_font != NULL &&
              strcmp(font.descendant_base_font, "NotoSansSC") == 0 &&
              font.tounicode_object == 22 &&
              font.font_descriptor_object == 20 &&
              font.font_descriptor_on_descendant &&
              font.font_file_object == 21 && font.font_file_kind == 2 &&
              font.font_file_key != NULL &&
              strcmp(font.font_file_key, "FontFile2") == 0 &&
              font.font_file_reason == NULL,
          "%s: font 0 Type0/descendant/ToUnicode/descriptor/FontFile2 chain", label);

    /* Layout font 1: embedded TrueType/WinAnsi (bullet marker) with its own
     * FontDescriptor/FontFile2/ToUnicode, distinct objects from font 0. */
    {
        const QwPdfLayoutFont *lf = qw_pdf_layout_font(blayout, 1u);
        check(lf != NULL && lf->kind == QW_PDF_LAYOUT_FONT_TRUETYPE &&
                  lf->embedding == QW_PDF_LAYOUT_FONT_EMBEDDING_EMBEDDED &&
                  lf->source == QW_PDF_LAYOUT_FONT_SOURCE_EMBEDDED,
              "%s: font 1 layout is embedded TrueType", label);
        check(qw_pdf_layout_font_resource_name(blayout, 1u, NULL) != NULL &&
                  strcmp(qw_pdf_layout_font_resource_name(blayout, 1u, NULL),
                         "F8") == 0 &&
                  qw_pdf_layout_font_base_name(blayout, 1u, NULL) != NULL &&
                  strcmp(qw_pdf_layout_font_base_name(blayout, 1u, NULL),
                         "NotoSans") == 0,
              "%s: font 1 layout names", label);
    }
    memset(&font, 0, sizeof(font));
    check(qw_pdf_edit_text_font_map(before, 1u, &font) == QW_STATUS_OK &&
              font.resolved && font.scope_index == 0u &&
              font.font_dict_object == 14 &&
              font.font_dict_base_font != NULL &&
              strcmp(font.font_dict_base_font, "NotoSans") == 0 &&
              font.descendant_object == 0 &&
              font.tounicode_object == 17 &&
              font.font_descriptor_object == 15 &&
              !font.font_descriptor_on_descendant &&
              font.font_file_object == 16 && font.font_file_kind == 2 &&
              font.font_file_key != NULL &&
              strcmp(font.font_file_key, "FontFile2") == 0 &&
              font.font_file_reason == NULL,
          "%s: font 1 TrueType/ToUnicode/descriptor/FontFile2 chain", label);

    /* The real font-program objects exist as non-empty streams with sfnt
     * signatures, and the ToUnicode objects are streams. */
    {
        long long programs[2] = {21, 16};
        long long cmaps[2] = {22, 17};
        for (i = 0u; i < 2u; i++) {
            uint8_t *data = NULL;
            size_t size = 0u;
            check(raw_stream_bytes(orig_doc, programs[i], &data, &size) &&
                      size > 4u && data != NULL &&
                      (memcmp(data, "\x00\x01\x00\x00", 4u) == 0 ||
                       memcmp(data, "OTTO", 4u) == 0 ||
                       memcmp(data, "true", 4u) == 0),
                  "%s: font program object %lld is a real sfnt stream",
                  label, programs[i]);
            free(data);
            data = NULL;
            size = 0u;
            check(raw_stream_bytes(orig_doc, cmaps[i], &data, &size) &&
                      size > 0u,
                  "%s: ToUnicode object %lld is a real stream", label,
                  cmaps[i]);
            free(data);
        }
    }

    /* Genuine CID/GID/code/Unicode provenance from the layout producer. */
    {
        const QwPdfLayoutSourceChar *s0 = qw_pdf_layout_source(blayout, 0u);
        const QwPdfLayoutSourceChar *zh = qw_pdf_layout_source(blayout, 13u);
        const QwPdfLayoutSourceChar *bullet =
            qw_pdf_layout_source(blayout, 17u);
        const QwPdfLayoutGlyph *g0 = qw_pdf_layout_glyph(blayout, 0u);
        const QwPdfLayoutGlyph *gzh = qw_pdf_layout_glyph(blayout, 11u);
        const QwPdfLayoutGlyph *gbullet =
            qw_pdf_layout_glyph(blayout, 15u);
        const QwPdfLayoutCluster *cbullet =
            qw_pdf_layout_cluster(blayout, 17u);
        check(s0 != NULL && s0->code == 0x1u && s0->cid == 1u &&
                  s0->font == 0u && s0->byte_length == 2u &&
                  s0->code_bytes[0] == 0x00u && s0->code_bytes[1] == 0x01u &&
                  s0->unicode_count == 1u &&
                  qw_pdf_layout_unicode(blayout, s0->unicode_offset, 1u)[0] ==
                      0x51u,
              "%s: title 'Q' source is CID 1, code 0x0001, U+0051", label);
        check(g0 != NULL && g0->gid == 1u && g0->cid == 1u &&
                  g0->font == 0u &&
                  g0->origin.x > 72.0 - 0.001 && g0->origin.x < 72.0 + 0.001 &&
                  g0->origin.y > 770.0 - 0.001 && g0->origin.y < 770.0 + 0.001,
              "%s: title 'Q' glyph has real GID/CID and 72/770 origin", label);
        check(zh != NULL && zh->code == 0xBu && zh->cid == 11u &&
                  zh->font == 0u && zh->unicode_count == 1u &&
                  qw_pdf_layout_unicode(blayout, zh->unicode_offset, 1u)[0] ==
                      0x4E2Du,
              "%s: first Chinese source is CID 11, code 0x000B, U+4E2D",
              label);
        check(gzh != NULL && gzh->gid == 11u && gzh->cid == 11u &&
                  gzh->unicode_count == 1u &&
                  qw_pdf_layout_unicode(blayout, gzh->unicode_offset, 1u)[0] ==
                      0x4E2Du,
              "%s: first Chinese glyph has real GID 11 / CID 11 / U+4E2D",
              label);
        check(bullet != NULL && bullet->code == 0x95u &&
                  bullet->byte_length == 1u &&
                  bullet->code_bytes[0] == 0x95u && bullet->font == 1u &&
                  bullet->unicode_count == 1u &&
                  qw_pdf_layout_unicode(blayout, bullet->unicode_offset, 1u)[0] ==
                      0x2022u,
              "%s: bullet source is WinAnsi 0x95 -> U+2022 in font F8", label);
        check(gbullet != NULL && gbullet->gid == 1u && gbullet->font == 1u &&
                  gbullet->unicode_count == 1u &&
                  qw_pdf_layout_unicode(blayout, gbullet->unicode_offset, 1u)[0] ==
                      0x2022u &&
                  cbullet != NULL && cbullet->unicode_count == 1u &&
                  qw_pdf_layout_unicode(blayout, cbullet->unicode_offset, 1u)[0] ==
                      0x2022u,
              "%s: bullet glyph/cluster are U+2022 with real GID 1", label);
    }
    check_layout_integrity(before, orig_doc, "m2-before");

    old_content = qw_pdf_layout_scope_content(blayout, 0u, &old_content_size);
    check(old_content != NULL && old_content_size == 388u,
          "%s: root scope decoded content is 388 bytes", label);
    before_font_count = info.font_count;
    before_scope_count = info.scope_count;
    if (old_content != NULL) {
        expected_content = (uint8_t *)malloc(old_content_size);
        check(expected_content != NULL &&
                  memcpy(expected_content, old_content, old_content_size) !=
                      NULL,
              "%s: keep pre-edit content bytes for invariance check", label);
    }

    /* D1 image COW edit: one shared image draw, text must not change. */
    report = qw_report_create();
    memset(&change, 0, sizeof(change));
    check(qw_pdf_edit_grayscale(edit, draws[1].instance_id, &change, report) ==
              QW_STATUS_OK,
          "%s: D1 grayscale edit of second image draw", label);
    check(!qw_report_failed(report), "%s: D1 edit has no report error", label);
    qw_report_destroy(report);
    check(strlen(change.new_resource_name) ==
              strlen(draws[1].resource_name) &&
              strcmp(change.new_resource_name, draws[1].resource_name) != 0,
          "%s: D1 picks a fresh same-length image resource name (keeps offsets)",
          label);
    check(change.content_offset == draws[1].content_offset,
          "%s: D1 replaces the image token at its recorded offset", label);
    {
        const uint8_t *pixels = NULL;
        size_t pixel_size = 0u;
        const uint8_t *other_pixels = NULL;
        size_t other_size = 0u;
        check(qw_pdf_edit_read_pixels(edit, draws[1].instance_id, &pixels,
                                      &pixel_size, NULL) == QW_STATUS_OK &&
                  pixel_size == 16u * 16u * 3u && pixels != NULL &&
                  pixels[0] == 77u && pixels[1] == 77u && pixels[2] == 77u,
              "%s: edited M2 image draw is grayscale (red 255 -> 77)", label);
        check(qw_pdf_edit_read_pixels(edit, draws[0].instance_id,
                                      &other_pixels, &other_size, NULL) ==
                      QW_STATUS_OK &&
                  other_size == pixel_size && other_pixels != NULL &&
                  other_pixels[0] == 255u && other_pixels[1] == 0u &&
                  other_pixels[2] == 0u,
              "%s: unselected shared image draw stays red", label);
    }

    /* The old snapshot is self-contained and still fully readable/unchanged. */
    check(qw_pdf_edit_text_snapshot_layout(before) == blayout &&
              qw_pdf_layout_snapshot_validate(blayout, NULL) == QW_STATUS_OK,
          "%s: pre-edit snapshot remains valid after editor mutation", label);
    {
        size_t size_after = 0u;
        const uint8_t *content_after =
            qw_pdf_layout_scope_content(blayout, 0u, &size_after);
        check(content_after != NULL && size_after == old_content_size &&
                  old_content != NULL &&
                  memcmp(content_after, old_content, old_content_size) == 0,
              "%s: old snapshot owns its original decoded content bytes", label);
    }
    check_layout_integrity(before, orig_doc, "m2-before-after-mutation");

    report = qw_report_create();
    after_edit = get_text(edit, 0u, report);
    check(after_edit != NULL, "%s: text snapshot after D1 edit", label);
    check(!qw_report_failed(report), "%s: after-edit snapshot has no error", label);
    qw_report_destroy(report);
    if (after_edit == NULL) {
        free(input);
        free(input_copy);
        free(expected_content);
        qw_pdf_edit_text_snapshot_release(before);
        if (orig_doc != NULL) qw_pdf_close(orig_doc);
        qw_arena_destroy(orig_arena);
        qw_pdf_edit_close(edit);
        return;
    }
    alayout = qw_pdf_edit_text_snapshot_layout(after_edit);
    check(alayout != NULL &&
              check_layout_integrity(after_edit, NULL,
                                     "m2-after-edit-in-memory"),
          "%s: after-edit layout/source integrity", label);
    check(check_layout_text_records_equal(blayout, alayout,
                                          "m2 text records across D1 edit"),
          "%s: ALL scope/font/source/glyph/cluster records and raw source "
          "bytes are identical after image edit", label);
    check(check_font_chain_unchanged(before, after_edit, before_font_count,
                                     "m2 font chain across D1 edit"),
          "%s: font dict/descendant/ToUnicode/descriptor/program objects are "
          "unchanged after image edit", label);
    check(before_scope_count == 1u, "%s: one root text scope", label);

    /* Expected new content: old bytes with only the target image name token
     * replaced. Same length means no other byte, including any text bytes or
     * offsets, can move. */
    {
        size_t new_size = 0u;
        const uint8_t *new_content =
            qw_pdf_layout_scope_content(alayout, 0u, &new_size);
        size_t token_size = strlen(draws[1].resource_name) + 1u;
        size_t name_len = strlen(change.new_resource_name);
        check(expected_content != NULL && old_content != NULL &&
                  draws[1].content_offset + token_size <= old_content_size &&
                  memcmp(old_content + draws[1].content_offset, "/", 1u) == 0 &&
                  memcmp(old_content + draws[1].content_offset + 1u,
                         draws[1].resource_name,
                         strlen(draws[1].resource_name)) == 0,
              "%s: recorded D1 token offset points at /Im1 in old content",
              label);
        if (expected_content != NULL && old_content != NULL &&
            draws[1].content_offset + token_size <= old_content_size) {
            memcpy(expected_content + draws[1].content_offset + 1u,
                   change.new_resource_name, name_len);
            expected_content[draws[1].content_offset] = '/';
        }
        check(new_content != NULL && new_size == old_content_size &&
                  expected_content != NULL &&
                  memcmp(new_content, expected_content, new_size) == 0,
              "%s: new scope content differs from old ONLY by the image "
              "resource token", label);
        check(memcmp(new_content, old_content, (size_t)draws[1].content_offset) ==
                  0 &&
                  old_content_size >
                      draws[1].content_offset + token_size &&
                  memcmp(new_content + draws[1].content_offset + token_size,
                         old_content + draws[1].content_offset + token_size,
                         old_content_size - draws[1].content_offset -
                             token_size) == 0,
              "%s: {all text operators/strings/font selections/coordinates} "
              "before and after the image token are byte-identical", label);
        check(new_content != NULL &&
                  bytes_contain(new_content, new_size,
                                "BT /F9 20.00 Tf 72.00 770.00 Td ") &&
                  bytes_contain(new_content, new_size,
                                "<0001000200030004") &&
                  bytes_contain(new_content, new_size,
                                "BT /F8 11.00 Tf 72.00 720.00 Td "),
              "%s: Tf/Td/Tj text operator and display-string bytes survive",
              label);
        (void)new_size;
    }

    /* After-edit font map: same font chain object numbers, resource dict may
     * be D1's cloned page-local dict. */
    memset(&font_after, 0, sizeof(font_after));
    check(qw_pdf_edit_text_font_map(after_edit, 0u, &font_after) ==
              QW_STATUS_OK &&
              font_after.resolved && font_after.font_dict_object == 18 &&
              font_after.descendant_object == 19 &&
              font_after.tounicode_object == 22 &&
              font_after.font_descriptor_object == 20 &&
              font_after.font_file_object == 21,
          "%s: after-edit font 0 chain points to the same original objects",
          label);

    /* Write-back with D1 serializer. */
    check(qw_pdf_edit_write(edit, NULL, NULL) == QW_STATUS_ERR_INVALID_ARGUMENT,
          "%s: D1 write still rejects null sink", label);
    check(output_init(&output), "%s: output sink", label);
    report = qw_report_create();
    check(qw_pdf_edit_write(edit, &output.sink, report) == QW_STATUS_OK,
          "%s: write edited page with D1 serializer", label);
    check(!qw_report_failed(report), "%s: write has no error", label);
    qw_report_destroy(report);
    output_close(&output);
    check(output.buffer.size > 0u, "%s: written PDF has bytes", label);
    check(input_size == 0u || memcmp(input, input_copy, input_size) == 0,
          "%s: input bytes unchanged by edit/write", label);

    /* Raw output: decoded content equals expected bytes, and the font
     * programs/ToUnicode objects are still the same bytes as the original
     * (only object numbers are composed/renumbered). */
    {
        QwArena *out_arena = qw_arena_create(65536);
        QwPdfDocument *out_doc = raw_open(output.buffer.data,
                                          output.buffer.size, out_arena);
        check(out_doc != NULL, "%s: raw parser opens written output", label);
        if (out_doc != NULL && expected_content != NULL) {
            const QwPdfPage *page = qw_pdf_page(out_doc, 0u);
            QwPdfObj *contents =
                qw_pdf_dict_get(out_doc, page->dict, "Contents");
            size_t stream_size = 0u;
            uint8_t *stream_data = NULL;
            QwPdfObj *contents_resolved = qw_pdf_resolve(out_doc, contents);
            if (contents_resolved != NULL &&
                contents_resolved->kind == QW_PDF_STREAM &&
                raw_stream_bytes(out_doc, contents_resolved->object_number,
                                 &stream_data, &stream_size)) {
                check(stream_size == old_content_size - 1u &&
                          stream_data != NULL &&
                          memcmp(stream_data, expected_content,
                                 stream_size) == 0,
                      "%s: written page content stream equals expected text "
                      "bytes with only image token changed", label);
            } else {
                check(0, "%s: written page content stream could not be decoded",
                      label);
            }
            free(stream_data);
        }
        /* The raw parser owns per-page content buffers; release it before
         * the arena it was opened with goes away. */
        if (out_doc != NULL) qw_pdf_close(out_doc);
        qw_arena_destroy(out_arena);
    }

    /* Reopen the written output with the editor; text semantics and all
     * glyph/cluster geometry must match the pre-edit snapshot. */
    report = qw_report_create();
    {
        QwPdfEdit *reopened_edit =
            open_editor(output.buffer.data, output.buffer.size, report);
        check(reopened_edit != NULL, "%s: written output reopens in editor",
              label);
        if (reopened_edit != NULL) {
            QwPdfEditTextSnapshot *rsnap = NULL;
            QwPdfEditTextInfo rinfo;
            QwReport *rr = qw_report_create();
            rsnap = get_text(reopened_edit, 0u, rr);
            check(rsnap != NULL, "%s: reopened text snapshot", label);
            check(!qw_report_failed(rr), "%s: reopened text has no error", label);
            qw_report_destroy(rr);
            if (rsnap != NULL) {
                memset(&rinfo, 0, sizeof(rinfo));
                qw_pdf_edit_text_snapshot_info(rsnap, &rinfo);
                rlayout = qw_pdf_edit_text_snapshot_layout(rsnap);
                check(rinfo.status == QW_PDF_EDIT_TEXT_STATUS_OK &&
                          rinfo.page_object > 0 &&
                          rinfo.scope_count == info.scope_count &&
                          rinfo.font_count == info.font_count &&
                          rinfo.source_count == info.source_count &&
                          rinfo.glyph_count == info.glyph_count &&
                          rinfo.cluster_count == info.cluster_count &&
                          rinfo.unicode_count == info.unicode_count &&
                          check_layout_integrity(rsnap, NULL,
                                                 "m2-reopened"),
                      "%s: reopened layout validates with identical counts",
                      label);
                check(check_layout_text_records_equal(
                          blayout, rlayout,
                          "m2 reopened text records vs pre-edit"),
                      "%s: reopened scope/font/source/glyph/cluster records, "
                      "Unicode, CID/GID and geometry equal the pre-edit "
                      "snapshot", label);
                {
                    size_t rsize = 0u;
                    const uint8_t *rcontent =
                        qw_pdf_layout_scope_content(rlayout, 0u, &rsize);
                    check(rcontent != NULL && expected_content != NULL &&
                              rsize == old_content_size &&
                              memcmp(rcontent, expected_content, rsize) == 0,
                          "%s: reopened decoded content equals pre-edit bytes "
                          "with only the image token changed", label);
                }
                check_layout_integrity(rsnap, NULL, "m2-reopened-final");
                {
                    QwPdfEditTextScopeMap rmap;
                    QwPdfEditTextFontMap rfont0;
                    QwPdfEditTextFontMap rfont1;
                    check(qw_pdf_edit_text_scope_map(rsnap, 0u, &rmap) ==
                              QW_STATUS_OK &&
                              rmap.content_mapped &&
                              rmap.content_stream_count == 1u &&
                              rmap.resources_known &&
                              check_layout_text_records_equal(
                                  blayout, rlayout,
                                  "m2 reopened content text"),
                          "%s: reopened root scope mapping is complete", label);
                    check(qw_pdf_edit_text_font_map(rsnap, 0u, &rfont0) ==
                                  QW_STATUS_OK &&
                              qw_pdf_edit_text_font_map(rsnap, 1u, &rfont1) ==
                                  QW_STATUS_OK &&
                              rfont0.resolved && rfont0.font_dict_object > 0 &&
                              rfont0.descendant_object > 0 &&
                              rfont0.tounicode_object > 0 &&
                              rfont0.font_descriptor_object > 0 &&
                              rfont0.font_file_object > 0 &&
                              rfont1.resolved && rfont1.font_dict_object > 0 &&
                              rfont1.font_descriptor_object > 0 &&
                              rfont1.font_file_object > 0,
                          "%s: reopened fonts still map to real font "
                          "dict/descendant/program objects", label);
                }
                qw_pdf_edit_text_snapshot_release(rsnap);
            }
            qw_pdf_edit_close(reopened_edit);
        }
    }
    qw_report_destroy(report);

    free(input);
    free(input_copy);
    free(expected_content);
    qw_pdf_edit_text_snapshot_release(before);
    qw_pdf_edit_text_snapshot_release(after_edit);
    output_free(&output);
    if (orig_doc != NULL) qw_pdf_close(orig_doc);
    qw_arena_destroy(orig_arena);
    qw_pdf_edit_close(edit);
}

static void test_text_array_contents(void) {
    const char *label = "text-array-contents";
    uint8_t *input = NULL;
    size_t input_size = 0u;
    QwReport *report;
    QwPdfEdit *edit;
    QwPdfEditTextSnapshot *snapshot;
    QwPdfEditTextInfo info;
    QwPdfEditTextScopeMap scope;
    QwPdfEditTextFontMap font;
    const QwPdfLayoutSnapshot *layout;
    QwArena *arena;
    QwPdfDocument *raw;
    char text[128];
    char norm[128];

    check(read_file(QW_PDF_EDIT_TEXT_FIXTURE_DIR "/text-array-contents.pdf",
                    &input, &input_size),
          "%s: read fixture", label);
    if (input == NULL) return;
    arena = qw_arena_create(65536);
    raw = raw_open(input, input_size, arena);
    check(raw != NULL, "%s: raw parser opens", label);
    report = qw_report_create();
    edit = open_editor(input, input_size, report);
    check(edit != NULL && !qw_report_failed(report),
          "%s: editor opens", label);
    qw_report_destroy(report);
    if (edit == NULL) {
        free(input);
        if (raw != NULL) qw_pdf_close(raw);
        qw_arena_destroy(arena);
        return;
    }
    report = qw_report_create();
    snapshot = get_text(edit, 0u, report);
    check(snapshot != NULL && !qw_report_failed(report),
          "%s: text snapshot", label);
    qw_report_destroy(report);
    if (snapshot == NULL) {
        free(input);
        if (raw != NULL) qw_pdf_close(raw);
        qw_arena_destroy(arena);
        qw_pdf_edit_close(edit);
        return;
    }
    memset(&info, 0, sizeof(info));
    qw_pdf_edit_text_snapshot_info(snapshot, &info);
    layout = qw_pdf_edit_text_snapshot_layout(snapshot);
    check(info.status == QW_PDF_EDIT_TEXT_STATUS_OK && info.flags == 0u &&
              info.page_object == 3 && info.scope_count == 1u &&
              info.font_count == 1u && info.source_count == 11u &&
              info.glyph_count == 10u && info.cluster_count == 11u &&
              info.warning_count == 0u,
          "%s: snapshot counts", label);
    check(check_layout_integrity(snapshot, raw, label),
          "%s: array layout/source/native mapping integrity", label);
    check(layout_logical_text(layout, text, sizeof(text), 0) &&
              strcmp(text, "Hello World") == 0 &&
              layout_logical_text(layout, norm, sizeof(norm), 1) &&
              strcmp(norm, "HelloWorld") == 0,
          "%s: logical text is 'Hello World'", label);
    memset(&scope, 0, sizeof(scope));
    check(qw_pdf_edit_text_scope_map(snapshot, 0u, &scope) == QW_STATUS_OK &&
              scope.kind == QW_PDF_LAYOUT_SCOPE_PAGE_CONTENT &&
              scope.page_object == 3 && scope.contents_object == 5 &&
              scope.contents_is_array && scope.content_stream_count == 2u &&
              scope.form_object == 0 && scope.form_matrix_present == 0 &&
              scope.form_matrix.a == 1.0 && scope.form_matrix.d == 1.0 &&
              scope.form_matrix.e == 0.0 && scope.form_matrix.f == 0.0 &&
              scope.resources_object == 4 && !scope.resources_direct &&
              !scope.resources_inherited && scope.resources_known &&
              scope.content_mapped && scope.content_reason == NULL &&
              scope.resources_reason == NULL && scope.form_reason == NULL,
          "%s: root /Contents array and resources provenance", label);
    memset(&font, 0, sizeof(font));
    check(qw_pdf_edit_text_font_map(snapshot, 0u, &font) == QW_STATUS_OK &&
              font.resolved && font.unresolved_reason == NULL &&
              font.scope_index == 0u && font.resources_object == 4 &&
              !font.resources_direct && !font.resources_inherited &&
              font.font_dict_object == 6 &&
              font.font_dict_base_font != NULL &&
              strcmp(font.font_dict_base_font, "Helvetica") == 0 &&
              font.descendant_object == 0 && font.tounicode_object == 0 &&
              font.font_descriptor_object == 0 &&
              font.font_file_object == 0 && font.font_file_kind == 0 &&
              font.font_file_key == NULL && font.font_file_reason != NULL &&
              font.font_file_reason[0] != '\0',
          "%s: non-embedded Helvetica Font dict mapped with explicit "
          "no-program reason", label);

    {
        QwPdfLayoutInfo linfo;
        QwPdfEditTextLocation loc;
        size_t content_size = 0u;
        const QwPdfLayoutSourceChar *s0;
        const QwPdfLayoutSourceChar *w;
        const QwPdfLayoutSourceChar *last;
        memset(&linfo, 0, sizeof(linfo));
        linfo.struct_size = sizeof(linfo);
        qw_pdf_layout_snapshot_info(layout, &linfo);
        s0 = qw_pdf_layout_source(layout, 0u);
        w = qw_pdf_layout_source(layout, 6u);
        last = qw_pdf_layout_source(layout, 10u);
        check(s0 != NULL && w != NULL && last != NULL &&
                  s0->offset == 24u && w->offset == 63u &&
                  last->offset == 67u,
              "%s: known source offsets in the producer concatenation", label);
        check(qw_pdf_edit_text_locate(snapshot, 0u, 24u, &loc, NULL) ==
                      QW_STATUS_OK &&
                  loc.is_data && !loc.in_separator && !loc.at_content_end &&
                  loc.stream_index == 0u && loc.stream_object == 7 &&
                  loc.contents_object == 5 && loc.stream_offset == 24u &&
                  loc.stream_size == 38u,
              "%s: first source offset maps to /Contents[0] object 7", label);
        check(qw_pdf_edit_text_locate(snapshot, 0u, 63u, &loc, NULL) ==
                      QW_STATUS_OK &&
                  loc.is_data && loc.stream_index == 1u &&
                  loc.stream_object == 8 && loc.contents_object == 5 &&
                  loc.stream_offset == 24u && loc.stream_size == 37u,
              "%s: second-stream source offset subtracts decoded length + LF",
              label);
        check(qw_pdf_edit_text_locate(snapshot, 0u, 38u, &loc, NULL) ==
                      QW_STATUS_OK &&
                  !loc.is_data && loc.in_separator && !loc.at_content_end &&
                  loc.stream_object == 0,
              "%s: offset 38 is the producer LF separator after stream 0",
              label);
        check(qw_pdf_edit_text_locate(snapshot, 0u, 39u, &loc, NULL) ==
                      QW_STATUS_OK &&
                  loc.is_data && loc.stream_index == 1u &&
                  loc.stream_offset == 0u && loc.stream_object == 8,
              "%s: offset 39 is the first byte of /Contents[1]", label);
        check(qw_pdf_edit_text_locate(snapshot, 0u, 76u, &loc, NULL) ==
                      QW_STATUS_OK &&
                  !loc.is_data && loc.in_separator,
              "%s: offset 76 is the trailing LF separator", label);
        check(qw_pdf_edit_text_locate(snapshot, 0u, 77u, &loc, NULL) ==
                      QW_STATUS_OK &&
                  !loc.is_data && loc.at_content_end &&
                  !loc.in_separator,
              "%s: offset 77 is content end", label);
        report = qw_report_create();
        check(qw_pdf_edit_text_locate(snapshot, 0u, 78u, &loc, report) ==
                      QW_STATUS_ERR_INVALID_ARGUMENT &&
                  report_has_error(report, "pdf/edit_text_offset_unmapped"),
              "%s: offset beyond content fails with stable code", label);
        qw_report_destroy(report);
        report = qw_report_create();
        check(qw_pdf_edit_text_locate(snapshot, 5u, 0u, &loc, report) ==
                      QW_STATUS_ERR_INVALID_ARGUMENT &&
                  report_has_error(report, "pdf/edit_invalid_argument"),
              "%s: unknown scope fails", label);
        qw_report_destroy(report);
    }
    qw_pdf_edit_text_snapshot_release(snapshot);
    qw_pdf_edit_close(edit);
    if (raw != NULL) qw_pdf_close(raw);
    qw_arena_destroy(arena);
    free(input);
}

static void test_form_and_inherited_resources(void) {
    const char *label = "t07-form";
    uint8_t *input = NULL;
    size_t input_size = 0u;
    QwReport *report;
    QwPdfEdit *edit;
    QwPdfEditTextSnapshot *snapshot;
    QwPdfEditTextInfo info;
    QwPdfEditTextScopeMap scope0;
    QwPdfEditTextScopeMap scope1;
    QwPdfEditTextFontMap font0;
    QwPdfEditTextFontMap font1;
    const QwPdfLayoutSnapshot *layout;
    QwArena *arena;
    QwPdfDocument *raw;
    char text[64];

    check(read_file(QW_PDF_EDIT_TEXT_LAYOUT_DIR "/t07_form.pdf", &input,
                    &input_size),
          "%s: read fixture", label);
    if (input == NULL) return;
    arena = qw_arena_create(65536);
    raw = raw_open(input, input_size, arena);
    check(raw != NULL, "%s: raw parser opens", label);
    report = qw_report_create();
    edit = open_editor(input, input_size, report);
    check(edit != NULL && !qw_report_failed(report), "%s: editor opens",
          label);
    qw_report_destroy(report);
    if (edit == NULL) {
        free(input);
        if (raw != NULL) qw_pdf_close(raw);
        qw_arena_destroy(arena);
        return;
    }
    report = qw_report_create();
    snapshot = get_text(edit, 0u, report);
    check(snapshot != NULL && !qw_report_failed(report),
          "%s: text snapshot", label);
    qw_report_destroy(report);
    if (snapshot == NULL) {
        qw_pdf_edit_close(edit);
        free(input);
        if (raw != NULL) qw_pdf_close(raw);
        qw_arena_destroy(arena);
        return;
    }
    memset(&info, 0, sizeof(info));
    qw_pdf_edit_text_snapshot_info(snapshot, &info);
    layout = qw_pdf_edit_text_snapshot_layout(snapshot);
    check(info.status == QW_PDF_EDIT_TEXT_STATUS_OK &&
              info.scope_count == 2u && info.font_count == 2u &&
              info.source_count == 3u && info.glyph_count == 3u &&
              info.cluster_count == 3u && info.warning_count == 0u,
          "%s: two scopes/two fonts/three text records", label);
    check(check_layout_integrity(snapshot, raw, label),
          "%s: layout/source/native mapping integrity", label);
    check(layout_logical_text(layout, text, sizeof(text), 0) &&
              strcmp(text, "AAB") == 0,
          "%s: logical text is root A followed by Form AB", label);

    memset(&scope0, 0, sizeof(scope0));
    memset(&scope1, 0, sizeof(scope1));
    check(qw_pdf_edit_text_scope_map(snapshot, 0u, &scope0) == QW_STATUS_OK &&
              scope0.kind == QW_PDF_LAYOUT_SCOPE_PAGE_CONTENT &&
              scope0.parent_scope == QW_PDF_LAYOUT_NO_SCOPE &&
              scope0.depth == 0u && scope0.page_object == 5 &&
              scope0.contents_object == 4 && !scope0.contents_is_array &&
              scope0.content_stream_count == 1u &&
              scope0.form_object == 0 && scope0.form_name == NULL &&
              scope0.form_matrix_present == 0 && scope0.form_reason == NULL &&
              scope0.resources_object == 0 && scope0.resources_direct &&
              !scope0.resources_inherited && scope0.resources_known &&
              scope0.content_mapped && scope0.content_reason == NULL &&
              scope0.resources_reason == NULL,
          "%s: root scope map", label);
    check(qw_pdf_edit_text_scope_map(snapshot, 1u, &scope1) == QW_STATUS_OK &&
              scope1.kind == QW_PDF_LAYOUT_SCOPE_FORM_XOBJECT &&
              scope1.parent_scope == 0u && scope1.depth == 1u &&
              scope1.page_index == 0u && scope1.page_object == 5 &&
              scope1.contents_object == 0 && scope1.content_stream_count == 1u &&
              scope1.form_object == 3 && scope1.form_generation == 0 &&
              scope1.form_name != NULL &&
              strcmp(scope1.form_name, "Fm0") == 0 &&
              scope1.form_matrix_present == 1 &&
              scope1.form_matrix_direct && scope1.form_matrix_object == 0 &&
              scope1.form_matrix.a == 1.0 && scope1.form_matrix.b == 0.0 &&
              scope1.form_matrix.c == 0.0 && scope1.form_matrix.d == 1.0 &&
              scope1.form_matrix.e == 10.0 && scope1.form_matrix.f == 20.0 &&
              scope1.resources_object == 0 && scope1.resources_direct &&
              !scope1.resources_inherited && scope1.resources_known &&
              scope1.content_mapped && scope1.content_reason == NULL &&
              scope1.resources_reason == NULL && scope1.form_reason == NULL,
          "%s: Form scope keeps object/name/Matrix/Resources provenance", label);

    memset(&font0, 0, sizeof(font0));
    memset(&font1, 0, sizeof(font1));
    check(qw_pdf_edit_text_font_map(snapshot, 0u, &font0) == QW_STATUS_OK &&
              font0.resolved && font0.scope_index == 0u &&
              font0.font_dict_object == 1 &&
              font0.font_dict_base_font != NULL &&
              strcmp(font0.font_dict_base_font, "Helvetica") == 0 &&
              font0.font_file_object == 0 && font0.font_file_reason != NULL,
          "%s: font 0 resolves root resources /F1 -> object 1 Helvetica", label);
    check(qw_pdf_edit_text_font_map(snapshot, 1u, &font1) == QW_STATUS_OK &&
              font1.resolved && font1.scope_index == 1u &&
              font1.font_dict_object == 2 &&
              font1.font_dict_base_font != NULL &&
              strcmp(font1.font_dict_base_font, "Courier") == 0 &&
              font0.font_dict_object != font1.font_dict_object &&
              font1.font_file_object == 0 && font1.font_file_reason != NULL,
          "%s: font 1 resolves Form resources /F1 -> object 2 Courier "
          "(not the previous font)", label);
    {
        QwPdfEditTextLocation loc;
        size_t scope1_size = 0u;
        const uint8_t *scope1_content =
            qw_pdf_layout_scope_content(layout, 1u, &scope1_size);
        check(scope1_content != NULL && scope1_size == 38u &&
                  qw_pdf_edit_text_locate(snapshot, 1u, 29u, &loc, NULL) ==
                      QW_STATUS_OK &&
                  loc.is_data && loc.stream_index == 0u &&
                  loc.stream_object == 3 && loc.contents_object == 0 &&
                  loc.stream_offset == 29u && loc.stream_size == 38u,
              "%s: Form source maps to Form stream object 3", label);
        check(qw_pdf_edit_text_locate(snapshot, 1u, 38u, &loc, NULL) ==
                      QW_STATUS_OK &&
                  loc.at_content_end && !loc.is_data,
              "%s: Form content end is mapped", label);
    }
    qw_pdf_edit_text_snapshot_release(snapshot);
    qw_pdf_edit_close(edit);
    if (raw != NULL) qw_pdf_close(raw);
    qw_arena_destroy(arena);
    free(input);

    /* ---- inherited page resources: /Resources lives on the /Pages node ---- */
    label = "text-inherited-resources";
    input = NULL;
    input_size = 0u;
    check(read_file(QW_PDF_EDIT_TEXT_FIXTURE_DIR "/text-inherited-resources.pdf",
                    &input, &input_size),
          "%s: read fixture", label);
    if (input == NULL) return;
    arena = qw_arena_create(65536);
    raw = raw_open(input, input_size, arena);
    check(raw != NULL, "%s: raw parser opens", label);
    report = qw_report_create();
    edit = open_editor(input, input_size, report);
    check(edit != NULL && !qw_report_failed(report), "%s: editor opens",
          label);
    qw_report_destroy(report);
    if (edit == NULL) {
        free(input);
        if (raw != NULL) qw_pdf_close(raw);
        qw_arena_destroy(arena);
        return;
    }
    report = qw_report_create();
    snapshot = get_text(edit, 0u, report);
    check(snapshot != NULL && !qw_report_failed(report),
          "%s: text snapshot", label);
    qw_report_destroy(report);
    if (snapshot != NULL) {
        memset(&scope0, 0, sizeof(scope0));
        memset(&font0, 0, sizeof(font0));
        layout = qw_pdf_edit_text_snapshot_layout(snapshot);
        check(check_layout_integrity(snapshot, raw, label),
              "%s: layout/source/native mapping integrity", label);
        check(layout_logical_text(layout, text, sizeof(text), 0) &&
                  strcmp(text, "Inherited") == 0,
              "%s: logical text", label);
        check(qw_pdf_edit_text_scope_map(snapshot, 0u, &scope0) ==
                          QW_STATUS_OK &&
                  scope0.contents_object == 5 && !scope0.contents_is_array &&
                  scope0.content_stream_count == 1u &&
                  scope0.resources_object == 4 && !scope0.resources_direct &&
                  scope0.resources_inherited && scope0.resources_known &&
                  scope0.content_mapped && scope0.resources_reason == NULL,
              "%s: page reports inherited resources dict 4", label);
        check(qw_pdf_edit_text_font_map(snapshot, 0u, &font0) ==
                          QW_STATUS_OK &&
                  font0.resolved && font0.scope_index == 0u &&
                  font0.resources_object == 4 &&
                  !font0.resources_direct && font0.resources_inherited &&
                  font0.font_dict_object == 6 &&
                  font0.font_dict_base_font != NULL &&
                  strcmp(font0.font_dict_base_font, "Helvetica") == 0 &&
                  font0.font_file_object == 0 && font0.font_file_reason != NULL,
              "%s: font resolved from inherited resources dict 4", label);
        qw_pdf_edit_text_snapshot_release(snapshot);
    }
    qw_pdf_edit_close(edit);
    if (raw != NULL) qw_pdf_close(raw);
    qw_arena_destroy(arena);
    free(input);
}

static void test_missing_empty_and_bad_args(void) {
    uint8_t *input = NULL;
    size_t input_size = 0u;
    QwReport *report;
    QwPdfEdit *edit;
    QwPdfEditTextSnapshot *snapshot;
    QwPdfEditTextInfo info;
    QwPdfEditTextFontMap font;
    QwArena *arena;
    QwPdfDocument *raw;
    QwError validate_error;

    /* Missing font: producer warnings are preserved; no GID/font object is
     * invented; source offsets still map to the native page stream. */
    check(read_file(QW_PDF_EDIT_TEXT_LAYOUT_DIR "/t07_missing_font.pdf",
                    &input, &input_size),
          "missing-font: read fixture");
    if (input == NULL) return;
    arena = qw_arena_create(65536);
    raw = raw_open(input, input_size, arena);
    report = qw_report_create();
    edit = open_editor(input, input_size, report);
    qw_report_destroy(report);
    if (edit != NULL) {
        report = qw_report_create();
        snapshot = get_text(edit, 0u, report);
        check(snapshot != NULL, "missing-font: text snapshot");
        check(report_has_warning(report, "pdf/text/font_unresolved") &&
                  report_has_warning(report, "pdf/text/metric_estimate") &&
                  !qw_report_failed(report),
              "missing-font: producer warnings preserved in the report");
        qw_report_destroy(report);
        if (snapshot != NULL) {
            const QwPdfLayoutSnapshot *layout =
                qw_pdf_edit_text_snapshot_layout(snapshot);
            memset(&info, 0, sizeof(info));
            qw_pdf_edit_text_snapshot_info(snapshot, &info);
            check(info.status == QW_PDF_EDIT_TEXT_STATUS_OK &&
                      (info.flags & QW_PDF_EDIT_TEXT_FLAG_WARNINGS) != 0u &&
                      (info.flags & QW_PDF_EDIT_TEXT_FLAG_COMPLEX_FALLBACK) ==
                          0u &&
                      info.warning_count == 2u &&
                      snapshot_has_warning(snapshot,
                                           "pdf/text/font_unresolved") &&
                      snapshot_has_warning(snapshot,
                                           "pdf/text/metric_estimate"),
                  "missing-font: warnings are copied into the snapshot");
            check(check_layout_integrity(snapshot, raw, "missing-font"),
                  "missing-font: layout/source/native mapping integrity");
            memset(&font, 0, sizeof(font));
            check(qw_pdf_edit_text_font_map(snapshot, 0u, &font) ==
                              QW_STATUS_OK &&
                      !font.resolved && font.unresolved_reason != NULL &&
                      font.unresolved_reason[0] != '\0' &&
                      font.scope_index == QW_PDF_LAYOUT_NO_INDEX &&
                      font.font_dict_object == 0 &&
                      font.descendant_object == 0 &&
                      font.tounicode_object == 0 &&
                      font.font_descriptor_object == 0 &&
                      font.font_file_object == 0 &&
                      font.font_file_kind == 0 &&
                      font.font_file_key == NULL,
                  "missing-font: unresolved Font resource has concrete reason "
                  "and no fabricated object numbers");
            {
                const QwPdfLayoutGlyph *g = qw_pdf_layout_glyph(layout, 0u);
                const QwPdfLayoutSourceChar *s =
                    qw_pdf_layout_source(layout, 0u);
                check(g != NULL && g->gid == QW_PDF_LAYOUT_NO_GID &&
                          g->mapping_source == QW_PDF_LAYOUT_MAP_NONE &&
                          g->confidence == QW_PDF_LAYOUT_CONFIDENCE_UNKNOWN &&
                          s != NULL && s->unicode_count == 0u &&
                          s->mapping_source == QW_PDF_LAYOUT_MAP_NONE,
                      "missing-font: NO_GID / no Unicode mapping preserved "
                      "without synthesis");
            }
            qw_pdf_edit_text_snapshot_release(snapshot);
            {
                QwPdfEditTextSnapshot *no_report = NULL;
                check(qw_pdf_edit_text_snapshot(edit, 0u, &no_report, NULL) ==
                              QW_STATUS_OK &&
                          no_report != NULL &&
                          qw_pdf_edit_text_warning_count(no_report) == 2u &&
                          snapshot_has_warning(
                              no_report, "pdf/text/font_unresolved"),
                      "missing-font: report==NULL still captures producer "
                      "warnings in the snapshot");
                qw_pdf_edit_text_snapshot_release(no_report);
            }
        }
        qw_pdf_edit_close(edit);
    }
    if (raw != NULL) qw_pdf_close(raw);
    qw_arena_destroy(arena);
    free(input);
    input = NULL;
    input_size = 0u;

    /* Empty text page: a successful EMPTY snapshot, not a failure and not
     * fabricated records. */
    check(read_file(QW_PDF_EDIT_TEXT_LAYOUT_DIR "/t07_empty.pdf", &input,
                    &input_size),
          "empty-page: read fixture");
    if (input == NULL) return;
    arena = qw_arena_create(65536);
    raw = raw_open(input, input_size, arena);
    report = qw_report_create();
    edit = open_editor(input, input_size, report);
    qw_report_destroy(report);
    if (edit != NULL) {
        report = qw_report_create();
        snapshot = NULL;
        check(qw_pdf_edit_text_snapshot(edit, 0u, &snapshot, report) ==
                      QW_STATUS_OK &&
                  snapshot != NULL && !qw_report_failed(report) &&
                  report_has_warning(report, "pdf/edit_text_empty"),
              "empty-page: OK snapshot with explicit empty warning");
        qw_report_destroy(report);
        if (snapshot != NULL) {
            memset(&info, 0, sizeof(info));
            check(qw_pdf_edit_text_snapshot_info(snapshot, &info) ==
                      QW_STATUS_OK &&
                      info.status == QW_PDF_EDIT_TEXT_STATUS_EMPTY &&
                      (info.flags & QW_PDF_EDIT_TEXT_FLAG_EMPTY) != 0u &&
                      (info.flags & QW_PDF_EDIT_TEXT_FLAG_WARNINGS) != 0u &&
                      info.scope_count == 0u && info.font_count == 0u &&
                      info.source_count == 0u && info.glyph_count == 0u &&
                      info.cluster_count == 0u && info.unicode_count == 0u &&
                      info.warning_count == 1u &&
                      info.page_object == 2 &&
                      qw_pdf_edit_text_snapshot_layout(snapshot) == NULL &&
                      qw_pdf_edit_text_warning_count(snapshot) == 1u &&
                      snapshot_has_warning(snapshot, "pdf/edit_text_empty"),
                  "empty-page: EMPTY snapshot has zero records, NULL layout, "
                  "and one warning");
            {
                QwPdfEditTextScopeMap map;
                QwPdfEditTextFontMap fmap;
                QwPdfEditTextLocation loc;
                QwPdfEditTextWarning warning;
                check(qw_pdf_edit_text_scope_map(snapshot, 0u, &map) ==
                              QW_STATUS_ERR_INVALID_ARGUMENT &&
                          qw_pdf_edit_text_font_map(snapshot, 0u, &fmap) ==
                              QW_STATUS_ERR_INVALID_ARGUMENT &&
                          qw_pdf_edit_text_locate(snapshot, 0u, 0u, &loc,
                                                  NULL) ==
                              QW_STATUS_ERR_INVALID_ARGUMENT &&
                          qw_pdf_edit_text_warning(snapshot, 1u, &warning) ==
                              QW_STATUS_ERR_INVALID_ARGUMENT,
                      "empty-page: all record/location accessors reject the "
                      "empty snapshot");
            }
            qw_pdf_edit_text_snapshot_release(snapshot);
        }
        qw_pdf_edit_close(edit);
    }
    if (raw != NULL) qw_pdf_close(raw);
    qw_arena_destroy(arena);
    free(input);
    input = NULL;
    input_size = 0u;

    /* Bad arguments / out-of-range page fail cleanly and do not disturb an
     * existing independent snapshot, the editor or other pages. */
    check(read_file(QW_PDF_EDIT_TEXT_FIXTURE_DIR "/m2-chinese-list.pdf",
                    &input, &input_size),
          "bad-args: read fixture");
    if (input == NULL) return;
    report = qw_report_create();
    edit = open_editor(input, input_size, report);
    qw_report_destroy(report);
    if (edit != NULL) {
        QwPdfEditTextSnapshot *old_snapshot = NULL;
        QwPdfEditTextSnapshot *bad = NULL;
        QwReport *r1 = qw_report_create();
        old_snapshot = get_text(edit, 0u, r1);
        check(old_snapshot != NULL && !qw_report_failed(r1),
              "bad-args: baseline snapshot");
        qw_report_destroy(r1);
        if (old_snapshot != NULL) {
            QwReport *r = qw_report_create();
            check(qw_pdf_edit_text_snapshot(edit, 1u, &bad, r) ==
                          QW_STATUS_ERR_INVALID_ARGUMENT &&
                      bad == NULL &&
                      report_has_error(r, "pdf/edit_page_out_of_range") &&
                      old_snapshot != NULL,
                  "bad-args: out-of-range page fails without touching old "
                  "snapshot");
            qw_report_destroy(r);
            r = qw_report_create();
            bad = NULL;
            check(qw_pdf_edit_text_snapshot(NULL, 0u, &bad, r) ==
                          QW_STATUS_ERR_INVALID_ARGUMENT &&
                      bad == NULL &&
                      report_has_error(r, "pdf/edit_invalid_argument"),
                  "bad-args: NULL editor fails");
            qw_report_destroy(r);
            r = qw_report_create();
            check(qw_pdf_edit_text_snapshot(edit, 0u, NULL, r) ==
                          QW_STATUS_ERR_INVALID_ARGUMENT &&
                      report_has_error(r, "pdf/edit_invalid_argument"),
                  "bad-args: NULL output slot fails");
            qw_report_destroy(r);
            check(qw_pdf_layout_snapshot_validate(
                      qw_pdf_edit_text_snapshot_layout(old_snapshot),
                      &validate_error) == QW_STATUS_OK,
                  "bad-args: old snapshot still validates");
            check(qw_pdf_edit_draw_count(edit) == 2u &&
                      qw_pdf_edit_page_count(edit) == 1u,
                  "bad-args: editor state unchanged");
            {
                QwPdfEditTextLocation loc;
                QwReport *lr = qw_report_create();
                const QwPdfLayoutSnapshot *ly =
                    qw_pdf_edit_text_snapshot_layout(old_snapshot);
                const QwPdfLayoutScope *sc = qw_pdf_layout_scope(ly, 0u);
                check(qw_pdf_edit_text_locate(
                          old_snapshot, 0u,
                          sc != NULL ? (size_t)sc->content_size + 1u : 1u,
                          &loc, lr) == QW_STATUS_ERR_INVALID_ARGUMENT &&
                          report_has_error(lr, "pdf/edit_text_offset_unmapped"),
                      "bad-args: locate beyond content fails with stable code");
                qw_report_destroy(lr);
            }
            qw_pdf_edit_text_snapshot_release(old_snapshot);
        }
        qw_pdf_edit_close(edit);
    }
    free(input);
}

static void test_complex_fallback_warning(void) {
    const char *label = "vertical-complex-fallback";
    uint8_t *input = NULL;
    size_t input_size = 0u;
    QwReport *report;
    QwPdfEdit *edit;
    QwPdfEditTextSnapshot *snapshot;
    QwPdfEditTextInfo info;
    QwArena *arena;
    QwPdfDocument *raw;
    char text[256];

    check(read_file(QW_PDF_EDIT_TEXT_VERTICAL_DIR "/t09_vertical_columns.pdf",
                    &input, &input_size),
          "%s: read vertical fixture", label);
    if (input == NULL) return;
    arena = qw_arena_create(65536);
    raw = raw_open(input, input_size, arena);
    report = qw_report_create();
    edit = open_editor(input, input_size, report);
    qw_report_destroy(report);
    check(edit != NULL, "%s: editor opens vertical fixture", label);
    if (edit == NULL) {
        free(input);
        if (raw != NULL) qw_pdf_close(raw);
        qw_arena_destroy(arena);
        return;
    }
    report = qw_report_create();
    snapshot = get_text(edit, 0u, report);
    check(snapshot != NULL && !qw_report_failed(report) &&
              report_has_warning(report, "pdf/layout_extract/complex_fallback"),
          "%s: OK snapshot preserves producer fallback warning", label);
    qw_report_destroy(report);
    if (snapshot != NULL) {
        memset(&info, 0, sizeof(info));
        qw_pdf_edit_text_snapshot_info(snapshot, &info);
        check(info.status == QW_PDF_EDIT_TEXT_STATUS_OK &&
                  (info.flags & QW_PDF_EDIT_TEXT_FLAG_COMPLEX_FALLBACK) != 0u &&
                  (info.flags & QW_PDF_EDIT_TEXT_FLAG_WARNINGS) != 0u &&
                  info.warning_count >= 1u &&
                  snapshot_has_warning(
                      snapshot, "pdf/layout_extract/complex_fallback"),
              "%s: fallback flag and warning are retained in snapshot", label);
        check(check_layout_integrity(snapshot, raw, label),
              "%s: fallback layout/source/native integrity", label);
        check(layout_logical_text(
                  qw_pdf_edit_text_snapshot_layout(snapshot), text,
                  sizeof(text), 1) &&
                  text[0] != '\0',
              "%s: fallback base layout still exposes its text", label);
        qw_pdf_edit_text_snapshot_release(snapshot);
    }
    qw_pdf_edit_close(edit);
    if (raw != NULL) qw_pdf_close(raw);
    qw_arena_destroy(arena);
    free(input);
}

static void test_w3c_independent(void) {
    const char *label = "w3c-simple-tounicode";
    uint8_t *input = NULL;
    size_t input_size = 0u;
    QwReport *report;
    QwPdfEdit *edit;
    QwPdfEditTextSnapshot *snapshot;
    QwPdfEditTextInfo info;
    QwPdfEditTextScopeMap scope;
    QwPdfEditTextFontMap font;
    const QwPdfLayoutSnapshot *layout;
    QwArena *arena;
    QwPdfDocument *raw;
    char text[128];
    char norm[128];

    check(read_file(QW_PDF_EDIT_TEXT_SIMPLE, &input, &input_size),
          "%s: read W3C dummy PDF", label);
    if (input == NULL) return;
    arena = qw_arena_create(65536);
    raw = raw_open(input, input_size, arena);
    check(raw != NULL, "%s: raw parser opens W3C fixture", label);
    report = qw_report_create();
    edit = open_editor(input, input_size, report);
    qw_report_destroy(report);
    check(edit != NULL, "%s: editor opens", label);
    if (edit == NULL) {
        free(input);
        if (raw != NULL) qw_pdf_close(raw);
        qw_arena_destroy(arena);
        return;
    }
    report = qw_report_create();
    snapshot = get_text(edit, 0u, report);
    check(snapshot != NULL && !qw_report_failed(report) &&
              qw_report_warning_count(report) == 0u,
          "%s: text snapshot without warnings", label);
    qw_report_destroy(report);
    if (snapshot != NULL) {
        memset(&info, 0, sizeof(info));
        qw_pdf_edit_text_snapshot_info(snapshot, &info);
        layout = qw_pdf_edit_text_snapshot_layout(snapshot);
        check(info.status == QW_PDF_EDIT_TEXT_STATUS_OK && info.flags == 0u &&
                  info.scope_count == 1u && info.font_count == 1u &&
                  info.source_count == 14u && info.glyph_count == 12u &&
                  info.cluster_count == 14u && info.warning_count == 0u,
              "%s: counts", label);
        check(check_layout_integrity(snapshot, raw, label),
              "%s: layout/source/native mapping integrity", label);
        check(layout_logical_text(layout, text, sizeof(text), 0) &&
                  strcmp(text, "Dummy PDF file") == 0 &&
                  layout_logical_text(layout, norm, sizeof(norm), 1) &&
                  strcmp(norm, "DummyPDFfile") == 0,
              "%s: logical text is 'Dummy PDF file'", label);
        memset(&scope, 0, sizeof(scope));
        check(qw_pdf_edit_text_scope_map(snapshot, 0u, &scope) ==
                          QW_STATUS_OK &&
                  scope.contents_object == 2 && !scope.contents_is_array &&
                  scope.content_stream_count == 1u &&
                  scope.resources_object == 11 && !scope.resources_direct &&
                  !scope.resources_inherited && scope.resources_known &&
                  scope.content_mapped,
              "%s: root content/resources provenance", label);
        memset(&font, 0, sizeof(font));
        check(qw_pdf_edit_text_font_map(snapshot, 0u, &font) == QW_STATUS_OK &&
                  font.resolved && font.scope_index == 0u &&
                  font.resources_object == 11 &&
                  font.font_dict_object == 9 &&
                  font.font_dict_base_font != NULL &&
                  strcmp(font.font_dict_base_font, "BAAAAA+Arial-BoldMT") == 0 &&
                  font.descendant_object == 0 && font.tounicode_object == 8 &&
                  font.font_descriptor_object == 7 &&
                  !font.font_descriptor_on_descendant &&
                  font.font_file_object == 5 && font.font_file_kind == 2 &&
                  font.font_file_key != NULL &&
                  strcmp(font.font_file_key, "FontFile2") == 0 &&
                  font.font_file_reason == NULL,
              "%s: embedded font chain", label);
        {
            const QwPdfLayoutGlyph *g0 = qw_pdf_layout_glyph(layout, 0u);
            const QwPdfLayoutFont *lf = qw_pdf_layout_font(layout, 0u);
            uint8_t *program = NULL;
            uint8_t *cmap = NULL;
            size_t program_size = 0u;
            size_t cmap_size = 0u;
            int program_ok = raw_stream_bytes(raw, 5, &program, &program_size);
            int cmap_ok = raw_stream_bytes(raw, 8, &cmap, &cmap_size);
            check(lf != NULL && lf->kind == QW_PDF_LAYOUT_FONT_TRUETYPE &&
                      lf->embedding ==
                          QW_PDF_LAYOUT_FONT_EMBEDDING_EMBEDDED &&
                      g0 != NULL && g0->gid != QW_PDF_LAYOUT_NO_GID,
                  "%s: layout font/glyph exposes real TrueType embedding/GID",
                  label);
            check(program_ok && program_size > 4u && program != NULL &&
                      (memcmp(program, "\x00\x01\x00\x00", 4u) == 0 ||
                       memcmp(program, "OTTO", 4u) == 0 ||
                       memcmp(program, "true", 4u) == 0),
                  "%s: FontFile2 object 5 is an sfnt stream (ok=%d size=%zu "
                  "first=%02X%02X%02X%02X)", label, program_ok, program_size,
                  program != NULL && program_size > 0 ? program[0] : 0,
                  program != NULL && program_size > 1 ? program[1] : 0,
                  program != NULL && program_size > 2 ? program[2] : 0,
                  program != NULL && program_size > 3 ? program[3] : 0);
            check(cmap_ok && cmap_size > 0u,
                  "%s: ToUnicode object 8 is a stream (ok=%d size=%zu)",
                  label, cmap_ok, cmap_size);
            free(program);
            free(cmap);
        }
        /* No edits: writing/reopening is checked on the M2 image page; this
         * independent page is checked for open/enumerate/source mapping. */
        qw_pdf_edit_text_snapshot_release(snapshot);
    }
    qw_pdf_edit_close(edit);
    if (raw != NULL) qw_pdf_close(raw);
    qw_arena_destroy(arena);
    free(input);
}

static void test_rfc_independent(void) {
    const char *label = "rfc2616";
    static const size_t selected_pages[] = {0u, 1u, 2u, 10u, 50u, 113u};
    uint8_t *input = NULL;
    size_t input_size = 0u;
    QwReport *report;
    QwPdfEdit *edit;
    QwPdfEditTextSnapshot *snapshot;
    QwPdfEditTextInfo info;
    QwPdfEditTextScopeMap scope;
    QwPdfEditTextFontMap font;
    const QwPdfLayoutSnapshot *layout;
    QwArena *arena;
    QwPdfDocument *raw;
    char *norm = NULL;
    size_t norm_size = 65536u;
    size_t si;
    size_t ok_pages = 0u;
    size_t empty_pages = 0u;

    check(read_file(QW_PDF_EDIT_TEXT_RFC, &input, &input_size),
          "%s: read RFC 2616", label);
    if (input == NULL) return;
    arena = qw_arena_create(1048576);
    raw = raw_open(input, input_size, arena);
    report = qw_report_create();
    edit = open_editor(input, input_size, report);
    qw_report_destroy(report);
    check(edit != NULL, "%s: editor opens", label);
    if (edit == NULL) {
        free(input);
        if (raw != NULL) qw_pdf_close(raw);
        qw_arena_destroy(arena);
        return;
    }
    check(qw_pdf_edit_page_count(edit) > 10u, "%s: many pages", label);
    report = qw_report_create();
    snapshot = get_text(edit, 0u, report);
    check(snapshot != NULL && !qw_report_failed(report) &&
              report_has_warning(report, "pdf/text/metric_estimate"),
          "%s: page 0 text snapshot with producer warnings", label);
    qw_report_destroy(report);
    if (snapshot != NULL) {
        memset(&info, 0, sizeof(info));
        qw_pdf_edit_text_snapshot_info(snapshot, &info);
        layout = qw_pdf_edit_text_snapshot_layout(snapshot);
        check(info.status == QW_PDF_EDIT_TEXT_STATUS_OK &&
                  (info.flags & QW_PDF_EDIT_TEXT_FLAG_WARNINGS) != 0u &&
                  (info.flags & QW_PDF_EDIT_TEXT_FLAG_COMPLEX_FALLBACK) == 0u &&
                  info.warning_count >= 2u && info.scope_count == 1u &&
                  info.font_count == 3u && info.source_count == 2369u &&
                  info.glyph_count == 1255u && info.cluster_count == 2369u,
              "%s: page 0 counts/warnings match the parsed RFC page", label);
        check(check_layout_integrity(snapshot, raw, label),
              "%s: huge multi-column page layout/source/native integrity",
              label);
        norm = (char *)malloc(norm_size);
        check(norm != NULL &&
                  layout_logical_text(layout, norm, norm_size, 1) &&
                  bytes_contain((const uint8_t *)norm, strlen(norm),
                                "NetworkWorkingGroup") &&
                  bytes_contain((const uint8_t *)norm, strlen(norm),
                                "RequestforComments:2616"),
              "%s: layout logical text contains the RFC header text", label);
        free(norm);
        memset(&scope, 0, sizeof(scope));
        check(qw_pdf_edit_text_scope_map(snapshot, 0u, &scope) ==
                          QW_STATUS_OK &&
                  scope.page_object == 1 && scope.contents_object == 2 &&
                  !scope.contents_is_array &&
                  scope.content_stream_count == 1u &&
                  scope.resources_object == 3 && !scope.resources_direct &&
                  !scope.resources_inherited && scope.resources_known &&
                  scope.content_mapped,
              "%s: root page content/resources provenance", label);
        memset(&font, 0, sizeof(font));
        check(qw_pdf_edit_text_font_map(snapshot, 0u, &font) == QW_STATUS_OK &&
                  font.resolved && font.scope_index == 0u &&
                  font.resources_object == 3 &&
                  font.font_dict_object == 4 &&
                  font.font_dict_base_font != NULL &&
                  strcmp(font.font_dict_base_font, "Times-Roman") == 0 &&
                  font.font_file_object == 0 && font.font_file_reason != NULL,
              "%s: font 0 Times-Roman map", label);
        check(qw_pdf_edit_text_font_map(snapshot, 1u, &font) == QW_STATUS_OK &&
                  font.resolved && font.font_dict_object == 5 &&
                  font.font_dict_base_font != NULL &&
                  strcmp(font.font_dict_base_font, "Courier") == 0,
              "%s: font 1 Courier map", label);
        check(qw_pdf_edit_text_font_map(snapshot, 2u, &font) == QW_STATUS_OK &&
                  font.resolved && font.font_dict_object == 6 &&
                  font.font_dict_base_font != NULL &&
                  strcmp(font.font_dict_base_font, "Times-Bold") == 0,
              "%s: font 2 Times-Bold map", label);
        qw_pdf_edit_text_snapshot_release(snapshot);
    }

    /* A small multi-page sample: each selected page must either produce a
     * valid non-empty layout or an explicit EMPTY snapshot; no page may fail
     * or return a half-filled layout, and failures/empties are counted from
     * the actual result rather than assumed. */
    for (si = 0u; si < sizeof(selected_pages) / sizeof(selected_pages[0]);
         si++) {
        QwReport *pr = qw_report_create();
        QwPdfEditTextSnapshot *ps = NULL;
        QwStatus st;
        if (selected_pages[si] >= qw_pdf_edit_page_count(edit)) {
            qw_report_destroy(pr);
            continue;
        }
        st = qw_pdf_edit_text_snapshot(edit, selected_pages[si], &ps, pr);
        if (st == QW_STATUS_OK && ps != NULL) {
            QwPdfEditTextInfo pi;
            QwError pe;
            qw_pdf_edit_text_snapshot_info(ps, &pi);
            qw_error_clear(&pe);
            check(pi.status == QW_PDF_EDIT_TEXT_STATUS_EMPTY ||
                      (pi.status == QW_PDF_EDIT_TEXT_STATUS_OK &&
                       qw_pdf_edit_text_snapshot_layout(ps) != NULL &&
                       qw_pdf_layout_snapshot_validate(
                           qw_pdf_edit_text_snapshot_layout(ps), &pe) ==
                           QW_STATUS_OK),
                  "%s: page %zu is a valid layout or explicit EMPTY snapshot",
                  label, selected_pages[si]);
            if (pi.status == QW_PDF_EDIT_TEXT_STATUS_EMPTY) {
                empty_pages++;
            } else {
                ok_pages++;
            }
        } else {
            check(0, "%s: page %zu text snapshot failed at sample (%s)", label,
                  selected_pages[si],
                  qw_report_error(pr) ? qw_report_error(pr)->code : "?");
        }
        qw_pdf_edit_text_snapshot_release(ps);
        qw_report_destroy(pr);
    }
    check(ok_pages >= 2u && ok_pages + empty_pages >= 2u,
          "%s: multi-page sample produced %zu OK and %zu EMPTY snapshots",
          label, ok_pages, empty_pages);
    (void)info;
    qw_pdf_edit_close(edit);
    if (raw != NULL) qw_pdf_close(raw);
    qw_arena_destroy(arena);
    free(input);
}

/* Review-fix regression (P1): a direct Form XObject with no /Resources of its
 * own must inherit the page's resource dictionary through its parent scope;
 * its /F1 font must be mapped via scope 1 with resources_inherited=1 to the
 * Helvetica object 6, not through a name-only/global fallback. */
static void test_form_inherited_resources_direct(void) {
    const char *label = "form-inherited-direct";
    uint8_t *input = NULL;
    size_t input_size = 0u;
    QwReport *report;
    QwPdfEdit *edit;
    QwPdfEditTextSnapshot *snapshot;
    QwPdfEditTextInfo info;
    QwPdfEditTextScopeMap root_map;
    QwPdfEditTextScopeMap form_map;
    QwPdfEditTextFontMap font;
    QwPdfEditTextLocation loc;
    const QwPdfLayoutSnapshot *layout;
    const QwPdfLayoutSourceChar *source;
    QwArena *arena;
    QwPdfDocument *raw;
    char text[128];

    check(read_file(QW_PDF_EDIT_TEXT_FIXTURE_DIR "/form-inherited-resources.pdf",
                    &input, &input_size),
          "%s: read self-authored direct inherited-Form fixture", label);
    if (input == NULL) return;
    arena = qw_arena_create(65536);
    raw = raw_open(input, input_size, arena);
    report = qw_report_create();
    edit = open_editor(input, input_size, report);
    check(edit != NULL && !qw_report_failed(report), "%s: editor opens",
          label);
    qw_report_destroy(report);
    if (edit == NULL) {
        free(input);
        if (raw != NULL) qw_pdf_close(raw);
        qw_arena_destroy(arena);
        return;
    }
    report = qw_report_create();
    snapshot = get_text(edit, 0u, report);
    check(snapshot != NULL && !qw_report_failed(report),
          "%s: text snapshot", label);
    qw_report_destroy(report);
    if (snapshot != NULL) {
        memset(&info, 0, sizeof(info));
        qw_pdf_edit_text_snapshot_info(snapshot, &info);
        layout = qw_pdf_edit_text_snapshot_layout(snapshot);
        check(info.status == QW_PDF_EDIT_TEXT_STATUS_OK &&
                  info.scope_count == 2u && info.font_count == 1u &&
                  info.source_count == 13u && info.glyph_count == 13u &&
                  info.cluster_count == 13u,
              "%s: two scopes, one Form font, 13 text records", label);
        check(layout != NULL && check_layout_integrity(snapshot, raw, label),
              "%s: layout/source/native mapping integrity", label);
        check(layout_logical_text(layout, text, sizeof(text), 0) &&
                  strcmp(text, "FormInherited") == 0,
              "%s: logical text from inherited Form is FormInherited", label);
        memset(&root_map, 0, sizeof(root_map));
        memset(&form_map, 0, sizeof(form_map));
        check(qw_pdf_edit_text_scope_map(snapshot, 0u, &root_map) ==
                      QW_STATUS_OK &&
                  root_map.kind == QW_PDF_LAYOUT_SCOPE_PAGE_CONTENT &&
                  root_map.page_object == 3 &&
                  root_map.contents_object == 7 &&
                  root_map.resources_object == 4 &&
                  !root_map.resources_direct && !root_map.resources_inherited &&
                  root_map.resources_known && root_map.content_mapped,
              "%s: page root uses own indirect resources object 4", label);
        check(qw_pdf_edit_text_scope_map(snapshot, 1u, &form_map) ==
                      QW_STATUS_OK &&
                  form_map.kind == QW_PDF_LAYOUT_SCOPE_FORM_XOBJECT &&
                  form_map.parent_scope == 0u && form_map.depth == 1u &&
                  form_map.form_object == 5 && form_map.form_name != NULL &&
                  strcmp(form_map.form_name, "Fm0") == 0 &&
                  form_map.resources_object == 4 &&
                  !form_map.resources_direct &&
                  form_map.resources_inherited && form_map.resources_known &&
                  form_map.content_mapped && form_map.resources_reason == NULL &&
                  form_map.form_matrix_present == 0,
              "%s: Form scope 1 has no own Resources and reports inherited "
              "page resources object 4", label);
        memset(&font, 0, sizeof(font));
        check(qw_pdf_edit_text_font_map(snapshot, 0u, &font) == QW_STATUS_OK &&
                  font.resolved && font.unresolved_reason == NULL &&
                  font.scope_index == 1u && font.resources_object == 4 &&
                  !font.resources_direct && font.resources_inherited &&
                  font.font_dict_object == 6 &&
                  font.font_dict_base_font != NULL &&
                  strcmp(font.font_dict_base_font, "Helvetica") == 0 &&
                  font.descendant_object == 0 && font.tounicode_object == 0 &&
                  font.font_descriptor_object == 0 &&
                  font.font_file_object == 0 && font.font_file_reason != NULL,
              "%s: Form /F1 resolves via scope 1 inherited resources -> "
              "Helvetica object 6", label);
        source = qw_pdf_layout_source(layout, 0u);
        check(source != NULL && source->scope == 1u &&
                  qw_pdf_edit_text_locate(snapshot, 1u, source->offset, &loc,
                                          NULL) == QW_STATUS_OK &&
                  loc.is_data && loc.stream_object == 5 &&
                  loc.contents_object == 0 && loc.stream_size == 44u,
              "%s: Form source locates in Form stream object 5", label);
        qw_pdf_edit_text_snapshot_release(snapshot);
    }
    qw_pdf_edit_close(edit);
    free(input);
    if (raw != NULL) qw_pdf_close(raw);
    qw_arena_destroy(arena);
}

/* Review-fix regression (P1): nested Form Fm1 has no /Resources, its parent
 * Fm0 owns resources object 6 with /F1 -> Courier object 11, while the page
 * has /F1 -> Helvetica object 10. Scope 2 must inherit Fm0's resource
 * dictionary (not the page's or a global name fallback), map font 1 to
 * Courier object 11 with scope_index=2/resources_inherited=1, and Fm0's own
 * scope 1 must use its own resources object 6. */
static void test_form_inherited_resources_nested(void) {
    const char *label = "form-inherited-nested";
    uint8_t *input = NULL;
    size_t input_size = 0u;
    QwReport *report;
    QwPdfEdit *edit;
    QwPdfEditTextSnapshot *snapshot;
    QwPdfEditTextInfo info;
    QwPdfEditTextScopeMap scope0_map;
    QwPdfEditTextScopeMap scope1_map;
    QwPdfEditTextScopeMap scope2_map;
    QwPdfEditTextFontMap font0;
    QwPdfEditTextFontMap font1;
    QwPdfEditTextLocation loc;
    const QwPdfLayoutSnapshot *layout;
    const QwPdfLayoutSourceChar *source;
    QwArena *arena;
    QwPdfDocument *raw;
    char text[128];

    check(read_file(
              QW_PDF_EDIT_TEXT_FIXTURE_DIR
              "/form-nested-inherited-resources.pdf",
              &input, &input_size),
          "%s: read self-authored nested inherited-Form fixture", label);
    if (input == NULL) return;
    arena = qw_arena_create(65536);
    raw = raw_open(input, input_size, arena);
    report = qw_report_create();
    edit = open_editor(input, input_size, report);
    check(edit != NULL && !qw_report_failed(report), "%s: editor opens",
          label);
    qw_report_destroy(report);
    if (edit == NULL) {
        free(input);
        if (raw != NULL) qw_pdf_close(raw);
        qw_arena_destroy(arena);
        return;
    }
    report = qw_report_create();
    snapshot = get_text(edit, 0u, report);
    check(snapshot != NULL && !qw_report_failed(report),
          "%s: text snapshot", label);
    qw_report_destroy(report);
    if (snapshot != NULL) {
        memset(&info, 0, sizeof(info));
        qw_pdf_edit_text_snapshot_info(snapshot, &info);
        layout = qw_pdf_edit_text_snapshot_layout(snapshot);
        check(info.status == QW_PDF_EDIT_TEXT_STATUS_OK &&
                  info.scope_count == 3u && info.font_count == 2u &&
                  info.source_count == 10u && info.glyph_count == 10u &&
                  info.cluster_count == 10u,
              "%s: three scopes, two fonts, 10 text records", label);
        check(layout != NULL && check_layout_integrity(snapshot, raw, label),
              "%s: nested layout/source/native mapping integrity", label);
        check(layout_logical_text(layout, text, sizeof(text), 0) &&
                  strcmp(text, "PageNested") == 0,
              "%s: page + nested Form text are preserved", label);
        memset(&scope0_map, 0, sizeof(scope0_map));
        memset(&scope1_map, 0, sizeof(scope1_map));
        memset(&scope2_map, 0, sizeof(scope2_map));
        check(qw_pdf_edit_text_scope_map(snapshot, 0u, &scope0_map) ==
                      QW_STATUS_OK &&
                  scope0_map.resources_object == 4 &&
                  !scope0_map.resources_inherited &&
                  !scope0_map.resources_direct && scope0_map.resources_known,
              "%s: page scope owns resources object 4", label);
        check(qw_pdf_edit_text_scope_map(snapshot, 1u, &scope1_map) ==
                      QW_STATUS_OK &&
                  scope1_map.kind == QW_PDF_LAYOUT_SCOPE_FORM_XOBJECT &&
                  scope1_map.parent_scope == 0u && scope1_map.depth == 1u &&
                  scope1_map.form_object == 5 && scope1_map.form_name != NULL &&
                  strcmp(scope1_map.form_name, "Fm0") == 0 &&
                  scope1_map.resources_object == 6 &&
                  !scope1_map.resources_direct &&
                  !scope1_map.resources_inherited &&
                  scope1_map.resources_known && scope1_map.content_mapped &&
                  scope1_map.resources_reason == NULL,
              "%s: Fm0 scope 1 uses its own resources object 6", label);
        check(qw_pdf_edit_text_scope_map(snapshot, 2u, &scope2_map) ==
                      QW_STATUS_OK &&
                  scope2_map.kind == QW_PDF_LAYOUT_SCOPE_FORM_XOBJECT &&
                  scope2_map.parent_scope == 1u && scope2_map.depth == 2u &&
                  scope2_map.form_object == 7 && scope2_map.form_name != NULL &&
                  strcmp(scope2_map.form_name, "Fm1") == 0 &&
                  scope2_map.resources_object == 6 &&
                  !scope2_map.resources_direct &&
                  scope2_map.resources_inherited &&
                  scope2_map.resources_known && scope2_map.content_mapped &&
                  scope2_map.resources_reason == NULL,
              "%s: Fm1 scope 2 has no own Resources and inherits Fm0's "
              "resource dictionary object 6", label);
        memset(&font0, 0, sizeof(font0));
        memset(&font1, 0, sizeof(font1));
        check(qw_pdf_edit_text_font_map(snapshot, 0u, &font0) ==
                      QW_STATUS_OK &&
                  font0.resolved && font0.scope_index == 0u &&
                  font0.resources_object == 4 &&
                  !font0.resources_direct && !font0.resources_inherited &&
                  font0.font_dict_object == 10 &&
                  font0.font_dict_base_font != NULL &&
                  strcmp(font0.font_dict_base_font, "Helvetica") == 0,
              "%s: page font 0 maps to Helvetica object 10 via scope 0", label);
        check(qw_pdf_edit_text_font_map(snapshot, 1u, &font1) ==
                      QW_STATUS_OK &&
                  font1.resolved && font1.unresolved_reason == NULL &&
                  font1.scope_index == 2u && font1.resources_object == 6 &&
                  !font1.resources_direct && font1.resources_inherited &&
                  font1.font_dict_object == 11 &&
                  font1.font_dict_base_font != NULL &&
                  strcmp(font1.font_dict_base_font, "Courier") == 0 &&
                  font1.font_descriptor_object == 0 &&
                  font1.font_file_object == 0 &&
                  font1.font_file_reason != NULL,
              "%s: nested Fm1 font 1 maps via scope 2 inherited resources "
              "object 6 -> Courier object 11 (not page Helvetica 10)", label);
        check(qw_pdf_layout_font(layout, 0u) != NULL &&
                  qw_pdf_layout_font(layout, 1u) != NULL,
              "%s: layout exposes both page and nested Form fonts", label);
        source = qw_pdf_layout_source(layout, 4u);
        check(source != NULL && source->scope == 2u &&
                  qw_pdf_edit_text_locate(snapshot, 2u, source->offset, &loc,
                                          NULL) == QW_STATUS_OK &&
                  loc.is_data && loc.stream_object == 7 &&
                  loc.contents_object == 0 && loc.stream_size == 37u,
              "%s: nested Form source maps to Fm1 stream object 7", label);
        qw_pdf_edit_text_snapshot_release(snapshot);
    }
    qw_pdf_edit_close(edit);
    free(input);
    if (raw != NULL) qw_pdf_close(raw);
    qw_arena_destroy(arena);
}

int main(void) {
    test_m2_text_and_image_edit();
    test_text_array_contents();
    test_form_and_inherited_resources();
    test_form_inherited_resources_direct();
    test_form_inherited_resources_nested();
    test_missing_empty_and_bad_args();
    test_complex_fallback_warning();
    test_w3c_independent();
    test_rfc_independent();
    if (failures != 0) {
        fprintf(stderr, "pdf_edit_text_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("pdf_edit_text_test: all checks passed\n");
    return 0;
}
