#ifndef QUIREWISE_PDF_FONT_PROGRAM_H
#define QUIREWISE_PDF_FONT_PROGRAM_H

/*
 * Private T04 embedded-font-program helper (not installed).
 *
 * Loads the FontFile / FontFile2 / FontFile3 stream referenced by a font
 * descriptor into the caller's arena, classifies it (TrueType, CFF, Type1 or
 * unusable) and exposes the lookups the mapping engine needs:
 *   - TrueType cmap: Unicode/non-BMP -> GID, symbolic (3,0) code -> GID,
 *     legacy (1,0)/(3,0) code -> GID, and a unique reverse GID -> Unicode
 *     lookup used for the font's built-in encoding;
 *   - CFF charset: glyph name or CID -> GID;
 *   - Type1: glyph name -> charstring index.
 */

#include <stddef.h>
#include <stdint.h>

#include "quirewise/core/base.h"
#include "quirewise/types/status.h"
#include "quirewise/pdf/pdf_model.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum QwPdfProgramKind {
    QW_PDF_PROGRAM_NONE = 0,
    QW_PDF_PROGRAM_TRUETYPE = 1,
    QW_PDF_PROGRAM_CFF = 2,
    QW_PDF_PROGRAM_TYPE1 = 3,
    QW_PDF_PROGRAM_UNUSABLE = 4
} QwPdfProgramKind;

typedef struct QwPdfProgram {
    QwPdfProgramKind kind;
    int present;             /* a font program stream was found */
    int stream_failed;       /* the stream existed but could not be decoded */
    const uint8_t *data;     /* whole program bytes (arena owned) */
    size_t size;
    const uint8_t *cff;      /* CFF bytes (bare CFF or extracted CFF table) */
    size_t cff_size;
    uint16_t units_per_em;
} QwPdfProgram;

/* Loads and classifies the program.  A missing, corrupt or undecodable
 * program is not a hard error: out->kind is NONE or UNUSABLE and the caller
 * records a warning / NO_GID.  Only OOM/invalid arguments fail. */
int qw_pdf_font_program_load(QwPdfDocument *document, QwPdfObj *font_dict,
                             QwArena *arena, QwPdfProgram *out,
                             QwError *error);

/* 1 when the TrueType program has at least one cmap subtable. */
int qw_pdf_program_has_cmap(const QwPdfProgram *program);

/* TrueType cmap lookups; return GID or 0. */
uint32_t qw_pdf_program_ttf_gid_unicode(const QwPdfProgram *program,
                                        uint32_t scalar);
uint32_t qw_pdf_program_ttf_gid_symbol(const QwPdfProgram *program,
                                       uint32_t code);
uint32_t qw_pdf_program_ttf_gid_mac(const QwPdfProgram *program,
                                    uint32_t code);

/* Unique reverse Unicode mapping for a GID from Unicode cmap subtables.
 * Returns 1 and *out_scalar when exactly one scalar maps to gid; 0 when the
 * mapping is absent, ambiguous or the scan budget is exhausted. */
int qw_pdf_program_ttf_unicode_for_gid(const QwPdfProgram *program,
                                       uint32_t gid, uint32_t *out_scalar);

/* Glyph name -> GID for CFF and Type1 programs; 1 on success. */
int qw_pdf_program_gid_by_name(const QwPdfProgram *program, const char *name,
                               uint32_t *out_gid);

/* CID -> GID through the CFF charset of a CIDFontType0 program; 1 on
 * success.  Name-keyed CFFs follow the existing PDF convention (CID = GID for
 * CIDs inside the CharStrings INDEX). */
int qw_pdf_program_gid_for_cid(const QwPdfProgram *program, uint32_t cid,
                               uint32_t *out_gid);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_PDF_FONT_PROGRAM_H */
