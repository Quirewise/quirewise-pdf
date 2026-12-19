/* PDF document assembly: object numbering, page/font resources, catalog and
 * the PDF/A output profile. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/pdf/pdf.h"
#include "quirewise/pdf/internal/pdf_internal.h"
#include "font/pdf_font.h"
#include "pdf_write_private.h"

/* ------------------------------------------------------------- document --- */

/* UTF-8 -> UTF-16BE hex string for metadata; plain literal for ASCII. */
static int qw_pdfw_has_non_ascii(const char *text) {
    const unsigned char *cursor = (const unsigned char *)text;
    while (cursor != NULL && *cursor != '\0') {
        if (*cursor >= 0x80u) {
            return 1;
        }
        cursor++;
    }
    return 0;
}

static void qw_pdfw_utf16_hex(QwBuffer *out, const char *text) {
    static const char hex[] = "0123456789ABCDEF";
    const unsigned char *cursor = (const unsigned char *)text;
    qw_buffer_append_byte(out, '<');
    while (cursor != NULL && *cursor != '\0') {
        uint32_t code;
        if (*cursor < 0x80u) {
            code = *cursor;
            cursor += 1;
        } else if ((*cursor & 0xE0u) == 0xC0u && cursor[1] != '\0') {
            code = ((uint32_t)(*cursor & 0x1Fu) << 6) |
                   ((uint32_t)cursor[1] & 0x3Fu);
            cursor += 2;
        } else if ((*cursor & 0xF0u) == 0xE0u && cursor[1] != '\0' &&
                   cursor[2] != '\0') {
            code = ((uint32_t)(*cursor & 0x0Fu) << 12) |
                   (((uint32_t)cursor[1] & 0x3Fu) << 6) |
                   ((uint32_t)cursor[2] & 0x3Fu);
            cursor += 3;
        } else {
            code = 0xFFFDu;
            cursor += 1;
        }
        if (code > 0xFFFFu) {
            uint32_t value = code - 0x10000u;
            uint16_t high = (uint16_t)(0xD800u + (value >> 10));
            uint16_t low = (uint16_t)(0xDC00u + (value & 0x3FFu));
            qw_pdfw_printf(out, "%c%c%c%c", hex[(high >> 12) & 0xFu],
                           hex[(high >> 8) & 0xFu], hex[(high >> 4) & 0xFu],
                           hex[high & 0xFu]);
            qw_pdfw_printf(out, "%c%c%c%c", hex[(low >> 12) & 0xFu],
                           hex[(low >> 8) & 0xFu], hex[(low >> 4) & 0xFu],
                           hex[low & 0xFu]);
        } else {
            unsigned unit = (unsigned)code;
            qw_pdfw_printf(out, "%c%c%c%c", hex[(unit >> 12) & 0xFu],
                           hex[(unit >> 8) & 0xFu], hex[(unit >> 4) & 0xFu],
                           hex[unit & 0xFu]);
        }
    }
    qw_buffer_append_byte(out, '>');
    (void)hex;
}

static void qw_pdfw_info_string(QwBuffer *out, const char *text) {
    if (text == NULL || text[0] == '\0') {
        return;
    }
    if (qw_pdfw_has_non_ascii(text)) {
        QwBuffer hex;
        size_t index;
        qw_buffer_init(&hex);
        qw_pdfw_utf16_hex(&hex, text);
        qw_buffer_append_byte(out, '<');
        qw_pdfw_puts(out, "FEFF");
        for (index = 0; index < hex.size; index++) {
            if (hex.data[index] != '<' && hex.data[index] != '>') {
                qw_buffer_append_byte(out, hex.data[index]);
            }
        }
        qw_buffer_append_byte(out, '>');
        qw_buffer_free(&hex);
        return;
    }
    qw_pdfw_string(out, text, NULL);
}

static void qw_pdfw_xml_text(QwBuffer *out, const char *text) {
    const char *cursor = text != NULL ? text : "";
    for (; *cursor != '\0'; cursor++) {
        switch (*cursor) {
        case '&':
            qw_pdfw_puts(out, "&amp;");
            break;
        case '<':
            qw_pdfw_puts(out, "&lt;");
            break;
        case '>':
            qw_pdfw_puts(out, "&gt;");
            break;
        case '"':
            qw_pdfw_puts(out, "&quot;");
            break;
        case '\'':
            qw_pdfw_puts(out, "&apos;");
            break;
        default:
            qw_buffer_append_byte(out, (uint8_t)*cursor);
            break;
        }
    }
}

static int qw_pdfw_write_info(QwBuffer *out, const QwMetadata *metadata) {
    int first = 1;
    qw_pdfw_puts(out, "<<");
    if (metadata != NULL) {
        static const struct {
            const char *key;
            const char *value;
        } fields[] = {{"/Title", NULL},
                                   {"/Author", NULL},
                                   {"/Subject", NULL}};
        const char *values[3];
        size_t i;
        values[0] = metadata->title;
        values[1] = metadata->author;
        values[2] = metadata->subject;
        for (i = 0; i < 3; i++) {
            if (values[i] != NULL && values[i][0] != '\0') {
                if (!first) {
                    qw_pdfw_puts(out, " ");
                }
                qw_pdfw_printf(out, "%s ", fields[i].key);
                qw_pdfw_info_string(out, values[i]);
                first = 0;
            }
        }
    }
    if (!first) {
        qw_pdfw_puts(out, " ");
    }
    qw_pdfw_puts(out, "/Creator (Quirewise) /Producer (Quirewise)>>");
    return QW_STATUS_OK;
}

/*
 * Shared document assembler for the Flow writer and the positioned PDF
 * dialect writer. The caller has already created every page, embedded or
 * decoded the images and chosen the font subsets; this function numbers
 * objects, emits fonts/images/metadata/info/xref and writes the file once.
 * It frees only its own buffers; writer pages, subsets and fonts stay with
 * the caller's cleanup path.
 */
int qw_pdfw_document_write(QwPdfWriter *writer, const QwDocument *document,
                           QwPdfFont *embedded_font, QwPdfFont *cjk_font,
                           int have_subset,
                           const QwPdfFontSubset *font_subset,
                           int have_cjk_subset,
                           const QwPdfFontSubset *cjk_subset,
                           const QwPdfWGlyphs *cjk_glyphs, int pdfa,
                           int pdfa_part, QwSink *sink) {
    QwArena *arena = writer->arena;
    const QwMetadata *metadata =
        document != NULL ? qw_document_metadata(document) : NULL;
    QwBuffer out;
    size_t base;
    size_t page_objects;
    size_t content_objects;
    size_t font_object_count;
    size_t image_objects;
    size_t next_mask;
    size_t image_start;
    size_t annotation_start;
    size_t annotation_count = 0;
    size_t info_object;
    size_t total_objects;
    size_t *offsets;
    size_t i;
    int status = QW_STATUS_OK;
    size_t pdfa_start = 0u;
    size_t metadata_object = 0u;
    size_t icc_object = 0u;
    size_t intent_object = 0u;

    qw_buffer_init(&out);
    font_object_count =
        (embedded_font != NULL || (cjk_font != NULL && cjk_glyphs->count > 0u))
            ? 18u
            : 9u;
    for (i = 0; i < writer->page_count; i++) {
        annotation_count += writer->pages[i].link_count;
    }
    page_objects = writer->page_count;
    content_objects = writer->page_count;
    base = 3; /* 1 catalog, 2 pages tree */
    image_objects = writer->image_count;
    for (i = 0; i < writer->image_count; ++i) {
        if (writer->images[i].alpha != NULL) ++image_objects;
    }
    image_start = base + page_objects + content_objects + font_object_count;
    if (pdfa) {
        pdfa_start = image_start + image_objects;
        metadata_object = pdfa_start;
        icc_object = pdfa_start + 1u;
        intent_object = pdfa_start + 2u;
        annotation_start = pdfa_start + 3u;
    } else {
        annotation_start = image_start + image_objects;
    }
    info_object = annotation_start + annotation_count;
    total_objects = info_object;

    offsets = (size_t *)qw_arena_alloc(
        arena, (total_objects + 1u) * sizeof(size_t), sizeof(size_t));
    if (offsets == NULL) {
        status = QW_STATUS_ERR_OUT_OF_MEMORY;
        goto done;
    }
    memset(offsets, 0, (total_objects + 1u) * sizeof(size_t));

    qw_pdfw_puts(&out, pdfa && pdfa_part == 1 ? "%PDF-1.4\n%\xE2\xE3\xCF\xD3\n"
                                              : "%PDF-1.7\n%\xE2\xE3\xCF\xD3\n");
    /* 1: catalog */
    offsets[1] = out.size;
    offsets[1] = out.size;
    if (pdfa) {
        qw_pdfw_printf(&out,
                       "1 0 obj\n<< /Type /Catalog /Pages 2 0 R "
                       "/Metadata %lu 0 R /OutputIntents [%lu 0 R] "
                       "/MarkInfo << /Marked true >> /Lang (en-US) "
                       "/ViewerPreferences << /DisplayDocTitle true >> "
                       ">>\nendobj\n",
                       (unsigned long)metadata_object,
                       (unsigned long)intent_object);
    } else {
        qw_pdfw_printf(&out,
                       "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
    }
    /* 2: pages tree */
    offsets[2] = out.size;
    qw_pdfw_puts(&out, "2 0 obj\n<< /Type /Pages /Kids [");
    for (i = 0; i < page_objects; i++) {
        qw_pdfw_printf(&out, "%lu 0 R ", (unsigned long)(base + i));
    }
    qw_pdfw_printf(&out, "] /Count %lu >>\nendobj\n",
                   (unsigned long)page_objects);
    /* page objects */
    for (i = 0; i < page_objects; i++) {
        size_t page_number = base + i;
        size_t content_number = base + page_objects + i;
        size_t annot_number = annotation_start;
        size_t j;
        size_t annot_index = 0;
        offsets[page_number] = out.size;
        qw_pdfw_printf(&out,
                       "%lu 0 obj\n<< /Type /Page /Parent 2 0 R "
                       "/MediaBox [0 0 %.0f %.0f] /Resources << /Font << ",
                       (unsigned long)page_number, writer->pages[i].width,
                       writer->pages[i].height);
        if (!pdfa) {
            for (j = 0; j < 7u; j++) {
                qw_pdfw_printf(&out, "/F%lu %lu 0 R ",
                               (unsigned long)(j + 1u),
                               (unsigned long)(base + page_objects +
                                               content_objects + j));
            }
        }
        if (embedded_font != NULL) {
            qw_pdfw_printf(&out, "/F8 %lu 0 R ",
                           (unsigned long)(base + page_objects +
                                           content_objects + 9u));
        }
        if (cjk_font != NULL && cjk_glyphs->count > 0u) {
            qw_pdfw_printf(&out, "/F9 %lu 0 R ",
                           (unsigned long)(base + page_objects +
                                           content_objects + 13u));
        }
        qw_pdfw_printf(&out, ">>");
        if (writer->pages[i].image_count > 0u) {
            qw_pdfw_puts(&out, " /XObject << ");
            for (j = 0; j < writer->pages[i].image_count; j++) {
                size_t image_id = writer->pages[i].image_ids[j];
                qw_pdfw_printf(&out, "/Im%lu %lu 0 R ",
                               (unsigned long)(image_id + 1u),
                               (unsigned long)(image_start + image_id));
            }
            qw_pdfw_puts(&out, ">>");
        }
        qw_pdfw_printf(&out, " >> /Contents %lu 0 R",
                       (unsigned long)content_number);
        for (j = 0; j < i; j++) {
            annot_number += writer->pages[j].link_count;
        }
        if (writer->pages[i].link_count > 0) {
            qw_pdfw_puts(&out, " /Annots [");
            for (j = 0; j < writer->pages[i].link_count; j++) {
                qw_pdfw_printf(&out, "%lu 0 R ",
                               (unsigned long)(annot_number + j));
            }
            qw_pdfw_puts(&out, "]");
        }
        qw_pdfw_puts(&out, " >>\nendobj\n");
        (void)annot_index;
    }
    /* content streams */
    for (i = 0; i < page_objects; i++) {
        size_t content_number = base + page_objects + i;
        offsets[content_number] = out.size;
        qw_pdfw_printf(&out, "%lu 0 obj\n<< /Length %lu >>\nstream\n",
                       (unsigned long)content_number,
                       (unsigned long)writer->pages[i].content.size);
        qw_buffer_append(&out, writer->pages[i].content.data,
                         writer->pages[i].content.size);
        qw_pdfw_puts(&out, "\nendstream\nendobj\n");
    }
    /* fonts: F1..F6 base-14 Type1, F7 non-embedded CJK Type0 + descendant */
    for (i = 0; i < font_object_count; i++) {
        size_t font_number = base + page_objects + content_objects + i;
        offsets[font_number] = out.size;
        if ((pdfa && i < 9u) ||
            (i >= 9u && i <= 12u && embedded_font == NULL) ||
            (i >= 13u &&
             (cjk_font == NULL || cjk_glyphs->count == 0u))) {
            qw_pdfw_printf(&out, "%lu 0 obj\nnull\nendobj\n",
                           (unsigned long)font_number);
            continue;
        }
        if (i < 6u) {
            qw_pdfw_printf(&out,
                           "%lu 0 obj\n<< /Type /Font /Subtype /Type1 "
                           "/BaseFont /%s /Encoding /WinAnsiEncoding >>\n"
                           "endobj\n",
                           (unsigned long)font_number,
                           qw_pdfw_font_basename(i));
        } else if (i == 6u) {
            qw_pdfw_printf(&out,
                           "%lu 0 obj\n<< /Type /Font /Subtype /Type0 "
                           "/BaseFont /STSong-Light /Encoding /UniGB-UCS2-H "
                           "/DescendantFonts [%lu 0 R] >>\nendobj\n",
                           (unsigned long)font_number,
                           (unsigned long)(font_number + 1u));
        } else if (i == 7u) {
            qw_pdfw_printf(&out,
                           "%lu 0 obj\n<< /Type /Font /Subtype /CIDFontType0 "
                           "/BaseFont /STSong-Light /CIDSystemInfo "
                           "<< /Registry (Adobe) /Ordering (GB1) "
                           "/Supplement 4 >> /FontDescriptor %lu 0 R "
                           "/DW 1000 >>\nendobj\n",
                           (unsigned long)font_number,
                           (unsigned long)(font_number + 1u));
        } else if (i == 8u) {
            qw_pdfw_printf(&out,
                           "%lu 0 obj\n<< /Type /FontDescriptor "
                           "/FontName /STSong-Light /Flags 6 "
                           "/FontBBox [-25 -254 1000 880] /ItalicAngle 0 "
                           "/Ascent 880 /Descent -120 /CapHeight 880 "
                           "/StemV 80 >>\nendobj\n",
                           (unsigned long)font_number);
        } else if (i == 9u) {
            unsigned short widths[224];
            size_t code;
            for (code = 0; code < 224u; code++) {
                widths[code] = 500u;
            }
            for (code = 32u; code <= 255u; code++) {
                uint32_t unicode = (uint32_t)code;
                uint16_t gid;
                if (code >= 0x80u && code <= 0x9Fu) {
                    /* CP1252 special range: find the Unicode value that maps
                     * back to this byte. */
                    uint32_t candidate;
                    int found = 0;
                    for (candidate = 0x2000u; candidate <= 0x2122u;
                         candidate++) {
                        if (qw_pdfw_winansi(candidate) == (int)code) {
                            unicode = candidate;
                            found = 1;
                            break;
                        }
                    }
                    if (!found) {
                        continue;
                    }
                }
                gid = qw_pdf_font_gid(embedded_font, unicode);
                if (gid != 0u) {
                    widths[code - 32u] = qw_pdf_font_advance(embedded_font,
                                                              gid);
                }
            }
            qw_pdfw_printf(&out,
                           "%lu 0 obj\n<< /Type /Font /Subtype /TrueType "
                           "/BaseFont /NotoSans /FirstChar 32 /LastChar 255 "
                           "/Encoding /WinAnsiEncoding /Widths [",
                           (unsigned long)font_number);
            for (code = 0; code < 224u; code++) {
                qw_pdfw_printf(&out, "%u ", (unsigned)widths[code]);
            }
            qw_pdfw_printf(&out, "] /FontDescriptor %lu 0 R",
                           (unsigned long)(font_number + 1u));
            qw_pdfw_printf(&out, " /ToUnicode %lu 0 R",
                           (unsigned long)(font_number + 3u));
            qw_pdfw_puts(&out, " >>\nendobj\n");
        } else if (i == 10u) {
            int ascent = 0;
            int descent = 0;
            int cap_height = 0;
            int x_min = 0;
            int y_min = 0;
            int x_max = 0;
            int y_max = 0;
            qw_pdf_font_metrics(embedded_font, &ascent, &descent,
                                &cap_height);
            qw_pdf_font_bbox(embedded_font, &x_min, &y_min, &x_max, &y_max);
            qw_pdfw_printf(&out,
                           "%lu 0 obj\n<< /Type /FontDescriptor "
                           "/FontName /NotoSans /Flags 32 "
                           "/FontBBox [%d %d %d %d] /ItalicAngle 0 "
                           "/Ascent %d /Descent %d /CapHeight %d "
                           "/StemV 80 /MissingWidth 500 /FontFile2 %lu 0 R "
                           ">>\nendobj\n",
                           (unsigned long)font_number, x_min, y_min, x_max,
                           y_max, ascent, descent, cap_height,
                           (unsigned long)(font_number + 1u));
        } else if (i == 11u) {
            size_t font_size = 0u;
            const uint8_t *font_data =
                have_subset ? font_subset->data
                            : qw_pdf_font_data(embedded_font, &font_size);
            if (have_subset) {
                font_size = font_subset->size;
            }
            qw_pdfw_printf(&out,
                           "%lu 0 obj\n<< /Length %lu /Length1 %lu >>\n"
                           "stream\n",
                           (unsigned long)font_number,
                           (unsigned long)font_size,
                           (unsigned long)font_size);
            if (font_data == NULL ||
                qw_buffer_append(&out, font_data, font_size) !=
                    QW_STATUS_OK) {
                status = QW_STATUS_ERR_OUT_OF_MEMORY;
                goto done;
            }
            qw_pdfw_puts(&out, "\nendstream\nendobj\n");
        } else if (i == 12u) {
            QwBuffer cmap;
            unsigned code;
            qw_buffer_init(&cmap);
            qw_pdfw_puts(&cmap,
                         "/CIDInit /ProcSet findresource begin\n"
                         "12 dict begin\nbegincmap\n"
                         "/CIDSystemInfo << /Registry (Adobe) /Ordering (UCS) "
                         "/Supplement 0 >> def\n"
                         "/CMapName /Adobe-Identity-UCS def\n"
                         "/CMapType 2 def\n"
                         "1 begincodespacerange\n<00> <FF>\n"
                         "endcodespacerange\n");
            qw_pdfw_printf(&cmap, "%lu beginbfchar\n", 224UL);
            for (code = 32u; code <= 255u; code++) {
                uint32_t unicode = code;
                if (code >= 0x80u && code <= 0x9Fu) {
                    uint32_t candidate;
                    unicode = 0xFFFDu;
                    for (candidate = 0x2000u; candidate <= 0x2122u;
                         candidate++) {
                        if (qw_pdfw_winansi(candidate) == (int)code) {
                            unicode = candidate;
                            break;
                        }
                    }
                }
                qw_pdfw_printf(&cmap, "<%02X> <%04X>\n", code,
                               (unsigned)unicode);
            }
            qw_pdfw_puts(&cmap,
                         "endbfchar\nendcmap CMapName currentdict /CMap "
                         "defineresource pop end end\n");
            qw_pdfw_printf(&out,
                           "%lu 0 obj\n<< /Length %lu >>\nstream\n",
                           (unsigned long)font_number,
                           (unsigned long)cmap.size);
            (void)qw_buffer_append(&out, cmap.data, cmap.size);
            qw_pdfw_puts(&out, "\nendstream\nendobj\n");
            qw_buffer_free(&cmap);
        } else if (i == 13u) {
            qw_pdfw_printf(&out,
                           "%lu 0 obj\n<< /Type /Font /Subtype /Type0 "
                           "/BaseFont /NotoSansSC /Encoding /Identity-H "
                           "/DescendantFonts [%lu 0 R] /ToUnicode %lu 0 R "
                           ">>\nendobj\n",
                           (unsigned long)font_number,
                           (unsigned long)(font_number + 1u),
                           (unsigned long)(font_number + 4u));
        } else if (i == 14u) {
            size_t glyph_index;
            qw_pdfw_printf(&out,
                           "%lu 0 obj\n<< /Type /Font /Subtype /CIDFontType2 "
                           "/BaseFont /NotoSansSC /CIDSystemInfo "
                           "<< /Registry (Adobe) /Ordering (Identity) "
                           "/Supplement 0 >> /FontDescriptor %lu 0 R "
                           "/CIDToGIDMap /Identity /DW 1000 /W [",
                           (unsigned long)font_number,
                           (unsigned long)(font_number + 1u));
            for (glyph_index = 0; glyph_index < cjk_glyphs->count;
                 glyph_index++) {
                uint16_t gid = cjk_glyphs->gids[glyph_index];
                unsigned advance = qw_pdf_font_advance(cjk_font, gid);
                if (have_cjk_subset) {
                    gid = cjk_subset->map[gid];
                }
                qw_pdfw_printf(&out, "%u [%u] ", (unsigned)gid, advance);
            }
            qw_pdfw_puts(&out, "] >>\nendobj\n");
        } else if (i == 15u) {
            int ascent = 0;
            int descent = 0;
            int cap_height = 0;
            int x_min = 0;
            int y_min = 0;
            int x_max = 0;
            int y_max = 0;
            qw_pdf_font_metrics(cjk_font, &ascent, &descent, &cap_height);
            qw_pdf_font_bbox(cjk_font, &x_min, &y_min, &x_max, &y_max);
            qw_pdfw_printf(&out,
                           "%lu 0 obj\n<< /Type /FontDescriptor "
                           "/FontName /NotoSansSC /Flags 4 "
                           "/FontBBox [%d %d %d %d] /ItalicAngle 0 "
                           "/Ascent %d /Descent %d /CapHeight %d "
                           "/StemV 80 /FontFile2 %lu 0 R >>\nendobj\n",
                           (unsigned long)font_number, x_min, y_min, x_max,
                           y_max, ascent, descent, cap_height,
                           (unsigned long)(font_number + 1u));
        } else if (i == 16u) {
            size_t font_size = 0u;
            const uint8_t *font_data =
                have_cjk_subset ? cjk_subset->data
                                : qw_pdf_font_data(cjk_font, &font_size);
            if (have_cjk_subset) {
                font_size = cjk_subset->size;
            }
            qw_pdfw_printf(&out,
                           "%lu 0 obj\n<< /Length %lu /Length1 %lu >>\n"
                           "stream\n",
                           (unsigned long)font_number,
                           (unsigned long)font_size,
                           (unsigned long)font_size);
            if (font_data == NULL ||
                qw_buffer_append(&out, font_data, font_size) !=
                    QW_STATUS_OK) {
                status = QW_STATUS_ERR_OUT_OF_MEMORY;
                goto done;
            }
            qw_pdfw_puts(&out, "\nendstream\nendobj\n");
        } else {
            QwBuffer cmap;
            size_t glyph_index;
            qw_buffer_init(&cmap);
            qw_pdfw_puts(&cmap,
                         "/CIDInit /ProcSet findresource begin\n"
                         "12 dict begin\nbegincmap\n"
                         "/CIDSystemInfo << /Registry (Adobe) /Ordering (UCS) "
                         "/Supplement 0 >> def\n"
                         "/CMapName /Adobe-Identity-UCS def\n"
                         "/CMapType 2 def\n"
                         "1 begincodespacerange\n<0000> <FFFF>\n"
                         "endcodespacerange\n");
            qw_pdfw_printf(&cmap, "%lu beginbfchar\n",
                           (unsigned long)cjk_glyphs->count);
            for (glyph_index = 0; glyph_index < cjk_glyphs->count;
                 glyph_index++) {
                uint16_t gid = cjk_glyphs->gids[glyph_index];
                if (have_cjk_subset) {
                    gid = cjk_subset->map[gid];
                }
                qw_pdfw_printf(&cmap, "<%04X> <%04X>\n", (unsigned)gid,
                               cjk_glyphs->codepoints[glyph_index]);
            }
            qw_pdfw_puts(&cmap,
                         "endbfchar\nendcmap CMapName currentdict /CMap "
                         "defineresource pop end end\n");
            qw_pdfw_printf(&out,
                           "%lu 0 obj\n<< /Length %lu >>\nstream\n",
                           (unsigned long)font_number,
                           (unsigned long)cmap.size);
            (void)qw_buffer_append(&out, cmap.data, cmap.size);
            qw_pdfw_puts(&out, "\nendstream\nendobj\n");
            qw_buffer_free(&cmap);
        }
    }
    /* image XObjects */
    /* Reserve the contiguous image IDs used by page resources. Soft masks
     * are indirect objects after that range and have no page resource name. */
    next_mask = image_start + writer->image_count;
    for (i = 0; i < writer->image_count; i++) {
        const QwPdfWImage *image = &writer->images[i];
        size_t image_number = image_start + i;
        offsets[image_number] = out.size;
        if (image->ccitt) {
            qw_pdfw_printf(&out,
                           "%lu 0 obj\n<< /Type /XObject /Subtype /Image "
                           "/Width %u /Height %u /BitsPerComponent 1 "
                           "/ColorSpace /DeviceGray /Filter /CCITTFaxDecode "
                           "/DecodeParms << /K -1 /Columns %u /Rows %u "
                           "/BlackIs1 true >>",
                           (unsigned long)image_number, image->width,
                           image->height, image->width, image->height);
        } else if (image->jbig2) {
            qw_pdfw_printf(&out,
                           "%lu 0 obj\n<< /Type /XObject /Subtype /Image "
                           "/Width %u /Height %u /BitsPerComponent 1 "
                           "/ColorSpace /DeviceGray /Filter /JBIG2Decode "
                           "/DecodeParms << /BlackIs1 true >>",
                           (unsigned long)image_number, image->width,
                           image->height);
        } else {
            qw_pdfw_printf(&out,
                           "%lu 0 obj\n<< /Type /XObject /Subtype /Image "
                           "/Width %u /Height %u /BitsPerComponent %d "
                           "/ColorSpace /%s",
                           (unsigned long)image_number, image->width,
                           image->height, image->bits == 16 ? 16 : 8,
                           image->cmyk
                               ? "DeviceCMYK"
                               : (image->components == 1 ? "DeviceGray"
                                                         : "DeviceRGB"));
            if (image->jpeg) {
                qw_pdfw_puts(&out, " /Filter /DCTDecode");
                if (image->cmyk) {
                    /* Adobe CMYK JPEGs store inverted samples. */
                    qw_pdfw_puts(&out,
                                 " /Decode [1 0 1 0 1 0 1 0]");
                }
            }
        }
        if (image->alpha != NULL) {
            qw_pdfw_printf(&out, " /SMask %lu 0 R", (unsigned long)next_mask);
        }
        qw_pdfw_printf(&out, " /Length %lu >>\nstream\n",
                       (unsigned long)image->size);
        if (qw_buffer_append(&out, image->data, image->size) != QW_STATUS_OK) {
            status = QW_STATUS_ERR_OUT_OF_MEMORY;
            goto done;
        }
        qw_pdfw_puts(&out, "\nendstream\nendobj\n");
        if (image->alpha != NULL) {
            offsets[next_mask] = out.size;
            qw_pdfw_printf(&out,
                           "%lu 0 obj\n<< /Type /XObject /Subtype /Image "
                           "/Width %u /Height %u /BitsPerComponent %d "
                           "/ColorSpace /DeviceGray /Length %lu >>\nstream\n",
                           (unsigned long)next_mask, image->width, image->height,
                           image->bits, (unsigned long)image->alpha_size);
            ++next_mask;
            if (qw_buffer_append(&out, image->alpha, image->alpha_size) !=
                QW_STATUS_OK) {
                status = QW_STATUS_ERR_OUT_OF_MEMORY;
                goto done;
            }
            qw_pdfw_puts(&out, "\nendstream\nendobj\n");
        }
    }
    if (pdfa) {
        QwBuffer xmp;
        qw_buffer_init(&xmp);
        qw_pdfw_puts(&xmp,
                     "<?xpacket begin=\"\xEF\xBB\xBF\" "
                     "id=\"W5M0MpCehiHzreSzNTczkc9d\"?>"
                     "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\">"
                     "<rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-"
                     "syntax-ns#\">"
                     "<rdf:Description rdf:about=\"\" "
                     "xmlns:pdfaid=\"http://www.aiim.org/pdfa/ns/id/\">");
        qw_pdfw_printf(&xmp, "<pdfaid:part>%d</pdfaid:part>", pdfa_part);
        qw_pdfw_puts(&xmp, "<pdfaid:conformance>B</pdfaid:conformance>"
                           "</rdf:Description>"
                           "<rdf:Description rdf:about=\"\" "
                           "xmlns:dc=\"http://purl.org/dc/elements/1.1/\">");
        if (metadata != NULL && metadata->title != NULL &&
            metadata->title[0] != '\0') {
            qw_pdfw_puts(&xmp,
                         "<dc:title><rdf:Alt><rdf:li xml:lang=\"x-default\">");
            qw_pdfw_xml_text(&xmp, metadata->title);
            qw_pdfw_puts(&xmp, "</rdf:li></rdf:Alt></dc:title>");
        }
        if (metadata != NULL && metadata->author != NULL &&
            metadata->author[0] != '\0') {
            qw_pdfw_puts(&xmp,
                         "<dc:creator><rdf:Seq><rdf:li>");
            qw_pdfw_xml_text(&xmp, metadata->author);
            qw_pdfw_puts(&xmp, "</rdf:li></rdf:Seq></dc:creator>");
        }
        if (metadata != NULL && metadata->subject != NULL &&
            metadata->subject[0] != '\0') {
            qw_pdfw_puts(&xmp,
                         "<dc:description><rdf:Alt><rdf:li xml:lang="
                         "\"x-default\">");
            qw_pdfw_xml_text(&xmp, metadata->subject);
            qw_pdfw_puts(&xmp, "</rdf:li></rdf:Alt></dc:description>");
        }
        qw_pdfw_puts(&xmp,
                     "</rdf:Description>"
                     "<rdf:Description rdf:about=\"\" "
                     "xmlns:pdf=\"http://ns.adobe.com/pdf/1.3/\" "
                     "xmlns:xmp=\"http://ns.adobe.com/xap/1.0/\">"
                     "<pdf:Producer>Quirewise</pdf:Producer>"
                     "<xmp:CreatorTool>Quirewise</xmp:CreatorTool>"
                     "</rdf:Description></rdf:RDF></x:xmpmeta>"
                     "<?xpacket end=\"w\"?>");
        offsets[metadata_object] = out.size;
        qw_pdfw_printf(&out,
                       "%lu 0 obj\n<< /Type /Metadata /Subtype /XML "
                       "/Length %lu >>\nstream\n",
                       (unsigned long)metadata_object,
                       (unsigned long)xmp.size);
        (void)qw_buffer_append(&out, xmp.data, xmp.size);
        qw_pdfw_puts(&out, "\nendstream\nendobj\n");
        qw_buffer_free(&xmp);

        offsets[icc_object] = out.size;
        qw_pdfw_printf(&out,
                       "%lu 0 obj\n<< /N 3 /Alternate /DeviceRGB "
                       "/Length %lu >>\nstream\n",
                       (unsigned long)icc_object,
                       (unsigned long)qw_pdf_srgb_icc_size);
        (void)qw_buffer_append(&out, qw_pdf_srgb_icc_bytes,
                               (size_t)qw_pdf_srgb_icc_size);
        qw_pdfw_puts(&out, "\nendstream\nendobj\n");

        offsets[intent_object] = out.size;
        qw_pdfw_printf(&out,
                       "%lu 0 obj\n<< /Type /OutputIntent /S /GTS_PDFA1 "
                       "/OutputConditionIdentifier (sRGB) "
                       "/Info (sRGB IEC61966-2.1) /DestOutputProfile %lu 0 R "
                       ">>\nendobj\n",
                       (unsigned long)intent_object,
                       (unsigned long)icc_object);
    }
    /* link annotations */
    for (i = 0; i < page_objects; i++) {
        size_t j;
        for (j = 0; j < writer->pages[i].link_count; j++) {
            const QwPdfWLink *link = &writer->pages[i].links[j];
            size_t number = annotation_start;
            size_t k;
            for (k = 0; k < i; k++) {
                number += writer->pages[k].link_count;
            }
            number += j;
            offsets[number] = out.size;
            qw_pdfw_printf(&out,
                           "%lu 0 obj\n<< /Type /Annot /Subtype /Link /F 4 "
                           "/Rect [%.2f %.2f %.2f %.2f] /Border [0 0 0] "
                           "/A << /S /URI /URI ",
                           (unsigned long)number, link->x0,
                           QW_PDFW_PAGE_HEIGHT - link->y1, link->x1,
                           QW_PDFW_PAGE_HEIGHT - link->y0);
            qw_pdfw_string(&out, link->uri, NULL);
            qw_pdfw_puts(&out, " >> >>\nendobj\n");
        }
    }
    /* info */
    offsets[info_object] = out.size;
    qw_pdfw_printf(&out, "%lu 0 obj\n", (unsigned long)info_object);
    qw_pdfw_write_info(&out, metadata);
    qw_pdfw_puts(&out, "\nendobj\n");
    /* xref */
    {
        size_t xref_offset = out.size;
        qw_pdfw_printf(&out, "xref\n0 %lu\n0000000000 65535 f \n",
                       (unsigned long)(total_objects + 1u));
        for (i = 1; i <= total_objects; i++) {
            qw_pdfw_printf(&out, "%010lu 00000 n \n", (unsigned long)offsets[i]);
        }
        if (pdfa) {
            const char *identifier = qw_document_id(document);
            char id_hex[33];
            memset(id_hex, '0', 32u);
            id_hex[32] = '\0';
            if (identifier != NULL && strncmp(identifier, "sha256:", 7u) == 0 &&
                strlen(identifier + 7u) >= 32u) {
                memcpy(id_hex, identifier + 7u, 32u);
            }
            qw_pdfw_printf(
                &out,
                "trailer\n<< /Size %lu /Root 1 0 R /Info %lu 0 R "
                "/ID [<%s> <%s>] >>\n"
                "startxref\n%lu\n%%%%EOF\n",
                (unsigned long)(total_objects + 1u),
                (unsigned long)info_object, id_hex, id_hex,
                (unsigned long)xref_offset);
        } else {
            qw_pdfw_printf(&out,
                           "trailer\n<< /Size %lu /Root 1 0 R /Info %lu 0 R "
                           ">>\nstartxref\n%lu\n%%%%EOF\n",
                           (unsigned long)(total_objects + 1u),
                           (unsigned long)info_object,
                           (unsigned long)xref_offset);
        }
    }
    status = qw_sink_write_all(sink, out.data, out.size);

done:
    qw_buffer_free(&out);
    return status;
}

int qw_pdf_write(const QwProvider *provider, const QwDocument *document,
                 const QwWriteOptions *options, QwSink *sink, QwReport *report) {
    const QwFlowView *flow = qw_document_flow(document);
    QwArena *arena;
    QwPdfFont *embedded_font;
    QwPdfFont *cjk_font;
    QwPdfFontSubset font_subset;
    QwPdfFontSubset cjk_subset;
    QwPdfWGlyphs glyphs;
    QwPdfWGlyphs cjk_glyphs;
    int have_subset = 0;
    int have_cjk_subset = 0;
    QwPdfWriter writer;
    size_t i;
    int status = QW_STATUS_OK;

    int pdfa = 0;
    int pdfa_part = 2;
    (void)provider;
    if (options != NULL && options->profile != NULL) {
        if (strcmp(options->profile, "pdf/a-1b") != 0 &&
            strcmp(options->profile, "pdf/a-2b") != 0 &&
            strcmp(options->profile, "pdf/a-3b") != 0) {
            if (report != NULL) {
                qw_report_add_error(
                    report, QW_STATUS_ERR_UNSUPPORTED,
                    "pdf/profile_unsupported",
                    "only PDF/A-1b, PDF/A-2b and PDF/A-3b output are "
                    "implemented");
            }
            return QW_STATUS_ERR_UNSUPPORTED;
        }
        pdfa = 1;
        pdfa_part = strcmp(options->profile, "pdf/a-3b") == 0   ? 3
                    : strcmp(options->profile, "pdf/a-2b") == 0 ? 2
                                                                : 1;
    }
    if (document != NULL && sink != NULL &&
        (options == NULL || options->view < 0 ||
         options->view == QW_VIEW_FIXED)) {
        const uint8_t *raw = NULL;
        size_t raw_size = 0u;
        if (qw_document_raw_source(document, &raw, &raw_size) && raw_size > 0u) {
            if (pdfa) {
                /* A raw/Fixed write is byte-for-byte passthrough. Returning
                 * the source when the caller asked for PDF/A would claim a
                 * conformance the bytes do not have; require a real Flow
                 * regeneration instead. */
                if (report != NULL) {
                    qw_report_add_error(
                        report, QW_STATUS_ERR_UNSUPPORTED,
                        "pdf/pdfa_passthrough_unsupported",
                        "PDF/A output cannot pass through an unmodified PDF "
                        "source; generate the requested profile from the Flow "
                        "view");
                }
                return QW_STATUS_ERR_UNSUPPORTED;
            }
            status = qw_sink_write_all(sink, raw, raw_size);
            if (status == QW_STATUS_OK && report != NULL) {
                qw_report_metrics(report)->bytes_written = raw_size;
            }
            return status;
        }
    }
    if (flow == NULL) {
        return QW_STATUS_ERR_UNSUPPORTED;
    }
    arena = qw_arena_create(8192);
    if (arena == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    memset(&font_subset, 0, sizeof(font_subset));
    memset(&cjk_subset, 0, sizeof(cjk_subset));
    memset(&glyphs, 0, sizeof(glyphs));
    memset(&cjk_glyphs, 0, sizeof(cjk_glyphs));
    memset(&writer, 0, sizeof(writer));
    writer.arena = arena;
    writer.report = report;
    writer.pdfa = pdfa;
    embedded_font = qw_pdfw_load_embedded_font();
    qw_pdfw_embedded_font = embedded_font;
    cjk_font = qw_pdfw_load_cjk_font();
    qw_pdfw_cjk_font = cjk_font;
    qw_pdfw_cjk_subset = NULL;
    if (cjk_font != NULL) {
        qw_pdfw_collect_cjk_flow(flow, &cjk_glyphs);
        {
            uint16_t fallback = qw_pdf_font_gid(cjk_font, '?');
            if (fallback != 0u) {
                qw_pdfw_add_glyph(&cjk_glyphs, fallback, '?');
            }
        }
        if (cjk_glyphs.count > 0u &&
            qw_pdf_font_subset(cjk_font, cjk_glyphs.gids,
                               cjk_glyphs.codepoints, cjk_glyphs.count,
                               &cjk_subset)) {
            have_cjk_subset = 1;
            qw_pdfw_cjk_subset = &cjk_subset;
        }
    }
    if (embedded_font != NULL) {
        qw_pdfw_collect_flow(flow, &glyphs);
        {
            uint16_t fallback = qw_pdf_font_gid(embedded_font, '?');
            if (fallback != 0u) {
                qw_pdfw_add_glyph(&glyphs, fallback, '?');
            }
        }
        if (glyphs.count == 0u) {
            qw_pdf_font_free(embedded_font);
            embedded_font = NULL;
        } else if (qw_pdf_font_subset(embedded_font, glyphs.gids,
                                      glyphs.codepoints, glyphs.count,
                                      &font_subset)) {
            have_subset = 1;
        }
    }
    qw_pdfw_glyphs_free(&glyphs);
    qw_pdfw_embedded_font = embedded_font;
    if (pdfa && qw_pdfw_flow_has_cjk(flow) &&
        (cjk_font == NULL || cjk_glyphs.count == 0u)) {
        if (report != NULL) {
            qw_report_add_error(
                report, QW_STATUS_ERR_UNSUPPORTED, "pdf/pdfa_font_unembedded",
                "PDF/A output requires an embedded font; CJK text could not "
                "be mapped to the embedded face");
        }
        status = QW_STATUS_ERR_UNSUPPORTED;
        goto done;
    }
    if (qw_pdfw_new_page(&writer) != QW_STATUS_OK) {
        status = QW_STATUS_ERR_OUT_OF_MEMORY;
        goto done;
    }
    {
        double y = QW_PDFW_MARGIN;
        size_t section_index;
        for (section_index = 0; section_index < flow->section_count;
             section_index++) {
            const QwSection *section = &flow->sections[section_index];
            size_t block_index;
            for (block_index = 0; block_index < section->block_count;
                 block_index++) {
                if (qw_pdfw_block(&writer, &section->blocks[block_index], &y) !=
                    QW_STATUS_OK) {
                    status = QW_STATUS_ERR_OUT_OF_MEMORY;
                    goto done;
                }
            }
        }
    }
    status = qw_pdfw_document_write(
        &writer, document, embedded_font, cjk_font, have_subset, &font_subset,
        have_cjk_subset, &cjk_subset, &cjk_glyphs, pdfa, pdfa_part, sink);
done:
    for (i = 0; i < writer.page_count; i++) {
        qw_buffer_free(&writer.pages[i].content);
    }
    if (have_subset) {
        qw_pdf_font_subset_free(&font_subset);
    }
    if (have_cjk_subset) {
        qw_pdf_font_subset_free(&cjk_subset);
    }
    qw_pdfw_cjk_subset = NULL;
    qw_pdf_font_free(embedded_font);
    qw_pdf_font_free(cjk_font);
    qw_pdfw_embedded_font = NULL;
    qw_pdfw_cjk_font = NULL;
    qw_pdfw_glyphs_free(&cjk_glyphs);
    qw_arena_destroy(arena);
    return status;
}
