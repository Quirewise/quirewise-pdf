#ifndef QW_PDF_FONT_SOURCE_FS_H
#define QW_PDF_FONT_SOURCE_FS_H

/*
 * Filesystem helpers for the T05 font source module.  Paths are UTF-8; on
 * Windows they are converted to UTF-16 for the wide Win32 APIs and _wfopen so
 * non-ASCII user directories work.  Nothing here copies a font into the
 * package or writes a file.
 */

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/* Opens a file read-only; NULL when it cannot be opened. */
FILE *qw_pdf_font_source_open(const char *utf8_path);

/* Reads a whole file.  Returns NULL on failure and sets *out_code to one of
 * "pdf/font/empty", "pdf/font/too_large", "pdf/font/unreadable". */
uint8_t *qw_pdf_font_source_read_all(const char *utf8_path, size_t max_bytes,
                                     size_t *out_size, const char **out_code,
                                     const char **out_message);

/* True when the path names a readable directory. */
int qw_pdf_font_source_is_dir(const char *utf8_path);

/* Result of qw_pdf_font_source_collect_files. */
enum {
    QW_PDF_FONT_SOURCE_DIR_OK = 0,
    QW_PDF_FONT_SOURCE_DIR_MISSING = -1,
    QW_PDF_FONT_SOURCE_DIR_UNREADABLE = -2
};

/*
 * Recursively collects font-extension files (.ttf/.otf/.ttc/.otc) below
 * `root`, up to `max_depth` directory levels and `max_files` files, in a
 * deterministic sorted order (ASCII case-insensitive, then byte order).
 * *out_dirs_scanned counts directories actually opened (subdirectories
 * included); *out_limit_hit becomes 1 when a limit truncated the walk.
 * Returns QW_PDF_FONT_SOURCE_DIR_*.
 */
int qw_pdf_font_source_collect_files(const char *root, size_t max_depth,
                                     size_t max_files, char ***out_paths,
                                     size_t *out_count,
                                     size_t *out_dirs_scanned,
                                     int *out_limit_hit);

void qw_pdf_font_source_free_paths(char **paths, size_t count);

/*
 * Platform default font directories (existing directories only): on Windows
 * %WINDIR%\Fonts and %LOCALAPPDATA%\Microsoft\Windows\Fonts; on macOS
 * ~/Library/Fonts, /Library/Fonts and /System/Library/Fonts; elsewhere the
 * XDG/user font directories plus /usr/local/share/fonts and
 * /usr/share/fonts.  Free with qw_pdf_font_source_free_paths.
 */
int qw_pdf_font_source_platform_dirs(char ***out_paths, size_t *out_count);

/* True when the basename ends in .ttf/.otf/.ttc/.otc (ASCII case-insensitive). */
int qw_pdf_font_source_is_font_extension(const char *path);

#endif /* QW_PDF_FONT_SOURCE_FS_H */
