#if defined(_MSC_VER)
#  define _CRT_SECURE_NO_WARNINGS 1
#endif

#include "pdf_font_source_fs.h"

#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#  include <wchar.h>
#else
#  include <dirent.h>
#  include <errno.h>
#  include <sys/stat.h>
#  include <sys/types.h>
#  include <unistd.h>
#endif

#define QW_PDF_FS_DEFAULT_MAX_BYTES ((size_t)64u * 1024u * 1024u)
#define QW_PDF_FS_MAX_ENTRIES_VISITED 200000u
#define QW_PDF_FS_MAX_PATH 4096u

static int qw_pdf_fs_ascii_lower(int c)
{
    if (c >= 'A' && c <= 'Z') {
        return c - 'A' + 'a';
    }
    return c;
}

#if defined(_WIN32)

static wchar_t *qw_pdf_fs_utf8_to_wide(const char *text)
{
    int length;
    wchar_t *wide;
    if (text == NULL) {
        return NULL;
    }
    length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1,
                                 NULL, 0);
    if (length <= 0) {
        return NULL;
    }
    wide = (wchar_t *)malloc((size_t)length * sizeof(wchar_t));
    if (wide == NULL) {
        return NULL;
    }
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, wide,
                            length) <= 0) {
        free(wide);
        return NULL;
    }
    return wide;
}

static char *qw_pdf_fs_wide_to_utf8(const wchar_t *wide)
{
    int length;
    char *text;
    if (wide == NULL) {
        return NULL;
    }
    length = WideCharToMultiByte(CP_UTF8, 0, wide, -1, NULL, 0, NULL, NULL);
    if (length <= 0) {
        return NULL;
    }
    text = (char *)malloc((size_t)length);
    if (text == NULL) {
        return NULL;
    }
    if (WideCharToMultiByte(CP_UTF8, 0, wide, -1, text, length, NULL,
                            NULL) <= 0) {
        free(text);
        return NULL;
    }
    return text;
}

FILE *qw_pdf_font_source_open(const char *utf8_path)
{
    wchar_t *wide;
    FILE *file;
    if (utf8_path == NULL || utf8_path[0] == '\0') {
        return NULL;
    }
    wide = qw_pdf_fs_utf8_to_wide(utf8_path);
    if (wide == NULL) {
        return NULL;
    }
    file = _wfopen(wide, L"rb");
    free(wide);
    return file;
}

int qw_pdf_font_source_is_dir(const char *utf8_path)
{
    wchar_t *wide;
    DWORD attributes;
    int result = 0;
    if (utf8_path == NULL || utf8_path[0] == '\0') {
        return 0;
    }
    wide = qw_pdf_fs_utf8_to_wide(utf8_path);
    if (wide == NULL) {
        return 0;
    }
    attributes = GetFileAttributesW(wide);
    if (attributes != INVALID_FILE_ATTRIBUTES &&
        (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0u) {
        result = 1;
    }
    free(wide);
    return result;
}

static int qw_pdf_fs_extension_match(const wchar_t *name)
{
    size_t length = wcslen(name);
    const wchar_t *dot;
    if (length < 4u) {
        return 0;
    }
    dot = name + length - 4u;
    if (dot[0] != L'.') {
        return 0;
    }
    if ((dot[1] == L't' || dot[1] == L'T') &&
        (dot[2] == L't' || dot[2] == L'T') &&
        (dot[3] == L'f' || dot[3] == L'F')) {
        return 1;
    }
    if ((dot[1] == L'o' || dot[1] == L'O') &&
        (dot[2] == L't' || dot[2] == L'T') &&
        (dot[3] == L'f' || dot[3] == L'F')) {
        return 1;
    }
    if ((dot[1] == L't' || dot[1] == L'T') &&
        (dot[2] == L't' || dot[2] == L'T') &&
        (dot[3] == L'c' || dot[3] == L'C')) {
        return 1;
    }
    if ((dot[1] == L'o' || dot[1] == L'O') &&
        (dot[2] == L't' || dot[2] == L'T') &&
        (dot[3] == L'c' || dot[3] == L'C')) {
        return 1;
    }
    return 0;
}

/* Returns 0 ok, -1 missing/not a directory, -2 unreadable. */
static int qw_pdf_fs_collect_wide(const wchar_t *root, size_t depth,
                                  size_t max_depth, size_t max_files,
                                  char ***paths, size_t *count,
                                  size_t *capacity, size_t *visited,
                                  size_t *dirs_scanned, int *limit_hit)
{
    wchar_t pattern[QW_PDF_FS_MAX_PATH];
    WIN32_FIND_DATAW data;
    HANDLE handle;
    int root_result;
    if (*limit_hit) {
        return 0;
    }
    if (wcslen(root) + 3u >= QW_PDF_FS_MAX_PATH) {
        *limit_hit = 1;
        return 0;
    }
    memcpy(pattern, root, (wcslen(root) + 1u) * sizeof(wchar_t));
    wcscat(pattern, L"\\*");
    handle = FindFirstFileW(pattern, &data);
    if (handle == INVALID_HANDLE_VALUE) {
        DWORD error = GetLastError();
        root_result = (error == ERROR_FILE_NOT_FOUND ||
                       error == ERROR_PATH_NOT_FOUND) ? -1 : -2;
        return root_result;
    }
    (*dirs_scanned)++;
    do {
        wchar_t full[QW_PDF_FS_MAX_PATH];
        int is_dir;
        size_t root_length;
        if (wcscmp(data.cFileName, L".") == 0 ||
            wcscmp(data.cFileName, L"..") == 0) {
            continue;
        }
        (*visited)++;
        if (*visited > QW_PDF_FS_MAX_ENTRIES_VISITED) {
            *limit_hit = 1;
            break;
        }
        root_length = wcslen(root);
        if (root_length + 1u + wcslen(data.cFileName) + 1u >=
            QW_PDF_FS_MAX_PATH) {
            *limit_hit = 1;
            continue;
        }
        memcpy(full, root, (root_length + 1u) * sizeof(wchar_t));
        if (root_length > 0u && root[root_length - 1u] != L'\\' &&
            root[root_length - 1u] != L'/') {
            full[root_length] = L'\\';
            full[root_length + 1u] = L'\0';
        }
        wcscat(full, data.cFileName);
        is_dir = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0u;
        if (is_dir) {
            if (depth < max_depth &&
                (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0u) {
                (void)qw_pdf_fs_collect_wide(full, depth + 1u, max_depth,
                                             max_files, paths, count,
                                             capacity, visited, dirs_scanned,
                                             limit_hit);
            }
            continue;
        }
        if (!qw_pdf_fs_extension_match(data.cFileName)) {
            continue;
        }
        if (*count >= max_files) {
            *limit_hit = 1;
            break;
        }
        {
            char *utf8 = qw_pdf_fs_wide_to_utf8(full);
            if (utf8 == NULL) {
                *limit_hit = 1;
                continue;
            }
            if (*count == *capacity) {
                size_t grown = *capacity == 0u ? 16u : *capacity * 2u;
                char **next = (char **)realloc(*paths,
                                               grown * sizeof(char *));
                if (next == NULL) {
                    free(utf8);
                    *limit_hit = 1;
                    break;
                }
                *paths = next;
                *capacity = grown;
            }
            (*paths)[(*count)++] = utf8;
        }
    } while (FindNextFileW(handle, &data) != 0);
    FindClose(handle);
    return 0;
}

static int qw_pdf_fs_compare_paths(const void *left, const void *right)
{
    const char *a = *(const char *const *)left;
    const char *b = *(const char *const *)right;
    size_t i = 0u;
    while (a[i] != '\0' && b[i] != '\0') {
        int ca = qw_pdf_fs_ascii_lower((unsigned char)a[i]);
        int cb = qw_pdf_fs_ascii_lower((unsigned char)b[i]);
        if (ca != cb) {
            return ca < cb ? -1 : 1;
        }
        i++;
    }
    if (a[i] == '\0' && b[i] == '\0') {
        return strcmp(a, b);
    }
    return a[i] == '\0' ? -1 : 1;
}

int qw_pdf_font_source_collect_files(const char *root, size_t max_depth,
                                     size_t max_files, char ***out_paths,
                                     size_t *out_count,
                                     size_t *out_dirs_scanned,
                                     int *out_limit_hit)
{
    wchar_t *wide;
    int result;
    if (out_paths != NULL) {
        *out_paths = NULL;
    }
    if (out_count != NULL) {
        *out_count = 0u;
    }
    if (out_dirs_scanned != NULL) {
        *out_dirs_scanned = 0u;
    }
    if (out_limit_hit != NULL) {
        *out_limit_hit = 0;
    }
    if (root == NULL || root[0] == '\0' || out_paths == NULL ||
        out_count == NULL || out_dirs_scanned == NULL || out_limit_hit == NULL) {
        return QW_PDF_FONT_SOURCE_DIR_MISSING;
    }
    wide = qw_pdf_fs_utf8_to_wide(root);
    if (wide == NULL) {
        return QW_PDF_FONT_SOURCE_DIR_MISSING;
    }
    {
        DWORD attributes = GetFileAttributesW(wide);
        if (attributes == INVALID_FILE_ATTRIBUTES ||
            (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0u) {
            free(wide);
            return QW_PDF_FONT_SOURCE_DIR_MISSING;
        }
    }
    {
        char **paths = NULL;
        size_t count = 0u;
        size_t capacity = 0u;
        size_t visited = 0u;
        result = qw_pdf_fs_collect_wide(wide, 0u, max_depth, max_files,
                                        &paths, &count, &capacity, &visited,
                                        out_dirs_scanned, out_limit_hit);
        if (count > 1u) {
            qsort(paths, count, sizeof(char *), qw_pdf_fs_compare_paths);
        }
        *out_paths = paths;
        *out_count = count;
    }
    free(wide);
    return result;
}

static int qw_pdf_fs_append_wide_dir(char ***paths, size_t *count,
                                     size_t *capacity, const wchar_t *wide)
{
    DWORD attributes;
    char *utf8;
    if (wide == NULL || wide[0] == L'\0' || wcslen(wide) >= 1000u) {
        return 1;
    }
    attributes = GetFileAttributesW(wide);
    if (attributes == INVALID_FILE_ATTRIBUTES ||
        (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0u) {
        return 1;
    }
    utf8 = qw_pdf_fs_wide_to_utf8(wide);
    if (utf8 == NULL) {
        return 0;
    }
    if (*count == *capacity) {
        size_t grown = *capacity == 0u ? 8u : *capacity * 2u;
        char **next = (char **)realloc(*paths, grown * sizeof(char *));
        if (next == NULL) {
            free(utf8);
            return 0;
        }
        *paths = next;
        *capacity = grown;
    }
    (*paths)[(*count)++] = utf8;
    return 1;
}

int qw_pdf_font_source_platform_dirs(char ***out_paths, size_t *out_count)
{
    char **paths = NULL;
    size_t count = 0u;
    size_t capacity = 0u;
    wchar_t base[1024];
    wchar_t wide[1024];
    DWORD length;
    if (out_paths == NULL || out_count == NULL) {
        return 0;
    }
    *out_paths = NULL;
    *out_count = 0u;
    length = GetEnvironmentVariableW(L"WINDIR", base, 1024u);
    if (length > 0u && length < 1024u) {
        _snwprintf(wide, 1023u, L"%ls\\Fonts", base);
        wide[1023] = L'\0';
        (void)qw_pdf_fs_append_wide_dir(&paths, &count, &capacity, wide);
    }
    length = GetEnvironmentVariableW(L"LOCALAPPDATA", base, 1024u);
    if (length > 0u && length < 1024u) {
        _snwprintf(wide, 1023u, L"%ls\\Microsoft\\Windows\\Fonts", base);
        wide[1023] = L'\0';
        (void)qw_pdf_fs_append_wide_dir(&paths, &count, &capacity, wide);
    }
    *out_paths = paths;
    *out_count = count;
    return 0;
}

#else /* POSIX */

static char *qw_pdf_fs_strdup(const char *text)
{
    size_t length;
    char *copy;
    if (text == NULL) {
        return NULL;
    }
    length = strlen(text);
    copy = (char *)malloc(length + 1u);
    if (copy != NULL) {
        memcpy(copy, text, length + 1u);
    }
    return copy;
}

static int qw_pdf_fs_collect_posix(const char *root, size_t depth,
                                   size_t max_depth, size_t max_files,
                                   char ***paths, size_t *count,
                                   size_t *capacity, size_t *visited,
                                   size_t *dirs_scanned, int *limit_hit,
                                   int root_call)
{
    DIR *dir;
    struct dirent *entry;
    size_t root_length;
    if (*limit_hit) {
        return 0;
    }
    root_length = strlen(root);
    if (root_length + 2u >= QW_PDF_FS_MAX_PATH) {
        *limit_hit = 1;
        return 0;
    }
    dir = opendir(root);
    if (dir == NULL) {
        if (root_call) {
            return errno == ENOENT || errno == ENOTDIR
                       ? QW_PDF_FONT_SOURCE_DIR_MISSING
                       : QW_PDF_FONT_SOURCE_DIR_UNREADABLE;
        }
        return 0;
    }
    (*dirs_scanned)++;
    while ((entry = readdir(dir)) != NULL) {
        char full[QW_PDF_FS_MAX_PATH];
        struct stat info;
        size_t name_length;
        int is_dir;
        if (strcmp(entry->d_name, ".") == 0 ||
            strcmp(entry->d_name, "..") == 0) {
            continue;
        }
        (*visited)++;
        if (*visited > QW_PDF_FS_MAX_ENTRIES_VISITED) {
            *limit_hit = 1;
            break;
        }
        name_length = strlen(entry->d_name);
        if (root_length + 1u + name_length + 1u >= sizeof(full)) {
            *limit_hit = 1;
            continue;
        }
        memcpy(full, root, root_length);
        full[root_length] = '/';
        memcpy(full + root_length + 1u, entry->d_name, name_length + 1u);
        if (stat(full, &info) != 0) {
            continue;
        }
        is_dir = S_ISDIR(info.st_mode);
        if (is_dir) {
            if (depth < max_depth) {
                (void)qw_pdf_fs_collect_posix(full, depth + 1u, max_depth,
                                              max_files, paths, count,
                                              capacity, visited, dirs_scanned,
                                              limit_hit, 0);
            }
            continue;
        }
        if (!qw_pdf_font_source_is_font_extension(entry->d_name)) {
            continue;
        }
        if (*count >= max_files) {
            *limit_hit = 1;
            break;
        }
        {
            char *copy = qw_pdf_fs_strdup(full);
            if (copy == NULL) {
                *limit_hit = 1;
                continue;
            }
            if (*count == *capacity) {
                size_t grown = *capacity == 0u ? 16u : *capacity * 2u;
                char **next = (char **)realloc(*paths,
                                               grown * sizeof(char *));
                if (next == NULL) {
                    free(copy);
                    *limit_hit = 1;
                    break;
                }
                *paths = next;
                *capacity = grown;
            }
            (*paths)[(*count)++] = copy;
        }
    }
    closedir(dir);
    return 0;
}

FILE *qw_pdf_font_source_open(const char *utf8_path)
{
    if (utf8_path == NULL || utf8_path[0] == '\0') {
        return NULL;
    }
    return fopen(utf8_path, "rb");
}

int qw_pdf_font_source_is_dir(const char *utf8_path)
{
    struct stat info;
    if (utf8_path == NULL || utf8_path[0] == '\0') {
        return 0;
    }
    return stat(utf8_path, &info) == 0 && S_ISDIR(info.st_mode);
}

static int qw_pdf_fs_compare_paths(const void *left, const void *right)
{
    const char *a = *(const char *const *)left;
    const char *b = *(const char *const *)right;
    size_t i = 0u;
    while (a[i] != '\0' && b[i] != '\0') {
        int ca = qw_pdf_fs_ascii_lower((unsigned char)a[i]);
        int cb = qw_pdf_fs_ascii_lower((unsigned char)b[i]);
        if (ca != cb) {
            return ca < cb ? -1 : 1;
        }
        i++;
    }
    if (a[i] == '\0' && b[i] == '\0') {
        return strcmp(a, b);
    }
    return a[i] == '\0' ? -1 : 1;
}

int qw_pdf_font_source_collect_files(const char *root, size_t max_depth,
                                     size_t max_files, char ***out_paths,
                                     size_t *out_count,
                                     size_t *out_dirs_scanned,
                                     int *out_limit_hit)
{
    int result;
    if (out_paths != NULL) {
        *out_paths = NULL;
    }
    if (out_count != NULL) {
        *out_count = 0u;
    }
    if (out_dirs_scanned != NULL) {
        *out_dirs_scanned = 0u;
    }
    if (out_limit_hit != NULL) {
        *out_limit_hit = 0;
    }
    if (root == NULL || root[0] == '\0' || out_paths == NULL ||
        out_count == NULL || out_dirs_scanned == NULL || out_limit_hit == NULL) {
        return QW_PDF_FONT_SOURCE_DIR_MISSING;
    }
    {
        char **paths = NULL;
        size_t count = 0u;
        size_t capacity = 0u;
        size_t visited = 0u;
        result = qw_pdf_fs_collect_posix(root, 0u, max_depth, max_files,
                                         &paths, &count, &capacity, &visited,
                                         out_dirs_scanned, out_limit_hit, 1);
        if (count > 1u) {
            qsort(paths, count, sizeof(char *), qw_pdf_fs_compare_paths);
        }
        *out_paths = paths;
        *out_count = count;
    }
    return result;
}

static int qw_pdf_fs_append_posix_dir(char ***paths, size_t *count,
                                      size_t *capacity, const char *path)
{
    struct stat info;
    char *copy;
    if (path == NULL || path[0] == '\0' || stat(path, &info) != 0 ||
        !S_ISDIR(info.st_mode)) {
        return 1;
    }
    copy = qw_pdf_fs_strdup(path);
    if (copy == NULL) {
        return 0;
    }
    if (*count == *capacity) {
        size_t grown = *capacity == 0u ? 8u : *capacity * 2u;
        char **next = (char **)realloc(*paths, grown * sizeof(char *));
        if (next == NULL) {
            free(copy);
            return 0;
        }
        *paths = next;
        *capacity = grown;
    }
    (*paths)[(*count)++] = copy;
    return 1;
}

int qw_pdf_font_source_platform_dirs(char ***out_paths, size_t *out_count)
{
    char **paths = NULL;
    size_t count = 0u;
    size_t capacity = 0u;
    char buffer[4096];
    const char *home;
    const char *xdg;
    if (out_paths == NULL || out_count == NULL) {
        return 0;
    }
    *out_paths = NULL;
    *out_count = 0u;
    home = getenv("HOME");
    xdg = getenv("XDG_DATA_HOME");
#if defined(__APPLE__)
    if (home != NULL && home[0] != '\0') {
        snprintf(buffer, sizeof(buffer), "%s/Library/Fonts", home);
        (void)qw_pdf_fs_append_posix_dir(&paths, &count, &capacity, buffer);
    }
    (void)qw_pdf_fs_append_posix_dir(&paths, &count, &capacity,
                                     "/Library/Fonts");
    (void)qw_pdf_fs_append_posix_dir(&paths, &count, &capacity,
                                     "/System/Library/Fonts");
#else
    if (xdg != NULL && xdg[0] != '\0') {
        snprintf(buffer, sizeof(buffer), "%s/fonts", xdg);
        (void)qw_pdf_fs_append_posix_dir(&paths, &count, &capacity, buffer);
    } else if (home != NULL && home[0] != '\0') {
        snprintf(buffer, sizeof(buffer), "%s/.local/share/fonts", home);
        (void)qw_pdf_fs_append_posix_dir(&paths, &count, &capacity, buffer);
    }
    if (home != NULL && home[0] != '\0') {
        snprintf(buffer, sizeof(buffer), "%s/.fonts", home);
        (void)qw_pdf_fs_append_posix_dir(&paths, &count, &capacity, buffer);
    }
    (void)qw_pdf_fs_append_posix_dir(&paths, &count, &capacity,
                                     "/usr/local/share/fonts");
    (void)qw_pdf_fs_append_posix_dir(&paths, &count, &capacity,
                                     "/usr/share/fonts");
#endif
    *out_paths = paths;
    *out_count = count;
    return 0;
}

#endif /* _WIN32 */

int qw_pdf_font_source_is_font_extension(const char *path)
{
    size_t length;
    const char *dot;
    if (path == NULL) {
        return 0;
    }
    length = strlen(path);
    if (length < 4u) {
        return 0;
    }
    dot = path + length - 4u;
    if (dot[0] != '.') {
        return 0;
    }
    if (qw_pdf_fs_ascii_lower((unsigned char)dot[1]) == 't' &&
        qw_pdf_fs_ascii_lower((unsigned char)dot[2]) == 't' &&
        (qw_pdf_fs_ascii_lower((unsigned char)dot[3]) == 'f' ||
         qw_pdf_fs_ascii_lower((unsigned char)dot[3]) == 'c')) {
        return 1;
    }
    if (qw_pdf_fs_ascii_lower((unsigned char)dot[1]) == 'o' &&
        qw_pdf_fs_ascii_lower((unsigned char)dot[2]) == 't' &&
        (qw_pdf_fs_ascii_lower((unsigned char)dot[3]) == 'f' ||
         qw_pdf_fs_ascii_lower((unsigned char)dot[3]) == 'c')) {
        return 1;
    }
    return 0;
}

void qw_pdf_font_source_free_paths(char **paths, size_t count)
{
    size_t i;
    if (paths == NULL) {
        return;
    }
    for (i = 0u; i < count; i++) {
        free(paths[i]);
    }
    free(paths);
}

uint8_t *qw_pdf_font_source_read_all(const char *utf8_path, size_t max_bytes,
                                     size_t *out_size, const char **out_code,
                                     const char **out_message)
{
    FILE *file;
    long length;
    uint8_t *data;
    size_t limit = max_bytes != 0u ? max_bytes : QW_PDF_FS_DEFAULT_MAX_BYTES;
    if (out_size != NULL) {
        *out_size = 0u;
    }
    if (out_code != NULL) {
        *out_code = "pdf/font/unreadable";
    }
    if (out_message != NULL) {
        *out_message = "font file cannot be opened";
    }
    if (utf8_path == NULL || utf8_path[0] == '\0') {
        return NULL;
    }
    file = qw_pdf_font_source_open(utf8_path);
    if (file == NULL) {
        return NULL;
    }
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return NULL;
    }
    length = ftell(file);
    if (length < 0) {
        fclose(file);
        return NULL;
    }
    if (length == 0) {
        if (out_code != NULL) {
            *out_code = "pdf/font/empty";
        }
        if (out_message != NULL) {
            *out_message = "font file is empty";
        }
        fclose(file);
        return NULL;
    }
    if ((unsigned long)length > (unsigned long)limit) {
        if (out_code != NULL) {
            *out_code = "pdf/font/too_large";
        }
        if (out_message != NULL) {
            *out_message = "font file is larger than the configured limit";
        }
        fclose(file);
        return NULL;
    }
    if (fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return NULL;
    }
    data = (uint8_t *)malloc((size_t)length);
    if (data == NULL) {
        if (out_code != NULL) {
            *out_code = "pdf/font/out_of_memory";
        }
        if (out_message != NULL) {
            *out_message = "out of memory while reading a font file";
        }
        fclose(file);
        return NULL;
    }
    if (fread(data, 1u, (size_t)length, file) != (size_t)length) {
        free(data);
        if (out_code != NULL) {
            *out_code = "pdf/font/unreadable";
        }
        if (out_message != NULL) {
            *out_message = "font file read failed";
        }
        fclose(file);
        return NULL;
    }
    fclose(file);
    if (out_size != NULL) {
        *out_size = (size_t)length;
    }
    if (out_code != NULL) {
        *out_code = NULL;
    }
    if (out_message != NULL) {
        *out_message = NULL;
    }
    return data;
}
