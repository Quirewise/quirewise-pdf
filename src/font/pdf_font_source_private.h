#if defined(_MSC_VER)
#  define _CRT_SECURE_NO_WARNINGS 1
#endif

#ifndef QW_PDF_FONT_SOURCE_PRIVATE_H
#define QW_PDF_FONT_SOURCE_PRIVATE_H

/* Shared internals of the T05 font source module (not installed). */

#include <stddef.h>
#include <stdint.h>

#include "pdf_font_source.h"
#include "pdf_font_source_fs.h"
#include "pdf_font_source_parse.h"

#define QW_PDF_FS_DEFAULT_MAX_BYTES ((size_t)64u * 1024u * 1024u)
#define QW_PDF_FS_DEFAULT_DIR_ENTRIES 8192u
#define QW_PDF_FS_DEFAULT_FACES 4096u
#define QW_PDF_FS_DEFAULT_DEPTH 3u
#define QW_PDF_FS_MAX_DIAGNOSTICS 256u
#define QW_PDF_FS_MAX_EMBEDDED 256u
#define QW_PDF_FS_MAX_TRIED 8u
#define QW_PDF_FS_KEY_SIZE 256u

enum {
    QW_PDF_FS_KEY_FAMILY = 0,
    QW_PDF_FS_KEY_FAMILY_LEGACY,
    QW_PDF_FS_KEY_SUBFAMILY,
    QW_PDF_FS_KEY_SUBFAMILY_LEGACY
};

struct QwPdfFontSourceProvider {
    unsigned flags;
    size_t max_font_bytes;
    size_t max_dir_entries;
    size_t max_faces;
    size_t max_dir_depth;
    char **user_dirs;
    size_t user_dir_count;
    size_t user_dir_capacity;
    char **system_dirs;
    size_t system_dir_count;
    size_t system_dir_capacity;
    uint64_t generation;
    int catalog_ready;
    QwPdfFontSourceFace **faces;
    size_t face_count;
    size_t face_capacity;
    QwPdfFontSourceFace **embedded;
    size_t embedded_count;
    size_t embedded_capacity;
    QwPdfFontDiagnostic *diagnostics;
    size_t diag_count;
    size_t diag_capacity;
    size_t diag_dropped;
    QwPdfFontSourceStats stats;
};

char *qw_pdf_fs_dup(const char *text);
void qw_pdf_fs_set_error(QwError *error, QwStatus status, const char *code,
                         const char *message);
int qw_pdf_fs_grow(void **array, size_t *capacity, size_t needed,
                   size_t element_size);
size_t qw_pdf_fs_normalize(const char *text, char *out, size_t capacity);
const char *qw_pdf_fs_strip_subset(const char *name);
void qw_pdf_fs_diag(QwPdfFontSourceProvider *provider,
                    QwPdfFontSeverity severity, const char *code,
                    const char *message, const char *path);
void qw_pdf_fs_diagf(QwPdfFontSourceProvider *provider,
                     QwPdfFontSeverity severity, const char *code,
                     const char *path, const char *format, ...);
void qw_pdf_fs_clear_diagnostics(QwPdfFontSourceProvider *provider);
void qw_pdf_fs_face_free(QwPdfFontSourceFace *face);
QwPdfFontSourceFace *qw_pdf_fs_face_from_parsed(
    QwPdfFontParsedFace *parsed, QwPdfLayoutFontSource origin,
    const char *path, const QwPdfFontBuiltinInfo *builtin, uint8_t *bytes,
    size_t bytes_size, int bytes_owned, const char *sha256);
int qw_pdf_fs_push_face(QwPdfFontSourceFace ***array, size_t *count,
                        size_t *capacity, QwPdfFontSourceFace *face);
size_t qw_pdf_fs_hex_sha256(const uint8_t *data, size_t size, char out[65]);
int qw_pdf_fs_load_face_bytes(QwPdfFontSourceProvider *provider,
                              QwPdfFontSourceFace *face);
QwStatus qw_pdf_fs_ensure_catalog(QwPdfFontSourceProvider *provider,
                                  QwError *error);

#endif /* QW_PDF_FONT_SOURCE_PRIVATE_H */
