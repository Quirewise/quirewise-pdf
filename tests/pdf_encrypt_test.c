#include <stdio.h>
#include <string.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/internal/pdf_internal.h"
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
#ifndef QW_PDF_ENCRYPT_UNENCRYPTED
#  define QW_PDF_ENCRYPT_UNENCRYPTED "minimal.pdf"
#endif
#ifndef QW_PDF_PERMISSIONS_ALLOWED
#  define QW_PDF_PERMISSIONS_ALLOWED "permissions-print-allowed.pdf"
#endif
#ifndef QW_PDF_PERMISSIONS_EMPTY_USER
#  define QW_PDF_PERMISSIONS_EMPTY_USER "permissions-empty-user.pdf"
#endif
#ifndef QW_PDF_PERMISSIONS_DENIED
#  define QW_PDF_PERMISSIONS_DENIED "permissions-print-denied.pdf"
#endif
#ifndef QW_PDF_PERMISSIONS_REDUCED
#  define QW_PDF_PERMISSIONS_REDUCED "permissions-print-reduced.pdf"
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

static int open_internal(const char *path, const char *password,
                         int allow_locked, QwArena **out_arena,
                         QwPdfDocument **out_document) {
    QwArena *arena = qw_arena_create(4096);
    QwSource source;
    QwError error;
    QwStatus status;

    if (arena == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    qw_error_clear(&error);
    status = qw_source_file(path, &source, &error);
    if (status != QW_STATUS_OK) {
        qw_arena_destroy(arena);
        return status;
    }
    status = qw_pdf_open_ex(&source, NULL, 0, password, allow_locked, arena,
                            out_document, NULL);
    qw_source_close(&source);
    if (status != QW_STATUS_OK) {
        qw_arena_destroy(arena);
        return status;
    }
    *out_arena = arena;
    return status;
}

static int check_security(const char *label, const char *path,
                          const char *password, int allow_locked,
                          int expected_encrypted, int expected_ready,
                          QwPdfCryptSession expected_session,
                          QwPdfPrintPermission expected_permission) {
    QwArena *arena = NULL;
    QwPdfDocument *document = NULL;
    int status = open_internal(path, password, allow_locked, &arena,
                               &document);

    if (status != QW_STATUS_OK || document == NULL) {
        fprintf(stderr, "pdf_encrypt_test: %s: open failed (%d)\n", label,
                (int)status);
        return 1;
    }
    if (qw_pdf_is_encrypted(document) != expected_encrypted ||
        qw_pdf_crypt_ready(document) != expected_ready ||
        qw_pdf_crypt_session(document) != expected_session ||
        qw_pdf_crypt_print_permission(document) != expected_permission) {
        fprintf(stderr,
                "pdf_encrypt_test: %s: encrypted=%d ready=%d session=%d "
                "print=%d (expected %d/%d/%d/%d)\n",
                label, qw_pdf_is_encrypted(document),
                qw_pdf_crypt_ready(document),
                (int)qw_pdf_crypt_session(document),
                (int)qw_pdf_crypt_print_permission(document),
                expected_encrypted, expected_ready,
                (int)expected_session, (int)expected_permission);
        qw_pdf_close(document);
        qw_arena_destroy(arena);
        return 1;
    }
    qw_pdf_close(document);
    qw_arena_destroy(arena);
    return 0;
}

int main(void) {
    QwError error;
    QwDocument *document = NULL;
    int status;
    int failures = 0;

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

    /* U01: the PDF layer owns the session identity and effective print
     * permission.  These assertions cover the encryption fact, the locked
     * session, empty passwords, user vs owner and the four permission states. */
    failures += check_security("unencrypted", QW_PDF_ENCRYPT_UNENCRYPTED,
                               NULL, 0, 0, 0, QW_PDF_CRYPT_SESSION_NONE,
                               QW_PDF_PRINT_PERMISSION_ALLOWED);
    failures += check_security("empty user password (NULL)",
                               QW_PDF_PERMISSIONS_EMPTY_USER, NULL, 0, 1, 1,
                               QW_PDF_CRYPT_SESSION_USER,
                               QW_PDF_PRINT_PERMISSION_ALLOWED);
    failures += check_security("empty user password (empty string)",
                               QW_PDF_PERMISSIONS_EMPTY_USER, "", 0, 1, 1,
                               QW_PDF_CRYPT_SESSION_USER,
                               QW_PDF_PRINT_PERMISSION_ALLOWED);
    failures += check_security("user password", QW_PDF_PERMISSIONS_ALLOWED,
                               "user", 0, 1, 1, QW_PDF_CRYPT_SESSION_USER,
                               QW_PDF_PRINT_PERMISSION_ALLOWED);
    failures += check_security("owner password", QW_PDF_PERMISSIONS_ALLOWED,
                               "owner", 0, 1, 1, QW_PDF_CRYPT_SESSION_OWNER,
                               QW_PDF_PRINT_PERMISSION_ALLOWED);
    failures += check_security("locked before unlock",
                               QW_PDF_PERMISSIONS_DENIED, NULL, 1, 1, 0,
                               QW_PDF_CRYPT_SESSION_NONE,
                               QW_PDF_PRINT_PERMISSION_UNKNOWN);
    failures += check_security("wrong password stays locked",
                               QW_PDF_PERMISSIONS_DENIED, "wrong", 1, 1, 0,
                               QW_PDF_CRYPT_SESSION_NONE,
                               QW_PDF_PRINT_PERMISSION_UNKNOWN);
    failures += check_security("empty password is not an owner password",
                               QW_PDF_PERMISSIONS_ALLOWED, "", 1, 1, 0,
                               QW_PDF_CRYPT_SESSION_NONE,
                               QW_PDF_PRINT_PERMISSION_UNKNOWN);
    failures += check_security("print denied as user",
                               QW_PDF_PERMISSIONS_DENIED, "user", 0, 1, 1,
                               QW_PDF_CRYPT_SESSION_USER,
                               QW_PDF_PRINT_PERMISSION_DENIED);
    failures += check_security("print denied as owner",
                               QW_PDF_PERMISSIONS_DENIED, "owner", 0, 1, 1,
                               QW_PDF_CRYPT_SESSION_OWNER,
                               QW_PDF_PRINT_PERMISSION_ALLOWED);
    failures += check_security("print restricted to reduced quality",
                               QW_PDF_PERMISSIONS_REDUCED, "user", 0, 1, 1,
                               QW_PDF_CRYPT_SESSION_USER,
                               QW_PDF_PRINT_PERMISSION_REDUCED_QUALITY);
    failures += check_security("owner bypasses reduced quality",
                               QW_PDF_PERMISSIONS_REDUCED, "owner", 0, 1, 1,
                               QW_PDF_CRYPT_SESSION_OWNER,
                               QW_PDF_PRINT_PERMISSION_ALLOWED);
    failures += check_security("RC4 user retains encryption fact",
                               QW_PDF_ENCRYPT_RC4, "secret", 0, 1, 1,
                               QW_PDF_CRYPT_SESSION_USER,
                               QW_PDF_PRINT_PERMISSION_ALLOWED);
    failures += check_security("AES-128 owner",
                               QW_PDF_ENCRYPT_AES128, "owner", 0, 1, 1,
                               QW_PDF_CRYPT_SESSION_OWNER,
                               QW_PDF_PRINT_PERMISSION_ALLOWED);
    failures += check_security("AES-256 user",
                               QW_PDF_ENCRYPT_AES256, "secret", 0, 1, 1,
                               QW_PDF_CRYPT_SESSION_USER,
                               QW_PDF_PRINT_PERMISSION_ALLOWED);
    failures += check_security("AES-256 owner",
                               QW_PDF_ENCRYPT_AES256, "owner", 0, 1, 1,
                               QW_PDF_CRYPT_SESSION_OWNER,
                               QW_PDF_PRINT_PERMISSION_ALLOWED);
    failures += check_security("AES-256 R5 user",
                               QW_PDF_ENCRYPT_AES256_R5, "secret", 0, 1, 1,
                               QW_PDF_CRYPT_SESSION_USER,
                               QW_PDF_PRINT_PERMISSION_ALLOWED);
    failures += check_security("AES-256 empty password stays locked",
                               QW_PDF_ENCRYPT_AES256, "", 1, 1, 0,
                               QW_PDF_CRYPT_SESSION_NONE,
                               QW_PDF_PRINT_PERMISSION_UNKNOWN);
    if (failures != 0) {
        return fail("permission matrix failed");
    }
    puts("pdf_encrypt_test: ok");
    return 0;
}
