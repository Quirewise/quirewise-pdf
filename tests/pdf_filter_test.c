#include <stdio.h>
#include <string.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf.h"
#include "quirewise/pdf/internal/pdf_internal.h"

#ifndef QW_PDF_FILTER_LZW
#  define QW_PDF_FILTER_LZW "lzw.pdf"
#endif
#ifndef QW_PDF_FILTER_LZW_EARLY_ZERO
#  define QW_PDF_FILTER_LZW_EARLY_ZERO "lzw_early_zero.pdf"
#endif
#ifndef QW_PDF_FILTER_RUNLENGTH
#  define QW_PDF_FILTER_RUNLENGTH "runlength.pdf"
#endif
#ifndef QW_PDF_FILTER_CHAIN
#  define QW_PDF_FILTER_CHAIN "chain.pdf"
#endif

#define TEXT_CAPACITY 65536u

static int fail(const char *path, const char *message) {
    fprintf(stderr, "pdf_filter_test: %s: %s\n", path, message);
    return 1;
}

static int read_fixed_text(const char *path, char *text, size_t capacity) {
    QwError error;
    QwReadOptions options;
    QwSource source;
    QwDocument *document = NULL;
    const QwFixedView *fixed;
    size_t used = 0;
    int status;

    if (capacity == 0u) {
        return 0;
    }
    text[0] = '\0';
    qw_error_clear(&error);
    qw_read_options_init(&options);
    options.format_hint = "pdf";
    status = qw_source_file(path, &source, &error);
    if (status != QW_STATUS_OK) {
        return 0;
    }
    status = qw_read(&source, &options, &document, NULL);
    qw_source_close(&source);
    if (status != QW_STATUS_OK || document == NULL) {
        qw_document_free(document);
        return 0;
    }
    fixed = qw_document_fixed(document);
    if (fixed != NULL) {
        size_t page_index;
        for (page_index = 0; page_index < fixed->page_count; page_index++) {
            const QwFixedPage *page = &fixed->pages[page_index];
            size_t block_index;
            for (block_index = 0; block_index < page->block_count;
                 block_index++) {
                const QwFixedBlock *block = &page->blocks[block_index];
                size_t run_index;
                for (run_index = 0; run_index < block->text_run_count;
                     run_index++) {
                    const char *run = block->text_runs[run_index].text;
                    size_t length;
                    if (run == NULL) {
                        continue;
                    }
                    length = strlen(run);
                    if (used + length + 1u >= capacity) {
                        continue;
                    }
                    memcpy(text + used, run, length);
                    used += length;
                    text[used] = '\0';
                }
            }
        }
    }
    qw_document_free(document);
    return 1;
}

/*
 * A hostile /DecodeParms /Columns value (4000000000000000000) multiplied by
 * colors=4 used to overflow the signed row-width computation (UBSan: signed
 * integer overflow) and then request a SIZE_MAX-row allocation, so stream
 * decoding failed with OOM. The predictor now rejects a Columns value that
 * would overflow or wrap row_bytes+1 as QW_STATUS_ERR_UNSUPPORTED, which the
 * stream decoder treats like its other unsupported predictor parameters: the
 * Flate-decoded bytes are kept. The stream is a hand-built zlib stored block
 * holding "hello".
 */
static int check_png_predictor_row_bound(void) {
    static const unsigned char payload[5] = {'h', 'e', 'l', 'l', 'o'};
    unsigned char zlib_data[32];
    unsigned char pdf[2048];
    size_t offsets[5];
    size_t position = 0u;
    size_t zsize = 0u;
    size_t i;
    size_t xref;
    uint32_t adler_a = 1u;
    uint32_t adler_b = 0u;
    QwSource source;
    QwArena *arena = NULL;
    QwPdfDocument *document = NULL;
    QwPdfObj ref;
    QwPdfObj *stream;
    QwBuffer decoded;
    QwError error;
    int status;
    int ok;

    zlib_data[zsize++] = 0x78u;
    zlib_data[zsize++] = 0x01u;
    zlib_data[zsize++] = 0x01u; /* final stored block */
    zlib_data[zsize++] = 0x05u;
    zlib_data[zsize++] = 0x00u;
    zlib_data[zsize++] = 0xFAu;
    zlib_data[zsize++] = 0xFFu;
    memcpy(zlib_data + zsize, payload, sizeof(payload));
    zsize += sizeof(payload);
    for (i = 0u; i < sizeof(payload); ++i) {
        adler_a = (adler_a + payload[i]) % 65521u;
        adler_b = (adler_b + adler_a) % 65521u;
    }
    zlib_data[zsize++] = (unsigned char)(adler_b >> 8);
    zlib_data[zsize++] = (unsigned char)adler_b;
    zlib_data[zsize++] = (unsigned char)(adler_a >> 8);
    zlib_data[zsize++] = (unsigned char)adler_a;

#define FILTER_APPEND(...)                                                    \
    do {                                                                      \
        position += (size_t)snprintf((char *)pdf + position,                  \
                                     sizeof(pdf) - position, __VA_ARGS__);    \
    } while (0)
    FILTER_APPEND("%s", "%PDF-1.7\n");
    offsets[1] = position;
    FILTER_APPEND("%s",
                  "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
    offsets[2] = position;
    FILTER_APPEND("%s", "2 0 obj\n<< /Type /Pages /Count 1 "
                        "/Kids [3 0 R] >>\nendobj\n");
    offsets[3] = position;
    FILTER_APPEND("%s", "3 0 obj\n<< /Type /Page /Parent 2 0 R "
                        "/MediaBox [0 0 100 100] /Contents 4 0 R >>\n"
                        "endobj\n");
    offsets[4] = position;
    FILTER_APPEND("4 0 obj\n<< /Filter /FlateDecode /DecodeParms << "
                  "/Predictor 15 /Colors 4 /BitsPerComponent 8 /Columns "
                  "4000000000000000000 >> /Length %zu >>\nstream\n",
                  zsize);
    memcpy(pdf + position, zlib_data, zsize);
    position += zsize;
    FILTER_APPEND("%s", "\nendstream\nendobj\n");
    xref = position;
    FILTER_APPEND("%s", "xref\n0 5\n0000000000 65535 f \n");
    for (i = 1u; i <= 4u; ++i) {
        FILTER_APPEND("%010zu 00000 n \n", offsets[i]);
    }
    FILTER_APPEND("trailer\n<< /Size 5 /Root 1 0 R >>\nstartxref\n%zu\n%s", xref,
                  "%%EOF\n");
#undef FILTER_APPEND

    arena = qw_arena_create(65536);
    if (arena == NULL) return fail("predictor-columns", "arena allocation");
    if (qw_source_memory(pdf, position, &source) != QW_STATUS_OK) {
        qw_arena_destroy(arena);
        return fail("predictor-columns", "source");
    }
    if (qw_pdf_open_ex(&source, NULL, 0, NULL, 0, arena, &document, NULL) !=
            QW_STATUS_OK ||
        document == NULL) {
        qw_source_close(&source);
        qw_arena_destroy(arena);
        return fail("predictor-columns", "PDF did not open");
    }
    qw_source_close(&source);
    memset(&ref, 0, sizeof(ref));
    ref.kind = QW_PDF_REF;
    ref.value.ref.number = 4;
    stream = qw_pdf_resolve(document, &ref);
    if (stream == NULL || stream->kind != QW_PDF_STREAM) {
        qw_pdf_close(document);
        qw_arena_destroy(arena);
        return fail("predictor-columns", "stream object missing");
    }
    qw_buffer_init(&decoded);
    qw_error_clear(&error);
    status = qw_pdf_stream_decode(document, stream, &decoded, &error);
    ok = status == QW_STATUS_OK && decoded.size == sizeof(payload) &&
         decoded.data != NULL &&
         memcmp(decoded.data, payload, sizeof(payload)) == 0;
    if (!ok) {
        fprintf(stderr,
                "pdf_filter_test: predictor columns bound: status=%d size=%zu\n",
                status, decoded.size);
    }
    qw_buffer_free(&decoded);
    qw_pdf_close(document);
    qw_arena_destroy(arena);
    return ok ? 0 : 1;
}

/* One-page PDF whose content stream is the ASCII85 text `data`. */
static int build_ascii85_pdf(unsigned char *pdf, size_t capacity,
                             const char *data, size_t *out_size) {
    size_t offsets[5];
    size_t position = 0u;
    size_t data_size = strlen(data);
    size_t i;
    size_t xref;
    int written;

#define A85_APPEND(...)                                                       \
    do {                                                                      \
        written = snprintf((char *)pdf + position, capacity - position,       \
                           __VA_ARGS__);                                      \
        if (written < 0 || (size_t)written >= capacity - position) return 0;  \
        position += (size_t)written;                                          \
    } while (0)
    A85_APPEND("%s", "%PDF-1.7\n");
    offsets[1] = position;
    A85_APPEND("%s",
               "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
    offsets[2] = position;
    A85_APPEND("%s", "2 0 obj\n<< /Type /Pages /Count 1 /Kids [3 0 R] >>\n"
                     "endobj\n");
    offsets[3] = position;
    A85_APPEND("%s", "3 0 obj\n<< /Type /Page /Parent 2 0 R "
                     "/MediaBox [0 0 100 100] /Contents 4 0 R >>\nendobj\n");
    offsets[4] = position;
    A85_APPEND("4 0 obj\n<< /Filter /ASCII85Decode /Length %zu >>\nstream\n",
               data_size);
    A85_APPEND("%s", data);
    A85_APPEND("%s", "\nendstream\nendobj\n");
    xref = position;
    A85_APPEND("%s", "xref\n0 5\n0000000000 65535 f \n");
    for (i = 1u; i <= 4u; ++i) {
        A85_APPEND("%010zu 00000 n \n", offsets[i]);
    }
    A85_APPEND("trailer\n<< /Size 5 /Root 1 0 R >>\nstartxref\n%zu\n%s", xref,
               "%%EOF\n");
#undef A85_APPEND
    *out_size = position;
    return 1;
}

/*
 * ASCII85 group validation: a 5-character group whose base-85 value exceeds
 * UINT32_MAX ("uuuuu" = 85^5-1 = 4437053124) used to wrap the uint32_t
 * multiply and emit four wrong bytes; a 4-character tail padded with 'u'
 * could overflow the same way; a single trailing character was dropped
 * silently. All three malformed streams are now QW_STATUS_ERR_FORMAT (page
 * content decoding happens during qw_pdf_open_ex, so the error may surface
 * as a failed open; a later explicit qw_pdf_stream_decode reports it too).
 * A valid two-group encoding of "hello" must still decode.
 */
static int check_ascii85_group_validation(void) {
    static const struct {
        const char *data;
        int expected;
        size_t length;
        const char *text;
        const char *label;
    } cases[] = {
        {"BOu!rDZ~>", QW_STATUS_OK, 5u, "hello",
         "valid ASCII85 groups decode hello"},
        {"uuuuu~>", QW_STATUS_ERR_FORMAT, 0u, NULL,
         "five-character group above UINT32_MAX is rejected"},
        {"uuuu~>", QW_STATUS_ERR_FORMAT, 0u, NULL,
         "four-character tail padded above UINT32_MAX is rejected"},
        {"BOu!rD~>", QW_STATUS_ERR_FORMAT, 0u, NULL,
         "single-character trailing group is rejected"},
    };
    unsigned char pdf[1024];
    size_t case_index;
    for (case_index = 0u; case_index < sizeof(cases) / sizeof(cases[0]);
         ++case_index) {
        size_t size = 0u;
        QwSource source;
        QwArena *arena;
        QwPdfDocument *document = NULL;
        QwError error;
        int open_status;
        int ok = 0;
        if (!build_ascii85_pdf(pdf, sizeof(pdf), cases[case_index].data,
                               &size)) {
            return fail("ascii85-groups", "test PDF buffer too small");
        }
        arena = qw_arena_create(65536);
        if (arena == NULL) return fail("ascii85-groups", "arena allocation");
        if (qw_source_memory(pdf, size, &source) != QW_STATUS_OK) {
            qw_arena_destroy(arena);
            return fail("ascii85-groups", "source");
        }
        qw_error_clear(&error);
        open_status = qw_pdf_open_ex(&source, NULL, 0, NULL, 0, arena,
                                     &document, NULL);
        if (open_status != QW_STATUS_OK) {
            ok = open_status == cases[case_index].expected;
        } else if (document != NULL) {
            QwPdfObj ref;
            QwPdfObj *stream;
            QwBuffer decoded;
            int status;
            memset(&ref, 0, sizeof(ref));
            ref.kind = QW_PDF_REF;
            ref.value.ref.number = 4;
            stream = qw_pdf_resolve(document, &ref);
            qw_buffer_init(&decoded);
            qw_error_clear(&error);
            status = stream != NULL && stream->kind == QW_PDF_STREAM
                         ? qw_pdf_stream_decode(document, stream, &decoded,
                                                &error)
                         : QW_STATUS_ERR_FORMAT;
            ok = status == cases[case_index].expected &&
                 (cases[case_index].expected != QW_STATUS_OK ||
                  (decoded.size == cases[case_index].length &&
                   decoded.data != NULL &&
                   memcmp(decoded.data, cases[case_index].text,
                          cases[case_index].length) == 0));
            if (!ok) {
                fprintf(stderr,
                        "pdf_filter_test: ascii85 %s: status=%d size=%zu\n",
                        cases[case_index].label, status, decoded.size);
            }
            qw_buffer_free(&decoded);
            qw_pdf_close(document);
        }
        if (open_status != QW_STATUS_OK && !ok) {
            fprintf(stderr, "pdf_filter_test: ascii85 %s: open status=%d\n",
                    cases[case_index].label, open_status);
        }
        qw_source_close(&source);
        qw_arena_destroy(arena);
        if (!ok) {
            return fail("ascii85-groups", cases[case_index].label);
        }
    }
    return 0;
}

static int expect_text(const char *path, const char *needle) {
    char text[TEXT_CAPACITY];
    if (!read_fixed_text(path, text, sizeof(text))) {
        return fail(path, "read failed");
    }
    if (strstr(text, needle) == NULL) {
        return fail(path, "stream filter content was not decoded");
    }
    return 0;
}

int main(void) {
    QwError error;

    qw_error_clear(&error);
    if (quirewise_pdf_register(&error) != QW_STATUS_OK) {
        fprintf(stderr, "pdf_filter_test: registration failed\n");
        return 1;
    }
    if (expect_text(QW_PDF_FILTER_LZW, "w0199") != 0) {
        return 1;
    }
    if (expect_text(QW_PDF_FILTER_LZW_EARLY_ZERO, "w0199") != 0) {
        return 1;
    }
    if (expect_text(QW_PDF_FILTER_RUNLENGTH, "RunLength works") != 0) {
        return 1;
    }
    if (expect_text(QW_PDF_FILTER_CHAIN, "Chain works") != 0) {
        return 1;
    }
    if (check_png_predictor_row_bound() != 0) {
        return 1;
    }
    if (check_ascii85_group_validation() != 0) {
        return 1;
    }
    puts("pdf_filter_test: ok");
    return 0;
}
