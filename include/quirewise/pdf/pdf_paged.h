#ifndef QUIREWISE_PDF_PDF_PAGED_H
#define QUIREWISE_PDF_PDF_PAGED_H

/*
 * Quirewise::PdfPaged - optional on-demand PDF page project (ABI 3).
 *
 * Built only with QUIREWISE_PDF_BUILD_PAGED=ON (default OFF). It packages a
 * PDF's legacy extracted page content into a QWP 1.0 container from
 * quirewise-ir and exposes page-count, single-page reads, resource-preserving
 * image replacement and deterministic copy-on-write save. The installed
 * interface target links Quirewise::Pdf and Quirewise::Ir; IR has no reverse
 * dependency on PDF.
 *
 * Page schema v2.0 (QPDFPG02)
 * ---------------------------
 * A QWP page payload is one complete, independently checksummed page.
 * All integers are little-endian; doubles are IEEE-754 binary64.
 *
 *   112-byte header:
 *     offset  size  field
 *     0       8     magic bytes "QPDFPG02"
 *     8       2     major = 2
 *     10      2     minor = 0
 *     12      4     header_bytes = 112
 *     16      4     zero-based page_index
 *     20      4     run_count (all ordered text + image runs)
 *     24      4     flags (bit 0: crop_box present; bit 1: fallback page)
 *     28      4     rotate (signed PDF page rotation)
 *     32      32    media_box: x0, y0, x1, y1
 *     64      32    crop_box: x0, y0, x1, y1 (zero when absent)
 *     96      4     text_run_count
 *     100     4     image_run_count
 *     104     4     fallback_reason_length (0 unless a fallback page)
 *     108     4     reserved (must be 0)
 *
 *   A normal page then has run_count records in legacy extraction order. The
 *   first 56 bytes are a common prefix:
 *     offset  size  field
 *     0       32    bbox: x0, y0, x1, y1
 *     32      8     text: font_size; image: reserved 0
 *     40      4     text: color; image: color (0 if absent)
 *     44      4     text: font_name_length; image: image_name_length
 *     48      4     text: text_length; image: media_type_length
 *     52      4     run flags (bit 0 set = image run; no other bits)
 *
 *   For a text run (flags bit 0 clear), the prefix is followed by:
 *     56      font_name_length bytes (UTF-8, not NUL terminated)
 *     ...     text_length bytes (UTF-8, not NUL terminated)
 *
 *   For an image run (flags bit 0 set), the prefix is followed by a 16-byte
 *   extension, for a 72-byte header total:
 *     56      4     image_width (pixels)
 *     60      4     image_height (pixels)
 *     64      4     resource_id (positive QWP resource id)
 *     68      4     reserved (must be 0)
 *     ...     image_name_length bytes, then media_type_length bytes
 *
 *   Image bytes are opaque encoded payloads (for example PNG, JPEG or JP2)
 *   stored as QWP resources with resource type 2. qw_pdf_paged_build() adds
 *   each (type, bytes) payload to QWP once; identical placements across a page
 *   or pages refer to the same resource id. The builder also deduplicates the
 *   resource table for 1/10/100 placements of one encoded image. A reader
 *   copies the requested page's resource bytes into its owned snapshot.
 *
 *   A fallback page has run_count/text_run_count/image_run_count = 0,
 *   flags bit 1 set, and fallback_reason_length bytes of UTF-8 reason after
 *   the 112-byte header. It is the sole page representation: no partial text
 *   or image subset of that page is exposed. A caller must treat the whole
 *   page as unsupported and use its existing PDF fallback. qw_pdf_paged_build()
 *   records a warning per fallback page and increments fallback_pages rather
 *   than silently dropping content.
 *
 * Legacy schema v1.0 ("QPDFPG01", 96-byte header, text runs only) remains
 * readable. New builds emit v2.0. The legacy extractor's coverage is still
 * what this schema stores: text runs and the image/PNG payloads it produces
 * for real images, image masks, shading, patterns, vector paint and Type3
 * glyph images. It is not a native PDF content-stream or font-embedding
 * replacement; annotations, optional content, tagged structure and full
 * native vector/font reconstruction are outside this positioned-content
 * project. Raw image media types are carried through as opaque bytes.
 *
 * Optional page raster (ABI 3, still page schema QPDFPG02 2.0)
 * ------------------------------------------------------------
 * A caller that already has a trusted full-page rasterizer may attach one
 * captured RGBA8 surface to a page (including a fallback page) with
 * qw_pdf_paged_attach_render(). It is stored as QWP resource type 3 and as an
 * extra page dependency; the page payload bytes/schema do not change (run
 * counts still describe only positioned text/image content). A reader loads
 * that dependency through the same bounded resource cache and copies it into
 * the owned page snapshot; qw_pdf_paged_page_render() exposes it directly, with
 * no PDF/SDK renderer dependency in this library. The optional surface is an
 * opaque captured raster, not a font/vector reconstruction from text runs:
 * callers choose the scale and purpose and must not assume QPDFPG02 pages carry
 * one. ABI 2 packages/pages without the dependency continue to open and read.
 *
 * Resource type 3 payload layout ("QPDFRD01", 40-byte header + top-down RGBA8
 * pixels at scale = device pixels per PDF point):
 *   0   8   magic "QPDFRD01"
 *   8   2   major = 1
 *   10  2   minor = 0
 *   12  4   header_bytes = 40
 *   16  4   width in pixels (> 0)
 *   20  4   height in pixels (> 0)
 *   24  4   pixel_format = 1 (RGBA8, 4 bytes/pixel, no row padding)
 *   28  4   purpose: 0 unspecified, 1 view, 2 print
 *   32  8   IEEE-754 binary64 finite scale > 0
 *   40  ... width*height*4 bytes, top-down rows, R,G,B,A
 * One page has at most one type-3 dependency. Page payload resource-id fields
 * still reference only type-2 encoded images.
 *
 * On-demand behavior and ownership
 * --------------------------------
 * Open reads only the QWP header and index. It never loads page payloads or
 * resources. qw_pdf_paged_page_count() is a pure metadata query. A successful
 * qw_pdf_paged_read_page() loads/checksums that page, decodes its text/image
 * runs in order, copies each referenced resource and only then reports the
 * page through the decode callback. A cached payload is still decoded into a
 * fresh snapshot and reported once. A failed read leaves old snapshots intact.
 * Page snapshots own all runs, strings and image bytes and remain valid after
 * later reads, edits to the package, cache eviction, failures or close.
 *
 * qw_pdf_paged_replace_image() adds/reuses one encoded resource in the QWP
 * document and replaces only the target page payload/dependencies; QWP
 * invalidates only that page's cache and counts one replaced/reencoded page.
 * qw_pdf_paged_save() writes clean pages as raw copies from the original
 * reader and dirty pages from edited bytes. Old snapshots never change.
 *
 * Packages are single-threaded; independent packages are independent. With
 * open_memory(), the caller keeps input bytes alive and unchanged until close;
 * open_file() owns its handle. A QwBuffer returned by build/save is initialized
 * on entry and released by the caller with qw_buffer_free().
 */

#include "quirewise/core/core.h"

#ifdef __cplusplus
extern "C" {
#endif

#define QW_PDF_PAGED_ABI_VERSION 3u
#define QW_PDF_PAGED_PAGE_MAGIC "QPDFPG02"
#define QW_PDF_PAGED_PAGE_MAJOR 2u
#define QW_PDF_PAGED_PAGE_MINOR 0u
#define QW_PDF_PAGED_PAGE_HEADER_BYTES 112u
#define QW_PDF_PAGED_PAGE_V1_MAGIC "QPDFPG01"
#define QW_PDF_PAGED_PAGE_V1_HEADER_BYTES 96u
#define QW_PDF_PAGED_RUN_HEADER_BYTES 56u
#define QW_PDF_PAGED_IMAGE_RUN_HEADER_BYTES 72u
#define QW_PDF_PAGED_PAGE_FLAG_CROP_BOX 0x00000001u
#define QW_PDF_PAGED_PAGE_FLAG_FALLBACK 0x00000002u
#define QW_PDF_PAGED_RUN_FLAG_IMAGE 0x00000001u
#define QW_PDF_PAGED_RESOURCE_TYPE_IMAGE 2u
#define QW_PDF_PAGED_DEFAULT_MAX_PAGE_BYTES (UINT64_C(16) * 1024u * 1024u)
#define QW_PDF_PAGED_RESOURCE_TYPE_RENDER 3u
#define QW_PDF_PAGED_RENDER_MAGIC "QPDFRD01"
#define QW_PDF_PAGED_RENDER_MAJOR 1u
#define QW_PDF_PAGED_RENDER_MINOR 0u
#define QW_PDF_PAGED_RENDER_HEADER_BYTES 40u
#define QW_PDF_PAGED_RENDER_FORMAT_RGBA8 1u
#define QW_PDF_PAGED_DEFAULT_MAX_RENDER_BYTES \
    (UINT64_C(256) * 1024u * 1024u)

typedef struct QwPdfPagedPackage QwPdfPagedPackage;
typedef struct QwPdfPagedPage QwPdfPagedPage;

typedef void (*QwPdfPagedPageDecodedFn)(void *user_data, uint32_t page_index,
                                        uint64_t payload_bytes);

typedef struct QwPdfPagedBuildOptions {
    uint32_t struct_size;       /* sizeof(QwPdfPagedBuildOptions) or larger */
    uint32_t abi_version;       /* QW_PDF_PAGED_ABI_VERSION */
    uint32_t flags;             /* must be 0 */
    uint32_t reserved;          /* must be 0 */
    uint64_t max_page_bytes;    /* 0 selects QW_PDF_PAGED_DEFAULT_MAX_PAGE_BYTES */
    uint64_t memory_limit;      /* QWP builder context limit; 0 = unlimited */
    const QwLimits *pdf_limits; /* optional limits for opening the source PDF */
} QwPdfPagedBuildOptions;

#define QW_PDF_PAGED_BUILD_OPTIONS_INIT                                      \
    { (uint32_t)sizeof(QwPdfPagedBuildOptions), QW_PDF_PAGED_ABI_VERSION,   \
      0u, 0u, 0u, 0u, NULL }

typedef struct QwPdfPagedOpenOptions {
    uint32_t struct_size;       /* sizeof(QwPdfPagedOpenOptions) or larger */
    uint32_t abi_version;       /* QW_PDF_PAGED_ABI_VERSION */
    uint32_t flags;             /* must be 0 */
    uint32_t reserved;          /* must be 0 */
    uint64_t max_page_bytes;    /* 0 selects QW_PDF_PAGED_DEFAULT_MAX_PAGE_BYTES */
    uint64_t memory_limit;      /* QWP context limit; 0 = unlimited */
    QwPdfPagedPageDecodedFn on_page_decoded; /* optional success observer */
    void *decode_user_data;     /* passed unchanged to on_page_decoded */
} QwPdfPagedOpenOptions;

#define QW_PDF_PAGED_OPEN_OPTIONS_INIT                                       \
    { (uint32_t)sizeof(QwPdfPagedOpenOptions), QW_PDF_PAGED_ABI_VERSION,    \
      0u, 0u, 0u, 0u, NULL, NULL }

typedef struct QwPdfPagedBuildStats {
    uint32_t pages;
    uint32_t resources;          /* unique QWP resources after deduplication */
    uint32_t fallback_pages;
    uint64_t text_runs;
    uint64_t image_runs;         /* placements, not unique payloads */
    uint64_t text_bytes;         /* UTF-8 text bytes across all pages */
    uint64_t payload_bytes;      /* sum of page payload sizes */
    uint64_t package_bytes;
    uint64_t duplicate_resources;/* builder add hits returning an existing id */
} QwPdfPagedBuildStats;

typedef struct QwPdfPagedStats {
    uint32_t page_count;
    uint32_t resource_count;
    uint64_t package_bytes;
    uint64_t index_bytes_read;    /* header + index bytes read by open */
    uint64_t bytes_read;          /* cumulative bytes requested through QWP */
    uint64_t page_bytes_loaded;   /* verified page payload bytes */
    uint64_t resource_bytes_loaded; /* verified resource payload bytes */
    uint64_t pages_loaded;        /* page payload loads (miss + bypass) */
    uint64_t resources_loaded;    /* resource payload loads (miss + bypass) */
    uint64_t pages_decoded;       /* successful product snapshot decodes */
    uint64_t pages_failed;        /* failed read_page attempts */
    uint64_t range_rejections;
    uint64_t budget_rejections;
    uint64_t corrupt_rejections;
    uint64_t cache_hits;          /* page + resource cache hits */
    uint64_t cache_misses;        /* page + resource cache misses */
    uint64_t cache_evictions;
    uint64_t cache_page_bytes;
    uint64_t cache_page_entries;
    uint64_t cache_resource_bytes;
    uint64_t cache_resource_entries;
    uint64_t pages_reencoded;     /* dirty pages written by save */
    uint64_t pages_copied_on_save;/* clean raw pages copied by save */
    uint64_t resources_added;     /* add-resource calls that appended */
    uint64_t resources_written_on_save;
    uint64_t pages_replaced;
    uint64_t bytes_written;       /* bytes emitted by the last/all saves */
} QwPdfPagedStats;

#define QW_PDF_PAGED_RUN_TEXT 1u
#define QW_PDF_PAGED_RUN_IMAGE 2u

typedef struct QwPdfPagedRunRef {
    uint32_t kind;             /* QW_PDF_PAGED_RUN_TEXT or _IMAGE */
    uint32_t index;            /* index in page_run()/page_image() */
} QwPdfPagedRunRef;

typedef struct QwPdfPagedPageInfo {
    uint32_t page_index;
    uint32_t page_revision;
    uint32_t run_count;        /* all ordered text + image runs */
    uint32_t text_run_count;
    uint32_t image_run_count;
    uint32_t has_crop_box;
    uint32_t is_fallback;
    int32_t rotate;
    uint32_t render_resource_id; /* 0 = no captured raster for this page */
    uint64_t payload_bytes;
    double media_box[4];       /* x0, y0, x1, y1 in PDF points */
    double crop_box[4];        /* x0, y0, x1, y1; zero when absent */
} QwPdfPagedPageInfo;

typedef enum QwPdfPagedRenderPurpose {
    QW_PDF_PAGED_RENDER_PURPOSE_UNSPECIFIED = 0,
    QW_PDF_PAGED_RENDER_PURPOSE_VIEW = 1,
    QW_PDF_PAGED_RENDER_PURPOSE_PRINT = 2
} QwPdfPagedRenderPurpose;

typedef struct QwPdfPagedRender {
    uint32_t width;
    uint32_t height;
    uint32_t pixel_format; /* QW_PDF_PAGED_RENDER_FORMAT_RGBA8 */
    uint32_t resource_id;
    uint32_t purpose;      /* QwPdfPagedRenderPurpose */
    double scale;          /* device pixels per PDF point */
    const uint8_t *pixels; /* owned by the page snapshot; NULL when absent */
    size_t pixel_bytes;    /* width * height * 4, or 0 when absent */
} QwPdfPagedRender;

typedef struct QwPdfPagedTextRun {
    double bbox[4];            /* x0, y0, x1, y1 in PDF points */
    double font_size;
    uint32_t color;            /* 0xAARRGGBB; 0 = default black */
    uint32_t flags;            /* reserved, 0 */
    const char *text;          /* owned by the page snapshot, NUL terminated */
    size_t text_length;        /* UTF-8 bytes, excluding the terminator */
    const char *font_name;     /* optional, NUL terminated; NULL when absent */
} QwPdfPagedTextRun;

typedef struct QwPdfPagedImageRun {
    double bbox[4];            /* x0, y0, x1, y1 in PDF points */
    uint32_t image_width;      /* source pixel width */
    uint32_t image_height;     /* source pixel height */
    uint32_t color;            /* paint color from the legacy extractor */
    uint32_t resource_id;      /* QWP resource id; payload is owned by page */
    const char *image_name;    /* optional, NUL terminated; NULL when absent */
    const char *media_type;    /* required encoded media type, e.g. image/png */
    const uint8_t *image_data; /* owned encoded bytes, valid for page life */
    size_t image_size;
} QwPdfPagedImageRun;

QW_API uint32_t qw_pdf_paged_abi_version(void);

/*
 * Builds a deterministic revision-1 QWP package (schema QPDFPG02 2.0) from a
 * complete PDF byte buffer. Source pages are decoded page by page; packaging
 * cost is explicit and is not part of open/read. Each extracted image run is
 * stored as an opaque encoded QWP resource; identical encoded bytes reuse one
 * resource across all placements and pages. On success out_project is owned by
 * the caller (qw_buffer_free); on failure it is empty. out_stats may be NULL.
 *
 * A page containing an image run without a supported media type/payload (or
 * otherwise non-representable run) is emitted as a whole-page fallback marker:
 * the build still succeeds, report receives one pdf/paged_page_fallback warning
 * per such page, and fallback_pages is incremented. Never drops that page's
 * remaining text/image runs silently.
 *
 * Stable report codes include:
 *   pdf/paged_invalid_argument        NULL argument or bad options/ABI
 *   pdf/paged_page_budget             encoded page exceeds max_page_bytes
 *   pdf/paged_page_fallback           warning: whole page marked fallback
 *   pdf/paged_build_limit             QWP builder memory/count limit
 *   pdf/paged_build_failed            QWP builder failure (other status)
 * plus ordinary PDF-open/extraction errors and internal/out_of_memory.
 */
QW_API QwStatus qw_pdf_paged_build(const uint8_t *pdf_data, size_t pdf_size,
                                   const QwPdfPagedBuildOptions *options,
                                   QwBuffer *out_project,
                                   QwPdfPagedBuildStats *out_stats,
                                   QwReport *report);

/*
 * Opens a QWP package. Only header and index are read. On failure *out_package
 * is NULL. QWP default bounded page/resource caches apply (8 MiB and 64 entries
 * each). Legacy QPDFPG01 v1.0 pages remain readable alongside v2.0 pages.
 */
QW_API QwStatus qw_pdf_paged_open_file(const char *utf8_path,
                                       const QwPdfPagedOpenOptions *options,
                                       QwPdfPagedPackage **out_package,
                                       QwReport *report);
QW_API QwStatus qw_pdf_paged_open_memory(const uint8_t *data, size_t size,
                                         const QwPdfPagedOpenOptions *options,
                                         QwPdfPagedPackage **out_package,
                                         QwReport *report);
QW_API void qw_pdf_paged_close(QwPdfPagedPackage *package);

/* Pure metadata query; never loads or decodes a page. NULL returns 0. */
QW_API uint32_t qw_pdf_paged_page_count(const QwPdfPagedPackage *package);

/*
 * Loads, checksums and decodes exactly one zero-based page. On failure
 * *out_page is NULL and old snapshots are untouched. Image payloads referenced
 * by that page are loaded through QWP's resource cache and copied into the
 * snapshot only after the page schema itself validates. For fallback pages the
 * call succeeds with zero runs and info.is_fallback set; use
 * qw_pdf_paged_page_fallback_reason().
 *
 * Errors in report when non-NULL:
 *   pdf/paged_invalid_argument     NULL package/out_page or bad options
 *   pdf/paged_page_out_of_range    page_index >= page_count
 *   pdf/paged_page_budget          indexed payload exceeds max_page_bytes;
 *                                  rejected before any payload read
 *   pdf/paged_page_corrupt         QWP payload/resource CRC or schema failure
 *   pdf/paged_page_truncated       payload/resource shorter than schema needs
 *   pdf/paged_page_unsupported     payload version/schema is not supported
 *   pdf/paged_load_failed          other QWP load failure
 * Callback pages are recorded only after full payload+resource validation.
 */
QW_API QwStatus qw_pdf_paged_read_page(QwPdfPagedPackage *package,
                                       uint32_t page_index,
                                       QwPdfPagedPage **out_page,
                                       QwReport *report);

QW_API QwStatus qw_pdf_paged_page_info(const QwPdfPagedPage *page,
                                       QwPdfPagedPageInfo *out_info);
/* Text runs are indexed separately from image runs. Borrowed for page life. */
QW_API const QwPdfPagedTextRun *qw_pdf_paged_page_run(
    const QwPdfPagedPage *page, size_t index);
QW_API const QwPdfPagedImageRun *qw_pdf_paged_page_image(
    const QwPdfPagedPage *page, size_t index);
/*
 * Exact legacy extraction order: an array of run_count borrowed references,
 * each selecting qw_pdf_paged_page_run(ref->index) for TEXT or
 * qw_pdf_paged_page_image(ref->index) for IMAGE. *out_count is run_count.
 * Returns NULL for a NULL page; for a page with zero runs *out_count is 0 and
 * the return value may be NULL.
 */
QW_API const QwPdfPagedRunRef *qw_pdf_paged_page_order(
    const QwPdfPagedPage *page, size_t *out_count);
/* Whole-page fallback reason, or NULL for a normally represented page. */
QW_API const char *qw_pdf_paged_page_fallback_reason(
    const QwPdfPagedPage *page);
/*
 * Returns the optional captured page raster. A page without one yields
 * QW_STATUS_OK with out_render zeroed (pixels NULL, pixel_bytes 0). A present
 * surface has pixel_format RGBA8, top-down rows, width*height*4 bytes; the
 * pointer is borrowed for the page snapshot lifetime. Invalid arguments return
 * QW_STATUS_ERR_INVALID_ARGUMENT.
 */
QW_API QwStatus qw_pdf_paged_page_render(const QwPdfPagedPage *page,
                                         QwPdfPagedRender *out_render);
/* Releases the snapshot, runs, strings, image bytes, render pixels/order; NULL is no-op. */
QW_API void qw_pdf_paged_page_destroy(QwPdfPagedPage *page);

/*
 * Copy-on-write image replacement. image_index selects the page's zero-based
 * image run. media_type must be non-empty; data/size must describe a non-empty
 * encoded payload. The payload is added/deduplicated via QWP, the page payload
 * is re-encoded with the existing text/image order and only that page is
 * replaced (revision+1, only its cache invalidated); no other page/run is
 * recomputed. Existing snapshots remain their original revision/content.
 * Errors use pdf/paged_invalid_argument, pdf/paged_image_out_of_range,
 * pdf/paged_page_unsupported (e.g. fallback page) and the read/build QWP codes.
 */
QW_API QwStatus qw_pdf_paged_replace_image(QwPdfPagedPackage *package,
                                           uint32_t page_index,
                                           size_t image_index,
                                           const char *media_type,
                                           const uint8_t *data, size_t size,
                                           QwReport *report);

/*
 * Attaches/replaces one captured full-page raster on a page, including a
 * whole-page fallback marker. rgba8 must contain width*height*4 top-down RGBA
 * bytes; scale is finite and > 0; purpose is the enum value 0/1/2. The bytes
 * are copied into a QPDFRD01 resource type 3 (deduplicated by QWP) and the
 * selected page is re-encoded/replaced with that extra dependency, revision+1.
 * Its positioned text/image payload schema and runs are unchanged. Only the
 * selected page is rewritten; snapshots remain immutable. Errors include
 * pdf/paged_invalid_argument, pdf/paged_page_out_of_range,
 * pdf/paged_render_budget (RGBA/payload exceeds 256 MiB or size overflow),
 * pdf/paged_render_memory, pdf/paged_edit_failed, QWP limit codes and
 * internal/out_of_memory.
 */
QW_API QwStatus qw_pdf_paged_attach_render(
    QwPdfPagedPackage *package, uint32_t page_index, uint32_t width,
    uint32_t height, const uint8_t *rgba8, size_t rgba8_size, double scale,
    QwPdfPagedRenderPurpose purpose, QwReport *report);

/*
 * Deterministically saves current package state into out_project (initialized
 * and cleared on entry; caller owns qw_buffer_free on success). Clean pages are
 * raw copies from the original reader, only dirty pages are re-encoded; no
 * external source paths are referenced. Repeated saves emit identical bytes.
 * Stable failures: pdf/paged_invalid_argument, pdf/paged_not_dirty_or_no_space
 * is not used; QWP limit/IO and internal/out_of_memory are mapped normally.
 */
QW_API QwStatus qw_pdf_paged_save(QwPdfPagedPackage *package,
                                  QwBuffer *out_project, QwReport *report);

QW_API QwStatus qw_pdf_paged_stats(const QwPdfPagedPackage *package,
                                   QwPdfPagedStats *out_stats);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_PDF_PDF_PAGED_H */
