/* M3 PDF-D1: editable parsed-PDF model with provenance, copy-on-write
 * single-draw grayscale and whole-document write-back. Compiled into
 * quirewise_pdf only when QUIREWISE_PDF_BUILD_EDIT=ON. */

#include <limits.h>
#include <math.h>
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
#include "pdf_edit_internal.h"

/* ========================================================================
 * PDF-D3B: self-contained versioned edit project (base PDF + journal)
 * ======================================================================== */

uint32_t qw_pe_read_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

uint64_t qw_pe_read_u64(const uint8_t *p) {
    return (uint64_t)qw_pe_read_u32(p) |
           ((uint64_t)qw_pe_read_u32(p + 4) << 32);
}

void qw_pe_write_u32(uint8_t *p, uint32_t value) {
    p[0] = (uint8_t)(value & 0xffu);
    p[1] = (uint8_t)((value >> 8) & 0xffu);
    p[2] = (uint8_t)((value >> 16) & 0xffu);
    p[3] = (uint8_t)((value >> 24) & 0xffu);
}

void qw_pe_write_u64(uint8_t *p, uint64_t value) {
    qw_pe_write_u32(p, (uint32_t)(value & 0xffffffffu));
    qw_pe_write_u32(p + 4, (uint32_t)(value >> 32));
}

uint32_t qw_pe_crc32_update(uint32_t crc, const uint8_t *data,
                                   size_t size) {
    /* Reflected IEEE CRC-32, two nibbles per byte. This keeps the full
     * byte-wise validation and the same polynomial while avoiding eight
     * branches/shifts per input byte on project open and save. */
    static const uint32_t nibble[16] = {
        0x00000000u, 0x1db71064u, 0x3b6e20c8u, 0x26d930acu,
        0x76dc4190u, 0x6b6b51f4u, 0x4db26158u, 0x5005713cu,
        0xedb88320u, 0xf00f9344u, 0xd6d6a3e8u, 0xcb61b38cu,
        0x9b64c2b0u, 0x86d3d2d4u, 0xa00ae278u, 0xbdbdf21cu
    };
    size_t index;
    for (index = 0u; index < size; index++) {
        crc = (crc >> 4) ^ nibble[(crc ^ data[index]) & 0x0fu];
        crc = (crc >> 4) ^ nibble[(crc ^ (data[index] >> 4)) & 0x0fu];
    }
    return crc;
}

/* IEEE CRC-32 over the whole blob with the four CRC field bytes at offset 64
 * treated as zero. The caller guarantees size >= 80. */
uint32_t qw_pe_project_crc(const uint8_t *data, size_t size) {
    static const uint8_t zeros[4] = {0u, 0u, 0u, 0u};
    uint32_t crc = 0xffffffffu;
    crc = qw_pe_crc32_update(crc, data, 64u);
    crc = qw_pe_crc32_update(crc, zeros, sizeof(zeros));
    crc = qw_pe_crc32_update(crc, data + 68u, size - 68u);
    return ~crc;
}

int qw_pe_event_fields_valid(const QwPeJournalEvent *event) {
    if (event == NULL) {
        return 0;
    }
    switch (event->type) {
        case QW_PE_EVENT_GRAYSCALE:
        case QW_PE_EVENT_DELETE:
            return event->width == 0u && event->height == 0u &&
                   event->data_size == 0u && event->data == NULL;
        case QW_PE_EVENT_REPLACE:
        case QW_PE_EVENT_REPLACE_ALL:
        case QW_PE_EVENT_REPLACE_ALPHA:
            return event->width != 0u && event->height != 0u &&
                   event->data_size ==
                       (uint64_t)event->width * (uint64_t)event->height * 4u &&
                   event->data != NULL;
        case QW_PE_EVENT_REPLACE_GRAY_ALPHA: {
            uint64_t count = (uint64_t)event->width * (uint64_t)event->height;
            return event->width != 0u && event->height != 0u &&
                   (event->data_size == count || event->data_size == 2u * count) &&
                   event->data != NULL;
        }
        case QW_PE_EVENT_PAGE_BOXES:
            return event->width == 0u && event->height == 0u &&
                   event->instance_id == 0u && event->data_size == 72u &&
                   event->data != NULL;
        case QW_PE_EVENT_REPLACE_IMAGE8: {
            uint64_t count;
            if (event->width == 0u || event->height == 0u ||
                event->data == NULL || event->data_size < 2u) {
                return 0;
            }
            count = (uint64_t)event->width * (uint64_t)event->height;
            if (event->data[0] != 1u && event->data[0] != 3u) {
                return 0;
            }
            if (event->data[1] != 0u && event->data[1] != 1u) {
                return 0;
            }
            if (count > (UINT64_MAX - 2u) / (uint64_t)event->data[0]) {
                return 0;
            }
            return event->data_size ==
                   2u + count * (uint64_t)event->data[0];
        }
        case QW_PE_EVENT_UNDO:
        case QW_PE_EVENT_REDO:
            return event->instance_id == 0u && event->width == 0u &&
                   event->height == 0u && event->data_size == 0u &&
                   event->data == NULL;
        case QW_PE_EVENT_HISTORY_LIMIT:
            return event->instance_id == 0u && event->width == 0u &&
                   event->height == 0u &&
                   event->data_size <= QW_PDF_EDIT_HISTORY_MAX_LIMIT &&
                   event->data == NULL;
        case QW_PE_EVENT_PAGE_ROTATE:
            return event->width == 0u && event->height == 0u &&
                   event->data_size <= 270u &&
                   (event->data_size % 90u) == 0u && event->data == NULL;
        case QW_PE_EVENT_ROTATE_DRAW:
            return event->width == 0u && event->height == 0u &&
                   event->data_size <= 270u &&
                   (event->data_size % 90u) == 0u && event->data == NULL;
        default:
            return 0;
    }
}

QwStatus qw_pdf_edit_save_project(const QwPdfEdit *edit,
                                  QwBuffer *out_project, QwReport *report) {
    QwPdfEditHistoryInfo history;
    QwBuffer out;
    uint8_t header[QW_PDF_EDIT_PROJECT_HEADER_SIZE];
    uint8_t footer[QW_PDF_EDIT_PROJECT_FOOTER_SIZE];
    uint8_t *record = NULL;
    size_t index;
    size_t journal_size = 0u;
    size_t total_size;
    size_t payload_size;
    uint32_t crc;
    QwStatus status;

    if (out_project == NULL) {
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument",
                          "out_project must be non-NULL");
    }
    memset(out_project, 0, sizeof(*out_project));
    if (edit == NULL || edit->base_pdf == NULL || edit->base_size == 0u) {
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument",
                          "edit with a retained base PDF is required");
    }
    if (edit->event_count > QW_PDF_EDIT_PROJECT_MAX_EVENTS) {
        return qw_pe_fail(report, QW_STATUS_ERR_RESOURCE_LIMIT,
                          QW_PDF_EDIT_PROJECT_ERROR_LIMIT,
                          "editor journal exceeds the maximum event count");
    }
    if (edit->base_size >
        (size_t)QW_PDF_EDIT_PROJECT_MAX_SIZE - QW_PDF_EDIT_PROJECT_HEADER_SIZE -
            QW_PDF_EDIT_PROJECT_FOOTER_SIZE) {
        return qw_pe_fail(report, QW_STATUS_ERR_RESOURCE_LIMIT,
                          QW_PDF_EDIT_PROJECT_ERROR_LIMIT,
                          "base PDF is too large for the project format");
    }
    for (index = 0u; index < edit->event_count; index++) {
        const QwPeJournalEvent *event = &edit->events[index];
        size_t add;
        uint64_t payload_bytes =
            (event->type == QW_PE_EVENT_REPLACE ||
             event->type == QW_PE_EVENT_REPLACE_ALL ||
             event->type == QW_PE_EVENT_REPLACE_ALPHA ||
             event->type == QW_PE_EVENT_REPLACE_GRAY_ALPHA ||
             event->type == QW_PE_EVENT_PAGE_BOXES ||
             event->type == QW_PE_EVENT_REPLACE_IMAGE8)
                ? event->data_size
                : 0u;
        if (!qw_pe_event_fields_valid(event)) {
            return qw_pe_fail(report, QW_STATUS_ERR_INTERNAL,
                              QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                              "editor journal contains an invalid event");
        }
        if (journal_size > (size_t)QW_PDF_EDIT_PROJECT_MAX_SIZE -
                                QW_PDF_EDIT_PROJECT_EVENT_HEADER_SIZE ||
            payload_bytes >
                (uint64_t)((size_t)QW_PDF_EDIT_PROJECT_MAX_SIZE -
                           journal_size -
                           QW_PDF_EDIT_PROJECT_EVENT_HEADER_SIZE)) {
            return qw_pe_fail(report, QW_STATUS_ERR_RESOURCE_LIMIT,
                              QW_PDF_EDIT_PROJECT_ERROR_LIMIT,
                              "project journal exceeds the size limit");
        }
        add = (size_t)payload_bytes + QW_PDF_EDIT_PROJECT_EVENT_HEADER_SIZE;
        journal_size += add;
    }
    if (journal_size > (size_t)QW_PDF_EDIT_PROJECT_MAX_SIZE -
                           QW_PDF_EDIT_PROJECT_HEADER_SIZE -
                           QW_PDF_EDIT_PROJECT_FOOTER_SIZE -
                           edit->base_size) {
        return qw_pe_fail(report, QW_STATUS_ERR_RESOURCE_LIMIT,
                          QW_PDF_EDIT_PROJECT_ERROR_LIMIT,
                          "project blob exceeds the size limit");
    }
    total_size = QW_PDF_EDIT_PROJECT_HEADER_SIZE + edit->base_size +
                 journal_size + QW_PDF_EDIT_PROJECT_FOOTER_SIZE;
    payload_size = edit->base_size + journal_size +
                   QW_PDF_EDIT_PROJECT_FOOTER_SIZE;
    status = qw_pdf_edit_history_info(edit, &history);
    if (status != QW_STATUS_OK) {
        return qw_pe_fail(report, status, "pdf/edit_invalid_argument",
                          "cannot read editor history state");
    }

    qw_buffer_init(&out);
    if (qw_buffer_reserve(&out, total_size) != QW_STATUS_OK) {
        qw_buffer_free(&out);
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot allocate the project output buffer");
    }
    memset(header, 0, sizeof(header));
    memcpy(header, QW_PDF_EDIT_PROJECT_MAGIC, 8u);
    qw_pe_write_u32(header + 8u, QW_PDF_EDIT_PROJECT_VERSION);
    qw_pe_write_u32(header + 12u, QW_PDF_EDIT_PROJECT_ENDIAN_MARKER);
    qw_pe_write_u32(header + 16u, QW_PDF_EDIT_PROJECT_HEADER_SIZE);
    qw_pe_write_u32(header + 20u, 0u);
    qw_pe_write_u64(header + 24u, (uint64_t)total_size);
    qw_pe_write_u64(header + 32u, (uint64_t)edit->base_size);
    qw_pe_write_u64(header + 40u, (uint64_t)edit->event_count);
    qw_pe_write_u64(header + 48u, (uint64_t)payload_size);
    qw_pe_write_u32(header + 56u, QW_PDF_EDIT_PROJECT_FOOTER_SIZE);
    qw_pe_write_u32(header + 60u,
                    (uint32_t)(sizeof(void *) * 8u));
    qw_pe_write_u32(header + 64u, 0u);
    qw_pe_write_u32(header + 68u, 0u);
    qw_pe_write_u64(header + 72u, 0u);

    record = (uint8_t *)calloc(1u, QW_PDF_EDIT_PROJECT_EVENT_HEADER_SIZE);
    if (record == NULL) {
        qw_buffer_free(&out);
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot allocate the project event header");
    }
    if (qw_buffer_append(&out, header, sizeof(header)) != QW_STATUS_OK ||
        qw_buffer_append(&out, edit->base_pdf, edit->base_size) !=
            QW_STATUS_OK) {
        status = QW_STATUS_ERR_OUT_OF_MEMORY;
        goto fail;
    }
    for (index = 0u; index < edit->event_count; index++) {
        const QwPeJournalEvent *event = &edit->events[index];
        memset(record, 0, QW_PDF_EDIT_PROJECT_EVENT_HEADER_SIZE);
        qw_pe_write_u32(record + 0u, event->type);
        qw_pe_write_u32(record + 4u, event->width);
        qw_pe_write_u32(record + 8u, event->height);
        qw_pe_write_u32(record + 12u, 0u);
        qw_pe_write_u64(record + 16u, event->instance_id);
        qw_pe_write_u64(record + 24u, event->data_size);
        if (qw_buffer_append(&out, record,
                             QW_PDF_EDIT_PROJECT_EVENT_HEADER_SIZE) !=
                QW_STATUS_OK ||
            ((event->type == QW_PE_EVENT_REPLACE ||
              event->type == QW_PE_EVENT_REPLACE_ALL ||
              event->type == QW_PE_EVENT_REPLACE_ALPHA ||
              event->type == QW_PE_EVENT_REPLACE_GRAY_ALPHA ||
              event->type == QW_PE_EVENT_PAGE_BOXES ||
              event->type == QW_PE_EVENT_REPLACE_IMAGE8) &&
             event->data_size != 0u &&
             qw_buffer_append(&out, event->data,
                              (size_t)event->data_size) != QW_STATUS_OK)) {
            status = QW_STATUS_ERR_OUT_OF_MEMORY;
            goto fail;
        }
    }
    memset(footer, 0, sizeof(footer));
    qw_pe_write_u64(footer + 0u, (uint64_t)history.history_limit);
    qw_pe_write_u64(footer + 8u, (uint64_t)history.undo_depth);
    qw_pe_write_u64(footer + 16u, (uint64_t)history.redo_depth);
    qw_pe_write_u64(footer + 24u, (uint64_t)history.state_count);
    qw_pe_write_u64(footer + 32u, history.revision);
    qw_pe_write_u64(footer + 40u, history.next_revision);
    qw_pe_write_u64(footer + 48u, (uint64_t)history.dropped_state_count);
    qw_pe_write_u64(footer + 56u, (uint64_t)history.cleared_redo_count);
    if (qw_buffer_append(&out, footer, sizeof(footer)) != QW_STATUS_OK) {
        status = QW_STATUS_ERR_OUT_OF_MEMORY;
        goto fail;
    }
    if (out.size != total_size) {
        status = QW_STATUS_ERR_INTERNAL;
        goto fail;
    }
    crc = qw_pe_project_crc(out.data, out.size);
    qw_pe_write_u32(out.data + 64u, crc);
    free(record);
    *out_project = out;
    return QW_STATUS_OK;

fail:
    free(record);
    qw_buffer_free(&out);
    memset(out_project, 0, sizeof(*out_project));
    return qw_pe_fail(report, status,
                      status == QW_STATUS_ERR_OUT_OF_MEMORY
                          ? "internal/out_of_memory"
                          : QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                      "cannot serialize the edit project");
}

QwStatus qw_pdf_edit_open_project(const uint8_t *data, size_t size,
                                  const QwLimits *limits, QwReport *report,
                                  QwPdfEdit **out_edit) {
    uint32_t version;
    uint32_t endian;
    uint32_t header_size;
    uint32_t flags;
    uint32_t footer_size;
    uint32_t abi_word_bits;
    uint32_t stored_crc;
    uint64_t total_size;
    uint64_t base_size;
    uint64_t event_count;
    uint64_t payload_size;
    const uint8_t *base;
    const uint8_t *cursor;
    const uint8_t *journal_end;
    const uint8_t *footer;
    QwPdfEdit *edit = NULL;
    QwStatus status = QW_STATUS_OK;
    size_t index;

    if (out_edit != NULL) {
        *out_edit = NULL;
    }
    if (data == NULL || size == 0u || out_edit == NULL) {
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument",
                          "project data, size and out_edit must be valid");
    }
    if (size < 8u) {
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          QW_PDF_EDIT_PROJECT_ERROR_TRUNCATED,
                          "project blob is shorter than its magic");
    }
    if (memcmp(data, QW_PDF_EDIT_PROJECT_MAGIC, 8u) != 0) {
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          QW_PDF_EDIT_PROJECT_ERROR_BAD_MAGIC,
                          "project blob has an unrecognized magic");
    }
    if (size < QW_PDF_EDIT_PROJECT_HEADER_SIZE) {
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          QW_PDF_EDIT_PROJECT_ERROR_TRUNCATED,
                          "project blob is shorter than its header");
    }
    if (size > (size_t)QW_PDF_EDIT_PROJECT_MAX_SIZE) {
        return qw_pe_fail(report, QW_STATUS_ERR_RESOURCE_LIMIT,
                          QW_PDF_EDIT_PROJECT_ERROR_LIMIT,
                          "project blob exceeds the supported size limit");
    }
    version = qw_pe_read_u32(data + 8u);
    if (version != QW_PDF_EDIT_PROJECT_VERSION) {
        return qw_pe_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                          QW_PDF_EDIT_PROJECT_ERROR_UNSUPPORTED_VERSION,
                          "project format version is not supported");
    }
    endian = qw_pe_read_u32(data + 12u);
    if (endian != QW_PDF_EDIT_PROJECT_ENDIAN_MARKER) {
        return qw_pe_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                          QW_PDF_EDIT_PROJECT_ERROR_UNSUPPORTED_ABI,
                          "project endianness does not match this reader");
    }
    header_size = qw_pe_read_u32(data + 16u);
    flags = qw_pe_read_u32(data + 20u);
    total_size = qw_pe_read_u64(data + 24u);
    base_size = qw_pe_read_u64(data + 32u);
    event_count = qw_pe_read_u64(data + 40u);
    payload_size = qw_pe_read_u64(data + 48u);
    footer_size = qw_pe_read_u32(data + 56u);
    abi_word_bits = qw_pe_read_u32(data + 60u);
    stored_crc = qw_pe_read_u32(data + 64u);
    if (header_size != QW_PDF_EDIT_PROJECT_HEADER_SIZE ||
        flags != 0u || qw_pe_read_u32(data + 68u) != 0u ||
        qw_pe_read_u64(data + 72u) != 0u) {
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                          "unsupported project header flags/reserved fields");
    }
    if (abi_word_bits != (uint32_t)(sizeof(void *) * 8u)) {
        return qw_pe_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                          QW_PDF_EDIT_PROJECT_ERROR_UNSUPPORTED_ABI,
                          "project ABI word size does not match this reader");
    }
    if (footer_size != QW_PDF_EDIT_PROJECT_FOOTER_SIZE) {
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                          "project footer size is invalid");
    }
    if (total_size > (uint64_t)size) {
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          QW_PDF_EDIT_PROJECT_ERROR_TRUNCATED,
                          "project blob is shorter than its declared size");
    }
    if (total_size != (uint64_t)size) {
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                          "project blob has trailing bytes or a tampered "
                          "total size");
    }
    if (payload_size != total_size - QW_PDF_EDIT_PROJECT_HEADER_SIZE ||
        base_size == 0u || base_size > payload_size ||
        payload_size - base_size < QW_PDF_EDIT_PROJECT_FOOTER_SIZE) {
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                          "project payload/base/footer lengths are invalid");
    }
    if (event_count > QW_PDF_EDIT_PROJECT_MAX_EVENTS) {
        return qw_pe_fail(report, QW_STATUS_ERR_RESOURCE_LIMIT,
                          QW_PDF_EDIT_PROJECT_ERROR_LIMIT,
                          "project event count exceeds the supported limit");
    }
    if (stored_crc != qw_pe_project_crc(data, size)) {
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                          "project payload CRC does not match");
    }
    base = data + QW_PDF_EDIT_PROJECT_HEADER_SIZE;
    cursor = base + (size_t)base_size;
    journal_end = cursor + (size_t)(payload_size - base_size -
                                    QW_PDF_EDIT_PROJECT_FOOTER_SIZE);
    footer = journal_end;

    /* The base PDF is opened with caller limits; replay then runs the same
     * public operations that produced the original editor. */
    status = qw_pdf_edit_open(base, (size_t)base_size, limits, report, &edit);
    if (status != QW_STATUS_OK || edit == NULL) {
        if (edit != NULL) {
            qw_pdf_edit_close(edit);
        }
        if (report != NULL && !qw_report_failed(report)) {
            return qw_pe_fail(report, status != QW_STATUS_OK
                                          ? status
                                          : QW_STATUS_ERR_FORMAT,
                              QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                              "project base PDF could not be opened");
        }
        return status != QW_STATUS_OK ? status : QW_STATUS_ERR_FORMAT;
    }
    for (index = 0u; index < (size_t)event_count; index++) {
        uint32_t type;
        uint32_t width;
        uint32_t height;
        uint32_t reserved;
        uint64_t instance_id;
        uint64_t data_size;
        const uint8_t *event_data = NULL;
        const uint8_t *next;
        size_t payload_bytes = 0u;
        if ((size_t)(journal_end - cursor) <
            QW_PDF_EDIT_PROJECT_EVENT_HEADER_SIZE) {
            status = qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                                QW_PDF_EDIT_PROJECT_ERROR_TRUNCATED,
                                "project journal ends inside an event header");
            goto replay_fail;
        }
        type = qw_pe_read_u32(cursor + 0u);
        width = qw_pe_read_u32(cursor + 4u);
        height = qw_pe_read_u32(cursor + 8u);
        reserved = qw_pe_read_u32(cursor + 12u);
        instance_id = qw_pe_read_u64(cursor + 16u);
        data_size = qw_pe_read_u64(cursor + 24u);
        next = cursor + QW_PDF_EDIT_PROJECT_EVENT_HEADER_SIZE;
        if (reserved != 0u) {
            status = qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                                QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                                "project journal event has reserved data");
            goto replay_fail;
        }
        if (type == QW_PE_EVENT_REPLACE_GRAY_ALPHA) {
            uint64_t count;
            if (width == 0u || height == 0u ||
                (uint64_t)width * (uint64_t)height > (uint64_t)SIZE_MAX / 2u) {
                status = qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                                    QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                                    "project gray replace event dimensions are "
                                    "invalid");
                goto replay_fail;
            }
            count = (uint64_t)width * (uint64_t)height;
            if ((data_size != count && data_size != 2u * count) ||
                data_size > (uint64_t)(journal_end - next)) {
                status = qw_pe_fail(
                    report, QW_STATUS_ERR_FORMAT,
                    data_size > (uint64_t)(journal_end - next)
                        ? QW_PDF_EDIT_PROJECT_ERROR_TRUNCATED
                        : QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                    "project gray replace event data length is invalid");
                goto replay_fail;
            }
            event_data = next;
            payload_bytes = (size_t)data_size;
        } else if (type == QW_PE_EVENT_PAGE_BOXES) {
            if (width != 0u || height != 0u || instance_id != 0u ||
                data_size != 72u) {
                status = qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                                    QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                                    "project page-box event is invalid");
                goto replay_fail;
            }
            event_data = next;
            payload_bytes = 72u;
        } else if (type == QW_PE_EVENT_REPLACE_IMAGE8) {
            uint64_t need;
            uint32_t components;
            uint32_t encoding;
            if (width == 0u || height == 0u || data_size < 2u ||
                (uint64_t)width * (uint64_t)height > (uint64_t)SIZE_MAX / 3u ||
                data_size > (uint64_t)(journal_end - next)) {
                status = qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                                    data_size > (uint64_t)(journal_end - next)
                                        ? QW_PDF_EDIT_PROJECT_ERROR_TRUNCATED
                                        : QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                                    "project image replace event length is "
                                    "invalid");
                goto replay_fail;
            }
            components = next[0];
            encoding = next[1];
            need = 2u + (uint64_t)width * (uint64_t)height *
                            (uint64_t)components;
            if ((components != 1u && components != 3u) || encoding > 1u ||
                data_size != need) {
                status = qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                                    QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                                    "project image replace event payload is "
                                    "invalid");
                goto replay_fail;
            }
            event_data = next;
            payload_bytes = (size_t)data_size;
        } else if (type == QW_PE_EVENT_REPLACE || type == QW_PE_EVENT_REPLACE_ALL ||
            type == QW_PE_EVENT_REPLACE_ALPHA) {
            uint64_t expected;
            if (width == 0u || height == 0u ||
                (uint64_t)width * (uint64_t)height > (uint64_t)SIZE_MAX / 4u) {
                status = qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                                    QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                                    "project replace event dimensions are "
                                    "invalid");
                goto replay_fail;
            }
            expected = (uint64_t)width * (uint64_t)height * 4u;
            if (data_size != expected ||
                data_size > (uint64_t)(journal_end - next)) {
                status = qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                                    data_size > (uint64_t)(journal_end - next)
                                        ? QW_PDF_EDIT_PROJECT_ERROR_TRUNCATED
                                        : QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                                    "project replace event data length is "
                                    "invalid");
                goto replay_fail;
            }
            event_data = next;
            payload_bytes = (size_t)data_size;
        } else if (type == QW_PE_EVENT_GRAYSCALE ||
                   type == QW_PE_EVENT_DELETE) {
            if (width != 0u || height != 0u || data_size != 0u) {
                status = qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                                    QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                                    "project draw event carries unexpected "
                                    "fields");
                goto replay_fail;
            }
        } else if (type == QW_PE_EVENT_UNDO || type == QW_PE_EVENT_REDO) {
            if (instance_id != 0u || width != 0u || height != 0u ||
                data_size != 0u) {
                status = qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                                    QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                                    "project history event carries "
                                    "unexpected fields");
                goto replay_fail;
            }
        } else if (type == QW_PE_EVENT_HISTORY_LIMIT) {
            if (instance_id != 0u || width != 0u || height != 0u ||
                data_size > QW_PDF_EDIT_HISTORY_MAX_LIMIT) {
                status = qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                                    QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                                    "project history-limit event is invalid");
                goto replay_fail;
            }
        } else if (type == QW_PE_EVENT_PAGE_ROTATE) {
            if (width != 0u || height != 0u || data_size > 270u ||
                (data_size % 90u) != 0u ||
                instance_id > (uint64_t)SIZE_MAX) {
                status = qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                                    QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                                    "project page-rotate event is invalid");
                goto replay_fail;
            }
        } else if (type == QW_PE_EVENT_ROTATE_DRAW) {
            if (width != 0u || height != 0u || data_size > 270u ||
                (data_size % 90u) != 0u) {
                status = qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                                    QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                                    "project draw-rotate event is invalid");
                goto replay_fail;
            }
        } else {
            status = qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                                QW_PDF_EDIT_PROJECT_ERROR_INVALID_EVENT,
                                "project journal contains an unknown event "
                                "type");
            goto replay_fail;
        }
        if ((size_t)(journal_end - next) < payload_bytes) {
            status = qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                                QW_PDF_EDIT_PROJECT_ERROR_TRUNCATED,
                                "project event data exceeds the journal");
            goto replay_fail;
        }
        cursor = next + payload_bytes;
        switch (type) {
            case QW_PE_EVENT_GRAYSCALE:
                status = qw_pdf_edit_grayscale(edit, instance_id, NULL, NULL);
                break;
            case QW_PE_EVENT_REPLACE: {
                QwPdfEditRgba8 block;
                memset(&block, 0, sizeof(block));
                block.width = width;
                block.height = height;
                block.pixels = event_data;
                block.size = (size_t)data_size;
                status = qw_pdf_edit_replace_draw_rgba8(
                    edit, instance_id, &block, NULL, NULL);
                break;
            }
            case QW_PE_EVENT_DELETE:
                status = qw_pdf_edit_delete_draw(edit, instance_id, NULL, NULL);
                break;
            case QW_PE_EVENT_REPLACE_ALL: {
                QwPdfEditRgba8 block;
                memset(&block, 0, sizeof(block));
                block.width = width;
                block.height = height;
                block.pixels = event_data;
                block.size = (size_t)data_size;
                status = qw_pdf_edit_replace_all_rgba8(
                    edit, instance_id, &block, NULL, NULL);
                break;
            }
            case QW_PE_EVENT_REPLACE_ALPHA: {
                QwPdfEditRgba8 block;
                memset(&block, 0, sizeof(block));
                block.width = width;
                block.height = height;
                block.pixels = event_data;
                block.size = (size_t)data_size;
                status = qw_pdf_edit_replace_draw_rgba8_alpha(
                    edit, instance_id, &block, NULL, NULL);
                break;
            }
            case QW_PE_EVENT_REPLACE_GRAY_ALPHA: {
                QwPdfEditGray8Alpha block;
                uint64_t count = (uint64_t)width * (uint64_t)height;
                memset(&block, 0, sizeof(block));
                block.width = width;
                block.height = height;
                block.gray = event_data;
                block.gray_size = (size_t)count;
                if (data_size == 2u * count) {
                    block.alpha = event_data + (size_t)count;
                    block.alpha_size = (size_t)count;
                }
                status = qw_pdf_edit_replace_draw_gray8_alpha_resized(
                    edit, instance_id, &block, NULL, NULL);
                break;
            }
            case QW_PE_EVENT_PAGE_BOXES: {
                uint32_t box_page = qw_pe_read_u32(event_data + 0u);
                uint32_t box_flags = qw_pe_read_u32(event_data + 4u);
                double box_media[4];
                double box_crop[4];
                size_t box_index;
                int box_values_ok = 1;
                if (box_flags == 0u || (box_flags & ~3u) != 0u) {
                    box_values_ok = 0;
                }
                for (box_index = 0u; box_index < 4u; box_index++) {
                    box_media[box_index] = qw_pe_bits_to_double(
                        qw_pe_read_u64(event_data + 8u + 8u * box_index));
                    box_crop[box_index] = qw_pe_bits_to_double(
                        qw_pe_read_u64(event_data + 40u + 8u * box_index));
                    if (!isfinite(box_media[box_index]) ||
                        !isfinite(box_crop[box_index])) {
                        box_values_ok = 0;
                    }
                }
                if (!box_values_ok) {
                    status = QW_STATUS_ERR_FORMAT;
                    break;
                }
                status = qw_pe_apply_page_boxes(edit, (size_t)box_page,
                                                box_media, box_crop,
                                                box_flags, NULL);
                break;
            }
            case QW_PE_EVENT_REPLACE_IMAGE8: {
                QwPdfEditImage8 block;
                memset(&block, 0, sizeof(block));
                block.struct_size = sizeof(block);
                block.width = width;
                block.height = height;
                block.components = (int)event_data[0];
                block.encoding = (uint32_t)event_data[1];
                block.samples = event_data + 2u;
                block.samples_size = (size_t)data_size - 2u;
                block.allow_lossy =
                    block.encoding == QW_PDF_EDIT_IMAGE_ENCODING_JPEG ? 1 : 0;
                status = qw_pdf_edit_replace_draw_image8(
                    edit, instance_id, &block, NULL, NULL);
                break;
            }
            case QW_PE_EVENT_UNDO:
                status = qw_pdf_edit_undo(edit, NULL);
                break;
            case QW_PE_EVENT_REDO:
                status = qw_pdf_edit_redo(edit, NULL);
                break;
            case QW_PE_EVENT_HISTORY_LIMIT:
                status = qw_pdf_edit_set_history_limit(
                    edit, (size_t)data_size, NULL);
                break;
            case QW_PE_EVENT_PAGE_ROTATE:
                status = qw_pdf_edit_page_rotate(
                    edit, (size_t)instance_id, (int)data_size, NULL);
                break;
            case QW_PE_EVENT_ROTATE_DRAW:
                status = qw_pdf_edit_rotate_draw(
                    edit, instance_id, (int)data_size, NULL, NULL);
                break;
            default:
                status = QW_STATUS_ERR_FORMAT;
                break;
        }
        if (status != QW_STATUS_OK) {
            if (status == QW_STATUS_ERR_OUT_OF_MEMORY) {
                (void)qw_pe_fail(report, status, "internal/out_of_memory",
                                 "out of memory replaying project journal");
            } else {
                (void)qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                                 QW_PDF_EDIT_PROJECT_ERROR_INVALID_EVENT,
                                 "a project journal event could not be "
                                 "replayed");
            }
            goto replay_fail;
        }
    }
    if (cursor != journal_end) {
        status = qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                            QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                            "project journal has trailing unconsumed bytes");
        goto replay_fail;
    }
    {
        QwPdfEditHistoryInfo actual;
        QwPdfEditHistoryInfo expected;
        memset(&expected, 0, sizeof(expected));
        expected.history_limit = (size_t)qw_pe_read_u64(footer + 0u);
        expected.undo_depth = (size_t)qw_pe_read_u64(footer + 8u);
        expected.redo_depth = (size_t)qw_pe_read_u64(footer + 16u);
        expected.state_count = (size_t)qw_pe_read_u64(footer + 24u);
        expected.revision = qw_pe_read_u64(footer + 32u);
        expected.next_revision = qw_pe_read_u64(footer + 40u);
        expected.dropped_state_count = (size_t)qw_pe_read_u64(footer + 48u);
        expected.cleared_redo_count = (size_t)qw_pe_read_u64(footer + 56u);
        if (qw_pdf_edit_history_info(edit, &actual) != QW_STATUS_OK ||
            edit->event_count != (size_t)event_count ||
            memcmp(&actual, &expected, sizeof(actual)) != 0) {
            status = qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                                QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                                "project history footer does not match the "
                                "replayed journal state");
            goto replay_fail;
        }
    }
    *out_edit = edit;
    return QW_STATUS_OK;

replay_fail:
    if (edit != NULL) {
        qw_pdf_edit_close(edit);
    }
    if (out_edit != NULL) {
        *out_edit = NULL;
    }
    return status;
}
