#ifndef QUIREWISE_PDF_PDF_MODEL_H
#define QUIREWISE_PDF_PDF_MODEL_H

/*
 * Public read contract of quirewise-pdf: the PDF object model, page/text
 * extraction, stream decoding and glyph-outline access used by the
 * quirewise-pdf-view, quirewise-pdf-render and quirewise-pdf-raster packages.
 *
 * Model version 2.0.0, ABI 2 (layout, the layout model). The canonical positioned-text
 * contract is the immutable glyph layout snapshot declared in
 * quirewise/pdf/pdf_layout.h (included below, layout model 1.0.0/ABI 1).
 * The QwPdfTextRun / QwPdfPageText / qw_pdf_extract_text* declarations at
 * the bottom of this header are the frozen legacy v1 extraction model kept
 * only so the current N0 view/raster consumers keep compiling and passing;
 * they are not extended, receive no new fields and are not a compatibility
 * layer for the layout snapshot. They are deleted when the snapshot and
 * display-list consumers switch to the layout snapshot (planned PDF model ABI 3). The layout
 * model never falls back to them.
 *
 * This header is installed and is included by quirewise/pdf/pdf.h, which is
 * the single public include for the PDF package. The declarations here are
 * the stable contract for the read side; parser, writer and composition
 * internals remain private to the package.
 *
 * Ownership and lifetime
 * - QwPdfDocument, its QwPdfObj / QwPdfPage graph, and every string or buffer
 *   reachable through them are owned by the document. They stay valid until
 *   qw_pdf_close(), except extracted text and names which live in the
 *   caller-supplied arena until the caller destroys that arena.
 * - Callers must treat QwPdfObj and QwPdfDocument as read-only. Fields that
 *   are exposed exist so consumers can resolve the object graph without
 *   mirroring these structures; do not write through them.
 * - QwPdfCrypt is a read-through snapshot. Permission and session decisions
 *   must use qw_pdf_crypt_session() and qw_pdf_crypt_print_permission().
 * - QwPdfGlyphOutline, QwPdfCffGlyph and QwPdfType1Glyph own malloc buffers
 *   that are released with their matching *_free() function.
 *
 * Versioning and ABI
 * The struct layouts below are part of the quirewise-pdf library ABI (the
 * package version follows quirewise-pdf's version.cmake). Fields may only be
 * added or changed together with the library and its in-tree consumers. The
 * public header is installed so downstream packages compile against the same
 * definitions instead of copying them.
 * Public model version: QW_PDF_MODEL_VERSION_*. Binary-incompatible changes
 * to the public model declarations bump QW_PDF_MODEL_ABI_VERSION; consumers
 * can compare it with qw_pdf_model_abi_version() at runtime. The layout
 * snapshot has its own version/ABI in pdf_layout.h. The layout model is the
 * only module that edits declarations under include/quirewise/pdf/; see the
 * field request rules in pdf_layout.h.
 */

#include <stddef.h>
#include <stdint.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf_layout.h"

#define QW_PDF_MODEL_VERSION_MAJOR 2u
#define QW_PDF_MODEL_VERSION_MINOR 0u
#define QW_PDF_MODEL_VERSION_PATCH 0u
/* Bumped only for binary-incompatible changes to the public PDF model. */
#define QW_PDF_MODEL_ABI_VERSION 2u

#ifdef __cplusplus
extern "C" {
#endif

typedef enum QwPdfKind {
    QW_PDF_NULL = 0,
    QW_PDF_BOOL = 1,
    QW_PDF_INT = 2,
    QW_PDF_REAL = 3,
    QW_PDF_STRING = 4,
    QW_PDF_NAME = 5,
    QW_PDF_ARRAY = 6,
    QW_PDF_DICT = 7,
    QW_PDF_REF = 8,
    QW_PDF_STREAM = 9
} QwPdfKind;

typedef struct QwPdfObj QwPdfObj;

typedef struct QwPdfString {
    uint8_t *data;
    size_t size;
} QwPdfString;

typedef struct QwPdfArray {
    QwPdfObj **items;
    size_t count;
} QwPdfArray;

typedef struct QwPdfDictEntry {
    char *key;
    QwPdfObj *value;
} QwPdfDictEntry;

typedef struct QwPdfDict {
    QwPdfDictEntry *entries;
    size_t count;
} QwPdfDict;

typedef struct QwPdfRefValue {
    long long number;
    long long generation;
} QwPdfRefValue;

typedef struct QwPdfXrefEntry {
    int type;      /* 0 free, 1 in-file, 2 in object stream */
    size_t offset; /* type 1 */
    size_t stream; /* type 2: object stream number */
    size_t index;  /* type 2: index inside the object stream */
    int loaded;    /* type 2: object stream already decoded */
} QwPdfXrefEntry;

/* How the caller authenticated to the Standard security handler.  NONE means
 * there is no authenticated session (unencrypted, locked or wrong password).
 * An owner match grants all permissions; a user match is subject to /P. */
typedef enum QwPdfCryptSession {
    QW_PDF_CRYPT_SESSION_NONE = 0,
    QW_PDF_CRYPT_SESSION_USER = 1,
    QW_PDF_CRYPT_SESSION_OWNER = 2
} QwPdfCryptSession;

/* Effective print permission of the current session.  UNKNOWN is the safe
 * default and must not be treated as ALLOWED. */
typedef enum QwPdfPrintPermission {
    QW_PDF_PRINT_PERMISSION_UNKNOWN = 0,
    QW_PDF_PRINT_PERMISSION_ALLOWED = 1,
    QW_PDF_PRINT_PERMISSION_REDUCED_QUALITY = 2,
    QW_PDF_PRINT_PERMISSION_DENIED = 3
} QwPdfPrintPermission;

typedef struct QwPdfCrypt {
    int active;
    int aes;
    int aes256;
    int unsupported;
    int revision;
    int version;
    int key_size;
    uint8_t key[32];
    long long encrypt_object;
    long long encrypt_generation;
    uint8_t o[48];
    size_t o_size;
    uint8_t u[48];
    size_t u_size;
    uint8_t oe[32];
    size_t oe_size;
    uint8_t ue[32];
    size_t ue_size;
    int32_t permissions;
    int permissions_present;
    QwPdfCryptSession session;
    QwPdfPrintPermission print_permission;
    uint8_t id0[32];
    size_t id0_size;
    int encrypt_metadata;
} QwPdfCrypt;

typedef struct QwPdfPage QwPdfPage;

typedef struct QwPdfDocument {
    QwArena *arena;
    uint8_t *data;
    size_t size;
    QwLimits limits;
    int repair_level;
    QwReport *report;
    void *font_cache;
    void *cmap_cache;

    QwPdfObj **objects;
    size_t object_capacity;
    size_t max_object_seen;

    QwPdfXrefEntry *xref;
    size_t xref_capacity;

    QwPdfObj *trailer;
    QwPdfObj *root;
    QwPdfObj *last_parsed;
    QwPdfObj *info;
    int encrypted;
    QwPdfCrypt crypt;

    QwPdfPage *pages;
    size_t page_count;
    size_t page_capacity;

    int parse_failed;
    size_t repaired_objects;
} QwPdfDocument;

struct QwPdfObj {
    QwPdfKind kind;
    long long object_number;
    long long generation;
    union {
        int boolean;
        long long integer;
        double real;
        QwPdfString string;
        char *name;
        QwPdfArray array;
        QwPdfDict dict;
        QwPdfRefValue ref;
        QwPdfString decrypted_raw; /* QW_PDF_STREAM: before applying filters */
    } value;
    /* Streams keep their dictionary here; kind is QW_PDF_STREAM. */
    QwPdfDict stream_dict;
    uint8_t *stream_data; /* decoded bytes, arena owned; NULL until decoded */
    size_t stream_size;
    int stream_decoded;   /* 1 when stream_data/size are valid */
    size_t stream_offset; /* absolute offset of the raw stream bytes */
    size_t stream_raw_size; /* raw size when /Length was usable, else 0 */
    int stream_length_valid;
};

struct QwPdfPage {
    QwPdfObj *dict;
    QwPdfObj *resources;
    double media_x0;
    double media_y0;
    double media_x1;
    double media_y1;
    int has_crop;
    double crop_x0;
    double crop_y0;
    double crop_x1;
    double crop_y1;
    int rotate;
    QwBuffer content; /* decoded concatenation of the page content streams */
};

typedef struct QwPdfTextRun {
    QwBBox bbox;
    const char *text;      /* UTF-8, arena owned */
    const char *font_name; /* arena owned, may be NULL */
    double font_size;
    uint32_t color;        /* 0xAARRGGBB, 0 = default black */
    int is_image;
    const char *image_name; /* for image placeholders */
    uint32_t image_width;
    uint32_t image_height;
    const uint8_t *image_data;
    size_t image_size;
    const char *image_media_type;
    int flip_x; /* the image CTM mirrors the unit square horizontally */
    int flip_y; /* the image CTM mirrors the unit square vertically */
    double origin_x;
    double origin_y;
    double tm_a;
    double tm_b;
    double tm_c;
    double tm_d;
} QwPdfTextRun;

typedef struct QwPdfPageText {
    QwPdfTextRun *runs;
    size_t run_count;
} QwPdfPageText;

/* Runtime model version/ABI queries (implemented in src/pdf_layout.c). */
QW_API uint32_t qw_pdf_model_abi_version(void);
QW_API const char *qw_pdf_model_version_string(void);

/* Drops the font cache. Fonts cached by the extractor live in the
 * caller-supplied arena, so the owner must clear the cache before that
 * arena is destroyed. */

void qw_pdf_clear_font_cache(QwPdfDocument *document);
int qw_pdf_crypt_ready(const QwPdfDocument *document);
/* NONE when the document is unencrypted, locked or the password was rejected. */
QwPdfCryptSession qw_pdf_crypt_session(const QwPdfDocument *document);
/* ALLOWED for an unencrypted document, UNKNOWN without an authenticated
 * session or when /P/revision cannot be interpreted, and otherwise the
 * effective permission for the authenticated user or owner. */
QwPdfPrintPermission qw_pdf_crypt_print_permission(const QwPdfDocument *document);

/*
 * Same as qw_pdf_open, but a document whose password is missing or wrong opens
 * with QW_STATUS_OK and qw_pdf_crypt_ready() == 0: the object graph and page
 * geometry are readable, page content streams are not decoded. Callers that need
 * pixels must reopen with the password.
 */
int qw_pdf_open_ex(QwSource *source, const QwLimits *limits, int repair_level,
                   const char *password, int allow_locked, QwArena *arena,
                   QwPdfDocument **out_document, QwReport *report);
void qw_pdf_close(QwPdfDocument *document);

size_t qw_pdf_page_count(const QwPdfDocument *document);
int qw_pdf_is_encrypted(const QwPdfDocument *document);
QwPdfObj *qw_pdf_info(QwPdfDocument *document);
const QwPdfPage *qw_pdf_page(const QwPdfDocument *document, size_t index);

/* Follows indirect references; returns NULL for null/missing objects. */
QwPdfObj *qw_pdf_resolve(QwPdfDocument *document, QwPdfObj *object);

QwPdfObj *qw_pdf_dict_get(QwPdfDocument *document, QwPdfObj *dict,
                          const char *key);
QwPdfObj *qw_pdf_array_get(QwPdfDocument *document, QwPdfObj *array,
                           size_t index);

long long qw_pdf_obj_int(QwPdfDocument *document, QwPdfObj *object,
                         long long fallback);
double qw_pdf_obj_number(QwPdfDocument *document, QwPdfObj *object,
                         double fallback);
const char *qw_pdf_obj_name(QwPdfDocument *document, QwPdfObj *object);
/* Decodes a PDF string/name to arena UTF-8 (PDFDocEncoding or UTF-16BE BOM). */
const char *qw_pdf_string_text(QwPdfDocument *document, QwPdfObj *object);

/* Applies the full stream filter chain (Flate, LZW, RunLength, ASCIIHex,
 * ASCII85) with per-stage DecodeParms. */
int qw_pdf_stream_decode(QwPdfDocument *document, QwPdfObj *stream,
                         QwBuffer *out, QwError *error);

/* Applies only the first filter_limit filters, leaving an image codec (DCT,
 * JPX) payload encoded. */
int qw_pdf_stream_decode_partial(QwPdfDocument *document, QwPdfObj *stream,
                                 size_t filter_limit, QwBuffer *out,
                                 QwError *error);

/* Borrowed until document close. Decrypted if needed, filters not applied. */
const uint8_t *qw_pdf_stream_raw(QwPdfDocument *document, QwPdfObj *stream,
                                 size_t *out_size);
QwPdfObj *qw_pdf_stream_dict_get(QwPdfDocument *document, QwPdfObj *stream,
                                 const char *key);

/* Extraction flags for qw_pdf_extract_text_ex(). */
enum {
    /* Do not rasterise Type3 glyphs into image runs. Text runs are unaffected,
     * so text-only consumers skip tens of thousands of tiny PNGs. */
    QW_PDF_TEXT_SKIP_GLYPH_IMAGES = 1u << 0
};

/* Extracts positioned text and image placeholders for one page. */
int qw_pdf_extract_text(QwPdfDocument *document, const QwPdfPage *page,
                        QwArena *arena, QwPdfPageText *text, QwReport *report);

/* Same as qw_pdf_extract_text with explicit flags (0 = current behaviour). */
int qw_pdf_extract_text_ex(QwPdfDocument *document, const QwPdfPage *page,
                           QwArena *arena, QwPdfPageText *text,
                           unsigned flags, QwReport *report);

/* ---- Font glyph outlines -------------------------------------------------
 * Implemented by src/pdf_glyph.c (TrueType) and src/pdf_cff_glyph.c (CFF).
 * Points are in font units; quadratic control points stay off-curve. */

typedef struct QwPdfGlyphOutline {
    int16_t *x;
    int16_t *y;
    uint8_t *on_curve;
    size_t count;
    size_t capacity;
    size_t *contour_end;
    size_t contour_count;
    size_t contour_capacity;
    int16_t x_min;
    int16_t y_min;
    int16_t x_max;
    int16_t y_max;
} QwPdfGlyphOutline;

int qw_pdf_glyph_outline(const uint8_t *font, size_t font_size, uint32_t gid,
                         QwPdfGlyphOutline *outline);
void qw_pdf_glyph_outline_free(QwPdfGlyphOutline *outline);
uint16_t qw_pdf_glyph_units_per_em(const uint8_t *font, size_t font_size);

uint32_t qw_pdf_glyph_gid_for_code(const uint8_t *font, size_t font_size,
                                   uint32_t code);

/* CFF (Type2 charstring) outlines, flattened to polylines by
 * src/pdf_cff_glyph.c. Coordinates are in charstring units; scale by the font
 * matrix (default 0.001) to reach em units. */
typedef struct QwPdfCffGlyph {
    float *x;
    float *y;
    size_t count;
    size_t capacity;
    size_t *contour_end;
    size_t contour_count;
    size_t contour_capacity;
    int16_t units_per_em;
} QwPdfCffGlyph;

uint32_t qw_pdf_cff_glyph_count(const uint8_t *cff, size_t cff_size);
int qw_pdf_cff_glyph_outline(const uint8_t *cff, size_t cff_size, uint32_t gid,
                             QwPdfCffGlyph *glyph);
void qw_pdf_cff_glyph_free(QwPdfCffGlyph *glyph);
int qw_pdf_cff_gid_for_name(const uint8_t *cff, size_t cff_size,
                            const char *name, uint32_t *out_gid);
int qw_pdf_cff_gid_for_cid(const uint8_t *cff, size_t cff_size, uint32_t cid,
                           uint32_t *out_gid);
void qw_pdf_cff_font_matrix(const uint8_t *cff, size_t cff_size, double *a,
                            double *d);
void qw_pdf_cff_font_transform(const uint8_t *cff, size_t cff_size,
                               double matrix[6]);

/* Type 1 (/FontFile) charstring outlines, flattened to polylines by
 * src/font/pdf_type1_glyph.c. Coordinates are in 1/1000 em font units with the
 * y axis up; `contour_end[i]` is the last point index of contour i. */
#define QW_PDF_TYPE1_GLYPHS 1

typedef struct QwPdfType1Glyph {
    float *x;
    float *y;
    size_t count;
    size_t capacity;
    size_t *contour_end;
    size_t contour_count;
    size_t contour_capacity;
    int16_t units_per_em;
} QwPdfType1Glyph;

int qw_pdf_type1_probe(const uint8_t *data, size_t size);
uint32_t qw_pdf_type1_glyph_count(const uint8_t *data, size_t size);
int qw_pdf_type1_gid_for_name(const uint8_t *data, size_t size,
                              const char *name, uint32_t *out_gid);
int qw_pdf_type1_glyph_outline(const uint8_t *data, size_t size, uint32_t gid,
                               QwPdfType1Glyph *glyph);
void qw_pdf_type1_glyph_free(QwPdfType1Glyph *glyph);

/* Maps a simple-font character code to a Unicode scalar using the font's
 * /Encoding (base encoding + /Differences) and /ToUnicode CMap. */
QwStatus qw_pdf_font_code_unicode(QwPdfDocument *document, QwPdfObj *font,
                                  uint32_t code, uint32_t *out_codepoint);

/* Glyph name for a simple-font code: /Differences name, else the base
 * encoding's name for the code's Unicode scalar. */
QwStatus qw_pdf_font_code_glyph_name(QwPdfDocument *document, QwPdfObj *font,
                                     uint32_t code, char *out,
                                     size_t capacity);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_PDF_PDF_MODEL_H */
