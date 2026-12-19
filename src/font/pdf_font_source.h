#ifndef QW_PDF_FONT_SOURCE_H
#define QW_PDF_FONT_SOURCE_H

/*
 * T05 font source and policy module (internal to quirewise-pdf).
 *
 * This module owns the *source* half of K2: which font program a PDF glyph
 * may be drawn with, where that program comes from (embedded program, an
 * explicitly configured user directory, an enabled host system directory, or
 * a built-in asset), and how a missing/substituted/blank character is
 * diagnosed.  Actual substitution choices (standard 14, CJK fallback, glyph
 * mapping) belong to T06; the public document-level configuration ABI belongs
 * to T16.  This header is not installed and has no public ABI promise; it is
 * shared inside the package with the modules that consume it.
 *
 * Resolution order
 * 1. a valid embedded font program supplied by the document (per-glyph
 *    priority: a valid program that maps at least one requested character is
 *    used even when it does not cover every character; callers resolve the
 *    remaining characters as fallback);
 * 2. explicit user directories, in configuration order;
 * 3. host system directories, only when the system source is enabled
 *    (configured directories, else the platform defaults);
 * 4. built-in assets (assets/font.ttf, assets/cjk.ttf), always available.
 *
 * Deterministic mode (QW_PDF_FONT_POLICY_DETERMINISTIC) ignores user and
 * system directories completely and resolves only embedded programs and the
 * built-in assets.  The default policy allows configured user directories
 * but keeps system font access disabled.  System font files are read in
 * place for metadata/bytes; they are never copied into the package.
 *
 * Name matching strips a PDF subset prefix ("ABCDEF+"), folds ASCII case and
 * ignores spaces, hyphens, underscores and dots, then compares the request
 * against every face's family, legacy family, full name, PostScript name and
 * family+style composites.  When several candidates match, style preference
 * (weight/italic request) breaks ties and the earlier candidate in
 * configuration order wins.  Directory entries are walked in a sorted,
 * case-insensitive order, so the same configuration always selects the same
 * face.  Conflicts are reported through diagnostics and resolution.shadowed.
 *
 * Caching and lifetime
 * - A provider owns its catalog, parsed faces and loaded font bytes.  Faces
 *   and their bytes are borrowed from the provider and stay valid until the
 *   next configuration change, qw_pdf_font_source_refresh(), or
 *   qw_pdf_font_source_destroy().
 * - Every effective configuration change bumps config_generation, clears the
 *   catalog/cache and diagnostics, and makes prior face pointers invalid.
 * - Two providers are fully independent: configuration, catalog, cache and
 *   diagnostics never cross handles.
 *
 * Diagnostics use stable tokens ("pdf/font/..."):
 *   pdf/font/dir_missing        configured directory does not exist
 *   pdf/font/dir_unreadable     directory cannot be opened/enumerated
 *   pdf/font/limit              directory/face budget reached, scan truncated
 *   pdf/font/empty              zero-byte font file
 *   pdf/font/too_large          font file exceeds max_font_bytes
 *   pdf/font/unreadable         file cannot be opened or read
 *   pdf/font/not_font           file is not a TrueType/OpenType/TTC program
 *   pdf/font/truncated          sfnt table range points outside the file
 *   pdf/font/corrupt_metrics    head/maxp/hhea invalid or missing
 *   pdf/font/corrupt_name       name table invalid or has no usable family
 *   pdf/font/corrupt_cmap       cmap table invalid or has no Unicode table
 *   pdf/font/corrupt_outline    neither glyf/loca nor CFF/CFF2 present
 *   pdf/font/changed            file size differs from the indexed probe
 *   pdf/font/embedded_corrupt   embedded program is malformed
 *   pdf/font/embedded_not_font  embedded bytes are not a recognised program
 *   pdf/font/embedded_no_coverage  valid embedded program maps none of the
 *                               requested characters; next source is tried
 *   pdf/font/glyph_missing      resolved face lacks N requested characters
 *   pdf/font/no_match           no face matched and no fallback was allowed
 *   pdf/font/no_resources       no candidate face is available at all
 *   pdf/font/conflict           same-name candidates shadowed by source order
 *   pdf/font/fallback           coverage fallback selected a different face
 *   pdf/font/deterministic      deterministic mode ignored user/system dirs
 *   pdf/font/system_disabled    system directories are configured but the
 *                               system source is not enabled
 *   pdf/font/builtin_missing    built-in asset could not be parsed
 *   pdf/font/file_changed       selected file changed since it was indexed
 */

#include <stddef.h>
#include <stdint.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf_layout.h"

#define QW_PDF_FONT_SOURCE_ABI_VERSION 1u

typedef struct QwPdfFontSourceProvider QwPdfFontSourceProvider;
typedef struct QwPdfFontSourceFace QwPdfFontSourceFace;

/* ------------------------------------------------------------- policy --- */

enum {
    QW_PDF_FONT_POLICY_ALLOW_USER_DIRS = 1u << 0,
    QW_PDF_FONT_POLICY_ALLOW_SYSTEM = 1u << 1,
    QW_PDF_FONT_POLICY_DETERMINISTIC = 1u << 2
};

/* Default: configured user directories allowed, system fonts off. */
#define QW_PDF_FONT_POLICY_DEFAULT QW_PDF_FONT_POLICY_ALLOW_USER_DIRS

typedef struct QwPdfFontSourcePolicy {
    size_t struct_size;        /* sizeof(QwPdfFontSourcePolicy) */
    unsigned flags;            /* QW_PDF_FONT_POLICY_* */
    size_t max_font_bytes;     /* 0 = 64 MiB per program */
    size_t max_dir_entries;    /* 0 = 8192 files per configured directory */
    size_t max_faces;          /* 0 = 4096 indexed faces per provider */
    size_t max_dir_depth;      /* 0 = 3 directory levels below each root */
} QwPdfFontSourcePolicy;

void qw_pdf_font_source_policy_init(QwPdfFontSourcePolicy *policy);

QwStatus qw_pdf_font_source_create(const QwPdfFontSourcePolicy *policy,
                                   QwPdfFontSourceProvider **out_provider,
                                   QwError *error);
void qw_pdf_font_source_destroy(QwPdfFontSourceProvider **provider);

/* Configuration.  Every effective change clears caches/diagnostics and bumps
 * the configuration generation; existing face pointers become invalid. */
QwStatus qw_pdf_font_source_set_flags(QwPdfFontSourceProvider *provider,
                                      unsigned flags, QwError *error);
QwStatus qw_pdf_font_source_set_deterministic(
    QwPdfFontSourceProvider *provider, int deterministic, QwError *error);
QwStatus qw_pdf_font_source_set_system_enabled(
    QwPdfFontSourceProvider *provider, int enabled, QwError *error);
QwStatus qw_pdf_font_source_clear_user_dirs(
    QwPdfFontSourceProvider *provider, QwError *error);
QwStatus qw_pdf_font_source_add_user_dir(QwPdfFontSourceProvider *provider,
                                         const char *utf8_path, QwError *error);
QwStatus qw_pdf_font_source_clear_system_dirs(
    QwPdfFontSourceProvider *provider, QwError *error);
QwStatus qw_pdf_font_source_add_system_dir(QwPdfFontSourceProvider *provider,
                                           const char *utf8_path,
                                           QwError *error);
/* Re-reads directories and file bytes; keeps configuration and generation. */
QwStatus qw_pdf_font_source_refresh(QwPdfFontSourceProvider *provider,
                                    QwError *error);
uint64_t qw_pdf_font_source_config_generation(
    const QwPdfFontSourceProvider *provider);

/* Builds the catalog now so directory diagnostics can be inspected before
 * the first resolution.  Resolution also builds it lazily. */
QwStatus qw_pdf_font_source_prepare(QwPdfFontSourceProvider *provider,
                                    QwError *error);

typedef struct QwPdfFontSourceStats {
    size_t struct_size;
    uint64_t config_generation;
    size_t catalog_builds;   /* scans of the configured sources */
    size_t dirs_scanned;     /* directories opened and enumerated */
    size_t dirs_missing;     /* configured directories that did not open */
    size_t files_probed;     /* font-extension files inspected as fonts */
    size_t faces_indexed;    /* directory faces in the current catalog */
    size_t builtin_faces;    /* built-in faces in the current catalog */
    size_t resolve_calls;
    size_t cache_hits;       /* resolution served by an already-loaded face */
    size_t cache_misses;     /* resolution that parsed/loaded a new face */
    size_t bytes_loaded;     /* bytes loaded for selected file/embedded faces */
    size_t diagnostics;
} QwPdfFontSourceStats;

QwStatus qw_pdf_font_source_stats(const QwPdfFontSourceProvider *provider,
                                  QwPdfFontSourceStats *out);

/* -------------------------------------------------------- diagnostics --- */

typedef enum QwPdfFontSeverity {
    QW_PDF_FONT_SEVERITY_INFO = 0,
    QW_PDF_FONT_SEVERITY_WARNING = 1,
    QW_PDF_FONT_SEVERITY_ERROR = 2
} QwPdfFontSeverity;

typedef struct QwPdfFontDiagnostic {
    QwPdfFontSeverity severity;
    const char *code;    /* stable token, "pdf/font/..." */
    const char *message; /* UTF-8, provider owned */
    const char *path;    /* UTF-8 or NULL, provider owned */
} QwPdfFontDiagnostic;

size_t qw_pdf_font_source_diagnostic_count(
    const QwPdfFontSourceProvider *provider);
const QwPdfFontDiagnostic *qw_pdf_font_source_diagnostic(
    const QwPdfFontSourceProvider *provider, size_t index);
void qw_pdf_font_source_clear_diagnostics(QwPdfFontSourceProvider *provider);

/* ------------------------------------------------------------- builtin --- */

typedef struct QwPdfFontBuiltinInfo {
    const char *id;          /* "noto-sans", "noto-sans-sc" */
    const char *family;      /* typographic family */
    const char *subfamily;   /* typographic subfamily */
    const char *source_file; /* "assets/font.ttf", "assets/cjk.ttf" */
    const char *sha256;      /* lowercase hex of the asset bytes */
    const char *license_id;  /* "OFL-1.1" */
    const char *copyright;   /* copyright notice carried in the asset */
    unsigned weight_class;   /* OS/2 usWeightClass as stored in the asset */
    unsigned units_per_em;
    unsigned glyph_count;
    size_t byte_size;
    int variable;
} QwPdfFontBuiltinInfo;

const QwPdfFontBuiltinInfo *qw_pdf_font_source_builtin_list(
    size_t *out_count);
const QwPdfFontBuiltinInfo *qw_pdf_font_source_builtin_info(const char *id);

/* ----------------------------------------------------------------- face --- */

typedef enum QwPdfFontOutlineFormat {
    QW_PDF_FONT_OUTLINE_UNKNOWN = 0,
    QW_PDF_FONT_OUTLINE_TRUETYPE = 1,
    QW_PDF_FONT_OUTLINE_CFF = 2,
    QW_PDF_FONT_OUTLINE_CFF2 = 3,
    /* Bare CFF or Type1 embedded program: bytes are valid for the existing
     * outline readers, but T05 cannot introspect a cmap for it. */
    QW_PDF_FONT_OUTLINE_OPAQUE_EMBEDDED = 4
} QwPdfFontOutlineFormat;

typedef enum QwPdfFontGlyphStatus {
    QW_PDF_FONT_GLYPH_UNKNOWN = 0,   /* opaque program: coverage unknown */
    QW_PDF_FONT_GLYPH_MISSING = 1,   /* non-whitespace code point unmapped */
    QW_PDF_FONT_GLYPH_MAPPED = 2,    /* mapped to a non-.notdef glyph */
    QW_PDF_FONT_GLYPH_WHITESPACE_MAPPED = 3,   /* real blank with a glyph */
    QW_PDF_FONT_GLYPH_WHITESPACE_UNMAPPED = 4 /* real blank, no glyph needed */
} QwPdfFontGlyphStatus;

/* Read-only face record owned by the provider. */
struct QwPdfFontSourceFace {
    void *owner;                   /* the provider that owns this face */
    QwPdfLayoutFontSource origin;  /* EMBEDDED/USER_DIRECTORY/SYSTEM/BUILTIN */
    const QwPdfFontBuiltinInfo *builtin; /* non-NULL for built-in assets */
    char *family;                  /* typographic family (name 16, else 1) */
    char *family_legacy;           /* name ID 1 when different, else NULL */
    char *subfamily;               /* typographic subfamily (17, else 2) */
    char *subfamily_legacy;        /* name ID 2 when different, else NULL */
    char *full_name;               /* name ID 4 */
    char *postscript_name;         /* name ID 6 */
    char *copyright;               /* name ID 0, may be NULL */
    char *license;                 /* name ID 13, may be NULL */
    char *path;                    /* NULL for built-in and embedded faces */
    char *sha256;                  /* lazy lowercase hex, may be NULL on OOM */
    unsigned face_index;           /* index inside a TTC, else 0 */
    unsigned weight;               /* OS/2 usWeightClass, 400 when absent */
    int italic;
    int bold;
    int monospace;
    int variable;
    int symbolic;                  /* symbol cmap (3,0) with no Unicode cmap */
    unsigned units_per_em;         /* 0 when unknown (opaque embedded) */
    unsigned glyph_count;          /* 0 when unknown (opaque embedded) */
    unsigned fs_type;              /* OS/2 fsType embedding restriction bits */
    QwPdfFontOutlineFormat outline;
    int coverage_known;            /* 0 for opaque embedded programs */
    uint32_t *range_first;         /* sorted, merged inclusive cmap ranges */
    uint32_t *range_last;
    size_t range_count;
    uint32_t mapped_count;         /* codepoints mapped to a non-zero glyph */
    const uint8_t *bytes;          /* borrowed font program bytes */
    size_t bytes_size;
    uint64_t indexed_size;         /* program size at probe time */
    int bytes_owned;
    int loaded;
};

/* True for the Unicode whitespace characters T05 treats as blanks: real
 * whitespace mapped by the face is a blank, not a missing glyph. */
int qw_pdf_font_source_is_whitespace(uint32_t codepoint);

QwPdfFontGlyphStatus qw_pdf_font_source_face_glyph_status(
    const QwPdfFontSourceFace *face, uint32_t codepoint);
int qw_pdf_font_source_face_has_codepoint(const QwPdfFontSourceFace *face,
                                          uint32_t codepoint);
uint32_t qw_pdf_font_source_face_mapped_count(const QwPdfFontSourceFace *face);
size_t qw_pdf_font_source_face_range_count(const QwPdfFontSourceFace *face);
int qw_pdf_font_source_face_range(const QwPdfFontSourceFace *face,
                                  size_t index, uint32_t *out_first,
                                  uint32_t *out_last);
/* Borrowed program bytes; loads the file on first use.  NULL when the file
 * changed since indexing or cannot be read (see diagnostics). */
const uint8_t *qw_pdf_font_source_face_bytes(const QwPdfFontSourceFace *face,
                                             size_t *out_size);
/* Lowercase SHA-256 of the program bytes; computed on first use. */
const char *qw_pdf_font_source_face_sha256(const QwPdfFontSourceFace *face);

typedef struct QwPdfFontCoverage {
    size_t struct_size;
    size_t covered;             /* MAPPED + WHITESPACE_MAPPED */
    size_t whitespace;          /* WHITESPACE_MAPPED */
    size_t unmapped_whitespace; /* WHITESPACE_UNMAPPED */
    size_t missing;             /* MISSING (non-whitespace) */
    size_t unknown;             /* opaque program */
} QwPdfFontCoverage;

QwStatus qw_pdf_font_source_face_coverage(const QwPdfFontSourceFace *face,
                                          const uint32_t *codepoints,
                                          size_t count,
                                          QwPdfFontCoverage *out);

/* ----------------------------------------------------------- resolution --- */

enum {
    /* When no face matches the requested names, pick the best-covered face
     * in source order instead of resolving to UNRESOLVED. */
    QW_PDF_FONT_REQUEST_ALLOW_FALLBACK = 1u << 0
};

typedef struct QwPdfFontSourceRequest {
    size_t struct_size;        /* sizeof(QwPdfFontSourceRequest) */
    const char *family_name;   /* requested family, optional */
    const char *base_name;     /* PDF /BaseFont (subset prefix tolerated) */
    int weight;                /* 0 = unspecified, else 100..900 */
    int italic;                /* -1 = unspecified, 0 = upright, 1 = italic */
    unsigned flags;            /* QW_PDF_FONT_REQUEST_* */
    const uint8_t *embedded_data; /* embedded font program, optional */
    size_t embedded_size;
    const uint32_t *codepoints;   /* characters to cover, optional */
    size_t codepoint_count;
} QwPdfFontSourceRequest;

void qw_pdf_font_source_request_init(QwPdfFontSourceRequest *request);

typedef enum QwPdfFontMatchKind {
    QW_PDF_FONT_MATCH_NONE = 0,
    QW_PDF_FONT_MATCH_EMBEDDED = 1,
    QW_PDF_FONT_MATCH_NAME = 2,
    QW_PDF_FONT_MATCH_COVERAGE = 3
} QwPdfFontMatchKind;

typedef struct QwPdfFontSourceResolution {
    size_t struct_size;
    QwPdfLayoutFontSource source;  /* actual face origin; UNRESOLVED on failure */
    QwPdfFontMatchKind match;
    QwPdfFontSourceFace *face;     /* provider owned; NULL when UNRESOLVED */
    int used_embedded;             /* the document's program was selected */
    int fallback;                  /* selected by coverage, not by name */
    int substituted;               /* request named a face that was not used */
    size_t shadowed;               /* same-name candidates skipped by order */
    QwPdfFontCoverage coverage;    /* coverage of request.codepoints */
    char chosen_family[128];
    char chosen_subfamily[128];
    char chosen_path[512];         /* empty for built-in/embedded */
} QwPdfFontSourceResolution;

/*
 * Resolves one font request.  Returns QW_STATUS_OK with a resolution when a
 * face was selected; returns QW_STATUS_ERR_UNSUPPORTED (error code
 * "pdf/font/not_found") with resolution.source == UNRESOLVED and the coverage
 * counts filled when nothing could be selected.  Diagnostics explain why
 * (missing directory, corrupt file, embedded program rejected, no match).
 */
QwStatus qw_pdf_font_source_resolve(QwPdfFontSourceProvider *provider,
                                    const QwPdfFontSourceRequest *request,
                                    QwPdfFontSourceResolution *out_resolution,
                                    QwError *error);

/* K1 QwPdfLayoutFont.source recommendation for a resolution: SUBSTITUTE when
 * a different face was selected for a named request, otherwise the actual
 * origin.  T06 keeps the origin (resolution.source) for traceability. */
QwPdfLayoutFontSource qw_pdf_font_source_layout_source(
    const QwPdfFontSourceResolution *resolution);

#endif /* QW_PDF_FONT_SOURCE_H */
