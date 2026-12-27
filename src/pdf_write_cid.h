/* Flow uses one-based CIDs. F10 reuses the F8 font program. F11 owns an
 * Arabic font descriptor and program, emitted only if a run uses it. */
static int qw_pdfw_cid_object(QwBuffer *out, unsigned long id, size_t part,
                              int arabic, const QwPdfWGlyphs *g, QwPdfFont *face,
                              const QwPdfFontSubset *subset) {
    const char *name = arabic ? "NotoSansArabic-Regular" : "NotoSans";
    size_t i;
    if (!g || !face || !g->count) return QW_STATUS_ERR_INTERNAL;
#define QW_CID_WRITE(expr) do { if ((expr) != QW_STATUS_OK) return QW_STATUS_ERR_OUT_OF_MEMORY; } while (0)
    QW_CID_WRITE(qw_pdfw_printf(out, "%lu 0 obj\n", id));
    if (part == 0) {
        QW_CID_WRITE(qw_pdfw_printf(out, "<< /Type /Font /Subtype /Type0 "
            "/BaseFont /%s /Encoding /Identity-H /DescendantFonts [%lu 0 R] "
            "/ToUnicode %lu 0 R >>\n", name, id + 1, id + 3));
    } else if (part == 1) {
        QW_CID_WRITE(qw_pdfw_printf(out, "<< /Type /Font /Subtype /CIDFontType2 "
            "/BaseFont /%s /CIDSystemInfo << /Registry (Adobe) /Ordering (Identity) "
            "/Supplement 0 >> /FontDescriptor %lu 0 R /CIDToGIDMap %lu 0 R /W [1 [",
            name, arabic ? id + 3 : id - 9, id + 1));
        for (i = 0; i < g->count; ++i)
            QW_CID_WRITE(qw_pdfw_printf(out, "%u ",
                g->codepoints[i] == 0x200C || g->codepoints[i] == 0x200D ? 0u :
                (unsigned)qw_pdf_font_advance(face, g->gids[i])));
        QW_CID_WRITE(qw_pdfw_puts(out, "]] >>\n"));
    } else if (part == 2) {
        QW_CID_WRITE(qw_pdfw_printf(out, "<< /Length %lu >>\nstream\n",
                                     (unsigned long)(2 * (g->count + 1))));
        for (i = 0; i <= g->count; ++i) {
            uint16_t gid = i ? g->gids[i - 1] : 0;
            if (subset) gid = subset->map[gid];
            if (gid == 0xFFFF) return QW_STATUS_ERR_INTERNAL;
            QW_CID_WRITE(qw_buffer_append_byte(out, (uint8_t)(gid >> 8)));
            QW_CID_WRITE(qw_buffer_append_byte(out, (uint8_t)gid));
        }
        QW_CID_WRITE(qw_pdfw_puts(out, "\nendstream\n"));
    } else if (part == 3) {
        QwBuffer cmap;
        int rc;
        qw_buffer_init(&cmap);
        rc = qw_pdfw_puts(&cmap, "/CIDInit /ProcSet findresource begin\n"
                "12 dict begin\nbegincmap\n/CIDSystemInfo << /Registry (Adobe) "
                "/Ordering (UCS) /Supplement 0 >> def\n/CMapName /Adobe-Identity-UCS def\n"
                "/CMapType 2 def\n1 begincodespacerange\n<0000> <FFFF>\nendcodespacerange\n");
        for (i = 0; !rc && i < g->count; ++i) {
            uint32_t cp = g->codepoints[i];
            if (!(i % 100)) {
                size_t len = g->count - i;
                rc = qw_pdfw_printf(&cmap, "%u beginbfchar\n", (unsigned)(len > 100 ? 100 : len));
                if (rc) break;
            }
            const QwPdfWMapping *entry;
            for (entry = g->mappings; entry && entry->index != i; entry = entry->next) {}
            if (entry) {
                size_t j;
                rc = qw_pdfw_printf(&cmap, "<%04X> <", (unsigned)i + 1);
                for (j = 0; !rc && j < entry->count; ++j) {
                    cp = entry->source[j];
                    if (cp > 0xFFFF) {
                        cp -= 0x10000;
                        rc = qw_pdfw_printf(&cmap, "%04X%04X", (unsigned)(0xD800 + (cp >> 10)),
                                            (unsigned)(0xDC00 + (cp & 1023)));
                    } else rc = qw_pdfw_printf(&cmap, "%04X", (unsigned)cp);
                }
                if (!rc) rc = qw_pdfw_puts(&cmap, ">\n");
            } else if (cp > 0xFFFF) {
                cp -= 0x10000;
                rc = qw_pdfw_printf(&cmap, "<%04X> <%04X%04X>\n", (unsigned)i + 1,
                                    (unsigned)(0xD800 + (cp >> 10)), (unsigned)(0xDC00 + (cp & 1023)));
            } else rc = qw_pdfw_printf(&cmap, "<%04X> <%04X>\n", (unsigned)i + 1, (unsigned)cp);
            if (!rc && (i % 100 == 99 || i + 1 == g->count))
                rc = qw_pdfw_puts(&cmap, "endbfchar\n");
        }
        if (!rc) rc = qw_pdfw_puts(&cmap, "endcmap CMapName currentdict /CMap defineresource pop end end\n");
        if (!rc) rc = qw_pdfw_printf(out, "<< /Length %lu >>\nstream\n", (unsigned long)cmap.size);
        if (!rc) rc = qw_buffer_append(out, cmap.data, cmap.size);
        qw_buffer_free(&cmap);
        if (rc) return rc;
        QW_CID_WRITE(qw_pdfw_puts(out, "\nendstream\n"));
    } else if (part == 4) {
        int a, d, cap, x0, y0, x1, y1;
        if (!qw_pdf_font_metrics(face, &a, &d, &cap) ||
            !qw_pdf_font_bbox(face, &x0, &y0, &x1, &y1)) return QW_STATUS_ERR_INTERNAL;
        QW_CID_WRITE(qw_pdfw_printf(out, "<< /Type /FontDescriptor /FontName /%s /Flags 4 "
            "/FontBBox [%d %d %d %d] /ItalicAngle 0 /Ascent %d /Descent %d /CapHeight %d "
            "/StemV 80 /FontFile2 %lu 0 R >>\n", name, x0, y0, x1, y1, a, d, cap, id + 1));
    } else {
        size_t size;
        const uint8_t *bytes = qw_pdf_font_data(face, &size);
        if (!bytes) return QW_STATUS_ERR_INTERNAL;
        QW_CID_WRITE(qw_pdfw_printf(out, "<< /Length %lu /Length1 %lu >>\nstream\n",
                                     (unsigned long)size, (unsigned long)size));
        QW_CID_WRITE(qw_buffer_append(out, bytes, size));
        QW_CID_WRITE(qw_pdfw_puts(out, "\nendstream\n"));
    }
#undef QW_CID_WRITE
    return qw_pdfw_puts(out, "endobj\n");
}
