#ifndef QUIREWISE_CORE_IO_H
#define QUIREWISE_CORE_IO_H

/*
 * Safe I/O base (V0.4_PLAN.md §9).
 *
 * Parsers never receive a path: they receive a QwSource. Writers never receive
 * a path: they receive a QwSink. This keeps memory, file and slice inputs on the
 * same code path, makes streaming and random access explicit, and lets the
 * caller enforce byte, page, depth and memory budgets.
 *
 * Implementations: memory, slice and file for sources; memory and atomic file
 * for sinks. No network I/O exists anywhere in the core.
 *
 * Deviation from the draft in V0.4_PLAN.md §9.1: QwSink.close returns an int so
 * an atomic file sink can report an fsync/rename failure. The draft used void.
 */

#include "quirewise/core/base.h"
#include "quirewise/types/status.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct QwSource {
    /* Reads up to size bytes; sets *out_read (0 at end of input); 0 on success. */
    int (*read)(void *ctx, void *buf, size_t size, size_t *out_read);
    /* Seeks to an absolute offset; implementations without seek leave this NULL. */
    int (*seek)(void *ctx, uint64_t offset);
    int (*tell)(void *ctx, uint64_t *offset);
    int (*size)(void *ctx, uint64_t *size);
    void (*close)(void *ctx);
    void *ctx;
} QwSource;

typedef struct QwSink {
    int (*write)(void *ctx, const void *buf, size_t size);
    int (*flush)(void *ctx);
    /* Finalizes and releases; returns nonzero when finalization failed. */
    int (*close)(void *ctx);
    void *ctx;
    /*
     * Optional: fills an error with the failure detail of the last operation.
     * Zero when the sink has nothing extra to report.
     */
    void (*describe)(void *ctx, QwError *error);
    /*
     * Optional: discards uncommitted output and releases the sink. A file sink
     * removes its temporary file and leaves the target untouched. Sinks that
     * stream to a consumer (stdout) cannot roll back bytes already written;
     * they only release their context. When null, qw_sink_abort() closes the
     * sink instead.
     */
    int (*abort)(void *ctx);
} QwSink;

/* Memory source. The bytes remain owned by the caller for the source lifetime. */
QW_API QwStatus qw_source_memory(const void *data, size_t size, QwSource *out);

/* Bounded slice of a memory region; offset/length are validated. */
QW_API QwStatus qw_source_memory_slice(const void *data, size_t size, uint64_t offset,
                                  uint64_t length, QwSource *out);

/* File source over a UTF-8 path (Windows paths are widened internally). */
QW_API QwStatus qw_source_file(const char *utf8_path, QwSource *out, QwError *error);

/*
 * Path helpers for multi-file page containers (v0.5 path read).
 *
 * `qw_path_is_directory` reports whether the path exists and is a directory;
 * a missing path is IO. `qw_directory_files` lists the immediate regular files
 * of a directory (no recursion, no "."/"..", directories skipped), sorted by
 * name in byte order so the result is deterministic. The caller owns the list
 * and releases it with `qw_directory_files_free`.
 */
QW_API QwStatus qw_path_is_directory(const char *utf8_path, int *out_is_directory);
QW_API QwStatus qw_directory_files(const char *utf8_dir, char ***out_names,
                              size_t *out_count, QwError *error);
QW_API void qw_directory_files_free(char **names, size_t count);

/* Releases the source and the resources it owns. Safe on a zeroed source. */
QW_API void qw_source_close(QwSource *source);

/* Returns 1 when the source supports random access (seek and tell). */
QW_API int qw_source_seekable(const QwSource *source);

/* Appends exactly size bytes into an owned buffer. */
QW_API QwStatus qw_sink_memory(QwBuffer *buffer, QwSink *out);

/*
 * Atomic file sink: writes to a temporary file next to the target, fsyncs, then
 * renames over the target on successful close. Refuses to replace an existing
 * file unless `overwrite` is nonzero (QW_STATUS_ERR_IO with code
 * "io/exists"). Failure removes the temporary file and leaves the target
 * untouched.
 */
QW_API QwStatus qw_sink_file(const char *utf8_path, int overwrite, QwSink *out,
                        QwError *error);

/* Flushes and closes; the return value is the close result. */
QW_API QwStatus qw_sink_close(QwSink *sink);

/*
 * Discards uncommitted output and releases the sink. Use this instead of
 * qw_sink_close() when the operation that produced the bytes failed: the file
 * sink removes its temporary file, so a failed convert/write never creates a
 * zero-byte target and never replaces an existing one. The return value is the
 * abort result; an already released (zeroed) sink is a no-op.
 */
QW_API QwStatus qw_sink_abort(QwSink *sink);

/* Copies the sink's failure detail into `error` (clears it on success). */
QW_API void qw_sink_describe_error(const QwSink *sink, QwError *error);

/* Convenience: append exactly size bytes; returns 0 on success. */
QW_API QwStatus qw_sink_write_all(QwSink *sink, const void *data, size_t size);

/* Budgets. Zero means "use the frozen default" after qw_limits_init. */
typedef struct QwLimits {
    size_t struct_size;
    uint64_t max_bytes;
    uint64_t max_pages;
    uint64_t max_blocks;
    uint64_t max_depth;
    uint64_t max_inflate_ratio;
    uint64_t max_memory;
} QwLimits;

/* Frozen G0 defaults: 1 GiB input, 100k pages, 10M blocks, depth 256,
 * 200:1 inflate ratio, 1 GiB memory. */
#define QW_DEFAULT_MAX_BYTES ((uint64_t)1 << 30)
#define QW_DEFAULT_MAX_PAGES ((uint64_t)100000)
#define QW_DEFAULT_MAX_BLOCKS ((uint64_t)10000000)
#define QW_DEFAULT_MAX_DEPTH ((uint64_t)256)
#define QW_DEFAULT_MAX_INFLATE_RATIO ((uint64_t)200)
#define QW_DEFAULT_MAX_MEMORY ((uint64_t)1 << 30)

QW_API void qw_limits_init(QwLimits *limits);
/* Fills every zero field with its default; keeps explicit nonzero values. */
QW_API void qw_limits_apply_defaults(QwLimits *limits);

/*
 * Convenience: read the whole source into a buffer. Enforces limits.max_bytes
 * and reports RESOURCE on overrun. Rewinds seekable sources first.
 */
QW_API QwStatus qw_source_read_all(QwSource *source, QwBuffer *out,
                              const QwLimits *limits, QwError *error);
/* Reads up to `want` bytes from the current position. */
QW_API QwStatus qw_source_read_prefix(QwSource *source, size_t want, QwBuffer *out,
                                 QwError *error);

/* Cancellation callback: returning nonzero requests cancellation. */
typedef int (*QwCancelFn)(void *context);

/* Counters kept outside document content; consumed by conformance. */
typedef struct QwMetrics {
    size_t struct_size;
    uint64_t bytes_read;
    uint64_t bytes_written;
    uint64_t pages;
    uint64_t blocks;
    uint64_t runs;
    uint64_t peak_memory;
    uint64_t elapsed_ms;
    uint64_t warnings;
    uint64_t losses;
} QwMetrics;

QW_API void qw_metrics_init(QwMetrics *metrics);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_CORE_IO_H */
