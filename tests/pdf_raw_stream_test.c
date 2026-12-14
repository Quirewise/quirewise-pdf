#include <stdio.h>
#include <string.h>

#include "quirewise/pdf/internal/pdf_internal.h"

static int check_stream(const char *path, const char *password) {
    QwArena *arena = qw_arena_create(4096);
    QwPdfDocument *doc = NULL;
    QwSource source;
    QwError error;
    const QwPdfPage *page;
    QwPdfObj *stream;
    const uint8_t *raw;
    size_t size, warm;
    int ok = 0;

    qw_error_clear(&error);
    if (!arena || qw_source_file(path, &source, &error) != QW_STATUS_OK) {
        goto done;
    }
    int status = qw_pdf_open(&source, NULL, 0, password, arena, &doc, NULL);
    qw_source_close(&source);
    if (status != QW_STATUS_OK || !(page = qw_pdf_page(doc, 0))) {
        goto done;
    }
    if (!password) {
        QwPdfObj *images = qw_pdf_dict_get(doc, page->resources, "XObject");
        stream = qw_pdf_dict_get(doc, images, "Im0");
    } else {
        stream = qw_pdf_dict_get(doc, page->dict, "Contents");
    }
    raw = qw_pdf_stream_raw(doc, stream, &size);
    if (!raw || !size) {
        goto done;
    }
    if (!password) {
        /* The JPEG has an indirect /Length and lives in the input snapshot. */
        if (raw != doc->data + stream->stream_offset || size < 2 ||
            raw[0] != 0xff || raw[1] != 0xd8) {
            goto done;
        }
    } else {
        /* The decrypted bytes must still be Flate-compressed, even when
         * opening the page has already populated the decoded stream cache. */
        QwBuffer decoded;
        qw_buffer_init(&decoded);
        status = qw_pdf_stream_decode_buffer(doc, stream, raw, size, &decoded,
                                             &error);
        int matches = status == QW_STATUS_OK && decoded.size > 0 &&
                      decoded.size <= page->content.size &&
                      memcmp(decoded.data, page->content.data, decoded.size) == 0;
        qw_buffer_free(&decoded);
        if (!matches) {
            goto done;
        }
    }
    warm = qw_arena_bytes(arena);
    for (int i = 0; i < 100; ++i) {
        size_t next_size;
        if (qw_pdf_stream_raw(doc, stream, &next_size) != raw ||
            next_size != size || qw_arena_bytes(arena) != warm) {
            goto done;
        }
    }
    ok = 1;
done:
    qw_pdf_close(doc);
    qw_arena_destroy(arena);
    if (!ok) {
        fprintf(stderr, "Raw stream reuse failed for %s\n", path);
    }
    return !ok;
}

int main(void) {
    int failures = check_stream(QW_PDF_FIXTURE_DIR "/image-jpeg.pdf", NULL);
    failures += check_stream(QW_PDF_FIXTURE_DIR "/encrypted-rc4.pdf", "secret");
    failures += check_stream(QW_PDF_FIXTURE_DIR "/encrypted-aes128.pdf", "secret");
    failures += check_stream(QW_PDF_FIXTURE_DIR "/encrypted-aes256.pdf", "secret");
    return failures != 0;
}
