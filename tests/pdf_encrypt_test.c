#include <stdio.h>
#include <string.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf.h"

#ifndef QW_PDF_ENCRYPT_RC4
#  define QW_PDF_ENCRYPT_RC4 "encrypted-rc4.pdf"
#endif
#ifndef QW_PDF_ENCRYPT_AES128
#  define QW_PDF_ENCRYPT_AES128 "encrypted-aes128.pdf"
#endif
#ifndef QW_PDF_ENCRYPT_AES256
#  define QW_PDF_ENCRYPT_AES256 "encrypted-aes256.pdf"
#endif
#ifndef QW_PDF_ENCRYPT_AES256_R5
#  define QW_PDF_ENCRYPT_AES256_R5 "encrypted-aes256-r5.pdf"
#endif

static int fail(const char *message) {
    fprintf(stderr, "pdf_encrypt_test: %s\n", message);
    return 1;
}

static int read_with_password(const char *path, const char *password,
                              QwDocument **out_document) {
    QwReadOptions options;
    QwSource source;
    QwError error;
    int status;
    qw_read_options_init(&options);
    options.format_hint = "pdf";
    options.password = password;
    status = qw_source_file(path, &source, &error);
    if (status != QW_STATUS_OK) {
        return status;
    }
    status = qw_read(&source, &options, out_document, NULL);
    qw_source_close(&source);
    return status;
}

int main(void) {
    QwError error;
    QwDocument *document = NULL;
    int status;

    qw_error_clear(&error);
    if (quirewise_pdf_register(&error) != QW_STATUS_OK) {
        return fail("registration failed");
    }

    status = read_with_password(QW_PDF_ENCRYPT_RC4, "secret", &document);
    if (status != QW_STATUS_OK || document == NULL ||
        qw_document_fixed(document) == NULL ||
        qw_document_fixed(document)->page_count != 1u) {
        qw_document_free(document);
        return fail("RC4-128 decryption failed");
    }
    qw_document_free(document);
    document = NULL;

    status = read_with_password(QW_PDF_ENCRYPT_AES128, "secret", &document);
    if (status != QW_STATUS_OK || document == NULL ||
        qw_document_fixed(document) == NULL ||
        qw_document_fixed(document)->page_count != 1u) {
        qw_document_free(document);
        return fail("AES-128 decryption failed");
    }
    qw_document_free(document);
    document = NULL;

    status = read_with_password(QW_PDF_ENCRYPT_RC4, NULL, &document);
    if (status != QW_STATUS_ERR_SECURITY) {
        qw_document_free(document);
        return fail("missing RC4 password was not rejected");
    }
    qw_document_free(document);
    document = NULL;

    status = read_with_password(QW_PDF_ENCRYPT_RC4, "wrong", &document);
    if (status != QW_STATUS_ERR_SECURITY) {
        qw_document_free(document);
        return fail("wrong RC4 password was not rejected");
    }
    qw_document_free(document);
    document = NULL;

    status = read_with_password(QW_PDF_ENCRYPT_AES256, "secret", &document);
    if (status != QW_STATUS_OK || document == NULL ||
        qw_document_fixed(document) == NULL ||
        qw_document_fixed(document)->page_count != 1u) {
        qw_document_free(document);
        return fail("AES-256 decryption failed");
    }
    qw_document_free(document);
    document = NULL;

    status = read_with_password(QW_PDF_ENCRYPT_AES256, NULL, &document);
    if (status != QW_STATUS_ERR_SECURITY) {
        qw_document_free(document);
        return fail("missing AES-256 password was not rejected");
    }
    qw_document_free(document);
    document = NULL;

    status = read_with_password(QW_PDF_ENCRYPT_AES256, "owner", &document);
    if (status != QW_STATUS_OK || document == NULL ||
        qw_document_fixed(document) == NULL ||
        qw_document_fixed(document)->page_count != 1u) {
        qw_document_free(document);
        return fail("AES-256 owner password decryption failed");
    }
    qw_document_free(document);
    document = NULL;

    status = read_with_password(QW_PDF_ENCRYPT_AES128, "owner", &document);
    if (status != QW_STATUS_OK || document == NULL) {
        qw_document_free(document);
        return fail("AES-128 owner password decryption failed");
    }
    qw_document_free(document);
    document = NULL;

    status = read_with_password(QW_PDF_ENCRYPT_AES256_R5, "secret", &document);
    if (status != QW_STATUS_OK || document == NULL ||
        qw_document_fixed(document) == NULL ||
        qw_document_fixed(document)->page_count != 1u) {
        qw_document_free(document);
        return fail("AES-256 R5 decryption failed");
    }
    qw_document_free(document);
    puts("pdf_encrypt_test: ok");
    return 0;
}
