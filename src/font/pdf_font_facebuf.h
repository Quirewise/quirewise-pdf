#ifndef QUIREWISE_PDF_FONT_FACEBUF_H
#define QUIREWISE_PDF_FONT_FACEBUF_H

/*
 * T06 helpers over a T05 selected face's program bytes (internal, not
 * installed): Unicode cmap -> GID, hmtx advance in 1/1000 em, and the
 * single-face TrueType outline bridge.
 *
 * T05 indexes face coverage and metadata but intentionally does not expose
 * per-codepoint GIDs.  This module performs the small read-only cmap lookup
 * T06 needs to hand T11 an actual GID for the selected face.  It handles
 * plain sfnt (TrueType/OpenType) and TTC member offsets; format 4, 6, 12 and
 * 0 cmap subtables are supported.  Outline extraction through
 * qw_pdf_glyph_outline is available for a single-face TrueType program at
 * offset 0; TTC/CFF faces return unsupported here and are left to the existing
 * CFF/Type1 readers (T11) with the GID reported by this module.
 */
#include <stddef.h>
#include <stdint.h>

#include "quirewise/pdf/pdf_model.h"
#include "pdf_font_source.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 1 when face bytes are a single sfnt (not a TTC) at offset 0. */
int qw_pdf_font_facebuf_is_single_sfnt(const QwPdfFontSourceFace *face);

/* Resolves a Unicode scalar to a non-zero GID in the face's Unicode cmap.
 * Returns 1 on success, 0 when unmapped or the program cannot be read. */
int qw_pdf_font_facebuf_cmap_gid(const QwPdfFontSourceFace *face,
                                 uint32_t codepoint, uint32_t *out_gid);

/* Horizontal advance of `gid` in 1/1000 em (hmtx).  Returns 1 on success. */
int qw_pdf_font_facebuf_advance_1000(const QwPdfFontSourceFace *face,
                                     uint32_t gid, double *out_advance);

/* OUTLINE: single-face TrueType faces only.  Returns 1 on success, 0 when the
 * face is TTC/OpenType/CFF or the program cannot be read. */
int qw_pdf_font_facebuf_ttf_outline(const QwPdfFontSourceFace *face,
                                    uint32_t gid, QwPdfGlyphOutline *outline);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_PDF_FONT_FACEBUF_H */
