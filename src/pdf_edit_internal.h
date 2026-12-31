/* Package-private declarations shared by the split PDF edit TUs.
 * Not installed and not part of the public ABI. */
#ifndef QW_PDF_EDIT_INTERNAL_H
#define QW_PDF_EDIT_INTERNAL_H

/* M3 PDF-D1: editable parsed-PDF model with provenance, copy-on-write
 * single-draw grayscale and whole-document write-back. Compiled into
 * quirewise_pdf only when QUIREWISE_PDF_BUILD_EDIT=ON. */

#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf.h"
#include "quirewise/pdf/pdf_edit.h"
#include "quirewise/pdf/pdf_page_analysis.h"
#include "quirewise/pdf/internal/pdf_internal.h"
#include "pdf_page_scan_internal.h"
#include "pdf_edit_private.h"
#include "pdf_text_private.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct QwPeDrawSlot {
    size_t page_index;
    size_t content_index;
    size_t content_offset;
    size_t slot;
} QwPeDrawSlot;

/* One complete page mutable state stored in a revision checkpoint. */
typedef struct QwPePageState {
    QwPdfObj *dict;
    QwPdfObj *resources;
    QwBuffer content;
    int rotate; /* effective clockwise /Rotate, 0/90/180/270 */
} QwPePageState;

typedef struct QwPeRevision {
    QwPePageState *pages;
    size_t page_count;
    QwPeDrawSlot *slots; /* stable slot registry at this revision */
    size_t slot_count;
    uint64_t revision;
} QwPeRevision;

/* Bounded linear revision list. states[current] is the live state. */
typedef struct QwPeHistory {
    QwPeRevision *states;
    size_t count;
    size_t capacity;
    size_t current;
    size_t limit; /* max undoable steps */
    uint64_t next_revision;
    size_t dropped_state_count;
    size_t cleared_redo_count;
} QwPeHistory;

typedef struct QwPePageReplacement {
    size_t page_index;
    QwPdfObj *dict;
    QwPdfObj *resources;
} QwPePageReplacement;

/* Successful history-affecting events are journaled so a saved project can
 * replay the exact D3A semantics (including history bounds and redo branches)
 * over the retained base PDF. Type values are part of the D3B wire format. */
typedef enum QwPeEventType {
    QW_PE_EVENT_GRAYSCALE = 1,
    QW_PE_EVENT_REPLACE = 2,
    QW_PE_EVENT_DELETE = 3,
    QW_PE_EVENT_REPLACE_ALL = 4,
    QW_PE_EVENT_UNDO = 5,
    QW_PE_EVENT_REDO = 6,
    QW_PE_EVENT_HISTORY_LIMIT = 7,
    QW_PE_EVENT_PAGE_ROTATE = 8,
    QW_PE_EVENT_ROTATE_DRAW = 9,
    QW_PE_EVENT_REPLACE_ALPHA = 10,
    QW_PE_EVENT_REPLACE_GRAY_ALPHA = 11,
    QW_PE_EVENT_PAGE_BOXES = 12,
    QW_PE_EVENT_REPLACE_IMAGE8 = 13
} QwPeEventType;

typedef struct QwPeJournalEvent {
    uint32_t type;
    uint32_t width;
    uint32_t height;
    uint64_t instance_id;
    uint64_t data_size; /* RGBA byte length, or history limit for type 7 */
    uint8_t *data;      /* owned malloc RGBA bytes for replace/replace-all */
} QwPeJournalEvent;

struct QwPdfEdit {
    QwArena *arena;
    QwPdfDocument *document;
    QwPdfEditDraw *draws;
    size_t draw_count;
    size_t draw_capacity;
    int draws_valid;
    QwPeDrawSlot *slots;
    size_t slot_count;
    size_t slot_capacity;
    int slots_initialized;
    QwPeHistory history;
    uint8_t *base_pdf;
    size_t base_size;
    QwPeJournalEvent *events;
    size_t event_count;
    size_t event_capacity;
};

/* Objects created by one write operation while it is validated/built. They
 * are registered in the parsed document only by the commit helper, after all
 * fallible preparation (content capture + history capacity) succeeded. */
typedef struct QwPeObjectBatch {
    QwPdfObj **objects;
    size_t count;
    size_t capacity;
} QwPeObjectBatch;

/* ------------------------------------------------------ image description --- */

typedef struct QwPeImageInfo {
    uint32_t width;
    uint32_t height;
    int bits;
    int components;
    const char *color_space;
    int editable;
    const char *reason;
    int source_bits;   /* original BitsPerComponent (1/2/4 for lowbit_gray) */
    int lowbit_gray;   /* 1: 1/2/4-bit DeviceGray expanded to 8-bit Gray */
    int ccitt;         /* 1: CCITTFaxDecode final stage (1-bit DeviceGray) */
    int ccitt_k;       /* <0 Group 4, 0 Group 3 1D, >0 Group 3 2D */
    int ccitt_columns;
    int ccitt_rows;
    int ccitt_black_is1;
    int indexed;       /* 1: /Indexed (DeviceRGB PLTE) expanded to RGB8 */
    int indexed_hival;
} QwPeImageInfo;

typedef struct QwPePreparedPage {
    size_t page_index;
    QwPdfObj *dict;
    QwPdfObj *resources;
    QwBuffer content; /* decoded page content for the replacement page */
    int rotate;       /* effective clockwise /Rotate of the replacement */
} QwPePreparedPage;

#define QW_PE_CTM_STACK_MAX 256u

typedef struct QwPeCtmState {
    double ctm[6];
    double stack[QW_PE_CTM_STACK_MAX][6];
    size_t depth;
    int overflow;
} QwPeCtmState;

typedef struct QwPeNameRebind {
    const char *old_name;
    size_t token_size;
    char new_name[160];
} QwPeNameRebind;

/* Cross-TU entry points (linked only inside quirewise_pdf). */
QwStatus qw_pe_fail(QwReport *report, QwStatus status, const char *code, const char *message);
void qw_pe_batch_init(QwPeObjectBatch *batch);
void qw_pe_batch_free(QwPeObjectBatch *batch);
QwStatus qw_pe_batch_add(QwPeObjectBatch *batch, QwPdfObj *object, QwReport *report);
void qw_pe_journal_destroy(QwPdfEdit *edit);
QwStatus qw_pe_journal_reserve(QwPdfEdit *edit, size_t needed, QwReport *report);
void qw_pe_journal_append_owned(QwPdfEdit *edit, QwPeJournalEvent *event);
void qw_pe_journal_append_simple(QwPdfEdit *edit, uint32_t type, uint64_t instance_id, uint64_t data_size);
QwPdfObj *qw_pe_object(QwPdfDocument *document, long long number);
int qw_pe_register_object(QwPdfEdit *edit, QwPdfObj *object);
QwStatus qw_pe_reserve_object_capacity(QwPdfEdit *edit, size_t additional, QwReport *report);
QwPdfObj *qw_pe_new_name(QwPdfEdit *edit, const char *text);
QwPdfObj *qw_pe_new_int(QwPdfEdit *edit, long long value);
QwPdfObj *qw_pe_clone_dict(QwPdfEdit *edit, QwPdfObj *source);
int qw_pe_dict_find(const QwPdfDict *dict, const char *key);
int qw_pe_dict_set(QwPdfEdit *edit, QwPdfDict *dict, const char *key, QwPdfObj *value);
QwPdfObj *qw_pe_new_stream(QwPdfEdit *edit, const uint8_t *data, size_t size);
QwPdfObj *qw_pe_new_image_stream(QwPdfEdit *edit, uint32_t width, uint32_t height, int components, const uint8_t *pixels, size_t pixel_size);
/* New unfiltered samples stream with /Filter /DCTDecode (JPEG payload is
 * copied verbatim; width/height/components describe the decoded image). */
QwPdfObj *qw_pe_new_jpeg_image_stream(QwPdfEdit *edit, uint32_t width, uint32_t height, int components, const uint8_t *jpeg, size_t jpeg_size);
int qw_pe_truthy(QwPdfDocument *document, QwPdfObj *object);
int qw_pe_filter_name_supported(const char *name);
const char *qw_pe_filter_name_reason(const char *name);
const char *qw_pe_filter_reason(QwPdfDocument *document, QwPdfObj *image);
void qw_pe_describe_image(QwPdfDocument *document, QwPdfObj *image, QwPeImageInfo *info);
/* 1 when the image filter chain ends in DCTDecode/DCT and every preceding
 * stage is a lossless filter supported for editing; *out_stages (optional)
 * receives the total stage count. */
int qw_pe_image_jpeg_chain(QwPdfDocument *document, QwPdfObj *image, int *out_stages);
/* 1 when the filter chain ends in CCITTFaxDecode/CCF with only supported
 * lossless wrappers before it; *out_stages receives the total stage count. */
int qw_pe_ccitt_chain(QwPdfDocument *document, QwPdfObj *image, int *out_stages);
/* Validate the CCITT DecodeParms (K, Columns, Rows, EncodedByteAlign,
 * DamagedRowsBeforeError) for an image-only 1-bit DeviceGray edit.  Returns a
 * stable unsupported_reason string or NULL, filling info->ccitt* when NULL. */
const char *qw_pe_ccitt_params(QwPdfDocument *document, QwPdfObj *image, QwPeImageInfo *info);
/* 1 when the image /ColorSpace is an /Indexed (or /I) array. */
int qw_pe_indexed_colorspace(QwPdfDocument *document, QwPdfObj *image);
/* Validate a 1/2/4/8-bit /Indexed /DeviceRGB image with a valid PLTE lookup
 * (string or stream) and no index above hival; returns an unsupported_reason
 * or NULL and fills info->indexed, indexed_hival, bits=8 and components=3. */
const char *qw_pe_indexed_validate(QwPdfDocument *document, QwPdfObj *image, QwPeImageInfo *info);
/* Decode a validated /Indexed image to the arena-owned RGB8 edit view. */
QwStatus qw_pe_decode_indexed_rgb(QwPdfEdit *edit, QwPdfObj *image, const QwPeImageInfo *info, uint8_t **out_pixels, size_t *out_size, QwReport *report);
int qw_pe_resolve_contents(QwPdfDocument *document, QwPdfObj *page_dict, QwPdfObj ***out_streams, size_t *out_count, long long *out_container, int *out_supported);
int qw_pe_read_stream_decoded(QwPdfDocument *document, QwPdfObj *stream, QwBuffer *out);
int qw_pe_append_stream(QwPdfObj *stream, QwPdfEditDraw **draws, size_t *count, size_t *capacity, QwPdfEdit *edit, QwPdfObj *xobjects, size_t page_index, size_t content_index, long long page_object, long long contents_object, long long resources_object, long long xobject_dict_object, size_t *page_draw_count);
int qw_pe_slot_find(const QwPdfEdit *edit, size_t page_index, size_t content_index, size_t content_offset, size_t *out_slot);
QwStatus qw_pe_slot_add(QwPdfEdit *edit, size_t page_index, size_t content_index, size_t content_offset, size_t slot);
QwStatus qw_pe_assign_stable_slots(QwPdfEdit *edit, QwPdfEditDraw *draws, size_t draw_count);
QwStatus qw_pe_rebuild(QwPdfEdit *edit, QwReport *report);
QwStatus qw_pe_ensure_draws(QwPdfEdit *edit, QwReport *report);
QwStatus qw_pdf_edit_open(const uint8_t *data, size_t size, const QwLimits *limits, QwReport *report, QwPdfEdit **out_edit);
void qw_pdf_edit_close(QwPdfEdit *edit);
QwPdfDocument *qw_pe_edit_document(const QwPdfEdit *edit);
size_t qw_pdf_edit_page_count(const QwPdfEdit *edit);
size_t qw_pdf_edit_draw_count(const QwPdfEdit *edit);
size_t qw_pdf_edit_page_draw_count(const QwPdfEdit *edit, size_t page_index);
QwStatus qw_pdf_edit_draw_at(const QwPdfEdit *edit, size_t index, QwPdfEditDraw *out_draw);
QwStatus qw_pdf_edit_find_draw(const QwPdfEdit *edit, uint64_t instance_id, QwPdfEditDraw *out_draw);
QwStatus qw_pe_decode_draw_pixels(QwPdfEdit *edit, const QwPdfEditDraw *draw, uint8_t **out_pixels, size_t *out_size, QwReport *report);
QwStatus qw_pdf_edit_read_pixels(const QwPdfEdit *edit, uint64_t instance_id, const uint8_t **out_pixels, size_t *out_pixel_size, QwReport *report);
int qw_pe_choose_resource_name(const QwPdfDict *xobjects, size_t desired_length, char *out, size_t capacity);
QwStatus qw_pe_refresh_page_content(QwPdfEdit *edit, QwPdfPage *page);
void qw_pe_revision_clear(QwPeRevision *revision);
void qw_pe_history_destroy(QwPdfEdit *edit);
QwStatus qw_pe_capture_state(QwPdfEdit *edit, QwPeRevision *out, uint64_t revision, const QwPePreparedPage *prepared, size_t prepared_count);
QwStatus qw_pe_history_reserve(QwPdfEdit *edit, size_t needed);
QwStatus qw_pe_history_init(QwPdfEdit *edit, QwReport *report);
void qw_pe_history_push_prepared(QwPdfEdit *edit, QwPeRevision *post, QwReport *report);
QwStatus qw_pe_commit_page_replacements( QwPdfEdit *edit, const QwPePageReplacement *replacements, size_t replacement_count, QwPeObjectBatch *batch, QwReport *report);
QwStatus qw_pe_apply_history_state(QwPdfEdit *edit, size_t target_index, QwReport *report);
QwStatus qw_pdf_edit_page_rotate(QwPdfEdit *edit, size_t page_index, int degrees, QwReport *report);
int qw_pe_format_matrix_number(double value, char *out, size_t capacity);
QwStatus qw_pe_cow_replace_one_draw( QwPdfEdit *edit, const QwPdfEditDraw *draw, uint32_t new_width, uint32_t new_height, const uint8_t *new_pixels, size_t new_pixel_size, int new_components, const uint8_t *smask_pixels, int jpeg_filter, QwPdfEditChange *out_change, QwReport *report);
/* Copy the target image's /Interpolate rendering hint onto a replacement
 * image XObject; absence is a no-op. */
QwStatus qw_pe_copy_image_render_hint(QwPdfEdit *edit, QwPdfObj *xobjects, const char *resource_name, QwPdfObj *new_image, QwReport *report);
QwStatus qw_pdf_edit_grayscale(QwPdfEdit *edit, uint64_t instance_id, QwPdfEditChange *out_change, QwReport *report);
QwStatus qw_pe_rgba_shape(const QwPdfEditRgba8 *rgba, uint64_t *out_pixels, size_t *out_rgb_size, QwReport *report);
QwStatus qw_pe_rgba_to_rgb(QwPdfEdit *edit, const QwPdfEditRgba8 *rgba, uint64_t pixel_count, uint8_t **out_rgb, size_t *out_rgb_size, QwReport *report);
QwStatus qw_pdf_edit_replace_draw_rgba8(QwPdfEdit *edit, uint64_t instance_id, const QwPdfEditRgba8 *rgba, QwPdfEditChange *out_change, QwReport *report);
QwStatus qw_pdf_edit_replace_draw_rgba8_alpha( QwPdfEdit *edit, uint64_t instance_id, const QwPdfEditRgba8 *rgba, QwPdfEditChange *out_change, QwReport *report);
QwStatus qw_pe_replace_gray_alpha_impl( QwPdfEdit *edit, uint64_t instance_id, const QwPdfEditGray8Alpha *gray, QwPdfEditChange *out_change, QwReport *report, int allow_resize);
QwStatus qw_pdf_edit_replace_draw_gray8_alpha( QwPdfEdit *edit, uint64_t instance_id, const QwPdfEditGray8Alpha *gray, QwPdfEditChange *out_change, QwReport *report);
QwStatus qw_pdf_edit_replace_draw_gray8_alpha_resized( QwPdfEdit *edit, uint64_t instance_id, const QwPdfEditGray8Alpha *gray, QwPdfEditChange *out_change, QwReport *report);
QwStatus qw_pdf_edit_scan_eligibility( QwPdfEdit *edit, size_t page_index, QwPdfEditScanEligibility *out_info, QwReport *report);
int qw_pe_validate_do_region(const uint8_t *data, size_t size, size_t name_offset, size_t token_size, size_t operator_offset);
QwStatus qw_pe_validate_draw_rewrite_token( QwPdfEdit *edit, const QwPdfEditDraw *draw, size_t *out_token_size, QwReport *report);
void qw_pe_ctm_identity(double m[6]);
void qw_pe_ctm_concat(const double first[6], const double second[6], double out[6]);
QwStatus qw_pe_scan_ctm(QwPeCtmState *state, const uint8_t *data, size_t size, size_t stop_offset, int stop_at_target, int *out_reached, QwReport *report);
QwStatus qw_pe_ctm_at_draw(QwPdfEdit *edit, const QwPdfEditDraw *draw, double out_ctm[6], QwReport *report);
int qw_pe_rotation_about_center(int degrees, int matrix[6]);
QwStatus qw_pdf_edit_rotate_draw(QwPdfEdit *edit, uint64_t instance_id, int degrees, QwPdfEditChange *out_change, QwReport *report);
QwStatus qw_pdf_edit_delete_draw(QwPdfEdit *edit, uint64_t instance_id, QwPdfEditChange *out_change, QwReport *report);
QwStatus qw_pe_replace_all_build_page( QwPdfEdit *edit, size_t page_index, const size_t *affected, size_t affected_count, QwPdfObj *new_image, QwPePageReplacement *out_replacement, QwPeObjectBatch *batch, QwReport *report);
QwStatus qw_pdf_edit_replace_all_rgba8( QwPdfEdit *edit, uint64_t instance_id, const QwPdfEditRgba8 *rgba, QwPdfEditReplaceAllInfo *out_info, QwReport *report);
int qw_pdf_edit_can_undo(const QwPdfEdit *edit);
int qw_pdf_edit_can_redo(const QwPdfEdit *edit);
QwStatus qw_pdf_edit_history_info(const QwPdfEdit *edit, QwPdfEditHistoryInfo *out_info);
QwStatus qw_pdf_edit_undo(QwPdfEdit *edit, QwReport *report);
QwStatus qw_pdf_edit_redo(QwPdfEdit *edit, QwReport *report);
QwStatus qw_pdf_edit_set_history_limit(QwPdfEdit *edit, size_t max_steps, QwReport *report);
QwStatus qw_pdf_edit_write(const QwPdfEdit *edit, QwSink *sink, QwReport *report);
uint32_t qw_pe_read_u32(const uint8_t *p);
uint64_t qw_pe_read_u64(const uint8_t *p);
uint64_t qw_pe_double_to_bits(double value);
double qw_pe_bits_to_double(uint64_t bits);
/* Apply explicit page boxes (flags bit0 MediaBox, bit1 CropBox) as one COW
 * page-dictionary clone + one history revision + journal event 12. */
QwStatus qw_pe_apply_page_boxes(QwPdfEdit *edit, size_t page_index,
                                const double media[4], const double crop[4],
                                uint32_t flags, QwReport *report);
/* Resolve /MediaBox or /CropBox through the page-tree /Parent chain: 1 valid,
 * 0 absent, -1 malformed. */
int qw_pe_read_inherited_box(QwPdfDocument *document, QwPdfObj *page_dict,
                             const char *key, double out[4]);
/* Recompute QwPdfPage effective media/crop fields from the current page dict
 * chain (used after commit and after undo/redo state swaps). */
void qw_pe_refresh_page_boxes(QwPdfEdit *edit, size_t page_index);
void qw_pe_write_u32(uint8_t *p, uint32_t value);
void qw_pe_write_u64(uint8_t *p, uint64_t value);
uint32_t qw_pe_crc32_update(uint32_t crc, const uint8_t *data, size_t size);
uint32_t qw_pe_project_crc(const uint8_t *data, size_t size);
int qw_pe_event_fields_valid(const QwPeJournalEvent *event);
QwStatus qw_pdf_edit_save_project(const QwPdfEdit *edit, QwBuffer *out_project, QwReport *report);
QwStatus qw_pdf_edit_open_project(const uint8_t *data, size_t size, const QwLimits *limits, QwReport *report, QwPdfEdit **out_edit);

#ifdef __cplusplus
}
#endif

#endif /* QW_PDF_EDIT_INTERNAL_H */
