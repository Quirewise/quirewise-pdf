/*
 * T05 font source provider: API misuse, budget and corrupt-only tests.
 * Companion to pdf_font_source_test.c; uses the same synthetic fixtures.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "font/pdf_font_source.h"

#ifndef QW_PDF_T05_FIXTURE_DIR
#  error "QW_PDF_T05_FIXTURE_DIR must be defined"
#endif

#define CHECK(condition, message)                                             \
    do {                                                                      \
        g_checks++;                                                           \
        if (!(condition)) {                                                   \
            g_failures++;                                                     \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, message); \
        }                                                                     \
    } while (0)

static int g_checks;
static int g_failures;

static void fixture_path(char *out, size_t capacity, const char *relative)
{
    (void)snprintf(out, capacity, "%s/%s", QW_PDF_T05_FIXTURE_DIR, relative);
}

static int diag_has(const QwPdfFontSourceProvider *provider, const char *code)
{
    size_t i;
    size_t count = qw_pdf_font_source_diagnostic_count(provider);
    for (i = 0u; i < count; i++) {
        const QwPdfFontDiagnostic *diag =
            qw_pdf_font_source_diagnostic(provider, i);
        if (diag != NULL && diag->code != NULL &&
            strcmp(diag->code, code) == 0) {
            return 1;
        }
    }
    return 0;
}

static QwStatus resolve_simple(QwPdfFontSourceProvider *provider,
                               const char *family,
                               QwPdfFontSourceResolution *resolution,
                               QwError *error)
{
    QwPdfFontSourceRequest request;
    qw_pdf_font_source_request_init(&request);
    request.family_name = family;
    return qw_pdf_font_source_resolve(provider, &request, resolution, error);
}

static void test_policy_and_request_defaults(void)
{
    QwPdfFontSourcePolicy policy;
    QwPdfFontSourceRequest request;
    qw_pdf_font_source_policy_init(&policy);
    CHECK(policy.struct_size == sizeof(policy), "policy struct_size");
    CHECK(policy.flags == QW_PDF_FONT_POLICY_DEFAULT,
          "default policy allows configured user dirs only");
    CHECK((policy.flags & QW_PDF_FONT_POLICY_ALLOW_SYSTEM) == 0u,
          "system fonts are opt-in");
    CHECK((policy.flags & QW_PDF_FONT_POLICY_DETERMINISTIC) == 0u,
          "deterministic is not the implicit default");
    CHECK(policy.max_font_bytes == (size_t)64u * 1024u * 1024u,
          "default max_font_bytes");
    CHECK(policy.max_dir_entries == 8192u && policy.max_faces == 4096u &&
              policy.max_dir_depth == 3u,
          "default directory budgets");
    qw_pdf_font_source_policy_init(NULL);
    qw_pdf_font_source_request_init(&request);
    CHECK(request.struct_size == sizeof(request) && request.italic == -1 &&
              request.weight == 0 && request.flags == 0u &&
              request.embedded_data == NULL &&
              request.codepoint_count == 0u,
          "request defaults");
    qw_pdf_font_source_request_init(NULL);
    CHECK(qw_pdf_font_source_is_whitespace(0x20u) == 1 &&
              qw_pdf_font_source_is_whitespace(0x3000u) == 1 &&
              qw_pdf_font_source_is_whitespace(0x41u) == 0 &&
              qw_pdf_font_source_is_whitespace(0xAC00u) == 0,
          "whitespace classifier");
    CHECK(qw_pdf_font_source_builtin_list(NULL) != NULL,
          "builtin list tolerates a NULL count output");
    CHECK(qw_pdf_font_source_layout_source(NULL) ==
              QW_PDF_LAYOUT_FONT_SOURCE_UNRESOLVED,
          "layout_source(NULL)");
}

static void test_invalid_arguments(void)
{
    QwPdfFontSourcePolicy policy;
    QwPdfFontSourceProvider *provider = NULL;
    QwPdfFontSourceProvider *defaults = NULL;
    QwPdfFontSourceResolution resolution;
    QwPdfFontSourceStats stats;
    QwError error;
    QwStatus status;
    char long_path[2100];
    char dir_a[1024];

    fixture_path(dir_a, sizeof(dir_a), "user_a");
    memset(long_path, 'x', sizeof(long_path) - 1u);
    long_path[sizeof(long_path) - 1u] = '\0';

    qw_pdf_font_source_policy_init(&policy);
    policy.flags = 0x80000000u;
    qw_error_clear(&error);
    status = qw_pdf_font_source_create(&policy, &provider, &error);
    CHECK(status == QW_STATUS_ERR_INVALID_ARGUMENT && provider == NULL &&
              strcmp(error.code, "pdf/font/invalid_argument") == 0,
          "unknown policy flags rejected");
    policy.flags = QW_PDF_FONT_POLICY_DEFAULT;
    policy.struct_size = sizeof(policy) + 8u;
    status = qw_pdf_font_source_create(&policy, &provider, &error);
    CHECK(status == QW_STATUS_ERR_INVALID_ARGUMENT && provider == NULL,
          "mismatched policy struct_size rejected");
    status = qw_pdf_font_source_create(&policy, NULL, &error);
    CHECK(status == QW_STATUS_ERR_INVALID_ARGUMENT,
          "NULL out_provider rejected");
    status = qw_pdf_font_source_create(NULL, &defaults, &error);
    CHECK(status == QW_STATUS_OK && defaults != NULL,
          "NULL policy uses defaults");
    qw_pdf_font_source_destroy(&defaults);

    qw_pdf_font_source_policy_init(&policy);
    CHECK(qw_pdf_font_source_create(&policy, &provider, &error) ==
              QW_STATUS_OK,
          "create provider for argument tests");

    status = qw_pdf_font_source_add_user_dir(provider, NULL, &error);
    CHECK(status == QW_STATUS_ERR_INVALID_ARGUMENT,
          "NULL user dir rejected");
    status = qw_pdf_font_source_add_user_dir(provider, "", &error);
    CHECK(status == QW_STATUS_ERR_INVALID_ARGUMENT, "empty user dir rejected");
    status = qw_pdf_font_source_add_user_dir(provider, long_path, &error);
    CHECK(status == QW_STATUS_ERR_INVALID_ARGUMENT,
          "over-long user dir rejected");
    status = qw_pdf_font_source_add_system_dir(provider, NULL, &error);
    CHECK(status == QW_STATUS_ERR_INVALID_ARGUMENT,
          "NULL system dir rejected");
    CHECK(qw_pdf_font_source_config_generation(provider) == 1u,
          "rejected directory additions do not change generation");

    status = qw_pdf_font_source_set_flags(provider, 0x40u, &error);
    CHECK(status == QW_STATUS_ERR_INVALID_ARGUMENT,
          "unknown flags in set_flags rejected");
    CHECK(qw_pdf_font_source_set_flags(provider, QW_PDF_FONT_POLICY_DEFAULT,
                                       &error) == QW_STATUS_OK,
          "setting the same flags is accepted");
    CHECK(qw_pdf_font_source_config_generation(provider) == 1u,
          "no-op configuration keeps generation");
    CHECK(qw_pdf_font_source_set_system_enabled(NULL, 1, &error) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "set_system_enabled(NULL) rejected");
    CHECK(qw_pdf_font_source_set_deterministic(NULL, 1, &error) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "set_deterministic(NULL) rejected");
    CHECK(qw_pdf_font_source_clear_user_dirs(NULL, &error) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "clear_user_dirs(NULL) rejected");
    CHECK(qw_pdf_font_source_clear_system_dirs(NULL, &error) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "clear_system_dirs(NULL) rejected");
    CHECK(qw_pdf_font_source_prepare(NULL, &error) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "prepare(NULL) rejected");
    CHECK(qw_pdf_font_source_refresh(NULL, &error) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "refresh(NULL) rejected");
    CHECK(qw_pdf_font_source_stats(NULL, &stats) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "stats(NULL) rejected");
    CHECK(qw_pdf_font_source_stats(provider, NULL) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "stats(out=NULL) rejected");
    CHECK(qw_pdf_font_source_config_generation(NULL) == 0u,
          "config_generation(NULL)");
    CHECK(qw_pdf_font_source_diagnostic(NULL, 0u) == NULL,
          "diagnostic(NULL)");
    CHECK(qw_pdf_font_source_diagnostic(provider, 0u) == NULL,
          "diagnostic index out of range");
    qw_pdf_font_source_clear_diagnostics(NULL);
    qw_pdf_font_source_destroy(NULL);

    /* Malformed requests. */
    {
        QwPdfFontSourceRequest request;
        uint32_t cp = 'A';
        uint8_t byte = 0u;
        memset(&resolution, 0, sizeof(resolution));
        status = qw_pdf_font_source_resolve(NULL, &request, &resolution,
                                            &error);
        CHECK(status == QW_STATUS_ERR_INVALID_ARGUMENT,
              "resolve(NULL provider)");
        qw_pdf_font_source_request_init(&request);
        status = qw_pdf_font_source_resolve(provider, &request, NULL, &error);
        CHECK(status == QW_STATUS_ERR_INVALID_ARGUMENT,
              "resolve(NULL out)");
        request.struct_size = 3u;
        status = qw_pdf_font_source_resolve(provider, &request, &resolution,
                                            &error);
        CHECK(status == QW_STATUS_ERR_INVALID_ARGUMENT,
              "bad request struct_size");
        qw_pdf_font_source_request_init(&request);
        request.weight = 1001;
        status = qw_pdf_font_source_resolve(provider, &request, &resolution,
                                            &error);
        CHECK(status == QW_STATUS_ERR_INVALID_ARGUMENT, "bad weight");
        qw_pdf_font_source_request_init(&request);
        request.italic = 2;
        status = qw_pdf_font_source_resolve(provider, &request, &resolution,
                                            &error);
        CHECK(status == QW_STATUS_ERR_INVALID_ARGUMENT, "bad italic");
        qw_pdf_font_source_request_init(&request);
        request.embedded_data = &byte;
        request.embedded_size = 0u;
        status = qw_pdf_font_source_resolve(provider, &request, &resolution,
                                            &error);
        CHECK(status == QW_STATUS_ERR_INVALID_ARGUMENT,
              "embedded pointer with zero size");
        qw_pdf_font_source_request_init(&request);
        request.embedded_data = NULL;
        request.embedded_size = 5u;
        status = qw_pdf_font_source_resolve(provider, &request, &resolution,
                                            &error);
        CHECK(status == QW_STATUS_ERR_INVALID_ARGUMENT,
              "embedded size without pointer");
        qw_pdf_font_source_request_init(&request);
        request.codepoints = NULL;
        request.codepoint_count = 1u;
        status = qw_pdf_font_source_resolve(provider, &request, &resolution,
                                            &error);
        CHECK(status == QW_STATUS_ERR_INVALID_ARGUMENT,
              "code point count without pointer");
        qw_pdf_font_source_request_init(&request);
        request.flags = 0x100u;
        status = qw_pdf_font_source_resolve(provider, &request, &resolution,
                                            &error);
        CHECK(status == QW_STATUS_ERR_INVALID_ARGUMENT,
              "unknown request flags");
        qw_pdf_font_source_request_init(&request);
        request.codepoints = &cp;
        request.codepoint_count = 1048577u;
        status = qw_pdf_font_source_resolve(provider, &request, &resolution,
                                            &error);
        CHECK(status == QW_STATUS_ERR_RESOURCE_LIMIT,
              "oversized code point list rejected");
    }

    /* Empty request: no names, no fallback, nothing to match. */
    status = resolve_simple(provider, NULL, &resolution, &error);
    CHECK(status == QW_STATUS_ERR_UNSUPPORTED &&
              resolution.source == QW_PDF_LAYOUT_FONT_SOURCE_UNRESOLVED,
          "empty request is unresolved");

    /* Face accessors and coverage argument checks. */
    CHECK(qw_pdf_font_source_face_glyph_status(NULL, 'A') ==
              QW_PDF_FONT_GLYPH_UNKNOWN,
          "glyph_status(NULL)");
    CHECK(qw_pdf_font_source_face_has_codepoint(NULL, 'A') == 0,
          "has_codepoint(NULL)");
    CHECK(qw_pdf_font_source_face_mapped_count(NULL) == 0u &&
              qw_pdf_font_source_face_range_count(NULL) == 0u,
          "counts on NULL face");
    CHECK(qw_pdf_font_source_face_range(NULL, 0u, NULL, NULL) == 0,
          "range on NULL face");
    CHECK(qw_pdf_font_source_face_bytes(NULL, NULL) == NULL &&
              qw_pdf_font_source_face_sha256(NULL) == NULL,
          "bytes/sha on NULL face");
    {
        QwPdfFontSourceResolution valid;
        uint32_t cp = 'A';
        status = resolve_simple(provider, "Noto Sans", &valid, &error);
        CHECK(status == QW_STATUS_OK && valid.face != NULL,
              "builtin face for accessor checks");
        CHECK(qw_pdf_font_source_face_coverage(NULL, &cp, 1u, NULL) ==
                  QW_STATUS_ERR_INVALID_ARGUMENT,
              "coverage NULL out");
        {
            QwPdfFontCoverage coverage;
            CHECK(qw_pdf_font_source_face_coverage(NULL, &cp, 1u, &coverage) ==
                      QW_STATUS_ERR_INVALID_ARGUMENT,
                  "coverage NULL face");
            CHECK(qw_pdf_font_source_face_coverage(valid.face, NULL, 1u,
                                                   &coverage) ==
                      QW_STATUS_ERR_INVALID_ARGUMENT,
                  "coverage NULL code points with non-zero count");
            CHECK(qw_pdf_font_source_face_coverage(valid.face, NULL, 0u,
                                                   &coverage) == QW_STATUS_OK &&
                      coverage.covered == 0u,
                  "coverage of an empty list");
            CHECK(qw_pdf_font_source_face_range(valid.face, 999999u, NULL,
                                                NULL) == 0,
                  "out-of-range cmap range query");
            CHECK(qw_pdf_font_source_face_range(valid.face, 0u, NULL, NULL) ==
                      1,
                  "in-range cmap range query");
        }
    }

    /* A directory added that is really a regular file. */
    {
        QwPdfFontSourceProvider *odd = NULL;
        QwPdfFontSourcePolicy local;
        qw_pdf_font_source_policy_init(&local);
        CHECK(qw_pdf_font_source_create(&local, &odd, &error) ==
                  QW_STATUS_OK,
              "create odd-dir provider");
        CHECK(qw_pdf_font_source_add_user_dir(odd, dir_a, &error) ==
                  QW_STATUS_OK,
              "add dir A to odd provider");
        /* Point at an existing file path as if it were a directory. */
        {
            char file_path[1024];
            fixture_path(file_path, sizeof(file_path),
                         "user_a/qw_conflict.ttf");
            CHECK(qw_pdf_font_source_add_user_dir(odd, file_path, &error) ==
                      QW_STATUS_OK,
                  "adding a file path as a directory is accepted lazily");
            CHECK(qw_pdf_font_source_prepare(odd, &error) == QW_STATUS_OK,
                  "prepare tolerates a non-directory path");
            CHECK(diag_has(odd, "pdf/font/dir_missing"),
                  "non-directory path diagnosed as dir_missing");
            status = resolve_simple(odd, "QwConflict", &resolution, &error);
            CHECK(status == QW_STATUS_OK && resolution.face != NULL,
                  "valid directory still resolves");
        }
        qw_pdf_font_source_destroy(&odd);
    }

    qw_pdf_font_source_destroy(&provider);
    CHECK(provider == NULL, "destroy clears provider");
}

static void test_budgets(void)
{
    QwPdfFontSourcePolicy policy;
    QwPdfFontSourceProvider *provider = NULL;
    QwPdfFontSourceResolution resolution;
    QwPdfFontSourceStats stats;
    QwError error;
    char dir_a[1024];
    QwStatus status;

    fixture_path(dir_a, sizeof(dir_a), "user_a");
    qw_error_clear(&error);

    /* max_font_bytes smaller than the fixture files: indexed as too_large. */
    qw_pdf_font_source_policy_init(&policy);
    policy.max_font_bytes = 100u;
    CHECK(qw_pdf_font_source_create(&policy, &provider, &error) ==
              QW_STATUS_OK,
          "create small-font-budget provider");
    CHECK(qw_pdf_font_source_add_user_dir(provider, dir_a, &error) ==
              QW_STATUS_OK,
          "add user dir");
    CHECK(qw_pdf_font_source_prepare(provider, &error) == QW_STATUS_OK,
          "prepare with small budget");
    (void)qw_pdf_font_source_stats(provider, &stats);
    CHECK(stats.files_probed == 2u && stats.faces_indexed == 0u,
          "both fixture files skipped by the byte budget");
    CHECK(diag_has(provider, "pdf/font/too_large"),
          "too_large diagnostic");
    status = resolve_simple(provider, "QwConflict", &resolution, &error);
    CHECK(status == QW_STATUS_ERR_UNSUPPORTED,
          "budget-skipped face is not resolvable");
    CHECK(qw_pdf_font_source_builtin_info("noto-sans-sc") != NULL,
          "builtin manifest still available");
    status = resolve_simple(provider, "Noto Sans SC", &resolution, &error);
    CHECK(status == QW_STATUS_OK &&
              resolution.source == QW_PDF_LAYOUT_FONT_SOURCE_BUILTIN,
          "built-in faces are not subject to the file byte budget");
    qw_pdf_font_source_destroy(&provider);

    /* max_faces == 2: the two built-ins fill the catalog, dirs are cut off. */
    qw_pdf_font_source_policy_init(&policy);
    policy.max_faces = 2u;
    CHECK(qw_pdf_font_source_create(&policy, &provider, &error) ==
              QW_STATUS_OK,
          "create two-face-budget provider");
    CHECK(qw_pdf_font_source_add_user_dir(provider, dir_a, &error) ==
              QW_STATUS_OK,
          "add user dir");
    CHECK(qw_pdf_font_source_prepare(provider, &error) == QW_STATUS_OK,
          "prepare with face budget");
    (void)qw_pdf_font_source_stats(provider, &stats);
    CHECK(stats.builtin_faces == 2u && stats.faces_indexed == 0u,
          "no directory face fits beside the built-ins");
    CHECK(diag_has(provider, "pdf/font/limit"), "limit diagnostic");
    status = resolve_simple(provider, "QwConflict", &resolution, &error);
    CHECK(status == QW_STATUS_ERR_UNSUPPORTED,
          "face over budget is not resolvable");
    qw_pdf_font_source_destroy(&provider);

    /* max_dir_entries == 1 truncates the directory walk with a diagnostic. */
    qw_pdf_font_source_policy_init(&policy);
    policy.max_dir_entries = 1u;
    CHECK(qw_pdf_font_source_create(&policy, &provider, &error) ==
              QW_STATUS_OK,
          "create one-entry-budget provider");
    CHECK(qw_pdf_font_source_add_user_dir(provider, dir_a, &error) ==
              QW_STATUS_OK,
          "add user dir");
    CHECK(qw_pdf_font_source_prepare(provider, &error) == QW_STATUS_OK,
          "prepare with entry budget");
    (void)qw_pdf_font_source_stats(provider, &stats);
    CHECK(stats.files_probed == 1u && stats.faces_indexed == 1u,
          "only one file probed under the entry budget");
    CHECK(diag_has(provider, "pdf/font/limit"),
          "entry budget diagnostic");
    qw_pdf_font_source_destroy(&provider);

    /* Corrupt directory only: every file is diagnosed, resolution fails cleanly. */
    {
        char corrupt_dir[1024];
        fixture_path(corrupt_dir, sizeof(corrupt_dir), "corrupt");
        qw_pdf_font_source_policy_init(&policy);
        CHECK(qw_pdf_font_source_create(&policy, &provider, &error) ==
                  QW_STATUS_OK,
              "create corrupt-only provider");
        CHECK(qw_pdf_font_source_add_user_dir(provider, corrupt_dir,
                                              &error) == QW_STATUS_OK,
              "add corrupt dir");
        CHECK(qw_pdf_font_source_prepare(provider, &error) == QW_STATUS_OK,
              "prepare corrupt dir");
        (void)qw_pdf_font_source_stats(provider, &stats);
        CHECK(stats.files_probed == 5u && stats.faces_indexed == 0u,
              "five corrupt files probed, none indexed");
        CHECK(diag_has(provider, "pdf/font/empty") &&
                  diag_has(provider, "pdf/font/not_font") &&
                  diag_has(provider, "pdf/font/truncated") &&
                  diag_has(provider, "pdf/font/corrupt_cmap") &&
                  diag_has(provider, "pdf/font/corrupt_name"),
              "one diagnostic code per damaged input");
        status = resolve_simple(provider, "Qw Bad Cmap", &resolution, &error);
        CHECK(status == QW_STATUS_ERR_UNSUPPORTED &&
                  resolution.face == NULL &&
                  strcmp(error.code, "pdf/font/not_found") == 0,
              "corrupt face cannot resolve");
        CHECK(diag_has(provider, "pdf/font/no_match"),
              "no_match after corrupt-only catalog");
        qw_pdf_font_source_destroy(&provider);
    }
}

static void test_refresh_and_clear(void)
{
    QwPdfFontSourcePolicy policy;
    QwPdfFontSourceProvider *provider = NULL;
    QwPdfFontSourceResolution resolution;
    QwPdfFontSourceStats stats;
    QwError error;
    QwStatus status;
    uint64_t generation;
    char dir_a[1024];

    fixture_path(dir_a, sizeof(dir_a), "user_a");
    qw_pdf_font_source_policy_init(&policy);
    qw_error_clear(&error);
    CHECK(qw_pdf_font_source_create(&policy, &provider, &error) ==
              QW_STATUS_OK,
          "create refresh provider");
    CHECK(qw_pdf_font_source_add_user_dir(provider, dir_a, &error) ==
              QW_STATUS_OK,
          "add user dir");
    generation = qw_pdf_font_source_config_generation(provider);
    status = resolve_simple(provider, "QwConflict", &resolution, &error);
    CHECK(status == QW_STATUS_OK, "resolve before refresh");
    CHECK(qw_pdf_font_source_refresh(provider, &error) == QW_STATUS_OK,
          "refresh succeeds");
    CHECK(qw_pdf_font_source_config_generation(provider) == generation,
          "refresh keeps configuration and generation");
    (void)qw_pdf_font_source_stats(provider, &stats);
    CHECK(stats.catalog_builds == 1u && stats.faces_indexed == 2u &&
              stats.config_generation == generation,
          "refresh rebuilt the catalog once");
    status = resolve_simple(provider, "QwConflict", &resolution, &error);
    CHECK(status == QW_STATUS_OK, "resolve after refresh");

    /* Diagnostics clear explicitly and are stored per call. */
    qw_pdf_font_source_clear_diagnostics(provider);
    CHECK(qw_pdf_font_source_diagnostic_count(provider) == 0u &&
              qw_pdf_font_source_diagnostic(provider, 0u) == NULL,
          "clear_diagnostics empties the list");
    status = resolve_simple(provider, "Missing Face", &resolution, &error);
    CHECK(status == QW_STATUS_ERR_UNSUPPORTED &&
              qw_pdf_font_source_diagnostic_count(provider) >= 1u,
          "unresolved request records a diagnostic");
    CHECK(diag_has(provider, "pdf/font/no_match"), "no_match recorded");
    qw_pdf_font_source_clear_diagnostics(provider);
    CHECK(qw_pdf_font_source_diagnostic_count(provider) == 0u,
          "diagnostics cleared again");

    /* Missing-only directory: prepare is OK, resolution falls back to builtin. */
    {
        QwPdfFontSourceProvider *missing = NULL;
        char no_dir[1024];
        fixture_path(no_dir, sizeof(no_dir), "no-such-dir");
        qw_pdf_font_source_policy_init(&policy);
        CHECK(qw_pdf_font_source_create(&policy, &missing, &error) ==
                  QW_STATUS_OK,
              "create missing-only provider");
        CHECK(qw_pdf_font_source_add_user_dir(missing, no_dir, &error) ==
                  QW_STATUS_OK,
              "add missing dir");
        CHECK(qw_pdf_font_source_prepare(missing, &error) == QW_STATUS_OK,
              "prepare missing dir");
        (void)qw_pdf_font_source_stats(missing, &stats);
        CHECK(stats.dirs_missing == 1u && stats.files_probed == 0u,
              "missing directory counted");
        CHECK(diag_has(missing, "pdf/font/dir_missing"),
              "dir_missing recorded");
        CHECK(qw_pdf_font_source_diagnostic(missing, 0u) != NULL &&
                  qw_pdf_font_source_diagnostic(missing, 0u)->path != NULL,
              "dir_missing diagnostic carries a path");
        status = resolve_simple(missing, "Noto Sans", &resolution, &error);
        CHECK(status == QW_STATUS_OK &&
                  resolution.source == QW_PDF_LAYOUT_FONT_SOURCE_BUILTIN,
              "builtin still resolves with a missing user directory");
        qw_pdf_font_source_destroy(&missing);
    }

    qw_pdf_font_source_destroy(&provider);
}

int main(void)
{
    test_policy_and_request_defaults();
    test_invalid_arguments();
    test_budgets();
    test_refresh_and_clear();
    printf("pdf_font_source_negative_test: %d checks, %d failures\n", g_checks,
           g_failures);
    return g_failures == 0 ? 0 : 1;
}
