#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#  define WIN32_LEAN_AND_MEAN
#  include <fcntl.h>
#  include <io.h>
#  include <process.h>
#  include <sys/stat.h>
#  include <windows.h>
#else
#  include <dirent.h>
#  include <fcntl.h>
#  include <sys/stat.h>
#  include <sys/types.h>
#  include <unistd.h>
#endif

#include "quirewise/core/io.h"
#include "internal.h"

/* ------------------------------------------------------------- limits ---- */

void qw_limits_init(QwLimits *limits) {
    if (limits == NULL) {
        return;
    }
    memset(limits, 0, sizeof(*limits));
    limits->struct_size = sizeof(*limits);
    limits->max_bytes = QW_DEFAULT_MAX_BYTES;
    limits->max_pages = QW_DEFAULT_MAX_PAGES;
    limits->max_blocks = QW_DEFAULT_MAX_BLOCKS;
    limits->max_depth = QW_DEFAULT_MAX_DEPTH;
    limits->max_inflate_ratio = QW_DEFAULT_MAX_INFLATE_RATIO;
    limits->max_memory = QW_DEFAULT_MAX_MEMORY;
}

void qw_limits_apply_defaults(QwLimits *limits) {
    if (limits == NULL) {
        return;
    }
    if (limits->max_bytes == 0) {
        limits->max_bytes = QW_DEFAULT_MAX_BYTES;
    }
    if (limits->max_pages == 0) {
        limits->max_pages = QW_DEFAULT_MAX_PAGES;
    }
    if (limits->max_blocks == 0) {
        limits->max_blocks = QW_DEFAULT_MAX_BLOCKS;
    }
    if (limits->max_depth == 0) {
        limits->max_depth = QW_DEFAULT_MAX_DEPTH;
    }
    if (limits->max_inflate_ratio == 0) {
        limits->max_inflate_ratio = QW_DEFAULT_MAX_INFLATE_RATIO;
    }
    if (limits->max_memory == 0) {
        limits->max_memory = QW_DEFAULT_MAX_MEMORY;
    }
}

void qw_metrics_init(QwMetrics *metrics) {
    if (metrics == NULL) {
        return;
    }
    memset(metrics, 0, sizeof(*metrics));
    metrics->struct_size = sizeof(*metrics);
}

/* ------------------------------------------------------------- memory ---- */

typedef struct QwMemorySource {
    const uint8_t *data;
    size_t size;
    size_t position;
} QwMemorySource;

static int qw_memory_read(void *context, void *buffer, size_t size,
                          size_t *out_read) {
    QwMemorySource *source = (QwMemorySource *)context;
    size_t remaining = source->size - source->position;
    size_t take = size < remaining ? size : remaining;
    if (take > 0) {
        memcpy(buffer, source->data + source->position, take);
        source->position += take;
    }
    if (out_read != NULL) {
        *out_read = take;
    }
    return QW_STATUS_OK;
}

static int qw_memory_seek(void *context, uint64_t offset) {
    QwMemorySource *source = (QwMemorySource *)context;
    if (offset > source->size) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    source->position = (size_t)offset;
    return QW_STATUS_OK;
}

static int qw_memory_tell(void *context, uint64_t *offset) {
    QwMemorySource *source = (QwMemorySource *)context;
    if (offset == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    *offset = (uint64_t)source->position;
    return QW_STATUS_OK;
}

static int qw_memory_size(void *context, uint64_t *size) {
    QwMemorySource *source = (QwMemorySource *)context;
    if (size == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    *size = (uint64_t)source->size;
    return QW_STATUS_OK;
}

static void qw_memory_close(void *context) {
    free(context);
}

QwStatus qw_source_memory(const void *data, size_t size, QwSource *out) {
    QwMemorySource *source;
    if (out == NULL || (data == NULL && size > 0)) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    source = (QwMemorySource *)calloc(1, sizeof(QwMemorySource));
    if (source == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    source->data = (const uint8_t *)data;
    source->size = size;
    out->read = qw_memory_read;
    out->seek = qw_memory_seek;
    out->tell = qw_memory_tell;
    out->size = qw_memory_size;
    out->close = qw_memory_close;
    out->ctx = source;
    return QW_STATUS_OK;
}

QwStatus qw_source_memory_slice(const void *data, size_t size, uint64_t offset,
                           uint64_t length, QwSource *out) {
    if (offset > size) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (length > (uint64_t)size - offset) {
        length = (uint64_t)size - offset;
    }
    if (data == NULL) {
        return qw_source_memory(NULL, 0, out);
    }
    return qw_source_memory((const uint8_t *)data + (size_t)offset,
                            (size_t)length, out);
}

/* --------------------------------------------------------------- file ---- */

typedef struct QwFileSource {
    FILE *file;
} QwFileSource;

#if defined(_WIN32)
static wchar_t *qw_widen_path(const char *utf8_path) {
    int needed = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8_path, -1,
                                     NULL, 0);
    wchar_t *wide;
    if (needed <= 0) {
        return NULL;
    }
    wide = (wchar_t *)malloc((size_t)needed * sizeof(wchar_t));
    if (wide == NULL) {
        return NULL;
    }
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8_path, -1, wide,
                            needed) <= 0) {
        free(wide);
        return NULL;
    }
    return wide;
}

static int qw_path_exists(const char *utf8_path) {
    wchar_t *wide = qw_widen_path(utf8_path);
    DWORD attributes;
    if (wide == NULL) {
        return 0;
    }
    attributes = GetFileAttributesW(wide);
    free(wide);
    return attributes != INVALID_FILE_ATTRIBUTES;
}
#else
static int qw_path_exists(const char *path) {
    return access(path, F_OK) == 0;
}
#endif

/* ---------------------------------------------------------- directories --- */

QwStatus qw_path_is_directory(const char *utf8_path, int *out_is_directory) {
    if (utf8_path == NULL || out_is_directory == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    *out_is_directory = 0;
#if defined(_WIN32)
    {
        wchar_t *wide = qw_widen_path(utf8_path);
        DWORD attributes;
        if (wide == NULL) {
            return QW_STATUS_ERR_IO;
        }
        attributes = GetFileAttributesW(wide);
        free(wide);
        if (attributes == INVALID_FILE_ATTRIBUTES) {
            return QW_STATUS_ERR_IO;
        }
        *out_is_directory = (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0 ? 1 : 0;
        return QW_STATUS_OK;
    }
#else
    {
        struct stat status;
        if (stat(utf8_path, &status) != 0) {
            return QW_STATUS_ERR_IO;
        }
        *out_is_directory = S_ISDIR(status.st_mode) ? 1 : 0;
        return QW_STATUS_OK;
    }
#endif
}

static char *qw_dir_name_dup(const char *name) {
    size_t length = strlen(name);
    char *copy = (char *)malloc(length + 1u);
    if (copy != NULL) {
        memcpy(copy, name, length + 1u);
    }
    return copy;
}

static int qw_dir_append(char ***names, size_t *count, size_t *capacity,
                         const char *name) {
    char **grown;
    if (*count == *capacity) {
        size_t next = *capacity == 0u ? 16u : *capacity * 2u;
        grown = (char **)realloc(*names, next * sizeof(char *));
        if (grown == NULL) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        *names = grown;
        *capacity = next;
    }
    (*names)[*count] = qw_dir_name_dup(name);
    if ((*names)[*count] == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    (*count)++;
    return QW_STATUS_OK;
}

static int qw_dir_compare(const void *left, const void *right) {
    const char *const *a = (const char *const *)left;
    const char *const *b = (const char *const *)right;
    return strcmp(*a, *b);
}

QwStatus qw_directory_files(const char *utf8_dir, char ***out_names,
                       size_t *out_count, QwError *error) {
    char **names = NULL;
    size_t count = 0u;
    size_t capacity = 0u;
    int status = QW_STATUS_OK;

    if (utf8_dir == NULL || out_names == NULL || out_count == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    *out_names = NULL;
    *out_count = 0u;
#if defined(_WIN32)
    {
        wchar_t *wide = qw_widen_path(utf8_dir);
        wchar_t *pattern;
        WIN32_FIND_DATAW data;
        HANDLE find;
        size_t length;
        if (wide == NULL) {
            qw_error_set(error, QW_STATUS_ERR_IO, "io/read_dir",
                         "cannot convert the directory path");
            return QW_STATUS_ERR_IO;
        }
        length = wcslen(wide);
        pattern = (wchar_t *)malloc((length + 3u) * sizeof(wchar_t));
        if (pattern == NULL) {
            free(wide);
            qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY, "io/read_dir",
                         "cannot allocate the directory pattern");
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        memcpy(pattern, wide, length * sizeof(wchar_t));
        if (length > 0u && pattern[length - 1u] != L'\\' &&
            pattern[length - 1u] != L'/') {
            pattern[length] = L'\\';
            length++;
        }
        pattern[length] = L'*';
        pattern[length + 1u] = L'\0';
        free(wide);
        find = FindFirstFileW(pattern, &data);
        free(pattern);
        if (find == INVALID_HANDLE_VALUE) {
            qw_error_set(error, QW_STATUS_ERR_IO, "io/read_dir",
                         "cannot list the directory");
            return QW_STATUS_ERR_IO;
        }
        do {
            int needed;
            char *utf8_name;
            if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
                continue;
            }
            needed = WideCharToMultiByte(CP_UTF8, 0, data.cFileName, -1, NULL, 0,
                                         NULL, NULL);
            if (needed <= 0) {
                continue;
            }
            utf8_name = (char *)malloc((size_t)needed);
            if (utf8_name == NULL) {
                status = QW_STATUS_ERR_OUT_OF_MEMORY;
                break;
            }
            if (WideCharToMultiByte(CP_UTF8, 0, data.cFileName, -1, utf8_name,
                                    needed, NULL, NULL) <= 0) {
                free(utf8_name);
                continue;
            }
            status = qw_dir_append(&names, &count, &capacity, utf8_name);
            free(utf8_name);
            if (status != QW_STATUS_OK) {
                break;
            }
        } while (FindNextFileW(find, &data));
        FindClose(find);
    }
#else
    {
        DIR *dir = opendir(utf8_dir);
        struct dirent *entry;
        if (dir == NULL) {
            qw_error_set(error, QW_STATUS_ERR_IO, "io/read_dir",
                         "cannot list the directory");
            return QW_STATUS_ERR_IO;
        }
        while ((entry = readdir(dir)) != NULL) {
            char path[4096];
            struct stat info;
            if (strcmp(entry->d_name, ".") == 0 ||
                strcmp(entry->d_name, "..") == 0) {
                continue;
            }
            if (snprintf(path, sizeof(path), "%s/%s", utf8_dir,
                         entry->d_name) >= (int)sizeof(path)) {
                continue;
            }
            if (stat(path, &info) != 0 || !S_ISREG(info.st_mode)) {
                continue;
            }
            status = qw_dir_append(&names, &count, &capacity, entry->d_name);
            if (status != QW_STATUS_OK) {
                break;
            }
        }
        closedir(dir);
    }
#endif
    if (status != QW_STATUS_OK) {
        qw_directory_files_free(names, count);
        qw_error_set(error, (QwStatus)status, "io/read_dir",
                     "cannot list the directory");
        return status;
    }
    if (count > 1u) {
        qsort(names, count, sizeof(char *), qw_dir_compare);
    }
    *out_names = names;
    *out_count = count;
    return QW_STATUS_OK;
}

void qw_directory_files_free(char **names, size_t count) {
    size_t index;
    if (names == NULL) {
        return;
    }
    for (index = 0; index < count; index++) {
        free(names[index]);
    }
    free(names);
}

static int qw_file_read(void *context, void *buffer, size_t size,
                        size_t *out_read) {
    QwFileSource *source = (QwFileSource *)context;
    size_t got = fread(buffer, 1, size, source->file);
    if (got < size && ferror(source->file)) {
        return QW_STATUS_ERR_IO;
    }
    if (out_read != NULL) {
        *out_read = got;
    }
    return QW_STATUS_OK;
}

static int qw_file_seek(void *context, uint64_t offset) {
    QwFileSource *source = (QwFileSource *)context;
#if defined(_WIN32)
    return _fseeki64(source->file, (__int64)offset, SEEK_SET) == 0
               ? QW_STATUS_OK
               : QW_STATUS_ERR_IO;
#else
    return fseeko(source->file, (off_t)offset, SEEK_SET) == 0 ? QW_STATUS_OK
                                                             : QW_STATUS_ERR_IO;
#endif
}

static int qw_file_tell(void *context, uint64_t *offset) {
    QwFileSource *source = (QwFileSource *)context;
#if defined(_WIN32)
    __int64 position = _ftelli64(source->file);
#else
    off_t position = ftello(source->file);
#endif
    if (position < 0 || offset == NULL) {
        return QW_STATUS_ERR_IO;
    }
    *offset = (uint64_t)position;
    return QW_STATUS_OK;
}

static int qw_file_size(void *context, uint64_t *size) {
    QwFileSource *source = (QwFileSource *)context;
    uint64_t current = 0;
    uint64_t end = 0;
    if (qw_file_tell(context, &current) != QW_STATUS_OK) {
        return QW_STATUS_ERR_IO;
    }
#if defined(_WIN32)
    if (_fseeki64(source->file, 0, SEEK_END) != 0) {
        return QW_STATUS_ERR_IO;
    }
    end = (uint64_t)_ftelli64(source->file);
    if (_fseeki64(source->file, (__int64)current, SEEK_SET) != 0) {
        return QW_STATUS_ERR_IO;
    }
#else
    if (fseeko(source->file, 0, SEEK_END) != 0) {
        return QW_STATUS_ERR_IO;
    }
    end = (uint64_t)ftello(source->file);
    if (fseeko(source->file, (off_t)current, SEEK_SET) != 0) {
        return QW_STATUS_ERR_IO;
    }
#endif
    if (size != NULL) {
        *size = end;
    }
    return QW_STATUS_OK;
}

static void qw_file_close(void *context) {
    QwFileSource *source = (QwFileSource *)context;
    if (source == NULL) {
        return;
    }
    if (source->file != NULL) {
        fclose(source->file);
    }
    free(source);
}

QwStatus qw_source_file(const char *utf8_path, QwSource *out, QwError *error) {
    QwFileSource *source;
    FILE *file;

    if (utf8_path == NULL || out == NULL) {
        qw_error_set(error, QW_STATUS_ERR_INVALID_ARGUMENT, "args/null_path",
                     "source path is null");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
#if defined(_WIN32)
    {
        wchar_t *wide = qw_widen_path(utf8_path);
        if (wide == NULL) {
            qw_error_set(error, QW_STATUS_ERR_IO, "io/invalid_path",
                         "path is not valid UTF-8");
            return QW_STATUS_ERR_IO;
        }
        file = _wfopen(wide, L"rb");
        free(wide);
    }
#else
    file = fopen(utf8_path, "rb");
#endif
    if (file == NULL) {
        qw_error_set(error, QW_STATUS_ERR_IO, "io/open_failed",
                     "cannot open the input file");
        qw_error_set_location(error, utf8_path);
        return QW_STATUS_ERR_IO;
    }
    source = (QwFileSource *)calloc(1, sizeof(QwFileSource));
    if (source == NULL) {
        fclose(file);
        qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY, "io/out_of_memory",
                     "cannot allocate a file source");
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    source->file = file;
    out->read = qw_file_read;
    out->seek = qw_file_seek;
    out->tell = qw_file_tell;
    out->size = qw_file_size;
    out->close = qw_file_close;
    out->ctx = source;
    return QW_STATUS_OK;
}

void qw_source_close(QwSource *source) {
    if (source == NULL) {
        return;
    }
    if (source->close != NULL && source->ctx != NULL) {
        source->close(source->ctx);
    }
    memset(source, 0, sizeof(*source));
}

int qw_source_seekable(const QwSource *source) {
    return source != NULL && source->seek != NULL && source->tell != NULL;
}

/* ------------------------------------------------------------- memory ---- */

typedef struct QwMemorySink {
    QwBuffer *buffer;
} QwMemorySink;

static int qw_memory_sink_write(void *context, const void *data, size_t size) {
    QwMemorySink *sink = (QwMemorySink *)context;
    return qw_buffer_append(sink->buffer, data, size);
}

static int qw_memory_sink_flush(void *context) {
    (void)context;
    return QW_STATUS_OK;
}

static int qw_memory_sink_close(void *context) {
    free(context);
    return QW_STATUS_OK;
}

QwStatus qw_sink_memory(QwBuffer *buffer, QwSink *out) {
    QwMemorySink *sink;
    if (buffer == NULL || out == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    sink = (QwMemorySink *)calloc(1, sizeof(QwMemorySink));
    if (sink == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    sink->buffer = buffer;
    out->write = qw_memory_sink_write;
    out->flush = qw_memory_sink_flush;
    out->close = qw_memory_sink_close;
    out->ctx = sink;
    out->describe = NULL;
    out->abort = NULL; /* release-only: abort falls back to close */
    return QW_STATUS_OK;
}

/* ---------------------------------------------------------- file sink ---- */

typedef struct QwFileSink {
    FILE *file;
    char *final_path;
    char *temp_path;
    int overwrite;
    int committed;
    int failed;
    QwError error;
} QwFileSink;

#if defined(_WIN32)
static int qw_open_exclusive(const char *utf8_path, FILE **out_file) {
    wchar_t *wide = qw_widen_path(utf8_path);
    int fd;
    FILE *file;
    if (wide == NULL) {
        return QW_STATUS_ERR_IO;
    }
    fd = _wopen(wide, _O_CREAT | _O_EXCL | _O_WRONLY | _O_BINARY,
                _S_IREAD | _S_IWRITE);
    free(wide);
    if (fd < 0) {
        return QW_STATUS_ERR_IO;
    }
    file = _fdopen(fd, "wb");
    if (file == NULL) {
        _close(fd);
        return QW_STATUS_ERR_IO;
    }
    *out_file = file;
    return QW_STATUS_OK;
}

static int qw_rename_over(const char *utf8_source, const char *utf8_target,
                          int replace) {
    wchar_t *wide_source = qw_widen_path(utf8_source);
    wchar_t *wide_target = qw_widen_path(utf8_target);
    int ok;
    if (wide_source == NULL || wide_target == NULL) {
        free(wide_source);
        free(wide_target);
        return QW_STATUS_ERR_IO;
    }
    if (replace) {
        ok = MoveFileExW(wide_source, wide_target,
                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)
                 ? 1
                 : 0;
    } else {
        ok = MoveFileW(wide_source, wide_target) ? 1 : 0;
    }
    free(wide_source);
    free(wide_target);
    return ok ? QW_STATUS_OK : QW_STATUS_ERR_IO;
}

static int qw_remove_path(const char *utf8_path) {
    wchar_t *wide = qw_widen_path(utf8_path);
    int ok;
    if (wide == NULL) {
        return QW_STATUS_ERR_IO;
    }
    ok = DeleteFileW(wide) ? 1 : 0;
    free(wide);
    return ok ? QW_STATUS_OK : QW_STATUS_ERR_IO;
}

static int qw_sync_file(FILE *file) {
    return _commit(_fileno(file)) == 0 ? QW_STATUS_OK : QW_STATUS_ERR_IO;
}

static unsigned long qw_process_id(void) {
    return (unsigned long)_getpid();
}
#else
static int qw_open_exclusive(const char *path, FILE **out_file) {
    int fd = open(path, O_CREAT | O_EXCL | O_WRONLY, 0666);
    FILE *file;
    if (fd < 0) {
        return QW_STATUS_ERR_IO;
    }
    file = fdopen(fd, "wb");
    if (file == NULL) {
        close(fd);
        return QW_STATUS_ERR_IO;
    }
    *out_file = file;
    return QW_STATUS_OK;
}

static int qw_rename_over(const char *source, const char *target, int replace) {
    if (!replace && qw_path_exists(target)) {
        return QW_STATUS_ERR_IO;
    }
    return rename(source, target) == 0 ? QW_STATUS_OK : QW_STATUS_ERR_IO;
}

static int qw_remove_path(const char *path) {
    return unlink(path) == 0 ? QW_STATUS_OK : QW_STATUS_ERR_IO;
}

static int qw_sync_file(FILE *file) {
    return fflush(file) == 0 && fsync(fileno(file)) == 0 ? QW_STATUS_OK
                                                         : QW_STATUS_ERR_IO;
}

static unsigned long qw_process_id(void) {
    return (unsigned long)getpid();
}
#endif

static int qw_file_sink_write(void *context, const void *data, size_t size) {
    QwFileSink *sink = (QwFileSink *)context;
    if (sink->failed) {
        return QW_STATUS_ERR_IO;
    }
    if (size > 0 && fwrite(data, 1, size, sink->file) != size) {
        sink->failed = 1;
        qw_error_set(&sink->error, QW_STATUS_ERR_IO, "io/write_failed",
                     "cannot write to the temporary output file");
        return QW_STATUS_ERR_IO;
    }
    return QW_STATUS_OK;
}

static int qw_file_sink_flush(void *context) {
    QwFileSink *sink = (QwFileSink *)context;
    if (sink->failed) {
        return QW_STATUS_ERR_IO;
    }
    if (fflush(sink->file) != 0) {
        sink->failed = 1;
        qw_error_set(&sink->error, QW_STATUS_ERR_IO, "io/flush_failed",
                     "cannot flush the temporary output file");
        return QW_STATUS_ERR_IO;
    }
    return QW_STATUS_OK;
}

static int qw_file_sink_close(void *context) {
    QwFileSink *sink = (QwFileSink *)context;
    int status = QW_STATUS_OK;

    if (sink == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (!sink->failed && sink->file != NULL) {
        status = qw_sync_file(sink->file);
        if (status != QW_STATUS_OK) {
            sink->failed = 1;
            qw_error_set(&sink->error, QW_STATUS_ERR_IO, "io/sync_failed",
                         "cannot sync the temporary output file");
        }
    }
    if (sink->file != NULL) {
        fclose(sink->file);
        sink->file = NULL;
    }
    if (!sink->failed) {
        if (!sink->overwrite && qw_path_exists(sink->final_path)) {
            sink->failed = 1;
            qw_error_set(&sink->error, QW_STATUS_ERR_IO, "io/exists",
                         "the output file already exists");
            qw_error_set_remediation(&sink->error,
                                     "pass overwrite to replace the target");
        } else {
            status = qw_rename_over(sink->temp_path, sink->final_path,
                                    sink->overwrite);
            if (status != QW_STATUS_OK) {
                sink->failed = 1;
                qw_error_set(&sink->error, QW_STATUS_ERR_IO, "io/rename_failed",
                             "cannot move the temporary file to its target");
            }
        }
    }
    if (sink->failed) {
        qw_remove_path(sink->temp_path);
    } else {
        sink->committed = 1;
    }
    {
        int failed = sink->failed;
        free(sink->final_path);
        free(sink->temp_path);
        free(sink);
        return failed ? QW_STATUS_ERR_IO : status;
    }
}

static void qw_file_sink_describe(void *context, QwError *error) {
    QwFileSink *sink = (QwFileSink *)context;
    if (sink == NULL || error == NULL) {
        return;
    }
    *error = sink->error;
}

static int qw_file_sink_abort(void *context) {
    QwFileSink *sink = (QwFileSink *)context;
    if (sink == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (sink->file != NULL) {
        fclose(sink->file);
        sink->file = NULL;
    }
    if (sink->temp_path != NULL) {
        qw_remove_path(sink->temp_path);
    }
    free(sink->final_path);
    free(sink->temp_path);
    free(sink);
    return QW_STATUS_OK;
}

QwStatus qw_sink_file(const char *utf8_path, int overwrite, QwSink *out,
                 QwError *error) {
    QwFileSink *sink;
    size_t length;
    char *temp_path;

    if (utf8_path == NULL || out == NULL) {
        qw_error_set(error, QW_STATUS_ERR_INVALID_ARGUMENT, "args/null_path",
                     "output path is null");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (!overwrite && qw_path_exists(utf8_path)) {
        qw_error_set(error, QW_STATUS_ERR_IO, "io/exists",
                     "the output file already exists");
        qw_error_set_location(error, utf8_path);
        qw_error_set_remediation(error, "pass overwrite to replace the target");
        return QW_STATUS_ERR_IO;
    }
    sink = (QwFileSink *)calloc(1, sizeof(QwFileSink));
    if (sink == NULL) {
        qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY, "io/out_of_memory",
                     "cannot allocate an output sink");
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    qw_error_clear(&sink->error);
    sink->overwrite = overwrite ? 1 : 0;
    length = strlen(utf8_path);
    sink->final_path = (char *)malloc(length + 1u);
    temp_path = (char *)malloc(length + 64u);
    if (sink->final_path == NULL || temp_path == NULL) {
        free(sink->final_path);
        free(temp_path);
        free(sink);
        qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY, "io/out_of_memory",
                     "cannot allocate an output path");
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    memcpy(sink->final_path, utf8_path, length + 1u);
    snprintf(temp_path, length + 64u, "%s.qwtmp-%lu", utf8_path,
             qw_process_id());
    sink->temp_path = temp_path;

    if (qw_open_exclusive(sink->temp_path, &sink->file) != QW_STATUS_OK) {
        /* A leftover temporary file from a previous run: retry once with a
         * different suffix instead of failing the whole write. */
        snprintf(temp_path, length + 64u, "%s.qwtmp-%lu-1", utf8_path,
                 qw_process_id());
        if (qw_open_exclusive(sink->temp_path, &sink->file) != QW_STATUS_OK) {
            qw_error_set(error, QW_STATUS_ERR_IO, "io/temp_failed",
                         "cannot create a temporary output file");
            qw_error_set_location(error, utf8_path);
            free(sink->final_path);
            free(sink->temp_path);
            free(sink);
            return QW_STATUS_ERR_IO;
        }
    }

    out->write = qw_file_sink_write;
    out->flush = qw_file_sink_flush;
    out->close = qw_file_sink_close;
    out->ctx = sink;
    out->describe = qw_file_sink_describe;
    out->abort = qw_file_sink_abort;
    return QW_STATUS_OK;
}

QwStatus qw_sink_close(QwSink *sink) {
    int status;
    if (sink == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (sink->close == NULL) {
        memset(sink, 0, sizeof(*sink));
        return QW_STATUS_OK;
    }
    status = sink->close(sink->ctx);
    memset(sink, 0, sizeof(*sink));
    return status;
}

QwStatus qw_sink_abort(QwSink *sink) {
    int status;
    if (sink == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (sink->abort != NULL) {
        status = sink->abort(sink->ctx);
    } else if (sink->close != NULL) {
        status = sink->close(sink->ctx);
    } else {
        status = QW_STATUS_OK;
    }
    memset(sink, 0, sizeof(*sink));
    return status;
}

void qw_sink_describe_error(const QwSink *sink, QwError *error) {
    if (error == NULL) {
        return;
    }
    qw_error_clear(error);
    if (sink != NULL && sink->describe != NULL) {
        sink->describe(sink->ctx, error);
    }
}

QwStatus qw_sink_write_all(QwSink *sink, const void *data, size_t size) {
    if (sink == NULL || sink->write == NULL || (data == NULL && size > 0)) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    return size == 0 ? QW_STATUS_OK : sink->write(sink->ctx, data, size);
}

/* ----------------------------------------------------------------- read --- */

QwStatus qw_source_read_prefix(QwSource *source, size_t want, QwBuffer *out,
                          QwError *error) {
    unsigned char chunk[32768];
    size_t remaining = want;

    if (source == NULL || out == NULL || source->read == NULL) {
        qw_error_set(error, QW_STATUS_ERR_INVALID_ARGUMENT, "io/invalid_source",
                     "source is not readable");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    while (remaining > 0) {
        size_t take = remaining < sizeof(chunk) ? remaining : sizeof(chunk);
        size_t got = 0;
        int status = source->read(source->ctx, chunk, take, &got);
        if (status != QW_STATUS_OK) {
            qw_error_set(error, (QwStatus)status, "io/read_failed",
                         "cannot read from the source");
            return status;
        }
        if (got == 0) {
            break;
        }
        if (qw_buffer_append(out, chunk, got) != QW_STATUS_OK) {
            qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY, "io/out_of_memory",
                         "cannot grow the read buffer");
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        remaining -= got;
    }
    return QW_STATUS_OK;
}

QwStatus qw_source_read_all(QwSource *source, QwBuffer *out, const QwLimits *limits,
                       QwError *error) {
    unsigned char chunk[65536];
    uint64_t total = 0;

    if (source == NULL || out == NULL || source->read == NULL) {
        qw_error_set(error, QW_STATUS_ERR_INVALID_ARGUMENT, "io/invalid_source",
                     "source is not readable");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (qw_source_seekable(source)) {
        int status = source->seek(source->ctx, 0);
        if (status != QW_STATUS_OK) {
            qw_error_set(error, QW_STATUS_ERR_IO, "io/seek_failed",
                         "cannot rewind the source");
            return status;
        }
    }
    for (;;) {
        size_t got = 0;
        int status = source->read(source->ctx, chunk, sizeof(chunk), &got);
        if (status != QW_STATUS_OK) {
            qw_error_set(error, (QwStatus)status, "io/read_failed",
                         "cannot read from the source");
            return status;
        }
        if (got == 0) {
            break;
        }
        total += got;
        if (limits != NULL && limits->max_bytes > 0 && total > limits->max_bytes) {
            qw_error_set(error, QW_STATUS_ERR_RESOURCE_LIMIT, "io/byte_budget",
                         "the input exceeds the configured byte budget");
            return QW_STATUS_ERR_RESOURCE_LIMIT;
        }
        if (qw_buffer_append(out, chunk, got) != QW_STATUS_OK) {
            qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY, "io/out_of_memory",
                         "cannot grow the read buffer");
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
    }
    return QW_STATUS_OK;
}

/* --------------------------------------------------------------- guard ---- */

struct QwGuardedSource {
    QwSource *inner;
    QwCancelFn cancel;
    void *context;
    QwMetrics *metrics;
    const QwLimits *limits;
    uint64_t bytes_read;
    int enable_hash;
    int cancelled;
    QwSha256Ctx hash;
};

static int qw_guard_check(QwGuardedSource *guard) {
    if (guard->cancel != NULL && guard->cancel(guard->context) != 0) {
        guard->cancelled = 1;
        return 0;
    }
    return 1;
}

static int qw_guard_read(void *context, void *buffer, size_t size,
                         size_t *out_read) {
    QwGuardedSource *guard = (QwGuardedSource *)context;
    int status;
    size_t got = 0;

    if (!qw_guard_check(guard)) {
        return QW_STATUS_ERR_CANCELLED;
    }
    status = guard->inner->read(guard->inner->ctx, buffer, size, &got);
    if (status != QW_STATUS_OK) {
        return status;
    }
    guard->bytes_read += got;
    if (guard->limits != NULL && guard->limits->max_bytes > 0 &&
        guard->bytes_read > guard->limits->max_bytes) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    if (guard->metrics != NULL) {
        guard->metrics->bytes_read = guard->bytes_read;
    }
    if (guard->enable_hash && got > 0) {
        qw_sha256_update(&guard->hash, buffer, got);
    }
    if (out_read != NULL) {
        *out_read = got;
    }
    return QW_STATUS_OK;
}

static int qw_guard_seek(void *context, uint64_t offset) {
    QwGuardedSource *guard = (QwGuardedSource *)context;
    if (!qw_guard_check(guard)) {
        return QW_STATUS_ERR_CANCELLED;
    }
    if (guard->inner->seek == NULL) {
        return QW_STATUS_ERR_UNSUPPORTED;
    }
    return guard->inner->seek(guard->inner->ctx, offset);
}

static int qw_guard_tell(void *context, uint64_t *offset) {
    QwGuardedSource *guard = (QwGuardedSource *)context;
    if (guard->inner->tell == NULL) {
        return QW_STATUS_ERR_UNSUPPORTED;
    }
    return guard->inner->tell(guard->inner->ctx, offset);
}

static int qw_guard_size(void *context, uint64_t *size) {
    QwGuardedSource *guard = (QwGuardedSource *)context;
    if (guard->inner->size == NULL) {
        return QW_STATUS_ERR_UNSUPPORTED;
    }
    return guard->inner->size(guard->inner->ctx, size);
}

static void qw_guard_close(void *context) {
    (void)context;
}

QwGuardedSource *qw_guard_source_create(QwSource *inner, QwCancelFn cancel,
                                        void *context, QwMetrics *metrics,
                                        int enable_hash) {
    QwGuardedSource *guard;
    if (inner == NULL) {
        return NULL;
    }
    guard = (QwGuardedSource *)calloc(1, sizeof(QwGuardedSource));
    if (guard == NULL) {
        return NULL;
    }
    guard->inner = inner;
    guard->cancel = cancel;
    guard->context = context;
    guard->metrics = metrics;
    guard->enable_hash = enable_hash ? 1 : 0;
    if (guard->enable_hash) {
        qw_sha256_init(&guard->hash);
    }
    return guard;
}

void qw_guard_source_view(QwGuardedSource *guard, QwSource *out) {
    if (guard == NULL || out == NULL) {
        return;
    }
    out->read = qw_guard_read;
    out->seek = guard->inner->seek != NULL ? qw_guard_seek : NULL;
    out->tell = guard->inner->tell != NULL ? qw_guard_tell : NULL;
    out->size = guard->inner->size != NULL ? qw_guard_size : NULL;
    out->close = qw_guard_close;
    out->ctx = guard;
}

int qw_guard_source_cancelled(const QwGuardedSource *guard) {
    return guard != NULL && guard->cancelled;
}

void qw_guard_source_hash_hex(const QwGuardedSource *guard, char out[65]) {
    if (guard == NULL || out == NULL) {
        return;
    }
    qw_sha256_hex_from_ctx(&guard->hash, out);
}

void qw_guard_source_destroy(QwGuardedSource *guard) {
    free(guard);
}

int qw_source_sha256(QwSource *source, char out[65], QwError *error) {
    unsigned char chunk[65536];
    QwSha256Ctx hash;

    if (source == NULL || out == NULL || source->read == NULL) {
        qw_error_set(error, QW_STATUS_ERR_INVALID_ARGUMENT, "io/invalid_source",
                     "source is not readable");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (!qw_source_seekable(source)) {
        return QW_STATUS_ERR_UNSUPPORTED;
    }
    if (source->seek(source->ctx, 0) != QW_STATUS_OK) {
        qw_error_set(error, QW_STATUS_ERR_IO, "io/seek_failed",
                     "cannot rewind the source");
        return QW_STATUS_ERR_IO;
    }
    qw_sha256_init(&hash);
    for (;;) {
        size_t got = 0;
        int status = source->read(source->ctx, chunk, sizeof(chunk), &got);
        if (status != QW_STATUS_OK) {
            qw_error_set(error, (QwStatus)status, "io/read_failed",
                         "cannot read from the source");
            return status;
        }
        if (got == 0) {
            break;
        }
        qw_sha256_update(&hash, chunk, got);
    }
    if (source->seek(source->ctx, 0) != QW_STATUS_OK) {
        qw_error_set(error, QW_STATUS_ERR_IO, "io/seek_failed",
                     "cannot rewind the source");
        return QW_STATUS_ERR_IO;
    }
    qw_sha256_hex_from_ctx(&hash, out);
    return QW_STATUS_OK;
}
