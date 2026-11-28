#ifndef QUIREWISE_CORE_BASE_H
#define QUIREWISE_CORE_BASE_H

/*
 * Quirewise core: base types shared by the whole v0.4 contract.
 *
 * The core is the contract layer: it owns the Document IR, the safe I/O
 * primitives, the provider registry, the error taxonomy and the metrics that
 * feed conformance. It never knows a concrete document format.
 */

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define QW_CORE_VERSION_MAJOR 0
#define QW_CORE_VERSION_MINOR 4
#define QW_CORE_VERSION_PATCH 0
#define QW_CORE_VERSION_STRING "0.5.0"

#if defined(_WIN32)
#  if defined(QW_CORE_BUILD_SHARED)
#    if defined(QW_CORE_EXPORTS)
#      define QW_API __declspec(dllexport)
#    else
#      define QW_API __declspec(dllimport)
#    endif
#  else
#    define QW_API
#  endif
#elif defined(QW_CORE_BUILD_SHARED)
#  define QW_API __attribute__((visibility("default")))
#else
#  define QW_API
#endif

/* Returned by every int-returning entry point; 0 is success. */
#define QW_OK 0

/* Opaque handles; definitions live in ir.h and report.h respectively. */
typedef struct QwDocument QwDocument;
typedef struct QwReport QwReport;

/*
 * Arena: the single owner of a Document graph.
 *
 * A document is built from an arena and is immutable once finished. Arena
 * allocations are never freed individually; qw_arena_destroy releases the whole
 * graph. The arena is not thread safe: a provider builds a document on one
 * thread, then any number of threads may read the finished document.
 */
typedef struct QwArena QwArena;

QW_API QwArena *qw_arena_create(size_t block_size);
QW_API void qw_arena_destroy(QwArena *arena);
QW_API void *qw_arena_alloc(QwArena *arena, size_t size, size_t alignment);
QW_API void *qw_arena_zalloc(QwArena *arena, size_t size, size_t alignment);
QW_API char *qw_arena_strndup(QwArena *arena, const char *text, size_t length);
QW_API char *qw_arena_strdup(QwArena *arena, const char *text);
QW_API char *qw_arena_printf(QwArena *arena, const char *format, ...);
/* Bytes currently held by the arena, including padding; used for metrics. */
QW_API size_t qw_arena_bytes(const QwArena *arena);

/*
 * Growable owned byte buffer. Used for encoder output, JSON serialization and
 * path construction. Not arena backed: call qw_buffer_free when done.
 */
typedef struct QwBuffer {
    uint8_t *data;
    size_t size;
    size_t capacity;
} QwBuffer;

QW_API void qw_buffer_init(QwBuffer *buffer);
QW_API void qw_buffer_free(QwBuffer *buffer);
QW_API int qw_buffer_reserve(QwBuffer *buffer, size_t extra);
QW_API int qw_buffer_append(QwBuffer *buffer, const void *data, size_t size);
QW_API int qw_buffer_append_cstr(QwBuffer *buffer, const char *text);
QW_API int qw_buffer_append_byte(QwBuffer *buffer, uint8_t byte);
QW_API int qw_buffer_appendf(QwBuffer *buffer, const char *format, ...);
/* Appends a NUL byte without counting it in size; returns 0 on success. */
QW_API int qw_buffer_terminate(QwBuffer *buffer);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_CORE_BASE_H */
