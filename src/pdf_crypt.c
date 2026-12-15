/*
 * Standard Security Handler support for the v0.4 PDF reader.
 *
 * Supports RC4 (V1/V2, R2/R3), AES-128 (V4/AESV2, R4) and AES-256
 * (V5/R5/R6, including the R6 hash) with a user or owner password.
 */

#include <stdlib.h>
#include <string.h>

#include "quirewise/crypto/crypto.h"

#include "quirewise/pdf/internal/pdf_internal.h"

static int qw_pdf_crypt_r6_hash(const uint8_t *password, size_t password_size,
                                const uint8_t salt[8], const uint8_t *udata,
                                size_t udata_size, int revision,
                                uint8_t out[32]);
static int qw_pdf_crypt_aes256_cbc_raw(const uint8_t key[32],
                                       const uint8_t iv[16], uint8_t *data,
                                       size_t size);
static int qw_pdf_crypt_aes256_objects(const uint8_t key[32], uint8_t *data,
                                       size_t *size);

static const uint8_t qw_pdf_crypt_padding[32] = {
    0x28, 0xBF, 0x4E, 0x5E, 0x4E, 0x75, 0x8A, 0x41, 0x64, 0x00, 0x4E,
    0x56, 0xFF, 0xFA, 0x01, 0x08, 0x2E, 0x2E, 0x00, 0xB6, 0xD0, 0x68,
    0x3E, 0x80, 0x2F, 0x0C, 0xA9, 0xFE, 0x64, 0x53, 0x69, 0x7A};

/*
 * Reads /P before authentication.  The permission bits are plaintext in the
 * encryption dictionary; they take part in the key derivation for R2-R4 too,
 * so the value must be available even when the password is rejected.
 */
static void qw_pdf_crypt_read_permissions(QwPdfDocument *document,
                                          QwPdfObj *encrypt) {
    QwPdfObj *value =
        qw_pdf_resolve(document, qw_pdf_dict_get(document, encrypt, "P"));
    if (value != NULL &&
        (value->kind == QW_PDF_INT || value->kind == QW_PDF_REAL)) {
        document->crypt.permissions =
            (int32_t)qw_pdf_obj_int(document, value, 0);
    } else {
        document->crypt.permissions = 0;
    }
    /* /P is specified as an integer.  A missing or non-integer value leaves
     * the effective permission unknown instead of inventing a denial. */
    document->crypt.permissions_present =
        value != NULL && value->kind == QW_PDF_INT;
}

static QwPdfPrintPermission
qw_pdf_crypt_effective_print_permission(const QwPdfCrypt *crypt) {
    uint32_t permissions;

    if (crypt == NULL || crypt->session == QW_PDF_CRYPT_SESSION_NONE) {
        return QW_PDF_PRINT_PERMISSION_UNKNOWN;
    }
    /* The owner password grants every permission, independent of /P. */
    if (crypt->session == QW_PDF_CRYPT_SESSION_OWNER) {
        return QW_PDF_PRINT_PERMISSION_ALLOWED;
    }
    if (!crypt->permissions_present) {
        return QW_PDF_PRINT_PERMISSION_UNKNOWN;
    }
    permissions = (uint32_t)crypt->permissions;
    /* Bit 3 (value 4): ordinary printing. */
    if ((permissions & 4u) == 0u) {
        return QW_PDF_PRINT_PERMISSION_DENIED;
    }
    /* R2 has no high-quality print bit; printing is either allowed or not. */
    if (crypt->revision == 2) {
        return QW_PDF_PRINT_PERMISSION_ALLOWED;
    }
    if (crypt->revision >= 3 && crypt->revision <= 6) {
        /* Bit 12 (value 2048): when clear, printing is limited to a
         * low-quality representation (for example 150 dpi). */
        return (permissions & 2048u) != 0u
                   ? QW_PDF_PRINT_PERMISSION_ALLOWED
                   : QW_PDF_PRINT_PERMISSION_REDUCED_QUALITY;
    }
    return QW_PDF_PRINT_PERMISSION_UNKNOWN;
}

static const QwPdfString *qw_pdf_crypt_string(QwPdfDocument *document,
                                              QwPdfObj *object) {
    object = qw_pdf_resolve(document, object);
    if (object == NULL || object->kind != QW_PDF_STRING) {
        return NULL;
    }
    return &object->value.string;
}

static int qw_pdf_crypt_contains_name(QwPdfDocument *document,
                                      QwPdfObj *object, const char *name,
                                      int depth) {
    size_t i;
    object = qw_pdf_resolve(document, object);
    if (object == NULL || depth > 32) {
        return 0;
    }
    if (object->kind == QW_PDF_NAME) {
        return strcmp(object->value.name, name) == 0;
    }
    if (object->kind == QW_PDF_ARRAY) {
        for (i = 0; i < object->value.array.count; i++) {
            if (qw_pdf_crypt_contains_name(document,
                                           object->value.array.items[i], name,
                                           depth + 1)) {
                return 1;
            }
        }
    } else if (object->kind == QW_PDF_DICT) {
        for (i = 0; i < object->value.dict.count; i++) {
            if (qw_pdf_crypt_contains_name(document,
                                           object->value.dict.entries[i].value,
                                           name, depth + 1)) {
                return 1;
            }
        }
    } else if (object->kind == QW_PDF_STREAM) {
        for (i = 0; i < object->stream_dict.count; i++) {
            if (qw_pdf_crypt_contains_name(
                    document, object->stream_dict.entries[i].value, name,
                    depth + 1)) {
                return 1;
            }
        }
    }
    return 0;
}

static void qw_pdf_crypt_rc4(const uint8_t *key, size_t key_size,
                             uint8_t *data, size_t size) {
    uint8_t s[256];
    unsigned i;
    unsigned j = 0;
    for (i = 0; i < 256; i++) {
        s[i] = (uint8_t)i;
    }
    for (i = 0; i < 256; i++) {
        uint8_t temp;
        j = (j + s[i] + key[i % key_size]) & 0xFFu;
        temp = s[i];
        s[i] = s[j];
        s[j] = temp;
    }
    i = 0;
    j = 0;
    while (size-- > 0) {
        uint8_t temp;
        i = (i + 1u) & 0xFFu;
        j = (j + s[i]) & 0xFFu;
        temp = s[i];
        s[i] = s[j];
        s[j] = temp;
        *data++ ^= s[(s[i] + s[j]) & 0xFFu];
    }
}

static int qw_pdf_crypt_md5(const uint8_t *data, size_t size, uint8_t out[16]) {
    return qwcrypto_md5_digest(data, size, out) == QW_STATUS_OK;
}

static void qw_pdf_crypt_pad_password(const char *password, uint8_t out[32]) {
    size_t size = password != NULL ? strlen(password) : 0u;
    size_t copy = size > 32u ? 32u : size;
    memset(out, 0, 32u);
    if (copy > 0u) {
        memcpy(out, password, copy);
    }
    if (copy < 32u) {
        memcpy(out + copy, qw_pdf_crypt_padding, 32u - copy);
    }
}

static int qw_pdf_crypt_derive_key(QwPdfDocument *document,
                                   const uint8_t padded[32], uint8_t key[16]) {
    uint8_t input[32u + 32u + 4u + 32u + 4u];
    uint8_t digest[16];
    size_t used = 0u;
    size_t key_size = (size_t)document->crypt.key_size;
    unsigned i;

    memcpy(input + used, padded, 32u);
    used += 32u;
    memcpy(input + used, document->crypt.o, document->crypt.o_size);
    used += document->crypt.o_size;
    input[used++] = (uint8_t)((uint32_t)document->crypt.permissions & 0xFFu);
    input[used++] =
        (uint8_t)(((uint32_t)document->crypt.permissions >> 8) & 0xFFu);
    input[used++] =
        (uint8_t)(((uint32_t)document->crypt.permissions >> 16) & 0xFFu);
    input[used++] =
        (uint8_t)(((uint32_t)document->crypt.permissions >> 24) & 0xFFu);
    memcpy(input + used, document->crypt.id0, document->crypt.id0_size);
    used += document->crypt.id0_size;
    if (document->crypt.revision >= 4 && !document->crypt.encrypt_metadata) {
        input[used++] = 0xFFu;
        input[used++] = 0xFFu;
        input[used++] = 0xFFu;
        input[used++] = 0xFFu;
    }
    if (!qw_pdf_crypt_md5(input, used, digest)) {
        return 0;
    }
    if (document->crypt.revision >= 3) {
        for (i = 0; i < 50u; i++) {
            if (!qw_pdf_crypt_md5(digest, key_size, digest)) {
                return 0;
            }
        }
    }
    memcpy(key, digest, key_size);
    return 1;
}

static int qw_pdf_crypt_check_user(QwPdfDocument *document, const uint8_t *key) {
    uint8_t check[32];
    if (document->crypt.revision == 2) {
        if (document->crypt.u_size < 32u) {
            return 0;
        }
        memcpy(check, qw_pdf_crypt_padding, 32u);
        qw_pdf_crypt_rc4(key, (size_t)document->crypt.key_size, check, 32u);
        return memcmp(check, document->crypt.u, 32u) == 0;
    }
    {
        uint8_t input[64];
        size_t size = 32u;
        memcpy(input, qw_pdf_crypt_padding, 32u);
        if (document->crypt.id0_size > 0u) {
            memcpy(input + size, document->crypt.id0,
                   document->crypt.id0_size);
            size += document->crypt.id0_size;
        }
        if (!qw_pdf_crypt_md5(input, size, check)) {
            return 0;
        }
    }
    qw_pdf_crypt_rc4(key, (size_t)document->crypt.key_size, check, 16u);
    for (unsigned i = 1; i <= 19; i++) {
        uint8_t iter_key[16];
        size_t j;
        memset(iter_key, 0, sizeof(iter_key));
        for (j = 0; j < (size_t)document->crypt.key_size; j++) {
            iter_key[j] = (uint8_t)(key[j] ^ (uint8_t)i);
        }
        qw_pdf_crypt_rc4(iter_key, (size_t)document->crypt.key_size, check,
                         16u);
    }
    if (document->crypt.u_size < 16u) {
        return 0;
    }
    return memcmp(check, document->crypt.u, 16u) == 0;
}

static int qw_pdf_crypt_owner_to_user(QwPdfDocument *document,
                                      const char *owner_password,
                                      uint8_t padded_user[32]) {
    uint8_t padded_owner[32];
    uint8_t digest[16];
    uint8_t key[16];
    size_t key_size = (size_t)document->crypt.key_size;
    unsigned i;
    if (document->crypt.o_size < 32u) {
        return 0;
    }
    qw_pdf_crypt_pad_password(owner_password, padded_owner);
    if (!qw_pdf_crypt_md5(padded_owner, 32u, digest)) {
        return 0;
    }
    if (document->crypt.revision >= 3) {
        for (i = 0; i < 50u; i++) {
            if (!qw_pdf_crypt_md5(digest, key_size, digest)) {
                return 0;
            }
        }
    }
    memcpy(key, digest, key_size);
    memcpy(padded_user, document->crypt.o, 32u);
    qw_pdf_crypt_rc4(key, key_size, padded_user, 32u);
    if (document->crypt.revision >= 3) {
        for (i = 1; i <= 19; i++) {
            uint8_t iter_key[16];
            size_t j;
            for (j = 0; j < key_size; j++) {
                iter_key[j] = (uint8_t)(key[j] ^ (uint8_t)i);
            }
            qw_pdf_crypt_rc4(iter_key, key_size, padded_user, 32u);
        }
    }
    return 1;
}

int qw_pdf_crypt_setup(QwPdfDocument *document, QwPdfObj *encrypt,
                       QwPdfObj *trailer, const char *password,
                       QwError *error, QwReport *report) {
    const QwPdfString *o;
    const QwPdfString *u;
    const QwPdfString *id0;
    QwPdfObj *id_array;
    int version;
    int revision;
    int length_bits;
    uint8_t key[16];
    uint8_t user_padded[32];

    memset(&document->crypt, 0, sizeof(document->crypt));
    document->crypt.encrypt_metadata = 1;
    if (encrypt == NULL || encrypt->kind != QW_PDF_DICT) {
        qw_error_set(error, QW_STATUS_ERR_FORMAT, "pdf/encrypt_dict",
                     "the encryption dictionary is missing");
        return QW_STATUS_ERR_FORMAT;
    }
    qw_pdf_crypt_read_permissions(document, encrypt);
    if (!qw_pdf_crypt_contains_name(document, encrypt, "Standard", 0)) {
        qw_error_set(error, QW_STATUS_ERR_UNSUPPORTED, "pdf/encrypt_filter",
                     "only the Standard security handler is supported");
        return QW_STATUS_ERR_UNSUPPORTED;
    }
    version = (int)qw_pdf_obj_int(document,
                                  qw_pdf_dict_get(document, encrypt, "V"), 0);
    revision = (int)qw_pdf_obj_int(document,
                                   qw_pdf_dict_get(document, encrypt, "R"), 0);
    length_bits = (int)qw_pdf_obj_int(
        document, qw_pdf_dict_get(document, encrypt, "Length"), 40);
    document->crypt.version = version;
    document->crypt.revision = revision;
    document->crypt.encrypt_object = encrypt->object_number;
    document->crypt.encrypt_generation = encrypt->generation;
    if (version == 5 || revision >= 5) {
        const QwPdfString *owner = qw_pdf_crypt_string(
            document, qw_pdf_dict_get(document, encrypt, "O"));
        const QwPdfString *user = qw_pdf_crypt_string(
            document, qw_pdf_dict_get(document, encrypt, "U"));
        const QwPdfString *ue_value = qw_pdf_crypt_string(
            document, qw_pdf_dict_get(document, encrypt, "UE"));
        const QwPdfString *oe_value = qw_pdf_crypt_string(
            document, qw_pdf_dict_get(document, encrypt, "OE"));
        uint8_t check[32];
        uint8_t intermediate[32];
        uint8_t file_key[32];
        uint8_t zero_iv[16];
        const char *pw = password != NULL ? password : "";
        size_t pw_size = strlen(pw);
        if (revision != 5 && revision != 6) {
            document->crypt.unsupported = 1;
            qw_error_set(error, QW_STATUS_ERR_UNSUPPORTED,
                         "pdf/encrypt_revision",
                         "unsupported AES-256 encryption revision");
            return QW_STATUS_ERR_UNSUPPORTED;
        }
        if (owner == NULL || user == NULL || ue_value == NULL ||
            oe_value == NULL || owner->size < 48u || user->size < 48u ||
            ue_value->size < 32u || oe_value->size < 32u) {
            qw_error_set(error, QW_STATUS_ERR_FORMAT, "pdf/encrypt_dict",
                         "the AES-256 encryption dictionary is incomplete");
            return QW_STATUS_ERR_FORMAT;
        }
        document->crypt.version = version;
        document->crypt.revision = revision;
        document->crypt.aes = 1;
        document->crypt.aes256 = 1;
        document->crypt.key_size = 32;
        document->crypt.encrypt_object = encrypt->object_number;
        document->crypt.encrypt_generation = encrypt->generation;
        memset(zero_iv, 0, sizeof(zero_iv));
        if (qw_pdf_crypt_r6_hash((const uint8_t *)pw, pw_size,
                                 user->data + 32u, NULL, 0u, revision,
                                 check) &&
            memcmp(check, user->data, 32u) == 0) {
            if (!qw_pdf_crypt_r6_hash((const uint8_t *)pw, pw_size,
                                      user->data + 40u, NULL, 0u, revision,
                                      intermediate)) {
                qw_error_set(error, QW_STATUS_ERR_SECURITY, "pdf/password",
                             "the AES-256 key salt could not be processed");
                return QW_STATUS_ERR_SECURITY;
            }
            memcpy(file_key, ue_value->data, 32u);
            document->crypt.session = QW_PDF_CRYPT_SESSION_USER;
        } else if (pw_size > 0u &&
                   qw_pdf_crypt_r6_hash((const uint8_t *)pw, pw_size,
                                        owner->data + 32u, user->data,
                                        user->size, revision, check) &&
                   memcmp(check, owner->data, 32u) == 0) {
            if (!qw_pdf_crypt_r6_hash((const uint8_t *)pw, pw_size,
                                      owner->data + 40u, user->data,
                                      user->size, revision, intermediate)) {
                qw_error_set(error, QW_STATUS_ERR_SECURITY, "pdf/password",
                             "the AES-256 owner key salt could not be processed");
                return QW_STATUS_ERR_SECURITY;
            }
            memcpy(file_key, oe_value->data, 32u);
            document->crypt.session = QW_PDF_CRYPT_SESSION_OWNER;
        } else {
            qw_error_set(error, QW_STATUS_ERR_SECURITY, "pdf/password",
                         "the PDF password is missing or incorrect");
            return QW_STATUS_ERR_SECURITY;
        }
        if (!qw_pdf_crypt_aes256_cbc_raw(intermediate, zero_iv, file_key,
                                         32u)) {
            qw_error_set(error, QW_STATUS_ERR_SECURITY, "pdf/password",
                         "the AES-256 file key could not be unwrapped");
            return QW_STATUS_ERR_SECURITY;
        }
        memcpy(document->crypt.key, file_key, 32u);
        document->crypt.active = 1;
        document->encrypted = 1;
        document->crypt.print_permission =
            qw_pdf_crypt_effective_print_permission(&document->crypt);
        if (report != NULL) {
            qw_report_add_warning(
                report, "pdf/encrypted",
                "decrypted an AES-256 encrypted PDF with the supplied password",
                NULL);
        }
        return QW_STATUS_OK;
    }
    if (version != 1 && version != 2 && version != 4) {
        document->crypt.unsupported = 1;
        qw_error_set(error, QW_STATUS_ERR_UNSUPPORTED, "pdf/encrypt_version",
                     "unsupported PDF encryption version");
        return QW_STATUS_ERR_UNSUPPORTED;
    }
    if (version == 4) {
        if (qw_pdf_crypt_contains_name(document, encrypt, "AESV3", 0)) {
            document->crypt.unsupported = 1;
            qw_error_set(error, QW_STATUS_ERR_FORMAT, "pdf/aes256",
                         "AESV3 requires encryption revision 5 or 6");
            return QW_STATUS_ERR_FORMAT;
        }
        /* V4 with /CFM /AESV2 is the common case. Treat V4 as AES unless it
         * explicitly says V2 (RC4); the nested /CF dictionary may not be fully
         * resolved yet at this point. */
        document->crypt.aes =
            !qw_pdf_crypt_contains_name(document, encrypt, "V2", 0);
    }
    o = qw_pdf_crypt_string(document,
                            qw_pdf_dict_get(document, encrypt, "O"));
    u = qw_pdf_crypt_string(document,
                            qw_pdf_dict_get(document, encrypt, "U"));
    if (o == NULL || u == NULL || o->size < 32u || u->size < 16u) {
        qw_error_set(error, QW_STATUS_ERR_FORMAT, "pdf/encrypt_dict",
                     "the encryption dictionary is incomplete");
        return QW_STATUS_ERR_FORMAT;
    }
    document->crypt.o_size = o->size > 32u ? 32u : o->size;
    document->crypt.u_size = u->size > 32u ? 32u : u->size;
    memcpy(document->crypt.o, o->data, document->crypt.o_size);
    memcpy(document->crypt.u, u->data, document->crypt.u_size);
    document->crypt.permissions =
        (int32_t)qw_pdf_obj_int(document,
                                qw_pdf_dict_get(document, encrypt, "P"), 0);
    {
        QwPdfObj *metadata =
            qw_pdf_dict_get(document, encrypt, "EncryptMetadata");
        if (metadata != NULL && metadata->kind == QW_PDF_BOOL) {
            document->crypt.encrypt_metadata = metadata->value.boolean;
        }
    }
    id_array = qw_pdf_dict_get(document, trailer, "ID");
    id0 = id_array != NULL && id_array->kind == QW_PDF_ARRAY
              ? qw_pdf_crypt_string(document,
                                    qw_pdf_array_get(document, id_array, 0))
              : NULL;
    if (id0 != NULL) {
        document->crypt.id0_size = id0->size > 32u ? 32u : id0->size;
        memcpy(document->crypt.id0, id0->data, document->crypt.id0_size);
    }
    if (revision == 2) {
        document->crypt.key_size = 5;
    } else {
        document->crypt.key_size = length_bits / 8;
        if (document->crypt.key_size < 5) {
            document->crypt.key_size = 5;
        }
        if (document->crypt.key_size > 16) {
            document->crypt.key_size = 16;
        }
    }
    qw_pdf_crypt_pad_password(password, user_padded);
    if (!qw_pdf_crypt_derive_key(document, user_padded, key) ||
        !qw_pdf_crypt_check_user(document, key)) {
        /* Try the password as an owner password and recover the user password. */
        if (password == NULL || password[0] == '\0' ||
            !qw_pdf_crypt_owner_to_user(document, password, user_padded) ||
            !qw_pdf_crypt_derive_key(document, user_padded, key) ||
            !qw_pdf_crypt_check_user(document, key)) {
            qw_error_set(error, QW_STATUS_ERR_SECURITY, "pdf/password",
                         "the PDF password is missing or incorrect");
            return QW_STATUS_ERR_SECURITY;
        }
        document->crypt.session = QW_PDF_CRYPT_SESSION_OWNER;
    } else {
        document->crypt.session = QW_PDF_CRYPT_SESSION_USER;
    }
    memcpy(document->crypt.key, key, (size_t)document->crypt.key_size);
    document->crypt.active = 1;
    document->encrypted = 1;
    document->crypt.print_permission =
        qw_pdf_crypt_effective_print_permission(&document->crypt);
    if (report != NULL) {
        qw_report_add_warning(
            report, "pdf/encrypted",
            document->crypt.aes
                ? "decrypted an AES-128 encrypted PDF with the supplied password"
                : "decrypted an RC4 encrypted PDF with the supplied password",
            NULL);
    }
    return QW_STATUS_OK;
}

static int qw_pdf_crypt_object_key(QwPdfDocument *document,
                                   long long object_number,
                                   long long generation, uint8_t key[16],
                                   size_t *key_size) {
    uint8_t input[32u + 5u + 4u];
    uint8_t digest[16];
    size_t used = 0u;
    size_t size = (size_t)document->crypt.key_size;
    memcpy(input, document->crypt.key, size);
    used = size;
    input[used++] = (uint8_t)((unsigned long long)object_number & 0xFFu);
    input[used++] =
        (uint8_t)(((unsigned long long)object_number >> 8) & 0xFFu);
    input[used++] =
        (uint8_t)(((unsigned long long)object_number >> 16) & 0xFFu);
    input[used++] = (uint8_t)((unsigned long long)generation & 0xFFu);
    input[used++] =
        (uint8_t)(((unsigned long long)generation >> 8) & 0xFFu);
    if (document->crypt.aes) {
        memcpy(input + used, "sAlT", 4u);
        used += 4u;
    }
    if (!qw_pdf_crypt_md5(input, used, digest)) {
        return 0;
    }
    *key_size = size + 5u > 16u ? 16u : size + 5u;
    memcpy(key, digest, *key_size);
    return 1;
}

static int qw_pdf_crypt_aes_cbc(const uint8_t key[16], uint8_t *data,
                                size_t *size) {
    uint8_t iv[16];
    uint8_t previous[16];
    uint8_t block[16];
    uint8_t cipher[16];
    size_t payload;
    size_t offset;
    if (*size < 32u || ((*size - 16u) % 16u) != 0u) {
        return 0;
    }
    memcpy(iv, data, 16u);
    payload = *size - 16u;
    memmove(data, data + 16u, payload);
    memcpy(previous, iv, 16u);
    for (offset = 0u; offset < payload; offset += 16u) {
        size_t i;
        memcpy(cipher, data + offset, 16u);
        memcpy(block, cipher, 16u);
        if (qwcrypto_aes128_ecb_decrypt(key, block, 16u) != QW_STATUS_OK) {
            return 0;
        }
        for (i = 0u; i < 16u; i++) {
            data[offset + i] = (uint8_t)(block[i] ^ previous[i]);
        }
        memcpy(previous, cipher, 16u);
    }
    {
        uint8_t pad = data[payload - 1u];
        size_t i;
        if (pad == 0u || pad > 16u || (size_t)pad > payload) {
            return 0;
        }
        for (i = 0u; i < (size_t)pad; i++) {
            if (data[payload - 1u - i] != pad) {
                return 0;
            }
        }
        payload -= pad;
    }
    *size = payload;
    return 1;
}

static int qw_pdf_crypt_aes256_cbc_raw(const uint8_t key[32],
                                       const uint8_t iv[16], uint8_t *data,
                                       size_t size) {
    uint8_t previous[16];
    size_t offset;
    if (size == 0u || (size % 16u) != 0u) {
        return 0;
    }
    memcpy(previous, iv, 16u);
    for (offset = 0u; offset < size; offset += 16u) {
        uint8_t cipher[16];
        size_t i;
        memcpy(cipher, data + offset, 16u);
        if (qwcrypto_aes256_ecb_decrypt(key, data + offset, 16u) !=
            QW_STATUS_OK) {
            return 0;
        }
        for (i = 0u; i < 16u; i++) {
            data[offset + i] ^= previous[i];
        }
        memcpy(previous, cipher, 16u);
    }
    return 1;
}

static int qw_pdf_crypt_aes128_cbc_encrypt(const uint8_t key[16],
                                           const uint8_t iv[16],
                                           const uint8_t *input,
                                           uint8_t *output, size_t size) {
    uint8_t previous[16];
    size_t offset;
    if (size == 0u || (size % 16u) != 0u) {
        return 0;
    }
    memcpy(previous, iv, 16u);
    for (offset = 0u; offset < size; offset += 16u) {
        uint8_t block[16];
        size_t i;
        for (i = 0u; i < 16u; i++) {
            block[i] = (uint8_t)(input[offset + i] ^ previous[i]);
        }
        if (qwcrypto_aes128_ecb_encrypt(key, block, 16u) != QW_STATUS_OK) {
            return 0;
        }
        memcpy(output + offset, block, 16u);
        memcpy(previous, block, 16u);
    }
    return 1;
}

static int qw_pdf_crypt_r6_hash(const uint8_t *password, size_t password_size,
                                const uint8_t salt[8], const uint8_t *udata,
                                size_t udata_size, int revision,
                                uint8_t out[32]) {
    uint8_t k[64];
    size_t k_size = 32u;
    uint8_t *seed;
    uint8_t *k1;
    uint8_t *encrypted;
    size_t seed_size = password_size + 8u + udata_size;
    size_t max_size = (password_size + 64u + udata_size) * 64u;
    size_t iterations = 0u;
    int ok = 0;

    seed = (uint8_t *)malloc(seed_size > 0u ? seed_size : 1u);
    if (seed == NULL) {
        return 0;
    }
    if (password_size > 0u) {
        memcpy(seed, password, password_size);
    }
    memcpy(seed + password_size, salt, 8u);
    if (udata_size > 0u) {
        memcpy(seed + password_size + 8u, udata, udata_size);
    }
    if (qwcrypto_sha256(seed, seed_size, k) != QW_STATUS_OK) {
        free(seed);
        return 0;
    }
    if (revision == 5) {
        memcpy(out, k, 32u);
        free(seed);
        return 1;
    }
    k1 = (uint8_t *)malloc(max_size);
    encrypted = (uint8_t *)malloc(max_size);
    if (k1 == NULL || encrypted == NULL) {
        free(seed);
        free(k1);
        free(encrypted);
        return 0;
    }
    for (;;) {
        size_t copy;
        size_t offset = 0u;
        unsigned int remainder = 0u;
        size_t index;
        for (copy = 0u; copy < 64u; copy++) {
            if (password_size > 0u) {
                memcpy(k1 + offset, password, password_size);
                offset += password_size;
            }
            memcpy(k1 + offset, k, k_size);
            offset += k_size;
            if (udata_size > 0u) {
                memcpy(k1 + offset, udata, udata_size);
                offset += udata_size;
            }
        }
        if (!qw_pdf_crypt_aes128_cbc_encrypt(k, k + 16u, k1, encrypted,
                                             offset)) {
            goto done;
        }
        for (index = 0u; index < 16u; index++) {
            remainder = (remainder * 256u + encrypted[index]) % 3u;
        }
        if (remainder == 0u) {
            if (qwcrypto_sha256(encrypted, offset, k) != QW_STATUS_OK) {
                goto done;
            }
            k_size = 32u;
        } else if (remainder == 1u) {
            if (qwcrypto_sha384(encrypted, offset, k) != QW_STATUS_OK) {
                goto done;
            }
            k_size = 48u;
        } else {
            if (qwcrypto_sha512(encrypted, offset, k) != QW_STATUS_OK) {
                goto done;
            }
            k_size = 64u;
        }
        iterations++;
        if (iterations >= 64u &&
            (int)encrypted[offset - 1u] <= (int)iterations - 32) {
            break;
        }
        if (iterations >= 2048u) {
            break;
        }
    }
    memcpy(out, k, 32u);
    ok = 1;
done:
    free(seed);
    free(k1);
    free(encrypted);
    return ok;
}

static int qw_pdf_crypt_aes256_objects(const uint8_t key[32], uint8_t *data,
                                       size_t *size) {
    uint8_t iv[16];
    size_t payload;
    if (*size < 32u || ((*size - 16u) % 16u) != 0u) {
        return 0;
    }
    memcpy(iv, data, 16u);
    payload = *size - 16u;
    memmove(data, data + 16u, payload);
    if (!qw_pdf_crypt_aes256_cbc_raw(key, iv, data, payload)) {
        return 0;
    }
    {
        uint8_t pad = data[payload - 1u];
        size_t i;
        if (pad == 0u || pad > 16u || (size_t)pad > payload) {
            return 0;
        }
        for (i = 0u; i < (size_t)pad; i++) {
            if (data[payload - 1u - i] != pad) {
                return 0;
            }
        }
        payload -= pad;
    }
    *size = payload;
    return 1;
}

int qw_pdf_crypt_decrypt_buffer(QwPdfDocument *document, long long object_number,
                                long long generation, uint8_t *data,
                                size_t *size) {
    uint8_t key[16];
    size_t key_size = 0u;
    if (!document->crypt.active || data == NULL || size == NULL ||
        *size == 0u || object_number == document->crypt.encrypt_object) {
        return 1;
    }
    if (document->crypt.aes256) {
        return qw_pdf_crypt_aes256_objects(document->crypt.key, data, size);
    }
    if (!qw_pdf_crypt_object_key(document, object_number, generation, key,
                                 &key_size)) {
        return 0;
    }
    if (document->crypt.aes) {
        return qw_pdf_crypt_aes_cbc(key, data, size);
    }
    qw_pdf_crypt_rc4(key, key_size, data, *size);
    return 1;
}

int qw_pdf_crypt_decrypt_tree(QwPdfDocument *document, QwPdfObj *object,
                              long long object_number, long long generation) {
    size_t i;
    if (object == NULL || !document->crypt.active ||
        object_number == document->crypt.encrypt_object) {
        return 1;
    }
    if (object->kind == QW_PDF_STRING) {
        size_t size = object->value.string.size;
        if (size == 0u) {
            return 1;
        }
        if (!qw_pdf_crypt_decrypt_buffer(document, object_number, generation,
                                         object->value.string.data, &size)) {
            return 0;
        }
        object->value.string.size = size;
        return 1;
    }
    if (object->kind == QW_PDF_ARRAY) {
        for (i = 0; i < object->value.array.count; i++) {
            if (!qw_pdf_crypt_decrypt_tree(document,
                                           object->value.array.items[i],
                                           object_number, generation)) {
                return 0;
            }
        }
    } else if (object->kind == QW_PDF_DICT) {
        for (i = 0; i < object->value.dict.count; i++) {
            if (!qw_pdf_crypt_decrypt_tree(
                    document, object->value.dict.entries[i].value,
                    object_number, generation)) {
                return 0;
            }
        }
    } else if (object->kind == QW_PDF_STREAM) {
        for (i = 0; i < object->stream_dict.count; i++) {
            if (!qw_pdf_crypt_decrypt_tree(
                    document, object->stream_dict.entries[i].value,
                    object_number, generation)) {
                return 0;
            }
        }
    }
    return 1;
}

int qw_pdf_crypt_ready(const QwPdfDocument *document) {
    return document != NULL && document->crypt.active;
}

QwPdfCryptSession qw_pdf_crypt_session(const QwPdfDocument *document) {
    if (document == NULL || !document->crypt.active) {
        return QW_PDF_CRYPT_SESSION_NONE;
    }
    return document->crypt.session;
}

QwPdfPrintPermission
qw_pdf_crypt_print_permission(const QwPdfDocument *document) {
    if (document == NULL) {
        return QW_PDF_PRINT_PERMISSION_UNKNOWN;
    }
    if (!document->encrypted) {
        return QW_PDF_PRINT_PERMISSION_ALLOWED;
    }
    if (!document->crypt.active) {
        return QW_PDF_PRINT_PERMISSION_UNKNOWN;
    }
    return document->crypt.print_permission;
}
