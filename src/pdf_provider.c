#include <string.h>

#include "quirewise/pdf/pdf.h"
#include "quirewise/pdf/internal/pdf_internal.h"
#include "pdf_provider_project.h"

/* ------------------------------------------------------------ helpers --- */

static double qw_pdf_text_confidence(const QwPdfTextRun *run) {
    (void)run;
    /* Without font widths the box is approximated; text decoding is exact when
     * a ToUnicode map or a known encoding is present. */
    return 0.80;
}

static double qw_pdf_media_width(const QwPdfPage *page) {
    return page->media_x1 > page->media_x0 ? page->media_x1 - page->media_x0
                                           : 612.0;
}

static double qw_pdf_media_height(const QwPdfPage *page) {
    return page->media_y1 > page->media_y0 ? page->media_y1 - page->media_y0
                                           : 792.0;
}

static double qw_pdf_ir_width(const QwPdfPage *page) {
    int rotate = page->rotate < 0 ? 0 : page->rotate % 360;
    return (rotate == 90 || rotate == 270) ? qw_pdf_media_height(page)
                                           : qw_pdf_media_width(page);
}

static double qw_pdf_ir_height(const QwPdfPage *page) {
    int rotate = page->rotate < 0 ? 0 : page->rotate % 360;
    return (rotate == 90 || rotate == 270) ? qw_pdf_media_width(page)
                                           : qw_pdf_media_height(page);
}

/* Maps a PDF-space box (origin bottom-left) into IR space (top-left, y down),
 * normalising the page rotation. */
static void qw_pdf_to_ir_bbox(const QwPdfPage *page, QwBBox *bbox) {
    double x0 = bbox->x0;
    double y0 = bbox->y0;
    double x1 = bbox->x1;
    double y1 = bbox->y1;
    int rotate = page->rotate < 0 ? 0 : page->rotate % 360;
    double mx0 = page->media_x0;
    double my0 = page->media_y0;
    double mx1 = page->media_x1;
    double my1 = page->media_y1;

    if (rotate == 90) {
        bbox->x0 = y0 - my0;
        bbox->x1 = y1 - my0;
        bbox->y0 = mx1 - x1;
        bbox->y1 = mx1 - x0;
    } else if (rotate == 180) {
        bbox->x0 = mx1 - x1;
        bbox->x1 = mx1 - x0;
        bbox->y0 = y0 - my0;
        bbox->y1 = y1 - my0;
    } else if (rotate == 270) {
        bbox->x0 = my1 - y1;
        bbox->x1 = my1 - y0;
        bbox->y0 = x0 - mx0;
        bbox->y1 = x1 - mx0;
    } else {
        bbox->x0 = x0 - mx0;
        bbox->x1 = x1 - mx0;
        bbox->y0 = my1 - y1;
        bbox->y1 = my1 - y0;
    }
    if (bbox->x1 < bbox->x0) {
        double swap = bbox->x0;
        bbox->x0 = bbox->x1;
        bbox->x1 = swap;
    }
    if (bbox->y1 < bbox->y0) {
        double swap = bbox->y0;
        bbox->y0 = bbox->y1;
        bbox->y1 = swap;
    }
}

static void qw_pdf_copy_metadata(QwDocumentBuilder *builder,
                                 QwPdfDocument *document) {
    QwMetadata *metadata = qw_document_builder_metadata(builder);
    QwPdfObj *info = qw_pdf_info(document);
    if (metadata == NULL || info == NULL) {
        return;
    }
    metadata->title = qw_pdf_string_text(document, qw_pdf_dict_get(document, info, "Title"));
    metadata->author = qw_pdf_string_text(document, qw_pdf_dict_get(document, info, "Author"));
    metadata->subject = qw_pdf_string_text(document, qw_pdf_dict_get(document, info, "Subject"));
    metadata->keywords = qw_pdf_string_text(document, qw_pdf_dict_get(document, info, "Keywords"));
    metadata->creator = qw_pdf_string_text(document, qw_pdf_dict_get(document, info, "Creator"));
    metadata->producer = qw_pdf_string_text(document, qw_pdf_dict_get(document, info, "Producer"));
    metadata->created = qw_pdf_string_text(document, qw_pdf_dict_get(document, info, "CreationDate"));
    metadata->modified = qw_pdf_string_text(document, qw_pdf_dict_get(document, info, "ModDate"));
}

/* ---------------------------------------------------------------- read --- */

static int qw_pdf_read(const QwProvider *provider, QwSource *source,
                       const QwReadOptions *options, QwDocumentBuilder *builder,
                       QwReport *report) {
    QwArena *arena = qw_document_builder_arena(builder);
    QwLimits limits;
    QwBuffer raw;
    QwSource memory_source;
    uint8_t *raw_copy;
    size_t raw_size = 0u;
    QwError raw_error;
    QwPdfDocument *document = NULL;
    size_t page_count;
    size_t first = 0;
    size_t last;
    size_t index;
    int status;
    int repair_level = QW_REPAIR_NONE;

    (void)provider;
    qw_limits_init(&limits);
    if (options != NULL) {
        limits = options->limits;
        repair_level = options->repair_level;
    }
    qw_limits_apply_defaults(&limits);

    /* Read the source once so the same bytes can be preserved for a byte-exact
     * PDF-to-PDF passthrough. */
    qw_buffer_init(&raw);
    qw_error_clear(&raw_error);
    status = qw_source_read_all(source, &raw, &limits, &raw_error);
    if (status != QW_STATUS_OK) {
        if (report != NULL) {
            qw_report_set_error(report, &raw_error);
        }
        qw_buffer_free(&raw);
        return status;
    }
    raw_size = raw.size;
    raw_copy = (uint8_t *)qw_arena_alloc(arena, raw_size, 1);
    if (raw_copy == NULL) {
        qw_buffer_free(&raw);
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    memcpy(raw_copy, raw.data, raw_size);
    qw_buffer_free(&raw);
    if (qw_source_memory(raw_copy, raw_size, &memory_source) != QW_STATUS_OK) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    status = qw_pdf_open(&memory_source, &limits, repair_level,
                         options != NULL ? options->password : NULL, arena,
                         &document, report);
    /* The document copies the bytes into its arena during open, so the
     * wrapper source must be released on both the success and failure paths. */
    qw_source_close(&memory_source);
    if (status != QW_STATUS_OK) {
        return status;
    }
    if (qw_pdf_is_encrypted(document) && !qw_pdf_crypt_ready(document)) {
        QwError error;
        qw_error_set(&error, QW_STATUS_ERR_SECURITY, "pdf/encrypted",
                     "encrypted PDFs are not supported yet");
        qw_error_set_remediation(&error,
                                 "decrypt the document or remove the password");
        if (report != NULL) {
            qw_report_set_error(report, &error);
        }
        qw_pdf_close(document);
        return QW_STATUS_ERR_SECURITY;
    }

    page_count = qw_pdf_page_count(document);
    if (page_count == 0) {
        QwError error;
        qw_error_set(&error, QW_STATUS_ERR_FORMAT, "pdf/no_pages",
                     "the document has no readable pages");
        if (report != NULL) {
            qw_report_set_error(report, &error);
        }
        qw_pdf_close(document);
        return QW_STATUS_ERR_FORMAT;
    }
    if (limits.max_pages > 0 && page_count > limits.max_pages) {
        QwError error;
        qw_error_set(&error, QW_STATUS_ERR_RESOURCE_LIMIT, "pdf/page_budget",
                     "the document exceeds the configured page budget");
        if (report != NULL) {
            qw_report_set_error(report, &error);
        }
        qw_pdf_close(document);
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    last = page_count - 1;
    if (options != NULL && options->has_page_range) {
        first = options->page_first < page_count ? options->page_first : page_count - 1;
        last = options->page_last;
        if (last == (size_t)-1 || last >= page_count) {
            last = page_count - 1;
        }
        if (last < first) {
            last = first;
        }
    }

    if (repair_level == QW_REPAIR_NONE &&
        (options == NULL || !options->has_page_range)) {
        if (qw_document_builder_set_raw_source(builder, raw_copy, raw_size) !=
            QW_STATUS_OK) {
            qw_pdf_close(document);
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
    }
    qw_pdf_copy_metadata(builder, document);
    qw_document_builder_set_provenance_confidence(builder, 0.80, 1);
    if (options != NULL && options->metadata_only) {
        QwMetadata *metadata = qw_document_builder_metadata(builder);
        if (metadata != NULL) {
            metadata->page_count = last - first + 1u;
            metadata->has_page_count = 1;
        }
        if (report != NULL) {
            qw_report_metrics(report)->pages = last - first + 1u;
        }
        qw_pdf_close(document);
        return QW_STATUS_OK;
    }

    {
        /* The Fixed view is the fidelity projection (legacy text runs,
         * real source images and synthetic glyph images gated by text_only /
         * skip_glyph_images). When the caller requests the Flow view through
         * QwReadOptions.view_hints (the CLI sets FIXED|FLOW for read and
         * convert), the logical Flow view is built from the semantic
         * page analysis, the reading order and the legacy text runs; losses
         * the IR cannot express are recorded on the report. The default
         * (view_hints = 0) stays Fixed-only so existing direct qw_read /
         * qw_convert consumers and the fidelity contracts are unchanged. */
        QwPdfProviderFlow flow;
        int want_flow = options != NULL &&
                        (options->view_hints &
                         QW_VIEW_MASK(QW_VIEW_FLOW)) != 0u;
        unsigned extract_flags =
            (options != NULL &&
             (options->text_only || options->skip_glyph_images))
                ? QW_PDF_TEXT_SKIP_GLYPH_IMAGES
                : 0u;

        memset(&flow, 0, sizeof(flow));
        if (want_flow) {
            flow.section = qw_builder_add_flow_section(builder);
            if (flow.section == NULL) {
                qw_pdf_close(document);
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
        }
        for (index = first; index <= last; index++) {
            const QwPdfPage *page = qw_pdf_page(document, index);
            QwFixedPage *fixed_page;
            QwPdfPageText text;
            size_t run_index;

            if (page == NULL) {
                continue;
            }
            memset(&text, 0, sizeof(text));
            status = qw_pdf_extract_text_ex(document, page, arena, &text,
                                            extract_flags, report);
            if (status != QW_STATUS_OK) {
                qw_pdf_close(document);
                return status;
            }
            fixed_page = qw_builder_add_fixed_page(
                builder, qw_pdf_ir_width(page), qw_pdf_ir_height(page),
                page->rotate);
            if (fixed_page == NULL) {
                qw_pdf_close(document);
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            if (qw_fixed_page_reserve_blocks(fixed_page, text.run_count) !=
                QW_STATUS_OK) {
                qw_pdf_close(document);
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            for (run_index = 0; run_index < text.run_count; run_index++) {
                const QwPdfTextRun *run = &text.runs[run_index];
                QwBBox bbox = run->bbox;
                qw_pdf_to_ir_bbox(page, &bbox);
                if (run->is_image) {
                    QwFixedBlock *block =
                        qw_fixed_page_add_block(fixed_page, QW_FIXED_IMAGE);
                    if (block == NULL) {
                        qw_pdf_close(document);
                        return QW_STATUS_ERR_OUT_OF_MEMORY;
                    }
                    block->bbox = bbox;
                    block->image.href = run->image_name;
                    block->image.name = run->image_name;
                    block->image.pixel_width = run->image_width;
                    block->image.pixel_height = run->image_height;
                    block->image.data = run->image_data;
                    block->image.size = run->image_size;
                    block->image.media_type = run->image_media_type;
                    block->has_confidence = 1;
                    block->confidence = 0.6;
                    continue;
                }
                {
                    QwFixedBlock *block =
                        qw_fixed_page_add_block(fixed_page, QW_FIXED_TEXT);
                    QwFixedTextRun *text_run;
                    if (block == NULL) {
                        qw_pdf_close(document);
                        return QW_STATUS_ERR_OUT_OF_MEMORY;
                    }
                    block->bbox = bbox;
                    block->has_confidence = 1;
                    block->confidence = qw_pdf_text_confidence(run);
                    text_run = qw_fixed_block_add_text_run(block);
                    if (text_run == NULL) {
                        qw_pdf_close(document);
                        return QW_STATUS_ERR_OUT_OF_MEMORY;
                    }
                    text_run->text = run->text;
                    text_run->bbox = bbox;
                    text_run->font_name = run->font_name;
                    text_run->font_size = run->font_size;
                    text_run->color = run->color;
                }
            }
            if (want_flow) {
                status = qw_pdf_provider_project_page(
                    &flow, document, page, &text, index, arena, report);
                if (status != QW_STATUS_OK) {
                    qw_pdf_close(document);
                    return status;
                }
            }
        }
    }

    qw_pdf_close(document);
    return QW_STATUS_OK;
}

/* ------------------------------------------------------------ provider --- */

static const char *const qw_pdf_formats[] = {"pdf"};
static const QwExtension qw_pdf_extensions[] = {{".pdf", "pdf"}};
static const QwMagic qw_pdf_magic[] = {
    {(const uint8_t *)"%PDF-", sizeof("%PDF-") - 1u, 0u, "pdf", 100}};
static const char *const qw_pdf_oracles[] = {"pypdf", "mutool", "verapdf"};
static const char *const qw_pdf_targets[] = {"pdf"};

static const QwProvider qw_pdf_provider_descriptor = {
    "pdf",
    "1",
    qw_pdf_formats,
    1,
    qw_pdf_extensions,
    1,
    {QW_VIEW_MASK(QW_VIEW_FIXED) | QW_VIEW_MASK(QW_VIEW_FLOW), QW_TIER_T1,
     QW_QUALITY_A,
     QW_REPAIR_MASK_R1 | QW_REPAIR_MASK_R2 | QW_REPAIR_MASK_R3, qw_pdf_read},
    {qw_pdf_targets, 1,
     QW_VIEW_MASK(QW_VIEW_FLOW) | QW_VIEW_MASK(QW_VIEW_FIXED),
     QW_VIEW_MASK(QW_VIEW_FLOW),
     QW_FEATURE_TEXT | QW_FEATURE_STYLE | QW_FEATURE_TABLE | QW_FEATURE_LINK |
         QW_FEATURE_IMAGE | QW_FEATURE_METADATA,
     QW_TIER_T1, QW_QUALITY_B, qw_pdf_write},
    {0, 0, 0, 0, 0, 0, 0},
    {"corpus/quirewise-pdf/pdf@1.0", qw_pdf_oracles, 3, "reports/quirewise-pdf/pdf.json"},
    qw_pdf_magic,
    1};

const QwProvider *quirewise_pdf_provider(void) {
    return &qw_pdf_provider_descriptor;
}

QwStatus quirewise_pdf_register(QwError *error) {
    return qw_registry_register(&qw_pdf_provider_descriptor, error);
}
