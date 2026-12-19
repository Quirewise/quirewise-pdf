/* QWIR PDF dialect: registration and positioned one-page PDF output.
 *
 * This translation unit is compiled into quirewise_pdf only when the optional
 * QUIREWISE_PDF_BUILD_IR option is ON (target Quirewise::PdfIr). The default
 * Flow writer and its exports are untouched.
 */

#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/pdf/pdf_ir.h"
#include "quirewise/pdf/pdf.h"
#include "quirewise/pdf/internal/pdf_internal.h"
#include "pdf_write_private.h"

#define QW_PDF_IR_NAMESPACE "org.quirewise.pdf"
#define QW_PDF_IR_MAX_CONTEXTS 128u
#define QW_PDF_IR_MAX_PAGE_SIDE 14400.0
#define QW_PDF_IR_EPSILON 1e-6

/* ---------------------------------------------------------- registration --- */

typedef struct QwPdfIrRegistration {
    QwirContext *context;
    QwirPdfDialectIds ids;
    uint64_t last_use; /* LRU stamp; 0 = never used/empty slot */
} QwPdfIrRegistration;

/*
 * The IR context is opaque and exposes no type lookup, so the ids returned by
 * qwir_pdf_register_dialect are kept here keyed by the context that declared
 * them. The table is a bounded LRU cache: an entry is reused when the same
 * context registers again, and the least-recently-used entry is recycled when
 * the cache is full, so sequential register/write/release cycles cannot
 * exhaust it. A released context cannot be observed directly (IR has no
 * lifetime hook), so:
 *   - registration re-probes the type declarations to detect an address that
 *     was reused by a fresh context and replaces the stale entry;
 *   - qwir_pdf_write_snapshot checks the cached ids against the live
 *     snapshot's object types and declared property shapes before using them.
 *     A stale entry therefore cannot be used to accept an unrelated snapshot.
 * The PDF writer is already process-global/non-reentrant, so no lock is added;
 * hosts use one context per thread. The cache holds 128 concurrently tracked
 * contexts; an entry that is not used while 128 other contexts register may be
 * recycled (re-register, or keep fewer live contexts, if that limit matters).
 */
static QwPdfIrRegistration g_qw_pdf_ir_registrations[QW_PDF_IR_MAX_CONTEXTS];
static uint64_t g_qw_pdf_ir_clock;

static QwPdfIrRegistration *qw_pdf_ir_find(QwirContext *context) {
    size_t index;
    for (index = 0u; index < QW_PDF_IR_MAX_CONTEXTS; index++) {
        if (g_qw_pdf_ir_registrations[index].context == context) {
            g_qw_pdf_ir_registrations[index].last_use = ++g_qw_pdf_ir_clock;
            return &g_qw_pdf_ir_registrations[index];
        }
    }
    return NULL;
}

static const QwirPdfDialectIds *qw_pdf_ir_lookup(QwirContext *context) {
    QwPdfIrRegistration *slot = qw_pdf_ir_find(context);
    return slot != NULL ? &slot->ids : NULL;
}

static QwPdfIrRegistration *qw_pdf_ir_slot(QwirContext *context) {
    QwPdfIrRegistration *existing = qw_pdf_ir_find(context);
    QwPdfIrRegistration *chosen = NULL;
    uint64_t oldest = UINT64_MAX;
    size_t index;
    if (existing != NULL) {
        return existing;
    }
    for (index = 0u; index < QW_PDF_IR_MAX_CONTEXTS; index++) {
        QwPdfIrRegistration *entry = &g_qw_pdf_ir_registrations[index];
        if (entry->context == NULL) {
            chosen = entry;
            break;
        }
        if (entry->last_use < oldest) {
            oldest = entry->last_use;
            chosen = entry;
        }
    }
    memset(chosen, 0, sizeof(*chosen));
    chosen->context = context;
    chosen->last_use = ++g_qw_pdf_ir_clock;
    return chosen;
}

/*
 * Declares the four dialect types. If Page already exists (an earlier
 * registration on the same live context), *already = 1 and no new ids are
 * produced; the caller then uses its stored ids. Otherwise all four are
 * declared and stored in `ids`.
 */
static QwirStatus qw_pdf_ir_declare(QwirContext *context,
                                    QwirPdfDialectIds *ids, int *already) {
    QwirPropertyDecl page_props[6];
    QwirPropertyDecl item_props[8];
    QwirPropertyDecl resource_props[3];
    QwirPropertyDecl placement_props[5];
    QwirTypeDecl decl;
    QwirStatus status;
    QwirTypeId page = 0;
    QwirTypeId item = 0;
    QwirTypeId resource = 0;
    QwirTypeId placement = 0;

    *already = 0;
    page_props[0].name = "width";
    page_props[0].type = QWIR_TYPE_LENGTH;
    page_props[0].flags = QWIR_PROPERTY_REQUIRED;
    page_props[1].name = "height";
    page_props[1].type = QWIR_TYPE_LENGTH;
    page_props[1].flags = QWIR_PROPERTY_REQUIRED;
    page_props[2].name = "title";
    page_props[2].type = QWIR_TYPE_STRING;
    page_props[2].flags = QWIR_PROPERTY_REQUIRED;
    page_props[3].name = "title_x";
    page_props[3].type = QWIR_TYPE_LENGTH;
    page_props[3].flags = QWIR_PROPERTY_REQUIRED;
    page_props[4].name = "title_y";
    page_props[4].type = QWIR_TYPE_LENGTH;
    page_props[4].flags = QWIR_PROPERTY_REQUIRED;
    page_props[5].name = "title_size";
    page_props[5].type = QWIR_TYPE_LENGTH;
    page_props[5].flags = QWIR_PROPERTY_REQUIRED;

    memset(&decl, 0, sizeof(decl));
    decl.struct_size = (uint32_t)sizeof(decl);
    decl.abi_version = (uint32_t)QWIR_ABI_VERSION;
    decl.namespace_name = QW_PDF_IR_NAMESPACE;
    decl.name = "Page";
    decl.version = 1u;
    decl.kind = QWIR_TYPE_KIND_OBJECT;
    decl.properties = page_props;
    decl.property_count = 6u;
    status = qwir_context_define_type(context, &decl, &page);
    if (status == QWIR_E_DUPLICATE) {
        *already = 1;
        return QWIR_OK;
    }
    if (status != QWIR_OK) {
        return status;
    }

    item_props[0].name = "page";
    item_props[0].type = page;
    item_props[0].flags = QWIR_PROPERTY_REQUIRED;
    item_props[1].name = "marker";
    item_props[1].type = QWIR_TYPE_STRING;
    item_props[1].flags = QWIR_PROPERTY_REQUIRED;
    item_props[2].name = "text";
    item_props[2].type = QWIR_TYPE_STRING;
    item_props[2].flags = QWIR_PROPERTY_REQUIRED;
    item_props[3].name = "marker_x";
    item_props[3].type = QWIR_TYPE_LENGTH;
    item_props[3].flags = QWIR_PROPERTY_REQUIRED;
    item_props[4].name = "baseline_y";
    item_props[4].type = QWIR_TYPE_LENGTH;
    item_props[4].flags = QWIR_PROPERTY_REQUIRED;
    item_props[5].name = "text_x";
    item_props[5].type = QWIR_TYPE_LENGTH;
    item_props[5].flags = QWIR_PROPERTY_REQUIRED;
    item_props[6].name = "font_size";
    item_props[6].type = QWIR_TYPE_LENGTH;
    item_props[6].flags = QWIR_PROPERTY_REQUIRED;
    item_props[7].name = "order";
    item_props[7].type = QWIR_TYPE_INT;
    item_props[7].flags = QWIR_PROPERTY_REQUIRED;

    decl.name = "ListItem";
    decl.kind = QWIR_TYPE_KIND_OBJECT;
    decl.properties = item_props;
    decl.property_count = 8u;
    status = qwir_context_define_type(context, &decl, &item);
    if (status != QWIR_OK) {
        return status;
    }

    resource_props[0].name = "width";
    resource_props[0].type = QWIR_TYPE_PIXELS;
    resource_props[0].flags = QWIR_PROPERTY_REQUIRED;
    resource_props[1].name = "height";
    resource_props[1].type = QWIR_TYPE_PIXELS;
    resource_props[1].flags = QWIR_PROPERTY_REQUIRED;
    resource_props[2].name = "rgba";
    resource_props[2].type = QWIR_TYPE_BYTES;
    resource_props[2].flags = QWIR_PROPERTY_REQUIRED;

    decl.name = "ImageResource";
    decl.kind = QWIR_TYPE_KIND_RESOURCE;
    decl.properties = resource_props;
    decl.property_count = 3u;
    status = qwir_context_define_type(context, &decl, &resource);
    if (status != QWIR_OK) {
        return status;
    }

    placement_props[0].name = "page";
    placement_props[0].type = page;
    placement_props[0].flags = QWIR_PROPERTY_REQUIRED;
    placement_props[1].name = "image";
    placement_props[1].type = resource;
    placement_props[1].flags = QWIR_PROPERTY_REQUIRED;
    placement_props[2].name = "x";
    placement_props[2].type = QWIR_TYPE_LENGTH;
    placement_props[2].flags = QWIR_PROPERTY_REQUIRED;
    placement_props[3].name = "y";
    placement_props[3].type = QWIR_TYPE_LENGTH;
    placement_props[3].flags = QWIR_PROPERTY_REQUIRED;
    placement_props[4].name = "order";
    placement_props[4].type = QWIR_TYPE_INT;
    placement_props[4].flags = QWIR_PROPERTY_REQUIRED;

    decl.name = "ImagePlacement";
    decl.kind = QWIR_TYPE_KIND_OBJECT;
    decl.properties = placement_props;
    decl.property_count = 5u;
    status = qwir_context_define_type(context, &decl, &placement);
    if (status != QWIR_OK) {
        return status;
    }

    ids->page = page;
    ids->list_item = item;
    ids->image_resource = resource;
    ids->image_placement = placement;
    return QWIR_OK;
}

QwirStatus qwir_pdf_register_dialect(QwirContext *context,
                                     QwirPdfDialectIds *out_ids) {
    QwPdfIrRegistration *existing;
    QwPdfIrRegistration *slot;
    QwirPdfDialectIds fresh;
    QwirStatus status;
    int already = 0;

    if (out_ids != NULL) {
        memset(out_ids, 0, sizeof(*out_ids));
    }
    if (context == NULL || out_ids == NULL) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    existing = qw_pdf_ir_find(context);
    memset(&fresh, 0, sizeof(fresh));
    status = qw_pdf_ir_declare(context, &fresh, &already);
    if (status != QWIR_OK) {
        return status;
    }
    if (already) {
        /* The live context already declares our type names. If this context
         * was tracked before, its cached ids are the answer. If its cache
         * entry was recycled while the context stayed live, the IR offers no
         * public type-id lookup, so this can only be reported as state. */
        if (existing == NULL || existing->ids.page == QWIR_TYPE_ID_NONE ||
            existing->ids.list_item == QWIR_TYPE_ID_NONE ||
            existing->ids.image_resource == QWIR_TYPE_ID_NONE ||
            existing->ids.image_placement == QWIR_TYPE_ID_NONE) {
            return QWIR_E_STATE;
        }
        *out_ids = existing->ids;
        return QWIR_OK;
    }
    /* Fresh declarations: a new context, or a freed address now reused by a
     * fresh context (the probe above succeeded because the new context did not
     * yet have our types). Create or replace the LRU slot. */
    slot = qw_pdf_ir_slot(context);
    slot->context = context;
    slot->ids = fresh;
    slot->last_use = ++g_qw_pdf_ir_clock;
    *out_ids = fresh;
    return QWIR_OK;
}

/* ------------------------------------------------------------ diagnostics --- */

static QwStatus qw_pdf_ir_fail(QwReport *report, QwStatus status,
                               const char *code, const char *message) {
    if (report != NULL) {
        qw_report_add_error(report, status, code, message);
    }
    return status;
}

/* ---------------------------------------------------------- value reading --- */

typedef struct QwPdfIrText {
    char *text;
    size_t size;
    int use_cjk;
    double width;
} QwPdfIrText;

typedef struct QwPdfIrPage {
    QwirObjectId id;
    double width;
    double height;
    QwPdfIrText title;
    double title_x;
    double title_y;
    double title_size;
} QwPdfIrPage;

typedef struct QwPdfIrItem {
    QwirObjectId id;
    QwirObjectId page_ref;
    QwPdfIrText marker;
    QwPdfIrText text;
    double marker_x;
    double text_x;
    double baseline_y;
    double font_size;
    int64_t order;
} QwPdfIrItem;

typedef struct QwPdfIrResource {
    QwirObjectId id;
    unsigned width;
    unsigned height;
    const uint8_t *rgba;
    size_t rgba_size;
} QwPdfIrResource;

typedef struct QwPdfIrPlacement {
    QwirObjectId id;
    QwirObjectId page_ref;
    QwirObjectId image_ref;
    size_t resource_index;
    double x;
    double y;
    int64_t order;
    unsigned width;
    unsigned height;
} QwPdfIrPlacement;

static QwStatus qw_pdf_ir_prop(const QwirSnapshot *snapshot, QwirObjectId object,
                               const char *key, QwirValue *value,
                               QwReport *report) {
    QwirStatus status = qwir_snapshot_get_property(snapshot, object, key, value);
    if (status != QWIR_OK) {
        char message[192];
        snprintf(message, sizeof(message),
                 "object %llu is missing required property '%s'",
                 (unsigned long long)object, key);
        return qw_pdf_ir_fail(report, QW_STATUS_ERR_FORMAT,
                              "pdf/ir_missing_property", message);
    }
    return QW_STATUS_OK;
}

static QwStatus qw_pdf_ir_length(const QwirSnapshot *snapshot,
                                 QwirObjectId object, const char *key,
                                 double *out, QwReport *report) {
    QwirValue value;
    QwStatus status = qw_pdf_ir_prop(snapshot, object, key, &value, report);
    if (status != QW_STATUS_OK) {
        return status;
    }
    if (value.kind != QWIR_VALUE_LENGTH || !isfinite(value.as.number)) {
        char message[192];
        snprintf(message, sizeof(message),
                 "object %llu property '%s' is not a finite Length",
                 (unsigned long long)object, key);
        return qw_pdf_ir_fail(report, QW_STATUS_ERR_FORMAT,
                              "pdf/ir_property_type", message);
    }
    *out = value.as.number;
    return QW_STATUS_OK;
}

static QwStatus qw_pdf_ir_int(const QwirSnapshot *snapshot, QwirObjectId object,
                              const char *key, int64_t *out, QwReport *report) {
    QwirValue value;
    QwStatus status = qw_pdf_ir_prop(snapshot, object, key, &value, report);
    if (status != QW_STATUS_OK) {
        return status;
    }
    if (value.kind != QWIR_VALUE_INT) {
        char message[192];
        snprintf(message, sizeof(message),
                 "object %llu property '%s' is not an Int",
                 (unsigned long long)object, key);
        return qw_pdf_ir_fail(report, QW_STATUS_ERR_FORMAT,
                              "pdf/ir_property_type", message);
    }
    *out = value.as.integer;
    return QW_STATUS_OK;
}

static QwStatus qw_pdf_ir_ref(const QwirSnapshot *snapshot, QwirObjectId object,
                              const char *key, QwirObjectId *out,
                              QwReport *report) {
    QwirValue value;
    QwStatus status = qw_pdf_ir_prop(snapshot, object, key, &value, report);
    if (status != QW_STATUS_OK) {
        return status;
    }
    if (value.kind != QWIR_VALUE_OBJECT_REF) {
        char message[192];
        snprintf(message, sizeof(message),
                 "object %llu property '%s' is not an object reference",
                 (unsigned long long)object, key);
        return qw_pdf_ir_fail(report, QW_STATUS_ERR_FORMAT,
                              "pdf/ir_property_type", message);
    }
    *out = value.as.object;
    return QW_STATUS_OK;
}

static QwStatus qw_pdf_ir_string(QwArena *arena,
                                 const QwirSnapshot *snapshot,
                                 QwirObjectId object, const char *key,
                                 QwPdfIrText *out, QwReport *report) {
    QwirValue value;
    QwStatus status = qw_pdf_ir_prop(snapshot, object, key, &value, report);
    char *copy;
    if (status != QW_STATUS_OK) {
        return status;
    }
    if (value.kind != QWIR_VALUE_STRING ||
        (value.as.string.size != 0u && value.as.string.data == NULL)) {
        char message[192];
        snprintf(message, sizeof(message),
                 "object %llu property '%s' is not a String",
                 (unsigned long long)object, key);
        return qw_pdf_ir_fail(report, QW_STATUS_ERR_FORMAT,
                              "pdf/ir_property_type", message);
    }
    if (value.as.string.size != 0u &&
        memchr(value.as.string.data, 0, value.as.string.size) != NULL) {
        char message[192];
        snprintf(message, sizeof(message),
                 "object %llu property '%s' contains a NUL byte, which the "
                 "positioned PDF writer cannot draw",
                 (unsigned long long)object, key);
        return qw_pdf_ir_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                              "pdf/ir_text_unrepresentable", message);
    }
    copy = (char *)qw_arena_alloc(arena, value.as.string.size + 1u, 1);
    if (copy == NULL) {
        return qw_pdf_ir_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                              "internal/out_of_memory",
                              "cannot copy a dialect string value");
    }
    if (value.as.string.size != 0u) {
        memcpy(copy, value.as.string.data, value.as.string.size);
    }
    copy[value.as.string.size] = '\0';
    memset(out, 0, sizeof(*out));
    out->text = copy;
    out->size = value.as.string.size;
    return QW_STATUS_OK;
}

static QwStatus qw_pdf_ir_bytes(const QwirSnapshot *snapshot,
                                QwirObjectId object, const char *key,
                                const uint8_t **data, size_t *size,
                                QwReport *report) {
    QwirValue value;
    QwStatus status = qw_pdf_ir_prop(snapshot, object, key, &value, report);
    if (status != QW_STATUS_OK) {
        return status;
    }
    if (value.kind == QWIR_VALUE_BYTES) {
        if (value.as.bytes.size != 0u && value.as.bytes.data == NULL) {
            char message[192];
            snprintf(message, sizeof(message),
                     "object %llu property '%s' has a NULL bytes payload",
                     (unsigned long long)object, key);
            return qw_pdf_ir_fail(report, QW_STATUS_ERR_FORMAT,
                                  "pdf/ir_property_type", message);
        }
        *data = value.as.bytes.data;
        *size = value.as.bytes.size;
        return QW_STATUS_OK;
    }
    if (value.kind == QWIR_VALUE_BLOCK_REF) {
        QwirBytes block;
        uint64_t offset = value.as.block.offset;
        uint64_t length = value.as.block.length;
        if (qwir_snapshot_block_data(snapshot, value.as.block.block, &block) !=
                QWIR_OK ||
            (block.size != 0u && block.data == NULL)) {
            char message[192];
            snprintf(message, sizeof(message),
                     "object %llu property '%s' references a block that "
                     "cannot be read",
                     (unsigned long long)object, key);
            return qw_pdf_ir_fail(report, QW_STATUS_ERR_FORMAT,
                                  "pdf/ir_property_type", message);
        }
        if (offset > (uint64_t)block.size ||
            length > (uint64_t)block.size - offset) {
            char message[192];
            snprintf(message, sizeof(message),
                     "object %llu property '%s' block range leaves the block",
                     (unsigned long long)object, key);
            return qw_pdf_ir_fail(report, QW_STATUS_ERR_FORMAT,
                                  "pdf/ir_property_type", message);
        }
        *data = block.data != NULL ? block.data + (size_t)offset : NULL;
        *size = (size_t)length;
        return QW_STATUS_OK;
    }
    {
        char message[192];
        snprintf(message, sizeof(message),
                 "object %llu property '%s' is not a Bytes value or block "
                 "reference",
                 (unsigned long long)object, key);
        return qw_pdf_ir_fail(report, QW_STATUS_ERR_FORMAT,
                              "pdf/ir_property_type", message);
    }
}

static QwStatus qw_pdf_ir_pixels(const QwirSnapshot *snapshot,
                                 QwirObjectId object, const char *key,
                                 unsigned *out, QwReport *report) {
    QwirValue value;
    QwStatus status = qw_pdf_ir_prop(snapshot, object, key, &value, report);
    if (status != QW_STATUS_OK) {
        return status;
    }
    if (value.kind != QWIR_VALUE_PIXELS || !isfinite(value.as.number)) {
        char message[192];
        snprintf(message, sizeof(message),
                 "object %llu property '%s' is not a finite Pixels value",
                 (unsigned long long)object, key);
        return qw_pdf_ir_fail(report, QW_STATUS_ERR_FORMAT,
                              "pdf/ir_property_type", message);
    }
    if (value.as.number <= 0.0 ||
        value.as.number > (double)UINT_MAX) {
        char message[192];
        snprintf(message, sizeof(message),
                 "object %llu property '%s' must be a positive pixel count",
                 (unsigned long long)object, key);
        return qw_pdf_ir_fail(report, QW_STATUS_ERR_FORMAT,
                              "pdf/ir_image_size", message);
    }
    if (floor(value.as.number) != value.as.number) {
        char message[192];
        snprintf(message, sizeof(message),
                 "object %llu property '%s' must be an integer number of "
                 "pixels, got %.6g",
                 (unsigned long long)object, key, value.as.number);
        return qw_pdf_ir_fail(report, QW_STATUS_ERR_FORMAT,
                              "pdf/ir_image_alignment", message);
    }
    *out = (unsigned)value.as.number;
    return QW_STATUS_OK;
}

/* --------------------------------------------------------- object parsing --- */

static QwStatus qw_pdf_ir_parse_page(QwArena *arena,
                                     const QwirSnapshot *snapshot,
                                     QwirObjectId id, QwPdfIrPage *page,
                                     QwReport *report) {
    QwStatus status;
    memset(page, 0, sizeof(*page));
    page->id = id;
    status = qw_pdf_ir_length(snapshot, id, "width", &page->width, report);
    if (status != QW_STATUS_OK) return status;
    status = qw_pdf_ir_length(snapshot, id, "height", &page->height, report);
    if (status != QW_STATUS_OK) return status;
    status = qw_pdf_ir_length(snapshot, id, "title_x", &page->title_x, report);
    if (status != QW_STATUS_OK) return status;
    status = qw_pdf_ir_length(snapshot, id, "title_y", &page->title_y, report);
    if (status != QW_STATUS_OK) return status;
    status = qw_pdf_ir_length(snapshot, id, "title_size", &page->title_size,
                              report);
    if (status != QW_STATUS_OK) return status;
    status = qw_pdf_ir_string(arena, snapshot, id, "title", &page->title,
                              report);
    if (status != QW_STATUS_OK) return status;
    if (!(page->width > 0.0 && page->height > 0.0 &&
          page->width <= QW_PDF_IR_MAX_PAGE_SIDE &&
          page->height <= QW_PDF_IR_MAX_PAGE_SIDE)) {
        char message[192];
        snprintf(message, sizeof(message),
                 "Page %llu must have positive finite point dimensions up to "
                 "%.0f, got %.3f x %.3f",
                 (unsigned long long)id, QW_PDF_IR_MAX_PAGE_SIDE,
                 page->width, page->height);
        return qw_pdf_ir_fail(report, QW_STATUS_ERR_FORMAT,
                              "pdf/ir_page_geometry", message);
    }
    if (!(page->title_size > 0.0 &&
          page->title_size <= QW_PDF_IR_MAX_PAGE_SIDE)) {
        char message[192];
        snprintf(message, sizeof(message),
                 "Page %llu title_size must be positive, got %.6g",
                 (unsigned long long)id, page->title_size);
        return qw_pdf_ir_fail(report, QW_STATUS_ERR_FORMAT,
                              "pdf/ir_page_geometry", message);
    }
    if (!(page->title_x >= 0.0 && page->title_x <= page->width &&
          page->title_y >= 0.0 && page->title_y <= page->height)) {
        char message[192];
        snprintf(message, sizeof(message),
                 "Page %llu title anchor (%.3f, %.3f) is outside the "
                 "%.3f x %.3f page",
                 (unsigned long long)id, page->title_x, page->title_y,
                 page->width, page->height);
        return qw_pdf_ir_fail(report, QW_STATUS_ERR_FORMAT,
                              "pdf/ir_page_geometry", message);
    }
    return QW_STATUS_OK;
}

static QwStatus qw_pdf_ir_parse_item(QwArena *arena,
                                     const QwirSnapshot *snapshot,
                                     QwirObjectId id, QwPdfIrItem *item,
                                     QwReport *report) {
    QwStatus status;
    memset(item, 0, sizeof(*item));
    item->id = id;
    status = qw_pdf_ir_ref(snapshot, id, "page", &item->page_ref, report);
    if (status != QW_STATUS_OK) return status;
    status = qw_pdf_ir_string(arena, snapshot, id, "marker", &item->marker,
                              report);
    if (status != QW_STATUS_OK) return status;
    status = qw_pdf_ir_string(arena, snapshot, id, "text", &item->text,
                              report);
    if (status != QW_STATUS_OK) return status;
    status = qw_pdf_ir_length(snapshot, id, "marker_x", &item->marker_x,
                              report);
    if (status != QW_STATUS_OK) return status;
    status = qw_pdf_ir_length(snapshot, id, "baseline_y", &item->baseline_y,
                              report);
    if (status != QW_STATUS_OK) return status;
    status = qw_pdf_ir_length(snapshot, id, "text_x", &item->text_x, report);
    if (status != QW_STATUS_OK) return status;
    status = qw_pdf_ir_length(snapshot, id, "font_size", &item->font_size,
                              report);
    if (status != QW_STATUS_OK) return status;
    status = qw_pdf_ir_int(snapshot, id, "order", &item->order, report);
    if (status != QW_STATUS_OK) return status;
    if (!(item->font_size > 0.0 &&
          item->font_size <= QW_PDF_IR_MAX_PAGE_SIDE)) {
        char message[192];
        snprintf(message, sizeof(message),
                 "ListItem %llu font_size must be positive, got %.6g",
                 (unsigned long long)id, item->font_size);
        return qw_pdf_ir_fail(report, QW_STATUS_ERR_FORMAT,
                              "pdf/ir_list_item_geometry", message);
    }
    return QW_STATUS_OK;
}

static QwStatus qw_pdf_ir_parse_resource(const QwirSnapshot *snapshot,
                                         QwirObjectId id,
                                         QwPdfIrResource *resource,
                                         QwReport *report) {
    QwStatus status;
    size_t pixels;
    size_t index;
    uint64_t pixel_count;
    memset(resource, 0, sizeof(*resource));
    resource->id = id;
    status = qw_pdf_ir_pixels(snapshot, id, "width", &resource->width, report);
    if (status != QW_STATUS_OK) return status;
    status = qw_pdf_ir_pixels(snapshot, id, "height", &resource->height,
                              report);
    if (status != QW_STATUS_OK) return status;
    status = qw_pdf_ir_bytes(snapshot, id, "rgba", &resource->rgba,
                             &resource->rgba_size, report);
    if (status != QW_STATUS_OK) return status;
    pixel_count = (uint64_t)resource->width * (uint64_t)resource->height;
    if (pixel_count > (uint64_t)(SIZE_MAX / 4u)) {
        char message[192];
        snprintf(message, sizeof(message),
                 "ImageResource %llu dimensions overflow",
                 (unsigned long long)id);
        return qw_pdf_ir_fail(report, QW_STATUS_ERR_FORMAT,
                              "pdf/ir_image_size", message);
    }
    pixels = (size_t)pixel_count;
    if (resource->rgba_size != pixels * 4u) {
        char message[224];
        snprintf(message, sizeof(message),
                 "ImageResource %llu rgba length is %llu bytes, expected "
                 "width*height*4 = %llu for %u x %u",
                 (unsigned long long)id,
                 (unsigned long long)resource->rgba_size,
                 (unsigned long long)(pixels * 4u), resource->width,
                 resource->height);
        return qw_pdf_ir_fail(report, QW_STATUS_ERR_FORMAT,
                              "pdf/ir_image_size", message);
    }
    for (index = 0u; index < pixels; index++) {
        uint8_t alpha = resource->rgba[index * 4u + 3u];
        if (alpha != 255u) {
            char message[224];
            snprintf(message, sizeof(message),
                     "ImageResource %llu pixel (%llu, %llu) has alpha %u; "
                     "only fully opaque images (A=255) are supported",
                     (unsigned long long)id,
                     (unsigned long long)(index % (size_t)resource->width),
                     (unsigned long long)(index / (size_t)resource->width),
                     (unsigned)alpha);
            return qw_pdf_ir_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                                  "pdf/ir_image_alpha", message);
        }
    }
    return QW_STATUS_OK;
}

static QwStatus qw_pdf_ir_parse_placement(const QwirSnapshot *snapshot,
                                          QwirObjectId id,
                                          QwPdfIrPlacement *placement,
                                          QwReport *report) {
    QwStatus status;
    memset(placement, 0, sizeof(*placement));
    placement->id = id;
    status = qw_pdf_ir_ref(snapshot, id, "page", &placement->page_ref, report);
    if (status != QW_STATUS_OK) return status;
    status = qw_pdf_ir_ref(snapshot, id, "image", &placement->image_ref,
                           report);
    if (status != QW_STATUS_OK) return status;
    status = qw_pdf_ir_length(snapshot, id, "x", &placement->x, report);
    if (status != QW_STATUS_OK) return status;
    status = qw_pdf_ir_length(snapshot, id, "y", &placement->y, report);
    if (status != QW_STATUS_OK) return status;
    status = qw_pdf_ir_int(snapshot, id, "order", &placement->order, report);
    if (status != QW_STATUS_OK) return status;
    if (floor(placement->x) != placement->x ||
        floor(placement->y) != placement->y) {
        char message[224];
        snprintf(message, sizeof(message),
                 "ImagePlacement %llu at (%.6g, %.6g) is not integer pixel "
                 "aligned (one pixel is one point)",
                 (unsigned long long)id, placement->x, placement->y);
        return qw_pdf_ir_fail(report, QW_STATUS_ERR_FORMAT,
                              "pdf/ir_image_alignment", message);
    }
    return QW_STATUS_OK;
}

static QwStatus qw_pdf_ir_check_text(QwPdfIrText *text, const char *field,
                                     QwirObjectId object, double x,
                                     double baseline_y, double font_size,
                                     double page_width, double page_height,
                                     const char *geometry_code,
                                     QwReport *report) {
    uint32_t bad = 0u;
    int use_cjk = 0;
    char message[256];
    if (!qw_pdfw_positioned_text_check(text->text, text->size, &use_cjk,
                                       &bad)) {
        if (bad != 0u) {
            snprintf(message, sizeof(message),
                     "object %llu %s: character U+%04X has no glyph in the "
                     "embedded PDF font",
                     (unsigned long long)object, field, (unsigned)bad);
        } else {
            snprintf(message, sizeof(message),
                     "object %llu %s: text is not valid UTF-8 or contains a "
                     "NUL byte",
                     (unsigned long long)object, field);
        }
        return qw_pdf_ir_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                              "pdf/ir_text_unrepresentable", message);
    }
    if (!(x >= 0.0 && x <= page_width && baseline_y >= 0.0 &&
          baseline_y <= page_height)) {
        snprintf(message, sizeof(message),
                 "object %llu %s anchor (%.3f, %.3f) is outside the "
                 "%.3f x %.3f page",
                 (unsigned long long)object, field, x, baseline_y, page_width,
                 page_height);
        return qw_pdf_ir_fail(report, QW_STATUS_ERR_FORMAT, geometry_code,
                              message);
    }
    text->use_cjk = use_cjk;
    text->width = qw_pdfw_positioned_text_width(text->text, text->size,
                                                font_size);
    if (text->width > 0.0 &&
        x + text->width > page_width + QW_PDF_IR_EPSILON) {
        snprintf(message, sizeof(message),
                 "object %llu %s advances to x=%.3f, beyond the page width "
                 "%.3f",
                 (unsigned long long)object, field, x + text->width,
                 page_width);
        return qw_pdf_ir_fail(report, QW_STATUS_ERR_FORMAT,
                              "pdf/ir_text_out_of_page", message);
    }
    return QW_STATUS_OK;
}

static void qw_pdf_ir_sort_items(QwPdfIrItem *items, size_t count) {
    size_t i;
    for (i = 1u; i < count; i++) {
        QwPdfIrItem key = items[i];
        size_t j = i;
        while (j > 0u && items[j - 1u].order > key.order) {
            items[j] = items[j - 1u];
            j--;
        }
        items[j] = key;
    }
}

static void qw_pdf_ir_sort_placements(QwPdfIrPlacement *placements,
                                      size_t count) {
    size_t i;
    for (i = 1u; i < count; i++) {
        QwPdfIrPlacement key = placements[i];
        size_t j = i;
        while (j > 0u && placements[j - 1u].order > key.order) {
            placements[j] = placements[j - 1u];
            j--;
        }
        placements[j] = key;
    }
}

/* ---------------------------------------------------------------- output --- */

static int qw_pdf_ir_object_has_shape(const QwirSnapshot *snapshot,
                                      const QwirObjectInfo *info,
                                      uint32_t expected_count,
                                      const char *const *keys) {
    uint32_t index;
    if (info->property_count != expected_count) {
        return 0;
    }
    for (index = 0u; index < expected_count; index++) {
        QwirValue value;
        if (qwir_snapshot_get_property(snapshot, info->id, keys[index],
                                       &value) != QWIR_OK) {
            return 0;
        }
    }
    return 1;
}

/*
 * A cached record may belong to a released context whose address was reused.
 * Before trusting its type ids, require that the live snapshot's objects
 * really have the declared dialect shapes under those ids:
 *   - every object whose type equals a cached id must carry that role's exact
 *     required property set (a type-id collision in a fresh context fails
 *     here);
 *   - if the snapshot has objects but none of their types is one of the cached
 *     ids, the cached record cannot describe this snapshot/context.
 * Unknown object types alongside at least one matching dialect object remain
 * for the parser's pdf/ir_unknown_object diagnostic. An empty snapshot cannot
 * prove staleness and proceeds to pdf/ir_page_missing.
 */
static QwStatus qw_pdf_ir_check_registration(
    const QwirSnapshot *snapshot, const QwirPdfDialectIds *ids,
    QwReport *report) {
    static const char *const page_keys[] = {
        "width", "height", "title", "title_x", "title_y", "title_size"};
    static const char *const item_keys[] = {
        "page", "marker", "text", "marker_x", "baseline_y",
        "text_x", "font_size", "order"};
    static const char *const resource_keys[] = {"width", "height", "rgba"};
    static const char *const placement_keys[] = {
        "page", "image", "x", "y", "order"};
    uint32_t count = qwir_snapshot_object_count(snapshot);
    uint32_t index;
    size_t matched = 0u;
    for (index = 0u; index < count; index++) {
        QwirObjectInfo info;
        int shape_ok = 0;
        if (qwir_snapshot_object_at(snapshot, index, &info) != QWIR_OK) {
            return qw_pdf_ir_fail(report, QW_STATUS_ERR_FORMAT,
                                  "pdf/ir_snapshot_invalid",
                                  "cannot enumerate snapshot objects");
        }
        if (info.type == ids->page) {
            shape_ok = qw_pdf_ir_object_has_shape(snapshot, &info, 6u,
                                                  page_keys);
        } else if (info.type == ids->list_item) {
            shape_ok = qw_pdf_ir_object_has_shape(snapshot, &info, 8u,
                                                  item_keys);
        } else if (info.type == ids->image_resource) {
            shape_ok = qw_pdf_ir_object_has_shape(snapshot, &info, 3u,
                                                  resource_keys);
        } else if (info.type == ids->image_placement) {
            shape_ok = qw_pdf_ir_object_has_shape(snapshot, &info, 5u,
                                                  placement_keys);
        }
        if (info.type == ids->page || info.type == ids->list_item ||
            info.type == ids->image_resource ||
            info.type == ids->image_placement) {
            if (!shape_ok) {
                matched = 0u;
                break;
            }
            matched++;
        }
    }
    if (count > 0u && matched == 0u) {
        return qw_pdf_ir_fail(
            report, QW_STATUS_ERR_INVALID_ARGUMENT, "pdf/ir_not_registered",
            "the cached org.quirewise.pdf registration does not match this "
            "live context/snapshot; call qwir_pdf_register_dialect on the "
            "current context before writing");
    }
    return QW_STATUS_OK;
}

QwStatus qwir_pdf_write_snapshot(QwirContext *context,
                                 const QwirSnapshot *snapshot, QwSink *sink,
                                 QwReport *report) {
    const QwirPdfDialectIds *ids;
    QwArena *arena = NULL;
    QwPdfWriter writer;
    QwPdfWGlyphs glyphs;
    QwPdfWGlyphs cjk_glyphs;
    QwPdfFontSubset font_subset;
    QwPdfFontSubset cjk_subset;
    QwPdfFont *embedded_font = NULL;
    QwPdfFont *cjk_font = NULL;
    QwPdfIrPage page;
    QwPdfIrItem *items = NULL;
    QwPdfIrResource *resources = NULL;
    QwPdfIrPlacement *placements = NULL;
    size_t item_count = 0u;
    size_t resource_count = 0u;
    size_t placement_count = 0u;
    uint32_t object_count;
    uint32_t object_index;
    int have_page = 0;
    int have_subset = 0;
    int have_cjk_subset = 0;
    QwStatus status = QW_STATUS_OK;
    size_t i;
    size_t j;

    memset(&writer, 0, sizeof(writer));
    memset(&glyphs, 0, sizeof(glyphs));
    memset(&cjk_glyphs, 0, sizeof(cjk_glyphs));
    memset(&font_subset, 0, sizeof(font_subset));
    memset(&cjk_subset, 0, sizeof(cjk_subset));
    memset(&page, 0, sizeof(page));

    if (context == NULL || snapshot == NULL || sink == NULL) {
        return qw_pdf_ir_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                              "pdf/ir_invalid_argument",
                              "context, snapshot and sink must be non-NULL");
    }
    ids = qw_pdf_ir_lookup(context);
    if (ids == NULL) {
        return qw_pdf_ir_fail(
            report, QW_STATUS_ERR_INVALID_ARGUMENT, "pdf/ir_not_registered",
            "register the org.quirewise.pdf dialect on this context with "
            "qwir_pdf_register_dialect before writing a snapshot");
    }
    {
        QwirStatus vstatus = qwir_validate(context, snapshot);
        if (vstatus != QWIR_OK) {
            const QwirDiagnostic *diagnostic =
                qwir_context_diagnostic(context);
            char message[320];
            snprintf(message, sizeof(message),
                     "snapshot validation failed: %s%s%s",
                     qwir_status_name(vstatus),
                     diagnostic != NULL && diagnostic->message != NULL &&
                             diagnostic->message[0] != '\0'
                         ? ": "
                         : "",
                     diagnostic != NULL && diagnostic->message != NULL
                         ? diagnostic->message
                         : "");
            return qw_pdf_ir_fail(
                report,
                vstatus == QWIR_E_NOMEM ? QW_STATUS_ERR_OUT_OF_MEMORY
                                        : QW_STATUS_ERR_FORMAT,
                "pdf/ir_snapshot_invalid", message);
        }
    }
    status = qw_pdf_ir_check_registration(snapshot, ids, report);
    if (status != QW_STATUS_OK) {
        return status;
    }
    arena = qw_arena_create(8192);
    if (arena == NULL) {
        return qw_pdf_ir_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                              "internal/out_of_memory",
                              "cannot allocate the dialect workspace");
    }
    writer.arena = arena;
    writer.report = report;
    writer.pdfa = 0;
    qw_pdfw_embedded_font = NULL;
    qw_pdfw_cjk_font = NULL;
    qw_pdfw_cjk_subset = NULL;
    embedded_font = qw_pdfw_load_embedded_font();
    cjk_font = qw_pdfw_load_cjk_font();
    qw_pdfw_embedded_font = embedded_font;
    qw_pdfw_cjk_font = cjk_font;
    if (embedded_font == NULL) {
        status = qw_pdf_ir_fail(report, QW_STATUS_ERR_INTERNAL,
                                "pdf/ir_font_unavailable",
                                "the embedded Latin PDF font could not be "
                                "loaded");
        goto done;
    }

    object_count = qwir_snapshot_object_count(snapshot);
    if (object_count == 0u) {
        status = qw_pdf_ir_fail(report, QW_STATUS_ERR_FORMAT,
                                "pdf/ir_page_missing",
                                "the snapshot contains no Page object");
        goto done;
    }
    items = (QwPdfIrItem *)qw_arena_alloc(
        arena, (size_t)object_count * sizeof(QwPdfIrItem), sizeof(void *));
    resources = (QwPdfIrResource *)qw_arena_alloc(
        arena, (size_t)object_count * sizeof(QwPdfIrResource), sizeof(void *));
    placements = (QwPdfIrPlacement *)qw_arena_alloc(
        arena, (size_t)object_count * sizeof(QwPdfIrPlacement), sizeof(void *));
    if (items == NULL || resources == NULL || placements == NULL) {
        status = qw_pdf_ir_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                                "internal/out_of_memory",
                                "cannot allocate dialect object tables");
        goto done;
    }

    for (object_index = 0u; object_index < object_count; object_index++) {
        QwirObjectInfo info;
        if (qwir_snapshot_object_at(snapshot, object_index, &info) !=
            QWIR_OK) {
            status = qw_pdf_ir_fail(report, QW_STATUS_ERR_FORMAT,
                                    "pdf/ir_snapshot_invalid",
                                    "cannot enumerate snapshot objects");
            goto done;
        }
        if (info.type == ids->page) {
            if (have_page) {
                char message[192];
                snprintf(message, sizeof(message),
                         "Page %llu is a second Page; positioned PDF output "
                         "supports exactly one page",
                         (unsigned long long)info.id);
                status = qw_pdf_ir_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                                        "pdf/ir_multiple_pages", message);
                goto done;
            }
            status = qw_pdf_ir_parse_page(arena, snapshot, info.id, &page,
                                          report);
            if (status != QW_STATUS_OK) goto done;
            have_page = 1;
        } else if (info.type == ids->list_item) {
            status = qw_pdf_ir_parse_item(arena, snapshot, info.id,
                                          &items[item_count], report);
            if (status != QW_STATUS_OK) goto done;
            item_count++;
        } else if (info.type == ids->image_resource) {
            status = qw_pdf_ir_parse_resource(snapshot, info.id,
                                              &resources[resource_count],
                                              report);
            if (status != QW_STATUS_OK) goto done;
            resource_count++;
        } else if (info.type == ids->image_placement) {
            status = qw_pdf_ir_parse_placement(snapshot, info.id,
                                              &placements[placement_count],
                                              report);
            if (status != QW_STATUS_OK) goto done;
            placement_count++;
        } else {
            char message[224];
            snprintf(message, sizeof(message),
                     "object %llu has type id %u, which is outside the "
                     "org.quirewise.pdf v1 dialect",
                     (unsigned long long)info.id, (unsigned)info.type);
            status = qw_pdf_ir_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                                    "pdf/ir_unknown_object", message);
            goto done;
        }
    }
    if (!have_page) {
        status = qw_pdf_ir_fail(report, QW_STATUS_ERR_FORMAT,
                                "pdf/ir_page_missing",
                                "the snapshot contains no Page object");
        goto done;
    }
    for (i = 0u; i < item_count; i++) {
        if (items[i].page_ref != page.id) {
            char message[224];
            snprintf(message, sizeof(message),
                     "ListItem %llu references object %llu instead of the "
                     "snapshot's Page %llu",
                     (unsigned long long)items[i].id,
                     (unsigned long long)items[i].page_ref,
                     (unsigned long long)page.id);
            status = qw_pdf_ir_fail(report, QW_STATUS_ERR_FORMAT,
                                    "pdf/ir_reference_mismatch", message);
            goto done;
        }
    }
    for (i = 0u; i < placement_count; i++) {
        QwPdfIrPlacement *placement = &placements[i];
        placement->resource_index = SIZE_MAX;
        if (placement->page_ref != page.id) {
            char message[224];
            snprintf(message, sizeof(message),
                     "ImagePlacement %llu references object %llu instead of "
                     "the snapshot's Page %llu",
                     (unsigned long long)placement->id,
                     (unsigned long long)placement->page_ref,
                     (unsigned long long)page.id);
            status = qw_pdf_ir_fail(report, QW_STATUS_ERR_FORMAT,
                                    "pdf/ir_reference_mismatch", message);
            goto done;
        }
        for (j = 0u; j < resource_count; j++) {
            if (resources[j].id == placement->image_ref) {
                placement->resource_index = j;
                break;
            }
        }
        if (placement->resource_index == SIZE_MAX) {
            char message[224];
            snprintf(message, sizeof(message),
                     "ImagePlacement %llu image reference %llu is not an "
                     "ImageResource object",
                     (unsigned long long)placement->id,
                     (unsigned long long)placement->image_ref);
            status = qw_pdf_ir_fail(report, QW_STATUS_ERR_FORMAT,
                                    "pdf/ir_reference_mismatch", message);
            goto done;
        }
        placement->width = resources[placement->resource_index].width;
        placement->height = resources[placement->resource_index].height;
    }

    qw_pdf_ir_sort_items(items, item_count);
    for (i = 1u; i < item_count; i++) {
        if (items[i - 1u].order == items[i].order) {
            char message[192];
            snprintf(message, sizeof(message),
                     "ListItem order %lld is used more than once",
                     (long long)items[i].order);
            status = qw_pdf_ir_fail(report, QW_STATUS_ERR_FORMAT,
                                    "pdf/ir_duplicate_order", message);
            goto done;
        }
    }
    qw_pdf_ir_sort_placements(placements, placement_count);
    for (i = 1u; i < placement_count; i++) {
        if (placements[i - 1u].order == placements[i].order) {
            char message[192];
            snprintf(message, sizeof(message),
                     "ImagePlacement order %lld is used more than once",
                     (long long)placements[i].order);
            status = qw_pdf_ir_fail(report, QW_STATUS_ERR_FORMAT,
                                    "pdf/ir_duplicate_order", message);
            goto done;
        }
    }

    status = qw_pdf_ir_check_text(&page.title, "title", page.id,
                                  page.title_x, page.title_y,
                                  page.title_size, page.width, page.height,
                                  "pdf/ir_page_geometry", report);
    if (status != QW_STATUS_OK) goto done;
    for (i = 0u; i < item_count; i++) {
        if (!(items[i].marker_x >= 0.0 &&
              items[i].marker_x <= page.width &&
              items[i].text_x >= 0.0 && items[i].text_x <= page.width &&
              items[i].baseline_y >= 0.0 &&
              items[i].baseline_y <= page.height)) {
            char message[224];
            snprintf(message, sizeof(message),
                     "ListItem %llu anchors (marker_x=%.3f, text_x=%.3f, "
                     "baseline_y=%.3f) are outside the %.3f x %.3f page",
                     (unsigned long long)items[i].id, items[i].marker_x,
                     items[i].text_x, items[i].baseline_y, page.width,
                     page.height);
            status = qw_pdf_ir_fail(report, QW_STATUS_ERR_FORMAT,
                                    "pdf/ir_list_item_geometry", message);
            goto done;
        }
        status = qw_pdf_ir_check_text(
            &items[i].marker, "marker", items[i].id, items[i].marker_x,
            items[i].baseline_y, items[i].font_size, page.width, page.height,
            "pdf/ir_list_item_geometry", report);
        if (status != QW_STATUS_OK) goto done;
        status = qw_pdf_ir_check_text(
            &items[i].text, "text", items[i].id, items[i].text_x,
            items[i].baseline_y, items[i].font_size, page.width, page.height,
            "pdf/ir_list_item_geometry", report);
        if (status != QW_STATUS_OK) goto done;
    }
    for (i = 0u; i < placement_count; i++) {
        const QwPdfIrPlacement *placement = &placements[i];
        if (placement->x < 0.0 || placement->y < 0.0 ||
            placement->x + (double)placement->width >
                page.width + QW_PDF_IR_EPSILON ||
            placement->y + (double)placement->height >
                page.height + QW_PDF_IR_EPSILON) {
            char message[256];
            snprintf(message, sizeof(message),
                     "ImagePlacement %llu at (%.0f, %.0f) with %u x %u pixels "
                     "leaves the %.3f x %.3f page",
                     (unsigned long long)placement->id, placement->x,
                     placement->y, placement->width, placement->height,
                     page.width, page.height);
            status = qw_pdf_ir_fail(report, QW_STATUS_ERR_FORMAT,
                                    "pdf/ir_image_out_of_page", message);
            goto done;
        }
    }

    qw_pdfw_collect_positioned_text(page.title.text, &glyphs, &cjk_glyphs);
    for (i = 0u; i < item_count; i++) {
        qw_pdfw_collect_positioned_text(items[i].marker.text, &glyphs,
                                        &cjk_glyphs);
        qw_pdfw_collect_positioned_text(items[i].text.text, &glyphs,
                                        &cjk_glyphs);
    }
    if (cjk_font != NULL && cjk_glyphs.count > 0u) {
        if (qw_pdf_font_subset(cjk_font, cjk_glyphs.gids,
                               cjk_glyphs.codepoints, cjk_glyphs.count,
                               &cjk_subset)) {
            have_cjk_subset = 1;
            qw_pdfw_cjk_subset = &cjk_subset;
        }
    }
    if (embedded_font != NULL) {
        if (glyphs.count == 0u) {
            qw_pdf_font_free(embedded_font);
            embedded_font = NULL;
            qw_pdfw_embedded_font = NULL;
        } else if (qw_pdf_font_subset(embedded_font, glyphs.gids,
                                      glyphs.codepoints, glyphs.count,
                                      &font_subset)) {
            have_subset = 1;
        }
    }

    if (qw_pdfw_new_page(&writer) != QW_STATUS_OK) {
        status = qw_pdf_ir_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                                "internal/out_of_memory",
                                "cannot create the output page");
        goto done;
    }
    writer.pages[0].width = page.width;
    writer.pages[0].height = page.height;

    status = qw_pdfw_draw_positioned_text(&writer, page.title_x, page.title_y,
                                          page.title.text, page.title.size,
                                          page.title_size);
    if (status != QW_STATUS_OK) {
        status = qw_pdf_ir_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                                "internal/out_of_memory",
                                "cannot write the page title");
        goto done;
    }
    for (i = 0u; i < item_count; i++) {
        status = qw_pdfw_draw_positioned_text(
            &writer, items[i].marker_x, items[i].baseline_y,
            items[i].marker.text, items[i].marker.size, items[i].font_size);
        if (status == QW_STATUS_OK) {
            status = qw_pdfw_draw_positioned_text(
                &writer, items[i].text_x, items[i].baseline_y,
                items[i].text.text, items[i].text.size, items[i].font_size);
        }
        if (status != QW_STATUS_OK) {
            status = qw_pdf_ir_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                                    "internal/out_of_memory",
                                    "cannot write list item text");
            goto done;
        }
    }
    for (i = 0u; i < placement_count; i++) {
        const QwPdfIrPlacement *placement = &placements[i];
        const QwPdfIrResource *resource =
            &resources[placement->resource_index];
        long image_id = qw_pdfw_add_rgba_image(
            &writer, resource->width, resource->height, resource->rgba);
        if (image_id < 0) {
            status = qw_pdf_ir_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                                    "internal/out_of_memory",
                                    "cannot embed an opaque RGBA image");
            goto done;
        }
        if (qw_pdfw_page_add_image(&writer.pages[0], arena,
                                   (size_t)image_id) != QW_STATUS_OK) {
            status = qw_pdf_ir_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                                    "internal/out_of_memory",
                                    "cannot register an image placement");
            goto done;
        }
        if (qw_pdfw_printf(&writer.pages[0].content,
                           "q %.2f 0 0 %.2f %.2f %.2f cm /Im%ld Do Q\n",
                           (double)placement->width,
                           (double)placement->height, placement->x,
                           placement->y, image_id + 1) != QW_STATUS_OK) {
            status = qw_pdf_ir_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                                    "internal/out_of_memory",
                                    "cannot record an image placement");
            goto done;
        }
    }

    status = qw_pdfw_document_write(
        &writer, NULL, embedded_font, cjk_font, have_subset, &font_subset,
        have_cjk_subset, &cjk_subset, &cjk_glyphs, 0, 2, sink);
    if (status != QW_STATUS_OK) {
        if (status == QW_STATUS_ERR_OUT_OF_MEMORY) {
            status = qw_pdf_ir_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                                    "internal/out_of_memory",
                                    "cannot assemble the positioned PDF");
        } else {
            status = qw_pdf_ir_fail(report, status, "pdf/ir_write_failed",
                                    "the positioned PDF could not be written "
                                    "to the sink");
        }
        goto done;
    }

done:
    for (i = 0u; i < writer.page_count; i++) {
        qw_buffer_free(&writer.pages[i].content);
    }
    if (have_subset) {
        qw_pdf_font_subset_free(&font_subset);
    }
    if (have_cjk_subset) {
        qw_pdf_font_subset_free(&cjk_subset);
    }
    qw_pdfw_cjk_subset = NULL;
    if (embedded_font != NULL) {
        qw_pdf_font_free(embedded_font);
    }
    if (cjk_font != NULL) {
        qw_pdf_font_free(cjk_font);
    }
    qw_pdfw_embedded_font = NULL;
    qw_pdfw_cjk_font = NULL;
    qw_pdfw_glyphs_free(&glyphs);
    qw_pdfw_glyphs_free(&cjk_glyphs);
    if (arena != NULL) {
        qw_arena_destroy(arena);
    }
    return status;
}
