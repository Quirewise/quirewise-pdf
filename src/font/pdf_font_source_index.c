#if defined(_MSC_VER)
#  define _CRT_SECURE_NO_WARNINGS 1
#endif

#include "pdf_font_source_private.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Built-in assets compiled into the library data. */
extern const unsigned char qw_pdf_embedded_font_bytes[];
extern const unsigned long qw_pdf_embedded_font_size;
extern const unsigned char qw_pdf_cjk_font_bytes[];
extern const unsigned long qw_pdf_cjk_font_size;


static const QwPdfFontBuiltinInfo qw_pdf_fs_builtins[] = {
    {
        "noto-sans",
        "Noto Sans",
        "Regular",
        "assets/font.ttf",
        "bfb7bb691513f12e734dc346c03a03f784912432d7e3fa8e56efcf906fe86b3d",
        "OFL-1.1",
        "Copyright 2022 The Noto Project Authors "
        "(https://github.com/notofonts/latin-greek-cyrillic)",
        400u,
        1000u,
        4515u,
        2049096u,
        1
    },
    {
        "noto-sans-sc",
        "Noto Sans SC",
        "Thin",
        "assets/cjk.ttf",
        "f348f9897fc2e703dfdaefedf28110135bf9f5b64fc9ee60c8b9949bb26d79e1",
        "OFL-1.1",
        "(c) 2014-2021 Adobe (http://www.adobe.com/), with Reserved Font Name 'Source'.",
        400u,
        1000u,
        8386u,
        2455820u,
        0
    }
};

/* ------------------------------------------------------------- provider --- */

static void qw_pdf_fs_clear_catalog(QwPdfFontSourceProvider *provider)
{
    size_t i;
    for (i = 0u; i < provider->face_count; i++) {
        qw_pdf_fs_face_free(provider->faces[i]);
    }
    free(provider->faces);
    provider->faces = NULL;
    provider->face_count = 0u;
    provider->face_capacity = 0u;
    for (i = 0u; i < provider->embedded_count; i++) {
        qw_pdf_fs_face_free(provider->embedded[i]);
    }
    free(provider->embedded);
    provider->embedded = NULL;
    provider->embedded_count = 0u;
    provider->embedded_capacity = 0u;
    provider->catalog_ready = 0;
}

static void qw_pdf_fs_reset_stats(QwPdfFontSourceProvider *provider)
{
    size_t struct_size = provider->stats.struct_size;
    memset(&provider->stats, 0, sizeof(provider->stats));
    provider->stats.struct_size = struct_size != 0u
                                      ? struct_size
                                      : sizeof(provider->stats);
    provider->stats.config_generation = provider->generation;
}

static void qw_pdf_fs_mark_changed(QwPdfFontSourceProvider *provider)
{
    qw_pdf_fs_clear_catalog(provider);
    qw_pdf_fs_clear_diagnostics(provider);
    provider->generation++;
    qw_pdf_fs_reset_stats(provider);
}

void qw_pdf_font_source_policy_init(QwPdfFontSourcePolicy *policy)
{
    if (policy == NULL) {
        return;
    }
    memset(policy, 0, sizeof(*policy));
    policy->struct_size = sizeof(*policy);
    policy->flags = QW_PDF_FONT_POLICY_DEFAULT;
    policy->max_font_bytes = QW_PDF_FS_DEFAULT_MAX_BYTES;
    policy->max_dir_entries = QW_PDF_FS_DEFAULT_DIR_ENTRIES;
    policy->max_faces = QW_PDF_FS_DEFAULT_FACES;
    policy->max_dir_depth = QW_PDF_FS_DEFAULT_DEPTH;
}

void qw_pdf_font_source_request_init(QwPdfFontSourceRequest *request)
{
    if (request == NULL) {
        return;
    }
    memset(request, 0, sizeof(*request));
    request->struct_size = sizeof(*request);
    request->italic = -1;
}

QwStatus qw_pdf_font_source_create(const QwPdfFontSourcePolicy *policy,
                                   QwPdfFontSourceProvider **out_provider,
                                   QwError *error)
{
    QwPdfFontSourcePolicy defaults;
    const QwPdfFontSourcePolicy *source = policy;
    QwPdfFontSourceProvider *provider;
    if (error != NULL) {
        qw_error_clear(error);
    }
    if (out_provider == NULL) {
        qw_pdf_fs_set_error(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                            "pdf/font/invalid_argument",
                            "out_provider must not be NULL");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    *out_provider = NULL;
    if (source != NULL && source->struct_size != 0u &&
        source->struct_size != sizeof(*source)) {
        qw_pdf_fs_set_error(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                            "pdf/font/invalid_argument",
                            "policy struct_size does not match this build");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (source != NULL && (source->flags & ~(QW_PDF_FONT_POLICY_ALLOW_USER_DIRS |
                                             QW_PDF_FONT_POLICY_ALLOW_SYSTEM |
                                             QW_PDF_FONT_POLICY_DETERMINISTIC)) !=
                              0u) {
        qw_pdf_fs_set_error(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                            "pdf/font/invalid_argument",
                            "policy flags contain unknown bits");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (source == NULL) {
        qw_pdf_font_source_policy_init(&defaults);
        source = &defaults;
    }
    provider = (QwPdfFontSourceProvider *)calloc(1u, sizeof(*provider));
    if (provider == NULL) {
        qw_pdf_fs_set_error(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                            "pdf/font/out_of_memory",
                            "out of memory while creating the font provider");
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    provider->flags = source->flags;
    provider->max_font_bytes = source->max_font_bytes != 0u
                                   ? source->max_font_bytes
                                   : QW_PDF_FS_DEFAULT_MAX_BYTES;
    provider->max_dir_entries = source->max_dir_entries != 0u
                                    ? source->max_dir_entries
                                    : QW_PDF_FS_DEFAULT_DIR_ENTRIES;
    provider->max_faces = source->max_faces != 0u ? source->max_faces
                                                  : QW_PDF_FS_DEFAULT_FACES;
    provider->max_dir_depth = source->max_dir_depth != 0u
                                  ? source->max_dir_depth
                                  : QW_PDF_FS_DEFAULT_DEPTH;
    provider->generation = 1u;
    provider->stats.struct_size = sizeof(provider->stats);
    provider->stats.config_generation = provider->generation;
    *out_provider = provider;
    return QW_STATUS_OK;
}

void qw_pdf_font_source_destroy(QwPdfFontSourceProvider **provider_slot)
{
    QwPdfFontSourceProvider *provider;
    size_t i;
    if (provider_slot == NULL || *provider_slot == NULL) {
        return;
    }
    provider = *provider_slot;
    *provider_slot = NULL;
    qw_pdf_fs_clear_catalog(provider);
    qw_pdf_fs_clear_diagnostics(provider);
    for (i = 0u; i < provider->user_dir_count; i++) {
        free(provider->user_dirs[i]);
    }
    free(provider->user_dirs);
    for (i = 0u; i < provider->system_dir_count; i++) {
        free(provider->system_dirs[i]);
    }
    free(provider->system_dirs);
    free(provider);
}

static QwStatus qw_pdf_fs_validate_provider(QwPdfFontSourceProvider *provider,
                                            QwError *error)
{
    if (provider == NULL) {
        qw_pdf_fs_set_error(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                            "pdf/font/invalid_argument",
                            "provider must not be NULL");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    return QW_STATUS_OK;
}

static QwStatus qw_pdf_fs_add_dir(QwPdfFontSourceProvider *provider,
                                  char ***dirs, size_t *count,
                                  size_t *capacity, const char *utf8_path,
                                  QwError *error)
{
    char *copy;
    if (provider == NULL || utf8_path == NULL || utf8_path[0] == '\0') {
        qw_pdf_fs_set_error(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                            "pdf/font/invalid_argument",
                            "font directory path must not be NULL or empty");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (strlen(utf8_path) > 2048u) {
        qw_pdf_fs_set_error(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                            "pdf/font/invalid_argument",
                            "font directory path is longer than 2048 bytes");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    copy = qw_pdf_fs_dup(utf8_path);
    if (copy == NULL) {
        qw_pdf_fs_set_error(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                            "pdf/font/out_of_memory",
                            "out of memory while adding a font directory");
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    if (!qw_pdf_fs_grow((void **)dirs, capacity, *count + 1u, sizeof(char *))) {
        free(copy);
        qw_pdf_fs_set_error(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                            "pdf/font/out_of_memory",
                            "out of memory while adding a font directory");
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    (*dirs)[(*count)++] = copy;
    qw_pdf_fs_mark_changed(provider);
    return QW_STATUS_OK;
}

QwStatus qw_pdf_font_source_set_flags(QwPdfFontSourceProvider *provider,
                                      unsigned flags, QwError *error)
{
    if (error != NULL) {
        qw_error_clear(error);
    }
    if (qw_pdf_fs_validate_provider(provider, error) != QW_STATUS_OK) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if ((flags & ~(QW_PDF_FONT_POLICY_ALLOW_USER_DIRS |
                   QW_PDF_FONT_POLICY_ALLOW_SYSTEM |
                   QW_PDF_FONT_POLICY_DETERMINISTIC)) != 0u) {
        qw_pdf_fs_set_error(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                            "pdf/font/invalid_argument",
                            "policy flags contain unknown bits");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (provider->flags != flags) {
        provider->flags = flags;
        qw_pdf_fs_mark_changed(provider);
    }
    return QW_STATUS_OK;
}

QwStatus qw_pdf_font_source_set_deterministic(
    QwPdfFontSourceProvider *provider, int deterministic, QwError *error)
{
    unsigned flags;
    if (error != NULL) {
        qw_error_clear(error);
    }
    if (qw_pdf_fs_validate_provider(provider, error) != QW_STATUS_OK) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    flags = provider->flags;
    if (deterministic != 0) {
        flags |= QW_PDF_FONT_POLICY_DETERMINISTIC;
    } else {
        flags &= ~QW_PDF_FONT_POLICY_DETERMINISTIC;
    }
    return qw_pdf_font_source_set_flags(provider, flags, error);
}

QwStatus qw_pdf_font_source_set_system_enabled(
    QwPdfFontSourceProvider *provider, int enabled, QwError *error)
{
    unsigned flags;
    if (error != NULL) {
        qw_error_clear(error);
    }
    if (qw_pdf_fs_validate_provider(provider, error) != QW_STATUS_OK) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    flags = provider->flags;
    if (enabled != 0) {
        flags |= QW_PDF_FONT_POLICY_ALLOW_SYSTEM;
    } else {
        flags &= ~QW_PDF_FONT_POLICY_ALLOW_SYSTEM;
    }
    return qw_pdf_font_source_set_flags(provider, flags, error);
}

QwStatus qw_pdf_font_source_clear_user_dirs(QwPdfFontSourceProvider *provider,
                                            QwError *error)
{
    size_t i;
    if (error != NULL) {
        qw_error_clear(error);
    }
    if (qw_pdf_fs_validate_provider(provider, error) != QW_STATUS_OK) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (provider->user_dir_count > 0u) {
        for (i = 0u; i < provider->user_dir_count; i++) {
            free(provider->user_dirs[i]);
        }
        free(provider->user_dirs);
        provider->user_dirs = NULL;
        provider->user_dir_count = 0u;
        provider->user_dir_capacity = 0u;
        qw_pdf_fs_mark_changed(provider);
    }
    return QW_STATUS_OK;
}

QwStatus qw_pdf_font_source_add_user_dir(QwPdfFontSourceProvider *provider,
                                         const char *utf8_path, QwError *error)
{
    if (error != NULL) {
        qw_error_clear(error);
    }
    if (qw_pdf_fs_validate_provider(provider, error) != QW_STATUS_OK) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    return qw_pdf_fs_add_dir(provider, &provider->user_dirs,
                             &provider->user_dir_count,
                             &provider->user_dir_capacity, utf8_path, error);
}

QwStatus qw_pdf_font_source_clear_system_dirs(QwPdfFontSourceProvider *provider,
                                              QwError *error)
{
    size_t i;
    if (error != NULL) {
        qw_error_clear(error);
    }
    if (qw_pdf_fs_validate_provider(provider, error) != QW_STATUS_OK) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (provider->system_dir_count > 0u) {
        for (i = 0u; i < provider->system_dir_count; i++) {
            free(provider->system_dirs[i]);
        }
        free(provider->system_dirs);
        provider->system_dirs = NULL;
        provider->system_dir_count = 0u;
        provider->system_dir_capacity = 0u;
        qw_pdf_fs_mark_changed(provider);
    }
    return QW_STATUS_OK;
}

QwStatus qw_pdf_font_source_add_system_dir(QwPdfFontSourceProvider *provider,
                                           const char *utf8_path,
                                           QwError *error)
{
    if (error != NULL) {
        qw_error_clear(error);
    }
    if (qw_pdf_fs_validate_provider(provider, error) != QW_STATUS_OK) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    return qw_pdf_fs_add_dir(provider, &provider->system_dirs,
                             &provider->system_dir_count,
                             &provider->system_dir_capacity, utf8_path, error);
}

uint64_t qw_pdf_font_source_config_generation(
    const QwPdfFontSourceProvider *provider)
{
    return provider != NULL ? provider->generation : 0u;
}

static QwStatus qw_pdf_fs_add_builtin(QwPdfFontSourceProvider *provider,
                                      size_t builtin_index,
                                      QwError *error)
{
    const QwPdfFontBuiltinInfo *info = &qw_pdf_fs_builtins[builtin_index];
    const uint8_t *bytes;
    size_t bytes_size;
    QwPdfFontParsedFace *parsed = NULL;
    size_t parsed_count = 0u;
    const char *code = NULL;
    const char *message = NULL;
    QwStatus status;
    QwPdfFontSourceFace *face;
    if (builtin_index == 0u) {
        bytes = qw_pdf_embedded_font_bytes;
        bytes_size = (size_t)qw_pdf_embedded_font_size;
    } else {
        bytes = qw_pdf_cjk_font_bytes;
        bytes_size = (size_t)qw_pdf_cjk_font_size;
    }
    status = qw_pdf_font_parse_program(bytes, bytes_size, 1u, &parsed,
                                       &parsed_count, &code, &message);
    if (status != QW_STATUS_OK || parsed_count == 0u) {
        qw_pdf_fs_diag(provider, QW_PDF_FONT_SEVERITY_WARNING,
                       "pdf/font/builtin_missing",
                       message != NULL ? message
                                       : "built-in font asset cannot be parsed",
                       info->source_file);
        return status == QW_STATUS_ERR_OUT_OF_MEMORY ? status : QW_STATUS_OK;
    }
    face = qw_pdf_fs_face_from_parsed(&parsed[0], QW_PDF_LAYOUT_FONT_SOURCE_BUILTIN,
                                      NULL, info, (uint8_t *)bytes, bytes_size,
                                      0, info->sha256);
    free(parsed);
    if (face == NULL) {
        qw_pdf_fs_set_error(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                            "pdf/font/out_of_memory",
                            "out of memory while indexing a built-in font");
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    face->owner = provider;
    if (!qw_pdf_fs_push_face(&provider->faces, &provider->face_count,
                             &provider->face_capacity, face)) {
        qw_pdf_fs_face_free(face);
        qw_pdf_fs_set_error(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                            "pdf/font/out_of_memory",
                            "out of memory while indexing a built-in font");
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    provider->stats.builtin_faces++;
    return QW_STATUS_OK;
}

static QwStatus qw_pdf_fs_scan_dir(QwPdfFontSourceProvider *provider,
                                   const char *directory,
                                   QwPdfLayoutFontSource origin, int optional,
                                   QwError *error)
{
    char **paths = NULL;
    size_t path_count = 0u;
    size_t dirs_scanned = 0u;
    int limit_hit = 0;
    int result;
    size_t i;
    result = qw_pdf_font_source_collect_files(
        directory, provider->max_dir_depth, provider->max_dir_entries, &paths,
        &path_count, &dirs_scanned, &limit_hit);
    provider->stats.dirs_scanned += dirs_scanned;
    if (result == QW_PDF_FONT_SOURCE_DIR_MISSING) {
        if (!optional) {
            provider->stats.dirs_missing++;
            qw_pdf_fs_diag(provider, QW_PDF_FONT_SEVERITY_WARNING,
                           "pdf/font/dir_missing",
                           "configured font directory does not exist", directory);
        }
        return QW_STATUS_OK;
    }
    if (result == QW_PDF_FONT_SOURCE_DIR_UNREADABLE) {
        if (!optional) {
            qw_pdf_fs_diag(provider, QW_PDF_FONT_SEVERITY_WARNING,
                           "pdf/font/dir_unreadable",
                           "configured font directory cannot be read", directory);
        }
        return QW_STATUS_OK;
    }
    if (limit_hit) {
        qw_pdf_fs_diag(provider, QW_PDF_FONT_SEVERITY_WARNING,
                       "pdf/font/limit",
                       "directory scan reached the configured entry limit",
                       directory);
    }
    for (i = 0u; i < path_count; i++) {
        QwPdfFontParsedFace *parsed = NULL;
        size_t parsed_count = 0u;
        const char *code = NULL;
        const char *message = NULL;
        QwStatus status;
        size_t f;
        provider->stats.files_probed++;
        status = qw_pdf_font_probe_file(paths[i], provider->max_font_bytes, 64u,
                                        &parsed, &parsed_count, &code, &message);
        if (status == QW_STATUS_ERR_OUT_OF_MEMORY) {
            qw_pdf_font_source_free_paths(paths, path_count);
            qw_pdf_fs_set_error(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                "pdf/font/out_of_memory",
                                "out of memory while indexing font files");
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        if (status != QW_STATUS_OK) {
            qw_pdf_fs_diag(provider, QW_PDF_FONT_SEVERITY_WARNING,
                           code != NULL ? code : "pdf/font/not_font",
                           message != NULL ? message : "font file is invalid",
                           paths[i]);
            continue;
        }
        for (f = 0u; f < parsed_count; f++) {
            QwPdfFontSourceFace *face;
            if (provider->face_count >= provider->max_faces) {
                qw_pdf_fs_diag(provider, QW_PDF_FONT_SEVERITY_WARNING,
                               "pdf/font/limit",
                               "font face budget reached; remaining faces are "
                               "not indexed",
                               paths[i]);
                break;
            }
            face = qw_pdf_fs_face_from_parsed(&parsed[f], origin, paths[i],
                                              NULL, NULL, 0u, 0, NULL);
            if (face == NULL) {
                qw_pdf_font_parsed_faces_free(parsed, parsed_count);
                qw_pdf_font_source_free_paths(paths, path_count);
                qw_pdf_fs_set_error(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                    "pdf/font/out_of_memory",
                                    "out of memory while indexing a font face");
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            face->owner = provider;
            if (!qw_pdf_fs_push_face(&provider->faces, &provider->face_count,
                                     &provider->face_capacity, face)) {
                qw_pdf_fs_face_free(face);
                qw_pdf_font_parsed_faces_free(parsed, parsed_count);
                qw_pdf_font_source_free_paths(paths, path_count);
                qw_pdf_fs_set_error(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                    "pdf/font/out_of_memory",
                                    "out of memory while indexing a font face");
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            provider->stats.faces_indexed++;
        }
        qw_pdf_font_parsed_faces_free(parsed, parsed_count);
    }
    qw_pdf_font_source_free_paths(paths, path_count);
    return QW_STATUS_OK;
}

QwStatus qw_pdf_fs_ensure_catalog(QwPdfFontSourceProvider *provider,
                                         QwError *error)
{
    size_t i;
    QwStatus status;
    if (provider->catalog_ready) {
        return QW_STATUS_OK;
    }
    provider->stats.catalog_builds++;
    for (i = 0u; i < sizeof(qw_pdf_fs_builtins) / sizeof(qw_pdf_fs_builtins[0]);
         i++) {
        status = qw_pdf_fs_add_builtin(provider, i, error);
        if (status != QW_STATUS_OK) {
            return status;
        }
    }
    if ((provider->flags & QW_PDF_FONT_POLICY_DETERMINISTIC) != 0u) {
        qw_pdf_fs_diag(provider, QW_PDF_FONT_SEVERITY_INFO,
                       "pdf/font/deterministic",
                       "deterministic mode: user and system font directories "
                       "are ignored; only document and built-in fonts are used",
                       NULL);
    } else {
        if ((provider->flags & QW_PDF_FONT_POLICY_ALLOW_USER_DIRS) != 0u) {
            for (i = 0u; i < provider->user_dir_count; i++) {
                status = qw_pdf_fs_scan_dir(provider, provider->user_dirs[i],
                                            QW_PDF_LAYOUT_FONT_SOURCE_USER_DIRECTORY,
                                            0, error);
                if (status != QW_STATUS_OK) {
                    return status;
                }
            }
        }
        if ((provider->flags & QW_PDF_FONT_POLICY_ALLOW_SYSTEM) != 0u) {
            if (provider->system_dir_count > 0u) {
                for (i = 0u; i < provider->system_dir_count; i++) {
                    status = qw_pdf_fs_scan_dir(
                        provider, provider->system_dirs[i],
                        QW_PDF_LAYOUT_FONT_SOURCE_SYSTEM, 0, error);
                    if (status != QW_STATUS_OK) {
                        return status;
                    }
                }
            } else {
                char **defaults = NULL;
                size_t default_count = 0u;
                (void)qw_pdf_font_source_platform_dirs(&defaults,
                                                       &default_count);
                for (i = 0u; i < default_count; i++) {
                    status = qw_pdf_fs_scan_dir(
                        provider, defaults[i], QW_PDF_LAYOUT_FONT_SOURCE_SYSTEM,
                        1, error);
                    if (status != QW_STATUS_OK) {
                        qw_pdf_font_source_free_paths(defaults, default_count);
                        return status;
                    }
                }
                qw_pdf_font_source_free_paths(defaults, default_count);
            }
        } else if (provider->system_dir_count > 0u) {
            qw_pdf_fs_diag(provider, QW_PDF_FONT_SEVERITY_INFO,
                           "pdf/font/system_disabled",
                           "system font directories are configured but the "
                           "system font source is disabled",
                           NULL);
        }
    }
    provider->stats.config_generation = provider->generation;
    provider->catalog_ready = 1;
    return QW_STATUS_OK;
}

QwStatus qw_pdf_font_source_prepare(QwPdfFontSourceProvider *provider,
                                    QwError *error)
{
    if (error != NULL) {
        qw_error_clear(error);
    }
    if (qw_pdf_fs_validate_provider(provider, error) != QW_STATUS_OK) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    return qw_pdf_fs_ensure_catalog(provider, error);
}

QwStatus qw_pdf_font_source_refresh(QwPdfFontSourceProvider *provider,
                                    QwError *error)
{
    if (error != NULL) {
        qw_error_clear(error);
    }
    if (qw_pdf_fs_validate_provider(provider, error) != QW_STATUS_OK) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    qw_pdf_fs_clear_catalog(provider);
    qw_pdf_fs_clear_diagnostics(provider);
    qw_pdf_fs_reset_stats(provider);
    return qw_pdf_fs_ensure_catalog(provider, error);
}

QwStatus qw_pdf_font_source_stats(const QwPdfFontSourceProvider *provider,
                                  QwPdfFontSourceStats *out)
{
    if (provider == NULL || out == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    *out = provider->stats;
    out->struct_size = sizeof(*out);
    out->config_generation = provider->generation;
    out->diagnostics = provider->diag_count;
    return QW_STATUS_OK;
}

size_t qw_pdf_font_source_diagnostic_count(
    const QwPdfFontSourceProvider *provider)
{
    return provider != NULL ? provider->diag_count : 0u;
}

const QwPdfFontDiagnostic *qw_pdf_font_source_diagnostic(
    const QwPdfFontSourceProvider *provider, size_t index)
{
    if (provider == NULL || index >= provider->diag_count) {
        return NULL;
    }
    return &provider->diagnostics[index];
}

void qw_pdf_font_source_clear_diagnostics(QwPdfFontSourceProvider *provider)
{
    if (provider != NULL) {
        qw_pdf_fs_clear_diagnostics(provider);
    }
}

const QwPdfFontBuiltinInfo *qw_pdf_font_source_builtin_list(size_t *out_count)
{
    if (out_count != NULL) {
        *out_count = sizeof(qw_pdf_fs_builtins) /
                     sizeof(qw_pdf_fs_builtins[0]);
    }
    return qw_pdf_fs_builtins;
}

const QwPdfFontBuiltinInfo *qw_pdf_font_source_builtin_info(const char *id)
{
    size_t i;
    if (id == NULL) {
        return NULL;
    }
    for (i = 0u; i < sizeof(qw_pdf_fs_builtins) / sizeof(qw_pdf_fs_builtins[0]);
         i++) {
        if (strcmp(qw_pdf_fs_builtins[i].id, id) == 0) {
            return &qw_pdf_fs_builtins[i];
        }
    }
    return NULL;
}

